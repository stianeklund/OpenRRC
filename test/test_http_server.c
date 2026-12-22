/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "web/http_server.h"
#include "test.h"
#include "../src/util/crc.h"
#include "fw_http_vectors.h"

/* The v2.95 401 response with OpenRRC's own body text (OpenRRC wording, not v2.95). */
#define RESP_401 "HTTP/1.0 401 Authorization Required\r\nWWW-Authenticate: Basic realm=\"Remote Rig\"\r\nContent-Type: text/html\r\n\r\n" \
                 "<html>\r\n<head>\r\n<title>Error</title>\r\n" \
                 "<META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; charset=ISO-8859-1\">\r\n</head>\r\n" \
                 "<body><h1>401: login required</h1></body>\r\n</html>\r\n"

/* Same HTTP and document structure as the v2.95 vectors, with versioned browser assets. */
#define UI_ASSETS "<html>\r\n<head>\r\n<link rel=\"stylesheet\" type=\"text/css\" href=\"main.css?v=20\">\r\n" \
                  "<script src=\"utils.js?v=16\"></script>\r\n"
#define UI_HEAD_PLAIN "HTTP/1.0 200 OK\r\nContent-Type: text/html\r\n\r\n" UI_ASSETS
#define UI_HEAD_NOCACHE "HTTP/1.0 200 OK\r\nContent-Type: text/html\r\nExpires: -1\r\n" \
                        "Cache-Control: no-cache, must-revalidate\r\nPragma: no-cache\r\n\r\n" UI_ASSETS

struct fake {
    char sent[4096];
    size_t sent_len;
    int get_calls;
    char get_path[64];
    char get_query[64];
    uint8_t staging[FW_IMAGE_STAGING_SIZE];
    bool erased;
    int header_erases;
    int end_calls;
    int suspends;
    int resumes;
    int armed;   /* 1 application, 2 bootloader */
    bool refuse_bootloader;
    int post_calls;
    char post_path[64];
    int closes;
};

static int fk_write(void *ctx, int pcb, const uint8_t *data, size_t len)
{
    struct fake *f = ctx; (void)pcb;
    memcpy(f->sent + f->sent_len, data, len);
    f->sent_len += len;
    return 0;
}
static void fk_output(void *ctx, int pcb) { (void)ctx; (void)pcb; }
static int fk_close(void *ctx, int pcb) { (void)pcb; ((struct fake *)ctx)->closes++; return 0; }
static void fk_log(void *ctx, uint8_t tag, const char *line) {
    (void)tag; (void)ctx; (void)line; }
static void fk_get_dispatch(void *ctx, int pcb, const char *path, const char *query)
{
    struct fake *f = ctx; (void)pcb;
    f->get_calls++;
    snprintf(f->get_path, sizeof(f->get_path), "%s", path);
    snprintf(f->get_query, sizeof(f->get_query), "%s", query ? query : "");
}
static int fk_post_dispatch(void *ctx, int pcb, const char *path, int state, const char *line)
{
    struct fake *f = ctx; (void)pcb; (void)line;
    f->post_calls++;
    snprintf(f->post_path, sizeof(f->post_path), "%s", path);
    return state + 1;
}
static void fk_read_staging(void *ctx, uint32_t offset, uint8_t *dst, size_t len)
{
    struct fake *f = ctx;
    uint32_t base = offset; /* relative to the staging area, like fw_image_env documents */
    for (size_t i = 0; i < len; ++i)
        dst[i] = (base + i < sizeof(f->staging)) ? f->staging[base + i] : 0xff;
}
static void fk_erase(void *ctx) { ((struct fake *)ctx)->erased = true; }
static void fk_reject(void *ctx)
{
    struct fake *f = ctx;
    memset(f->staging, 0xff, 0x1000);
    f->header_erases++;
}
static void fk_end(void *ctx) { ((struct fake *)ctx)->end_calls++; }
static bool fk_accept(void *ctx, bool bootloader)
{
    struct fake *f = ctx;
    if (bootloader && f->refuse_bootloader)
        return false;
    f->armed = bootloader ? 2 : 1;
    return true;
}
static void fk_write_byte(void *ctx, uint32_t offset, uint8_t byte)
{
    struct fake *f = ctx;
    uint32_t idx = offset - FW_IMAGE_STAGING_BASE;
    if (idx < sizeof(f->staging)) f->staging[idx] = byte;
}

static struct http_hal make_hal(struct fake *f)
{
    struct http_hal h = {0};
    h.ctx = f;
    h.tcp_write = fk_write;
    h.tcp_output = fk_output;
    h.tcp_close = fk_close;
    h.log = fk_log;
    h.get_dispatch = fk_get_dispatch;
    h.post_dispatch = fk_post_dispatch;
    h.fw_image.ctx = f;
    h.fw_image.read_staging = fk_read_staging;
    h.fw_image.hardware_revision = 4; /* <=6: skip the downgrade/bootloader checks */
    h.erase_staging = fk_erase;
    h.write_staging_byte = fk_write_byte;
    h.reject_staging = fk_reject;
    h.end_staging = fk_end;
    h.accept_staging = fk_accept;
    return h;
}

static const struct http_get_entry GET_TABLE[] = {
    {"/", false},
    {"/status.htm", true},
};
static const struct http_post_entry POST_TABLE[] = {
    {"/settings"},
};

static void feed(struct http_server *s, struct http_conn *c, const char *text)
{
    http_server_on_recv(s, c, (const uint8_t *)text, strlen(text));
}

static void test_open_page_served_without_credentials(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);

    struct http_conn *c = http_server_on_accept(&s, 1);
    CHECK(c != NULL);
    feed(&s, c, "GET /?x=1 HTTP/1.0\r\n");
    feed(&s, c, "\r\n");
    CHECK_EQ_INT(1, f.get_calls);
    CHECK_EQ_STR("/", f.get_path);
    CHECK_EQ_STR("x=1", f.get_query);
}

static void test_locked_page_without_credentials_gets_401(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    strcpy(acc.primary_user, "admin");
    strcpy(acc.primary_pass, "secret");
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);

    struct http_conn *c = http_server_on_accept(&s, 1);
    feed(&s, c, "GET /status.htm HTTP/1.0\r\n");
    feed(&s, c, "\r\n");
    CHECK_EQ_INT(0, f.get_calls);
    CHECK(strstr(f.sent, "401 Authorization Required") != NULL);
    CHECK(strstr(f.sent, "realm=\"Remote Rig\"") != NULL);
    CHECK_EQ_INT(1, f.closes);
    CHECK_EQ_INT(-1, c->pcb);
}

