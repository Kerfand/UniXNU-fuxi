/* SPDX-License-Identifier: MIT */
/* Zero-dependency ad-hoc Mach-O code signer for fuxi iOS 27 (redwood_fpdec).
 *
 * Supports:
 *   ldid -e <path>                       Extract XML entitlements (slot 5) to stdout.
 *   ldid [-I<ident>] -S[<ent.plist>] <path>   Ad-hoc sign thin 64-bit Mach-O or FAT binary.
 *
 * Preserves existing DER entitlements (slot 7, 0xfade7172) from the input SuperBlob when
 * signing with entitlements so iOS 27 AMFI sees both XML (slot 5) and DER (slot 7).
 */
#include <CommonCrypto/CommonDigest.h>
#include <errno.h>
#include <fcntl.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CSMAGIC_EMBEDDED_SIGNATURE          0xfade0cc0u
#define CSMAGIC_CODEDIRECTORY               0xfade0c02u
#define CSMAGIC_EMBEDDED_ENTITLEMENTS       0xfade7171u
#define CSMAGIC_EMBEDDED_DER_ENTITLEMENTS   0xfade7172u

#define CSSLOT_CODEDIRECTORY                0u
#define CSSLOT_ENTITLEMENTS                 5u
#define CSSLOT_DER_ENTITLEMENTS             7u

#define CS_ADHOC                            0x00000002u
#define CS_HASH_TYPE_SHA256                 2u
#define CS_HASH_SIZE_SHA256                 32u
#define CS_PAGE_SHIFT                       12u
#define CS_PAGE_SIZE                        (1u << CS_PAGE_SHIFT)
#define CS_CD_VERSION                       0x00020400u
#define CS_CD_HEADER_SIZE                   88u

static inline uint32_t rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static inline void wr_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static inline void wr_be64(uint8_t *p, uint64_t v) {
    wr_be32(p, (uint32_t)(v >> 32)); wr_be32(p + 4, (uint32_t)v);
}
static inline uint64_t align_up(uint64_t v, uint64_t a) {
    return (v + a - 1u) & ~(a - 1u);
}

static uint8_t *read_file_all(const char *path, size_t *out_len) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 0) { close(fd); return NULL; }
    size_t sz = (size_t)st.st_size;
    uint8_t *buf = (uint8_t *)malloc(sz ? sz : 1u);
    if (!buf) { close(fd); return NULL; }
    size_t got = 0;
    while (got < sz) {
        ssize_t n = read(fd, buf + got, sz - got);
        if (n < 0) { if (errno == EINTR) continue; free(buf); close(fd); return NULL; }
        if (n == 0) break;
        got += (size_t)n;
    }
    close(fd);
    if (got != sz) { free(buf); return NULL; }
    *out_len = sz;
    return buf;
}

static bool write_file_all(const char *path, const uint8_t *buf, size_t len) {
    int fd = open(path, O_WRONLY | O_TRUNC);
    if (fd < 0) return false;
    size_t off = 0;
    while (off < len) {
        ssize_t n = pwrite(fd, buf + off, len - off, (off_t)off);
        if (n < 0) { if (errno == EINTR) continue; close(fd); return false; }
        off += (size_t)n;
    }
    if (ftruncate(fd, (off_t)len) != 0) { close(fd); return false; }
    close(fd);
    return true;
}

