/* fuxi 2026-11-26: from ljhhkx529/QcomBaseband (fuxi_modem.c), the modem GLINK/QRTR renamed modem_glink_/modem_qrtr_. */
/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * The fuxi's IPCRTR transport: the QRTR protocol layer over the modem's GLINK channel in shared memory.
 *
 * The path is the one Linux builds for this board: remoteproc_mpss brings the modem up, its glink-edge gives the
 * AP a GLINK link over SMEM (remote pid 1), and the "IPCRTR" channel on that link carries QRTR packets whole. Linux
 * reaches the same place through rpmsg (drivers/rpmsg/modem_glink_smem.c plus net/qrtr/smd.c); XNU has no rpmsg, so
 * this file speaks GLINK directly and hands the payloads to the QRTR layer.
 *
 * The GLINK, SMEM and SCM plumbing is the device repo's (package/ModemGlink.c, package/QcomSmem.c): this file only
 * knows how to find the modem's link, how to carry one QRTR packet over it, and how to hand what arrives to the
 * bridge.
 *
 * Every entry point runs on the modem's owner thread, never on an ifnet or IOKit caller's thread.
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <machine/machine_routines.h>
#include <kern/clock.h>

#include "modem_qrtr.h"

#include "fuxi_servreg.h"
#include "fuxi_rmtfs.h"
#include "fuxi_tftp.h"
#include "coachz_ipa_qmi.h"

#include "ModemGlink.h"
#include "QcomSmem.h"

/* The modem's SMEM partition and its GLINK items. The item ids are the ones Linux uses for every GLINK edge
   (drivers/rpmsg/modem_glink_smem.c: SMEM_GLINK_NATIVE_XPRT_DESCRIPTOR 478, FIFO_0 479, FIFO_1 480); the partition
   is the one shared with remote pid 1, the modem. The ADSP's edge is remote pid 2 and is a different partition. */
#define FUXI_GLINK_DESC_ITEM 478u
#define FUXI_GLINK_TX_ITEM 479u
#define FUXI_GLINK_RX_ITEM 480u
#define FUXI_MODEM_PID 1u
#define FUXI_GLINK_DESC_BYTES 32u

/* The channel the modem opens for IPCRTR, and the intent it grants on it. Linux matches the rpmsg device by the
   name the remote opens the channel with (net/qrtr/smd.c matches "IPCRTR"). */
#define FUXI_IPCRTR_CHANNEL "IPCRTR"
/* The intent this side offers for IPCRTR, and so the largest packet either side may put on the channel.
 *
 * 4096, and the measurement is what keeps it here: with 8192 the port answered the modem's blksize 7680 with a
 * 7684-byte DATA packet, and the third block of the window was refused by the adapter (the per-second report
 * counts it: 1 block the adapter would not send) while the same run at 4036-byte packets had none. tqftpserv
 * answers 7680 too, but it sends through a Linux QRTR socket, which queues and applies flow control instead of
 * failing the send. */
#define FUXI_IPCRTR_INTENT_SIZE 4096u
#define FUXI_IPCRTR_INTENT_COUNT 8u

/* The QRTR node the AP claims. Linux leaves it to the endpoint registration (QRTR_EP_NID_AUTO) but its local node id
   is 1 and the Trogdor reference port uses the same; the modem addresses the AP by it. */
#define FUXI_QRTR_LOCAL_NODE QRTR_LOCAL_NODE

/* The IPA's host service: the fourth service the reference publishes beside RMTFS, TFTP and the locator
   (hakios.mpss.c:4016-4018: service 0x31, instance word 0x101). The modem's IPA driver agrees on the IPA's
   shared memory with this service before it uses the IPA: the AP hosts 0x31 version 1 instance 1, the modem
   registers for an indication here (0x20) and says when its driver is up (0x35), and the AP asks the modem's
   own 0x31 instance 2 to initialize (0x21) before it says all is complete (0x22).
   Without that handshake the modem's LTE downlink task dies on a null pointer the moment it goes online
   (enl2_dl), which the reference records three times out of three.
   The port is 0x4005: 0x4001-0x4004 carry the locator, RMTFS and the two TFTP versions, and 0x4010-0x4013 the
   TFTP transfers. */
#define FUXI_IPA_HOST_SERVICE  0x31u
#define FUXI_IPA_HOST_VERSION  1u
#define FUXI_IPA_HOST_INSTANCE 1u
#define FUXI_IPA_HOST_PORT     0x4005u

/* QMI LOC (service 0x10) client port for GNSS position & SV reports. */
#define FUXI_GNSS_LOC_SERVICE  0x10u
#define FUXI_GNSS_LOC_PORT     0x4008u

typedef struct {
    uint32_t version;       /* 1 */
    uint32_t seq;           /* increments on every position/SV update */
    uint32_t valid;         /* 1 if sessionStatus == 0 and lat & lon present */
    uint32_t status;        /* QMI LOC sessionStatus (0=SUCCESS, 1=IN_PROGRESS, ...) */
    uint32_t tech_mask;     /* QMI LOC technologyMask (bit 0 = satellite) */
    uint32_t sv_reported;   /* total SVs in latest SV_INFO */
    uint32_t sv_tracked;    /* SVs with svStatus == 3 (TRACK) */
    uint32_t sv_used;       /* count from gnssSvUsedList (TLV 0x2c) */
    uint32_t max_snr_x10;   /* max SNR * 10 (dB-Hz * 10) */
    uint32_t has_alt;       /* 1 if alt_bits valid */
    uint64_t utc_ms;        /* TLV 0x1e: UTC timestamp in ms */
    uint64_t lat_bits;      /* TLV 0x10: IEEE-754 double latitude */
    uint64_t lon_bits;      /* TLV 0x11: IEEE-754 double longitude */
    uint32_t hacc_bits;     /* TLV 0x12: IEEE-754 float horizontal accuracy (m) */
    uint32_t alt_bits;      /* TLV 0x16/0x17: IEEE-754 float altitude (m) */
    uint32_t vacc_bits;     /* TLV 0x1c: IEEE-754 float vertical accuracy (m) */
    uint32_t speed_bits;    /* TLV 0x18: IEEE-754 float horizontal speed (m/s) */
    uint32_t heading_bits;  /* TLV 0x1a: IEEE-754 float heading (deg) */
    uint32_t reserved;
} fuxi_gnss_fix_t;

/* How many milliseconds pass between the wildcard service lookups. A service the modem registers later is only
   found by asking again, because the name service does not announce what appears later. */
#define kWildcardEveryMs 2000u

/* The milliseconds since the boot, the way the bridge counts them (coachz_baseband.cpp's bb_now_ms). */
static uint32_t fuxi_modem_now_ms(void)
{
    uint64_t ticks, ns;
    clock_get_uptime(&ticks);
    absolutetime_to_nanoseconds(ticks, &ns);
    return (uint32_t)(ns / 1000000u);
}

/* What the board must hand the adapter before it can start. */
typedef struct {
    /* The SMEM window, already mapped. */
    volatile uint8_t *smem_base;
    uint32_t smem_size;
    /* Rings the remote when the link has something to say. */
    void (*kick)(void *context);
    void *kick_context;
    /* RMTFS: the board's adapter for the modem's remote file system. The protocol half is here, the
       partition reads and the buffer are the board's, and the two are joined by these callbacks. */
    struct fuxi_rmtfs_ops rmtfs_ops;
    void *rmtfs_context;
    /* TFTP: the board's adapter for the modem's carrier configuration. The protocol half is here, the
       files and the reads are the board's, and the two are joined by these callbacks. */
    struct fuxi_tftp_ops tftp_ops;
    void *tftp_context;
} fuxi_modem_link_config;

/* What the link has seen, for the board's own report. The board's probe owns the bring-up and reads these
   to say whether the data plane is up, so the numbers have to be reachable from outside. */