static void test_basic_auth_primary_unlocks_locked_page(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    strcpy(acc.primary_user, "admin");
    strcpy(acc.primary_pass, "secret");
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);

    struct http_conn *c = http_server_on_accept(&s, 1);
    feed(&s, c, "GET /status.htm HTTP/1.0\r\n");
    feed(&s, c, "Authorization: Basic YWRtaW46c2VjcmV0\r\n"); /* "admin:secret" */
    feed(&s, c, "\r\n");
    CHECK_EQ_INT(1, f.get_calls);
    CHECK_EQ_STR("/status.htm", f.get_path);
}

static void test_secondary_account_blocked_when_primary_configured(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    strcpy(acc.primary_user, "admin");
    strcpy(acc.primary_pass, "secret");
    strcpy(acc.secondary_user, "guest");
    strcpy(acc.secondary_pass, "guest");
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);

    struct http_conn *c = http_server_on_accept(&s, 1);
    feed(&s, c, "GET /status.htm HTTP/1.0\r\n");
    feed(&s, c, "Authorization: Basic Z3Vlc3Q6Z3Vlc3Q=\r\n"); /* "guest:guest" */
    feed(&s, c, "\r\n");
    CHECK_EQ_INT(0, f.get_calls); /* secondary account cannot open a locked page here */
    CHECK(strstr(f.sent, "401 Authorization Required") != NULL);
}

static void test_unknown_path_gets_404(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);

    struct http_conn *c = http_server_on_accept(&s, 1);
    feed(&s, c, "GET /nope.htm HTTP/1.0\r\n");
    feed(&s, c, "\r\n");
    CHECK_EQ_STR("HTTP/1.0 404 Not Found\r\n", f.sent);
    CHECK_EQ_INT(1, f.closes);   /* the close ends the answer; the slot is free again */
    CHECK_EQ_INT(-1, c->pcb);
}

static void test_flash_upload_valid_application_image(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);

    struct http_conn *c = http_server_on_accept(&s, 1);
    feed(&s, c, "POST /flash HTTP/1.0\r\n");
    feed(&s, c, "Content-Type: multipart/form-data; boundary=XYZ\r\n");
    feed(&s, c, "\r\n");
    feed(&s, c, "--XYZ\r\n");
    feed(&s, c, "Content-Disposition: form-data; name=\"FIRMWARE\"\r\n");
    feed(&s, c, "\r\n");
    CHECK(!f.erased);

    /* 16-byte header + 16 bytes payload = 32 total, well-formed per firmware_image's rules. */
    uint8_t body[32];
    memset(body, 0, sizeof(body));
    uint32_t len = 32, crc;
    body[0]=0; body[1]=0; body[2]=0; body[3]=32; /* length, big-endian */
    for (uint32_t i = 16; i < len; ++i) body[i] = (uint8_t)(i * 3 + 1);
    crc = crc32_raw(body + 16, len - 16);
    body[4]=(uint8_t)(crc>>24); body[5]=(uint8_t)(crc>>16); body[6]=(uint8_t)(crc>>8); body[7]=(uint8_t)crc;
    body[12] = FW_IMAGE_TYPE_APPLICATION;
    body[13] = 0;

    http_server_on_recv(&s, c, body, FW_IMAGE_HEADER_SIZE - 1);
    CHECK(!f.erased);
    http_server_on_recv(&s, c, body + FW_IMAGE_HEADER_SIZE - 1, sizeof body - FW_IMAGE_HEADER_SIZE + 1);
    CHECK(f.erased);
    const char boundary_line[] = "\r\n--XYZ";
    http_server_on_recv(&s, c, (const uint8_t *)boundary_line, strlen(boundary_line));

    CHECK(s.upload.active); /* validation happens only at the LF after the boundary */
    CHECK_EQ_INT(0, (int)f.sent_len);
    http_server_on_recv(&s, c, (const uint8_t *)"--\r\n", 4);
    CHECK(!s.upload.active); /* validated and closed out */
    CHECK_EQ_INT(1, f.closes); /* the result page ends with the close */
    CHECK_EQ_INT(-1, c->pcb);
    CHECK_EQ_INT(32, (int)s.upload.staged_len);
    CHECK(memcmp(body, f.staging, sizeof body) == 0);
    CHECK_EQ_INT(0, f.staging[sizeof body]);   /* no multipart bytes written */
    CHECK(strstr(f.sent, UI_HEAD_NOCACHE) == f.sent);
    /* the text is written with CR before its LF, so the page carries CR LF there */
    CHECK(strstr(f.sent, FW_HTTP_META_ROBOTS "</head>\r\n<body>\r\nFirmware file OK, flashing!\r\n"
                         "</body>\r\n</html>\r\n") != NULL);
    CHECK(strstr(f.sent, "<pre>") == NULL);
    CHECK_EQ_INT(1, f.armed);
    CHECK_EQ_INT(0, f.header_erases);
}

static void upload_headers(struct http_server *s, struct http_conn *c, const char *content_type,
                           const char *part_name);

static void fk_suspend(void *ctx) { ++((struct fake *)ctx)->suspends; }
static void fk_resume(void *ctx) { ++((struct fake *)ctx)->resumes; }

/* Every call of the upload handler first lets the owner hang up an active call. */
static void test_flash_bad_headers_do_not_touch_staging(void)
{
    static struct fake f;
    static const struct {
        uint32_t length;
        uint8_t type, subtype;
        const char *message;
    } cases[] = {
        {32, FW_IMAGE_TYPE_BOOTLOADER, 0, "Not a firmware file for this unit: type 36, expected 35."},
        {32, FW_IMAGE_TYPE_APPLICATION, 1, "Wrong file subtype 1, expected 0."},
        {16, FW_IMAGE_TYPE_APPLICATION, 0, "The upload contained no firmware data."},
        {HTTP_UPLOAD_MAX + 1, FW_IMAGE_TYPE_APPLICATION, 0, "The firmware file is too large."},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        memset(&f, 0, sizeof f);
        struct http_hal hal = make_hal(&f);
        struct http_accounts acc = {0};
        struct http_server s;
        http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
        struct http_conn *c = http_server_on_accept(&s, 1);
        upload_headers(&s, c, "Content-Type: multipart/form-data; boundary=B", FW_HTTP_PART_FIRMWARE);
        const uint32_t len = cases[i].length;
        const uint8_t body[32] = {(uint8_t)(len >> 24), (uint8_t)(len >> 16), (uint8_t)(len >> 8), (uint8_t)len,
                                  [12] = cases[i].type, [13] = cases[i].subtype};
        http_server_on_recv(&s, c, body, sizeof body);
        feed(&s, c, "\r\n--B--\r\n");
        CHECK(strstr(f.sent, cases[i].message) != NULL);
        CHECK(!f.erased);
        CHECK_EQ_INT(0, f.header_erases);
        CHECK_EQ_INT(0, f.end_calls);
        CHECK_EQ_INT(0, f.armed);
        CHECK_EQ_INT(0, f.staging[3]);
        CHECK_EQ_INT(0, f.staging[12]);
        CHECK_EQ_INT(1, f.closes);
    }
}

