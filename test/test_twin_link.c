/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The twin link simulator (tools/twin_sim) with two scripted TS-590 devices: checks that the link brings the call up and
 * runs both init sequences, that mode 18 ignores the option byte, and that the pass-through groups of program mode 20 change
 * what reaches the controller end to end. */
#include <string.h>

#include "../tools/twin_sim/twin_link.h"
#include "test.h"

/* A scripted device: answers a few queries; everything written to it is kept. */
struct dev {
    char out[65536];          /* bytes the unit wrote to the device */
    size_t out_len;
    char pending[512];        /* answers to send on the next step */
    size_t pending_len;
    char tok[64];
    size_t tok_len;
    const char *sm;           /* answer to SM0; (radio side) */
};

struct bench {
    struct twin_link link;
    struct dev dev[TWIN_SIDES];
};

static void answer(struct dev *d, const char *s)
{
    const size_t n = strlen(s);
    if (d->pending_len + n < sizeof d->pending) {
        memcpy(d->pending + d->pending_len, s, n);
        d->pending_len += n;
    }
}

/* "IF" + 35 characters + ";" (38 bytes): long enough for the translator's IF branch. */
static const char k_if[] = "IF00014074000000000000000000000000000;";

static void on_frame(struct dev *d, enum twin_side side, const char *f)
{
    if (strcmp(f, "PS;") == 0 || strcmp(f, "PS1;") == 0)
        answer(d, "PS1;");
    else if (strcmp(f, "ID;") == 0)
        answer(d, "ID023;");
    else if (side == TWIN_SERVER && strcmp(f, "SM0;") == 0)
        answer(d, d->sm);
    else if (side == TWIN_SERVER && strcmp(f, "IF;") == 0)
        answer(d, k_if);
    else if (side == TWIN_SERVER && strcmp(f, "FV;") == 0)
        answer(d, "FV1.04;");
}

static void dev_write(void *ctx, enum twin_side side, const uint8_t *data, size_t len)
{
    struct bench *b = ctx;
    struct dev *d = &b->dev[side];
    for (size_t i = 0; i < len; ++i) {
        if (d->out_len + 1 < sizeof d->out)
            d->out[d->out_len++] = (char)data[i];
        if (d->tok_len + 1 < sizeof d->tok)
            d->tok[d->tok_len++] = (char)data[i];
        if (data[i] == ';') {
            d->tok[d->tok_len] = 0;
            on_frame(d, side, d->tok);
            d->tok_len = 0;
        }
    }
    d->out[d->out_len] = 0;
}

static void setup_mode(struct bench *b, uint8_t mode, uint8_t server_pass, uint8_t client_pass)
{
    memset(b, 0, sizeof *b);
    b->dev[TWIN_SERVER].sm = "SM00012;";
    const struct twin_link_config cfg = {.mode = mode, .pass = {server_pass, client_pass}, .com0_baud = 57600};
    const struct twin_link_hooks hooks = {.ctx = b, .dev_write = dev_write};
    twin_link_init(&b->link, &cfg, &hooks);
}

static void setup(struct bench *b, uint8_t server_pass, uint8_t client_pass)
{
    setup_mode(b, MODES_D_TS590, server_pass, client_pass);
}

/* Program mode 20 with the mode 18 filter and these pass-through groups on each end. */
enum { F = MODES_D_CTRL_FILTER };

static void setup_filter(struct bench *b, uint8_t server_groups, uint8_t client_groups)
{
    setup_mode(b, MODES_D_CTRL, (uint8_t)(F | server_groups), (uint8_t)(F | client_groups));
}

static void run(struct bench *b, unsigned ms)
{
    while (ms--) {
        for (unsigned i = 0; i < TWIN_SIDES; ++i) {
            struct dev *d = &b->dev[i];
            if (d->pending_len) {
                const size_t n = d->pending_len;
                d->pending_len = 0;
                (void)twin_link_dev_input(&b->link, (enum twin_side)i, (const uint8_t *)d->pending, n);
            }
        }
        twin_link_advance(&b->link, 1);
    }
}

