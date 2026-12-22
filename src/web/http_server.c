/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "http_server.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../util/base64_names.h"
#include "util/fmt.h"
#include "util/text_find.h"

static const char HTTP_401_BODY[] =
    "HTTP/1.0 401 Authorization Required\r\n"
    "WWW-Authenticate: Basic realm=\"Remote Rig\"\r\n"
    "Content-Type: text/html\r\n\r\n"
    "<html>\r\n<head>\r\n<title>Error</title>\r\n"
    "<META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; charset=ISO-8859-1\">\r\n</head>\r\n"
    "<body><h1>401: login required</h1></body>\r\n</html>\r\n";

/* The status line alone, sent with the connection's close flag set, so the close ends the
 * answer for the browser. */
static const char HTTP_404_BODY[] = "HTTP/1.0 404 Not Found\r\n";
static const char HTTP_403_BODY[] =
    "HTTP/1.0 403 Forbidden\r\nContent-Type: text/html\r\n\r\n"
    "<html><body><h1>403: this request came from another web site</h1>"
    "<p>Open the page of the unit itself and try again. A proxy in between must pass on the Host header.</p></body></html>\r\n";

static bool accounts_any_configured(const struct http_accounts *a);

static void *route_ctx(const struct http_server *s)
{
    return s->hal.route_ctx != NULL ? s->hal.route_ctx : s->hal.ctx;
}

void http_send(struct http_server *s, struct http_conn *c, const char *data, size_t len)
{
    if (s->hal.tcp_write(s->hal.ctx, c->pcb, (const uint8_t *)data, len) == 0)
        s->hal.tcp_output(s->hal.ctx, c->pcb);
}

void http_send_401(struct http_server *s, struct http_conn *c)
{
    http_send(s, c, HTTP_401_BODY, sizeof(HTTP_401_BODY) - 1);
}

void http_send_404(struct http_server *s, struct http_conn *c)
{
    http_send(s, c, HTTP_404_BODY, sizeof(HTTP_404_BODY) - 1);
}

void http_send_403(struct http_server *s, struct http_conn *c)
{
    http_send(s, c, HTTP_403_BODY, sizeof(HTTP_403_BODY) - 1);
}

/* Change the asset URLs with the UI revision so cached assets cannot outlive their markup. */
#define UI_ASSETS "<html>\r\n<head>\r\n<link rel=\"stylesheet\" type=\"text/css\" href=\"main.css?v=22\">\r\n" \
                  "<script src=\"utils.js?v=16\"></script>\r\n"
static const char HEAD_PLAIN[] =
    "HTTP/1.0 200 OK\r\nContent-Type: text/html\r\n\r\n" UI_ASSETS;
static const char HEAD_NOCACHE[] =
    "HTTP/1.0 200 OK\r\nContent-Type: text/html\r\n"
    "Expires: -1\r\nCache-Control: no-cache, must-revalidate\r\nPragma: no-cache\r\n\r\n" UI_ASSETS;
#undef UI_ASSETS
static const char HEAD_END[] = "<meta name=\"robots\" content=\"noindex,nofollow\">\r\n</head>\r\n";

const char *http_html_head_start(bool no_cache)
{
    return no_cache ? HEAD_NOCACHE : HEAD_PLAIN;
}

const char *http_html_head_end(void)
{
    return HEAD_END;
}

size_t http_build_html_header(char *buf, size_t cap, bool no_cache, const char *title)
{
    size_t n = 0;
    n += (size_t)fmt_snprintf(buf + n, n < cap ? cap - n : 0, "%s", http_html_head_start(no_cache));
    if (title)
        n += (size_t)fmt_snprintf(buf + n, n < cap ? cap - n : 0, "<title>%s</title>", title);
    n += (size_t)fmt_snprintf(buf + n, n < cap ? cap - n : 0, "%s", HEAD_END);
    return n;
}

static const struct http_get_entry *find_get(const struct http_server *s, const char *path)
{
    for (size_t i = 0; i < s->get_table_len; ++i)
        if (strcmp(s->get_table[i].path, path) == 0)
            return &s->get_table[i];
    return NULL;
}

static bool is_post_entry(const struct http_server *s, const char *path)
{
    for (size_t i = 0; i < s->post_table_len; ++i)
        if (strcmp(s->post_table[i].path, path) == 0)
            return true;
    return false;
}

