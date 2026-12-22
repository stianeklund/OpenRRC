/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Multipart receiver of the settings file upload (POST /importSettings, form field "SETTINGS",
 * after the optional OpenRRC checkbox "OPENRRC", which a browser sends only when it is ticked).
 * Same (line, byte) feeding contract as the other POST handlers of http_server.h: header lines go
 * to settings_import_line() until the state becomes SETTINGS_IMPORT_STATE_BYTES, which is HTTP_POST_BODY_STATE, then every byte goes
 * to settings_import_byte().
 *
 * Only the first SETTINGS_FILE_SIZE + OPENRRC_BACKUP_MAX bytes (a full backup) are kept in RAM; the rest is counted, which is all the
 * checks and messages need. */
#ifndef RRC_NET_SETTINGS_IMPORT_H
#define RRC_NET_SETTINGS_IMPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "settings/openrrc_backup.h"
#include "settings/settings_file.h"

enum {
    SETTINGS_IMPORT_BOUNDARY_MAX = 60,             /* longer boundaries are cut */
    SETTINGS_IMPORT_LIMIT = 0x80000                /* staging area size: more bytes abort the upload */
};

enum settings_import_state {
    SETTINGS_IMPORT_STATE_DONE = 0,        /* idle / finished (handler state 0) */
    SETTINGS_IMPORT_STATE_TYPE = 1,        /* waiting for Content-Type with boundary= */
    SETTINGS_IMPORT_STATE_BOUNDARY = 2,    /* waiting for the line with the boundary */
    SETTINGS_IMPORT_STATE_BYTES = 3,       /* file bytes, then the wait for the LF after the closing boundary */
    SETTINGS_IMPORT_STATE_DISPOSITION = 4, /* waiting for Content-Disposition of field SETTINGS */
    SETTINGS_IMPORT_STATE_BLANK = 5        /* waiting for the blank line before the data */
};

struct settings_import {
    int state;
    bool closing;                       /* closing boundary seen, waiting for the LF */
    bool complete;                      /* a whole file was received; read it with the accessors */
    bool aborted;                       /* more than SETTINGS_IMPORT_LIMIT bytes: no answer is sent */
    char boundary[SETTINGS_IMPORT_BOUNDARY_MAX + 1];
    uint8_t boundary_len;
    uint8_t window[SETTINGS_IMPORT_BOUNDARY_MAX];
    uint8_t window_len;
    uint32_t received;                  /* bytes consumed since the data started, boundary included */
    uint32_t file_length;               /* length of the file proper once `complete` */
    bool with_openrrc;                  /* the form has the OPENRRC checkbox ticked: also restore the OpenRRC part */
    uint8_t data[SETTINGS_FILE_SIZE + OPENRRC_BACKUP_MAX];
};

void settings_import_init(struct settings_import *u);

/* One header line (no terminator). Returns the new state. */
int settings_import_line(struct settings_import *u, const char *line);
/* One body byte. Returns the new state (SETTINGS_IMPORT_STATE_DONE when the upload ended, either
 * complete or aborted). */
int settings_import_byte(struct settings_import *u, uint8_t byte);

/* The received file, valid once `complete`. */
struct settings_file_input settings_import_file(const struct settings_import *u);

#endif
