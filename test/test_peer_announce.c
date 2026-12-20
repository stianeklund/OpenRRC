/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Peer announcement. */
#include "radio/peer_announce.h"

#include "test.h"

static struct peer_announce_input input(uint8_t program_mode, bool nano, uint8_t peer_mode)
{
    struct peer_announce_input in = {false, program_mode, 9600, nano, peer_mode};
    return in;
}

static void test_control_panel_does_nothing(void)
{
    struct peer_announce_input in = input(10, true, 4);
    in.control_panel = true;
    struct peer_announce_result r = peer_announce(&in);
    CHECK(!r.peer_flag);
    CHECK_EQ_INT(PEER_MODE_UNKNOWN, r.peer_mode);
    CHECK(!r.store_com2_mode && !r.apply_com2_mode && r.log_label == NULL);
    CHECK(!peer_fallback_active(&r));
}

static void test_mode_10_and_14_plain_rrc_peer(void)
{
    static const uint8_t modes[] = {10, 14};
    for (unsigned i = 0; i < 2; ++i) {
        struct peer_announce_input in = input(modes[i], false, 10); /* an RRC announcing Program mode 10 */
        struct peer_announce_result r = peer_announce(&in);
        CHECK(!r.peer_flag);
        CHECK_EQ_INT(10, r.peer_mode);
        CHECK(r.store_com2_mode && r.apply_com2_mode);
        CHECK_EQ_INT(9, r.com2_mode);
        CHECK_EQ_STR("RRC", r.log_label);
        CHECK(!peer_fallback_active(&r));
    }
}

static void test_peer_announcing_mode_4(void)
{
    struct peer_announce_input in = input(10, false, 4);
    struct peer_announce_result r = peer_announce(&in);
    CHECK(!r.peer_flag);
    CHECK_EQ_INT(4, r.peer_mode);
    CHECK_EQ_INT(4, r.com2_mode);
    CHECK(r.apply_com2_mode);
    CHECK_EQ_STR("RRC", r.log_label);
    CHECK(peer_fallback_active(&r));
}

static void test_nano_peer(void)
{
    struct peer_announce_input in = input(14, true, PEER_MODE_UNKNOWN);
    struct peer_announce_result r = peer_announce(&in);
    CHECK(r.peer_flag);
    CHECK_EQ_INT(PEER_MODE_UNKNOWN, r.peer_mode);
    CHECK_EQ_INT(4, r.com2_mode);
    CHECK_EQ_STR("PC", r.log_label);
    CHECK(peer_fallback_active(&r));

    in = input(10, true, 10); /* nano with a mode: flag and mode are both kept */
    r = peer_announce(&in);
    CHECK(r.peer_flag);
    CHECK_EQ_INT(10, r.peer_mode);
}

static void test_invite_start_resets(void)
{
    struct peer_announce_input in = input(10, false, PEER_MODE_UNKNOWN);
    struct peer_announce_result r = peer_announce(&in);
    CHECK(!peer_fallback_active(&r));
    CHECK_EQ_INT(9, r.com2_mode); /* unknown peer: COM2 bridge function, as for any non-mode-4 peer */
}

static void test_ic7100_head_link(void)
{
    struct peer_announce_input in = input(2, true, PEER_MODE_UNKNOWN);
    in.com0_baud = 38400;
    struct peer_announce_result r = peer_announce(&in);
    CHECK(r.peer_flag);
    CHECK(r.store_com2_mode && !r.apply_com2_mode);
    CHECK_EQ_INT(2, r.com2_mode);
    CHECK(r.log_label == NULL);
    CHECK_EQ_INT(PEER_MODE_UNKNOWN, r.peer_mode);

    in.com0_baud = 19200; /* wrong baud rate: nothing */
    r = peer_announce(&in);
    CHECK(!r.peer_flag && !r.store_com2_mode);

    in = input(2, false, 4); /* a non-nano peer does not enter the head-link branch, and mode 2 is not 10/14 */
    r = peer_announce(&in);
    CHECK(!r.peer_flag && !r.store_com2_mode && r.log_label == NULL);
}

static void test_other_modes_ignore_the_peer(void)
{
    for (unsigned mode = 0; mode < 20; ++mode) {
        if (mode == 10 || mode == 14 || mode == 2)
            continue;
        struct peer_announce_input in = input((uint8_t)mode, true, 4);
        struct peer_announce_result r = peer_announce(&in);
        CHECK(!r.peer_flag && !r.store_com2_mode && r.log_label == NULL);
        CHECK(!peer_fallback_active(&r));
    }
    struct peer_announce_input in = input(7, true, 4);
    CHECK_EQ_INT(PEER_MODE_UNKNOWN, peer_announce(&in).peer_mode);
}

int main(void)
{
    RUN(test_control_panel_does_nothing);
    RUN(test_mode_10_and_14_plain_rrc_peer);
    RUN(test_peer_announcing_mode_4);
    RUN(test_nano_peer);
    RUN(test_invite_start_resets);
    RUN(test_ic7100_head_link);
    RUN(test_other_modes_ignore_the_peer);
    return test_report("peer_announce");
}