/* A file that passes the header check still needs its payload checked and the staging header erased on failure. */
static void test_flash_write_window_closes_once(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    struct http_server s;
    const uint8_t bad_crc[32] = {[3] = 32, [12] = FW_IMAGE_TYPE_APPLICATION, [31] = 1};
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(&s, 1);
    upload_headers(&s, c, "Content-Type: multipart/form-data; boundary=B", FW_HTTP_PART_FIRMWARE);
    http_server_on_recv(&s, c, bad_crc, sizeof bad_crc);
    CHECK_EQ_INT(0, f.end_calls);
    feed(&s, c, "\r\n--B--\r\n");
    CHECK_EQ_INT(1, f.end_calls);
    CHECK(strstr(f.sent, "Checksum error") != NULL);
    CHECK_EQ_INT(0, f.armed);
    CHECK_EQ_INT(0xff, f.staging[12]);

    c = http_server_on_accept(&s, 2);
    upload_headers(&s, c, "Content-Type: multipart/form-data; boundary=B", FW_HTTP_PART_FIRMWARE);
    http_server_on_recv(&s, c, bad_crc, sizeof bad_crc);
    http_server_on_close(&s, c);
    CHECK_EQ_INT(2, f.end_calls);
    CHECK_EQ_INT(1, f.header_erases);
}

/* A platform that does not take bootloader images (the port) refuses them after a valid check: header erased, nothing armed. */
static void test_flash_refused_bootloader_image_is_rejected(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    f.refuse_bootloader = true;
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(&s, 1);
    upload_headers(&s, c, "Content-Type: multipart/form-data; boundary=B", FW_HTTP_PART_BOOTWARE);
    uint8_t body[32];
    memset(body, 0, sizeof(body));
    body[3] = 32;
    for (uint32_t i = 16; i < 32; ++i) body[i] = (uint8_t)(i * 5 + 3);
    uint32_t crc = crc32_raw(body + 16, 16);
    body[4] = (uint8_t)(crc >> 24); body[5] = (uint8_t)(crc >> 16); body[6] = (uint8_t)(crc >> 8); body[7] = (uint8_t)crc;
    body[12] = FW_IMAGE_TYPE_BOOTLOADER;
    http_server_on_recv(&s, c, body, sizeof(body));
    feed(&s, c, "\r\n--B--\r\n");
    CHECK(strstr(f.sent, "This firmware cannot install bootloader updates.\r\n") != NULL);
    CHECK(strstr(f.sent, "Bootloader file OK") == NULL);
    CHECK_EQ_INT(0, f.armed);
    CHECK_EQ_INT(1, f.header_erases);
}

static void test_flash_streams_after_header_check(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    memset(f.staging, 0xff, sizeof(f.staging));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(&s, 1);
    upload_headers(&s, c, "Content-Type: multipart/form-data; boundary=B", FW_HTTP_PART_FIRMWARE);
    const uint8_t header[FW_IMAGE_HEADER_SIZE] = {[3] = 32, [12] = FW_IMAGE_TYPE_APPLICATION};
    http_server_on_recv(&s, c, header, sizeof header);
    CHECK(!f.erased);
    feed(&s, c, "01234");
    CHECK(!f.erased);   /* five bytes of lookbehind for CRLF--B */
    feed(&s, c, "5");
    CHECK(f.erased);
    CHECK(memcmp(header, f.staging, sizeof header) == 0);
    CHECK_EQ_INT('0', f.staging[sizeof header]);
    CHECK_EQ_INT(0xff, f.staging[sizeof header + 1]);
}

static void upload_headers(struct http_server *s, struct http_conn *c, const char *content_type,
                           const char *part_name)
{
    feed(s, c, "POST /flash HTTP/1.0\r\n");
    feed(s, c, content_type);
    feed(s, c, "\r\n\r\n--B\r\n");
    feed(s, c, part_name);
    feed(s, c, "\r\n\r\n");
}