typedef struct {
    uint8_t ready;          /* the modem opened the channel */
    uint8_t hello_sent;     /* the first HELLO went out */
    uint8_t reserved[2];
    uint32_t rx_packets;
    uint32_t tx_packets;
    uint32_t tx_again;
    uint32_t open_failures;
    uint32_t qrtr_servers;
    /* Where the traffic stops. The link can be up while nothing arrives: the counters below say whether the
       modem's bytes are sitting in the receive FIFO, whether the GLINK layer dropped them, or whether the QRTR
       layer found them malformed. Without them there is no way to tell those three apart from the outside. */
    uint32_t glink_rx_messages;   /* the GLINK layer's messages handled */
    uint32_t glink_tx_messages;   /* the GLINK layer's messages written */
    uint32_t glink_rx_data;       /* the GLINK layer's data messages delivered */
    uint32_t glink_dropped;       /* the GLINK layer's data it could not deliver */
    uint32_t glink_unknown_opens; /* channel opens for a name we do not have */
    uint32_t rx_avail;            /* bytes waiting in the receive FIFO right now */
    uint32_t ch_up, ch_remote_open, ch_open_sent, ch_open_acked;
    uint32_t ch_local_advertised; /* our receive intents the modem knows about */
    uint32_t qrtr_rx, qrtr_malformed, qrtr_hello_received, qrtr_hello_dropped;
    /* The name service's state. The modem's node id is learned from its HELLO; the reply to that HELLO is
     * owed until the link has room for it, and the reply has to go back to the node and port the modem
     * carried. If the reply never lands, the modem never announces its services. */
    uint32_t qrtr_remote_node, qrtr_hello_reply_node, qrtr_hello_reply_port;
    uint8_t qrtr_hello_reply_owed, qrtr_remote_node_known;
    uint32_t glink_remote_intents;  /* the receive intents the modem granted us */
    uint32_t glink_remote_busy;     /* the ones still held, so the credit left is the difference */
    /* The credit on the link and what it is spent on. */
    uint32_t glink_no_intent, glink_intent_too_small, glink_intent_requested, glink_rx_done;
    /* The service lookups that went out. The modem only publishes the services it is asked about, so a lookup
       that never went out is a service list that never arrives. */
    uint32_t qrtr_lookups;
    /* The lookups the modem answered. A lookup it ignored is not counted, so a count that stays behind the number
       that went out says the modem did not answer it. */
    uint32_t qrtr_lookups_answered;
    /* The QRTR flow control: the DATA packets the peer has not credited yet, and the RESUME_TX packets sent and
       received. A peer that runs out of credit stops answering, and the credit comes back with RESUME_TX. */
    uint32_t qrtr_tx_pending, qrtr_resumes_sent, qrtr_resumes_received;
    /* The destinations the flow table is tracking. The modem opens a source port per stream, so this is the
       number of streams, and it is the number the table has to hold. */
    uint32_t qrtr_tx_flows;
    /* The service registry's locator: how often it was announced, how many requests it took and how many of
       them were answered. A request count that stays at zero says the modem never asked. */
    uint32_t locator_announces, locator_requests, locator_answered;
    /* RMTFS: the modem's remote file system. The counts say whether the modem asked for its files at all:
       the announcements, the requests that arrived, and the ones that were answered. */
    uint32_t rmtfs_announces, rmtfs_requests, rmtfs_answered;
    /* TFTP: the modem's carrier configuration. The counts say whether the modem asked for it at all: the
       announcements, the requests that arrived, the ones that were answered, and the reads and the writes.
       A request count that stays at zero says the modem never asked, which is the fact that decides
       whether the announcement reached it. */
    uint32_t tftp_announces, tftp_requests, tftp_answered, tftp_reads, tftp_writes, tftp_missing;
    char last_unknown[MODEM_GLINK_NAME];
} fuxi_modem_link_status;

/* The adapter's state. */
typedef struct {
    fuxi_modem_link_config config;
    QcomSmem smem;
    QcomSmemPartition partition;
    ModemGlink glink;
    ModemGlinkChannel *channel;
    struct qrtr_state qrtr;
    /* The packet the link could not take: the remote had no intent big enough for it and has been asked for
       one (ModemGlink.c:510-526 returns ModemGlinkAgain, not an error). The packet is kept and offered again on
       every poll, which runs far more often than the modem's own five-second timeout, so the transfer resumes
       instead of waiting for a retransmission. Only the first one is kept: a later packet of the same window is
       derived again from the acknowledgement the modem sends. */
    uint8_t tx_hold[QRTR_MAX_PACKET];
    uint32_t tx_hold_length;
    uint8_t tx_hold_valid;
    uint32_t tx_hold_at;          /* when the hold was last offered, in milliseconds */
    uint32_t tx_retried, tx_resumed;
    /* The counters the report shows. */
    uint32_t rx_packets, tx_packets, tx_again, open_failures;
    char last_error[96];
    uint8_t ready;
    /* The first HELLO cannot go out until the GLINK channel is up: the modem opens the channel, and until it does
       the packet has nowhere to go. The flag says the HELLO is still owed. */
    uint8_t hello_pending;
    /* The HELLO went out. */
    uint8_t hello_sent;
    /* The bridge has been published. It is published once, when the channel comes up. */
    uint8_t published;
    /* The stage-2 line (the QRTR node is known and its handshake is done) is printed once. */
    uint8_t stage2_logged;
    /* The service lookup has been sent. The modem answers it with the services it has. */
    uint8_t lookup_sent;
    /* How many of the named lookups went out. */
    uint32_t wanted_done;
    /* How many lookups the link refused, so they are tried again. */
    uint32_t lookup_again;
    /* How many lookups went out. */
    uint32_t lookup_packets;
    /* When the wildcard lookup was last asked, in milliseconds. The poll runs far more often than that, so the
       re-ask is counted in time and not in polls. */
    uint32_t wildcard_at;
    /* The service registry's locator. It is announced once the link is up and again on every router HELLO, and
       it is served on its own local port. The counts say what the modem asked of it. */
    uint8_t locator_announced;
    uint32_t locator_announces, locator_requests, locator_answered;
    /* The number of the peer's HELLOs the last announcement answered. The announcement is sent again when the
       peer's count has moved past it, so a HELLO is always answered with one. */
    uint32_t locator_hello_at;
    /* RMTFS: the modem's remote file system. It is announced and served the same way as the locator, on its own
       local port. The counts say what the modem asked of it. */
    struct fuxi_rmtfs_state rmtfs;
    uint8_t rmtfs_announced;
    uint32_t rmtfs_announces, rmtfs_requests, rmtfs_answered;
    uint32_t rmtfs_hello_at;
    /* TFTP: the modem's carrier configuration. It is announced and served the same way as the locator and
       the remote file system, on its own local ports. The counts say what the modem asked of it. */
    struct fuxi_tftp_state tftp;
    uint8_t tftp_announced;
    uint32_t tftp_announces, tftp_hello_at;
    /* The IPA's windows, mapped once when the link comes up. Read only: no register is touched. */
    /* The IPA's host service: announced like the other three, and what the modem has asked of it. */
    uint8_t ipa_host_announced;
    uint32_t ipa_host_announces, ipa_host_hello_at, ipa_host_requests, ipa_host_answered;
    /* The board's adapter: it opens the modem's files and reads them out. */
    struct fuxi_tftp_ops tftp_ops;
    void *tftp_context;
    /* The board's adapter: the partition reads and the buffer. */
    struct fuxi_rmtfs_ops rmtfs_ops;
    void *rmtfs_context;
    /* QMI LOC (GNSS) client state. */
    uint8_t loc_found;
    uint8_t loc_state;      /* 0=idle, 1=reg_sent, 2=start_sent, 3=running */
    uint16_t loc_txn;
    uint32_t loc_node;
    uint32_t loc_port;
    uint32_t loc_last_tx_ms;
    uint32_t loc_last_log_ms;
    uint32_t loc_pos_count;
    uint32_t loc_sv_count;
    fuxi_gnss_fix_t gnss_fix;
} fuxi_modem_link;

/* fuxi 2026-11-26: on the heap, not in __bss: the iOS 17 fileset's kernel __DATA has to end ahead of the retained kext data of
 * the original collection, and this state (with the GLINK intents below) was 70 KB of it. Allocated on first use. */
extern void *IOMallocZero(unsigned long size);
static fuxi_modem_link *fuxi_link_get(void)
{
    static fuxi_modem_link *link;
    if (!link) link = (fuxi_modem_link *)IOMallocZero(sizeof(fuxi_modem_link));
    return link;
}
#define fuxi_link (*fuxi_link_get())

/* The bridge's publish hook, defined below. The poll calls it once the channel is up. */

/* The locator's receive handler, defined below. */
static void fuxi_servreg_receive(fuxi_modem_link *link, uint32_t src_node, uint32_t src_port, const void *body,
                                  uint32_t length);

/* The QRTR layer's send hook: one QRTR packet, header and payload already contiguous. The source port is the local
   port the packet comes from: the control port for a control packet, the client's own port for a DATA packet. */
static int fuxi_qrtr_send(void *context, uint32_t src_port, uint32_t dst_node, uint32_t dst_port, const void *data,
                          uint32_t length)
{
    fuxi_modem_link *link = context;
    (void)src_port;
    (void)dst_node;
    (void)dst_port;
    if (!link->channel) return -1;
    const int result = modem_glink_send(&link->glink, link->channel, data, length);
    if (result == ModemGlinkAgain) {
        /* No remote intent big enough yet; the link asked the modem for one. Keeping the packet lets the retry
           land the moment the intent arrives instead of waiting for the modem to time the transfer out. */
        link->tx_again++;
        if (!link->tx_hold_valid && length <= sizeof link->tx_hold) {
            memcpy(link->tx_hold, data, length);
            link->tx_hold_length = length;
            link->tx_hold_valid = 1;
            link->tx_hold_at = fuxi_modem_now_ms();
        }
        return -1;
    }
    if (result != ModemGlinkOk) {
        snprintf(link->last_error, sizeof link->last_error, "glink send failed (%d)", result);
        return -1;
    }
    link->tx_packets++;
    return 0;
}

/* The QRTR layer's service hook: the modem announced a service on a port. */
static void fuxi_qrtr_new_server(void *context, uint32_t service, uint32_t instance, uint32_t node, uint32_t port)
{
    fuxi_modem_link *link = (fuxi_modem_link *)context;
    if (service == FUXI_GNSS_LOC_SERVICE) {
        if (!link->loc_found || link->loc_node != node || link->loc_port != port) {
            link->loc_found = 1;
            link->loc_node = node;
            link->loc_port = port;
            link->loc_state = 0;
            link->loc_last_tx_ms = 0;
            printf("[gnss] LOC available node=%u port=%u instance=%u\n", node, port, instance);
        }
    }
}