void http_server_init(struct http_server *s, const struct http_hal *hal,
                       const struct http_accounts *accounts,
                       const struct http_get_entry *get_table, size_t get_table_len,
                       const struct http_post_entry *post_table, size_t post_table_len)
{
    memset(s, 0, sizeof(*s));
    s->hal = *hal;
    s->accounts = *accounts;
    s->get_table = get_table;
    s->get_table_len = get_table_len;
    s->post_table = post_table;
    s->post_table_len = post_table_len;
    for (size_t i = 0; i < HTTP_MAX_CONNECTIONS; ++i)
        s->conns[i].pcb = -1;
}

static void logf_(const struct http_server *s, unsigned min_level, const char *fmt, ...)
{
    char text[128];
    va_list ap;

    if (s->hal.log == NULL)
        return;
    if (min_level != 0 && (s->hal.debug_level == NULL || s->hal.debug_level(s->hal.ctx) < min_level))
        return;
    va_start(ap, fmt);
    (void)fmt_vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    s->hal.log(s->hal.ctx, LOG_TAG_MIN(LOG_WEB, min_level), text);
}

struct http_conn *http_server_on_accept(struct http_server *s, int pcb)
{
    for (size_t i = 0; i < HTTP_MAX_CONNECTIONS; ++i) {
        if (s->conns[i].pcb == -1) {
            struct http_conn *c = &s->conns[i];
            memset(c, 0, sizeof(*c));
            c->pcb = pcb;
            c->timeout_ticks = HTTP_RESPONSE_TIMEOUT_TICKS;
            logf_(s, 1, "http: connection %d opened", (int)i);
            return c;
        }
    }
    if (s->hal.log) s->hal.log(s->hal.ctx, LOG_TAG(LOG_WEB, LOG_WARN), "http: no free connection");
    return NULL;
}

static void upload_end_writing(struct http_server *s);
static void upload_resume_call(struct http_server *s);

void http_server_on_close(struct http_server *s, struct http_conn *c)
{
    if (c->pcb == -1)
        return;
    if (c->stream_ops != NULL) {
        const struct http_stream_ops *ops = c->stream_ops;
        c->stream_ops = NULL;
        if (ops->finish != NULL)
            ops->finish(c->stream_ctx);
    }
    if (s->upload.active && s->upload.owner_pcb == c->pcb) {
        upload_end_writing(s);
        upload_resume_call(s);
        s->upload.active = false;
    }
    logf_(s, 1, "http: connection %d closed", (int)(c - s->conns));
    s->hal.tcp_close(s->hal.ctx, c->pcb);
    c->pcb = -1;
}

struct http_conn *http_server_find_conn(struct http_server *s, int pcb)
{
    for (size_t i = 0; i < HTTP_MAX_CONNECTIONS; ++i)
        if (s->conns[i].pcb == pcb && pcb != -1)
            return &s->conns[i];
    return NULL;
}

void http_finish(struct http_server *s, struct http_conn *c)
{
    http_server_on_close(s, c);
}

/* An answer that is not streamed ends the connection: an HTTP/1.0 client without
 * Content-Length waits for the close, and an open connection would hold one of the HTTP_MAX_CONNECTIONS slots until the
 * 10 s response timeout. */
static void send_and_close(struct http_server *s, struct http_conn *c, void (*send)(struct http_server *, struct http_conn *))
{
    send(s, c);
    http_finish(s, c);
}

/* One producer call per main-loop pass, shared across connections. A batch of TCP ACKs must not run the
 * page generators back to back before the loop can service RTP again. */
