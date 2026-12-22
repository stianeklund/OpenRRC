/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Multipart settings upload receiver. */
#include "web/settings_import.h"

#include <stdio.h>
#include <string.h>

#include "test.h"

static int feed_headers(struct settings_import *u, const char *boundary)
{
    char line[200];
    int st = settings_import_line(u, "POST /importSettings HTTP/1.1");
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_TYPE, st);
    st = settings_import_line(u, "Host: 10.0.0.2");
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_TYPE, st);
    snprintf(line, sizeof line, "Content-Type: multipart/form-data; boundary=%s", boundary);
    st = settings_import_line(u, line);
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_BOUNDARY, st);
    st = settings_import_line(u, "Content-Length: 99");
    snprintf(line, sizeof line, "--%s", boundary);
    st = settings_import_line(u, line);
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_DISPOSITION, st);
    st = settings_import_line(u, "Content-Disposition: form-data; name=\"OTHER\"");
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_DISPOSITION, st);
    st = settings_import_line(u, "Content-Disposition: form-data; name=\"SETTINGS\"; filename=\"x.bin\"");
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_BLANK, st);
    st = settings_import_line(u, "Content-Type: application/octet-stream");
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_BLANK, st);
    st = settings_import_line(u, "");
    return st;
}

static int feed_bytes(struct settings_import *u, const uint8_t *p, size_t n)
{
    int st = SETTINGS_IMPORT_STATE_BYTES;
    for (size_t i = 0; i < n; ++i) {
        st = settings_import_byte(u, p[i]);
    }
    return st;
}

static void test_receives_file(void)
{
    static struct settings_import u;
    settings_import_init(&u);
    const char *boundary = "----WebKitFormBoundaryAbC123";
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_BYTES, feed_headers(&u, boundary));

    uint8_t file[SETTINGS_FILE_SIZE];
    for (size_t i = 0; i < sizeof file; ++i) {
        file[i] = (uint8_t)(i * 7 + 1);
    }
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_BYTES, feed_bytes(&u, file, sizeof file));
    char tail[100];
    int n = snprintf(tail, sizeof tail, "\r\n--%s--\r\n", boundary);
    /* up to and including the boundary text: the length is fixed, the rest is skipped to the LF */
    size_t until_boundary = (size_t)(4 + strlen(boundary));
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_BYTES, feed_bytes(&u, (const uint8_t *)tail, until_boundary));
    CHECK(!u.complete);
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_BYTES, feed_bytes(&u, (const uint8_t *)tail + until_boundary, 2));
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_DONE,
                 feed_bytes(&u, (const uint8_t *)tail + until_boundary + 2, (size_t)n - until_boundary - 2));
    CHECK(u.complete);
    CHECK(!u.aborted);
    struct settings_file_input in = settings_import_file(&u);
    CHECK_EQ_INT(SETTINGS_FILE_SIZE, in.received);
    CHECK_EQ_INT(SETTINGS_FILE_SIZE, in.stored);
    CHECK(memcmp(in.data, file, sizeof file) == 0);
}

static void test_large_file_is_counted_not_stored(void)
{
    static struct settings_import u;
    settings_import_init(&u);
    feed_headers(&u, "bnd");
    for (uint32_t i = 0; i < 5000; ++i) {
        settings_import_byte(&u, (uint8_t)i);
    }
    const uint8_t tail[] = "\r\n--bnd--\r\n";
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_DONE, feed_bytes(&u, tail, sizeof tail - 1));
    CHECK(u.complete);
    struct settings_file_input in = settings_import_file(&u);
    CHECK_EQ_INT(5000, in.received);
    CHECK_EQ_INT(SETTINGS_FILE_SIZE + OPENRRC_BACKUP_MAX, in.stored);
}

static void test_limit_aborts_without_answer(void)
{
    static struct settings_import u;
    settings_import_init(&u);
    feed_headers(&u, "bnd");
    int st = SETTINGS_IMPORT_STATE_BYTES;
    uint32_t sent = 0;
    while (st == SETTINGS_IMPORT_STATE_BYTES && sent < SETTINGS_IMPORT_LIMIT + 10) {
        st = settings_import_byte(&u, 0x55);
        ++sent;
    }
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_DONE, st);
    CHECK(u.aborted);
    CHECK(!u.complete);
    CHECK_EQ_INT(SETTINGS_IMPORT_LIMIT + 1, sent);
}

static void test_boundary_rules(void)
{
    static struct settings_import u;
    /* the boundary ends at the first character that is not graphic: a trailing parameter is not part of it */
    settings_import_init(&u);
    settings_import_line(&u, "POST /importSettings HTTP/1.1");
    settings_import_line(&u, "Content-Type: multipart/form-data; boundary=abc def");
    CHECK_EQ_STR("abc", u.boundary);
    CHECK_EQ_INT(3, u.boundary_len);

    /* quotes are kept, so a quoted boundary never matches the data */
    settings_import_init(&u);
    settings_import_line(&u, "POST /importSettings HTTP/1.1");
    settings_import_line(&u, "Content-Type: multipart/form-data; boundary=\"q\"");
    CHECK_EQ_STR("\"q\"", u.boundary);

    /* at most 60 characters */
    char longb[100];
    memset(longb, 'b', 70);
    longb[70] = '\0';
    settings_import_init(&u);
    settings_import_line(&u, "POST /importSettings HTTP/1.1");
    char line[200];
    snprintf(line, sizeof line, "Content-Type: multipart/form-data; boundary=%s", longb);
    settings_import_line(&u, line);
    CHECK_EQ_INT(60, u.boundary_len);
    CHECK_EQ_INT(60, strlen(u.boundary));

    /* a Content-Type line without boundary changes nothing; an empty boundary is not accepted */
    settings_import_init(&u);
    settings_import_line(&u, "POST /importSettings HTTP/1.1");
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_TYPE, settings_import_line(&u, "Content-Type: text/plain"));
    CHECK_EQ_INT(SETTINGS_IMPORT_STATE_TYPE, settings_import_line(&u, "Content-Type: x; boundary= y"));
}

static void test_short_upload_does_not_wrap(void)
{
    /* the data ends before the 4 + boundary bytes could have been counted: length 0, not a huge value */
    static struct settings_import u;
    settings_import_init(&u);
    feed_headers(&u, "bnd");
    const uint8_t only[] = "bnd\r\n";
    feed_bytes(&u, only, sizeof only - 1);
    CHECK(u.complete);
    struct settings_file_input in = settings_import_file(&u);
    CHECK_EQ_INT(0, in.received);
}

int main(void)
{
    RUN(test_receives_file);
    RUN(test_large_file_is_counted_not_stored);
    RUN(test_limit_aborts_without_answer);
    RUN(test_boundary_rules);
    RUN(test_short_upload_does_not_wrap);
    return test_report("settings_import");
}