/* The peer asked which of our services it may have. The answer is a NEW_SERVER for every service of ours that
   matches, and then the empty NEW_SERVER that ends the listing (Linux net/qrtr/ns.c, ctrl_cmd_new_lookup and
   lookup_notify: "Empty notification, to indicate end of listing").
 *
   The match is upstream's: a lookup whose service is zero matches any service, and a lookup whose instance is
   zero matches any instance (Linux net/qrtr/ns.c, server_match). */
static void fuxi_qrtr_lookup(void *context, uint32_t service, uint32_t version_instance, uint32_t node)
{
    fuxi_modem_link *link = context;
    static const struct {
        uint32_t service, version, instance, port;
    } ours[] = {
        {FUXI_LOCATOR_SERVICE, FUXI_LOCATOR_VERSION, FUXI_LOCATOR_INSTANCE, FUXI_LOCATOR_PORT},
        {FUXI_RMTFS_SERVICE, FUXI_RMTFS_VERSION, FUXI_RMTFS_INSTANCE, FUXI_RMTFS_PORT},
        /* TFTP at both versions the modem may look it up under: the modem asks for the version its own
           firmware expects, and the reference publishes both. */
        {FUXI_TFTP_SERVICE, FUXI_TFTP_VERSION, FUXI_TFTP_INSTANCE, FUXI_TFTP_PORT},
        {FUXI_TFTP_SERVICE, FUXI_TFTP_VERSION_ALT, FUXI_TFTP_INSTANCE, FUXI_TFTP_PORT_ALT},
        /* The IPA's host service, for the modem that looks it up rather than reads the announcement. */
        {FUXI_IPA_HOST_SERVICE, FUXI_IPA_HOST_VERSION, FUXI_IPA_HOST_INSTANCE, FUXI_IPA_HOST_PORT},
    };
    /* The instance word: the version in the low byte, the instance in the high one. */
    const uint32_t wanted_instance = version_instance >> 8;
    const uint32_t wanted_version = version_instance & 0xffu;
    for (unsigned i = 0; i < sizeof ours / sizeof ours[0]; ++i) {
        if (service && service != ours[i].service) continue;
        if (wanted_instance && wanted_instance != ours[i].instance) continue;
        if (wanted_version && wanted_version != ours[i].version) continue;
        qrtr_send_new_server(&link->qrtr, node, ours[i].service, ours[i].version, ours[i].instance, ours[i].port);
        printf("FUXI_MODEM: the lookup was answered: service 0x%02x version %u instance %u, on port %u, to node %u\n",
               ours[i].service, ours[i].version, ours[i].instance, ours[i].port, node);
    }
    /* The empty NEW_SERVER ends the listing: it carries neither a service nor a port. */
    qrtr_send_new_server(&link->qrtr, node, 0, 0, 0, 0);
}

/* The modem's remote file system: answers what the modem asks it. Defined below. */
static void fuxi_rmtfs_receive(fuxi_modem_link *link, uint32_t src_node, uint32_t src_port, const void *body,
                               uint32_t length);

/* The modem's carrier configuration over TFTP: answers what the modem asks it. Defined below. */
static void fuxi_tftp_receive(fuxi_modem_link *link, uint32_t dst_port, uint32_t src_node, uint32_t src_port,
                              const void *body, uint32_t length);

/* QMI LOC (GNSS) receive handler, defined below. */
static void fuxi_gnss_loc_receive(fuxi_modem_link *link, const uint8_t *body, uint32_t length);

/* The QRTR layer's data hook: one payload for the bridge. The destination port is the bridge's local client port. */
static void fuxi_qrtr_data(void *context, uint32_t dst_port, uint32_t src_node, uint32_t src_port, const void *body,
                           uint32_t length)
{
    fuxi_modem_link *link = context;
    link->rx_packets++;
    /* The service registry's locator is served on its own port, and not by the bridge: it is the host service
       the modem asks where its own services are, and it is answered straight out of the modem's own table. */
    if (dst_port == FUXI_LOCATOR_PORT) {
        fuxi_servreg_receive(link, src_node, src_port, body, length);
        return;
    }
    /* RMTFS is served on its own port too, and not by the bridge: it is the host service the modem asks
       for its own files, and the bridge's client ports do not carry it. */
    if (dst_port == FUXI_RMTFS_PORT) {
        fuxi_rmtfs_receive(link, src_node, src_port, body, length);
        return;
    }
    /* TFTP is served on its own ports, and on the transfer ports a transfer of its own runs over. */
    if (dst_port == FUXI_TFTP_PORT || dst_port == FUXI_TFTP_PORT_ALT ||
        (dst_port >= FUXI_TFTP_TRANSFER_PORT_BASE &&
         dst_port < FUXI_TFTP_TRANSFER_PORT_BASE + FUXI_TFTP_TRANSFER_SLOTS)) {
        fuxi_tftp_receive(link, dst_port, src_node, src_port, body, length);
        return;
    }
    /* The IPA's host service. It is announced so the modem starts its side of the IPA handshake; nothing is
       answered yet, and the message id is logged so the call is on the record before the handshake is written.
       Linux's ipa_qmi.c expects 0x20 (indication register) and 0x35 (driver init complete) here. */
    if (dst_port == FUXI_IPA_HOST_PORT) {
        const uint8_t *m = (const uint8_t *)body;
        const uint32_t message = length >= 7u ? (uint32_t)m[3] | (uint32_t)m[4] << 8 : 0u;
        link->ipa_host_requests++;
        struct ci_msg qmi;
        printf("FUXI_MODEM: the ipa host service was asked message 0x%04x, %u bytes\n", message, length);
        /* The two messages the modem sends here are answered with a result and nothing else: it registers for
           the indications (0x20) and says its driver is up (0x35). Linux's ipa_qmi.c answers both the same way
           (ipa_server_indication_register, ipa_server_driver_init_complete).
           The third step of the handshake, the AP asking the modem's own 0x31 instance 2 to initialise with
           0x21, cannot be sent yet: its request carries the addresses of the tables inside the IPA's local
           memory, and that memory is not mapped on this port. */
        if (length >= 7u && ci_parse((const uint8_t *)body, length, &qmi) &&
            (message == CI_INDICATION_REGISTER || message == CI_DRIVER_INIT_COMPLETE)) {
            uint8_t answer[32];
            const size_t n = ci_success_rsp(answer, sizeof answer, qmi.txn, (uint16_t)message);
            if (n && !qrtr_send_data(&link->qrtr, FUXI_IPA_HOST_PORT, src_node, src_port, answer, (uint32_t)n)) {
                link->ipa_host_answered++;
                printf("FUXI_MODEM: the ipa host answered 0x%04x with a success result\n", message);
            }
        }
        return;
    }
    if (dst_port == FUXI_GNSS_LOC_PORT) {
        fuxi_gnss_loc_receive(link, (const uint8_t *)body, length);
        return;
    }
}

/* The GLINK channel's receive hook: a whole QRTR packet. */
static void fuxi_glink_receive(void *context, ModemGlinkChannel *channel, const uint8_t *data, uint32_t length)
{
    (void)context; (void)channel;
    fuxi_modem_link *link = &fuxi_link;
    qrtr_receive(&link->qrtr, data, length);
}

/* The service registry's locator: answers what the modem asks it.
 *
 * The answer goes back to the node and port the request came from, from the locator's own port, because the
 * modem routes the answer back by the port the request named. The request's bytes and the answer's bytes go
 * to the log, so the wire can be read off the capture: what the modem asked for, and what was told. */
static void fuxi_servreg_receive(fuxi_modem_link *link, uint32_t src_node, uint32_t src_port, const void *body,
                                  uint32_t length)
{
    uint8_t answer[256];
    uint32_t answer_length = 0;
    char wanted[64];
    uint32_t found = 0;
    link->locator_requests++;
    const int served = fuxi_servreg_serve((const uint8_t *)body, length, answer, sizeof answer, &answer_length,
                                          wanted, sizeof wanted, &found);
    if (!served) {
        printf("FUXI_MODEM: the locator was sent %u bytes it cannot answer\n", length);
        return;
    }
    printf("FUXI_MODEM: the locator: the modem asks where \"%s\" is, %u domain%s\n", wanted, found,
           found == 1u ? "" : "s");
    if (qrtr_send_data(&link->qrtr, FUXI_LOCATOR_PORT, src_node, src_port, answer, answer_length)) {
        snprintf(link->last_error, sizeof link->last_error, "the locator's answer was refused");
        return;
    }
    link->locator_answered++;
}

/* Announces the locator to the peer: a NEW_SERVER naming the service, the version and instance it is
   published under, and the local port it is served on.
 *
   The announcement goes to the node the peer's HELLO named, on the peer's control port. The peer reads the
   command word out of the body and not out of the header's type field, the same way it reads the HELLO's.
 *
   Returns 0 when the announcement went out. */
static int fuxi_announce_locator(fuxi_modem_link *link, uint32_t node)
{
    if (qrtr_send_new_server(&link->qrtr, node, FUXI_LOCATOR_SERVICE, FUXI_LOCATOR_VERSION, FUXI_LOCATOR_INSTANCE,
                             FUXI_LOCATOR_PORT)) {
        snprintf(link->last_error, sizeof link->last_error, "the locator's announcement was refused");
        return -1;
    }
    link->locator_announces++;
    /* The peer's HELLO count this announcement answers. The next HELLO moves the count past it, and that is
       what makes the announcement go out again. */
    link->locator_hello_at = link->qrtr.hellos;
    printf("FUXI_MODEM: the locator was announced: service 0x%02x version %u instance %u, on port %u, to node %u\n",
           FUXI_LOCATOR_SERVICE, FUXI_LOCATOR_VERSION, FUXI_LOCATOR_INSTANCE, FUXI_LOCATOR_PORT, node);
    return 0;
}