bool http_server_poll_stream(struct http_server *s)
{
    for (unsigned i = 0; i < HTTP_MAX_CONNECTIONS; ++i) {
        const unsigned slot = (s->stream_next + i) % HTTP_MAX_CONNECTIONS;
        struct http_conn *c = &s->conns[slot];
        if (c->stream_ops == NULL)
            continue;
        size_t room = s->hal.tcp_sndbuf != NULL ? s->hal.tcp_sndbuf(s->hal.ctx, c->pcb) : 0;
        if (room == 0)
            continue;
        s->stream_next = (uint8_t)((slot + 1u) % HTTP_MAX_CONNECTIONS);
        size_t cap = room < HTTP_STREAM_CHUNK ? room : HTTP_STREAM_CHUNK;
        size_t n = c->stream_ops->produce(c->stream_ctx, s->stream_buf, cap);
        if (n == 0 || n > cap) {
            if (n > cap && s->hal.log)
                s->hal.log(s->hal.ctx, LOG_TAG(LOG_WEB, LOG_ERROR), "http: page generator overran its window");
            http_finish(s, c);
        } else if (s->hal.tcp_write(s->hal.ctx, c->pcb, s->stream_buf, n) != 0) {
            if (s->hal.log)
                s->hal.log(s->hal.ctx, LOG_TAG(LOG_WEB, LOG_WARN), "http: write failed");
            http_finish(s, c);
        } else {
            s->hal.tcp_output(s->hal.ctx, c->pcb);
        }
        return true;
    }
    return false;
}

bool http_start_stream(struct http_server *s, struct http_conn *c, const char *head, size_t head_len,
                       const struct http_stream_ops *ops, void *ctx)
{
    if (c->stream_ops != NULL)
        return false;
    c->stream_ops = ops;
    c->stream_ctx = ctx;
    if (head_len > 0)
        http_send(s, c, head, head_len);
    return true;
}

void http_server_on_sent(struct http_server *s, struct http_conn *c)
{
    (void)s;
    if (c->pcb != -1)
        c->timeout_ticks = HTTP_RESPONSE_TIMEOUT_TICKS;
}

bool http_server_conn_authorized(const struct http_server *s, const struct http_conn *c)
{
    if (!accounts_any_configured(&s->accounts))
        return true;
    if (c->auth == HTTP_AUTH_PRIMARY)
        return true;
    bool primary_configured = s->accounts.primary_user[0] && s->accounts.primary_pass[0];
    return c->auth == HTTP_AUTH_SECONDARY && !primary_configured;
}

void http_server_periodic_100ms(struct http_server *s)
{
    for (size_t i = 0; i < HTTP_MAX_CONNECTIONS; ++i) {
        struct http_conn *c = &s->conns[i];
        if (c->pcb == -1)
            continue;
        if (c->timeout_ticks > 0 && --c->timeout_ticks == 0) {
            logf_(s, 0, "http: connection %d timed out, closing it", (int)i);
            http_server_on_close(s, c);
        }
    }
    if (s->hal.periodic_100ms != NULL)
        s->hal.periodic_100ms(route_ctx(s));
}

/* ---- Basic auth ------------------------------------------------------- */

static bool accounts_any_configured(const struct http_accounts *a)
{
    return a->primary_user[0] != '\0' || a->primary_pass[0] != '\0' || a->secondary_user[0] != '\0' ||
           a->secondary_pass[0] != '\0';
}

/* Level a header line grants when it carries no matching credentials: "open" while no account field is filled in.
 * A unit that has just a secondary account is not open: it asks for the secondary login. */
static enum http_auth_level default_level(const struct http_accounts *a)
{
    return accounts_any_configured(a) ? HTTP_AUTH_NONE : HTTP_AUTH_OPEN;
}

static void raise_to_default_level(const struct http_server *s, struct http_conn *c)
{
    const enum http_auth_level level = default_level(&s->accounts);
    if (c->auth < level)
        c->auth = level;
}

/* One non-blank header line: a matching Basic login sets the level, every other line (also a failed login) raises it
 * to the default level. The level never goes down within a request. */
