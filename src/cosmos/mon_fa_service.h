/*
 * mon_fa_service.h - the COSMOS file server (*FA-SERVER) of libxmsg's cosmos::server
 * (external/libxmsg src/libcosmos/fa/fa_server.h), hosted on ndmonlib's own XMSG kernel
 * (mon_xmsg.h), with its storage on ndmonlib's file layer (mon_file_table.h, USERS.JSON).
 * BUGS.md M90.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 *
 * The design: libxmsg extras/docs/cosmos/file-server-design.md section 4.1 ("In ndmonlib"). The
 * protocol is cosmos::server's; this file is only the carrier and the storage:
 *
 *  - The server is an XMSG task of its own (MON_FA_TASK), like XROUT and TADADM. At start it opens a
 *    port and names it *FA-SERVER with an XSNAM letter to XROUT. Port numbers are not well known: a
 *    real SINTRAN's *FA-SERVER port moves with load order (xmsg-decode skill, "Port numbers are NOT
 *    well-known"); the client finds it by name, through XROUT.
 *  - A connect letter routed to that port (type XMROU) takes a seat. The seat gets a port of its
 *    own (the session port): the confirm and everything after it go from there, and the client
 *    sends its requests to it. Measured: D100 confirmed from session port 05B9h, not from its
 *    *FA-SERVER port 0257h, and a request sent to 0257h was refused XEIMA (xmsg-decode skill,
 *    "ORIGINATING against a real FA server").
 *  - Every message the server gives is sent XFSND with XFSEC from the session port to the
 *    client's magic number, from a buffer of exactly its length: on the wire 82/84 (frame flags /
 *    role) and XMCSM the length, as all 96 of D102's file-access frames that carry a sub-header in
 *    RetroIO DOC/captures/FA-READ-WRITE-2026-08-04/capture-read.txt (libxmsg fa_server_xmsg.h).
 *  - After the close (07C0) is sent the session port is closed.
 *
 * Switched off (MonFaServiceConfig.enabled false) mon_fa_service_start does nothing and
 * *FA-SERVER is not named, so a real file server (FSART / COS-FA-SERV) can hold the name instead.
 *
 * Storage: each job of cosmos::server runs on ndmonlib's file layer, under a session record of
 * the seat logged in as the user the client reserved (mon_session_serve). Every case that the five
 * captures (libxmsg extras/tests/vectors/fa_*.h) or a measurement do not show stops by name:
 * mon_fa_service_run returns MON_FA_STOP with *why naming it, and no answer is sent to the client.
 *
 * Which thread: everything here runs on the thread that owns the SINTRAN state and the XMSG kernel
 * (sintranx: its kernel thread), as mon_tadadm_service.h. The host calls mon_fa_service_run when
 * the kernel's event counter moved (mon_xmsg_events) and after mon_xrout_serve.
 */
#ifndef MON_FA_SERVICE_H
#define MON_FA_SERVICE_H

#include <stdbool.h>
#include <stdint.h>

#include "libcosmos/fa/fa_server.h"
#include "mon_session.h"
#include "mon_xmsg.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The file server's XMSG task; task numbers are the host's choice (mon_xmsg.h), beside
 * MON_XMSG_XROUT_TASK, MON_TADADM_TASK and MON_TAD_DRIVER_TASK. */
#define MON_FA_TASK 0xFFFF0004u

/* Seats (conversations at once): cosmos::server's default, from the COSMOS operator guide via the
 * sintranx session (not checked, fa_server.h). */
#define MON_FA_SEATS FA_SERVER_DEFAULT_SEATS

enum { MON_FA_OK = 0, MON_FA_STOP = -1 };

/* Where the start-up stands. */
enum {
    MON_FA_SVC_STOPPED = 0,
    MON_FA_SVC_WAIT_NAME = 1, /* the XSNAM letter is with XROUT */
    MON_FA_SVC_SERVING = 2    /* *FA-SERVER named: letters and requests are served */
};

