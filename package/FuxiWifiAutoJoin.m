// SPDX-License-Identifier: BSD-2-Clause-Patent
// Xiaomi 13 (fuxi) iOS 27 boot-time Wi-Fi auto-connect via CoreWiFi (CWFInterface).
// Scans after boot, matches saved iOS Wi-Fi networks (respecting per-network Auto-Join),
// picks the candidate with the strongest RSSI, and associates via wifid.
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <unistd.h>

static void fxWifiAutoJoinRun(void)
{
    // Wait for wifid, Ath12kWifi (en0), and wpa_supplicant to finish initial bring-up.
    sleep(14);

    void *cwf = dlopen("/System/Library/PrivateFrameworks/CoreWiFi.framework/CoreWiFi", RTLD_LAZY);
    if (!cwf) {
        printf("[fuxi-wifi-auto] CoreWiFi dlopen failed: %s\n", dlerror() ?: "unknown");
        return;
    }

    Class clsIface = objc_lookUpClass("CWFInterface");
    Class clsScanP = objc_lookUpClass("CWFScanParameters");
    Class clsAssocP = objc_lookUpClass("CWFAssocParameters");
    if (!clsIface || !clsScanP || !clsAssocP) {
        printf("[fuxi-wifi-auto] missing CoreWiFi classes (%d/%d/%d)\n",
               clsIface != Nil, clsScanP != Nil, clsAssocP != Nil);
        return;
    }

    id iface = ((id (*)(id, SEL))objc_msgSend)(((id (*)(Class, SEL))objc_msgSend)(clsIface, sel_registerName("alloc")),
                                               sel_registerName("init"));
    if (!iface) {
        printf("[fuxi-wifi-auto] CWFInterface init failed\n");
        return;
    }
    ((void (*)(id, SEL))objc_msgSend)(iface, sel_registerName("activate"));
    sleep(1);

    SEL selPowerOn = sel_registerName("powerOn");
    SEL selSSID = sel_registerName("SSID");
    SEL selKnown = sel_registerName("knownNetworkProfilesWithProperties:");
    SEL selNetName = sel_registerName("networkName");
    SEL selAutoDis = sel_registerName("isAutoJoinDisabled");
    SEL selPerformScan = sel_registerName("performScanWithParameters:error:");
    SEL selRSSI = sel_registerName("RSSI");
    SEL selAssoc = sel_registerName("associateWithParameters:error:");

    for (int attempt = 1; attempt <= 8; ++attempt) {
        @autoreleasepool {
            BOOL powered = ((BOOL (*)(id, SEL))objc_msgSend)(iface, selPowerOn);
            if (!powered) {
                printf("[fuxi-wifi-auto] attempt %d: wifi power off, waiting\n", attempt);
                sleep(6);
                continue;
            }

            id curSSID = ((id (*)(id, SEL))objc_msgSend)(iface, selSSID);
            if ([curSSID isKindOfClass:[NSData class]] && [(NSData *)curSSID length] > 0) {
                NSString *name = [[NSString alloc] initWithData:(NSData *)curSSID encoding:NSUTF8StringEncoding];
                printf("[fuxi-wifi-auto] already connected to \"%s\"\n", name ? name.UTF8String : "<bin>");
                break;
            }
            if ([curSSID isKindOfClass:[NSString class]] && [(NSString *)curSSID length] > 0) {
                printf("[fuxi-wifi-auto] already connected to \"%s\"\n", [(NSString *)curSSID UTF8String]);
                break;
            }

            NSSet *known = ((id (*)(id, SEL, id))objc_msgSend)(iface, selKnown, nil);
            NSMutableDictionary<NSString *, id> *savedByName = [NSMutableDictionary dictionary];
            NSMutableDictionary<NSData *, id> *savedBySSID = [NSMutableDictionary dictionary];
            for (id prof in known) {
                if ([prof respondsToSelector:selAutoDis] &&
                    ((BOOL (*)(id, SEL))objc_msgSend)(prof, selAutoDis)) {
                    continue;
                }
                id n = [prof respondsToSelector:selNetName] ? ((id (*)(id, SEL))objc_msgSend)(prof, selNetName) : nil;
                if ([n isKindOfClass:[NSString class]] && [(NSString *)n length] > 0) {
                    savedByName[(NSString *)n] = prof;
                }
                id s = [prof respondsToSelector:selSSID] ? ((id (*)(id, SEL))objc_msgSend)(prof, selSSID) : nil;
                if ([s isKindOfClass:[NSData class]] && [(NSData *)s length] > 0) {
                    savedBySSID[(NSData *)s] = prof;
                }
            }

            if (savedByName.count == 0 && savedBySSID.count == 0) {
                printf("[fuxi-wifi-auto] attempt %d: no saved auto-join networks (known=%lu)\n",
                       attempt, (unsigned long)known.count);
                if (attempt >= 3) break;
                sleep(6);
                continue;
            }

            id sp = ((id (*)(id, SEL))objc_msgSend)(((id (*)(Class, SEL))objc_msgSend)(clsScanP, sel_registerName("alloc")),
                                                    sel_registerName("init"));
            if ([sp respondsToSelector:sel_registerName("setMaximumCacheAge:")]) {
                ((void (*)(id, SEL, unsigned long long))objc_msgSend)(sp, sel_registerName("setMaximumCacheAge:"), 0ULL);
            }
            if ([sp respondsToSelector:sel_registerName("setMergeScanResults:")]) {
                ((void (*)(id, SEL, BOOL))objc_msgSend)(sp, sel_registerName("setMergeScanResults:"), YES);
            }

            NSError *scanErr = nil;
            NSSet *scans = ((id (*)(id, SEL, id, NSError **))objc_msgSend)(iface, selPerformScan, sp, &scanErr);
            if (!scans || scans.count == 0) {
                printf("[fuxi-wifi-auto] attempt %d: scan returned 0 results (err=%s)\n",
                       attempt, scanErr ? scanErr.localizedDescription.UTF8String : "none");
                sleep(6);
                continue;
            }

            // Collect matched saved networks and pick strongest RSSI first.
            NSMutableArray<NSDictionary *> *matches = [NSMutableArray array];
            for (id sr in scans) {
                id prof = nil;
                id srSSID = [sr respondsToSelector:selSSID] ? ((id (*)(id, SEL))objc_msgSend)(sr, selSSID) : nil;
                id srName = [sr respondsToSelector:selNetName] ? ((id (*)(id, SEL))objc_msgSend)(sr, selNetName) : nil;
                if ([srSSID isKindOfClass:[NSData class]]) prof = savedBySSID[(NSData *)srSSID];
                if (!prof && [srName isKindOfClass:[NSString class]]) prof = savedByName[(NSString *)srName];
                if (!prof) continue;

                long long rssi = [sr respondsToSelector:selRSSI] ? ((long long (*)(id, SEL))objc_msgSend)(sr, selRSSI) : -100;
                NSString *label = [srName isKindOfClass:[NSString class]] ? (NSString *)srName : @"<hidden>";
                [matches addObject:@{ @"sr": sr, @"prof": prof, @"rssi": @(rssi), @"name": label }];
            }

            if (matches.count == 0) {
                printf("[fuxi-wifi-auto] attempt %d: scanned %lu APs, 0 match %lu saved networks\n",
                       attempt, (unsigned long)scans.count, (unsigned long)savedByName.count);
                sleep(8);
                continue;
            }

            [matches sortUsingComparator:^NSComparisonResult(NSDictionary *a, NSDictionary *b) {
                long long ra = [a[@"rssi"] longLongValue];
                long long rb = [b[@"rssi"] longLongValue];
                if (ra > rb) return NSOrderedAscending;
                if (ra < rb) return NSOrderedDescending;
                return NSOrderedSame;
            }];

            printf("[fuxi-wifi-auto] attempt %d: scanned %lu APs, matched %lu saved; strongest=\"%s\" (%lld dBm)\n",
                   attempt, (unsigned long)scans.count, (unsigned long)matches.count,
                   [matches[0][@"name"] UTF8String], [matches[0][@"rssi"] longLongValue]);

            BOOL joined = NO;
            for (NSDictionary *m in matches) {
                id ap = ((id (*)(id, SEL))objc_msgSend)(((id (*)(Class, SEL))objc_msgSend)(clsAssocP, sel_registerName("alloc")),
                                                        sel_registerName("init"));
                ((void (*)(id, SEL, id))objc_msgSend)(ap, sel_registerName("setScanResult:"), m[@"sr"]);
                ((void (*)(id, SEL, id))objc_msgSend)(ap, sel_registerName("setKnownNetworkProfile:"), m[@"prof"]);
                if ([ap respondsToSelector:sel_registerName("setRememberUponSuccessfulAssociation:")]) {
                    ((void (*)(id, SEL, BOOL))objc_msgSend)(ap, sel_registerName("setRememberUponSuccessfulAssociation:"), YES);
                }

                NSError *assocErr = nil;
                BOOL ok = ((BOOL (*)(id, SEL, id, NSError **))objc_msgSend)(iface, selAssoc, ap, &assocErr);
                if (ok) {
                    printf("[fuxi-wifi-auto] connected to \"%s\" (%lld dBm)\n",
                           [m[@"name"] UTF8String], [m[@"rssi"] longLongValue]);
                    joined = YES;
                    break;
                }
                printf("[fuxi-wifi-auto] join \"%s\" (%lld dBm) failed: %s\n",
                       [m[@"name"] UTF8String], [m[@"rssi"] longLongValue],
                       assocErr ? assocErr.localizedDescription.UTF8String : "unknown");
            }

            if (joined) break;
            sleep(8);
        }
    }

    ((void (*)(id, SEL))objc_msgSend)(iface, sel_registerName("invalidate"));
}

void fxWifiAutoJoinStart(void)
{
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        @autoreleasepool {
            fxWifiAutoJoinRun();
        }
    });
}