/* The running call ends only for a logged-in upload that sends data, and calls come back unless a new firmware is installed. */
static void test_flash_upload_suspends_the_call(void)
{
    static struct fake f;
    static const uint8_t bad[32] = {[3] = 32, [12] = FW_IMAGE_TYPE_APPLICATION, [13] = 1};
    uint8_t good[32] = {[3] = 32, [12] = FW_IMAGE_TYPE_APPLICATION};
    struct http_accounts acc = {0};
    struct http_accounts locked = {0};
    struct http_server s;
    struct http_conn *c;

    const uint32_t crc = crc32_raw(good + 16, 16);
    good[4] = (uint8_t)(crc >> 24); good[5] = (uint8_t)(crc >> 16); good[6] = (uint8_t)(crc >> 8); good[7] = (uint8_t)crc;
    strcpy(locked.primary_user, "admin");
    strcpy(locked.primary_pass, "secret");

    /* no login: the call goes on */
    memset(&f, 0, sizeof f);
    struct http_hal hal = make_hal(&f);
    hal.suspend_call = fk_suspend;
    hal.resume_call = fk_resume;
    http_server_init(&s, &hal, &locked, GET_TABLE, 2, POST_TABLE, 1);
    c = http_server_on_accept(&s, 1);
    upload_headers(&s, c, "Content-Type: multipart/form-data; boundary=B", FW_HTTP_PART_FIRMWARE);
    http_server_on_recv(&s, c, good, sizeof good);
    http_server_on_close(&s, c);
    CHECK_EQ_INT(0, f.suspends);
    CHECK_EQ_INT(0, f.resumes);
    CHECK(!f.erased);

    /* sent by a page of another site: refused, the call goes on */
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    c = http_server_on_accept(&s, 1);
    f.sent_len = 0;
    memset(f.sent, 0, sizeof f.sent);
    upload_headers(&s, c, "Host: 192.168.1.50\r\nOrigin: http://evil.example\r\n"
                          "Content-Type: multipart/form-data; boundary=B", FW_HTTP_PART_FIRMWARE);
    CHECK(strstr(f.sent, "403 Forbidden") != NULL);
    CHECK(!s.upload.active);
    http_server_on_recv(&s, c, good, sizeof good);
    CHECK_EQ_INT(0, f.suspends);
    CHECK(!f.erased);

    /* headers only, then the browser goes away: the call goes on */
    c = http_server_on_accept(&s, 1);
    feed(&s, c, "POST /flash HTTP/1.0\r\nContent-Type: multipart/form-data; boundary=B\r\n");
    CHECK_EQ_INT(0, f.suspends);
    http_server_on_close(&s, c);
    CHECK_EQ_INT(0, f.resumes);

    /* refused file: suspended, then calls are allowed again */
    c = http_server_on_accept(&s, 1);
    upload_headers(&s, c, "Content-Type: multipart/form-data; boundary=B", FW_HTTP_PART_FIRMWARE);
    CHECK_EQ_INT(0, f.suspends);
    http_server_on_recv(&s, c, bad, sizeof bad);
    CHECK(f.suspends >= 1);
    CHECK_EQ_INT(0, f.resumes);
    feed(&s, c, "\r\n--B--\r\n");
    CHECK(!s.upload.active);
    CHECK_EQ_INT(1, f.resumes);

    /* connection lost in the middle */
    memset(&f, 0, sizeof f);
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    c = http_server_on_accept(&s, 1);
    upload_headers(&s, c, "Content-Type: multipart/form-data; boundary=B", FW_HTTP_PART_FIRMWARE);
    http_server_on_recv(&s, c, good, 20);
    CHECK_EQ_INT(0, f.resumes);
    http_server_on_close(&s, c);
    CHECK_EQ_INT(1, f.resumes);

    /* accepted: the unit restarts into the new firmware, no new call before that */
    memset(&f, 0, sizeof f);
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    c = http_server_on_accept(&s, 1);
    upload_headers(&s, c, "Content-Type: multipart/form-data; boundary=B", FW_HTTP_PART_FIRMWARE);
    http_server_on_recv(&s, c, good, sizeof good);
    feed(&s, c, "\r\n--B--\r\n");
    CHECK_EQ_INT(1, f.armed);
    CHECK(f.suspends >= 1);
    CHECK_EQ_INT(0, f.resumes);
}

static void test_flash_bad_image_reports_validator_text(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(&s, 1);
    upload_headers(&s, c, "Content-Type: multipart/form-data; boundary=B", FW_HTTP_PART_FIRMWARE);
    const uint8_t header[FW_IMAGE_HEADER_SIZE] = {[3] = 32, [12] = FW_IMAGE_TYPE_APPLICATION};
    http_server_on_recv(&s, c, header, sizeof header);
    feed(&s, c, "\r\n--B--\r\n");
    CHECK(!f.erased);
    CHECK_EQ_INT(0, f.header_erases);
    CHECK(strstr(f.sent, "The upload contained no firmware data.") != NULL);
    CHECK(strstr(f.sent, FW_HTTP_MSG_FIRMWARE_OK) == NULL);
}

static void test_flash_bootloader_part_message(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(&s, 1);
    upload_headers(&s, c, "Content-Type: multipart/form-data; boundary=B", FW_HTTP_PART_BOOTWARE);
    CHECK(s.upload.is_bootloader);
}

static void test_flash_boundary_stops_at_space_and_caps_at_60(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(&s, 1);
    feed(&s, c, "POST /flash HTTP/1.0\r\n");
    feed(&s, c, "Content-Type: multipart/form-data; boundary=ab;c d\r\n");
    CHECK_EQ_STR("ab;c", s.upload.boundary);
    http_server_on_close(&s, c);

    c = http_server_on_accept(&s, 2);
    char longline[160];
    snprintf(longline, sizeof(longline), "Content-Type: x; boundary=%0100d\r\n", 7);
    feed(&s, c, "POST /flash HTTP/1.0\r\n");
    feed(&s, c, longline);
    CHECK_EQ_INT(60, (int)strlen(s.upload.boundary));
}

static void test_flash_too_big_sends_nothing(void)
{
    static struct fake big;
    struct fake *f = &big;
    memset(f, 0, sizeof(*f));
    struct http_hal hal = make_hal(f);
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(&s, 1);
    upload_headers(&s, c, "Content-Type: multipart/form-data; boundary=B", FW_HTTP_PART_FIRMWARE);
    uint8_t chunk[1024];
    memset(chunk, 0x55, sizeof(chunk));
    const uint8_t header[FW_IMAGE_HEADER_SIZE] = {0, 8, 0, 0, [12] = FW_IMAGE_TYPE_APPLICATION};
    http_server_on_recv(&s, c, header, sizeof header);
    for (size_t i = 0; i < HTTP_UPLOAD_MAX / sizeof(chunk) + 1 && s.upload.active; ++i)
        http_server_on_recv(&s, c, chunk, sizeof(chunk));
    CHECK(!s.upload.active);
    CHECK_EQ_INT(0, (int)f->sent_len);
}

static void test_escape_html(void)
{
    char out[64];
    http_escape_html("a<b>&\"'\xe9", out, sizeof(out));
    CHECK_EQ_STR("a&#60;b&#62;&#38;&#34;&#39;&#233;", out);
    CHECK_EQ_INT(5, (int)http_escape_html("<<<", out, 6)); /* second reference does not fit */
    CHECK_EQ_INT(5, (int)html_escape("<<<", out, 6));
    CHECK_EQ_STR("&#60;", out);
}

/* ---- HTTP response checks against optional reference vectors ---- */

static void test_responses_match_reference_strings(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(&s, 1);

    http_send_401(&s, c);
    CHECK_EQ_STR(RESP_401, f.sent);
    CHECK(strstr(f.sent, "Basic realm=\"Remote Rig\"") != NULL);
    f.sent_len = 0; memset(f.sent, 0, sizeof(f.sent));
    http_send_404(&s, c);
    CHECK_EQ_STR(FW_HTTP_STATUS_404, f.sent);

    char buf[512];
    http_build_html_header(buf, sizeof(buf), false, NULL);
    CHECK_EQ_STR(UI_HEAD_PLAIN FW_HTTP_META_ROBOTS "</head>\r\n", buf);
    http_build_html_header(buf, sizeof(buf), true, NULL);
    CHECK_EQ_STR(UI_HEAD_NOCACHE FW_HTTP_META_ROBOTS "</head>\r\n", buf);
    http_build_html_header(buf, sizeof(buf), true, "T");
    CHECK_EQ_STR(UI_HEAD_NOCACHE FW_HTTP_TITLE_OPEN "T" FW_HTTP_TITLE_CLOSE FW_HTTP_META_ROBOTS "</head>\r\n",
                 buf);
}

