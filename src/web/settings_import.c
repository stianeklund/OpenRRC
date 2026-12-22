/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "web/settings_import.h"

#include <string.h>

#include "util/text_find.h"

/* Boundary characters: letters, digits and punctuation, so a
 * quoted boundary keeps its quotes and a space, CR or any control character ends it. */
static bool is_boundary_char(unsigned char c)
{
    return c > 0x20 && c < 0x7f;
}

void settings_import_init(struct settings_import *u)
{
    memset(u, 0, sizeof *u);
    u->state = SETTINGS_IMPORT_STATE_DONE;
}

static void capture_boundary(struct settings_import *u, const char *value)
{
    size_t n = 0;
    while (n < SETTINGS_IMPORT_BOUNDARY_MAX && is_boundary_char((unsigned char)value[n])) {
        u->boundary[n] = value[n];
        ++n;
    }
    u->boundary[n] = '\0';
    u->boundary_len = (uint8_t)n;
}

int settings_import_line(struct settings_import *u, const char *line)
{
    switch (u->state) {
    case SETTINGS_IMPORT_STATE_DONE:
        settings_import_init(u);
        u->state = SETTINGS_IMPORT_STATE_TYPE;
        break;
    case SETTINGS_IMPORT_STATE_TYPE: {
        const char *p = text_find(line, "boundary=");
        if (text_find(line, "Content-Type:") != NULL && p != NULL) {
            capture_boundary(u, p + 9);
            /* Deviation: an empty boundary would end the file at its first byte; wait for another line. */
            if (u->boundary_len > 0) {
                u->state = SETTINGS_IMPORT_STATE_BOUNDARY;
            }
        }
        break;
    }
    case SETTINGS_IMPORT_STATE_BOUNDARY:
        if (text_find(line, u->boundary) != NULL) {
            u->state = SETTINGS_IMPORT_STATE_DISPOSITION;
        }
        break;
    case SETTINGS_IMPORT_STATE_DISPOSITION:
        if (text_find(line, "Content-Disposition: form-data; name=\"SETTINGS\"") != NULL) {
            u->state = SETTINGS_IMPORT_STATE_BLANK;
        } else if (text_find(line, "Content-Disposition: form-data; name=\"OPENRRC\"") != NULL) {
            u->with_openrrc = true;
        }
        break;
    case SETTINGS_IMPORT_STATE_BLANK:
        if (line[0] == '\0' || line[0] == '\r' || line[0] == '\n') {
            u->received = 0;
            u->window_len = 0;
            u->closing = false;
            u->state = SETTINGS_IMPORT_STATE_BYTES;
        }
        break;
    default:
        break;
    }
    return u->state;
}

int settings_import_byte(struct settings_import *u, uint8_t byte)
{
    if (u->state != SETTINGS_IMPORT_STATE_BYTES) {
        return u->state;
    }
    if (u->closing) {
        /* Everything up to the LF that ends the closing boundary line is discarded. */
        if (byte == '\n') {
            u->complete = true;
            u->state = SETTINGS_IMPORT_STATE_DONE;
        }
        return u->state;
    }
    if (u->received >= SETTINGS_IMPORT_LIMIT) {
        u->aborted = true;
        u->state = SETTINGS_IMPORT_STATE_DONE;
        return u->state;
    }
    if (u->received < sizeof u->data) {
        u->data[u->received] = byte;
    }
    u->received++;

    /* Sliding window over the last boundary_len bytes. */
    if (u->window_len < u->boundary_len) {
        u->window[u->window_len++] = byte;
    } else {
        memmove(u->window, u->window + 1, (size_t)u->boundary_len - 1u);
        u->window[u->boundary_len - 1u] = byte;
    }
    if (u->window_len == u->boundary_len && memcmp(u->window, u->boundary, u->boundary_len) == 0) {
        /* The file ends before "CR LF - - boundary": 4 bytes plus the boundary are not part of it.
         * A shorter upload counts as empty, so the subtraction cannot wrap. */
        uint32_t trailer = (uint32_t)u->boundary_len + 4u;
        u->file_length = u->received > trailer ? u->received - trailer : 0;
        u->closing = true;
    }
    return u->state;
}

struct settings_file_input settings_import_file(const struct settings_import *u)
{
    struct settings_file_input in;
    in.data = u->data;
    in.received = u->file_length;
    in.stored = u->file_length < sizeof u->data ? u->file_length : sizeof u->data;
    return in;
}