static void apply_header_line(struct http_server *s, struct http_conn *c, const char *line)
{
    static const char PREFIX[] = "Authorization: Basic ";
    const size_t plen = sizeof(PREFIX) - 1;

    if (strncmp(line, PREFIX, plen) == 0 && line[plen] != '\0') {
        /* 33 bytes: "user:pass" of two 16-character accounts; the decoder rejects anything longer */
        uint8_t decoded[HTTP_BASIC_DECODED_MAX + 1];
        long n = base64_decode(line + plen, decoded, HTTP_BASIC_DECODED_MAX);
        char *sep = NULL;
        if (n >= 0) {
            decoded[n] = '\0';
            sep = strchr((char *)decoded, ':');
        }
        if (sep != NULL) {
            *sep = '\0';
            const char *user = (char *)decoded;
            const char *pass = sep + 1;
            const struct http_accounts *a = &s->accounts;
            if (a->primary_user[0] && a->primary_pass[0] && strcmp(user, a->primary_user) == 0 &&
                strcmp(pass, a->primary_pass) == 0) {
                c->auth = HTTP_AUTH_PRIMARY;
                return;
            }
            if (a->secondary_user[0] && a->secondary_pass[0] && strcmp(user, a->secondary_user) == 0 &&
                strcmp(pass, a->secondary_pass) == 0) {
                if (c->auth < HTTP_AUTH_SECONDARY)
                    c->auth = HTTP_AUTH_SECONDARY;
                return;
            }
        }
    }
    raise_to_default_level(s, c);
}

/* ---- requests from other sites ---------------------------------------- */

static char lower(char ch) { return ch >= 'A' && ch <= 'Z' ? (char)(ch + ('a' - 'A')) : ch; }

/* The text after `name` (in lower case, with its colon) and blanks; NULL when it is another header. */
static const char *header_text(const char *line, const char *name)
{
    for (; *name != '\0'; ++name, ++line) {
        if (lower(*line) != *name)
            return NULL;
    }
    while (*line == ' ' || *line == '\t')
        ++line;
    return line;
}

/* FNV-1a of "host:port" up to the path. The names stay out of RAM: a connection has no room for them. */
static uint64_t site_hash(const char *site)
{
    uint64_t h = 0xcbf29ce484222325ull;

    for (; *site != '\0' && *site != '/' && *site != ' ' && *site != '\t'; ++site)
        h = (h ^ (uint8_t)lower(*site)) * 0x100000001b3ull;
    return h != 0 ? h : 1;
}

static void note_site(struct http_conn *c, const char *line)
{
    const char *site = header_text(line, "host:");

    if (site != NULL) {
        c->host_hash = site_hash(site);
        return;
    }
    site = header_text(line, "origin:");
    if (site == NULL)
        site = header_text(line, "referer:");
    if (site == NULL || *site == '\0')
        return;
    const char *authority = text_find(site, "://");
    const uint64_t h = site_hash(authority != NULL ? authority + 3 : site);   /* "null" is a site of its own */
    if (c->origin_hash != 0 && c->origin_hash != h)
        c->origin_conflict = true;
    c->origin_hash = h;
}

bool http_server_conn_foreign(const struct http_conn *c)
{
    return c->origin_conflict || (c->origin_hash != 0 && c->origin_hash != c->host_hash);
}

static void headers_done(struct http_server *s, struct http_conn *c)
{
    /* The blank line counts too: a request without any header (not even Host) gets the default level, so it is not
     * answered 401 when no account exists. */
    raise_to_default_level(s, c);
    bool primary_configured = s->accounts.primary_user[0] && s->accounts.primary_pass[0];
    bool blocked = (primary_configured && c->page_locked && c->auth == HTTP_AUTH_SECONDARY) ||
                   c->auth == HTTP_AUTH_NONE;
    if (blocked) {
        send_and_close(s, c, http_send_401);
        return;
    }
    if (c->method != HTTP_METHOD_GET)
        return;
    if (!c->matched_uri) {
        logf_(s, 0, "http: no page at %s", c->uri);
        send_and_close(s, c, http_send_404);
        return;
    }
    char path[HTTP_URI_MAX + 1];
    strncpy(path, c->uri, sizeof(path) - 1);
    path[sizeof(path) - 1] = '\0';
    char *q = strchr(path, '?');
    const char *query = NULL;
    if (q) {
        *q = '\0';
        query = c->uri + (q - path) + 1;
    }
    logf_(s, 1, "http: GET %s, query '%s', connection %d", path, query != NULL ? query : "", (int)(c - s->conns));
    s->hal.get_dispatch(route_ctx(s), c->pcb, path, query);
}

/* ---- /flash multipart upload ------------------------------------------ */

/* Result page of the upload handler: no-cache header, no title, <body>, escaped text, then the
 * close tags (no <pre>, close flag set). */
