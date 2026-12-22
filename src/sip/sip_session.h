/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SIP call state machine of the RRC unit.
 *
 * No sockets, clocks or radio hardware here: the session talks to its
 * surroundings through `struct sip_session_hal`, and reports to the upper
 * layer through a one-shot notice, read and cleared by sip_session_take_notice. */
#ifndef RRC_SIP_SESSION_H
#define RRC_SIP_SESSION_H

#include <stdbool.h>
#include <stdint.h>

#include "sip/call_history.h"
#include "sip_msg.h"
#include "sip_prepare.h"
#include "util/log_line.h"

enum sip_state {
    SIP_STATE_IDLE = 0,
    SIP_STATE_CALLING = 1,     /* INVITE sent */
    SIP_STATE_IN_CALL = 2,
    SIP_STATE_RINGING = 3,     /* incoming INVITE answered 180 */
    SIP_STATE_REGISTERING = 4,
    SIP_STATE_ERROR = 6,
};

/* Numbering is that of the SIP commands of v2.95. */
enum sip_command {
    SIP_CMD_CALL = 1,     /* arg: "[user@]host" */
    SIP_CMD_HANGUP = 2,
    SIP_CMD_ANSWER = 5,
    SIP_CMD_INFO = 6,     /* arg: radio body text */
    SIP_CMD_REGISTER = 7,
};

enum sip_notice {
    SIP_NOTICE_NONE = 0,
    SIP_NOTICE_INCOMING_CALL = 1,
    SIP_NOTICE_REMOTE_HANGUP = 2,
    SIP_NOTICE_CALL_REJECTED = 3,
    SIP_NOTICE_REMOTE_RINGING = 4,
    SIP_NOTICE_CONNECTED = 5,
    SIP_NOTICE_RADIO_INFO = 6,
    SIP_NOTICE_FAILED = 8,
};

struct sip_peer {
    uint8_t ip[4];
    uint16_t port;
};

enum {
    SIP_TX_TIMEOUT_TICKS = 5,       /* seconds to wait for an answer */
    SIP_RTP_TIMEOUT_TICKS = 30,     /* seconds without RTP before the call is dropped */
    SIP_REGISTER_FIRST_TICKS = 0x32,
    SIP_REGISTER_PERIOD_TICKS = 3000,
    SIP_KEEPALIVE_TICKS = 300,
    SIP_AUTH_RETRIES = 1,
};

struct sip_session_hal {
    void *ctx;
    /* Serialize and send `msg` to `to`. */
    void (*send)(void *ctx, const struct sip_peer *to, const struct sip_msg *msg);
    void (*send_raw)(void *ctx, const struct sip_peer *to, const char *text);
    /* Host name to IPv4; dotted quads must resolve to themselves. */
    bool (*resolve)(void *ctx, const char *host, uint8_t ip[4]);
    void (*rtp_enable)(void *ctx, const uint8_t peer_ip[4], uint16_t peer_port,
                       uint16_t local_port);
    void (*rtp_disable)(void *ctx);
    /* Radio payload of an INFO; may be NULL (then the data is dropped). */
    void (*radio_data)(void *ctx, const struct sip_msg *msg);
    /* Console debug text of the SIP code, one line without the final newline. Both may be NULL. */
    uint8_t (*debug_level)(void *ctx);
    log_fn log;
    /* Called when a message is delivered to the session. May be NULL. */
    void (*peer_ip)(void *ctx, const uint8_t ip[4]);
    /* Called when a radio unit learns the peer's host from an incoming INVITE (for the "Extern IP/Host" setting). May be NULL. */
    void (*extern_host)(void *ctx, const char *host);
    /* Arm the RTP watchdog (seconds). The counter is the one received RTP frames reload and rtp_disable clears; it
     * lives in struct rtp, and the composition calls sip_session_rtp_timeout() when it runs out. May be NULL. */
    void (*rtp_watch)(void *ctx, uint8_t seconds);
    /* Wait until the radio settled after the old call of a same-caller re-INVITE was dropped (the main loop keeps
     * running meanwhile). May be NULL. */
    void (*settle_wait)(void *ctx);
    /* Is `nonce` one this unit issued to `ip` a short time ago? May be NULL (then any nonce is accepted). */
    bool (*nonce_valid)(void *ctx, const char *nonce, const uint8_t ip[4]);
};

struct sip_session_config {
    struct sip_identity id;
    const char *digest_password;  /* NULL or "": calls are accepted without credentials */
    uint16_t local_audio_port;
    bool lock_peer_host;          /* do not learn the peer host name */
};

struct sip_session {
    struct sip_session_hal hal;
    struct sip_session_config cfg;
    struct sip_counters counters;

    enum sip_state state;
    enum sip_notice notice;
    uint8_t last_end;             /* enum sip_end */
    /* The call's message, kept for in-dialog requests. msg.to is the remote
     * party. */
    struct sip_msg msg;
    struct sip_msg rx;       /* received message handed to sip_session_receive; also temporary parse in sip_transport_receive */
    struct sip_peer peer;         /* where datagrams go */
    char peer_user_agent[SIP_USER_AGENT_MAX + 1];
    char peer_host_name[SIP_HOST_MAX + 1];
    char call_id[SIP_CALL_ID_MAX + 1];   /* of the INVITE that started the call, sent or received */

    uint8_t auth_retries;
    uint8_t tx_timeout;
    uint16_t register_ticks;
    uint16_t keepalive_ticks;
    uint16_t logged_tx_port;       /* the peer port last announced with "sip: peer port now" (starts at 13000, the default) */
};

/* Debug text helpers shared by the session and the transport. */
uint8_t sip_session_debug_level(const struct sip_session *s);
void sip_session_logf(const struct sip_session *s, const char *fmt, ...);

void sip_session_init(struct sip_session *s, const struct sip_session_hal *hal,
                      const struct sip_session_config *cfg);

/* Run a command. Invalid for the current state: ignored. */
void sip_session_command(struct sip_session *s, enum sip_command cmd, const char *arg);

/* Do the credentials of a received INVITE (or this unit's settings) let the caller in? */
bool sip_session_invite_allowed(const struct sip_session *s, const struct sip_msg *rx, const struct sip_peer *src);

/* A parsed datagram arrived from `src`; `rx` is reused as scratch for the reply. The caller has checked that the message
 * may act on the session: sip_transport_receive is the gate. */
void sip_session_receive(struct sip_session *s, struct sip_msg *rx, const struct sip_peer *src);

/* Replies used by the transport filter without touching the call state. */
void sip_session_reply_busy(struct sip_session *s, struct sip_msg *rx, const struct sip_peer *src);
void sip_session_reply_ok(struct sip_session *s, struct sip_msg *rx, const struct sip_peer *src);
void sip_session_reply_options(struct sip_session *s, struct sip_msg *rx, const struct sip_peer *src);

/* Once per second, first step of the RTP timeout handling: the command timeout. Returns true on the
 * tick it runs out (state 6, logged); the caller then plays the failure tone. */
bool sip_session_second_tick(struct sip_session *s);

/* The RTP watchdog (see hal.rtp_watch) ran out: log, hang up, and state 6 unless the state was 1..3. */
void sip_session_rtp_timeout(struct sip_session *s);

/* Registration poll and keep-alive. The tick rate is not
 * determined yet: the periods in SIP_*_TICKS are in its units. */
void sip_session_poll_tick(struct sip_session *s);

/* Return and clear the pending notice. */
enum sip_notice sip_session_take_notice(struct sip_session *s);

#endif