typedef struct MonFaServiceConfig {
    /* The switch: false (the default of a zeroed record) names nothing and serves nothing. */
    bool enabled;
    /* The token on the server's replies and first data messages. MEASURED 90BBh (D102, four
     * captures) and 9081h (D100, one); how a real server chooses it is NOT known (BUGS.md M90), so
     * the host sets it. 0 is refused at start. */
    uint16_t token;
    /* The first conversation number; it counts up by one per conversation. Real servers' numbers
     * are small (0004h, 003Fh, 0042h-0046h in the captures); a live D100 ignored a confirm carrying
     * 0E02h (xmsg-decode skill, TRAP 1). 0 is refused at start. */
    uint16_t first_conversation;
} MonFaServiceConfig;

/* One seat's carrier side. */
typedef struct MonFaSeatCarrier {
    uint16_t port;          /* the session port, 0 when none */
    uint32_t client_magic;  /* where the answers go */
    bool close_after_send;  /* the close (07C0) went out: close the port */
    int file_number;        /* the open file, 0 when none */
    bool session_ready;     /* session holds the reserved user */
    MonSession session;     /* the files are opened as this user */
    bool wrote;             /* the open file was written: its pages go to its side file at the close */
    bool ending;            /* a job of this conversation hit a case not built: end it */
    char end_text[32 + 300]; /* why, by name: "*FA-SERVER: ", a why[300] and " (BUGS.md M90)" */
} MonFaSeatCarrier;

typedef struct MonFaService {
    MonFaServiceConfig cfg;
    MonXmsg *k;
    int phase;
    uint16_t port;   /* the port named *FA-SERVER */
    FaServer server;
    FaServerSeat seats[MON_FA_SEATS];
    MonFaSeatCarrier carrier[MON_FA_SEATS];
    /* A storage job or a send that stopped by name: the text, kept until mon_fa_service_run returns. */
    const char *stop;
    char stop_text[256];
    /* Conversations ended by name (a case not built in one conversation ends that one only, the
     * server goes on serving the others: BUGS.md M90), and the text of the last one. */
    unsigned ended;
    char ended_text[sizeof "conversation FFFF ended: " + 32 + 300]; /* the prefix and a whole end_text */
} MonFaService;

/** @brief Start the file server when cfg->enabled: XFOPN, then the XSNAM letter
 *         `00 42 00 0C FF 0A "*FA-SERVER"` to XROUT (XFSND with XFROU). XROUT's answer is read by
 *         mon_fa_service_run. With cfg->enabled false nothing is done and MON_FA_OK is returned.
 *  @param s The service (zeroed by the caller once). @param k The running XMSG kernel.
 *  @param cfg The switch, token and first conversation number.
 *  @param why Set at MON_FA_STOP. @return MON_FA_OK or MON_FA_STOP. */
int mon_fa_service_start(MonFaService *s, MonXmsg *k, const MonFaServiceConfig *cfg, const char **why);

/** @brief Stop: the named port and every session port closed, every open file closed. */
void mon_fa_service_stop(MonFaService *s);

/** @brief The host hook: XROUT's answer to the XSNAM letter, then every connect letter on the named
 *         port and every message on the session ports, one at a time, through cosmos::server.
 *  @return MON_FA_OK or MON_FA_STOP with *why. */
int mon_fa_service_run(MonFaService *s, const char **why);

/** @brief Conversations ended by name since the start, and *text the last one's reason ("" when
 *         none). Each is also written to the log (mon_log, warning). */
unsigned mon_fa_service_ended(const MonFaService *s, const char **text);

/** @brief The session port of a seat, 0 when the seat has none (for tests and a status page). */
uint16_t mon_fa_service_seat_port(const MonFaService *s, unsigned seat);

#ifdef __cplusplus
}
#endif

#endif /* MON_FA_SERVICE_H */