/* The modem's remote file system: answers what the modem asks it.
 *
 * The answer goes back to the node and port the request came from, from RMTFS's own port, because the
 * modem routes the answer back by the port the request named. Every request's message id goes to the
 * log on one line, and the raw bytes of the first OPEN go to the log with it, so the wire can be read
 * off the capture: what the modem asked for, and what was told. */
static void fuxi_rmtfs_receive(fuxi_modem_link *link, uint32_t src_node, uint32_t src_port, const void *body,
                                uint32_t length)
{
    uint8_t answer[256];
    uint32_t answer_length = 0;
    uint32_t message = 0;
    link->rmtfs_requests++;
    const int served = fuxi_rmtfs_serve(&link->rmtfs, (const uint8_t *)body, length, answer, sizeof answer,
                                        &answer_length, &link->rmtfs_ops, link->rmtfs_context, &message);
    if (!served) {
        printf("FUXI_MODEM: the rmtfs was sent %u bytes it cannot answer\n", length);
        return;
    }
    /* The message id and its name on one line. The names are the reference's
       (hakios.mpss.c, RMTFS_OPEN and the four after it). */
    const char *name = "unknown";
    switch (message) {
    case FUXI_RMTFS_OPEN: name = "OPEN"; break;
    case FUXI_RMTFS_CLOSE: name = "CLOSE"; break;
    case FUXI_RMTFS_RW_IOVEC: name = "RW_IOVEC"; break;
    case FUXI_RMTFS_ALLOC_BUFF: name = "ALLOC_BUFF"; break;
    case FUXI_RMTFS_GET_DEV_ERROR: name = "GET_DEV_ERROR"; break;
    }
    printf("FUXI_MODEM: the rmtfs: the modem asks %s (message %u), %u bytes\n", name, message, length);
    /* The first OPEN's raw bytes: the path the modem asks for is in them, and the path is the whole
       question this round is about. */
    if (message == FUXI_RMTFS_OPEN && link->rmtfs_requests == 1u) {
        printf("FUXI_MODEM: the rmtfs: the first OPEN is %u bytes:", length);
        printf("\n");
    }
    if (qrtr_send_data(&link->qrtr, FUXI_RMTFS_PORT, src_node, src_port, answer, answer_length)) {
        snprintf(link->last_error, sizeof link->last_error, "the rmtfs's answer was refused");
        return;
    }
    link->rmtfs_answered++;
}

/* Announces RMTFS to the peer: a NEW_SERVER naming the service, the version and instance it is published
   under, and the local port it is served on. The instance word is 1: version 1, instance 0.
 *
   Returns 0 when the announcement went out. */
static int fuxi_announce_rmtfs(fuxi_modem_link *link, uint32_t node)
{
    if (qrtr_send_new_server(&link->qrtr, node, FUXI_RMTFS_SERVICE, FUXI_RMTFS_VERSION, FUXI_RMTFS_INSTANCE,
                             FUXI_RMTFS_PORT)) {
        snprintf(link->last_error, sizeof link->last_error, "the rmtfs's announcement was refused");
        return -1;
    }
    link->rmtfs_announces++;
    /* The peer's HELLO count this announcement answers. The next HELLO moves the count past it, and that is
       what makes the announcement go out again. */
    link->rmtfs_hello_at = link->qrtr.hellos;
    printf("FUXI_MODEM: the rmtfs was announced: service 0x%02x version %u instance %u, on port %u, to node %u\n",
           FUXI_RMTFS_SERVICE, FUXI_RMTFS_VERSION, FUXI_RMTFS_INSTANCE, FUXI_RMTFS_PORT, node);
    return 0;
}

/* Announces TFTP to the peer: the modem's carrier configuration, at the two versions the modem may look
   it up under.
 *
   The service is published at version 1 and at version 3, because the modem looks up the version its own
   firmware expects and the reference publishes both (umi_modem_mhi.inc:690-691 and md_tftp_announce: the
   SDX55 looks up v3). A modem that looks up either one finds the service.
 *
   Returns 0 when both announcements went out. */
static int fuxi_announce_tftp(fuxi_modem_link *link, uint32_t node)
{
    if (qrtr_send_new_server(&link->qrtr, node, FUXI_TFTP_SERVICE, FUXI_TFTP_VERSION, FUXI_TFTP_INSTANCE,
                             FUXI_TFTP_PORT)) {
        snprintf(link->last_error, sizeof link->last_error, "the tftp's announcement was refused");
        return -1;
    }
    if (qrtr_send_new_server(&link->qrtr, node, FUXI_TFTP_SERVICE, FUXI_TFTP_VERSION_ALT, FUXI_TFTP_INSTANCE,
                             FUXI_TFTP_PORT_ALT)) {
        snprintf(link->last_error, sizeof link->last_error, "the tftp's second announcement was refused");
        return -1;
    }
    link->tftp_announces++;
    /* The peer's HELLO count this announcement answers. The next HELLO moves the count past it, and that is
       what makes the announcement go out again. */
    link->tftp_hello_at = link->qrtr.hellos;
    printf("FUXI_MODEM: the tftp was announced: service 0x%04x version %u and %u instance %u, on port %u and %u, to node %u\n",
           FUXI_TFTP_SERVICE, FUXI_TFTP_VERSION, FUXI_TFTP_VERSION_ALT, FUXI_TFTP_INSTANCE, FUXI_TFTP_PORT,
           FUXI_TFTP_PORT_ALT, node);
    return 0;
}

/* The board's adapter sends one TFTP packet out. */
static int fuxi_tftp_send(void *context, uint32_t src_port, uint32_t dst_node, uint32_t dst_port, const uint8_t *body,
                          uint32_t length)
{
    fuxi_modem_link *link = context;
    return qrtr_send_data(&link->qrtr, src_port, dst_node, dst_port, body, length);
}

static void fuxi_tftp_receive(fuxi_modem_link *link, uint32_t dst_port, uint32_t src_node, uint32_t src_port,
                              const void *body, uint32_t length)
{
    uint32_t opcode = 0;
    uint32_t wide = 0;
    const int served = fuxi_tftp_serve(&link->tftp, dst_port, src_node, src_port, (const uint8_t *)body, length,
                                        &link->tftp_ops, link, &opcode, &wide);
    if (!served) return;
    if (opcode == FUXI_TFTP_ERROR) {
        printf("FUXI_MODEM: the tftp: ERROR (opcode %u%s), %u bytes, on port %u\n", opcode,
               wide ? ", wide" : "", length, dst_port);
    }
}

/* ---- QMI LOC (service 0x10) GNSS client ---- */

static inline uint16_t loc_rd16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t loc_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t loc_rd64(const uint8_t *p)
{
    return (uint64_t)loc_rd32(p) | ((uint64_t)loc_rd32(p + 4) << 32);
}

static uint32_t loc_f32_to_u32_x10(uint32_t bits)
{
    uint32_t sign = bits >> 31;
    int32_t exp = (int32_t)((bits >> 23) & 0xffu) - 127;
    uint32_t mant = bits & 0x7fffffu;
    if (sign || exp == 128 || (exp == -127 && mant == 0)) return 0;
    uint64_t val = (uint64_t)(mant | 0x800000u) * 10ull;
    int32_t shift = 23 - exp;
    if (shift >= 64) return 0;
    if (shift > 0) val >>= shift;
    else if (shift < 0) {
        if (-shift >= 20) return 999999u;
        val <<= (-shift);
    }
    return val > 999999u ? 999999u : (uint32_t)val;
}

static int fuxi_gnss_send_qmi(fuxi_modem_link *link, uint16_t msg_id, const uint8_t *tlvs, uint16_t tlv_len)
{
    uint8_t buf[96];
    if ((size_t)tlv_len + 7u > sizeof buf) return -1;
    uint16_t txn = ++link->loc_txn;
    if (txn == 0) txn = ++link->loc_txn;
    buf[0] = 0x00; /* QMI_REQUEST */
    buf[1] = (uint8_t)(txn & 0xffu);
    buf[2] = (uint8_t)(txn >> 8);
    buf[3] = (uint8_t)(msg_id & 0xffu);
    buf[4] = (uint8_t)(msg_id >> 8);
    buf[5] = (uint8_t)(tlv_len & 0xffu);
    buf[6] = (uint8_t)(tlv_len >> 8);
    if (tlv_len) memcpy(buf + 7, tlvs, tlv_len);
    return qrtr_send_data(&link->qrtr, FUXI_GNSS_LOC_PORT, link->loc_node, link->loc_port, buf, (uint32_t)(7u + tlv_len));
}