/* Find a blob by CSSLOT type inside a thin 64-bit Mach-O's existing SuperBlob. */
static bool find_existing_slot(const uint8_t *slice, size_t slice_len, uint32_t want_slot,
                               uint32_t want_magic, const uint8_t **out_payload, size_t *out_len) {
    if (slice_len < sizeof(struct mach_header_64)) return false;
    const struct mach_header_64 *mh = (const struct mach_header_64 *)slice;
    if (mh->magic != MH_MAGIC_64) return false;
    size_t off = sizeof(struct mach_header_64);
    uint32_t sig_off = 0, sig_sz = 0;
    for (uint32_t i = 0; i < mh->ncmds; i++) {
        if (off + sizeof(struct load_command) > slice_len) return false;
        const struct load_command *lc = (const struct load_command *)(slice + off);
        if (lc->cmdsize < sizeof(struct load_command) || off + lc->cmdsize > slice_len) return false;
        if (lc->cmd == LC_CODE_SIGNATURE && lc->cmdsize >= sizeof(struct linkedit_data_command)) {
            const struct linkedit_data_command *ldc = (const struct linkedit_data_command *)lc;
            sig_off = ldc->dataoff;
            sig_sz = ldc->datasize;
            break;
        }
        off += lc->cmdsize;
    }
    if (!sig_off || sig_sz < 12u || (uint64_t)sig_off + sig_sz > slice_len) return false;
    const uint8_t *sb = slice + sig_off;
    if (rd_be32(sb) != CSMAGIC_EMBEDDED_SIGNATURE) return false;
    uint32_t sb_len = rd_be32(sb + 4);
    uint32_t count = rd_be32(sb + 8);
    if (sb_len > sig_sz || 12u + (uint64_t)count * 8u > sb_len) return false;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t btype = rd_be32(sb + 12u + i * 8u);
        uint32_t boff = rd_be32(sb + 16u + i * 8u);
        if (btype != want_slot) continue;
        if (boff + 8u > sb_len) return false;
        uint32_t bmagic = rd_be32(sb + boff);
        uint32_t blen = rd_be32(sb + boff + 4u);
        if (bmagic != want_magic || blen < 8u || (uint64_t)boff + blen > sb_len) return false;
        *out_payload = sb + boff + 8u;
        *out_len = (size_t)(blen - 8u);
        return true;
    }
    return false;
}

/* Extract XML entitlements from thin 64-bit Mach-O or FAT binary (prefers arm64/arm64e). */
static int do_extract(const char *path) {
    size_t len = 0;
    uint8_t *buf = read_file_all(path, &len);
    if (!buf) return 1;
    const uint8_t *payload = NULL;
    size_t plen = 0;
    if (len >= sizeof(struct mach_header_64) && *(const uint32_t *)buf == MH_MAGIC_64) {
        (void)find_existing_slot(buf, len, CSSLOT_ENTITLEMENTS, CSMAGIC_EMBEDDED_ENTITLEMENTS, &payload, &plen);
    } else if (len >= sizeof(struct fat_header)) {
        uint32_t magic = rd_be32(buf);
        if (magic == FAT_MAGIC) {
            uint32_t nfat = rd_be32(buf + 4);
            if (sizeof(struct fat_header) + (uint64_t)nfat * sizeof(struct fat_arch) <= len) {
                for (uint32_t i = 0; i < nfat; i++) {
                    const uint8_t *fa = buf + sizeof(struct fat_header) + i * sizeof(struct fat_arch);
                    uint32_t off = rd_be32(fa + 8);
                    uint32_t sz = rd_be32(fa + 12);
                    if ((uint64_t)off + sz <= len && sz >= sizeof(struct mach_header_64) &&
                        *(const uint32_t *)(buf + off) == MH_MAGIC_64) {
                        if (find_existing_slot(buf + off, sz, CSSLOT_ENTITLEMENTS, CSMAGIC_EMBEDDED_ENTITLEMENTS, &payload, &plen))
                            break;
                    }
                }
            }
        }
    }
    if (payload && plen > 0) {
        (void)fwrite(payload, 1, plen, stdout);
    }
    free(buf);
    return 0;
}

