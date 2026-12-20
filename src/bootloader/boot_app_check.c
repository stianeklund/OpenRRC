/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "boot_app_check.h"

static const uint32_t ARM_B_AL_MASK = 0xff000000u;
static const uint32_t ARM_B_AL = 0xea000000u;       /* cond AL, branch without link */
static const uint32_t ARM_B_IMM24 = 0x00ffffffu;
static const uint32_t ARM_B_IMM24_SIGN = 0x00800000u;
static const uint32_t ARM_PIPELINE_OFFSET = 8;

uint32_t boot_arm_branch_target(uint32_t addr, uint32_t insn)
{
    if ((insn & ARM_B_AL_MASK) != ARM_B_AL)
        return 0;
    uint32_t imm = insn & ARM_B_IMM24;
    if (imm & ARM_B_IMM24_SIGN)
        imm |= ARM_B_AL_MASK;     /* sign-extend to 32 bits; the sum below wraps modulo 2^32 like the CPU does */
    return addr + ARM_PIPELINE_OFFSET + (imm << 2);
}

bool boot_app_check(const uint32_t head[BOOT_APP_HEAD_WORDS])
{
    uint32_t target = boot_arm_branch_target(BOOT_APP_BASE, head[0]);
    if (target < BOOT_APP_BASE || target >= BOOT_APP_FLASH_END)
        return false;
    return head[BOOT_APP_MAGIC_INDEX] == BOOT_APP_MAGIC;
}