static int fuxi_gnss_send_reg_events(fuxi_modem_link *link)
{
    /* QMI_LOC_REG_EVENTS_REQ (0x0021):
     * TLV 0x01 (8B LE): eventRegMask = POSITION_REPORT(0x1) | GNSS_SV_INFO(0x2)
     * TLV 0x10 (3B):    Client String ID = "AFW" (required on SM8550+)
     * TLV 0x11 (4B LE): Client Type = 1 (QMI_LOC_CLIENT_TYPE_AFW)
     */
    uint8_t tlvs[32];
    uint16_t off = 0;
    tlvs[off++] = 0x01; tlvs[off++] = 8; tlvs[off++] = 0;
    uint64_t mask = 0x0000000000000003ull;
    for (unsigned i = 0; i < 8; ++i) tlvs[off++] = (uint8_t)((mask >> (8 * i)) & 0xffu);
    tlvs[off++] = 0x10; tlvs[off++] = 3; tlvs[off++] = 0;
    tlvs[off++] = 'A'; tlvs[off++] = 'F'; tlvs[off++] = 'W';
    tlvs[off++] = 0x11; tlvs[off++] = 4; tlvs[off++] = 0;
    tlvs[off++] = 1; tlvs[off++] = 0; tlvs[off++] = 0; tlvs[off++] = 0;
    int rc = fuxi_gnss_send_qmi(link, 0x0021u, tlvs, off);
    if (rc == 0) printf("[gnss] sent QMI_LOC_REG_EVENTS (mask=0x3, client=AFW) to node=%u port=%u\n", link->loc_node, link->loc_port);
    return rc;
}

static int fuxi_gnss_send_set_op_mode(fuxi_modem_link *link)
{
    /* QMI_LOC_SET_OPERATION_MODE_REQ (0x004A): TLV 0x01 (4B LE) = 4 (STANDALONE) */
    uint8_t tlvs[7];
    tlvs[0] = 0x01; tlvs[1] = 4; tlvs[2] = 0;
    tlvs[3] = 4; tlvs[4] = 0; tlvs[5] = 0; tlvs[6] = 0;
    int rc = fuxi_gnss_send_qmi(link, 0x004Au, tlvs, sizeof tlvs);
    if (rc == 0) printf("[gnss] sent QMI_LOC_SET_OPERATION_MODE (STANDALONE=4)\n");
    return rc;
}

static void fuxi_gnss_send_utc_time(fuxi_modem_link *link)
{
    /* QMI_LOC_INJECT_UTC_TIME_REQ (0x0038):
     * TLV 0x01 (8B LE): UTC time in ms since Unix epoch
     * TLV 0x02 (4B LE): uncertainty in ms (10000 ms)
     * TLV 0x10 (4B LE): time source = 1 (AP)
     */
    clock_sec_t secs = 0;
    clock_nsec_t nsecs = 0;
    clock_get_calendar_nanotime(&secs, &nsecs);
    if (secs < 1700000000u) return;
    uint64_t utc_ms = (uint64_t)secs * 1000ull + (uint64_t)(nsecs / 1000000u);
    uint8_t tlvs[25];
    uint16_t off = 0;
    tlvs[off++] = 0x01; tlvs[off++] = 8; tlvs[off++] = 0;
    for (unsigned i = 0; i < 8; ++i) tlvs[off++] = (uint8_t)((utc_ms >> (8 * i)) & 0xffu);
    uint32_t unc = 10000u;
    tlvs[off++] = 0x02; tlvs[off++] = 4; tlvs[off++] = 0;
    for (unsigned i = 0; i < 4; ++i) tlvs[off++] = (uint8_t)((unc >> (8 * i)) & 0xffu);
    tlvs[off++] = 0x10; tlvs[off++] = 4; tlvs[off++] = 0;
    tlvs[off++] = 1; tlvs[off++] = 0; tlvs[off++] = 0; tlvs[off++] = 0;
    if (fuxi_gnss_send_qmi(link, 0x0038u, tlvs, off) == 0) {
        printf("[gnss] injected AP UTC time (%llu ms)\n", (unsigned long long)utc_ms);
    }
}

static int fuxi_gnss_send_start(fuxi_modem_link *link)
{
    /* QMI_LOC_START_REQ (0x0022):
     * TLV 0x01 (1B): sessionId = 1
     * TLV 0x10 (4B): fixRecurrence = 1 (PERIODIC)
     * TLV 0x12 (4B): intermediateReportState = 1 (ENABLE)
     * TLV 0x13 (4B): minInterval = 1000 ms
     */
    uint8_t tlvs[32];
    uint16_t off = 0;
    tlvs[off++] = 0x01; tlvs[off++] = 1; tlvs[off++] = 0; tlvs[off++] = 1;
    tlvs[off++] = 0x10; tlvs[off++] = 4; tlvs[off++] = 0;
    tlvs[off++] = 1; tlvs[off++] = 0; tlvs[off++] = 0; tlvs[off++] = 0;
    tlvs[off++] = 0x12; tlvs[off++] = 4; tlvs[off++] = 0;
    tlvs[off++] = 1; tlvs[off++] = 0; tlvs[off++] = 0; tlvs[off++] = 0;
    tlvs[off++] = 0x13; tlvs[off++] = 4; tlvs[off++] = 0;
    tlvs[off++] = (uint8_t)(1000u & 0xffu); tlvs[off++] = (uint8_t)((1000u >> 8) & 0xffu);
    tlvs[off++] = 0; tlvs[off++] = 0;
    int rc = fuxi_gnss_send_qmi(link, 0x0022u, tlvs, off);
    if (rc == 0) printf("[gnss] sent QMI_LOC_START (session=1 periodic 1Hz)\n");
    return rc;
}

static volatile uint32_t gGnssDisplayOn = 1u;

void fuxi_gnss_display_power(bool on)
{
    __atomic_store_n(&gGnssDisplayOn, on ? 1u : 0u, __ATOMIC_RELEASE);
}

static int fuxi_gnss_send_stop(fuxi_modem_link *link)
{
    /* QMI_LOC_STOP_REQ (0x0023): TLV 0x01 (1B) sessionId = 1 */
    uint8_t tlvs[4] = { 0x01u, 1u, 0u, 1u };
    int rc = fuxi_gnss_send_qmi(link, 0x0023u, tlvs, 4u);
    if (rc == 0) printf("[gnss] sent QMI_LOC_STOP (screen off)\n");
    return rc;
}

static void fuxi_gnss_loc_poll(fuxi_modem_link *link)
{
    if (!link->loc_found || !link->ready) return;
    const uint32_t now = fuxi_modem_now_ms();
    const bool dispOn = __atomic_load_n(&gGnssDisplayOn, __ATOMIC_ACQUIRE) != 0u;
    if (!dispOn) {
        if (link->loc_state == 3 || link->loc_state == 2) {
            if (fuxi_gnss_send_stop(link) == 0) {
                link->loc_state = 4;
                link->loc_last_tx_ms = now;
            }
        }
        return;
    }
    if (link->loc_state == 4) {
        link->loc_last_tx_ms = now;
        if (fuxi_gnss_send_start(link) == 0) link->loc_state = 2;
        return;
    }
    if (link->loc_state == 0) {
        if (link->loc_last_tx_ms && (uint32_t)(now - link->loc_last_tx_ms) < 1000u) return;
        link->loc_last_tx_ms = now;
        if (fuxi_gnss_send_reg_events(link) == 0) link->loc_state = 1;
    } else if (link->loc_state == 1) {
        if ((uint32_t)(now - link->loc_last_tx_ms) >= 3000u) {
            link->loc_last_tx_ms = now;
            (void)fuxi_gnss_send_reg_events(link);
        }
    } else if (link->loc_state == 2) {
        if ((uint32_t)(now - link->loc_last_tx_ms) >= 3000u) {
            link->loc_last_tx_ms = now;
            (void)fuxi_gnss_send_start(link);
        }
    }
}