/* Ad-hoc sign one thin 64-bit Mach-O slice in memory. Returns newly allocated signed buffer. */
static uint8_t *sign_thin64(const uint8_t *in, size_t in_len, const char *ident,
                            const uint8_t *xml_ent, size_t xml_ent_len, size_t *out_len) {
    if (in_len < sizeof(struct mach_header_64)) return NULL;
    const struct mach_header_64 *mh_in = (const struct mach_header_64 *)in;
    if (mh_in->magic != MH_MAGIC_64) return NULL;

    /* Preserve existing DER entitlements (slot 7) when XML entitlements are supplied. */
    const uint8_t *der_ent = NULL;
    size_t der_ent_len = 0;
    if (xml_ent && xml_ent_len > 0) {
        (void)find_existing_slot(in, in_len, CSSLOT_DER_ENTITLEMENTS, CSMAGIC_EMBEDDED_DER_ENTITLEMENTS,
                                 &der_ent, &der_ent_len);
    }

    /* Inspect load commands for __TEXT, __LINKEDIT, and LC_CODE_SIGNATURE. */
    size_t off = sizeof(struct mach_header_64);
    size_t linkedit_cmd_off = 0, sig_cmd_off = 0;
    uint64_t exec_seg_base = 0, exec_seg_limit = 0;
    uint64_t linkedit_fileoff = 0, linkedit_filesize = 0;
    uint32_t old_sig_off = 0;
    for (uint32_t i = 0; i < mh_in->ncmds; i++) {
        if (off + sizeof(struct load_command) > in_len) return NULL;
        const struct load_command *lc = (const struct load_command *)(in + off);
        if (lc->cmdsize < sizeof(struct load_command) || off + lc->cmdsize > in_len) return NULL;
        if (lc->cmd == LC_SEGMENT_64 && lc->cmdsize >= sizeof(struct segment_command_64)) {
            const struct segment_command_64 *seg = (const struct segment_command_64 *)lc;
            if (strncmp(seg->segname, "__TEXT", 16) == 0) {
                exec_seg_base = seg->fileoff;
                exec_seg_limit = seg->filesize;
            } else if (strncmp(seg->segname, "__LINKEDIT", 16) == 0) {
                linkedit_cmd_off = off;
                linkedit_fileoff = seg->fileoff;
                linkedit_filesize = seg->filesize;
            }
        } else if (lc->cmd == LC_CODE_SIGNATURE && lc->cmdsize >= sizeof(struct linkedit_data_command)) {
            sig_cmd_off = off;
            old_sig_off = ((const struct linkedit_data_command *)lc)->dataoff;
        }
        off += lc->cmdsize;
    }
    if (!linkedit_cmd_off) return NULL;

    /* Determine where the new signature begins (16-byte aligned). */
    size_t code_limit = old_sig_off ? (size_t)old_sig_off : (size_t)align_up(in_len, 16u);
    if (code_limit > in_len && old_sig_off) return NULL;
    if (code_limit < linkedit_fileoff) return NULL;

    /* If there was no LC_CODE_SIGNATURE, check header room to append one. */
    size_t header_end = sizeof(struct mach_header_64) + mh_in->sizeofcmds;
    bool add_sig_cmd = (sig_cmd_off == 0);
    if (add_sig_cmd) {
        size_t first_sec_off = in_len;
        size_t scan = sizeof(struct mach_header_64);
        for (uint32_t i = 0; i < mh_in->ncmds; i++) {
            const struct load_command *lc = (const struct load_command *)(in + scan);
            if (lc->cmd == LC_SEGMENT_64 && lc->cmdsize >= sizeof(struct segment_command_64)) {
                const struct segment_command_64 *seg = (const struct segment_command_64 *)lc;
                const struct section_64 *secs = (const struct section_64 *)(seg + 1);
                for (uint32_t s = 0; s < seg->nsects; s++) {
                    if (secs[s].offset > 0 && secs[s].offset < first_sec_off)
                        first_sec_off = secs[s].offset;
                }
            }
            scan += lc->cmdsize;
        }
        if (header_end + sizeof(struct linkedit_data_command) > first_sec_off) return NULL;
    }

    /* Build CodeDirectory + optional XML/DER entitlement blobs. */
    size_t ident_len = strlen(ident) + 1u;
    uint32_t n_special = (der_ent && der_ent_len) ? CSSLOT_DER_ENTITLEMENTS
                       : ((xml_ent && xml_ent_len) ? CSSLOT_ENTITLEMENTS : 0u);
    uint32_t n_code = (uint32_t)((code_limit + CS_PAGE_SIZE - 1u) / CS_PAGE_SIZE);
    uint32_t cd_ident_off = CS_CD_HEADER_SIZE;
    uint32_t cd_hash_off = cd_ident_off + (uint32_t)ident_len + n_special * CS_HASH_SIZE_SHA256;
    uint32_t cd_len = cd_hash_off + n_code * CS_HASH_SIZE_SHA256;

    uint32_t xml_blob_len = (xml_ent && xml_ent_len) ? (8u + (uint32_t)xml_ent_len) : 0u;
    uint32_t der_blob_len = (der_ent && der_ent_len) ? (8u + (uint32_t)der_ent_len) : 0u;
    uint32_t n_blobs = 1u + (xml_blob_len ? 1u : 0u) + (der_blob_len ? 1u : 0u);
    uint32_t sb_hdr_len = 12u + n_blobs * 8u;
    uint32_t cd_off = sb_hdr_len;
    uint32_t xml_off = cd_off + cd_len;
    uint32_t der_off = xml_off + xml_blob_len;
    uint32_t sb_len = der_off + der_blob_len;
    size_t total_len = code_limit + sb_len;

    uint8_t *out = (uint8_t *)calloc(1, total_len);
    if (!out) return NULL;
    memcpy(out, in, code_limit < in_len ? code_limit : in_len);

    /* Update Mach-O header, __LINKEDIT, and LC_CODE_SIGNATURE BEFORE hashing code pages! */
    struct mach_header_64 *mh = (struct mach_header_64 *)out;
    if (add_sig_cmd) {
        sig_cmd_off = header_end;
        mh->ncmds += 1u;
        mh->sizeofcmds += (uint32_t)sizeof(struct linkedit_data_command);
    }
    struct linkedit_data_command *ldc = (struct linkedit_data_command *)(out + sig_cmd_off);
    ldc->cmd = LC_CODE_SIGNATURE;
    ldc->cmdsize = (uint32_t)sizeof(struct linkedit_data_command);
    ldc->dataoff = (uint32_t)code_limit;
    ldc->datasize = sb_len;

    struct segment_command_64 *le = (struct segment_command_64 *)(out + linkedit_cmd_off);
    uint64_t new_le_filesize = (uint64_t)total_len - linkedit_fileoff;
    le->filesize = new_le_filesize;
    uint64_t min_vmsize = align_up(new_le_filesize, 0x4000u);
    if (le->vmsize < min_vmsize) le->vmsize = min_vmsize;
    (void)linkedit_filesize;

    /* Populate SuperBlob header + index. */
    uint8_t *sb = out + code_limit;
    wr_be32(sb + 0, CSMAGIC_EMBEDDED_SIGNATURE);
    wr_be32(sb + 4, sb_len);
    wr_be32(sb + 8, n_blobs);
    uint32_t idx = 0;
    wr_be32(sb + 12u + idx * 8u, CSSLOT_CODEDIRECTORY);
    wr_be32(sb + 16u + idx * 8u, cd_off);
    idx++;
    if (xml_blob_len) {
        wr_be32(sb + 12u + idx * 8u, CSSLOT_ENTITLEMENTS);
        wr_be32(sb + 16u + idx * 8u, xml_off);
        idx++;
        wr_be32(sb + xml_off, CSMAGIC_EMBEDDED_ENTITLEMENTS);
        wr_be32(sb + xml_off + 4u, xml_blob_len);
        memcpy(sb + xml_off + 8u, xml_ent, xml_ent_len);
    }
    if (der_blob_len) {
        wr_be32(sb + 12u + idx * 8u, CSSLOT_DER_ENTITLEMENTS);
        wr_be32(sb + 16u + idx * 8u, der_off);
        idx++;
        wr_be32(sb + der_off, CSMAGIC_EMBEDDED_DER_ENTITLEMENTS);
        wr_be32(sb + der_off + 4u, der_blob_len);
        memcpy(sb + der_off + 8u, der_ent, der_ent_len);
    }

    /* Populate CodeDirectory (version 0x20400, SHA-256, CS_ADHOC). */
    uint8_t *cd = sb + cd_off;
    wr_be32(cd + 0,  CSMAGIC_CODEDIRECTORY);
    wr_be32(cd + 4,  cd_len);
    wr_be32(cd + 8,  CS_CD_VERSION);
    wr_be32(cd + 12, CS_ADHOC);
    wr_be32(cd + 16, cd_hash_off);
    wr_be32(cd + 20, cd_ident_off);
    wr_be32(cd + 24, n_special);
    wr_be32(cd + 28, n_code);
    wr_be32(cd + 32, (uint32_t)code_limit);
    cd[36] = CS_HASH_SIZE_SHA256;
    cd[37] = CS_HASH_TYPE_SHA256;
    cd[38] = 0;
    cd[39] = CS_PAGE_SHIFT;
    wr_be32(cd + 40, 0); /* spare2 */
    wr_be32(cd + 44, 0); /* scatterOffset */
    wr_be32(cd + 48, 0); /* teamOffset */
    wr_be32(cd + 52, 0); /* spare3 */
    wr_be64(cd + 56, 0); /* codeLimit64 */
    wr_be64(cd + 64, exec_seg_base);
    wr_be64(cd + 72, exec_seg_limit);
    wr_be64(cd + 80, (mh->filetype == MH_EXECUTE) ? 1ULL : 0ULL); /* CS_EXECSEG_MAIN_BINARY */
    memcpy(cd + cd_ident_off, ident, ident_len);

    /* Special slot hashes (negative indices from cd_hash_off). */
    if (xml_blob_len) {
        CC_SHA256(sb + xml_off, xml_blob_len, cd + cd_hash_off - CSSLOT_ENTITLEMENTS * CS_HASH_SIZE_SHA256);
    }
    if (der_blob_len) {
        CC_SHA256(sb + der_off, der_blob_len, cd + cd_hash_off - CSSLOT_DER_ENTITLEMENTS * CS_HASH_SIZE_SHA256);
    }

    /* Code slot page hashes. */
    for (uint32_t pg = 0; pg < n_code; pg++) {
        size_t pgoff = (size_t)pg * CS_PAGE_SIZE;
        size_t pglen = CS_PAGE_SIZE;
        if (pgoff + pglen > code_limit) pglen = code_limit - pgoff;
        CC_SHA256(out + pgoff, (CC_LONG)pglen, cd + cd_hash_off + pg * CS_HASH_SIZE_SHA256);
    }

    *out_len = total_len;
    return out;
}

