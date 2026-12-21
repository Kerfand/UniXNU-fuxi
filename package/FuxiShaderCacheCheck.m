// SPDX-License-Identifier: MIT
// fuxi boot-time Metal shader cache integrity verifier & auto-precompiler.
//
// On every boot:
//   1. Checks the completion manifest (.fuxi-shader-complete) against the current NativeAdrenoMetal binary fingerprint.
//   2. Walks both persistent AIR shader cache trees (system/UI + cameracaptured), deleting any stale .tmp files and
//      validating every cached NMAC file's 128-byte header + SHA-256 checksum.
//   3. If all cached shaders are intact and complete, skips compilation immediately (~50-150 ms, zero GPU/CPU load).
//   4. If missing, incomplete, corrupted, or NativeAdrenoMetal changed, runs one background full precompile pass across
//      core iOS UI/compositor .metallib archives and records the verified completion manifest.

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <CommonCrypto/CommonDigest.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static const char *kSysCacheRoot = "/private/var/mobile/Library/Caches/org.unixnu.metal";
static const char *kSysCacheDir  = "/private/var/mobile/Library/Caches/org.unixnu.metal/NativeAdrenoMetalV2-air-cache";
static const char *kCamCacheDir  = "/private/var/mobile/Library/Caches/org.unixnu.metal/cameracaptured-air-cache";
static const char *kManifestPath = "/private/var/mobile/Library/Caches/org.unixnu.metal/.fuxi-shader-complete";
static const uint32_t kNmacMagic = 0x43414D4Eu; // "NMAC" LE

typedef struct {
    uint32_t valid;
    uint32_t corrupt;
    uint32_t tmpRemoved;
} FxCacheScanStats;

static uint64_t fxNowMs(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

static uint32_t fxRd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool fxVerifyNmacFile(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return false;
    if (st.st_size < 128 || st.st_size > (off_t)(64u * 1024u * 1024u)) return false;

    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;

    uint8_t hdr[128];
    ssize_t n = read(fd, hdr, sizeof(hdr));
    if (n != (ssize_t)sizeof(hdr)) {
        close(fd);
        return false;
    }

    uint32_t magic = fxRd32(hdr + 0);
    uint32_t payloadBytes = fxRd32(hdr + 16);
    uint32_t revLen = fxRd32(hdr + 20);
    uint32_t ir3Len = fxRd32(hdr + 24);
    uint32_t rsv0 = fxRd32(hdr + 56);
    uint32_t rsv1 = fxRd32(hdr + 60);

    if (magic != kNmacMagic ||
        (uint64_t)payloadBytes != (uint64_t)(st.st_size - 128) ||
        revLen > 256u ||
        ir3Len == 0u || ir3Len > payloadBytes ||
        rsv0 != 0u || rsv1 != 0u) {
        close(fd);
        return false;
    }

    CC_SHA256_CTX ctx;
    CC_SHA256_Init(&ctx);
    CC_SHA256_Update(&ctx, hdr, 96);

    uint8_t buf[16384];
    uint32_t rem = payloadBytes;
    while (rem > 0) {
        size_t chunk = rem < sizeof(buf) ? rem : sizeof(buf);
        ssize_t r = read(fd, buf, chunk);
        if (r <= 0) {
            close(fd);
            return false;
        }
        CC_SHA256_Update(&ctx, buf, (CC_LONG)r);
        rem -= (uint32_t)r;
    }
    close(fd);

    uint8_t calc[32];
    CC_SHA256_Final(calc, &ctx);
    return memcmp(calc, hdr + 96, 32) == 0;
}

static void fxScanCacheDir(const char *dirPath, int depth, FxCacheScanStats *out)
{
    if (depth > 3) return;
    DIR *d = opendir(dirPath);
    if (!d) return;

    struct dirent *ent;
    char child[PATH_MAX];
    while ((ent = readdir(d)) != NULL) {
        const char *name = ent->d_name;
        if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) continue;
        if (snprintf(child, sizeof(child), "%s/%s", dirPath, name) >= (int)sizeof(child)) continue;

        struct stat st;
        if (lstat(child, &st) != 0) continue;

        if (S_ISDIR(st.st_mode)) {
            fxScanCacheDir(child, depth + 1, out);
            continue;
        }
        if (!S_ISREG(st.st_mode)) continue;

        size_t len = strlen(name);
        if (len >= 4 && strcmp(name + len - 4, ".tmp") == 0) {
            /* Only clean stale .tmp files older than 60s so we never race with live writes. */
            time_t nowSec = time(NULL);
            if (nowSec > st.st_mtime + 60) {
                unlink(child);
                out->tmpRemoved++;
            }
            continue;
        }
        if (name[0] == '.') continue;

        if (fxVerifyNmacFile(child)) {
            out->valid++;
        } else {
            unlink(child);
            out->corrupt++;
        }
    }
    closedir(d);
}