static void upload_send_result(struct http_server *s, struct http_conn *c, const char *text)
{
    char page[640];
    size_t n = http_build_html_header(page, sizeof(page), true, NULL);
    n += (size_t)fmt_snprintf(page + n, sizeof(page) - n, "<body>\r\n");
    char escaped[320];
    http_escape_html(text, escaped, sizeof(escaped));
    n += (size_t)fmt_snprintf(page + n, sizeof(page) - n, "%s</body>\r\n</html>\r\n", escaped);
    http_send(s, c, page, n);
}

/* A file that overruns the staging window gets no answer: the server logs and drops the
 * upload state, and the connection then dies by its response timeout. */
static void *staging_ctx(const struct http_server *s)
{
    return s->hal.staging_ctx != NULL ? s->hal.staging_ctx : s->hal.ctx;
}

static void upload_end_writing(struct http_server *s)
{
    if (s->upload.writing && s->hal.end_staging)
        s->hal.end_staging(staging_ctx(s));
    s->upload.writing = false;
}

static void *suspend_ctx(const struct http_server *s)
{
    return s->hal.suspend_ctx != NULL ? s->hal.suspend_ctx : s->hal.ctx;
}

/* Deviation from v2.95, which hangs up on the request line, before the login is known: anybody could end a call. Here it is
 * done from the first body byte, which only a logged-in client reaches. */
static void upload_suspend_call(struct http_server *s)
{
    s->upload.call_suspended = true;
    if (s->hal.suspend_call != NULL)
        s->hal.suspend_call(suspend_ctx(s));
}

/* The upload ended without a new firmware: calls are allowed again (v2.95 blocks them until the next restart). */
static void upload_resume_call(struct http_server *s)
{
    if (s->upload.call_suspended && s->hal.resume_call != NULL)
        s->hal.resume_call(suspend_ctx(s));
    s->upload.call_suspended = false;
}

static void upload_abort(struct http_server *s, const char *why)
{
    if (s->hal.log) s->hal.log(s->hal.ctx, LOG_TAG(LOG_WEB, LOG_WARN), why);
    upload_end_writing(s);
    upload_resume_call(s);
    s->upload.active = false;
}

static void upload_result(struct http_server *s, struct http_conn *c, struct fw_image_result r, bool staged)
{
    char text[160];
    if (r.verdict == FW_IMAGE_OK)
        fmt_snprintf(text, sizeof(text), "%s", s->upload.is_bootloader ? "Bootloader file OK, flashing!\n"
                                                                    : "Firmware file OK, flashing!\n");
    else
        fw_image_describe(&r, text, sizeof(text));
    /* These texts go out with CR LF line ends: a CR is written before every LF. */
    char wire[200];
    size_t n = 0;
    for (const char *p = text; *p != '\0' && n + 2 < sizeof(wire); ++p) {
        if (*p == '\n')
            wire[n++] = '\r';
        wire[n++] = *p;
    }
    wire[n] = '\0';
    bool accepted = r.verdict == FW_IMAGE_OK;
    if (accepted && s->hal.accept_staging && !s->hal.accept_staging(staging_ctx(s), s->upload.is_bootloader)) {
        accepted = false;
        fmt_snprintf(wire, sizeof(wire), "This firmware cannot install bootloader updates.\r\n");
    }
    if (staged && !accepted && s->hal.reject_staging)
        s->hal.reject_staging(staging_ctx(s));
    if (!accepted)
        upload_resume_call(s);
    upload_send_result(s, c, wire);
    s->upload.active = false;
    http_finish(s, c);   /* the close flag is set */
}

static void upload_finish(struct http_server *s, struct http_conn *c)
{
    const struct http_upload_state *u = &s->upload;
    struct fw_image_result r = {FW_IMAGE_NO_DATA, 0, 0};
    bool staged = false;
    if (u->staged_len > FW_IMAGE_HEADER_SIZE) {
        r = u->preflight;
        staged = r.verdict == FW_IMAGE_OK;
        if (staged)
            r = fw_image_validate(&s->hal.fw_image, u->staged_len, u->is_bootloader);
    }
    upload_result(s, c, r, staged);
}