static void test_firmware_get_table_routing(void)
{
    enum { N = sizeof(FW_HTTP_GET) / sizeof(FW_HTTP_GET[0]) };
    struct http_get_entry table[N];
    for (size_t i = 0; i < N; ++i) {
        table[i].path = FW_HTTP_GET[i].path;
        table[i].locked = FW_HTTP_GET[i].locked;
    }
    CHECK_EQ_INT(29, N);
    for (size_t i = 0; i < N; ++i) {
        static struct fake f; memset(&f, 0, sizeof(f));
        struct http_hal hal = make_hal(&f);
        struct http_accounts acc = {0};
        strcpy(acc.primary_user, "admin");
        strcpy(acc.primary_pass, "secret");
        struct http_server s;
        http_server_init(&s, &hal, &acc, table, N, POST_TABLE, 1);
        struct http_conn *c = http_server_on_accept(&s, 1);
        char req[96];
        snprintf(req, sizeof(req), "GET %s HTTP/1.0\r\n", table[i].path);
        feed(&s, c, req);
        feed(&s, c, "\r\n");
        if (table[i].locked) {
            CHECK_EQ_INT(0, f.get_calls);
            CHECK_EQ_STR(RESP_401, f.sent);
        } else {
            CHECK_EQ_INT(1, f.get_calls);
            CHECK_EQ_STR(table[i].path, f.get_path);
        }
    }
}

static void test_firmware_post_table_routing(void)
{
    enum { N = sizeof(FW_HTTP_POST) / sizeof(FW_HTTP_POST[0]) };
    struct http_post_entry table[N];
    for (size_t i = 0; i < N; ++i)
        table[i].path = FW_HTTP_POST[i].path;
    CHECK_EQ_INT(5, N);
    CHECK_EQ_STR("/flash", FW_HTTP_POST[0].path);
    for (size_t i = 1; i < N; ++i) { /* /flash has its own state machine; the others reach post_dispatch */
        static struct fake f; memset(&f, 0, sizeof(f));
        struct http_hal hal = make_hal(&f);
        struct http_accounts acc = {0};
        struct http_server s;
        http_server_init(&s, &hal, &acc, GET_TABLE, 2, table, N);
        struct http_conn *c = http_server_on_accept(&s, 1);
        char req[96];
        snprintf(req, sizeof(req), "POST %s HTTP/1.0\r\n", table[i].path);
        feed(&s, c, req);
        CHECK_EQ_INT(0, (int)f.sent_len);
        CHECK_EQ_INT(1, c->post_state);
    }
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, table, N);
    struct http_conn *c = http_server_on_accept(&s, 1);
    feed(&s, c, "POST /nope HTTP/1.0\r\n");
    CHECK_EQ_STR(FW_HTTP_STATUS_404, f.sent);
}

struct body_log {
    char bytes[64];
    size_t n;
    int final_state;
};
static struct body_log g_body;
static int fk_post_line(void *ctx, int pcb, const char *path, int state, const char *line)
{
    (void)ctx; (void)pcb; (void)path; (void)line;
    return state == 2 ? HTTP_POST_BODY_STATE : state + 1;
}
static int fk_post_byte(void *ctx, int pcb, const char *path, int state, uint8_t byte)
{
    (void)ctx; (void)pcb; (void)path; (void)state;
    g_body.bytes[g_body.n++] = (char)byte;
    return g_body.n == 5 ? 0 : HTTP_POST_BODY_STATE;
}

static void test_post_body_is_fed_bytewise(void)
{
    static struct fake f;
    memset(&f, 0, sizeof f);
    memset(&g_body, 0, sizeof g_body);
    struct http_hal hal = make_hal(&f);
    hal.post_dispatch = fk_post_line;
    hal.post_byte = fk_post_byte;
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(&s, 1);
    feed(&s, c, "POST /settings HTTP/1.0\r\n");
    feed(&s, c, "Content-Length: 5\r\n");
    feed(&s, c, "\r\n");
    CHECK_EQ_INT(HTTP_POST_BODY_STATE, c->post_state);
    feed(&s, c, "a=1&b\n"); /* no line splitting inside the body, an LF is just a byte */
    CHECK_EQ_INT(5, (int)g_body.n);
    CHECK_EQ_INT(0, c->post_state);
    CHECK(c->method == HTTP_METHOD_NONE);
}

static void test_basic_auth_prefix_matches_reference(void)
{
    CHECK_EQ_STR("Authorization: Basic ", FW_HTTP_AUTH_BASIC_PREFIX);
    CHECK_EQ_STR("application/x-www-form-urlencoded", FW_HTTP_CT_URLENCODED);
    CHECK_EQ_STR("boundary=", FW_HTTP_BOUNDARY_KEY);
}

/* ---- login gate of /flash, streaming, route context --------------------------------------------- */

static void test_flash_upload_needs_the_login(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    strcpy(acc.primary_user, "admin");
    strcpy(acc.primary_pass, "secret");
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);

    struct http_conn *c = http_server_on_accept(&s, 1);
    feed(&s, c, "POST /flash HTTP/1.0\r\n");
    feed(&s, c, "Content-Type: multipart/form-data; boundary=XYZ\r\n\r\n--XYZ\r\n");
    feed(&s, c, "Content-Disposition: form-data; name=\"FIRMWARE\"\r\n");
    feed(&s, c, "\r\n");
    CHECK(!f.erased);               /* the staging area is not touched without the login */
    CHECK(!s.upload.active);
    CHECK(strstr(f.sent, "401 Authorization Required") != NULL);

    memset(&f, 0, sizeof(f));
    c = http_server_on_accept(&s, 2);
    feed(&s, c, "POST /flash HTTP/1.0\r\n");
    feed(&s, c, "Authorization: Basic YWRtaW46c2VjcmV0\r\n");
    feed(&s, c, "Content-Type: multipart/form-data; boundary=XYZ\r\n\r\n--XYZ\r\n");
    feed(&s, c, "Content-Disposition: form-data; name=\"FIRMWARE\"\r\n");
    feed(&s, c, "\r\n");
    CHECK(!f.erased);
    const uint8_t body[32] = {[3] = 32, [12] = FW_IMAGE_TYPE_APPLICATION};
    http_server_on_recv(&s, c, body, sizeof body);
    CHECK(f.erased);
}

