/* SPDX-License-Identifier: GPL-3.0-or-later */
/* HTTP/1.0 server core: connection bookkeeping, request-line/header parsing, Basic
 * authentication, GET/POST routing by URI table, response formatting primitives, and the
 * `/flash` firmware-upload state machine.
 *
 * Page bodies are out of scope: a matched GET path is handed to `hal.get_dispatch` for the
 * caller to render; generic POST forms (`/settings`, `/importSettings`, `/profilesPOST`,
 * `/login`) are handed to `hal.post_dispatch` with the (state, line) contract described at `post_dispatch`.
 * Only `/flash` has dedicated logic here, because it is pure wire protocol: it streams bytes
 * into the staging area and calls `fw_image_validate` (src/system/firmware_image.h). */
#ifndef RRC_NET_HTTP_SERVER_H
#define RRC_NET_HTTP_SERVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../system/firmware_image.h"
#include "util/html_escape.h"
#include "util/log_line.h"

enum {
    HTTP_MAX_CONNECTIONS = 4,
    HTTP_LINE_MAX = 256,         /* per-connection line buffer; a longer line is dropped */
    HTTP_URI_MAX = 64,
    HTTP_BASIC_DECODED_MAX = 33, /* decoded "user:pass" buffer; the base64 decoder fails beyond it */
    HTTP_ACCOUNT_MAX = 17,       /* 16 chars + NUL, webusr1/webpwd1/webusr2/webpwd2 width */
    HTTP_BOUNDARY_MAX = 61,      /* 60 characters + NUL: a longer boundary is cut at 60 */
    HTTP_RESPONSE_TIMEOUT_TICKS = 100,  /* 100 ms ticks = 10 s, reloaded on every received byte */
    HTTP_UPLOAD_MAX = FW_IMAGE_STAGING_SIZE,
    HTTP_STREAM_CHUNK = 1024     /* largest piece asked from a stream producer (1 KiB) */
};

enum http_auth_level {
    HTTP_AUTH_NONE = 0,       /* no credentials, or they did not match */
    HTTP_AUTH_OPEN = 1,       /* page does not require credentials */
    HTTP_AUTH_SECONDARY = 2,  /* webusr2/webpwd2 matched */
    HTTP_AUTH_PRIMARY = 3     /* webusr1/webpwd1 matched */
};

struct http_accounts {
    char primary_user[HTTP_ACCOUNT_MAX];
    char primary_pass[HTTP_ACCOUNT_MAX];
    char secondary_user[HTTP_ACCOUNT_MAX];
    char secondary_pass[HTTP_ACCOUNT_MAX];
};

struct http_get_entry {
    const char *path;
    bool locked; /* false: open to everyone; true: needs HTTP_AUTH_SECONDARY/_PRIMARY */
};

struct http_post_entry {
    const char *path;
};

/* lwIP-raw-API-shaped TCP transport plus the page/form dispatch seams. */
struct http_hal {
    void *ctx;
    int (*tcp_write)(void *ctx, int pcb, const uint8_t *data, size_t len);
    void (*tcp_output)(void *ctx, int pcb);
    int (*tcp_close)(void *ctx, int pcb);
    log_fn log;

    /* A GET path matched the table and passed the auth gate for its lock flag.
     * `query` is the part after '?', or NULL. The handler is responsible for its own
     * response (out of scope here: page bodies). */
    void (*get_dispatch)(void *ctx, int pcb, const char *path, const char *query);
    /* A POST path other than "/flash" matched the table. The contract is
     * (state, line): `state` 0 starts a new submission; the handler returns the next
     * state, and 0 again means "done, response already sent". */
    int (*post_dispatch)(void *ctx, int pcb, const char *path, int state, const char *line);
    /* Body bytes of a POST whose handler reached HTTP_POST_BODY_STATE: urlencoded bodies have no
     * line ends, so they are fed one byte at a time. Returns the next state (0 = done).
     * May be NULL when no handler uses it. */
    int (*post_byte)(void *ctx, int pcb, const char *path, int state, uint8_t byte);

