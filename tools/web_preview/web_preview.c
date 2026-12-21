/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host preview of the web UI: serves the real page generators (web_pages.c, web_layout.c, the style sheets) on a local port,
 * with default settings in a fake snapshot. For looking at layout in a browser; nothing is stored and no POST is handled.
 *
 *   web_preview [--panel] [--mode N] [--audio-stream] [port]      then open http://localhost:8080/
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "web/html_sink.h"
#include "web/web_assets.h"
#include "web/web_pages.h"
#include "web/web_text.h"

enum { OUT_CAP = 512 * 1024 };

static struct web_snapshot *snap;
static struct web_text_params tparams;
static struct web_text text;

static const char *label_cb(void *ctx, enum settings_id id)
{
    (void)ctx;
    return web_text_label(id);
}

static bool option_cb(void *ctx, enum settings_id id, size_t i, char *v, size_t vc, char *c, size_t cc)
{
    return web_text_option((const struct web_text_params *)ctx, id, i, v, vc, c, cc);
}

static void asset(struct html_sink *out, const char *path, const char *head)
{
    const uint8_t *data = NULL;
    size_t len = 0;
    if (!web_assets_lookup(NULL, path, &data, &len)) {
        web_page_error(out, 404, "Not Found");
        return;
    }
    html_sink_put(out, head);
    html_sink_put_bytes(out, data, len);
}

static void route(struct html_sink *out, const char *path, const char *query)
{
    if (strcmp(path, "/") == 0 || strcmp(path, "/index.htm") == 0) web_page_frameset(out, snap);
    else if (strcmp(path, "/left.htm") == 0) web_page_menu(out, snap);
    else if (strcmp(path, "/banner.htm") == 0) web_page_banner(out, snap);
    else if (strcmp(path, "/main.css") == 0) web_page_main_css(out);
    else if (strcmp(path, "/contents.css") == 0) web_page_contents_css(out);
    else if (strcmp(path, "/utils.js") == 0) web_page_utils_js(out);
    else if (strcmp(path, "/openrrc.svg") == 0)
        asset(out, path, "HTTP/1.1 200 OK\r\nContent-Type: image/svg+xml\r\nContent-Encoding: gzip\r\n\r\n");
    else if (strcmp(path, "/info.htm") == 0) web_page_info(out, snap);
    else if (strcmp(path, "/status.htm") == 0) web_page_status(out, snap);
    else if (strcmp(path, "/twin-cat.htm") == 0) web_page_twin_cat(out, snap);
    else if (strcmp(path, "/wifiscan.htm") == 0) web_page_wifiscan(out, snap);
    else if (strcmp(path, "/profiles") == 0) web_page_profiles(out, snap, query);
    else if (strcmp(path, "/update.htm") == 0 || strcmp(path, "/boot.htm") == 0 || strcmp(path, "/importBin") == 0)
        web_page_maintenance(out);
    else if (strcmp(path, "/empty.htm") == 0) web_page_empty(out);
    else if (strcmp(path, "/helpsettings.htm") == 0) web_page_help_settings(out, snap, query);
    else if (strcmp(path, "/profilehlp.htm") == 0) web_page_help_profile(out, snap);
    else if (strcmp(path, "/settings.htm") == 0) {
        if (!web_page_settings(out, snap, &text, query)) web_page_error(out, 400, "Bad Request");
    } else if (strcmp(path, "/restart.htm") == 0) {
        if (query != NULL && strcmp(query, "now") == 0) web_page_message(out, "Preview: restart is not available.");
        else web_page_restart_prompt(out);
    }
    else web_page_error(out, 404, "Not Found");
}

int main(int argc, char **argv)
{
    bool panel = false;
    int port = 8080;
    unsigned mode = 1;
    bool audio = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--panel") == 0) panel = true;
        else if (strcmp(argv[i], "--audio-stream") == 0) audio = true;
        else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) mode = (unsigned)atoi(argv[++i]);
        else port = atoi(argv[i]);
    }
    snap = calloc(1, sizeof *snap);
    char *buf = malloc(OUT_CAP);
    if (snap == NULL || buf == NULL) return 1;
    struct settings_default_params p = {.unit = panel ? SETTINGS_UNIT_PANEL : SETTINGS_UNIT_RADIO, .program_mode = (uint8_t)mode, .hw_rev = 7};
    settings_set_defaults(&snap->settings, &p);
    snap->is_panel = panel;
    snap->hw_rev = 7;
    snap->auth = HTTP_AUTH_PRIMARY;
    snap->audio_off = audio ? 0 : WEB_AUDIO_OFF_NONE;
    web_snapshot_link_strings(snap);
    tparams.is_panel = panel;
    text.ctx = &tparams;
    text.label = label_cb;
    text.option = option_cb;

    int ls = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    if (bind(ls, (struct sockaddr *)&a, sizeof a) != 0 || listen(ls, 8) != 0) {
        perror("bind");
        return 1;
    }
    printf("OpenRRC web preview (%s unit, mode %u): http://localhost:%d/\n", panel ? "control" : "radio", mode, port);
    for (;;) {
        int c = accept(ls, NULL, NULL);
        if (c < 0) continue;
        char req[2048];
        ssize_t n = read(c, req, sizeof req - 1);
        if (n > 0) {
            req[n] = 0;
            char *sp = strchr(req, ' ');
            char *end = sp ? strchr(sp + 1, ' ') : NULL;
            if (end != NULL && strncmp(req, "GET ", 4) == 0) {
                *end = 0;
                char *q = strchr(sp + 1, '?');
                if (q != NULL) *q++ = 0;
                struct html_sink out;
                html_sink_init(&out, buf, OUT_CAP);
                route(&out, sp + 1, q != NULL ? q : "");
                size_t off = 0;
                while (off < out.len) {
                    ssize_t w = write(c, buf + off, out.len - off);
                    if (w <= 0) break;
                    off += (size_t)w;
                }
            }
        }
        close(c);
    }
}