struct stream_fake {
    struct fake base;
    size_t room;
    size_t produced;
    int finished;
    int closes;
};

static int sf_write(void *ctx, int pcb, const uint8_t *data, size_t len)
{
    struct stream_fake *f = ctx;
    if (len > f->room) return -1;
    f->room -= len;
    return fk_write(&f->base, pcb, data, len);
}
static size_t sf_sndbuf(void *ctx, int pcb) { (void)pcb; return ((struct stream_fake *)ctx)->room; }
static int sf_close(void *ctx, int pcb) { (void)pcb; ((struct stream_fake *)ctx)->closes++; return 0; }

static size_t sf_produce(void *ctx, uint8_t *buf, size_t cap)
{
    struct stream_fake *f = ctx;
    const size_t total = 2500;
    size_t n = total - f->produced;
    if (n > cap) n = cap;
    for (size_t i = 0; i < n; ++i) buf[i] = (uint8_t)('a' + (f->produced + i) % 26);
    f->produced += n;
    return n;
}
static void sf_finish(void *ctx) { ((struct stream_fake *)ctx)->finished++; }

static const struct http_stream_ops SF_OPS = {sf_produce, sf_finish};

static void test_stream_pulls_pieces_as_room_appears_then_closes(void)
{
    static struct stream_fake f; memset(&f, 0, sizeof f);
    struct http_hal hal = make_hal(&f.base);
    hal.ctx = &f;
    hal.tcp_write = sf_write;
    hal.tcp_sndbuf = sf_sndbuf;
    hal.tcp_close = sf_close;
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(&s, 1);

    f.room = 700;
    CHECK(http_start_stream(&s, c, "HEAD\r\n\r\n", 8, &SF_OPS, &f));
    CHECK(!http_start_stream(&s, c, "", 0, &SF_OPS, &f));     /* one stream per connection */
    CHECK_EQ_INT(0, f.closes);
    CHECK_EQ_INT(8, (int)f.base.sent_len);                     /* only the header in the callback */
    CHECK(http_server_poll_stream(&s));
    CHECK_EQ_INT(700, (int)f.base.sent_len);
    for (int i = 0; i < 20 && f.closes == 0; ++i) {
        f.room = 600;
        http_server_on_sent(&s, c);
        CHECK(http_server_poll_stream(&s));
    }
    CHECK_EQ_INT(1, f.closes);
    CHECK_EQ_INT(1, f.finished);
    CHECK_EQ_INT(8 + 2500, (int)f.base.sent_len);
    CHECK(f.base.sent[8] == 'a' && f.base.sent[8 + 26] == 'a' && f.base.sent[8 + 2499] == (char)('a' + 2499 % 26));
    CHECK_EQ_INT(-1, c->pcb);
}

static void test_stream_finish_runs_when_connection_dies(void)
{
    static struct stream_fake f; memset(&f, 0, sizeof f);
    struct http_hal hal = make_hal(&f.base);
    hal.ctx = &f;
    hal.tcp_write = sf_write;
    hal.tcp_sndbuf = sf_sndbuf;
    hal.tcp_close = sf_close;
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(&s, 1);
    f.room = 100;
    CHECK(http_start_stream(&s, c, "", 0, &SF_OPS, &f));
    http_server_on_close(&s, c);
    CHECK_EQ_INT(1, f.finished);
    http_server_on_close(&s, c);                               /* a second close changes nothing */
    CHECK_EQ_INT(1, f.finished);
    CHECK_EQ_INT(1, f.closes);
}

static void test_stream_waits_while_the_send_buffer_is_full(void)
{
    static struct stream_fake f; memset(&f, 0, sizeof f);
    struct http_hal hal = make_hal(&f.base);
    hal.ctx = &f;
    hal.tcp_write = sf_write;
    hal.tcp_sndbuf = sf_sndbuf;
    hal.tcp_close = sf_close;
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(&s, 1);
    f.room = 0;
    CHECK(http_start_stream(&s, c, "", 0, &SF_OPS, &f));
    CHECK_EQ_INT(0, (int)f.produced);
    http_server_on_sent(&s, c);
    CHECK_EQ_INT(0, (int)f.produced);
    CHECK(!http_server_poll_stream(&s));
    f.room = 50;
    http_server_on_sent(&s, c);
    CHECK_EQ_INT(0, (int)f.produced);
    CHECK(http_server_poll_stream(&s));
    CHECK_EQ_INT(50, (int)f.produced);
}

static void test_conn_authorized_rules(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    struct http_accounts acc = {0};
    struct http_server s;
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(&s, 1);
    CHECK(http_server_conn_authorized(&s, c));                 /* no account at all */
    strcpy(s.accounts.primary_user, "a");
    strcpy(s.accounts.primary_pass, "b");
    CHECK(!http_server_conn_authorized(&s, c));
    c->auth = HTTP_AUTH_SECONDARY;
    CHECK(!http_server_conn_authorized(&s, c));                /* guests never pass while a primary account exists */
    c->auth = HTTP_AUTH_PRIMARY;
    CHECK(http_server_conn_authorized(&s, c));
    s.accounts.primary_user[0] = '\0';
    strcpy(s.accounts.secondary_user, "g");
    strcpy(s.accounts.secondary_pass, "h");
    c->auth = HTTP_AUTH_SECONDARY;
    CHECK(http_server_conn_authorized(&s, c));
}

/* ---- auth level / page lock ---------- */