static void upload_feed_line(struct http_server *s, struct http_conn *c, const char *line)
{
    struct http_upload_state *u = &s->upload;
    switch (u->step) {
    case 1: /* seeking Content-Type / boundary */
        if (text_find(line, "Content-Type:") && text_find(line, "boundary=")) {
            const char *b = text_find(line, "boundary=") + 9;
            /* firmware stops at the first byte that is not alphanumeric or punctuation */
            size_t n = 0;
            while (b[n] > 32 && b[n] < 127 && n < HTTP_BOUNDARY_MAX - 1)
                n++;
            memcpy(u->boundary, b, n);
            u->boundary[n] = '\0';
            u->boundary_len = (uint8_t)n;
            u->step = 2;
        }
        break;
    case 2: /* seeking the first boundary line */
        if (u->boundary_len && text_find(line, u->boundary))
            u->step = 3;
        break;
    case 3: /* seeking the part's Content-Disposition */
        if (text_find(line, "name=\"FIRMWARE\"")) {
            u->is_bootloader = false;
            u->step = 4;
        } else if (text_find(line, "name=\"BOOTWARE\"")) {
            u->is_bootloader = true;
            u->step = 4;
        }
        break;
    case 4: /* blank line ends this part's headers -> start the binary body (a line that starts with CR or LF) */
        if (line[0] == '\0' || line[0] == '\r' || line[0] == '\n') {
            /* The upload needs the login a locked page needs. It is checked once all headers are in, before the staging area is erased. */
            if (!http_server_conn_authorized(s, c)) {
                u->active = false;
                http_send_401(s, c);
                http_finish(s, c);
                return;
            }
            u->staged_len = 0;
            u->step = HTTP_UPLOAD_STEP_STREAM;
        }
        break;
    default:
        break;
    }
}

/* Checks the buffered header before the first flash erase. A rejected part is read to its end and answered then, so the
 * browser gets the message instead of a reset while it is still sending. */
static void upload_begin_staging(struct http_server *s, const uint8_t raw[FW_IMAGE_HEADER_SIZE])
{
    struct http_upload_state *u = &s->upload;
    struct fw_image_header header;
    fw_image_header_parse(raw, &header);
    struct fw_image_result r = fw_image_check_type(&header, u->is_bootloader);
    if (r.verdict == FW_IMAGE_OK) {
        if (header.length <= FW_IMAGE_HEADER_SIZE)
            r.verdict = FW_IMAGE_NO_DATA;
        else if (header.length > HTTP_UPLOAD_MAX)
            r.verdict = FW_IMAGE_TOO_LARGE;
    }
    if (r.verdict == FW_IMAGE_OK) {
        void *ctx = staging_ctx(s);
        if (s->hal.erase_staging)
            s->hal.erase_staging(ctx);
        u->writing = true;
        if (s->hal.write_staging_byte) {
            for (unsigned i = 0; i < FW_IMAGE_HEADER_SIZE; ++i)
                s->hal.write_staging_byte(ctx, FW_IMAGE_STAGING_BASE + i, raw[i]);
        }
    }
    u->preflight = r;
}

/* One byte of the part leaves the delimiter window: it belongs to the file. */
static void upload_take_byte(struct http_server *s, uint8_t *header, uint8_t byte)
{
    struct http_upload_state *u = &s->upload;
    const uint32_t offset = u->staged_len++;
    if (offset < FW_IMAGE_HEADER_SIZE) {
        header[offset] = byte;
        return;
    }
    /* A header without even one payload byte is not an image. */
    if (offset == FW_IMAGE_HEADER_SIZE)
        upload_begin_staging(s, header);
    if (u->writing && s->hal.write_staging_byte)
        s->hal.write_staging_byte(staging_ctx(s), FW_IMAGE_STAGING_BASE + offset, byte);
}