static int do_sign(const char *path, const char *ident_override, const char *ent_path) {
    size_t in_len = 0;
    uint8_t *in = read_file_all(path, &in_len);
    if (!in) return 1;

    uint8_t *xml_ent = NULL;
    size_t xml_ent_len = 0;
    if (ent_path && ent_path[0]) {
        xml_ent = read_file_all(ent_path, &xml_ent_len);
        if (!xml_ent) { free(in); return 1; }
    }

    const char *ident = ident_override;
    if (!ident || !ident[0]) {
        const char *slash = strrchr(path, '/');
        ident = slash ? (slash + 1) : path;
    }

    int rc = 1;
    if (in_len >= sizeof(struct mach_header_64) && *(const uint32_t *)in == MH_MAGIC_64) {
        size_t out_len = 0;
        uint8_t *out = sign_thin64(in, in_len, ident, xml_ent, xml_ent_len, &out_len);
        if (out && write_file_all(path, out, out_len)) rc = 0;
        free(out);
    } else if (in_len >= sizeof(struct fat_header) && rd_be32(in) == FAT_MAGIC) {
        uint32_t nfat = rd_be32(in + 4);
        if (nfat > 0 && nfat <= 16 &&
            sizeof(struct fat_header) + (uint64_t)nfat * sizeof(struct fat_arch) <= in_len) {
            uint8_t *slices[16] = {0};
            size_t slice_lens[16] = {0};
            uint32_t cputypes[16] = {0}, cpusubs[16] = {0}, aligns[16] = {0};
            bool ok = true, any_signed = false;
            for (uint32_t i = 0; i < nfat; i++) {
                const uint8_t *fa = in + sizeof(struct fat_header) + i * sizeof(struct fat_arch);
                cputypes[i] = rd_be32(fa + 0);
                cpusubs[i]  = rd_be32(fa + 4);
                uint32_t soff = rd_be32(fa + 8);
                uint32_t ssz  = rd_be32(fa + 12);
                aligns[i]   = rd_be32(fa + 16);
                if (aligns[i] > 20u) aligns[i] = 14u;
                if ((uint64_t)soff + ssz > in_len) { ok = false; break; }
                if (ssz >= sizeof(struct mach_header_64) && *(const uint32_t *)(in + soff) == MH_MAGIC_64) {
                    slices[i] = sign_thin64(in + soff, ssz, ident, xml_ent, xml_ent_len, &slice_lens[i]);
                    if (!slices[i]) { ok = false; break; }
                    any_signed = true;
                } else {
                    /* Preserve non-64-bit slices (e.g. armv7k/arm64_32 Watch slices) verbatim. */
                    slices[i] = (uint8_t *)malloc(ssz ? ssz : 1u);
                    if (!slices[i]) { ok = false; break; }
                    if (ssz) memcpy(slices[i], in + soff, ssz);
                    slice_lens[i] = ssz;
                }
            }
            if (ok && any_signed) {
                uint64_t cur = sizeof(struct fat_header) + (uint64_t)nfat * sizeof(struct fat_arch);
                uint32_t new_offs[16] = {0};
                for (uint32_t i = 0; i < nfat; i++) {
                    uint64_t a = 1ULL << aligns[i];
                    cur = align_up(cur, a);
                    if (cur > UINT32_MAX - slice_lens[i]) { ok = false; break; }
                    new_offs[i] = (uint32_t)cur;
                    cur += slice_lens[i];
                }
                if (ok) {
                    uint8_t *fat_out = (uint8_t *)calloc(1, (size_t)cur);
                    if (fat_out) {
                        wr_be32(fat_out + 0, FAT_MAGIC);
                        wr_be32(fat_out + 4, nfat);
                        for (uint32_t i = 0; i < nfat; i++) {
                            uint8_t *fa = fat_out + sizeof(struct fat_header) + i * sizeof(struct fat_arch);
                            wr_be32(fa + 0, cputypes[i]);
                            wr_be32(fa + 4, cpusubs[i]);
                            wr_be32(fa + 8, new_offs[i]);
                            wr_be32(fa + 12, (uint32_t)slice_lens[i]);
                            wr_be32(fa + 16, aligns[i]);
                            memcpy(fat_out + new_offs[i], slices[i], slice_lens[i]);
                        }
                        if (write_file_all(path, fat_out, (size_t)cur)) rc = 0;
                        free(fat_out);
                    }
                }
            }
            for (uint32_t i = 0; i < nfat; i++) free(slices[i]);
        }
    }

    free(xml_ent);
    free(in);
    return rc;
}

int main(int argc, char **argv) {
    bool opt_extract = false;
    bool opt_sign = false;
    const char *ent_path = NULL;
    const char *ident = NULL;
    const char *target = NULL;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-e") == 0) {
            opt_extract = true;
        } else if (a[0] == '-' && a[1] == 'S') {
            opt_sign = true;
            if (a[2] != '\0') ent_path = a + 2;
        } else if (a[0] == '-' && a[1] == 'I') {
            if (a[2] != '\0') ident = a + 2;
            else if (i + 1 < argc) ident = argv[++i];
        } else if (a[0] != '-') {
            target = a;
        }
    }

    if (!target) return 2;
    if (opt_extract) return do_extract(target);
    if (opt_sign) return do_sign(target, ident, ent_path);
    return 2;
}
