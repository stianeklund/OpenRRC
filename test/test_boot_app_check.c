/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Application check of the replacement bootloader. The headers are synthetic: a reset branch, the usual
 * "ldr pc, [pc, #24]" vector words and the magic. */
#include "test.h"
#include "bootloader/boot_app_check.h"

static const uint32_t ARM_LDR_PC_PC_24 = 0xe59ff018u;   /* ldr pc, [pc, #24] */
static const uint32_t ARM_NOP = 0xe1a00000u;            /* mov r0, r0 */

/* ARM "b <to>" placed at <from> (condition AL, no link). */
static uint32_t arm_b(uint32_t from, uint32_t to)
{
    return 0xea000000u | (((to - from - 8u) >> 2) & 0x00ffffffu);
}

/* An application header whose reset vector is `word0`. */
static void make_head(uint32_t head[BOOT_APP_HEAD_WORDS], uint32_t word0)
{
    head[0] = word0;
    for (unsigned i = 1; i < BOOT_APP_MAGIC_INDEX; ++i)
        head[i] = i == 5 ? ARM_NOP : ARM_LDR_PC_PC_24;   /* word 5: the reserved vector slot */
    head[BOOT_APP_MAGIC_INDEX] = BOOT_APP_MAGIC;
}

static void branch_targets(void)
{
    CHECK_EQ_INT(0x40000, boot_arm_branch_target(0x3000, 0xea00f3feu));   /* forward */
    CHECK_EQ_INT(0x3000, boot_arm_branch_target(0x3000, 0xeafffffeu));    /* b . */
    CHECK_EQ_INT(0x2000, boot_arm_branch_target(0x3000, 0xeafffbfeu));    /* backward */
    CHECK_EQ_INT(0x3004, boot_arm_branch_target(0x4, 0xea000bfeu));       /* bootloader slot 0x04 -> 0x3004 */
    CHECK_EQ_INT(0x40000, boot_arm_branch_target(0x3000, arm_b(0x3000, 0x40000)));
    CHECK_EQ_INT(0, boot_arm_branch_target(0x3000, 0xeb00f3feu));         /* bl */
    CHECK_EQ_INT(0, boot_arm_branch_target(0x3000, 0x0a00f3feu));         /* beq */
    CHECK_EQ_INT(0, boot_arm_branch_target(0x3000, ARM_LDR_PC_PC_24));    /* ldr pc */
}

static void accepts_branches_into_user_flash(void)
{
    uint32_t head[BOOT_APP_HEAD_WORDS];
    make_head(head, arm_b(0x3000, 0x40000));
    CHECK(boot_app_check(head));
    make_head(head, arm_b(0x3000, 0x3040));          /* just past the header */
    CHECK(boot_app_check(head));
}

static void rejects_erased_and_wrong_entries(void)
{
    uint32_t head[BOOT_APP_HEAD_WORDS];
    for (unsigned i = 0; i < BOOT_APP_HEAD_WORDS; ++i)
        head[i] = 0xffffffffu;
    CHECK(!boot_app_check(head));                    /* erased flash */

    make_head(head, 0xeb00f3feu);                    /* bl instead of b */
    CHECK(!boot_app_check(head));
    make_head(head, 0x0a00f3feu);                    /* conditional branch */
    CHECK(!boot_app_check(head));
    make_head(head, ARM_LDR_PC_PC_24);               /* not a branch */
    CHECK(!boot_app_check(head));
    make_head(head, arm_b(0x3000, 0x2000));          /* into the bootloader */
    CHECK(!boot_app_check(head));
    make_head(head, arm_b(0x3000, 0x6eff8));         /* inside user flash */
    CHECK(boot_app_check(head));
    make_head(head, arm_b(0x3000, 0x7e000));         /* first address past user flash */
    CHECK_EQ_INT(0x7e000, boot_arm_branch_target(0x3000, head[0]));
    CHECK(!boot_app_check(head));
    make_head(head, arm_b(0x3000, 0x7dffc));         /* last word of user flash */
    CHECK(boot_app_check(head));
    make_head(head, 0xeafffffeu);                    /* b . at 0x3000 is a valid (if useless) entry */
    CHECK(boot_app_check(head));
}

static void rejects_missing_magic(void)
{
    uint32_t head[BOOT_APP_HEAD_WORDS];
    make_head(head, arm_b(0x3000, 0x40000));
    head[BOOT_APP_MAGIC_INDEX] = BOOT_APP_MAGIC + 1u;
    CHECK(!boot_app_check(head));
    head[BOOT_APP_MAGIC_INDEX] = 0xffffffffu;
    CHECK(!boot_app_check(head));
}

int main(void)
{
    RUN(branch_targets);
    RUN(accepts_branches_into_user_flash);
    RUN(rejects_erased_and_wrong_entries);
    RUN(rejects_missing_magic);
    return test_report("boot_app_check");
}