static void upload_feed_byte(struct http_server *s, struct http_conn *c, uint8_t byte)
{
    struct http_upload_state *u = &s->upload;
    upload_suspend_call(s);
    if (u->step == HTTP_UPLOAD_STEP_WAIT_LF) {
        /* boundary seen: validate when the next LF arrives */
        if (byte == '\n')
            upload_finish(s, c);
        return;
    }
    if (u->boundary_len == 0) {
        upload_abort(s, "http: upload has no multipart boundary");
        return;
    }
    /* The connection no longer parses lines. Reuse its buffer for the header and boundary lookbehind. */
    _Static_assert(FW_IMAGE_HEADER_SIZE + 4 + HTTP_BOUNDARY_MAX - 1 <= HTTP_LINE_MAX, "upload scratch fits");
    uint8_t *header = (uint8_t *)c->line;
    uint8_t *shift = header + FW_IMAGE_HEADER_SIZE;
    const size_t window = 4u + u->boundary_len;
    if (c->line_len < window) {
        shift[c->line_len++] = byte;
    } else {
        if (u->staged_len >= HTTP_UPLOAD_MAX) {
            upload_abort(s, "http: firmware file too large, upload stopped");
            return;
        }
        upload_take_byte(s, header, shift[0]);
        memmove(shift, shift + 1, window - 1);
        shift[window - 1] = byte;
    }
    if (c->line_len == window && memcmp(shift, "\r\n--", 4) == 0 &&
        memcmp(shift + 4, u->boundary, u->boundary_len) == 0) {
        upload_end_writing(s);
        u->step = HTTP_UPLOAD_STEP_WAIT_LF;
    }
}

/* ---- request line / header dispatch ------------------------------------ */

static void start_get(struct http_server *s, struct http_conn *c, const char *rest)
{
    c->method = HTTP_METHOD_GET;
    strncpy(c->uri, rest, sizeof(c->uri) - 1);
    c->uri[sizeof(c->uri) - 1] = '\0';

    /* Not an absolute path: treated as a locked page; a login that gets through is answered 404. */
    if (c->uri[0] != '/') {
        c->matched_uri = false;
        c->page_locked = true;
        return;
    }
    /* The path ends at the first space. A request line without one is never dispatched (404), but its lock flag still
     * decides whether the 404 needs a login. The lock lookup uses the dispatched path. */
    char *sp = strchr(c->uri, ' ');
    if (sp)
        *sp = '\0';
    char path[HTTP_URI_MAX + 1];
    strncpy(path, c->uri, sizeof(path) - 1);
    path[sizeof(path) - 1] = '\0';
    char *q = strchr(path, '?');
    if (q) *q = '\0';

    const struct http_get_entry *e = find_get(s, path);
    c->matched_uri = e != NULL && sp != NULL;
    /* A path that is not in the table counts as an open page: 404 for everybody, no login prompt. */
    c->page_locked = e != NULL && e->locked;
    if (!c->page_locked)
        c->auth = HTTP_AUTH_OPEN;
}

static void start_post(struct http_server *s, struct http_conn *c, const char *rest)
{
    c->method = HTTP_METHOD_POST;
    strncpy(c->post_path, rest, sizeof(c->post_path) - 1);
    c->post_path[sizeof(c->post_path) - 1] = '\0';
    /* The path is cut at the first space and then at '?'. A request line without a space (no HTTP
     * version) is answered 404 like an unknown path. */
    char *sp = strchr(c->post_path, ' ');
    char *query = strchr(c->post_path, '?');
    if (sp == NULL) {
        c->method = HTTP_METHOD_NONE;
        send_and_close(s, c, http_send_404);
        return;
    }
    *sp = '\0';
    if (query != NULL && query < sp)
        *query = '\0';

    if (strcmp(c->post_path, "/flash") == 0) {
        if (s->upload.active) {
            c->method = HTTP_METHOD_NONE;
            send_and_close(s, c, http_send_404); /* a second concurrent upload is rejected, as in v2.95 */
            return;
        }
        s->upload.active = true;
        s->upload.call_suspended = false;
        s->upload.owner_pcb = c->pcb;
        s->upload.step = 1;
        s->upload.boundary_len = 0;
        s->upload.staged_len = 0;
        return;
    }
    if (!is_post_entry(s, c->post_path)) {
        logf_(s, 0, "http: no handler for this POST");
        c->method = HTTP_METHOD_NONE;
        send_and_close(s, c, http_send_404);
        return;
    }
    c->post_state = s->hal.post_dispatch(route_ctx(s), c->pcb, c->post_path, 0, rest);
    if (c->post_state == 0)
        c->method = HTTP_METHOD_NONE; /* refused or answered at once */
}