    /* Route layer's 100 ms hook, called with `route_ctx` after the connection timeouts. May be NULL. */
    void (*periodic_100ms)(void *ctx);
    /* Free space of the connection's TCP send buffer in bytes (lwIP `tcp_sndbuf`). Needed for streams only. */
    size_t (*tcp_sndbuf)(void *ctx, int pcb);
    /* Context handed to get_dispatch / post_dispatch / post_byte; NULL means `ctx`. Lets a page layer
     * own those three callbacks while the transport keeps its own context. */
    void *route_ctx;

    /* Firmware-image staging, shared with src/system/firmware_image.h. */
    struct fw_image_env fw_image;
    /* Context of the five staging callbacks below; NULL means `ctx` (like `route_ctx`). */
    void *staging_ctx;
    /* `/flash` upload-only staging access beyond what fw_image_env covers. */
    void (*erase_staging)(void *ctx);
    void (*write_staging_byte)(void *ctx, uint32_t offset, uint8_t byte);
    /* The upload stopped writing: boundary reached, file too big or connection gone (the hook then disables writes
     * and restores the flash protection). Called at most once per upload; may be NULL. */
    void (*end_staging)(void *ctx);
    /* The validator refused the staged file: v2.95 erases the 4 KiB staging header sector. May be NULL. */
    void (*reject_staging)(void *ctx);
    /* The validator accepted it: the update is armed (application: action 1, countdown 4; bootloader: action 2, countdown 3).
     * Returns false when the platform does not take this kind of image (deviation: the port has no bootloader update); the
     * upload is then refused like a failed validation. May be NULL. */
    bool (*accept_staging)(void *ctx, bool bootloader);
    /* Run on every body byte of a logged-in upload: an active SIP call is hung up and the radio modes are told not to
     * place new ones. May be NULL. */
    void (*suspend_call)(void *ctx);
    /* The upload ended without a new firmware (refused, stopped, connection gone): calls are allowed again. May be NULL. */
    void (*resume_call)(void *ctx);
    /* Context of the two above; NULL means `ctx`. */
    void *suspend_ctx;
    uint8_t (*debug_level)(void *ctx);
};

/* Steps of the /flash multipart state machine (BOOTWARE shares them). */
enum {
    HTTP_UPLOAD_STEP_STREAM = 5,   /* binary part body, byte by byte */
    HTTP_UPLOAD_STEP_WAIT_LF = 6   /* boundary seen, validate at the next LF */
};

enum { HTTP_POST_BODY_STATE = 3 };   /* handler state that switches the connection to byte mode */

enum http_method { HTTP_METHOD_NONE, HTTP_METHOD_GET, HTTP_METHOD_POST };

/* A response body produced piece by piece (a "get more" callback). */
struct http_stream_ops {
    /* Writes up to `cap` bytes into `buf`, returns how many; 0 ends the response. */
    size_t (*produce)(void *ctx, uint8_t *buf, size_t cap);
    /* Called exactly once when the stream ends, normally or because the connection died. May be NULL. */
    void (*finish)(void *ctx);
};

struct http_upload_state {
    bool active;              /* a /flash upload owns the shared globals below */
    int owner_pcb;
    int step;                 /* 0 init .. boundary seek .. streaming .. done */
    bool is_bootloader;
    bool writing;             /* erase_staging ran and end_staging has not yet */
    bool call_suspended;      /* suspend_call ran and resume_call has not yet */
    char boundary[HTTP_BOUNDARY_MAX];
    uint8_t boundary_len;
    struct fw_image_result preflight;
    uint32_t staged_len;      /* file bytes confirmed outside the boundary window */
};