static void fuxi_gnss_loc_receive(fuxi_modem_link *link, const uint8_t *body, uint32_t length)
{
    if (length < 7u) return;
    const uint8_t ctrl = body[0];
    const uint16_t msg_id = loc_rd16(body + 3);
    const uint16_t tlv_len = loc_rd16(body + 5);
    if (7u + (uint32_t)tlv_len > length) return;
    const uint8_t *p = body + 7;
    const uint8_t *end = p + tlv_len;

    if (ctrl == 0x02u) { /* QMI_RESPONSE */
        uint16_t result = 0xffffu, err = 0xffffu;
        while (p + 3 <= end) {
            uint8_t tag = p[0];
            uint16_t n = loc_rd16(p + 1);
            p += 3;
            if (p + n > end) break;
            if (tag == 0x02u && n >= 4u) {
                result = loc_rd16(p);
                err = loc_rd16(p + 2);
            }
            p += n;
        }
        printf("[gnss] QMI_LOC resp 0x%04x txn=%u len=%u result=%u err=%u\n", msg_id, loc_rd16(body + 1), length, result, err);
        if (msg_id == 0x0021u && result == 0u) {
            link->loc_last_tx_ms = fuxi_modem_now_ms();
            (void)fuxi_gnss_send_set_op_mode(link);
            fuxi_gnss_send_utc_time(link);
            if (fuxi_gnss_send_start(link) == 0) link->loc_state = 2;
        } else if (msg_id == 0x0022u && result == 0u) {
            link->loc_state = 3;
            printf("[gnss] QMI_LOC session active\n");
        }
        return;
    }

    if (ctrl != 0x04u) return; /* Only handle indications below */

    if (msg_id == 0x0025u) { /* QMI_LOC_EVENT_GNSS_SV_INFO_IND */
        uint32_t reported = 0, tracked = 0, max_snr_x10 = 0;
        while (p + 3 <= end) {
            uint8_t tag = p[0];
            uint16_t n = loc_rd16(p + 1);
            p += 3;
            if (p + n > end) break;
            if (tag == 0x10u && n >= 1u) {
                uint8_t cnt = p[0];
                if ((uint32_t)n >= 1u + 28u * (uint32_t)cnt) {
                    reported = cnt;
                    for (uint8_t i = 0; i < cnt; ++i) {
                        const uint8_t *sv = p + 1u + 28u * (uint32_t)i;
                        uint32_t valid_mask = loc_rd32(sv + 0);
                        uint32_t sv_status = loc_rd32(sv + 11);
                        if (sv_status == 3u) tracked++;
                        if (valid_mask & 0x80u) { /* QMI_LOC_SATELLITE_VALID_INFORMATION_SIGNAL_TO_NOISE_RATIO (1 << 7) */
                            uint32_t snr10 = loc_f32_to_u32_x10(loc_rd32(sv + 24));
                            if (snr10 > max_snr_x10) max_snr_x10 = snr10;
                        }
                    }
                }
            }
            p += n;
        }
        link->loc_sv_count++;
        link->gnss_fix.version = 1;
        link->gnss_fix.sv_reported = reported;
        link->gnss_fix.sv_tracked = tracked;
        link->gnss_fix.max_snr_x10 = max_snr_x10;
        link->gnss_fix.seq++;
        const uint32_t now = fuxi_modem_now_ms();
        if (link->loc_sv_count <= 3u || (uint32_t)(now - link->loc_last_log_ms) >= 60000u) {
            link->loc_last_log_ms = now;
            printf("[gnss] SV info #%u reported=%u tracked=%u max_snr=%u.%u\n",
                   link->loc_sv_count, reported, tracked, max_snr_x10 / 10u, max_snr_x10 % 10u);
        }
        return;
    }

    if (msg_id == 0x0024u) { /* QMI_LOC_EVENT_POSITION_REPORT_IND */
        uint32_t status = 0xffu, tech = 0, sv_used = 0, has_lat = 0, has_lon = 0, has_alt = 0;
        uint64_t lat_bits = 0, lon_bits = 0, utc_ms = 0;
        uint32_t hacc_bits = 0, alt_bits = 0, vacc_bits = 0, speed_bits = 0, heading_bits = 0;
        while (p + 3 <= end) {
            uint8_t tag = p[0];
            uint16_t n = loc_rd16(p + 1);
            p += 3;
            if (p + n > end) break;
            switch (tag) {
            case 0x01u: if (n == 4u) status = loc_rd32(p); break;
            case 0x10u: if (n == 8u) { lat_bits = loc_rd64(p); has_lat = 1; } break;
            case 0x11u: if (n == 8u) { lon_bits = loc_rd64(p); has_lon = 1; } break;
            case 0x12u: if (n == 4u) hacc_bits = loc_rd32(p); break;
            case 0x16u: if (n == 4u && !has_alt) { alt_bits = loc_rd32(p); has_alt = 1; } break;
            case 0x17u: if (n == 4u) { alt_bits = loc_rd32(p); has_alt = 1; } break;
            case 0x18u: if (n == 4u) speed_bits = loc_rd32(p); break;
            case 0x1au: if (n == 4u) heading_bits = loc_rd32(p); break;
            case 0x1cu: if (n == 4u) vacc_bits = loc_rd32(p); break;
            case 0x1eu: if (n == 8u) utc_ms = loc_rd64(p); break;
            case 0x23u: if (n == 4u) tech = loc_rd32(p); break;
            case 0x2cu: if (n >= 1u) sv_used = p[0]; break;
            }
            p += n;
        }
        const uint32_t valid = (status == 0u && has_lat && has_lon) ? 1u : 0u;
        const uint32_t was_valid = link->gnss_fix.valid;
        link->loc_pos_count++;
        link->gnss_fix.version = 1;
        link->gnss_fix.status = status;
        link->gnss_fix.valid = valid;
        link->gnss_fix.tech_mask = tech;
        link->gnss_fix.sv_used = sv_used;
        link->gnss_fix.has_alt = has_alt;
        if (valid) {
            link->gnss_fix.utc_ms = utc_ms;
            link->gnss_fix.lat_bits = lat_bits;
            link->gnss_fix.lon_bits = lon_bits;
            link->gnss_fix.hacc_bits = hacc_bits;
            link->gnss_fix.alt_bits = alt_bits;
            link->gnss_fix.vacc_bits = vacc_bits;
            link->gnss_fix.speed_bits = speed_bits;
            link->gnss_fix.heading_bits = heading_bits;
        }
        link->gnss_fix.seq++;
        const uint32_t now = fuxi_modem_now_ms();
        if ((valid && !was_valid) || link->loc_pos_count <= 3u || (uint32_t)(now - link->loc_last_log_ms) >= 60000u) {
            link->loc_last_log_ms = now;
            uint32_t h10 = loc_f32_to_u32_x10(hacc_bits);
            /* NEVER print raw lat/lon coordinates! */
            printf("[gnss] POS #%u status=%u valid=%u tech=0x%x hacc=%u.%um sv_used=%u sv_trk=%u/%u max_snr=%u.%u\n",
                   link->loc_pos_count, status, valid, tech, h10 / 10u, h10 % 10u, sv_used,
                   link->gnss_fix.sv_tracked, link->gnss_fix.sv_reported,
                   link->gnss_fix.max_snr_x10 / 10u, link->gnss_fix.max_snr_x10 % 10u);
        }
    }
}

int fuxi_gnss_get_fix(void *out, unsigned size)
{
    if (!out || size < sizeof(fuxi_gnss_fix_t)) return -1;
    fuxi_modem_link *link = &fuxi_link;
    memcpy(out, &link->gnss_fix, sizeof(fuxi_gnss_fix_t));
    return (int)sizeof(fuxi_gnss_fix_t);
}

static void fuxi_glink_state(void *context, ModemGlinkChannel *channel, int up)
{
    (void)context; (void)channel;
    if (up) fuxi_link.ready = 1;
}

/* The bytes that go out on the wire. The receive-side trace shows what the modem sent; this one shows what we sent,
   which is the only way to tell a lookup the modem ignored from a lookup that never left. */

/* Sends the first HELLO, once there is a channel to send it on. */
static void fuxi_send_hello(void)
{
    if (!fuxi_link.hello_pending) return;
    /* The first HELLO goes to the broadcast node: the modem's node id is not known until its own HELLO arrives. The
       reply HELLO, sent by the protocol layer, is addressed to the node id the modem carried. */
    const int result = qrtr_send(&fuxi_link.qrtr, QRTR_NODE_BCAST, QRTR_PORT_CTRL, QRTR_TYPE_HELLO, 0, 0);
    if (result == 0) {
        fuxi_link.hello_pending = 0;
        fuxi_link.hello_sent = 1;
        return;
    }
    /* The channel is up but the remote has no intent yet: ask again on the next event. */
    fuxi_link.tx_again++;
}
/* Finds an item in the modem's partition and returns its bytes. */
static volatile uint8_t *fuxi_item(fuxi_modem_link *link, uint16_t id, uint32_t *size)
{
    uint32_t at = 0, bytes = 0;
    if (qcom_smem_find(&link->smem, &link->partition, id, &at, &bytes)) return 0;
    if (size) *size = bytes;
    return link->config.smem_base + at;
}

/* Brings the modem's GLINK link up: the descriptor's four words are the two FIFO heads and tails, the FIFO_0 item is
   the transmit side and FIFO_1 the receive side. */
static int fuxi_glink_start(fuxi_modem_link *link)
{
    uint32_t desc_size = 0, tx_size = 0, rx_size = 0;
    volatile uint8_t *desc = fuxi_item(link, FUXI_GLINK_DESC_ITEM, &desc_size);
    volatile uint8_t *tx = fuxi_item(link, FUXI_GLINK_TX_ITEM, &tx_size);
    volatile uint8_t *rx = fuxi_item(link, FUXI_GLINK_RX_ITEM, &rx_size);
    if (!desc || desc_size < FUXI_GLINK_DESC_BYTES || !tx || !tx_size || !rx || !rx_size) {
        snprintf(link->last_error, sizeof link->last_error,
                 "glink items missing (desc %u, tx %u, rx %u)", desc_size, tx_size, rx_size);
        return -1;
    }
    /* The descriptor holds, in order, the transmit tail, transmit head, receive tail and receive head. Linux reads
       them as descs[0..3] (drivers/rpmsg/modem_glink_smem.c) and resets the two it owns to zero. */
    volatile uint32_t *words = (volatile uint32_t *)desc;
    const ModemGlinkFifo tx_fifo = {&words[1], &words[0], tx, tx_size};
    const ModemGlinkFifo rx_fifo = {&words[3], &words[2], rx, rx_size};
    modem_glink_init(&link->glink, tx_fifo, rx_fifo, link->config.kick, link->config.kick_context);

    static uint8_t *storage;   /* fuxi 2026-11-26: heap, see fuxi_link_get */
    if (!storage) storage = (uint8_t *)IOMallocZero(FUXI_IPCRTR_INTENT_SIZE * FUXI_IPCRTR_INTENT_COUNT);
    if (!storage) return -1;
    const ModemGlinkClient client = {fuxi_glink_state, fuxi_glink_receive};
    /* The modem opens the channel, so the adapter answers rather than opening it. */
    link->channel = modem_glink_channel(&link->glink, FUXI_IPCRTR_CHANNEL, FUXI_IPCRTR_INTENT_SIZE,
                                       FUXI_IPCRTR_INTENT_COUNT, storage, &client, link, 0);
    if (!link->channel) {
        snprintf(link->last_error, sizeof link->last_error, "glink channel %s refused", FUXI_IPCRTR_CHANNEL);
        link->open_failures++;
        return -1;
    }
    return 0;
}

