/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef RRC_UTIL_TEXT_FIND_H
#define RRC_UTIL_TEXT_FIND_H

/* strstr(): the first occurrence of `needle` in `haystack`, or NULL; an empty needle matches at the start.
 * A plain byte-by-byte search. The texts searched are header lines and short replies, so it is fast enough, and it
 * keeps newlib's strstr out of the image: that one takes about 1.6 KiB of flash and, for a needle of 32 bytes or more
 * (a browser's multipart boundary), a 1 KiB stack frame. Like strstr, it returns a non-const pointer into `haystack`. */
char *text_find(const char *haystack, const char *needle);

#endif