static void fxComputeBundleFingerprint(char outHex[33])
{
    static const char *const kCandidates[] = {
        "/private/var/ngpu/addons/NativeAdrenoMetalNM.bundle/NativeAdrenoMetal",
        "/System/Library/Extensions/NativeAdrenoMetalNM.bundle/NativeAdrenoMetal",
    };
    strlcpy(outHex, "unknown", 33);

    for (size_t i = 0; i < sizeof(kCandidates) / sizeof(kCandidates[0]); ++i) {
        struct stat st;
        int fd = open(kCandidates[i], O_RDONLY);
        if (fd < 0) continue;
        if (fstat(fd, &st) != 0 || st.st_size <= 0) {
            close(fd);
            continue;
        }

        CC_SHA256_CTX ctx;
        CC_SHA256_Init(&ctx);
        uint64_t fsz = (uint64_t)st.st_size;
        CC_SHA256_Update(&ctx, &fsz, sizeof(fsz));

        uint8_t buf[65536];
        ssize_t r1 = read(fd, buf, sizeof(buf));
        if (r1 > 0) CC_SHA256_Update(&ctx, buf, (CC_LONG)r1);
        if (st.st_size > (off_t)sizeof(buf)) {
            if (lseek(fd, st.st_size - (off_t)sizeof(buf), SEEK_SET) >= 0) {
                ssize_t r2 = read(fd, buf, sizeof(buf));
                if (r2 > 0) CC_SHA256_Update(&ctx, buf, (CC_LONG)r2);
            }
        }
        close(fd);

        uint8_t digest[32];
        CC_SHA256_Final(digest, &ctx);
        for (int k = 0; k < 16; ++k) {
            snprintf(outHex + k * 2, 3, "%02x", digest[k]);
        }
        outHex[32] = '\0';
        return;
    }
}

static bool fxReadManifest(char outFp[33], uint32_t *outValid)
{
    FILE *f = fopen(kManifestPath, "r");
    if (!f) return false;
    int ver = 0;
    unsigned valid = 0;
    char fp[64] = {0};
    int matched = fscanf(f, "v=%d fp=%32s valid=%u", &ver, fp, &valid);
    fclose(f);
    if (matched != 3 || ver != 1 || fp[0] == '\0') return false;
    strlcpy(outFp, fp, 33);
    *outValid = (uint32_t)valid;
    return true;
}