static void process_line(struct http_server *s, struct http_conn *c, const char *line)
{
    if (!c->request_line_seen) {
        c->request_line_seen = true;
        if (strncmp(line, "GET ", 4) == 0) {
            start_get(s, c, line + 4);
        } else if (strncmp(line, "POST ", 5) == 0) {
            start_post(s, c, line + 5);
        } else {
            c->unknown_method = true; /* no handler, but the login rules still decide 401 at the end of the headers */
        }
        return;
    }

    if (line[0] != '\0') {
        if (!c->header_done)
            note_site(c, line);
        apply_header_line(s, c, line);
    }

    if (line[0] == '\0') {
        if (c->method == HTTP_METHOD_GET || c->unknown_method) {
            if (!c->header_done) {
                c->header_done = true;
                headers_done(s, c);
            }
            return;
        }
        if (c->method == HTTP_METHOD_POST && !c->header_done) {
            /* End of the request headers. A POST that has no login level is dropped here, whatever
             * handler it is for, and answered with 401; a guest login is enough at this point (the handlers may be stricter). */
            c->header_done = true;
            /* Deviation from v2.95: a page of another site cannot change the unit through the login the browser remembers. */
            const bool foreign = http_server_conn_foreign(c);
            if (c->auth == HTTP_AUTH_NONE || foreign) {
                if (strcmp(c->post_path, "/flash") == 0 && s->upload.owner_pcb == c->pcb)
                    s->upload.active = false;
                c->method = HTTP_METHOD_NONE;
                if (c->auth == HTTP_AUTH_NONE) {
                    http_send_401(s, c);
                } else {
                    logf_(s, 0, "http: POST %s from another web site refused", c->post_path);
                    http_send_403(s, c);
                }
                http_finish(s, c);
                return;
            }
        }
        /* POST: a blank line is meaningful to the handler itself (e.g. /flash step 4). */
    }

    if (c->method == HTTP_METHOD_POST) {
        if (strcmp(c->post_path, "/flash") == 0) {
            if (s->upload.active && s->upload.owner_pcb == c->pcb)
                upload_feed_line(s, c, line);
        } else {
            c->post_state = s->hal.post_dispatch(route_ctx(s), c->pcb, c->post_path, c->post_state, line);
            if (c->post_state == 0)
                c->method = HTTP_METHOD_NONE; /* handler answered (or refused): later lines are not its business */
        }
    }
}

void http_server_on_recv(struct http_server *s, struct http_conn *c, const uint8_t *data, size_t len)
{
    if (c->pcb == -1)
        return;
    if (data == NULL || len == 0) {
        http_server_on_close(s, c);
        return;
    }
    c->timeout_ticks = HTTP_RESPONSE_TIMEOUT_TICKS;

    for (size_t i = 0; i < len; ++i) {
        uint8_t byte = data[i];
        if (s->upload.active && s->upload.owner_pcb == c->pcb && s->upload.step >= HTTP_UPLOAD_STEP_STREAM) {
            upload_feed_byte(s, c, byte);
            if (!s->upload.active) {
                c->method = HTTP_METHOD_NONE; /* upload finished or aborted mid-stream */
                return;
            }
            continue;
        }
        if (c->method == HTTP_METHOD_POST && c->post_state == HTTP_POST_BODY_STATE && s->hal.post_byte != NULL &&
            strcmp(c->post_path, "/flash") != 0) {
            c->post_state = s->hal.post_byte(route_ctx(s), c->pcb, c->post_path, c->post_state, byte);
            if (c->pcb == -1)
                return;
            if (c->post_state == 0)
                c->method = HTTP_METHOD_NONE; /* body complete, the handler has answered */
            continue;
        }
        if (byte == '\n') {
            if (c->line_overflow) {
                /* a line of 256 bytes or more (CR included) is dropped whole at its LF */
                c->line_overflow = false;
                c->line_len = 0;
                continue;
            }
            if (c->line_len > 0 && c->line[c->line_len - 1] == '\r')
                c->line_len--;
            c->line[c->line_len] = '\0';
            process_line(s, c, c->line);
            c->line_len = 0;
            if (c->pcb == -1)
                return; /* a handler answered and closed the connection */
        } else if (c->line_len >= HTTP_LINE_MAX - 1) {
            c->line_overflow = true;
        } else {
            c->line[c->line_len++] = (char)byte;
        }
    }
}