static struct http_conn *auth_request(struct fake *f, struct http_server *s, const struct http_accounts *acc,
                                      const char *text)
{
    struct http_hal hal = make_hal(f);
    http_server_init(s, &hal, acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(s, 1);
    feed(s, c, text);
    return c;
}

static void test_unknown_path_is_404_even_when_accounts_exist(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    strcpy(acc.primary_user, "admin");
    strcpy(acc.primary_pass, "secret");
    struct http_server s;
    auth_request(&f, &s, &acc, "GET /nope.htm HTTP/1.0\r\nHost: x\r\n\r\n");
    CHECK(strstr(f.sent, "404 Not Found") != NULL);
    CHECK(strstr(f.sent, "401") == NULL);
}

static void test_password_alone_counts_as_a_configured_account(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    strcpy(acc.primary_pass, "secret");
    struct http_server s;
    auth_request(&f, &s, &acc, "GET /status.htm HTTP/1.0\r\nHost: x\r\n\r\n");
    CHECK_EQ_INT(0, f.get_calls);
    CHECK(strstr(f.sent, "401 Authorization Required") != NULL);
}

static void test_secondary_only_unit_still_asks_for_the_login(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    strcpy(acc.secondary_user, "guest");
    strcpy(acc.secondary_pass, "pw");
    struct http_server s;
    auth_request(&f, &s, &acc, "GET /status.htm HTTP/1.0\r\nHost: x\r\n\r\n");
    CHECK_EQ_INT(0, f.get_calls);
    CHECK(strstr(f.sent, "401 Authorization Required") != NULL);

    static struct fake g; memset(&g, 0, sizeof(g));
    static struct http_server s2;
    auth_request(&g, &s2, &acc, "GET /status.htm HTTP/1.0\r\nAuthorization: Basic Z3Vlc3Q6cHc=\r\n\r\n"); /* guest:pw */
    CHECK_EQ_INT(1, g.get_calls);
}

static void test_failed_login_keeps_an_earlier_secondary_match(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    strcpy(acc.secondary_user, "guest");
    strcpy(acc.secondary_pass, "pw");
    struct http_server s;
    struct http_conn *c = auth_request(&f, &s, &acc,
        "GET /status.htm HTTP/1.0\r\nAuthorization: Basic Z3Vlc3Q6cHc=\r\nAuthorization: Basic YmFkOmJhZA==\r\n\r\n");
    CHECK_EQ_INT(HTTP_AUTH_SECONDARY, (int)c->auth);
    CHECK_EQ_INT(1, f.get_calls);
}

static void test_primary_login_overrides_a_secondary_match(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    strcpy(acc.primary_user, "admin");
    strcpy(acc.primary_pass, "secret");
    strcpy(acc.secondary_user, "guest");
    strcpy(acc.secondary_pass, "pw");
    struct http_server s;
    struct http_conn *c = auth_request(&f, &s, &acc,
        "GET /status.htm HTTP/1.0\r\nAuthorization: Basic Z3Vlc3Q6cHc=\r\nAuthorization: Basic YWRtaW46c2VjcmV0\r\n\r\n");
    CHECK_EQ_INT(HTTP_AUTH_PRIMARY, (int)c->auth);
    CHECK_EQ_INT(1, f.get_calls);
}

static void test_unknown_method_gets_401_only_without_a_level(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    strcpy(acc.primary_user, "admin");
    strcpy(acc.primary_pass, "secret");
    struct http_server s;
    auth_request(&f, &s, &acc, "HEAD /status.htm HTTP/1.0\r\nHost: x\r\n\r\n");
    CHECK(strstr(f.sent, "401 Authorization Required") != NULL);

    static struct fake g; memset(&g, 0, sizeof(g));
    struct http_accounts none = {0};
    static struct http_server s2;
    auth_request(&g, &s2, &none, "HEAD /status.htm HTTP/1.0\r\nHost: x\r\n\r\n");
    CHECK_EQ_INT(0, (int)g.sent_len);
    CHECK_EQ_INT(0, g.get_calls);
}

static void test_request_line_without_version_is_404_even_with_login(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    strcpy(acc.primary_user, "admin");
    strcpy(acc.primary_pass, "secret");
    struct http_server s;
    auth_request(&f, &s, &acc, "GET /status.htm\r\nAuthorization: Basic YWRtaW46c2VjcmV0\r\n\r\n");
    CHECK_EQ_INT(0, f.get_calls);
    CHECK(strstr(f.sent, "404 Not Found") != NULL);
}

static void test_request_line_window_is_64_characters(void)
{
    char request[256];
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    struct http_server s;
    /* "/?" + 59 + " HTTP/1.0" ends the 64-character window with the space inside it */
    snprintf(request, sizeof request, "GET /?%.*s HTTP/1.0\r\nHost: x\r\n\r\n", 61, "qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq");
    auth_request(&f, &s, &acc, request);
    CHECK_EQ_INT(1, f.get_calls);

    static struct fake g; memset(&g, 0, sizeof(g));
    static struct http_server s2;
    snprintf(request, sizeof request, "GET /?%.*s HTTP/1.0\r\nHost: x\r\n\r\n", 62, "qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq");
    auth_request(&g, &s2, &acc, request);
    CHECK_EQ_INT(0, g.get_calls);                      /* the space falls outside the window: no end of path, 404 */
    CHECK(strstr(g.sent, "404 Not Found") != NULL);
}

static void test_question_mark_after_the_path_does_not_unlock_a_page(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    strcpy(acc.primary_user, "admin");
    strcpy(acc.primary_pass, "secret");
    struct http_server s;
    auth_request(&f, &s, &acc, "GET /status.htm HTTP/1.0?x\r\nHost: x\r\n\r\n");
    CHECK_EQ_INT(0, f.get_calls);
    CHECK(strstr(f.sent, "401 Authorization Required") != NULL);
}

static void test_request_without_headers_is_served_when_no_account_exists(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    struct http_server s;
    auth_request(&f, &s, &acc, "GET /status.htm HTTP/1.0\r\n\r\n");
    CHECK_EQ_INT(1, f.get_calls);
}

/* ---- POST gate and request-line limits ---------- */

static void test_post_path_is_cut_at_the_query(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    struct http_server s;
    auth_request(&f, &s, &acc, "POST /settings?x=1 HTTP/1.0\r\nHost: x\r\n");
    CHECK_EQ_INT(2, f.post_calls);
    CHECK_EQ_STR("/settings", f.post_path);
}

static void test_post_request_line_without_version_is_404(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    struct http_server s;
    auth_request(&f, &s, &acc, "POST /settings\r\nHost: x\r\n\r\n");
    CHECK_EQ_INT(0, f.post_calls);
    CHECK(strstr(f.sent, "404 Not Found") != NULL);
    CHECK_EQ_INT(1, f.closes);
}

static void test_post_without_login_is_dropped_at_the_end_of_the_headers(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    strcpy(acc.primary_user, "admin");
    strcpy(acc.primary_pass, "secret");
    struct http_server s;
    auth_request(&f, &s, &acc, "POST /settings HTTP/1.0\r\nHost: x\r\n\r\na=b");
    CHECK_EQ_INT(2, f.post_calls);   /* the request line and Host; the blank line never reaches the handler */
    CHECK(strstr(f.sent, "401 Authorization Required") != NULL);
}

static void test_post_with_guest_login_passes_the_firmware_gate(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    strcpy(acc.primary_user, "admin");
    strcpy(acc.primary_pass, "secret");
    strcpy(acc.secondary_user, "guest");
    strcpy(acc.secondary_pass, "guest");
    struct http_server s;
    auth_request(&f, &s, &acc, "POST /settings HTTP/1.0\r\nAuthorization: Basic Z3Vlc3Q6Z3Vlc3Q=\r\n\r\n");
    CHECK_EQ_INT(3, f.post_calls);
    CHECK(strstr(f.sent, "401") == NULL);
}

static void test_post_without_any_header_line_is_dropped(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    struct http_server s;
    auth_request(&f, &s, &acc, "POST /settings HTTP/1.0\r\n\r\n");
    CHECK_EQ_INT(1, f.post_calls);
    CHECK(strstr(f.sent, "401 Authorization Required") != NULL);
}

static void test_header_line_of_256_bytes_is_dropped_and_255_is_kept(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_accounts acc = {0};
    struct http_server s;
    char text[1024];
    char pad[400];
    memset(pad, 'x', sizeof pad);
    pad[253] = '\0';   /* 253 + "H:" is 255 bytes before the CR... */
    snprintf(text, sizeof text, "POST /settings HTTP/1.0\r\nH:%s\r\n", pad);
    auth_request(&f, &s, &acc, text);
    CHECK_EQ_INT(1, f.post_calls);     /* ...which makes 256 with the CR: dropped, only the request line was dispatched */

    memset(&f, 0, sizeof(f));
    pad[252] = '\0';
    snprintf(text, sizeof text, "POST /settings HTTP/1.0\r\nH:%s\r\n", pad);
    auth_request(&f, &s, &acc, text);
    CHECK_EQ_INT(2, f.post_calls);     /* 255 bytes with the CR: kept */
}

static char g_http_log[512];
static void http_log_cb(void *ctx, uint8_t tag, const char *line)
{
    (void)tag;
    (void)ctx;
    (void)strncat(g_http_log, line, sizeof g_http_log - strlen(g_http_log) - 1);
    (void)strncat(g_http_log, "\n", sizeof g_http_log - strlen(g_http_log) - 1);
}
static uint8_t http_dbg_level(void *ctx) { (void)ctx; return 1; }

static void test_console_debug_logs(void)
{
    static struct fake f; memset(&f, 0, sizeof(f));
    struct http_hal hal = make_hal(&f);
    hal.log = http_log_cb;
    hal.debug_level = http_dbg_level;
    struct http_accounts acc = {0};
    struct http_server s;
    g_http_log[0] = '\0';
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    struct http_conn *c = http_server_on_accept(&s, 1);
    feed(&s, c, "GET /?x=1 HTTP/1.0\r\n\r\n");
    http_server_on_close(&s, c);
    CHECK(strstr(g_http_log, "http: connection 0 opened\n") != NULL);
    CHECK(strstr(g_http_log, "http: GET /, query 'x=1', connection 0\n") != NULL);
    CHECK(strstr(g_http_log, "http: connection 0 closed\n") != NULL);

    /* Debug level 0 suppresses level-1 connect/GET/close traces while keeping errors. */
    memset(&f, 0, sizeof(f));
    hal.debug_level = NULL;
    g_http_log[0] = '\0';
    http_server_init(&s, &hal, &acc, GET_TABLE, 2, POST_TABLE, 1);
    c = http_server_on_accept(&s, 2);
    feed(&s, c, "GET /missing HTTP/1.0\r\n\r\n");
    http_server_on_close(&s, c);
    CHECK(strstr(g_http_log, "opened") == NULL);
    CHECK(strstr(g_http_log, "http: GET ") == NULL);
    CHECK(strstr(g_http_log, "closed") == NULL);
    CHECK(strstr(g_http_log, "http: no page at /missing\n") != NULL);
}

int main(void)
{
    RUN(test_open_page_served_without_credentials);
    RUN(test_locked_page_without_credentials_gets_401);
    RUN(test_basic_auth_primary_unlocks_locked_page);
    RUN(test_secondary_account_blocked_when_primary_configured);
    RUN(test_unknown_path_gets_404);
    RUN(test_flash_upload_valid_application_image);
    RUN(test_flash_upload_suspends_the_call);
    RUN(test_flash_bad_headers_do_not_touch_staging);
    RUN(test_flash_write_window_closes_once);
    RUN(test_flash_refused_bootloader_image_is_rejected);
    RUN(test_flash_streams_after_header_check);
    RUN(test_flash_bad_image_reports_validator_text);
    RUN(test_flash_bootloader_part_message);
    RUN(test_flash_boundary_stops_at_space_and_caps_at_60);
    RUN(test_flash_too_big_sends_nothing);
    RUN(test_escape_html);
    RUN(test_responses_match_reference_strings);
    RUN(test_firmware_get_table_routing);
    RUN(test_firmware_post_table_routing);
    RUN(test_basic_auth_prefix_matches_reference);
    RUN(test_post_body_is_fed_bytewise);
    RUN(test_flash_upload_needs_the_login);
    RUN(test_stream_pulls_pieces_as_room_appears_then_closes);
    RUN(test_stream_finish_runs_when_connection_dies);
    RUN(test_stream_waits_while_the_send_buffer_is_full);
    RUN(test_conn_authorized_rules);
    RUN(test_unknown_path_is_404_even_when_accounts_exist);
    RUN(test_password_alone_counts_as_a_configured_account);
    RUN(test_secondary_only_unit_still_asks_for_the_login);
    RUN(test_failed_login_keeps_an_earlier_secondary_match);
    RUN(test_primary_login_overrides_a_secondary_match);
    RUN(test_unknown_method_gets_401_only_without_a_level);
    RUN(test_request_line_without_version_is_404_even_with_login);
    RUN(test_request_line_window_is_64_characters);
    RUN(test_question_mark_after_the_path_does_not_unlock_a_page);
    RUN(test_request_without_headers_is_served_when_no_account_exists);
    RUN(test_post_path_is_cut_at_the_query);
    RUN(test_post_request_line_without_version_is_404);
    RUN(test_post_without_login_is_dropped_at_the_end_of_the_headers);
    RUN(test_post_with_guest_login_passes_the_firmware_gate);
    RUN(test_post_without_any_header_line_is_dropped);
    RUN(test_header_line_of_256_bytes_is_dropped_and_255_is_kept);
    RUN(test_console_debug_logs);
    return test_report("http_server");
}