struct http_conn {
    int pcb;                   /* -1 when free */
    enum http_method method;
    char line[HTTP_LINE_MAX];
    uint16_t line_len;
    bool line_overflow;        /* the current line passed HTTP_LINE_MAX - 1 bytes: dropped at its LF */
    bool request_line_seen;    /* the first line of the request has been taken */
    bool unknown_method;       /* first line was neither GET nor POST */
    bool header_done;
    union {                       /* set by the request line; a request is either a GET or a POST */
        char uri[HTTP_URI_MAX + 1];   /* method GET: 64 characters of the line after "GET " are kept */
        char post_path[HTTP_URI_MAX]; /* method POST */
    };
    int post_state;
    enum http_auth_level auth;
    bool page_locked;
    bool matched_uri;
    bool origin_conflict;         /* Origin and Referer name different sites */
    uint16_t timeout_ticks;
    uint64_t host_hash;           /* of the Host header; 0: none */
    uint64_t origin_hash;         /* of the site in Origin or Referer; 0: none */
    const struct http_stream_ops *stream_ops;   /* non-NULL while a response is streaming */
    void *stream_ctx;
};

struct http_server {
    struct http_hal hal;
    struct http_accounts accounts;
    const struct http_get_entry *get_table;
    size_t get_table_len;
    const struct http_post_entry *post_table;
    size_t post_table_len;
    struct http_conn conns[HTTP_MAX_CONNECTIONS];
    struct http_upload_state upload;
    uint8_t stream_next;                      /* first connection to check in the next stream poll */
    uint8_t stream_buf[HTTP_STREAM_CHUNK];     /* one piece at a time */
};

void http_server_init(struct http_server *s, const struct http_hal *hal,
                       const struct http_accounts *accounts,
                       const struct http_get_entry *get_table, size_t get_table_len,
                       const struct http_post_entry *post_table, size_t post_table_len);

/* Connection slot of a transport handle, or NULL. */
struct http_conn *http_server_find_conn(struct http_server *s, int pcb);
/* True when the connection has the login a locked page needs: no account configured at all, or the
 * primary account, or the secondary account while no primary account is configured. Same rule as the
 * GET gate; POST handlers use it once the header block is complete. */
bool http_server_conn_authorized(const struct http_server *s, const struct http_conn *c);

/* Returns a connection slot, or NULL if all 8 are in use. */
struct http_conn *http_server_on_accept(struct http_server *s, int pcb);
void http_server_on_recv(struct http_server *s, struct http_conn *c, const uint8_t *data, size_t len);
void http_server_on_close(struct http_server *s, struct http_conn *c);
/* Call every 100 ms: timeout bookkeeping. */
void http_server_periodic_100ms(struct http_server *s);

/* Response primitives, byte-exact to the answers of v2.95. */
size_t http_build_html_header(char *buf, size_t cap, bool no_cache, const char *title);
/* The same header in pieces, for a page generator that streams it: start, then "<title>...</title>" if any, then end. */
const char *http_html_head_start(bool no_cache);
const char *http_html_head_end(void);
void http_send_401(struct http_server *s, struct http_conn *c);
void http_send_404(struct http_server *s, struct http_conn *c);
void http_send_403(struct http_server *s, struct http_conn *c);

/* The browser says that a page of another site made this request. Requests without Origin and Referer (programs) pass. */
bool http_server_conn_foreign(const struct http_conn *c);
/* HTML text escaper of the firmware page builder (see util/html_escape.h). */
static inline size_t http_escape_html(const char *text, char *out, size_t cap)
{
    return html_escape(text, out, cap);
}

/* Sends `head` (may be empty) and queues the body for http_server_poll_stream. The connection is closed
 * after the last piece. Returns false (nothing sent, `ops->finish` not called) if a stream is already running. */
bool http_start_stream(struct http_server *s, struct http_conn *c, const char *head, size_t head_len,
                       const struct http_stream_ops *ops, void *ctx);
/* Main loop: produce at most one chunk across all connections; true if it ran a producer. */
bool http_server_poll_stream(struct http_server *s);
/* Transport "sent" event: restart the idle timeout without running a producer. */
void http_server_on_sent(struct http_server *s, struct http_conn *c);
/* Ends the response: closes the connection (the transport still delivers what it has queued). */
void http_finish(struct http_server *s, struct http_conn *c);

/* Raw send helper used by get_dispatch/post_dispatch implementations (one response per connection; refusing a send while a
 * previous one is still draining is the caller's problem, not modeled here since page bodies are out of scope). */
void http_send(struct http_server *s, struct http_conn *c, const char *data, size_t len);

#endif