static void fxWriteManifest(const char *fp, uint32_t valid, uint32_t libs, uint32_t funcs)
{
    char tmpPath[PATH_MAX];
    snprintf(tmpPath, sizeof(tmpPath), "%s.tmp", kManifestPath);
    int fd = open(tmpPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    char line[256];
    int n = snprintf(line, sizeof(line), "v=1 fp=%s valid=%u libs=%u funcs=%u\n", fp, valid, libs, funcs);
    if (n > 0) {
        (void)write(fd, line, (size_t)n);
        (void)fsync(fd);
    }
    close(fd);
    (void)rename(tmpPath, kManifestPath);
}

static void fxEnsureCacheDirs(void)
{
    mkdir(kSysCacheRoot, 0777);
    chmod(kSysCacheRoot, 0777);
    mkdir(kSysCacheDir, 0777);
    chmod(kSysCacheDir, 0777);
    mkdir(kCamCacheDir, 0777);
    chmod(kCamCacheDir, 0777);
}

static void fxCollectMetallibs(NSString *rootDir, NSMutableArray<NSURL *> *outUrls)
{
    NSFileManager *fm = [NSFileManager defaultManager];
    BOOL isDir = NO;
    if (![fm fileExistsAtPath:rootDir isDirectory:&isDir] || !isDir) return;

    NSDirectoryEnumerator<NSString *> *en = [fm enumeratorAtPath:rootDir];
    NSString *rel = nil;
    while ((rel = [en nextObject]) != nil) {
        if (![rel.pathExtension isEqualToString:@"metallib"]) continue;
        NSString *full = [rootDir stringByAppendingPathComponent:rel];
        NSDictionary *attrs = [fm attributesOfItemAtPath:full error:nil];
        unsigned long long sz = [attrs fileSize];
        if (sz == 0 || sz > 32ull * 1024ull * 1024ull) continue;
        [outUrls addObject:[NSURL fileURLWithPath:full]];
    }
}

static void fxRunFullPrecompile(const char *bundleFp)
{
    uint64_t t0 = fxNowMs();
    fxEnsureCacheDirs();
    setenv("NATIVE_METAL_CACHE_DIR", kSysCacheDir, 1);

    id<MTLDevice> dev = nil;
    for (int attempt = 0; attempt < 30; ++attempt) {
        dev = MTLCreateSystemDefaultDevice();
        if (dev) break;
        sleep(1);
    }
    if (!dev) {
        printf("[fuxi-shaders] Metal device unavailable after 30s, aborting precompile\n");
        return;
    }

    static NSString *const kRoots[] = {
        @"/System/Library/Frameworks/QuartzCore.framework",
        @"/System/Library/Frameworks/CoreImage.framework",
        @"/System/Library/PrivateFrameworks/CoreUI.framework",
        @"/System/Library/PrivateFrameworks/RenderBox.framework",
        @"/System/Library/PrivateFrameworks/MaterialKit.framework",
        @"/System/Library/PrivateFrameworks/UIKitCore.framework",
        @"/System/Library/PrivateFrameworks/SpringBoardUI.framework",
        @"/System/Library/PrivateFrameworks/SpringBoardHome.framework",
        @"/System/Library/CoreServices/SpringBoard.app",
    };

    NSMutableArray<NSURL *> *libs = [NSMutableArray array];
    for (size_t i = 0; i < sizeof(kRoots) / sizeof(kRoots[0]); ++i) {
        fxCollectMetallibs(kRoots[i], libs);
    }

    uint32_t libOk = 0, fnTotal = 0, fnOk = 0;
    for (NSURL *url in libs) {
        @autoreleasepool {
            NSError *err = nil;
            id<MTLLibrary> lib = [dev newLibraryWithURL:url error:&err];
            if (!lib) continue;
            libOk++;

            NSArray<NSString *> *names = lib.functionNames;
            id<MTLFunction> fallbackVert = nil;
            for (NSString *name in names) {
                id<MTLFunction> f = [lib newFunctionWithName:name];
                if (f && f.functionType == MTLFunctionTypeVertex) {
                    fallbackVert = f;
                    break;
                }
            }

            for (NSString *name in names) {
                @autoreleasepool {
                    id<MTLFunction> fn = [lib newFunctionWithName:name];
                    if (!fn) continue;
                    fnTotal++;
                    NSError *perr = nil;
                    if (fn.functionType == MTLFunctionTypeKernel) {
                        id<MTLComputePipelineState> cps = [dev newComputePipelineStateWithFunction:fn error:&perr];
                        if (cps) fnOk++;
                    } else if (fn.functionType == MTLFunctionTypeVertex) {
                        MTLRenderPipelineDescriptor *desc = [MTLRenderPipelineDescriptor new];
                        desc.vertexFunction = fn;
                        desc.rasterizationEnabled = NO;
                        id<MTLRenderPipelineState> rps = [dev newRenderPipelineStateWithDescriptor:desc error:&perr];
                        if (rps) fnOk++;
                    } else if (fn.functionType == MTLFunctionTypeFragment && fallbackVert) {
                        MTLRenderPipelineDescriptor *desc = [MTLRenderPipelineDescriptor new];
                        desc.vertexFunction = fallbackVert;
                        desc.fragmentFunction = fn;
                        desc.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
                        id<MTLRenderPipelineState> rps = [dev newRenderPipelineStateWithDescriptor:desc error:&perr];
                        if (rps) fnOk++;
                    }
                }
            }
        }
    }

    FxCacheScanStats postSys = {0, 0, 0};
    FxCacheScanStats postCam = {0, 0, 0};
    fxScanCacheDir(kSysCacheDir, 0, &postSys);
    fxScanCacheDir(kCamCacheDir, 0, &postCam);
    if (postSys.valid > 0 && postSys.corrupt == 0 && postCam.corrupt == 0) {
        fxWriteManifest(bundleFp, postSys.valid, libOk, fnTotal);
    }

    double secs = (double)(fxNowMs() - t0) / 1000.0;
    printf("[fuxi-shaders] full compile finished: libs=%u/%lu funcs=%u ok=%u sys_valid=%u cam_valid=%u corrupt=%u (%.1fs)\n",
           libOk, (unsigned long)libs.count, fnTotal, fnOk, postSys.valid, postCam.valid, postSys.corrupt + postCam.corrupt, secs);
}

void fxShaderCacheBootCheckStart(void)
{
    fxEnsureCacheDirs();
    unlink("/private/var/mobile/Library/Caches/org.unixnu.metal/fuxi-chg.log");
    dispatch_queue_t q = dispatch_queue_create("org.unixnu.fuxi.shadercache",
                                               dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_UTILITY, 0));
    dispatch_async(q, ^{
        @autoreleasepool {
            uint64_t t0 = fxNowMs();
            char curFp[33] = {0};
            fxComputeBundleFingerprint(curFp);

            char manFp[33] = {0};
            uint32_t manValid = 0;
            bool hasManifest = fxReadManifest(manFp, &manValid);

            FxCacheScanStats stSys = {0, 0, 0};
            FxCacheScanStats stCam = {0, 0, 0};
            fxScanCacheDir(kSysCacheDir, 0, &stSys);
            fxScanCacheDir(kCamCacheDir, 0, &stCam);

            uint64_t checkMs = fxNowMs() - t0;
            uint32_t totalCorrupt = stSys.corrupt + stCam.corrupt;
            uint32_t totalTmp = stSys.tmpRemoved + stCam.tmpRemoved;
            bool fpMatch = hasManifest && strcmp(curFp, manFp) == 0;
            bool intact = (totalCorrupt == 0);
            bool complete = hasManifest && fpMatch && intact && manValid > 0 && stSys.valid >= manValid;

            if (complete) {
                printf("[fuxi-shaders] cache complete & verified: sys=%u cam=%u (0 corrupt, %llu ms) — skipping compile\n",
                       stSys.valid, stCam.valid, (unsigned long long)checkMs);
                return;
            }

            const char *reason = !hasManifest ? "no-manifest" :
                                 !fpMatch     ? "driver-updated" :
                                 !intact      ? "corrupt-or-partial" : "missing-entries";
            printf("[fuxi-shaders] cache incomplete (reason=%s sys=%u expect=%u cam=%u corrupt=%u tmp=%u check=%llums) — starting full compile\n",
                   reason, stSys.valid, manValid, stCam.valid, totalCorrupt, totalTmp, (unsigned long long)checkMs);
            fxRunFullPrecompile(curFp);
        }
    });
}
