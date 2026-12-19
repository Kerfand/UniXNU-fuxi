#pragma clang diagnostic ignored "-Wunused-function"
/* fuxi 2026-11-26: from ljhhkx529/unixnu-fuxi (FuxiModemProbe.cpp), the modem GLINK/QRTR renamed modem_glink_/modem_qrtr_. */
/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Fuxi's modem bring-up: the MPSS is started over PAS, then the GLINK edge and its SMP2P are attached so the
 * QRTR link can come up.
 *
 * The sequence is Linux's (drivers/remoteproc/qcom_q6v5_pas.c, qcom_pas_start), in its order:
 *
 *   1. the rails and the proxy power domains are voted for (cx.lvl, mss.lvl);
 *   2. the modem's device tree blob is authenticated and the modem is reset (PAS 0x26);
 *   3. the modem image is authenticated and the modem is reset (PAS 4);
 *   4. the AOP is told to release the modem (the load_state message);
 *   5. the modem's ready bits are watched over SMP2P.
 *
 * The SCM64 calls, the PAS argument layout, the RPMh votes, the MDT loading and the SMP2P bookkeeping are the
 * device repository's own layers, the same ones the ADSP bring-up already uses and that the ADSP proved on the
 * device. Only the modem's own numbers differ, and they are in FuxiModemScm.h.
 *
 * The success test is strict: the secure world says success with x0 == 0 and x1 == 0. The positive cookies the
 * first ADSP rounds saw (0x00cfffe5 and friends) were the artifact of shifted SMC register arguments, not
 * success values; the ADSP record in docs/fuxi-audio-test-results.md shows that an invalid PAS id returned the
 * same cookie.
 *
 * One kernel thread owns the state machine. Interrupt handlers only acknowledge their hardware, count the event
 * and wake that thread. Every wait has a deadline. */
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSBoolean.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <sys/errno.h>
#include <sys/systm.h>
#include <pexpert/pexpert.h>
#include <string.h>

#include "FuxiModemPas.h"
#include "FuxiModemScm.h"
#include "FuxiModemAssign.h"
#include "FuxiModemLowMeta.h"
#include "FuxiModemRmtfs.h"
#include "FuxiModemTftp.h"
#include "FuxiAdspFirmware.h"
#include "QcomMdt.h"
#include "AppsSmmuLock.h"
#include "QcomQmp.h"
#include "QcomRpmh.h"
#include "FuxiRpmhCorner.h"
#include "FuxiRscLayout.h"
#include "QcomScm.h"
#include "QcomSmem.h"
#include "QcomSmp2p.h"

extern "C" int armcpu_spi_attach(uint32_t, bool, void (*)(void *), void *, uint32_t *, uint64_t *)
    __attribute__((weak_import));
extern int printf(const char *format, ...);
/* Physical window of the kernel: the low metadata window must not be inside it. */
extern "C" unsigned long gPhysBase, gPhysSize;

extern "C" int fuxi_adsp_qmp_send(const char *msg);
/* The component's board adapter, in the QcomBaseband component. The link and the QRTR layer live there; this
 * file only starts the modem and hands the adapter its SMEM window and its doorbell. */
extern "C" int fuxi_modem_start(const void *config);
/* Publishes the bridge's IOKit services; called before the link exists, so CommCenter's early radio-module
 * decision sees them. Idempotent. */
extern "C" void fuxi_modem_publish(void);
extern "C" void fuxi_modem_poll(void);
extern "C" void fuxi_modem_report(unsigned second);
extern "C" int fuxi_gnss_get_fix(void *out, unsigned size);
/* The board's RMTFS adapter: the four files, the buffer, and the callbacks the component's protocol
 * half calls. */
extern "C" int fuxi_rmtfs_prepare(void);
extern "C" int fuxi_rmtfs_share(void);
extern "C" int fuxi_rmtfs_inventory(void);
extern "C" const struct fuxi_rmtfs_ops *fuxi_rmtfs_ops(void);
extern "C" const struct fuxi_tftp_ops *fuxi_tftp_ops(void);
extern "C" void fuxi_rmtfs_counters(uint32_t *out, unsigned count);
extern "C" void fuxi_tftp_counters(uint32_t *out, unsigned count);

/* What the adapter's link has seen. The struct is the adapter's, but the probe cannot include its
 * header (the component is built separately), so the fields are spelled out here in the same order. */
struct LinkStatus {
    uint8_t ready;
    uint8_t hello_sent;
    uint8_t reserved[2];
    uint32_t rx_packets;
    uint32_t tx_packets;
    uint32_t tx_again;
    uint32_t open_failures;
    uint32_t qrtr_servers;
    /* Where the traffic stops. The link can be up while nothing arrives, and these say at which layer. */
    uint32_t glink_rx_messages;
    uint32_t glink_tx_messages;
    uint32_t glink_rx_data;
    uint32_t glink_dropped;
    uint32_t glink_unknown_opens;
    uint32_t rx_avail;
    uint32_t ch_up, ch_remote_open, ch_open_sent, ch_open_acked;
    uint32_t ch_local_advertised;
    uint32_t qrtr_rx, qrtr_malformed, qrtr_hello_received, qrtr_hello_dropped;
    uint32_t qrtr_remote_node, qrtr_hello_reply_node, qrtr_hello_reply_port;
    uint8_t qrtr_hello_reply_owed, qrtr_remote_node_known;
    uint8_t reserved2[2];
    uint32_t glink_remote_intents;
    uint32_t glink_remote_busy;
    uint32_t glink_no_intent, glink_intent_too_small, glink_intent_requested, glink_rx_done;
    uint32_t qrtr_lookups;
    /* The lookups the modem answered. A lookup it ignored is not counted, so a count that stays behind the number
       that went out says the modem did not answer it. */
    uint32_t qrtr_lookups_answered;
    /* The QRTR flow control: the DATA packets the peer has not credited yet, and the RESUME_TX packets sent and
       received. A peer that runs out of credit stops answering, and the credit comes back with RESUME_TX. */
    uint32_t qrtr_tx_pending, qrtr_resumes_sent, qrtr_resumes_received;
    /* The destinations the flow table is tracking: the modem opens a source port per stream, so this is the
       number of streams and the number the table has to hold. */
    uint32_t qrtr_tx_flows;
    /* The service registry's locator: how often it was announced, how many requests it took and how many of
       them were answered. */
    uint32_t locator_announces, locator_requests, locator_answered;
    /* RMTFS: the modem's remote file system, with the same three counts. */
    uint32_t rmtfs_announces, rmtfs_requests, rmtfs_answered;
    /* TFTP: the modem's carrier configuration, with the same counts and the reads and the writes. */
    uint32_t tftp_announces, tftp_requests, tftp_answered, tftp_reads, tftp_writes, tftp_missing;
    char last_unknown[32];
};
extern "C" void fuxi_modem_status(LinkStatus *status);

/* The counters the bring-up produces, read back by the USB control channel's diagnostics entry point.
 * The symbol is external so that other half can see it: the channel enumerates long after this file's
 * bring-up has run, and the kernel's own print of the counters is long gone by then. */
extern "C" volatile int32_t native_fuxi_modem_stats[16] = {};

/* The modem's RMTFS buffer, handed to the owners the header names: the hypervisor's own and the
 * modem's MSA. It is defined below, outside the anonymous namespace, because the board's RMTFS
 * adapter calls it. */
extern "C" int fuxi_modem_rmtfs_assign(uint64_t address, uint64_t size, unsigned owners);

namespace {

/* ---- the board's numbers ---- */

/* The SMEM window and the platform registers, the same ones the ADSP bring-up uses. They are the SM8550's, and
 * the modem shares them: the SMEM region, the TCSR mutex, the IPCC and the AOSS mailbox. */
constexpr uint64_t kSmemBase = 0x81d00000ull;
constexpr uint32_t kSmemSize = 0x200000u;
constexpr uint64_t kTcsrMutex = 0x01f43000ull;
constexpr uint32_t kTcsrMutexSize = 0x10000u;
constexpr uint64_t kIpccBase = 0x00408000ull;
constexpr uint32_t kIpccSize = 0x1000u;
/* The always-on processor's window. The board's power controller is at 0xc300000 of 0x400
 * (the CAF live device tree's power-controller@c300000 node; facts/audio/binding.toml's
 * aoss_base is the same value, and the ADSP probe already uses it). */
constexpr uint64_t kAossBase = 0x00c300000ull;
constexpr uint32_t kAossSize = 0x400u;
/* From the device tree and the two driver tables: fuxi-live.dts:29416 (clocks = <&rpmhcc 12>),
 * dt-bindings/clock/qcom,rpmh.h:21 (RPMH_IPA_CLK 12), clk-rpmh.c:412 (DEFINE_CLK_RPMH_BCM(ipa, "IP0")) and
 * tcs.h:68-79 (BCM_TCS_CMD). */
/* The IPA firmware's reserved region: the device tree's ipa_fw_region@9b080000 of 0x10000 (the same region the
 * kernel side maps to watch for the image). */
constexpr uint64_t kIpaFwBase = 0x9b080000ull;
constexpr uint64_t kIpaFwBytes = 0x00010000ull;
constexpr const char *kIpaClockResource = "IP0";
constexpr uint32_t kIpaClockEnable = 0x60000001u;
/* The two Bus Clock Manager resources the IPA paths land on, from drivers/interconnect/qcom/sm8550.c:
 *   bcm_cn0.name = "CN0" lists qhs_ipa and qsm_cfg -> the "config" path (ipa_data-v5.5.c:462-466)
 *   bcm_mc0.name = "MC0" lists ebi              -> the "memory" path (:456-460)
 * Both are keepalive (sm8550.c:1080, :1132) and bcm-voter.c:107-113 votes 1 on each when nothing else asks for
 * bandwidth: the lowest request there is, and it still opens the path. */
constexpr const char *kIpaConfigBcm = "CN0";
constexpr const char *kIpaMemoryBcm = "MC0";
constexpr uint32_t kIpaBcmKeepalive = 0x60004001u;   /* BCM_TCS_CMD(1, 1, 1, 1) */
/* The IPA window constants are gone with the read: see the note in mode 18. */
constexpr uint64_t kRscBase = 0x17a20000ull;
constexpr uint32_t kRscSize = 0x10000u;
constexpr uint32_t kRscTcsOffset = 0xd00u;
constexpr uint32_t kRscSpi = 5u;
constexpr uint32_t kIpccSpi = 229u;
constexpr uint64_t kCmdDbBase = 0x81c60000ull;
constexpr uint32_t kCmdDbSize = 0x20000u;

/* The modem's memory holes, from the SoC's device tree (mpss_region@8a800000 and q6_mpss_dtb_region@9b000000).
 * The first is the modem's own memory and the second holds its device tree blob. */
constexpr uint64_t kModemCarveoutBase = 0x8a800000ull;
constexpr uint64_t kModemCarveoutSize = 0x10800000ull;
constexpr uint64_t kModemDtbCarveoutBase = 0x9b000000ull;
constexpr uint64_t kModemDtbCarveoutSize = 0x80000ull;

/* The modem's SMP2P items and its GLINK items. The GLINK items are the ones every GLINK edge uses (Linux
 * drivers/rpmsg/modem_glink_smem.c): 478 is the 32-byte descriptor, 479 the transmit FIFO and 480 the receive
 * FIFO. The SMP2P items are the modem's own, from the board's device tree (qcom,smp2p-modem). */
constexpr uint16_t kSmp2pOutItem = 0x1ac;
constexpr uint16_t kSmp2pInItem = 0x1b3;
constexpr uint16_t kGlinkDescItem = 478;
constexpr uint16_t kGlinkTxItem = 479;
constexpr uint16_t kGlinkRxItem = 480;
constexpr uint32_t kGlinkFifoBytes = 0x4000;
constexpr uint16_t kModemPid = 1;

/* The AOP message that releases the modem. Linux's q6v5 sends it with the remoteproc's load_state name, which
 * for this remoteproc is "modem". */
constexpr const char *kLoadStateMessage = "{class: image, res: load_state, name: modem, val: on}";

/* The two proxy rails the modem's power domains need. Their names are the ones Linux's rpmhpd driver looks up in
 * the command database (cx.lvl and mss.lvl for the mss remoteproc). */
constexpr const char *kCxRail = "cx.lvl";
constexpr const char *kMssRail = "mss.lvl";

constexpr uint32_t kSpiIrqBase = 32;
constexpr unsigned kRscTcs = 2;
constexpr uint32_t kImageChunk = 256u * 1024u;

constexpr uint32_t kEvSmp2p = 1u << 0;
constexpr uint32_t kEvGlink = 1u << 1;
constexpr uint32_t kEvAop = 1u << 2;
constexpr uint32_t kEvRsc = 1u << 3;

/* The stages, as the report shows them. */
enum {
    kStIdle = 0,
    kStFirmware = 1,   /* the images are open and parsed */
    kStMapped = 2,     /* the windows are mapped */
    kStRails = 3,      /* the proxy rails are voted */
    kStDtb = 4,        /* the device tree blob is authenticated and the modem is reset */
    kStLoaded = 5,     /* the modem image is loaded and the modem is reset */
    kStLoadState = 6,  /* the AOP was told to release the modem */
    kStReady = 7,      /* the modem's ready bits arrived */
    kStLink = 8,       /* the GLINK edge and its channel are up */
    kStUp = 9,
};

/* ---- the owner's state ---- */

struct Window {
    IOMemoryMap *map;
    volatile uint8_t *va;
    uint64_t size;
};

/* A metadata buffer in the low DRAM window: the slice's virtual address, the physical address the
 * secure world is given, and how many bytes the metadata is. */
struct LowMeta {
    volatile uint8_t *va;
    uint64_t phys;
    uint64_t bytes;
};

struct Image {
    void *file;
    uint64_t size;
    QcomMdtImage mdt;
    LowMeta meta;
    IOBufferMemoryDescriptor *metaBuf;
    bool has_meta;
    bool reset;
    uint32_t init_x0, mem_x0;
};

struct Owner {
    Window smem_window, mutex_window, ipcc_window, aoss_window, rsc_window;
    QcomSmem smem;
    QcomSmemPartition part;
    QcomSmp2p smp2p;
    QcomQmp qmp;
    QcomRscLayout layout;
    Image dtb, modem;
    /* The IPA's own firmware: the AP loads it and the secure world releases the block with it. */
    Image ipa;

