/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Application presence check of the replacement bootloader. */
#ifndef RRC_BOOTLOADER_BOOT_APP_CHECK_H
#define RRC_BOOTLOADER_BOOT_APP_CHECK_H

#include <stdbool.h>
#include <stdint.h>

enum {
    BOOT_APP_BASE = 0x3000,          /* application link base and entry */
    BOOT_APP_FLASH_END = 0x7e000,    /* end of user flash of the 512 KiB part; the boot ROM sits above */
    BOOT_APP_HEAD_WORDS = 9,         /* words 0x3000..0x3023: vectors and the magic */
    BOOT_APP_MAGIC_INDEX = 8,        /* word at 0x3020 */
};

#define BOOT_APP_MAGIC UINT32_C(0x12345678)

/* Target of an ARM `b` with condition AL located at `addr`; 0 when `insn` is not such a branch. */
uint32_t boot_arm_branch_target(uint32_t addr, uint32_t insn);

/* `head` holds the words at 0x3000..0x3023. True when word 0 branches into [BOOT_APP_BASE, BOOT_APP_FLASH_END)
 * and word 8 is BOOT_APP_MAGIC. */
bool boot_app_check(const uint32_t head[BOOT_APP_HEAD_WORDS]);

#endif