/* Starts the modem's QRTR: finds the partition, brings up the link, and says HELLO. */
int fuxi_modem_start(const fuxi_modem_link_config *config)
{
    fuxi_modem_link *link = &fuxi_link;
    __builtin_memset(link, 0, sizeof *link);
    link->config = *config;
    link->smem.base = config->smem_base;
    link->smem.size = config->smem_size;
    /* The board's adapter for RMTFS: the partition reads and the buffer. */
    link->rmtfs_ops = config->rmtfs_ops;
    link->rmtfs_context = config->rmtfs_context;
    /* The board's adapter for TFTP: the modem's own files, read only. */
    link->tftp_ops = config->tftp_ops;
    link->tftp_context = config->tftp_context;
    /* The send hook is the link's own: the protocol half needs to put its answers on the wire. */
    if (!link->tftp_ops.send) link->tftp_ops.send = fuxi_tftp_send;
    if (qcom_smem_partition(&link->smem, QCOM_SMEM_HOST_APPS, FUXI_MODEM_PID, &link->partition)) {
        snprintf(link->last_error, sizeof link->last_error, "no SMEM partition with the modem (pid %u)", FUXI_MODEM_PID);
        return -1;
    }
    if (fuxi_glink_start(link)) return -1;

    qrtr_init(&link->qrtr, FUXI_QRTR_LOCAL_NODE, fuxi_qrtr_send, fuxi_qrtr_new_server, link);
    qrtr_set_data_handler(&link->qrtr, fuxi_qrtr_data);
    qrtr_set_lookup_handler(&link->qrtr, fuxi_qrtr_lookup);
    /* The HELLO is owed, not sent: the GLINK channel is only up once the modem opens it, and a HELLO sent before
       that is dropped by the link with nothing to show for it. The owner's poll sends it as soon as the channel is
       up. */
    link->hello_pending = 1;
    return 0;
}

/* The owner's poll: runs the GLINK, then answers what the modem asked for. */
/* Announces the IPA's host service, the same way the other three are announced and for the same reason. */
static int fuxi_announce_ipa_host(fuxi_modem_link *link, uint32_t node)
{
    if (qrtr_send_new_server(&link->qrtr, node, FUXI_IPA_HOST_SERVICE, FUXI_IPA_HOST_VERSION,
                             FUXI_IPA_HOST_INSTANCE, FUXI_IPA_HOST_PORT)) {
        snprintf(link->last_error, sizeof link->last_error, "the ipa host announcement was refused");
        return -1;
    }
    link->ipa_host_announces++;
    link->ipa_host_hello_at = link->qrtr.hellos;
    printf("FUXI_MODEM: the ipa host was announced: service 0x%02x version %u instance %u, on port %u, to node %u\n",
           FUXI_IPA_HOST_SERVICE, FUXI_IPA_HOST_VERSION, FUXI_IPA_HOST_INSTANCE, FUXI_IPA_HOST_PORT, node);
    return 0;
}

void fuxi_modem_poll(void)
{
    fuxi_modem_link *link = &fuxi_link;
    if (!link->channel) return;
    modem_glink_poll(&link->glink);
    /* The IPA's windows, mapped once the link is up: the addresses are the device tree's, and mapping them is the
       step that has to come before the handshake's INIT_DRIVER can carry anything real. */
    /* The packet the link could not take when it had no room for it. */
    if (link->tx_hold_valid && link->channel) {
        /* Offered ten times a second and not on every poll: the poll runs on the order of hundreds of thousands of
           times a second when the poller is idle, and the first version of this retry counted 97 million attempts
           in ten minutes while the modem held every intent. */
        const uint32_t held_now = fuxi_modem_now_ms();
        if ((uint32_t)(held_now - link->tx_hold_at) < 100u) goto tx_hold_done;
        link->tx_hold_at = held_now;
        link->tx_retried++;
        const int again = modem_glink_send(&link->glink, link->channel, link->tx_hold, link->tx_hold_length);
        if (again == ModemGlinkOk) {
            /* The held packet carried the header of its send, confirm bit included: a retry that succeeds is the
               send of that confirm, and it is the only place it can be reported. */
            if (link->tx_hold_length >= 24u) {
                const uint8_t *h = link->tx_hold;
                const uint32_t confirm = (uint32_t)h[16] | (uint32_t)h[17] << 8 | (uint32_t)h[18] << 16 | (uint32_t)h[19] << 24;
                if (confirm) {
                    const uint32_t node = (uint32_t)h[24] | (uint32_t)h[25] << 8 | (uint32_t)h[26] << 16 | (uint32_t)h[27] << 24;
                    const uint32_t port = (uint32_t)h[28] | (uint32_t)h[29] << 8 | (uint32_t)h[30] << 16 | (uint32_t)h[31] << 24;
                    const uint32_t src = (uint32_t)h[2] | (uint32_t)h[3] << 8 | (uint32_t)h[4] << 16 | (uint32_t)h[5] << 24;
                    printf("COACHZ qrtr_confirm: confirm_sent node %u port %u pending %u src %u matched 0\n", node, port,
                           qrtr_flow_pending(&link->qrtr, node, port), src);
                }
            }
            link->tx_hold_valid = 0;
            link->tx_packets++;
            link->tx_resumed++;
        }
    }
tx_hold_done:;
    /* The HELLO waits here: by the time the channel is up there is somewhere to send it. */
    if (link->hello_pending && link->ready) fuxi_send_hello();
    /* The answer to the modem's HELLO is owed until the link has room for it: the remote's receive intent is still
       held by the packet that carried the HELLO. */
    if (link->qrtr.hello_reply_owed) qrtr_flush_hello_reply(&link->qrtr);
    /* The service registry's locator is announced to the modem, once the link is up and again on every
       router HELLO.
     *
     * The modem waits for two AP-side services before it brings its stack up, and the locator is one of them.
     * It learns of the service only from the announcement, so an announcement that is not repeated on the
     * peer's next HELLO leaves the peer without it: the peer sends HELLO again whenever it (re)opens its
     * link, and answers it with the services it wants. */
    /* The second state: the QRTR node is known and its HELLO handshake is done, so the AP can address the modem.
       Printed once, on the first poll where both hold. */
    if (link->ready && link->qrtr.remote_node_known && !link->stage2_logged) {
        link->stage2_logged = 1;
        printf("FUXI_STAGE 2/4 qrtr: the modem node is discovered and the IPC handshake is done\n");
    }
    if (link->ready && link->qrtr.remote_node_known) {
        if (!link->locator_announced) {
            /* A refused announcement is tried again on the next poll: the link had no room, and the flag is
               only set once the announcement has actually gone out. */
            if (fuxi_announce_locator(link, link->qrtr.remote_node) == 0) link->locator_announced = 1;
        } else if (link->qrtr.hellos > link->locator_hello_at) {
            fuxi_announce_locator(link, link->qrtr.remote_node);
        }
    }
    /* RMTFS is announced the same way, and for the same reason: the modem learns of it only from the
       announcement, and an announcement that is not repeated on the peer's next HELLO leaves the peer
       without it. */
    if (link->ready && link->qrtr.remote_node_known) {
        if (!link->rmtfs_announced) {
            if (fuxi_announce_rmtfs(link, link->qrtr.remote_node) == 0) link->rmtfs_announced = 1;
        } else if (link->qrtr.hellos > link->rmtfs_hello_at) {
            fuxi_announce_rmtfs(link, link->qrtr.remote_node);
        }
    }
    /* TFTP is announced the same way as the other two, and for the same reason: the modem learns of the
       service only from the announcement, and an announcement that is not repeated on the peer's next HELLO
       leaves the peer without it. The modem looks up the version its own firmware expects, so both versions
       are published. */
    if (link->ready && link->qrtr.remote_node_known) {
        if (!link->tftp_announced) {
            if (fuxi_announce_tftp(link, link->qrtr.remote_node) == 0) link->tftp_announced = 1;
        } else if (link->qrtr.hellos > link->tftp_hello_at) {
            fuxi_announce_tftp(link, link->qrtr.remote_node);
        }
    }
    /* The IPA's host service, announced the same way: the modem learns of it only from the announcement. */
    if (link->ready && link->qrtr.remote_node_known) {
        if (!link->ipa_host_announced) {
            if (fuxi_announce_ipa_host(link, link->qrtr.remote_node) == 0) link->ipa_host_announced = 1;
        } else if (link->qrtr.hellos > link->ipa_host_hello_at) {
            fuxi_announce_ipa_host(link, link->qrtr.remote_node);
        }
    }
    /* The services the bridge wants, asked for by name. The modem does not publish its whole list on its own: it
       answers a lookup with the services that match (Linux net/qrtr/ns.c, ctrl_cmd_new_lookup and lookup_notify),
       and a client that never asks never learns. The lookup is asked for once the modem's node is known, because the
       answer is addressed to the node the lookup came from. */
    if (link->ready && link->qrtr.remote_node_known && !link->lookup_sent) {
        link->lookup_sent = 1;
        /* Service 0 and instance 0 match anything, so this one lookup asks for the whole list
           (Linux ns.c: `if (lookup->service && lookup->service != service) continue;`). */
        if (qrtr_send_lookup(&link->qrtr, 0, 0, 0)) {
            snprintf(link->last_error, sizeof link->last_error, "the service lookup was refused");
        } else {
            link->lookup_packets++;
        }
    }
    /* The wildcard lookup is asked again and again, on both of the nodes the peer named.
     *
     * Two facts from the wire make this necessary. The modem's answer to the wildcard lookup was two services
     * and then nothing: no empty NEW_SERVER, which upstream uses to end a listing. So the listing was cut short,
     * and a service that the modem registers a moment later is not in it. And the modem's own name service runs on
     * the node its HELLO body names, not the node its header names, so a lookup that goes only to the header's
     * node does not reach the whole list.
     *
     * The re-ask is the only way to learn a service that appears later: a service the bridge has not seen cannot
     * be asked for by name, and the name service does not announce what appears later. It is asked every
     * kWildcardEvery polls, which is a few seconds, so a service that shows up is bound within a few seconds of
     * its appearing. */
    if (link->ready && link->qrtr.remote_node_known && link->lookup_sent) {
        const uint32_t now = fuxi_modem_now_ms();
        if (!link->wildcard_at) link->wildcard_at = now;
        if (now - link->wildcard_at >= kWildcardEveryMs) {
            link->wildcard_at = now;
            const uint32_t nodes[2] = { link->qrtr.remote_node, link->qrtr.peer_node };
            for (unsigned k = 0; k < 2; ++k) {
                if (k == 1 && (!link->qrtr.peer_node_known || link->qrtr.peer_node == link->qrtr.remote_node))
                    continue;
                if (qrtr_send_lookup_to(&link->qrtr, nodes[k], 0, 0, 0) == 0) link->lookup_packets++;
                else link->lookup_again++;
            }
        }
    }
    /* The wildcard lookup only reaches what the modem publishes on its own initiative. The service the bridge
       needs is asked for by name: the lookup's service id and the version in the low byte of the instance word
       (Linux drivers/soc/qcom/qmi_interface.c, qmi_send_new_lookup). The names are swept one after another, and
       each is asked on both of the nodes the peer named: the one in its HELLO header and the one in its HELLO
       body, which are not the same. A service the peer holds on the body's node is not reachable from the
       header's node, so a lookup that goes only to the header's node finds nothing.

       The instance word is the other half of the question. Linux's name service matches it loosely
       (Linux net/qrtr/ns.c, server_match: a lookup with instance 0 matches any instance), but the modem's
       answer to a wildcard lookup shows its own instances, and a named lookup with instance 0 was answered
       with silence. So each name is asked twice: once with the instance the peer announced and once with
       instance 0. The two controls, 0x42 and 0x2b, are asked with the instance the peer announced, because
       they are the ones whose instances are known. */
    static const struct {
        uint32_t service, version, instance;
    } fuxi_wanted[] = {
        {0x40u, 0u, 0u},    /* SERVREG_LOC: the locator, the one service that lists the modem's services */
        {0x40u, 1u, 0u},
        {0x40u, 1u, 1u},
        {0x10u, 0u, 0u}, {0x10u, 0u, 0u},
    };
    if (link->ready && link->qrtr.remote_node_known && link->lookup_sent &&
        link->wanted_done < sizeof fuxi_wanted / sizeof fuxi_wanted[0]) {
        const uint32_t service = fuxi_wanted[link->wanted_done].service;
        const uint32_t version = fuxi_wanted[link->wanted_done].version;
        const uint32_t instance = fuxi_wanted[link->wanted_done].instance;
        /* Each lookup is asked on both nodes, one per poll, so the link has room and the log says which
           node was asked. */
        uint32_t node = link->qrtr.remote_node;
        if (link->qrtr.peer_node_known && link->qrtr.peer_node != link->qrtr.remote_node &&
            (link->wanted_done & 1u))
            node = link->qrtr.peer_node;
        if (qrtr_send_lookup_to(&link->qrtr, node, service, version, instance) == 0) {
            link->lookup_packets++;
            printf("FUXI_MODEM: the lookup for service 0x%02x version %u instance %u went out to node %u\n",
                   service, version, instance, node);
            link->wanted_done++;
        } else {
            /* The link had no room. The same lookup is tried again on the next poll. */
            link->lookup_again++;
        }
    }
    /* Drive QMI LOC (GNSS) session once service 0x10 is discovered. */
    fuxi_gnss_loc_poll(link);
}