static void from_controller(struct bench *b, const char *s)
{
    (void)twin_link_dev_input(&b->link, TWIN_CLIENT, (const uint8_t *)s, strlen(s));
}

static uint32_t count(const struct bench *b, enum twin_side side, enum twin_tap t, const char *prefix)
{
    return b->link.stats.count[side][t][twin_stats_prefix((const uint8_t *)prefix, strlen(prefix))];
}

static void clear(struct bench *b)
{
    memset(&b->link.stats, 0, sizeof b->link.stats);
    for (unsigned i = 0; i < TWIN_SIDES; ++i) {
        b->dev[i].out_len = 0;
        b->dev[i].out[0] = 0;
    }
}

static struct bench bench;

static void call_up_and_both_inits_run(void)
{
    setup(&bench, 0, 0);
    run(&bench, 30000);
    CHECK_EQ_INT(2, bench.link.call_state);
    CHECK(strstr(bench.dev[TWIN_CLIENT].out, "AI2;AI2;AI2;") != NULL);   /* master init done on the controller */
    CHECK(strstr(bench.dev[TWIN_SERVER].out, "AI0;AI0;AI0;") != NULL);   /* slave init on the radio */
    CHECK(bench.link.end[TWIN_SERVER].md.remote_init_done);
    CHECK(count(&bench, TWIN_SERVER, TWIN_TAP_DEV_OUT, "SM") > 0);      /* the radio unit polls the S-meter */
}

static void twin_filter_turns_smeter_into_rf_gain(uint8_t pass)
{
    setup(&bench, pass, pass);   /* mode 18 ignores the option byte */
    run(&bench, 30000);
    clear(&bench);
    run(&bench, 5000);
    const uint32_t read = count(&bench, TWIN_SERVER, TWIN_TAP_DEV_IN, "SM");
    CHECK(read > 1);
    CHECK_EQ_INT(0, count(&bench, TWIN_SERVER, TWIN_TAP_NET_OUT, "SM"));   /* an unchanged reading is not sent again */
    bench.dev[TWIN_SERVER].sm = "SM00020;";
    run(&bench, 2000);
    CHECK_EQ_INT(1, count(&bench, TWIN_SERVER, TWIN_TAP_NET_OUT, "SM"));   /* the new value goes out once */
    CHECK_EQ_INT(0, count(&bench, TWIN_CLIENT, TWIN_TAP_DEV_OUT, "SM"));
    CHECK(strstr(bench.dev[TWIN_CLIENT].out, "RG095;") != NULL);         /* 255 - 8 x 20, as RF gain */
}

static void smeter_pass_reaches_controller(void)
{
    setup_filter(&bench, MODES_D_TS590_PASS_SMETER, MODES_D_TS590_PASS_SMETER);
    run(&bench, 30000);
    clear(&bench);
    run(&bench, 5000);
    const uint32_t read = count(&bench, TWIN_SERVER, TWIN_TAP_DEV_IN, "SM");
    CHECK(read > 0);
    CHECK_EQ_INT(read, count(&bench, TWIN_SERVER, TWIN_TAP_NET_OUT, "SM"));   /* no de-duplication */
    CHECK_EQ_INT(read, count(&bench, TWIN_CLIENT, TWIN_TAP_DEV_OUT, "SM"));
    CHECK(strstr(bench.dev[TWIN_CLIENT].out, "SM00012;") != NULL);
    CHECK(strstr(bench.dev[TWIN_CLIENT].out, "RG159;") == NULL);
}

static void smeter_pass_on_server_only_is_filtered_again_by_client(void)
{
    setup_filter(&bench, MODES_D_TS590_PASS_SMETER, 0);
    run(&bench, 30000);
    clear(&bench);
    run(&bench, 5000);
    CHECK(count(&bench, TWIN_SERVER, TWIN_TAP_NET_OUT, "SM") > 0);
    CHECK_EQ_INT(0, count(&bench, TWIN_CLIENT, TWIN_TAP_DEV_OUT, "SM"));
}