    uint32_t pending;
    uint32_t rsc_done;
    uint32_t ipa_clock_voted;
    uint32_t ipcc_irqs, rsc_irqs, smp2p_irqs, glink_irqs, aop_irqs;
    uint32_t ipcc_irq_errors;
    uint32_t stage;
    int last_error;

    uint32_t scm_x0, scm_x1, scm_op, scm_pas;
    uint32_t dtb_auth_cookie, modem_auth_cookie;
    uint32_t assign_x0;      /* what the secure world said about the memory assign */
    uint32_t assign_x1;
    uint32_t loaded_segments;
    uint32_t smp2p_ready, smp2p_fatal, smp2p_handover;
    uint32_t qmp_response;
    uint32_t cx_index, mss_index;
    uint32_t cx_addr, mss_addr;
    uint32_t mss_rail_found;   /* 0: the command database has no mss.lvl */
    uint32_t rsc_drv_id;       /* the RSC DRV2 id register, or the forced major version */
    uint32_t pas_supported[2];  /* the secure world's answer for the DTB's and the modem's pas id */
    uint32_t pas_support_x0[2]; /* what it said */
    uint32_t last_tx_again;   /* the link's send-again count the last time it was reported */
    uint32_t last_glink_rx;   /* the GLINK layer's message count the last time it was reported */