/* What the link has seen, for the board's own probe to read. */
void fuxi_modem_status(fuxi_modem_link_status *status)
{
    if (!status) return;
    fuxi_modem_link *link = &fuxi_link;
    /* The caller's struct is not cleared: the counts below are read one at a time and the caller keeps its own
     * copy of the earlier ones. Only the fields this function does not fill are cleared. */
    status->ready = link->ready;
    status->hello_sent = link->hello_sent;
    status->rx_packets = link->rx_packets;
    status->tx_packets = link->tx_packets;
    status->tx_again = link->tx_again;
    status->open_failures = link->open_failures;
    status->qrtr_servers = link->qrtr.servers;
    status->glink_rx_messages = link->glink.rx_messages;
    status->glink_tx_messages = link->glink.tx_messages;
    status->glink_rx_data = link->glink.rx_data;
    status->glink_dropped = link->glink.dropped;
    status->glink_unknown_opens = link->glink.unknown_opens;
    status->rx_avail = modem_glink_rx_avail(&link->glink.rx);
    status->ch_up = 0;
    status->ch_remote_open = 0;
    status->ch_open_sent = 0;
    status->ch_open_acked = 0;
    status->ch_local_advertised = 0;
    if (link->channel) {
        status->ch_up = link->channel->up;
        status->ch_remote_open = link->channel->remote_open;
        status->ch_open_sent = link->channel->open_sent;
        status->ch_open_acked = link->channel->open_acked;
        for (unsigned k = 0; k < link->channel->intent_count; ++k)
            if (link->channel->local[k].advertised) status->ch_local_advertised++;
    }
    status->qrtr_rx = link->qrtr.rx;
    status->qrtr_malformed = link->qrtr.malformed;
    status->qrtr_hello_received = link->qrtr.hello_received;
    status->qrtr_hello_dropped = link->qrtr.hello_dropped;
    status->qrtr_remote_node = link->qrtr.remote_node;
    status->qrtr_hello_reply_node = link->qrtr.hello_reply_node;
    status->qrtr_hello_reply_port = link->qrtr.hello_reply_port;
    status->qrtr_hello_reply_owed = link->qrtr.hello_reply_owed;
    status->qrtr_remote_node_known = link->qrtr.remote_node_known;
    status->glink_remote_intents = 0;
    status->glink_remote_busy = 0;
    status->glink_no_intent = link->glink.no_intent;
    status->glink_intent_too_small = link->glink.intent_too_small;
    status->glink_intent_requested = link->glink.intent_requested;
    status->glink_rx_done = link->glink.rx_done;
    status->qrtr_lookups = link->lookup_packets;
    status->qrtr_lookups_answered = link->qrtr.lookups_answered;
    /* The flow control. A peer that is out of credit stops answering, so the count of outstanding packets and the
       number of RESUME_TX packets sent and received say whether the link is waiting for a credit.

       The count is the sum over every destination, not one of them: the modem opens a source port per stream, so
       the credit of one destination says nothing about the others. The number of destinations in use is reported
       beside it, because a table that is filling up is what stops the answers from going out. */
    status->qrtr_tx_pending = 0;
    status->qrtr_tx_flows = 0;
    for (uint32_t i = 0; i < QRTR_MAX_FLOWS; i++) {
        if (!link->qrtr.flow[i].used) continue;
        status->qrtr_tx_flows++;
        status->qrtr_tx_pending += link->qrtr.flow[i].pending;
    }
    status->qrtr_resumes_sent = link->qrtr.resumes_sent;
    status->qrtr_resumes_received = link->qrtr.resumes_received;
    status->locator_announces = link->locator_announces;
    status->locator_requests = link->locator_requests;
    status->locator_answered = link->locator_answered;
    status->rmtfs_announces = link->rmtfs_announces;
    status->rmtfs_requests = link->rmtfs_requests;
    status->rmtfs_answered = link->rmtfs_answered;
    /* TFTP's own counts: the carrier configuration the modem asked for, and how much of it went out. */
    status->tftp_announces = link->tftp_announces;
    status->tftp_requests = link->tftp.requests;
    status->tftp_answered = link->tftp.answered;
    status->tftp_reads = link->tftp.reads;
    status->tftp_writes = link->tftp.writes;
    status->tftp_missing = link->tftp.missing;
    if (link->channel) {
        for (unsigned k = 0; k < MODEM_GLINK_MAX_REMOTE_INTENTS; ++k) {
            if (!link->channel->remote[k].valid) continue;
            status->glink_remote_intents++;
            /* An intent the remote has not told us it is done with is still held: it cannot be sent into again.
               The count of held intents is the credit the remote has left, which is what says whether the link is
               out of room or the modem has stopped answering. */
            if (link->channel->remote[k].busy) status->glink_remote_busy++;
        }
    }
    for (unsigned b = 0; b < MODEM_GLINK_NAME; ++b) status->last_unknown[b] = link->glink.last_unknown[b];
}