static void status_pass_answers_if_query(void)
{
    setup(&bench, 0, 0);
    run(&bench, 30000);
    clear(&bench);
    from_controller(&bench, "IF;");
    run(&bench, 200);
    CHECK_EQ_INT(1, count(&bench, TWIN_SERVER, TWIN_TAP_DEV_OUT, "IF"));   /* the query reaches the radio */
    CHECK_EQ_INT(1, count(&bench, TWIN_SERVER, TWIN_TAP_DEV_IN, "IF"));
    CHECK_EQ_INT(0, count(&bench, TWIN_CLIENT, TWIN_TAP_DEV_OUT, "IF"));   /* the reply is dropped */

    setup_filter(&bench, MODES_D_TS590_PASS_STATUS, MODES_D_TS590_PASS_STATUS);
    run(&bench, 30000);
    clear(&bench);
    from_controller(&bench, "IF;");
    run(&bench, 200);
    CHECK_EQ_INT(1, count(&bench, TWIN_CLIENT, TWIN_TAP_DEV_OUT, "IF"));
    CHECK(strstr(bench.dev[TWIN_CLIENT].out, k_if) != NULL);
}

static void readonly_pass_answers_fv_query(void)
{
    setup(&bench, 0, 0);
    run(&bench, 30000);
    clear(&bench);
    from_controller(&bench, "FV;");
    run(&bench, 200);
    CHECK_EQ_INT(0, count(&bench, TWIN_SERVER, TWIN_TAP_DEV_OUT, "FV"));   /* the query is dropped at the client */

    setup_filter(&bench, MODES_D_TS590_PASS_READONLY, MODES_D_TS590_PASS_READONLY);
    run(&bench, 30000);
    clear(&bench);
    from_controller(&bench, "FV;");
    run(&bench, 200);
    CHECK_EQ_INT(1, count(&bench, TWIN_SERVER, TWIN_TAP_DEV_OUT, "FV"));
    CHECK(strstr(bench.dev[TWIN_CLIENT].out, "FV1.04;") != NULL);
}

static void pass_changes_live(void)
{
    setup_filter(&bench, 0, 0);
    run(&bench, 30000);
    twin_link_set_pass(&bench.link, TWIN_SERVER, 0xff);
    twin_link_set_pass(&bench.link, TWIN_CLIENT, F | MODES_D_TS590_PASS_SMETER);
    CHECK_EQ_INT(MODES_D_TS590_OPTION_MASK, twin_link_pass(&bench.link, TWIN_SERVER));
    clear(&bench);
    run(&bench, 5000);
    CHECK(count(&bench, TWIN_CLIENT, TWIN_TAP_DEV_OUT, "SM") > 0);
}

static void hangup_and_recall(void)
{
    setup(&bench, 0, 0);
    run(&bench, 30000);
    twin_link_hangup(&bench.link);
    CHECK_EQ_INT(0, bench.link.call_state);
    run(&bench, 10000);
    CHECK_EQ_INT(2, bench.link.call_state);
    CHECK_EQ_INT(2, bench.link.calls);
}

/* A controller that never answers PS; (it listens on another port): the call only starts on a connection request. */
static void wake_starts_call_with_silent_controller(void)
{
    setup(&bench, 0, 0);
    bench.link.hooks.dev_write = NULL;   /* nothing answers */
    run(&bench, 10000);
    CHECK_EQ_INT(0, bench.link.call_state);
    twin_link_wake(&bench.link);
    run(&bench, 200);
    CHECK_EQ_INT(2, bench.link.call_state);
}

/* Program mode 20 with a silent controller: manual connect stays up past the 500 ms hold and disconnects on the next wake. */
static void ctrl_wake_stays_up_with_silent_controller(void)
{
    setup_mode(&bench, MODES_D_CTRL, 0, 0);
    bench.link.hooks.dev_write = NULL;   /* nothing answers on COM0 */
    run(&bench, 10000);
    CHECK_EQ_INT(0, bench.link.call_state);
    twin_link_wake(&bench.link);
    run(&bench, 2000);                   /* past the 500 ms hold */
    CHECK_EQ_INT(2, bench.link.call_state);
    CHECK_EQ_INT(0, bench.link.hangups);
    twin_link_wake(&bench.link);         /* manual disconnect */
    run(&bench, 500);
    CHECK_EQ_INT(0, bench.link.call_state);
    CHECK_EQ_INT(1, bench.link.hangups);
}