    bool smem_ready, smem_locked, ipcc_ready, rsc_ready, glink_started, glink_up, fatal, handover;
    /* The modem's SMP2P entries are dumped once, when they first arrive. */
    bool smp2p_dumped;
    /* Whether the modem's crash reason has already been read, so it is read once and not every second. */
    bool crash_reason_read;
    bool modem_reset, dtb_reset;
};

/* fuxi 2026-11-26: on the heap, not in __bss (8.5 KB): the iOS 17 fileset's kernel __DATA has to end ahead of the retained kext
 * data. Owner is zero-initialised static storage (no constructor runs for it), so a zeroed allocation is the same object. */
static Owner *gOwnerPtr;
Owner *ownerStorage()
{
    if (!gOwnerPtr) gOwnerPtr = static_cast<Owner *>(IOMallocZero(sizeof(Owner)));
    return gOwnerPtr;
}
#define gOwner (*ownerStorage())

void syncStats()
{
    native_fuxi_modem_stats[0] = static_cast<int32_t>(gOwner.stage);
    native_fuxi_modem_stats[1] = gOwner.last_error;
    native_fuxi_modem_stats[2] = static_cast<int32_t>(gOwner.scm_x0);
    native_fuxi_modem_stats[3] = static_cast<int32_t>(gOwner.scm_x1);
    native_fuxi_modem_stats[4] = static_cast<int32_t>(gOwner.smp2p_ready);
    native_fuxi_modem_stats[5] = static_cast<int32_t>(gOwner.smp2p_fatal);
    native_fuxi_modem_stats[6] = static_cast<int32_t>(gOwner.ipcc_irqs);
    native_fuxi_modem_stats[7] = static_cast<int32_t>(gOwner.loaded_segments);
    native_fuxi_modem_stats[8] = static_cast<int32_t>(gOwner.mss_rail_found);
    native_fuxi_modem_stats[9] = static_cast<int32_t>(gOwner.glink_up);
    native_fuxi_modem_stats[12] = static_cast<int32_t>(gOwner.pas_supported[0]);
    native_fuxi_modem_stats[13] = static_cast<int32_t>(gOwner.pas_supported[1]);
    native_fuxi_modem_stats[14] = static_cast<int32_t>(gOwner.pas_support_x0[0]);
    native_fuxi_modem_stats[15] = static_cast<int32_t>(gOwner.pas_support_x0[1]);
    /* The assign's answer rides in the entries-listed and directories-found slots, which only the
       read-only inventory modes use. The runtime path never fills them, and the assign is what the
       runtime path needs to report. */
    native_fuxi_modem_stats[10] = static_cast<int32_t>(gOwner.assign_x0);
    native_fuxi_modem_stats[11] = static_cast<int32_t>(gOwner.assign_x1);
}

void setStage(uint32_t stage)
{
    if (stage > gOwner.stage) gOwner.stage = stage;
    syncStats();
}

/* ---- the secure world ---- */

struct ScmResult {
    int64_t x0;
    uint64_t x1;
};

/* One SMC64 call. The six register values go in as the service's convention says: x0 the function id,
   x1 the argument-type word, and x2..x5 the call's own arguments. The quirk's session register is x6,
   so a call that wants to be resumed carries it there, and x7 is unused. */
ScmResult smcCall(uint32_t svc, uint32_t command, uint32_t arginfo,
                   uint64_t x2, uint64_t x3, uint64_t x4, uint64_t x5)
{
    ScmResult result = {-1, 0};
    unsigned resumes = 0;
    for (unsigned busy = 0; busy < 20; ++busy) {
        uint64_t function = qcom_scm_fn(svc, command), session = 0;
        for (;;) {
            register uint64_t x0 __asm__("x0") = function;
            register uint64_t x1 __asm__("x1") = arginfo;
            register uint64_t r2 __asm__("x2") = x2;
            register uint64_t r3 __asm__("x3") = x3;
            register uint64_t r4 __asm__("x4") = x4;
            register uint64_t r5 __asm__("x5") = x5;
            register uint64_t x6 __asm__("x6") = session;
            register uint64_t x7 __asm__("x7") = 0;
            __asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(r2), "+r"(r3), "+r"(r4), "+r"(r5), "+r"(x6), "+r"(x7)
                             :: "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
            result = {static_cast<int64_t>(x0), x1};
            if (static_cast<int64_t>(x0) != QCOM_SCM_INTERRUPTED || ++resumes > 100000) break;
            function = QCOM_SCM_INTERRUPTED;
            session = x6;
        }
        if (result.x0 != QCOM_SCM_V2_EBUSY) break;
        IOSleep(30);
    }
    gOwner.scm_x0 = static_cast<uint32_t>(result.x0);
    gOwner.scm_x1 = static_cast<uint32_t>(result.x1);
    gOwner.scm_op = command;
    gOwner.scm_pas = static_cast<uint32_t>(x2);
    syncStats();
    return result;
}

/* One SMC64 call to the peripheral authentication service. Its convention puts the PAS id in x2 and
   the call's own arguments in x3..x5. */
ScmResult secureCall(uint32_t command, uint32_t arginfo, uint32_t pas, uint64_t a, uint64_t b, uint64_t c)
{
    return smcCall(QCOM_SCM_SVC_PIL, command, arginfo, pas, a, b, c);
}

void cleanToPoc(const void *start, size_t length)
{
    uint64_t ctr = 0;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const uintptr_t line = static_cast<uintptr_t>(4) << ((ctr >> 16) & 15);
    for (uintptr_t at = reinterpret_cast<uintptr_t>(start) & ~(line - 1);
         at < reinterpret_cast<uintptr_t>(start) + length; at += line)
        __asm__ volatile("dc civac, %0" :: "r"(at) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

/* ---- windows and registers ---- */

bool mapWindow(Window &window, uint64_t base, uint64_t size, IOOptionBits cache = kIOMapInhibitCache)
{
    IODeviceMemory *memory = IODeviceMemory::withRange(base, size);
    window.map = memory ? memory->map(kIOMapAnywhere | cache) : nullptr;
    if (memory) memory->release();
    window.va = window.map ? reinterpret_cast<volatile uint8_t *>(window.map->getVirtualAddress()) : nullptr;
    window.size = window.map ? size : 0;
    return window.va != nullptr;
}

void unmapWindow(Window &window)
{
    if (window.map) window.map->release();
    window = {};
}

uint32_t rd(const Window &window, uint64_t at)
{
    return *reinterpret_cast<volatile uint32_t *>(window.va + at);
}

void wr(const Window &window, uint64_t at, uint32_t value)
{
    *reinterpret_cast<volatile uint32_t *>(window.va + at) = value;
    __asm__ volatile("dsb sy" ::: "memory");
}

void wake(uint32_t bits)
{
    __atomic_fetch_or(&gOwner.pending, bits, __ATOMIC_RELEASE);
    thread_wakeup(reinterpret_cast<event_t>(&gOwner.pending));
}

/* The SMEM hardware mutex: the allocation path must hold it. */
bool lockSmem()
{
    for (unsigned attempt = 0; attempt < 1000; ++attempt) {
        wr(gOwner.mutex_window, 0, 1);
        if (rd(gOwner.mutex_window, 0) == 1) {
            gOwner.smem_locked = true;
            return true;
        }
        IODelay(10);
    }
    return false;
}

void unlockSmem()
{
    if (!gOwner.smem_locked) return;
    wr(gOwner.mutex_window, 0, 0);
    gOwner.smem_locked = false;
}

int allocItem(uint16_t item, uint32_t size)
{
    if (!lockSmem()) return -16;
    const int rc = qcom_smem_alloc(&gOwner.smem, &gOwner.part, item, size);
    unlockSmem();
    return rc == QcomSmemExists ? 0 : rc;
}

volatile uint8_t *item(uint16_t id, uint32_t *size)
{
    uint32_t at = 0, bytes = 0;
    if (qcom_smem_find(&gOwner.smem, &gOwner.part, id, &at, &bytes)) return nullptr;
    if (size) *size = bytes;
    return gOwner.smem_window.va + at;
}

/* The modem's own account of why it stopped. The crash reason lives in SMEM item 421 (the mpss_resource entry
   of Linux's remoteproc: crash_reason_smem 421), and the item holds the reason code and the register state the
   modem saved when it went down. A modem that answered and then went quiet has written something there, and
   that is the only statement of the cause that comes from the modem itself.

   The item is read, never written: the crash reason belongs to the modem. */
void readCrashReason()
{
    if (!gOwner.smem_ready) return;
    uint32_t size = 0;
    volatile uint8_t *data = item(421, &size);
    if (!data) {
        printf("FUXI_MODEM: the modem's crash reason item is not there\n");
        return;
    }
    printf("FUXI_MODEM: the modem's crash reason item is %u bytes:", size);
    printf("\n");
    /* The reason code is the first word (Linux's qcom_smem: the crash reason is the reason code followed by the
       registers). The names Linux gives them are in include/linux/soc/qcom/qmi.h's crash reason list, which the
       port does not carry, so the code is reported as a number. */
    if (size >= 4) printf("FUXI_MODEM: the modem's crash reason code is %u\n", *(volatile uint32_t *)data);
}

/* ---- the doorbells ---- */

}   // namespace (fuxi: the shared-IPCC hooks have C linkage)
extern "C" void fuxi_adsp_ipcc_id(uint32_t id) __attribute__((weak_import));
extern "C" void fuxi_modem_ipcc_id(uint32_t id);
namespace {
extern "C" void fuxi_modem_ipcc_id(uint32_t id)
{
    if (!gOwnerPtr) return;
    uint32_t bits = 0;
    if (id == qcom_ipcc_id(FUXI_IPCC_CLIENT_MPSS, QCOM_IPCC_SIGNAL_SMP2P)) {bits = kEvSmp2p; gOwner.smp2p_irqs++;}
    else if (id == qcom_ipcc_id(FUXI_IPCC_CLIENT_MPSS, QCOM_IPCC_SIGNAL_GLINK_QMP)) {bits = kEvGlink; gOwner.glink_irqs++;}
    else return;
    gOwner.ipcc_irqs++;
    wake(bits);
}

void rscIrq(void *)
{
    if (!gOwnerPtr) return;
    gOwner.rsc_irqs++;
    __atomic_fetch_or(&gOwner.rsc_done, 1u << kRscTcs, __ATOMIC_RELEASE);
    wake(kEvRsc);
}

/* The doorbell that says something is waiting for the modem. The modem's own client is MPSS, not LPASS: the
 * ADSP uses LPASS because that is the ADSP's client. */
void kickGlink(void *)
{
    wr(gOwner.ipcc_window, QCOM_IPCC_SEND, qcom_ipcc_id(FUXI_IPCC_CLIENT_MPSS, QCOM_IPCC_SIGNAL_GLINK_QMP));
}

void kickSmp2p()
{
    wr(gOwner.ipcc_window, QCOM_IPCC_SEND, qcom_ipcc_id(FUXI_IPCC_CLIENT_MPSS, QCOM_IPCC_SIGNAL_SMP2P));
}

void kickAop(void *)
{
    wr(gOwner.ipcc_window, QCOM_IPCC_SEND, qcom_ipcc_id(QCOM_IPCC_CLIENT_AOP, QCOM_IPCC_SIGNAL_GLINK_QMP));
}

/* ---- the images ---- */

int firmwareRead(void *context, uint64_t offset, void *to, size_t length)
{
    return fuxi_adsp_fw_read(context, offset, to, length);
}

/* Reads the .mdt file, which is the file the secure world authenticates the metadata out of. */
int firmwareReadMdt(void *context, uint64_t offset, void *to, size_t length)
{
    return fuxi_adsp_fw_read_mdt(context, offset, to, length);
}

/* Builds the metadata blob for an image: the ELF header followed by the hash segment, both taken out
 * of the .mdt file, which is the form the secure world authenticates (Linux drivers/soc/qcom/
 * mdt_loader.c, gnss_mdt_read_metadata). The joined image of the .bNN pieces has the hash at another
 * offset in another file, and the two are not the same bytes. */
int buildMetadata(Image &image, uint8_t *va, uint64_t bytes)
{
    return image.mdt.mdt_size
        ? gnss_mdt_metadata_from_mdt(&image.mdt, firmwareRead, image.file, firmwareReadMdt, image.file, va, bytes)
        : gnss_mdt_metadata(&image.mdt, firmwareRead, image.file, va, bytes);
}

int openImage(Image &image, const char *path)
{
    image = {};
    int rc = fuxi_adsp_fw_open(path, &image.file, &image.size);
    if (rc) {
        image.file = nullptr;
        return rc;
    }
    rc = gnss_mdt_parse(&image.mdt, image.size, firmwareRead, image.file);
    if (rc) {
        fuxi_adsp_fw_close(image.file);
        image.file = nullptr;
        return -1000 + rc;
    }
    /* The .mdt file is the header part followed by the hash segment, and it is what the secure world
     * authenticates, so its size is recorded and its bytes are read on their own. */
    image.mdt.mdt_size = fuxi_adsp_fw_mdt_size(image.file);
    return 0;
}

void releaseImage(Image &image)
{
    if (image.metaBuf) {
        image.metaBuf->release();
        image.metaBuf = nullptr;
    }
    image.meta = {};
    image.has_meta = false;
    if (image.file) {
        fuxi_adsp_fw_close(image.file);
        image.file = nullptr;
    }
}

/* The page the metadata lives in. Linux wants the metadata's buffer to be physically contiguous, page
 * aligned and not cacheable (drivers/firmware/qcom/qcom_scm.c, qcom_scm_pas_init_image), so the buffer
 * is a whole page and the page is mapped without a cache. */
constexpr uint64_t kMetadataPageBytes = 4096;

/* The metadata's buffer, in a fixed low DRAM window.
 *
 * The window is mapped once, when the modem's sequence starts, and every metadata buffer is a slice of
 * it. The address is fixed and below 4 GiB because upstream's is: Linux takes it from
 * dma_alloc_coherent on the SCM platform device, whose masks default to 32 bits, so upstream's
 * metadata always lands below 4 GiB or the allocation fails (the mainline fuxi port saw -12 and fixed
 * it with CONFIG_ZONE_DMA and CONFIG_ZONE_DMA32, whose only effect is to move the allocation below
 * 4 GiB).
 *
 * A physical mask cannot do this here. XNU's initWithPhysicalMask turns the mask into a highestMask
 * and an alignment, and IOKernelAllocateWithPhysicalRestrict drops any maximum physical address of
 * 0xFFFFFFFF or below to zero and substitutes KMA_LOMEM instead; on arm64 vm_lopage_needed is false
 * (only i386 sets it), so the low-memory request is ignored and the allocation lands wherever it
 * lands. That is why the audio chain's 32-bit mask produced 0x8CFF84000 and the modem's metadata
 * 0x8d39ab000, both above 4 GiB.
 *
 * So the address is fixed, and IODeviceMemory::withRange is the mechanism: the audio chain already
 * proved that recipe on this board (package/FuxiAdspProbe.cpp, probeOwnedPcmSmmu). */
struct LowMetaWindow {
    IOMemoryMap *map;
    volatile uint8_t *va;
    uint64_t size;
    bool mapped;
};

LowMetaWindow gLowMeta;

/* Maps the low DRAM window the metadata lives in. The window has to be outside everything else on the
 * board, and the header holds the list of what it must not touch; the check is here rather than in the
 * header so that it runs on the device, where the port's own windows are known. */
bool mapLowMeta()
{
    if (gLowMeta.mapped) return true;
    const uint64_t base = FUXI_MODEM_LOW_META_BASE;
    const uint64_t size = FUXI_MODEM_LOW_META_SPAN;
    /* The port's own windows and the modem's carveouts are checked here, on the device. The list in the
     * header is the device tree's; these are the ones the port itself maps. */
    if (fuxi_modem_low_meta_overlaps(base, size, kModemCarveoutBase, kModemCarveoutSize) ||
        fuxi_modem_low_meta_overlaps(base, size, kModemDtbCarveoutBase, kModemDtbCarveoutSize) ||
        fuxi_modem_low_meta_overlaps(base, size, FUXI_MODEM_DSM_BASE, FUXI_MODEM_DSM_SIZE)) {
        printf("FUXI_MODEM: the low metadata window at %llx overlaps a region the modem owns\n",
               static_cast<unsigned long long>(base));
        return false;
    }
    /* The kernel's own physical window. The kernel lives above 4 GiB on this board, so a window below
     * 4 GiB cannot be inside it, but the check is made anyway: it costs nothing and it is the check
     * that would catch the window being moved. */
    if (gPhysBase && gPhysBase < base + size && base < gPhysBase + gPhysSize) {
        printf("FUXI_MODEM: the low metadata window at %llx is inside the kernel's physical window\n",
               static_cast<unsigned long long>(base));
        return false;
    }
    IODeviceMemory *memory = IODeviceMemory::withRange(base, size);
    if (!memory) {
        printf("FUXI_MODEM: the low metadata window at %llx could not be described\n",
               static_cast<unsigned long long>(base));
        return false;
    }
    /* kIOMapAnywhere is required: without it the fixed mapping fails silently, which is what the
     * audio chain found (the map() call reports nothing and the page is not there). */
    gLowMeta.map = memory->map(kIOMapAnywhere | kIOMapWriteCombineCache);
    memory->release();
    if (!gLowMeta.map) {
        printf("FUXI_MODEM: the low metadata window at %llx could not be mapped\n",
               static_cast<unsigned long long>(base));
        return false;
    }
    gLowMeta.va = reinterpret_cast<volatile uint8_t *>(gLowMeta.map->getVirtualAddress());
    gLowMeta.size = size;
    gLowMeta.mapped = gLowMeta.va != nullptr;
    if (!gLowMeta.mapped) {
        gLowMeta.map->release();
        gLowMeta.map = nullptr;
        printf("FUXI_MODEM: the low metadata window at %llx mapped to nothing\n",
               static_cast<unsigned long long>(base));
        return false;
    }
    /* The whole window is zeroed before anything is put in it, so a slice that is not written is still
     * zero, which is what the secure world expects for the part of the page the metadata does not
     * reach. */
    for (uint64_t i = 0; i < size; ++i) gLowMeta.va[i] = 0;
    __asm__ volatile("dsb sy" ::: "memory");
    printf("FUXI_MODEM: the low metadata window is %llx of %llu bytes, below 4 GiB\n",
           static_cast<unsigned long long>(base), static_cast<unsigned long long>(size));
    return true;
}

/* A metadata buffer in the low window. It is a slice of the mapped window, so its address is the
 * window's address plus the slice's offset, and it is the address the secure world is given.
   The caller fills it and cleans it to the point of coherency before the call. */
bool allocLowMeta(unsigned which, uint64_t bytes, LowMeta &out)
{
    if (!mapLowMeta()) return false;
    if (!fuxi_modem_low_meta_fits(which, bytes)) {
        printf("FUXI_MODEM: a metadata of %llu bytes does not fit the window's slot\n",
               static_cast<unsigned long long>(bytes));
        return false;
    }
    out.va = gLowMeta.va + fuxi_modem_low_meta_offset(which);
    out.phys = fuxi_modem_low_meta_address(which);
    out.bytes = bytes;
    return true;
}

/* A metadata buffer for the diagnostics. Every attempt needs a fresh buffer, because the secure world
   may write into it, and the diagnostics make their attempts one after another, so the window's blob
   slot is zeroed before each one. */
bool allocDiagnosticMeta(Image &image, uint64_t bytes)
{
    if (!allocLowMeta(FuxiModemLowMetaDtb, bytes, image.meta)) return false;
    image.has_meta = true;
    const uint64_t occupied = fuxi_modem_low_meta_occupied(bytes);
    for (uint64_t i = 0; i < occupied; ++i) image.meta.va[i] = 0;
    return true;
}

/* A page of memory the secure world can read: physically contiguous and page aligned.
   The caller fills it and cleans it to the point of coherency before the call.

   The page is not mapped without a cache. Upstream's own allocation is dma_alloc_coherent, which on
   ARM64 is cacheable but coherent, and it cleans nothing: the coherence is the DMA API's job. The
   port's equivalent of that coherence is the cleanToPoc the caller does. The uncacheable mapping
   (kIOMapInhibitCache, which becomes MAP_MEM_IO and VM_WIMG_IO) was tried on the device on
   2026-11-20 and the modem's thread never got past the allocation, so it is not used. */
IOBufferMemoryDescriptor *allocSecurePage()
{
    IOBufferMemoryDescriptor *buffer = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task, static_cast<IOOptionBits>(kIODirectionInOut) |
                         static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
        kMetadataPageBytes, 0xfffffffffffff000ull);
    if (!buffer || buffer->prepare() != kIOReturnSuccess) {
        if (buffer) buffer->release();
        return nullptr;
    }
    uint8_t *va = static_cast<uint8_t *>(buffer->getBytesNoCopy());
    if (!va) {
        buffer->release();
        return nullptr;
    }
    bzero(va, static_cast<size_t>(kMetadataPageBytes));
    return buffer;
}

/* Hands the metadata to the secure world and, for a relocatable image, tells it where the image will live.
 * The metadata buffer has to be in memory the secure world can read, so it is a physically contiguous
 * allocation cleaned to the point of coherency before the call. */
/* Tells the secure world where the metadata lives and, for a relocatable image, where the image will live.
   It stops short of the reset on purpose: Linux's gnss_mdt_pas_load does the metadata and the segment load
   and leaves "authentication of the segments done by a separate call", so the reset belongs after the
   segments are in the carveout, not before. The caller does that call.

   The metadata lives in a fixed low DRAM window, below 4 GiB, because upstream's does: Linux takes the
   metadata's address from dma_alloc_coherent on the SCM platform device, whose masks default to 32
   bits, so upstream's metadata always lands below 4 GiB or the allocation fails. The window's
   reasoning is in FuxiModemLowMeta.h.

   The buffer is page aligned and the rest of the page is zero, which Linux also asks for
   (drivers/firmware/qcom/qcom_scm.c, qcom_scm_pas_init_image: "During the scm call memory protection
   will be enabled for the meta data blob, so make sure it's physically contiguous, 4K aligned and
   non-cachable to avoid XPU violations"). The page is mapped write-combined rather than uncacheable:
   the uncacheable mapping hung the modem's thread on the device on 2026-11-20, and the write-combined
   one is what the audio chain proved on this board. */
void copyWc(volatile uint8_t *dst, const uint8_t *src, size_t n);
void zeroWc(volatile uint8_t *dst, size_t n);

int authenticateHeader(Image &image, uint32_t pas, uint64_t base, unsigned which)
{
    const uint64_t bytes = gnss_mdt_metadata_size(&image.mdt);
    if (!bytes) return -5;
    const uint64_t occupied = (bytes + 0xfffull) & ~0xfffull;
    // Place PAS metadata below 4 GiB in unused tail of cdsp_region (0x9c900000..0x9e900000; RMTFS uses 0x9c900000..0x9cb80000).
    constexpr uint64_t kCdspMetaBase = 0x9cc00000ull;
    const uint64_t phys = kCdspMetaBase + (which == FuxiModemLowMetaDtb ? 0x0000ull : 0x4000ull);
    uint8_t *tmp = static_cast<uint8_t *>(IOMallocData(occupied));
    if (!tmp) return -12;
    bzero(tmp, static_cast<size_t>(occupied));
    if (buildMetadata(image, tmp, bytes)) { IOFreeData(tmp, occupied); return -5; }
    Window metaWin = {};
    if (!mapWindow(metaWin, phys, occupied, kIOMapWriteCombineCache)) { IOFreeData(tmp, occupied); return -12; }
    copyWc(metaWin.va, tmp, static_cast<size_t>(occupied));
    __asm__ volatile("dsb sy" ::: "memory");
    IOFreeData(tmp, occupied);
    unmapWindow(metaWin);
    image.meta.va = nullptr;
    image.meta.phys = phys;
    image.meta.bytes = occupied;
    image.has_meta = true;
    printf("FUXI_MODEM: the metadata is %llu bytes at %llx, hash %d, %s, from the %s\n",
           static_cast<unsigned long long>(bytes), static_cast<unsigned long long>(phys),
           image.mdt.hash, image.mdt.relocatable ? "relocatable" : "fixed",
           image.mdt.mdt_size ? "mdt file" : "joined image");

    unsigned steps[FuxiModemPasStepCount];
    const unsigned count = fuxi_modem_pas_header_steps(image.mdt.relocatable ? 1 : 0, steps, FuxiModemPasStepCount);
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t command = fuxi_modem_pas_command(steps[i]);
        const uint32_t arginfo = fuxi_modem_pas_arginfo(steps[i]);
        ScmResult result = {-1, 0};
        if (steps[i] == FuxiModemPasInitImage)
            result = secureCall(command, arginfo, pas, phys, 0, 0);
        else if (steps[i] == FuxiModemPasMemSetup)
            result = secureCall(command, arginfo, pas, base, gnss_mdt_span(&image.mdt), 0);
        else
            result = secureCall(command, arginfo, pas, 0, 0, 0);
        if (steps[i] == FuxiModemPasInitImage) image.init_x0 = static_cast<uint32_t>(result.x0);
        if (steps[i] == FuxiModemPasMemSetup) image.mem_x0 = static_cast<uint32_t>(result.x0);
        printf("FUXI_MODEM: pas %u step %u answers %u/%u\n", pas, steps[i],
               static_cast<uint32_t>(result.x0), static_cast<uint32_t>(result.x1));
        if (!fuxi_modem_scm_ok(result.x0, result.x1)) return -1;
    }
    return 0;
}

/* Copies the image's loadable segments into the carveout. The segments are placed by the same rule the MDT
 * layer uses, so an image that does not fit is refused rather than truncated. */
void copyWc(volatile uint8_t *dst, const uint8_t *src, size_t n)
{
    size_t i = 0;
    if (((reinterpret_cast<uintptr_t>(dst) | reinterpret_cast<uintptr_t>(src)) & 7u) == 0) {
        for (; i + 8 <= n; i += 8) {
            uint64_t v;
            memcpy(&v, src + i, 8);
            *reinterpret_cast<volatile uint64_t *>(dst + i) = v;
        }
    }
    for (; i < n; ++i) dst[i] = src[i];
}
void zeroWc(volatile uint8_t *dst, size_t n)
{
    size_t i = 0;
    while (i < n && ((reinterpret_cast<uintptr_t>(dst + i)) & 7u)) { dst[i++] = 0; }
    for (; i + 8 <= n; i += 8) *reinterpret_cast<volatile uint64_t *>(dst + i) = 0;
    for (; i < n; ++i) dst[i] = 0;
}

int loadSegments(Image &image, uint64_t base, uint64_t region_size)
{
    Window region = {};
    if (!mapWindow(region, base, region_size, kIOMapWriteCombineCache)) return -12;
    uint8_t *bounce = static_cast<uint8_t *>(IOMallocData(kImageChunk));
    int rc = bounce ? 0 : -12;
    for (unsigned index = 0; !rc && index < image.mdt.count; ++index) {
        const QcomMdtSegment &segment = image.mdt.segment[index];
        if (!segment.load) continue;
        uint64_t offset = 0;
        if (gnss_mdt_place(&image.mdt, index, base, region_size, &offset)) {
            rc = -7;
            break;
        }
        volatile uint8_t *to = region.va + offset;
        for (uint64_t done = 0; !rc && done < segment.file_size;) {
            const size_t chunk = segment.file_size - done < kImageChunk ? static_cast<size_t>(segment.file_size - done)
                                                                         : kImageChunk;
            if (fuxi_adsp_fw_read(image.file, segment.file_offset + done, bounce, chunk)) {
                rc = -5;
                break;
            }
            copyWc(to + done, bounce, chunk);
            done += chunk;
        }
        if (!rc && segment.memory_size > segment.file_size)
            zeroWc(to + segment.file_size, static_cast<size_t>(segment.memory_size - segment.file_size));
        if (!rc) ++gOwner.loaded_segments;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    if (bounce) IOFreeData(bounce, kImageChunk);
    unmapWindow(region);
    syncStats();
    return rc;
}

void shutdownModem(bool dtb, bool modem)
{
    if (modem && gOwner.modem.reset) {
        (void)secureCall(QCOM_SCM_PAS_SHUTDOWN, qcom_scm_args(1, 0, 0, 0), fuxi_modem_pas_id(FuxiModemPasImageModem), 0, 0, 0);
        gOwner.modem.reset = false;
    }
    if (dtb && gOwner.dtb.reset) {
        (void)secureCall(QCOM_SCM_PAS_SHUTDOWN, qcom_scm_args(1, 0, 0, 0), fuxi_modem_pas_id(FuxiModemPasImageDtb), 0, 0, 0);
        gOwner.dtb.reset = false;
    }
}


bool readCmdDb(uint8_t *copy);

/* The whole command database, entry by entry: the resource name, the RPMh address the vote goes to, and the levels
 * the resource takes (its aux data). Read only: it maps the database, copies it and prints. It is here because the
 * IPA's clock and its three interconnect paths are voted through this table and their names have to be read off the
 * board rather than guessed. */
int dumpCmdDb()
{
    struct CmdDbCopy {
        uint8_t *bytes;
        uint32_t bytes_size;
        explicit CmdDbCopy(uint32_t size) : bytes(static_cast<uint8_t *>(IOMallocData(size))), bytes_size(size) {}
        ~CmdDbCopy() { if (bytes) IOFreeData(bytes, bytes_size); }
    } copy(kCmdDbSize);
    if (!copy.bytes || !readCmdDb(copy.bytes)) {
        printf("FUXI_MODEM: the command database cannot be read\n");
        return -1;
    }
    const uint8_t *db = copy.bytes;
    const uint32_t magic = (uint32_t)db[4] | (uint32_t)db[5] << 8 | (uint32_t)db[6] << 16 | (uint32_t)db[7] << 24;
    printf("FUXI_MODEM: the command database magic %#010x, %u bytes at %#llx\n", magic, kCmdDbSize, kCmdDbBase);
    if (magic != 0x0c0330dbu) {
        printf("FUXI_MODEM: not a command database\n");
        return -2;
    }
    unsigned total = 0;
    for (unsigned slave_index = 0; slave_index < 8; ++slave_index) {
        const uint8_t *slave = db + 8 + 16 * slave_index;
        const unsigned id = (unsigned)slave[0] | (unsigned)slave[1] << 8;
        if (!id) break;
        const unsigned heads = 144u + ((unsigned)slave[2] | (unsigned)slave[3] << 8);
        const unsigned data = 144u + ((unsigned)slave[4] | (unsigned)slave[5] << 8);
        const unsigned count = (unsigned)slave[6] | (unsigned)slave[7] << 8;
        printf("FUXI_MODEM: cmd-db slave %u (id %u) holds %u entries\n", slave_index, id, count);
        for (unsigned e = 0; e < count; ++e) {
            const uint8_t *entry = db + heads + 24u * e;
            char name[9];
            for (unsigned i = 0; i < 8; ++i) {
                const uint8_t c = entry[i];
                name[i] = (c >= 32u && c < 127u) ? static_cast<char>(c) : '.';
            }
            name[8] = 0;
            const uint32_t address = (uint32_t)entry[16] | (uint32_t)entry[17] << 8 | (uint32_t)entry[18] << 16 |
                                     (uint32_t)entry[19] << 24;
            const unsigned aux_length = (unsigned)entry[20] | (unsigned)entry[21] << 8;
            const unsigned aux_offset = (unsigned)entry[22] | (unsigned)entry[23] << 8;
            printf("FUXI_MODEM: cmd-db %-8s address %#010x levels", name, address);
            for (unsigned l = 0; l + 1 < aux_length && l < 16u; l += 2) {
                const unsigned level = (unsigned)db[data + aux_offset + l] | (unsigned)db[data + aux_offset + l + 1] << 8;
                printf(" %u", level);
            }
            printf("\n");
            ++total;
        }
    }
    printf("FUXI_MODEM: the command database holds %u entries\n", total);
    return 0;
}

/* ---- the RPMh proxy votes ---- */

uint32_t waitEvents(uint32_t ms);
void serviceEvents(uint32_t bits);

bool readCmdDb(uint8_t *copy)
{
    Window db = {};
    if (!mapWindow(db, kCmdDbBase, kCmdDbSize)) return false;
    for (uint64_t at = 0; at < kCmdDbSize; at += 4) {
        const uint32_t word = rd(db, at);
        memcpy(copy + at, &word, 4);
    }
    unmapWindow(db);
    return true;
}

/* Votes the two rails the modem's power domains need. The command database on this board is known to hold cx.lvl;
 * mss.lvl is looked up at run time and its absence is reported rather than assumed. */
bool rscTcsComplete(unsigned cmdCount)
{
    const uint32_t tcsBit = 1u << kRscTcs;
    if (rd(gOwner.rsc_window, kRscTcsOffset + gOwner.layout.irq_status) & tcsBit) return true;
    const uint32_t base = gOwner.layout.tcs_stride * kRscTcs;
    if (!(rd(gOwner.rsc_window, kRscTcsOffset + base + gOwner.layout.status) & 1u)) return false;
    const uint32_t cmdStatusOff = gOwner.layout.cmd_data + 4u;
    for (unsigned c = 0; c < cmdCount; ++c) {
        const uint32_t cmdBase = base + gOwner.layout.cmd_stride * c;
        if (!(rd(gOwner.rsc_window, kRscTcsOffset + cmdBase + cmdStatusOff) & (1u << 16))) return false;
    }
    return cmdCount > 0;
}

int voteRails()
{
    if (!gOwner.rsc_window.va) return -1;
    struct CmdDbCopy {
        uint8_t *bytes;
        uint32_t bytes_size;
        explicit CmdDbCopy(uint32_t size) : bytes(static_cast<uint8_t *>(IOMallocData(size))), bytes_size(size) {}
        ~CmdDbCopy() { if (bytes) IOFreeData(bytes, bytes_size); }
    } copy(kCmdDbSize);
    if (!copy.bytes || !readCmdDb(copy.bytes)) return -2;

    QcomRpmhResource cx = {}, mss = {};
    uint32_t cx_index = 0, mss_index = 0;
    if (qcom_cmd_db_find(copy.bytes, kCmdDbSize, kCxRail, &cx)) return -2;
    if (qcom_cmd_db_find(copy.bytes, kCmdDbSize, kMssRail, &mss)) {
        /* The modem's own rail is not in this board's command database.  That is a fact about the board, not a
         * reason to guess: the vote below goes out for the rails that are there and the missing one is reported. */
        gOwner.mss_rail_found = 0;
        printf("FUXI_MODEM: %s is not in this board's command database\n", kMssRail);
    } else {
        gOwner.mss_rail_found = 1;
    }
    /* The corner is the highest one, which is what Linux votes: its sm8550_mpss_resource
     * carries no performance state, so it asks for INT_MAX and rpmhpd steps back one entry
     * from the end. The helper that says so is the one the host test pins. A rail with no
     * levels has no corner to vote, so the vote is refused rather than sent as zero. */
    if (!cx.level_count) return -2;
    cx_index = fuxi_rpmh_highest_corner(&cx);
    if (gOwner.mss_rail_found) {
        if (!mss.level_count) return -2;
        mss_index = fuxi_rpmh_highest_corner(&mss);
    }

    gOwner.cx_index = cx_index;
    gOwner.cx_addr = cx.address;
    gOwner.mss_index = mss_index;
    gOwner.mss_addr = mss.address;

    uint32_t addresses[2], values[2];
    unsigned count = 0;
    addresses[count] = cx.address;
    values[count++] = cx_index;
    if (gOwner.mss_rail_found) {
        addresses[count] = mss.address;
        values[count++] = mss_index;
    }
    AppsSmmuLock tcsOwner;
    if (!tcsOwner.ready()) return -11;
    QcomRpmhWrite writes[16];
    const unsigned written = qcom_rpmh_active_request(&gOwner.layout, kRscTcs, addresses, values, count, writes, 16);
    if (!written) return -22;

    // Shared TCS 2 must NOT enable RSC_DRV_IRQ_ENABLE bit 2 (AdspProbe owns SPI 5 and only clears TCS 1).
    for (unsigned i = 0; i < written; ++i)
        wr(gOwner.rsc_window, kRscTcsOffset + writes[i].offset, writes[i].value);

    bool done = rscTcsComplete(count);
    for (unsigned tries = 0; !done && tries < 100; ++tries) {
        IOSleep(1);
        done = rscTcsComplete(count);
    }
    const unsigned finish = qcom_rpmh_finish(&gOwner.layout, kRscTcs, writes, 16);
    for (unsigned i = 0; i < finish; ++i)
        wr(gOwner.rsc_window, kRscTcsOffset + writes[i].offset, writes[i].value);
    printf("FUXI_MODEM: proxy rails vote %s (cx=%u mss=%u)\n", done ? "completed" : "timed out", cx_index, mss_index);
    return done ? 0 : -5;
}


/* The IPA's core clock, and the read that was hanging before it.
 *
 * The device tree gives the IPA node clocks = <&rpmhcc 12> (fuxi-live.dts:29416; the mainline DTB agrees: the
 * provider is qcom,kalama-rpmh-clk, index 12). Index 12 of that controller is RPMH_IPA_CLK
 * (dt-bindings/clock/qcom,rpmh.h:21), and clk-rpmh.c:412 defines it as DEFINE_CLK_RPMH_BCM(ipa, "IP0") -- so the
 * vote goes to the command database's IP0 resource, which this board has at 0x50040.
 *
 * A BCM clock votes a command word and not a level: clk-rpmh.c:271 sends BCM_TCS_CMD(1, enable, 0, 1), and with
 * tcs.h:68-79 that is commit bit 30 | valid bit 29 | vote_y 1 = 0x60000001.
 *
 * Nothing here is guessed: each of those four facts is a line in a file on this machine. */
int voteIpaClock()
{
    if (!gOwner.rsc_window.va) return -1;
    struct CmdDbCopy {
        uint8_t *bytes;
        uint32_t bytes_size;
        explicit CmdDbCopy(uint32_t size) : bytes(static_cast<uint8_t *>(IOMallocData(size))), bytes_size(size) {}
        ~CmdDbCopy() { if (bytes) IOFreeData(bytes, bytes_size); }
    } copy(kCmdDbSize);
    if (!copy.bytes || !readCmdDb(copy.bytes)) return -2;
    QcomRpmhResource ipa = {}, config = {}, memory = {};
    if (qcom_cmd_db_find(copy.bytes, kCmdDbSize, kIpaClockResource, &ipa) ||
        qcom_cmd_db_find(copy.bytes, kCmdDbSize, kIpaConfigBcm, &config) ||
        qcom_cmd_db_find(copy.bytes, kCmdDbSize, kIpaMemoryBcm, &memory)) {
        printf("FUXI_MODEM: the ipa power resources are not all in this board command database\n");
        return -3;
    }
    printf("FUXI_MODEM: the ipa power: clock %s at %#010x, paths %s at %#010x and %s at %#010x\n",
           kIpaClockResource, ipa.address, kIpaConfigBcm, config.address, kIpaMemoryBcm, memory.address);
    /* The reference order is the interconnects first, the clock second (ipa_power.c:100-104), and all three fit in
       one TCS (qcom_rpmh_active_request takes up to four commands). */
    const uint32_t addresses[3] = {config.address, memory.address, ipa.address};
    const uint32_t values[3] = {kIpaBcmKeepalive, kIpaBcmKeepalive, kIpaClockEnable};
    QcomRpmhWrite writes[16];
    const unsigned written = qcom_rpmh_active_request(&gOwner.layout, kRscTcs, addresses, values, 3, writes, 16);
    if (!written) return -4;
    const uint32_t irq_enable = rd(gOwner.rsc_window, kRscTcsOffset) | (1u << kRscTcs);
    wr(gOwner.rsc_window, kRscTcsOffset, irq_enable);
    __atomic_store_n(&gOwner.rsc_done, 0, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < written; ++i) wr(gOwner.rsc_window, kRscTcsOffset + writes[i].offset, writes[i].value);
    uint64_t deadline = 0;
    clock_interval_to_deadline(100, kMillisecondScale, &deadline);
    while (!(__atomic_load_n(&gOwner.rsc_done, __ATOMIC_ACQUIRE) & (1u << kRscTcs)) && mach_absolute_time() < deadline)
        serviceEvents(waitEvents(20));
    bool done = (__atomic_load_n(&gOwner.rsc_done, __ATOMIC_ACQUIRE) & (1u << kRscTcs)) != 0;
    if (!done && (rd(gOwner.rsc_window, kRscTcsOffset + gOwner.layout.irq_status) & (1u << kRscTcs))) done = true;
    const unsigned finish = qcom_rpmh_finish(&gOwner.layout, kRscTcs, writes, 16);
    for (unsigned i = 0; i < finish; ++i) wr(gOwner.rsc_window, kRscTcsOffset + writes[i].offset, writes[i].value);
    gOwner.ipa_clock_voted = done ? 1u : 2u;
    printf("FUXI_MODEM: the ipa power vote %s (interconnects %s and %s, clock %s)\n", done ? "completed" : "did NOT complete", kIpaConfigBcm, kIpaMemoryBcm, kIpaClockResource);
    return done ? 0 : -5;
}

/* Waits for the owner to be woken. The pending bits are taken out of the word, so a bit that arrives during the
 * service is not lost. The timeout is the upper bound on the wait, not a delay: the interrupt handlers wake the
 * owner as soon as something happens. */
uint32_t waitEvents(uint32_t ms)
{
    uint32_t bits = __atomic_exchange_n(&gOwner.pending, 0, __ATOMIC_ACQ_REL);
    if (bits) return bits;
    /* fuxi 2026-11-27: the old body asserted the wait and cleared it without ever blocking, so the thread spun:
     * fuxi-modem held one E core at 100% for the whole boot (zz-fuxi-ktop). The wait is asserted first, the bits are
     * looked at again (a doorbell between the first look and the assert still wakes the event, and one before it is
     * seen here), and only then does the thread block, until the doorbell or the timeout. */
    if (assert_wait_timeout(reinterpret_cast<event_t>(&gOwner.pending), THREAD_UNINT, ms, kMillisecondScale) == THREAD_WAITING) {
        bits = __atomic_exchange_n(&gOwner.pending, 0, __ATOMIC_ACQ_REL);
        if (bits) {
            clear_wait(current_thread(), THREAD_AWAKENED);
            return bits;
        }
        (void)thread_block(THREAD_CONTINUE_NULL);
    }
    return __atomic_exchange_n(&gOwner.pending, 0, __ATOMIC_ACQ_REL);
}

void serviceEvents(uint32_t bits);

void serviceSmp2p()
{
    if (!gOwner.smp2p.in) {
        if (volatile uint8_t *in = item(kSmp2pInItem, nullptr)) {
            gOwner.smp2p.in = reinterpret_cast<volatile uint32_t *>(in);
            kickSmp2p();
        }
        return;
    }
    uint32_t value = 0, changed = 0;
    if (qcom_smp2p_service(&gOwner.smp2p, "slave-kernel", &value, &changed)) kickSmp2p();
    gOwner.smp2p_ready = value;
    /* The modem's fatal bit is bit 0 and its ready bit is bit 1, the same numbering the ADSP uses on the same
     * kind of SMP2P pair. */
    if (value & 0x1u) gOwner.fatal = true;
    if (value & 0x2u) gOwner.smp2p_ready = 1;
    if (value & 0x4u) gOwner.handover = true;
    syncStats();
}

void serviceEvents(uint32_t bits)
{
    if (bits & kEvRsc) (void)0;
    if (bits & (kEvSmp2p | kEvGlink)) serviceSmp2p();
    /* The GLINK itself belongs to the adapter in the component now, and the adapter's poll runs it. */
}

/* ---- the steps ---- */

int stepFirmware()
{
    int rc = openImage(gOwner.dtb, "modem:modem_dtb");
    if (rc) {
        printf("FUXI_MODEM: the modem device tree blob is not there (%d)\n", rc);
        return rc;
    }
    rc = openImage(gOwner.modem, "modem:modem");
    if (rc) {
        printf("FUXI_MODEM: the modem image is not there (%d)\n", rc);
        return rc;
    }
    /* The shape of each image, because the secure world may refuse one of them and the reason is
     * not in its answer. The counts, the header size and the relocatable flag are what decide which
     * steps the image gets, and the metadata's size and address are what the secure world looks at. */
    const Image *const images[2] = {&gOwner.dtb, &gOwner.modem};
    const char *const names[2] = {"dtb", "image"};
    for (unsigned i = 0; i < 2; ++i) {
        const QcomMdtImage *mdt = &images[i]->mdt;
        printf("FUXI_MODEM: the %s has %u segments, a %llu byte header, hash %d, %s, "
               "a %llu byte file, a %llu byte span, %llu to %llu\n",
               names[i], mdt->count, static_cast<unsigned long long>(mdt->header_size), mdt->hash,
               mdt->relocatable ? "relocatable" : "fixed",
               static_cast<unsigned long long>(mdt->file_size),
               static_cast<unsigned long long>(gnss_mdt_span(mdt)),
               static_cast<unsigned long long>(mdt->min_address),
               static_cast<unsigned long long>(mdt->max_address));
    }
    setStage(kStFirmware);
    return 0;
}

int stepMap()
{
    if (!mapWindow(gOwner.smem_window, kSmemBase, kSmemSize)) return -12;
    if (!mapWindow(gOwner.mutex_window, kTcsrMutex, kTcsrMutexSize)) return -12;
    if (!mapWindow(gOwner.ipcc_window, kIpccBase, kIpccSize)) return -12;
    if (!mapWindow(gOwner.aoss_window, kAossBase, kAossSize)) return -12;
    if (!mapWindow(gOwner.rsc_window, kRscBase, kRscSize)) return -12;
    /* The windows as they were mapped, so a fault in one of them can be told apart from a fault
     * in what is read out of it. The always-on processor's window is the one the mailbox lives
     * in, and it is the one the modem's handshake needs. */
    printf("FUXI_MODEM: the shared memory window is at %p of %llu bytes\n",
           (const void *)(const uintptr_t)gOwner.smem_window.va, (unsigned long long)gOwner.smem_window.size);
    printf("FUXI_MODEM: the interrupt window is at %p of %llu bytes\n",
           (const void *)(const uintptr_t)gOwner.ipcc_window.va, (unsigned long long)gOwner.ipcc_window.size);
    printf("FUXI_MODEM: the always-on processor's window is at %p of %llu bytes\n",
           (const void *)(const uintptr_t)gOwner.aoss_window.va, (unsigned long long)gOwner.aoss_window.size);
    printf("FUXI_MODEM: the resource's window is at %p of %llu bytes\n",
           (const void *)(const uintptr_t)gOwner.rsc_window.va, (unsigned long long)gOwner.rsc_window.size);
    gOwner.smem.base = gOwner.smem_window.va;
    gOwner.smem.size = kSmemSize;
    /* The modem's partition is the one shared with the modem itself: local pid 0, remote pid 1. */
    if (qcom_smem_partition(&gOwner.smem, QCOM_SMEM_HOST_APPS, kModemPid, &gOwner.part)) return -2;
    gOwner.smem_ready = true;
    setStage(kStMapped);
    return 0;
}

int stepIpaFirmware();   /* defined with the other PAS steps, below */

int stepRails()
{
    /* The RSC's own register layout: the id register says which major version it is, and the version moved the
     * TCS registers.  The DRV2 id register reads zero on this board, so the major version is forced to 3
     * rather than let the zero choose the version 2 layout: with that layout the TCS registers sit at the
     * wrong offsets and the request never completes.  The ADSP bring-up reads the same window and found
     * the same zero, so the fallback is the one the hardware is known to need. */
    const uint32_t drv_id = rd(gOwner.rsc_window, 0);
    gOwner.rsc_drv_id = fuxi_rsc_drv_id(drv_id);
    gOwner.layout = fuxi_rsc_layout(drv_id);
    const int rc = voteRails();
    if (rc) {
        printf("FUXI_MODEM: the proxy rails could not be voted (%d)\n", rc);
        return rc;
    }
    // Skip voteIpaClock() for GNSS-only bringup: IPA is cellular-only and voting MC0=1 clobbers CpuFreqProbe's DDR bandwidth.
    setStage(kStRails);
    return 0;
}

/* The memory-ownership step: the modem's DSM region is handed from the hypervisor's own owner to the
 * modem's MSA before the modem is started at all.
 *
 * This is the one structural difference between the ADSP's path and the modem's, and the ADSP's path
 * does not have it: Linux drivers/remoteproc/qcom_q6v5_pas.c, sm8550_mpss_resource, carries
 * region_assign_idx 2, region_assign_count 1 and region_assign_vmid QCOM_SCM_VMID_MSS_MSA, while the
 * ADSP's entry carries no region_assign_idx. Linux runs it in the probe, after the memory regions are
 * resolved and before any PAS call, so that is where it goes here too.
 *
 * The call is the memory-protection service, not the peripheral authentication service, and it takes
 * seven arguments. Seven arguments do not fit in SMC64's registers the way the PAS calls do, so
 * upstream's transport (drivers/firmware/qcom/qcom_scm-smc.c) puts the first three in x2..x4 and the
 * rest in a separate block whose address is what x5 carries. */
int stepAssign()
{
    printf("FUXI_MODEM: the assign starts\n");
    const unsigned src_count = 1, dest_count = 1;
    const uint64_t block_bytes = fuxi_modem_assign_block_size(src_count, dest_count);
    const uint64_t ext_bytes = FUXI_MODEM_ASSIGN_EXT_SIZE;

    /* One allocation holds both blocks: the assignment's own block and the external arguments. They
     * are separate because the secure world reads the external block by address, and the assignment
     * block's parts have to start on 64-byte boundaries. */
    const uint64_t total = block_bytes + ext_bytes;
    if (total > kMetadataPageBytes) return -5;
    IOBufferMemoryDescriptor *buffer = allocSecurePage();
    if (!buffer) return -12;
    uint8_t *va = static_cast<uint8_t *>(buffer->getBytesNoCopy());
    if (!va) {
        buffer->release();
        return -5;
    }
    printf("FUXI_MODEM: the assign has its page\n");

    const uint64_t base = buffer->getPhysicalSegment(0, nullptr, kIOMemoryMapperNone);
    uint8_t *block = va;
    uint8_t *ext = va + block_bytes;

    /* The memory-to-map record: the region's address and its size. It is the second part of the
     * assignment block, and the secure world is given its address. */
    const uint64_t map_offset = fuxi_modem_assign_mem_map_offset(src_count);
    const uint64_t mem_to_map_phys = base + map_offset;
    const uint64_t dest_offset = fuxi_modem_assign_perm_offset(src_count, dest_count);
    const uint64_t dest_phys = base + dest_offset;
    const uint64_t src_size = (uint64_t)src_count * FUXI_MODEM_ASSIGN_SRC_ENTRY;
    const uint64_t dest_size = (uint64_t)dest_count * FUXI_MODEM_ASSIGN_PERM_SIZE;

    fuxi_modem_assign_write_block(block, FUXI_MODEM_DSM_BASE, FUXI_MODEM_DSM_SIZE,
                                  FUXI_MODEM_VMID_HLOS, FUXI_MODEM_VMID_MSS_MSA, FUXI_MODEM_PERM_RW);
    fuxi_modem_assign_write_ext(ext, src_size, dest_phys, dest_size);
    printf("FUXI_MODEM: the assign has written its blocks\n");
    cleanToPoc(va, static_cast<size_t>(total));
    printf("FUXI_MODEM: the assign has cleaned its page\n");

    printf("FUXI_MODEM: the assign hands %llx of %llu bytes from vmid %u to vmid %u, the block is at %llx\n",
           static_cast<unsigned long long>(FUXI_MODEM_DSM_BASE),
           static_cast<unsigned long long>(FUXI_MODEM_DSM_SIZE),
           FUXI_MODEM_VMID_HLOS, FUXI_MODEM_VMID_MSS_MSA, static_cast<unsigned long long>(base));

    const uint64_t ext_phys = base + block_bytes;
    const ScmResult result = smcCall(FUXI_MODEM_MP_SVC, FUXI_MODEM_MP_ASSIGN, fuxi_modem_assign_arginfo(),
                                     mem_to_map_phys, FUXI_MODEM_ASSIGN_MEM_MAP_SIZE, base, ext_phys);
    gOwner.assign_x0 = gOwner.scm_x0;
    gOwner.assign_x1 = gOwner.scm_x1;
    buffer->release();
    printf("FUXI_MODEM: the assign's answer is %u/%u\n", gOwner.scm_x0, gOwner.scm_x1);
    if (!fuxi_modem_scm_ok(result.x0, result.x1)) {
        printf("FUXI_MODEM: the assign was refused (scm %u/%u)\n", gOwner.scm_x0, gOwner.scm_x1);
        return -3;
    }
    return 0;
}

/* The device tree blob first, then the modem image, as Linux does.
 *
 * Linux splits this into two phases and the port now does too, because the always-on processor's
 * message belongs between them. Upstream drivers/remoteproc/qcom_q6v5_pas.c, qcom_pas_start, and
 * remoteproc_core.c, rproc_start:
 *
 *   the load phase: rproc_start calls rproc_load_segments, which calls qcom_pas_load, which does
 *   the device tree blob's INIT_IMAGE (and MEM_SETUP if the blob is relocatable) and copies the
 *   blob's segments into its carveout. Nothing else.
 *
 *   the start phase: qcom_pas_start calls qcom_q6v5_prepare, which votes for the interconnect's
 *   bandwidth and sends "{class: image, res: load_state, name: modem, val: on}" to the always-on
 *   processor; then the blob's AUTH_AND_RESET; then the modem image's own INIT_IMAGE, MEM_SETUP
 *   and segment copy; then the modem image's AUTH_AND_RESET; then the wait for the modem's first
 *   words.
 *
 * The port had the always-on processor's message after both resets, and on 2026-11-20 the modem
 * image's AUTH_AND_RESET never returned with it there. Both upstream Linux and the reference port
 * for the same modem in XNU (hakios's drivers/modem/hakios.mpss.c, step 7) put the message before
 * the reset, so it goes here too. */

/* The load phase: the device tree blob's metadata is given to the secure world and its segments
 * are copied into its carveout. The blob is not reset yet. */
int stepPasLoad()
{
    printf("FUXI_MODEM: step: the device tree blob's metadata\n");
    IOSleep(250);
    const int rc = authenticateHeader(gOwner.dtb, fuxi_modem_pas_id(FuxiModemPasImageDtb), kModemDtbCarveoutBase,
                                       FuxiModemLowMetaDtb);
    if (!rc) {
        printf("FUXI_MODEM: step: the device tree blob's segments\n");
        IOSleep(250);
        return loadSegments(gOwner.dtb, kModemDtbCarveoutBase, kModemDtbCarveoutSize);
    }
    printf("FUXI_MODEM: the modem device tree blob was refused (scm %u/%u)\n", gOwner.scm_x0, gOwner.scm_x1);
    shutdownModem(true, false);
    return rc;
}

/* The start phase: the blob is reset, then the modem image is given to the secure world and reset
 * as well. */
int stepPasStart()
{
    int rc = 0;
    /* The reset comes after the segments are in the carveout, once per image. */
    printf("FUXI_MODEM: step: the device tree blob's reset\n");
    const ScmResult auth = secureCall(fuxi_modem_pas_command(fuxi_modem_pas_reset_step),
                                       fuxi_modem_pas_arginfo(fuxi_modem_pas_reset_step),
                                       fuxi_modem_pas_id(FuxiModemPasImageDtb), 0, 0, 0);
    printf("FUXI_MODEM: pas %u step %u answers %u/%u\n", fuxi_modem_pas_id(FuxiModemPasImageDtb),
           fuxi_modem_pas_reset_step, static_cast<uint32_t>(auth.x0), static_cast<uint32_t>(auth.x1));
    if (!fuxi_modem_scm_ok(auth.x0, auth.x1)) rc = -3;
    else gOwner.dtb_auth_cookie = gOwner.scm_x0;
    if (rc) {
        printf("FUXI_MODEM: the modem device tree blob was refused (scm %u/%u)\n", gOwner.scm_x0, gOwner.scm_x1);
        shutdownModem(true, false);
        return rc;
    }
    gOwner.dtb.reset = true;
    setStage(kStDtb);
    /* The metadata is not released here. Linux keeps both metadata buffers until the modem has come
     * up (drivers/remoteproc/qcom_q6v5_pas.c, qcom_pas_start: qcom_pas_metadata_release is after
     * qcom_q6v5_wait_for_start), because the secure world turns on memory protection for that page
     * during the call and the page has to stay put until the call is done with it. Releasing it
     * right after the authentication would hand the page back while the secure world may still be
     * reading it. */

    printf("FUXI_MODEM: step: the modem image's metadata\n");
    rc = authenticateHeader(gOwner.modem, fuxi_modem_pas_id(FuxiModemPasImageModem), kModemCarveoutBase,
                            FuxiModemLowMetaImage);
    if (!rc) {
        printf("FUXI_MODEM: step: the modem image's segments\n");
        rc = loadSegments(gOwner.modem, kModemCarveoutBase, kModemCarveoutSize);
    }
    if (rc) {
        printf("FUXI_MODEM: the modem image was refused (%d)\n", rc);
        shutdownModem(true, false);
        return rc;
    }
    setStage(kStLoaded);
    printf("FUXI_MODEM: step: the modem image's reset\n");
    const ScmResult image_auth = secureCall(fuxi_modem_pas_command(fuxi_modem_pas_reset_step),
                                             fuxi_modem_pas_arginfo(fuxi_modem_pas_reset_step),
                                             fuxi_modem_pas_id(FuxiModemPasImageModem), 0, 0, 0);
    printf("FUXI_MODEM: pas %u step %u answers %u/%u\n", fuxi_modem_pas_id(FuxiModemPasImageModem),
           fuxi_modem_pas_reset_step, static_cast<uint32_t>(image_auth.x0), static_cast<uint32_t>(image_auth.x1));
    if (!fuxi_modem_scm_ok(image_auth.x0, image_auth.x1)) {
        printf("FUXI_MODEM: the modem was not released (scm %u/%u)\n", gOwner.scm_x0, gOwner.scm_x1);
        shutdownModem(true, true);
        return -3;
    }
    gOwner.modem.reset = true;
    gOwner.modem_auth_cookie = gOwner.scm_x0;
    return 0;
}

/* The IPA's firmware: the third image the AP hands the secure world. Nothing of the IPA answers the CPU until
 * this has been authenticated and released, which is what the aborts of 2026-11-23 were measuring.
 *
 * The four facts it rests on, each a line on this machine: the device tree gives the IPA its clock and its
 * interconnects and no power domain at all (fuxi-live.dts:29411-29416); the firmware node is a PIL node with
 * qcom,pil-force-shutdown and pas id 0x0f (:29394-29400); mainline loads the image from the AP because the node
 * names neither modem-init nor qcom,gsi-loader (ipa_main.c:737-741), and its probe returned -2 when the file was
 * missing (docs/目标-M5.md:404); and the region the images land in is all zeros on this board today, which is how
 * the absence of that load was visible at all. */
int stepIpaFirmware()
{
    const uint32_t pas = fuxi_modem_pas_id(FuxiModemPasImageIpa);
    printf("FUXI_MODEM: step: the ipa's firmware\n");
    /* qcom,pil-force-shutdown: the vendor driver forces the PIL down before it loads, so a stale image cannot
       survive a reboot of the IPA. The call is harmless when nothing is running. */
    (void)secureCall(QCOM_SCM_PAS_SHUTDOWN, qcom_scm_args(1, 0, 0, 0), pas, 0, 0, 0);
    int rc = openImage(gOwner.ipa, "modem:ipa_fws");
    if (rc) {
        printf("FUXI_MODEM: the ipa firmware is not there (%d)\n", rc);
        return rc;
    }
    printf("FUXI_MODEM: step: the ipa's metadata\n");
    rc = authenticateHeader(gOwner.ipa, pas, kIpaFwBase, FuxiModemLowMetaIpa);
    if (!rc) {
        printf("FUXI_MODEM: step: the ipa's segments\n");
        rc = loadSegments(gOwner.ipa, kIpaFwBase, kIpaFwBytes);
    }
    if (rc) {
        printf("FUXI_MODEM: the ipa firmware was refused (%d)\n", rc);
        return rc;
    }
    printf("FUXI_MODEM: step: the ipa's reset\n");
    const ScmResult reset = secureCall(fuxi_modem_pas_command(fuxi_modem_pas_reset_step),
                                       fuxi_modem_pas_arginfo(fuxi_modem_pas_reset_step), pas, 0, 0, 0);
    printf("FUXI_MODEM: pas %u step %u answers %u/%u\n", pas, fuxi_modem_pas_reset_step,
           static_cast<uint32_t>(reset.x0), static_cast<uint32_t>(reset.x1));
    if (!fuxi_modem_scm_ok(reset.x0, reset.x1)) {
        printf("FUXI_MODEM: the ipa was not released (scm %u/%u)\n", gOwner.scm_x0, gOwner.scm_x1);
        return -3;
    }
    gOwner.ipa.reset = true;
    printf("FUXI_MODEM: the ipa firmware is loaded and the block released\n");
    return 0;
}
/* The AOP mailbox: the handshake, then the message that releases the modem.
 *
 * The handshake and the message are two steps here, because Linux's order puts the message
 * *before* the modem is authenticated and the port had it after.
 * Linux drivers/remoteproc/qcom_q6v5.c, qcom_q6v5_prepare: the vote for the bandwidth comes
 * first, then q6v5_load_state_toggle(q6v5, true), which sends
 * "{class: image, res: load_state, name: modem, val: on}" to the always-on processor. That is
 * qcom_q6v5_prepare, which qcom_pas_start calls before anything else, so the message is on its
 * way before the device tree blob's AUTH_AND_RESET and long before the modem image's.
 *
 * The port had it the other way round, and the modem image's AUTH_AND_RESET never came back on
 * 2026-11-20. The reference port for the same modem in XNU, hakios's drivers/modem/hakios.mpss.c
 * (step 7), also sends it before: "ask TrustZone to authenticate the image and let the DSP out of
 * reset" comes after the mailbox message "{class: image, res: load_state, name: modem, val: on}".
 */

/* Opens the mailbox to the always-on processor. The channel has to be open before anything can be
 * sent through it.
 *
 * The handshake is stepped here, not left to the interrupt. qcom_qmp_step is what writes the first
 * half of the handshake out (the link state and the doorbell that asks the always-on processor to
 * look at it), so a caller that only waits for an interrupt never starts it: the interrupt is the
 * always-on processor's answer, and the question has to be asked first. The audio chain's own
 * mailbox does the same thing (package/FuxiAdspProbe.cpp, hookQmp: qcom_qmp_step in a loop before
 * the wait), and that one works on this board. */
int stepQmpOpen()
{
    printf("FUXI_MODEM: reusing AdspProbe AOP QMP mailbox\n");
    return 0;
}

/* The message itself: the always-on processor is told the modem's image is loaded and may be
 * released. */
int stepQmpLoadState()
{
    printf("FUXI_MODEM: step: the always-on processor's load state\n");
    const int rc = fuxi_adsp_qmp_send(kLoadStateMessage);
    printf("FUXI_MODEM: the always-on processor load_state rc=%d\n", rc);
    if (rc) return rc;
    setStage(kStLoadState);
    return 0;
}

/* The modem's SMP2P pair: the AP writes the outbound item and reads the modem's inbound one. */
int stepSmp2p()
{
    const int rc = allocItem(kSmp2pOutItem, QCOM_SMP2P_ITEM_BYTES);
    if (rc) return rc;
    volatile uint8_t *out = item(kSmp2pOutItem, nullptr);
    if (!out) return -2;
    qcom_smp2p_init_out(&gOwner.smp2p, reinterpret_cast<volatile uint32_t *>(out), 0, kModemPid);
    if (qcom_smp2p_add_entry(&gOwner.smp2p, "master-kernel") < 0) return -22;
    return 0;
}

int stepIpcc()
{
    // AdspProbe already owns SPI 5 (RSC), IPCC SPI 229, and AOP QMP enable; enable only MPSS signals here.
    const uint32_t enable[2] = {
        qcom_ipcc_id(FUXI_IPCC_CLIENT_MPSS, QCOM_IPCC_SIGNAL_SMP2P),
        qcom_ipcc_id(FUXI_IPCC_CLIENT_MPSS, QCOM_IPCC_SIGNAL_GLINK_QMP),
    };
    for (uint32_t id : enable) wr(gOwner.ipcc_window, QCOM_IPCC_RECV_ENABLE, id);
    gOwner.ipcc_ready = true;
    kickSmp2p();
    printf("FUXI_MODEM: doorbells enabled\n");
    return 0;
}

/* The GLINK edge, and with it the QRTR link. The adapter in the component owns the QRTR protocol and the
 * GLINK itself, so this only makes sure the three items exist and hands the adapter the SMEM window and the
 * doorbell. It used to build a second GLINK on the same items, which left two readers on one descriptor and
 * no way for the link's state to reach the report: the modem opened the channel, the adapter's GLINK never
 * heard it, and the link stayed down. */
struct LinkConfig {
    volatile uint8_t *smem_base;
    uint32_t smem_size;
    void (*kick)(void *context);
    void *kick_context;
    /* RMTFS: the board's adapter for the modem's remote file system. The struct is the component's,
       but the probe cannot include its header (the component is built separately), so the fields are
       spelled out here in the same order. */
    struct fuxi_rmtfs_ops rmtfs_ops;
    void *rmtfs_context;
    /* TFTP: the board's adapter for the modem's carrier configuration. The struct is the board's own
       header's, and the probe can include it: the header is in the board's package/ directory. */
    struct fuxi_tftp_ops tftp_ops;
    void *tftp_context;
};

int stepGlink()
{
    /* The three items are the GLINK edge's own: the descriptor, the transmit FIFO and the receive FIFO
     * (Linux drivers/rpmsg/modem_glink_smem.c: SMEM_GLINK_NATIVE_XPRT_DESCRIPTOR 478, FIFO_0 479, FIFO_1 480).
     * They have to exist before the adapter looks for them, because the modem opens the channel into them. */
    int rc = allocItem(kGlinkDescItem, 32);
    if (!rc) rc = allocItem(kGlinkTxItem, kGlinkFifoBytes);
    if (rc) {
        printf("FUXI_MODEM: the GLINK items could not be made (%d)\n", rc);
        return rc;
    }
    uint32_t desc_size = 0, tx_size = 0, rx_size = 0;
    volatile uint8_t *desc = item(kGlinkDescItem, &desc_size);
    volatile uint8_t *tx = item(kGlinkTxItem, &tx_size);
    volatile uint8_t *rx = item(kGlinkRxItem, &rx_size);
    if (!desc || desc_size < 32 || !tx || tx_size < kGlinkFifoBytes || !rx || rx_size == 0) {
        printf("FUXI_MODEM: the GLINK items are missing (desc %u, tx %u, rx %u)\n", desc_size, tx_size, rx_size);
        return -2;
    }
    printf("FUXI_MODEM: the GLINK items are there (desc %u bytes, tx %u, rx %u)\n", desc_size, tx_size, rx_size);
    gOwner.glink_started = true;
    setStage(kStLink);
    return 0;
}

/* The component's adapter takes over the link: it finds the modem's items itself, so the window it needs is the
 * SMEM one. The doorbell is the one above. */
int stepAdapter()
{
    /* The board's adapter for RMTFS: the four files read into memory, and the buffer. */
    const struct fuxi_rmtfs_ops *ops = fuxi_rmtfs_ops();
    const struct fuxi_tftp_ops *tftp = fuxi_tftp_ops();
    const LinkConfig config = {gOwner.smem_window.va, kSmemSize, kickGlink, nullptr, *ops, nullptr, *tftp, nullptr};
    const int rc = fuxi_modem_start(&config);
    if (rc) {
        printf("FUXI_MODEM: the QRTR adapter refused the link (%d)\n", rc);
        return rc;
    }
    printf("FUXI_MODEM: the QRTR adapter took the link\n");
    return 0;
}

/* Runs the adapter's GLINK and its QRTR until the modem opens the channel and the first HELLO goes out.
 *
 * The adapter answers what the modem asks for, so the modem's channel open is only answered if something
 * runs the link. The bring-up used to stop right after handing the link over, which left the channel open
 * unanswered and the link down. */
int waitLink()
{
    LinkStatus status = {};
    uint64_t deadline = 0;
    clock_interval_to_deadline(10000, kMillisecondScale, &deadline);
    while (mach_absolute_time() < deadline) {
        /* The GLINK doorbell wakes the probe, so the event wait is what runs the link. */
        serviceEvents(waitEvents(10) | kEvGlink);
        fuxi_modem_poll();
        fuxi_modem_status(&status);
        gOwner.glink_up = status.ready ? 1 : 0;
        if (status.ready && status.hello_sent) {
            printf("FUXI_MODEM: the link is up and the first HELLO went out (tx %u, rx %u)\n",
                   status.tx_packets, status.rx_packets);
            return 0;
        }
    }
    fuxi_modem_status(&status);
    gOwner.glink_up = status.ready ? 1 : 0;
    printf("FUXI_MODEM: the link did not come up within 10 s (ready %u, hello %u, tx %u, rx %u, again %u, "
           "open failures %u, servers %u)\n",
           status.ready, status.hello_sent, status.tx_packets, status.rx_packets, status.tx_again,
           status.open_failures, status.qrtr_servers);
    return -6;
}

/* Keeps the link running for as long as the modem is up.
 *
 * Everything after the first HELLO arrives on the modem's own schedule: the reply to our HELLO, the
 * NEW_SERVER announcements for the services it offers, and the answers to what the bridge asks it.
 * The GLINK is a shared-memory transport and nobody pushes anything into it, so every one of those
 * waits for somebody to read the receive FIFO. The thread that brought the modem up is the thread
 * that has to keep reading it.
 *
 * The report goes out once a second, so the USB control channel sees the counters move rather than
 * a link that looks the same every time it is asked. */
IOService *publishGnssService()
{
    IOService *svc = new IOService;
    if (!svc) return nullptr;
    if (!svc->init()) {
        svc->release();
        return nullptr;
    }
    svc->setName("FuxiGnss");
    svc->setProperty("NativeSandboxGrantAll", kOSBooleanTrue);
    if (IOService *plat = IOService::getPlatform()) {
        svc->attach(plat);
    }
    svc->registerService();
    printf("[gnss] published IOService FuxiGnss\n");
    return svc;
}

void serviceLink()
{
    LinkStatus status = {};
    IOService *gnssSvc = publishGnssService();
    uint8_t fixBuf[88];
    uint32_t lastSeq = 0;
    for (;;) {
        serviceEvents(waitEvents(100) | kEvGlink);
        fuxi_modem_poll();
        fuxi_modem_status(&status);
        gOwner.glink_up = status.ready != 0;
        if (gnssSvc && fuxi_gnss_get_fix(fixBuf, sizeof fixBuf) == (int)sizeof fixBuf) {
            uint32_t seq = 0;
            memcpy(&seq, fixBuf + 4, sizeof seq);
            if (seq != lastSeq) {
                lastSeq = seq;
                if (OSData *data = OSData::withBytes(fixBuf, sizeof fixBuf)) {
                    gnssSvc->setProperty("fuxi-gnss-fix", data);
                    data->release();
                }
            }
        }
    }
}
int waitReady()
{
    uint64_t deadline = 0;
    clock_interval_to_deadline(5000, kMillisecondScale, &deadline);
    while (mach_absolute_time() < deadline) {
        serviceEvents(waitEvents(10) | kEvSmp2p);
        if (gOwner.fatal) {
            printf("FUXI_MODEM: the modem reported a fatal condition\n");
            return -8;
        }
        if (gOwner.smp2p_ready) {
            setStage(kStReady);
            return 0;
        }
    }
    printf("FUXI_MODEM: the modem did not report ready within 5 s\n");
    return -6;
}

/* The secure world can be asked which PAS ids it accepts, without an image to hand it. The answer
 * separates the two things a failed INIT_IMAGE could mean: the id itself is unknown to the secure
 * world, or the id is fine and something about the image is wrong. The command takes the id in x2
 * and returns zero in x0 when the id is supported. */
int stepPasIds()
{
    const uint32_t ids[2] = {
        fuxi_modem_pas_id(FuxiModemPasImageDtb),
        fuxi_modem_pas_id(FuxiModemPasImageModem),
    };
    for (unsigned i = 0; i < 2; ++i) {
        const ScmResult result = secureCall(QCOM_SCM_PAS_IS_SUPPORTED,
                                             qcom_scm_args(1, QCOM_SCM_VAL, 0, 0), ids[i], 0, 0, 0);
        gOwner.pas_supported[i] = result.x0 == 0 && result.x1 == 0 ? 1u : 0u;
        gOwner.pas_support_x0[i] = static_cast<uint32_t>(result.x0);
        printf("FUXI_MODEM: the secure world %s the pas id %u (scm %u/%u)\n",
               gOwner.pas_supported[i] ? "accepts" : "does not accept", ids[i],
               gOwner.pas_support_x0[i], static_cast<uint32_t>(result.x1));
    }
    return 0;
}
void ownerThread(void *, wait_result_t)
{
    thread_set_thread_name(current_thread(), "fuxi-modem");

    IOSleep(2000); // ADSP is already up; brief settle before starting MPSS.
    int rc = stepFirmware();
    if (rc) goto failed;
    printf("FUXI_MODEM: step: the windows\n");
    rc = stepMap();
    if (rc) goto failed;
    /* The memory assign comes before the rails and before any PAS call. Linux runs it in the probe,
     * right after the memory regions are resolved and before the clocks, so the modem's memory already
     * belongs to the modem when the secure world is asked to authenticate it. A refusal here does not
     * stop the bring-up: the rest of the sequence still runs, and whether the blob is then accepted
     * is the fact this round is after. */
    rc = stepAssign();
    if (rc) printf("FUXI_MODEM: the assign did not succeed (%d), the sequence continues\n", rc);
    /* RMTFS: the four files are read into memory and the buffer is mapped, and the buffer is handed
     * to the modem. This is before the modem is started at all, because the modem asks for the files
     * as soon as its stack comes up, and the buffer has to be shared before it can ask.
     *
     * The share is the same kind of assign as the one above, and it names three owners: the
     * hypervisor's own, the modem's MSA and the navigation processor. */
    printf("FUXI_MODEM: step: the modem's files\n");
    rc = fuxi_rmtfs_prepare();
    if (rc) goto failed;
    rc = fuxi_rmtfs_share();
    if (rc) goto failed;
    printf("FUXI_MODEM: step: the proxy rails\n");
    rc = stepRails();
    if (rc) goto failed;
    printf("FUXI_MODEM: step: the pas ids\n");
    rc = stepPasIds();
    if (rc) goto failed;
    printf("FUXI_MODEM: step: the smp2p item\n");
    rc = stepSmp2p();
    if (rc) goto failed;
    printf("FUXI_MODEM: step: the doorbells\n");
    rc = stepIpcc();
    if (rc) goto failed;
    /* The order here is Linux's, and it is not the order the port had.
     *
     * Linux drivers/remoteproc/qcom_q6v5_pas.c: qcom_pas_load (the remoteproc's load callback)
     * hands the device tree blob to the secure world and copies the blob's segments into the blob's
     * carveout. That happens before the remoteproc's start callback, qcom_pas_start, is called at
     * all (drivers/remoteproc/remoteproc_core.c, rproc_start: rproc_load_segments comes before
     * rproc->ops->start).
     *
     * qcom_pas_start then does, in this order:
     *
     *   1. qcom_q6v5_prepare, which votes for the interconnect's bandwidth and sends
     *      "{class: image, res: load_state, name: modem, val: on}" to the always-on processor
     *      (drivers/remoteproc/qcom_q6v5.c, q6v5_load_state_toggle)
     *   2. the proxy power domains, the clocks and the regulators
     *   3. the blob's AUTH_AND_RESET
     *   4. gnss_mdt_pas_load for the modem image, which is its INIT_IMAGE, its MEM_SETUP and the
     *      copy of its segments into the modem's carveout
     *   5. the modem image's AUTH_AND_RESET
     *   6. the wait for the modem's first words
     *
     * The always-on processor's message is sent where Linux sends it, before the blob's reset. The
     * reference port for the same modem in XNU, hakios's drivers/modem/hakios.mpss.c (step 7),
     * sends it before the reset too. */
    rc = stepPasLoad();
    if (rc) goto failed;
    printf("FUXI_MODEM: step: the mailbox to the always-on processor\n");
    rc = stepQmpOpen();
    if (rc) goto failed;
    rc = stepQmpLoadState();
    if (rc) goto failed;
    rc = stepPasStart();
    if (rc) goto failed;
    rc = waitReady();
    if (rc) goto failed;
    /* The first of the four states the bring-up is judged by: the modem's own subsystem is up means the PAS
     * start was accepted and the modem answered ready, not that anything speaks to it yet. */
    printf("FUXI_STAGE 1/4 modem: SSR/PAS the modem subsystem is running (start accepted, ready acknowledged)\n");
    /* The modem is up, so the secure world is done with the metadata pages and both of them can go
     * back to the allocator. Linux does this at the same point (qcom_pas_start, after
     * qcom_q6v5_wait_for_start). */
    releaseImage(gOwner.modem);
    releaseImage(gOwner.dtb);
    rc = stepGlink();
    if (rc) goto failed;
    rc = stepAdapter();
    if (rc) goto failed;
    /* The link has to come up before the bring-up is over: the modem opens the IPCRTR channel into the
     * GLINK items, and only the adapter's poll answers it. The SIM is read over this link, so a modem
     * that is up but whose link never came up is not a modem that can read a card. */
    printf("FUXI_MODEM: step: the link\n");
    rc = waitLink();
    if (rc) goto failed;
    setStage(kStUp);
    printf("FUXI_MODEM: the modem is up, stage %u\n", gOwner.stage);
    /* The thread stays alive and keeps the link running. The modem opens the channel and says HELLO once,
     * but everything after that arrives on its own schedule: the reply to our HELLO, the NEW_SERVER
     * announcements for the services it offers, and the answers to what the bridge asks it. Nothing
     * arrives unless somebody polls the link, so the thread that brought the modem up is the thread that
     * has to keep it running. */
    serviceLink();
    return;

failed:
    /* The metadata pages go back to the allocator whether the bring-up succeeded or not: the secure
     * world is not reading them once the call that handed them over has returned. */
    releaseImage(gOwner.modem);
    releaseImage(gOwner.dtb);
    gOwner.last_error = rc;
    printf("FUXI_MODEM: the bring-up stopped at stage %u (%d)\n", gOwner.stage, rc);
    syncStats();
}

}  // namespace

/* The modem's RMTFS buffer, handed to three owners.
 *
 * The buffer is the one the modem moves its files' sectors through, and the modem cannot reach it
 * until the secure world has been asked to let it in. The assign is the same call the modem's own
 * region is assigned with, and it names three owners: the hypervisor's own, the modem's MSA and the
 * navigation processor (hakios.mpss.c, rmtfs_share: the destinations are HLOS, MSS_MSA and NAV, all
 * with read and write).
 *
 * The call's shape is the one in stepAssign above: the memory to map, the size of the source list,
 * the new owners' records and their size go into the block of external arguments, and the first
 * three arguments go in the registers. */
/* One assign: the memory at the given address, given to the given owners.
 *
 * The source owner is the hypervisor's own and the new owners are the ones named. The call's shape is
 * the one in stepAssign above: the memory to map, the size of the source list, the new owners' records
 * and their size go into the block of external arguments, and the first three arguments go in the
 * registers.
 *
 * The answer is printed as it comes, so a refused call says which shape was refused. */
static int fuxi_modem_assign_once(uint64_t address, uint64_t size, const uint32_t *dest_vmids,
                                   const uint32_t *dest_perms, unsigned dest_count, const char *label)
{
    const unsigned src_count = 1;
    const uint64_t block_bytes = fuxi_modem_assign_block_size(src_count, dest_count);
    const uint64_t ext_bytes = FUXI_MODEM_ASSIGN_EXT_SIZE;
    const uint64_t total = block_bytes + ext_bytes;
    if (total > kMetadataPageBytes) return -5;
    IOBufferMemoryDescriptor *buffer = allocSecurePage();
    if (!buffer) return -12;
    uint8_t *va = static_cast<uint8_t *>(buffer->getBytesNoCopy());
    if (!va) {
        buffer->release();
        return -5;
    }
    const uint64_t base = buffer->getPhysicalSegment(0, nullptr, kIOMemoryMapperNone);
    uint8_t *block = va;
    uint8_t *ext = va + block_bytes;

    /* The three parts of the block. The source is the hypervisor's own owner; the new owners are the
       ones the caller named. */
    const uint32_t src_vmids[1] = {FUXI_MODEM_VMID_HLOS};
    fuxi_modem_assign_write_block_many(block, address, size, src_vmids, src_count, dest_vmids, dest_perms,
                                        dest_count);

    /* Where the secure world is told the parts are. */
    const uint64_t map_offset = fuxi_modem_assign_mem_map_offset(src_count);
    const uint64_t mem_to_map_phys = base + map_offset;
    const uint64_t dest_offset = fuxi_modem_assign_perm_offset(src_count, dest_count);
    const uint64_t dest_phys = base + dest_offset;
    const uint64_t src_size = (uint64_t)src_count * FUXI_MODEM_ASSIGN_SRC_ENTRY;
    const uint64_t dest_size = (uint64_t)dest_count * FUXI_MODEM_ASSIGN_PERM_SIZE;
    fuxi_modem_assign_write_ext(ext, src_size, dest_phys, dest_size);
    cleanToPoc(va, static_cast<size_t>(total));

    printf("FUXI_MODEM: the assign %s hands %llx of %llu bytes to %u owner(s):", label,
           static_cast<unsigned long long>(address), static_cast<unsigned long long>(size), dest_count);
    for (unsigned i = 0; i < dest_count; ++i) printf(" %u", dest_vmids[i]);
    printf("\n");

    const uint64_t ext_phys = base + block_bytes;
    const ScmResult result = smcCall(FUXI_MODEM_MP_SVC, FUXI_MODEM_MP_ASSIGN, fuxi_modem_assign_arginfo(),
                                     mem_to_map_phys, FUXI_MODEM_ASSIGN_MEM_MAP_SIZE, base, ext_phys);
    gOwner.assign_x0 = gOwner.scm_x0;
    gOwner.assign_x1 = gOwner.scm_x1;
    buffer->release();
    printf("FUXI_MODEM: the assign %s's answer is %u/%u\n", label, gOwner.scm_x0, gOwner.scm_x1);
    if (!fuxi_modem_scm_ok(result.x0, result.x1)) {
        printf("FUXI_MODEM: the assign %s was refused (scm %u/%u)\n", label, gOwner.scm_x0, gOwner.scm_x1);
        return -3;
    }
    printf("FUXI_MODEM: the assign %s was accepted\n", label);
    return 0;
}

/* The buffer, handed to the modem.
 *
 * The buffer is the one the modem moves its files' sectors through, and the modem cannot reach it
 * until the secure world has been asked to let it in. The assign is the same call the modem's own
 * region is assigned with.
 *
 * The owners are the hypervisor's own and the modem's MSA. The reference names a third one, the
 * navigation processor (hakios.mpss.c, rmtfs_share: the destinations are HLOS, MSS_MSA and NAV, all
 * with read and write), and it has a boot option for a board that cannot take it
 * (`option("modem_no_nav") ? 2 : 3`).
 *
 * This board cannot take it, and the secure world says so: on 2026-11-22 the assign with the three
 * owners was refused (the answer was -2 with the answer word 86), and the same call with two owners
 * was accepted at once, and the modem read and wrote its files through the buffer afterwards. The
 * device tree agrees: it declares the virtual machines 0x3, 0x2d, 0x31 and 0x32, and there is no 0x2b
 * (the navigation processor) anywhere in it, and its own rmtfs node carries no qcom,vm-nav-path. */
extern "C" int fuxi_modem_rmtfs_assign(uint64_t address, uint64_t size, unsigned owners)
{
    printf("FUXI_MODEM: the rmtfs assign starts\n");
    if (owners < 1) owners = 1;
    if (owners > 3) owners = 3;
    const uint32_t three[3] = {FUXI_MODEM_VMID_HLOS, FUXI_MODEM_VMID_MSS_MSA, FUXI_MODEM_VMID_NAV};
    const uint32_t rw[3] = {FUXI_MODEM_PERM_RW, FUXI_MODEM_PERM_RW, FUXI_MODEM_PERM_RW};
    return fuxi_modem_assign_once(address, size, three, rw, owners, "rmtfs");
}

extern "C" void fuxi_gnss_start(void)
{
    unsigned mode = 1;
    PE_parse_boot_argn("fuxi-gnss", &mode, sizeof mode);
    if (mode == 0) return;
    thread_t thread;
    if (kernel_thread_start(ownerThread, nullptr, &thread) == KERN_SUCCESS)
        thread_deallocate(thread);
}