/* Filtered mode 20 with STATUS: a bare PS; query from the controller gets an immediate PS1; reply. */
static void status_pass_answers_ps_query_immediately(void)
{
    setup_filter(&bench, MODES_D_TS590_PASS_STATUS, MODES_D_TS590_PASS_STATUS);
    run(&bench, 10000);
    CHECK_EQ_INT(2, bench.link.call_state);
    bench.link.end[TWIN_SERVER].md.ps_hold_ms = 9000;
    bench.link.end[TWIN_CLIENT].md.ps_hold_ms = 9000;
    clear(&bench);
    from_controller(&bench, "PS;");
    run(&bench, 200);
    CHECK(strstr(bench.dev[TWIN_CLIENT].out, "PS1;") != NULL);
}

/* Program mode 20 end to end: no twin init on either device, and the radio's replies reach the controller unchanged. */
static void ctrl_mode_passes_radio_replies_to_the_controller(void)
{
    setup_mode(&bench, MODES_D_CTRL, 0, 0);
    run(&bench, 10000);
    CHECK_EQ_INT(2, bench.link.call_state);
    CHECK(strstr(bench.dev[TWIN_CLIENT].out, "AI0;") == NULL);
    CHECK(strstr(bench.dev[TWIN_CLIENT].out, "ID;") == NULL);
    CHECK(strstr(bench.dev[TWIN_SERVER].out, "AI0;") == NULL);
    CHECK(strstr(bench.dev[TWIN_CLIENT].out, "SM00012;") != NULL);   /* polled by the radio unit, unchanged */
    CHECK(strstr(bench.dev[TWIN_CLIENT].out, "RG") == NULL);         /* no S-meter as RF gain */
    CHECK(strstr(bench.dev[TWIN_CLIENT].out, "PS1;") != NULL);       /* the radio's power state */
    clear(&bench);
    from_controller(&bench, "IF;");
    run(&bench, 200);
    CHECK(strstr(bench.dev[TWIN_CLIENT].out, k_if) != NULL);
}

static void stats_split_frames(void)
{
    struct twin_stats s;
    memset(&s, 0, sizeof s);
    twin_stats_add(&s, TWIN_CLIENT, TWIN_TAP_DEV_OUT, (const uint8_t *)"AI2;AI2;?;INIT DONE", 19);
    CHECK_EQ_INT(2, s.count[TWIN_CLIENT][TWIN_TAP_DEV_OUT][twin_stats_prefix((const uint8_t *)"AI", 2)]);
    CHECK_EQ_INT(1, s.count[TWIN_CLIENT][TWIN_TAP_DEV_OUT][TWIN_PREFIX_ERROR]);
    CHECK_EQ_INT(1, s.count[TWIN_CLIENT][TWIN_TAP_DEV_OUT][TWIN_PREFIX_OTHER]);
    char name[6];
    twin_stats_name(twin_stats_prefix((const uint8_t *)"SM0;", 4), name);
    CHECK_EQ_STR("SM", name);
    twin_stats_name(TWIN_PREFIX_ERROR, name);
    CHECK_EQ_STR("?;", name);
}

int main(void)
{
    call_up_and_both_inits_run();
    twin_filter_turns_smeter_into_rf_gain(0);
    twin_filter_turns_smeter_into_rf_gain(MODES_D_TS590_OPTION_MASK);
    smeter_pass_reaches_controller();
    smeter_pass_on_server_only_is_filtered_again_by_client();
    status_pass_answers_if_query();
    readonly_pass_answers_fv_query();
    pass_changes_live();
    hangup_and_recall();
    wake_starts_call_with_silent_controller();
    ctrl_wake_stays_up_with_silent_controller();
    status_pass_answers_ps_query_immediately();
    ctrl_mode_passes_radio_replies_to_the_controller();
    stats_split_frames();
    return test_report("twin_link");
}
