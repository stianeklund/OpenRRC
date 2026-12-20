/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/util/base64_names.h"
#include "fw_names_vectors.h"
#include "test.h"

/* ---- base64 ---- */

static long dec(const char *s, uint8_t *out, size_t cap) { return base64_decode(s, out, cap); }

static void rfc4648_vectors(void)
{
    static const struct { const char *in; const char *out; } v[] = {
        {"", ""}, {"Zg==", "f"}, {"Zm8=", "fo"}, {"Zm9v", "foo"},
        {"Zm9vYg==", "foob"}, {"Zm9vYmE=", "fooba"}, {"Zm9vYmFy", "foobar"},
        {"YWRtaW46c2VjcmV0", "admin:secret"},
    };
    for (size_t i = 0; i < sizeof v / sizeof v[0]; ++i) {
        uint8_t out[32] = {0};
        size_t want = strlen(v[i].out);
        CHECK_EQ_INT((long)want, dec(v[i].in, out, sizeof out));
        CHECK(memcmp(out, v[i].out, want) == 0);
        CHECK_EQ_INT((long)want, dec(v[i].in, NULL, 0)); /* measuring needs no buffer */
    }
}

/* Every alphabet character of the firmware decodes to its index. */
static void alphabet_matches_reference(void)
{
    const char *alpha = FW_ALPHABET;
    CHECK_EQ_INT(64, (long long)strlen(alpha));
    for (unsigned i = 0; i < 64; ++i) {
        char in[5] = {'A', 'A', 'A', alpha[i], 0};
        uint8_t out[8];
        CHECK_EQ_INT(3, dec(in, out, sizeof out));
        CHECK_EQ_INT(i, out[2]);
    }
}

/* Whitespace set equals the ctype space set of the image; nothing else is skipped. */
static void whitespace_set_matches_reference(void)
{
    for (int c = 1; c < 256; ++c) {
        if (c == '=')
            continue;
        char in[8] = {'Z', 'm', (char)c, '9', 'v', 0};
        int is_space = 0;
        for (size_t i = 0; i < sizeof FW_CTYPE_SPACE; ++i)
            is_space |= FW_CTYPE_SPACE[i] == c;
        if (strchr(FW_ALPHABET, c) != NULL)
            continue; /* a real sextet: group no longer ends cleanly */
        uint8_t out[8];
        long r = dec(in, out, sizeof out);
        if (is_space) {
            CHECK_EQ_INT(0, r < 0); /* skipped: "Zm9v" */
            CHECK_EQ_INT(3, r);
        } else {
            CHECK_EQ_INT(BASE64_ERROR, r);
        }
    }
}

static void padding_rules(void)
{
    uint8_t out[16];
    CHECK_EQ_INT(1, dec("Zg=\n=\n", out, sizeof out));   /* whitespace between == */
    CHECK_EQ_INT(1, dec("Zg == \r\n", out, sizeof out)); /* and after */
    CHECK_EQ_INT(BASE64_ERROR, dec("Zg=", out, sizeof out));      /* second '=' missing */
    CHECK_EQ_INT(BASE64_ERROR, dec("Zg==x", out, sizeof out));    /* data after padding */
    CHECK_EQ_INT(BASE64_ERROR, dec("Zm9v=", out, sizeof out));    /* '=' in state 0 */
    CHECK_EQ_INT(BASE64_ERROR, dec("Z=", out, sizeof out));       /* '=' in state 1 */
    CHECK_EQ_INT(BASE64_ERROR, dec("Zm8", out, sizeof out));      /* unpadded tail */
    CHECK_EQ_INT(BASE64_ERROR, dec("Zm8=Zm8=", out, sizeof out)); /* data after '=' */
    CHECK_EQ_INT(BASE64_ERROR, dec("Zm9v!", out, sizeof out));
}

/* Non-canonical leftover bits are an error when decoding but not when measuring. */
static void leftover_bits_checked_only_with_buffer(void)
{
    uint8_t out[16];
    CHECK_EQ_INT(BASE64_ERROR, dec("Zh==", out, sizeof out)); /* 'h' has low bits set */
    CHECK_EQ_INT(1, dec("Zh==", NULL, 0));
    CHECK_EQ_INT(BASE64_ERROR, dec("Zm9=", out, sizeof out));
    CHECK_EQ_INT(2, dec("Zm9=", NULL, 0));
}

/* Partial groups at the output size limit. */
static void capacity_quirk(void)
{
    uint8_t out[8];
    CHECK_EQ_INT(3, dec("Zm9v", out, 3));                 /* full group: exact fit */
    CHECK_EQ_INT(BASE64_ERROR, dec("Zm9v", out, 2));
    CHECK_EQ_INT(BASE64_ERROR, dec("Zg==", out, 1));      /* needs length + 1 */
    CHECK_EQ_INT(1, dec("Zg==", out, 2));
    CHECK_EQ_INT(BASE64_ERROR, dec("Zm8=", out, 2));
    CHECK_EQ_INT(2, dec("Zm8=", out, 3));
    CHECK_EQ_INT(BASE64_ERROR, dec("Zm9vYg==", out, 4));
    CHECK_EQ_INT(4, dec("Zm9vYg==", out, 5));
    CHECK_EQ_INT(BASE64_ERROR, dec("Zm9v", out, 0));
}

/* ---- K3 filter ---- */

struct sink {
    char log[4][96];
    int logs;
    int wpm_calls;
    uint8_t wpm;
};

static void sink_log(void *c, uint8_t tag, const char *t)
{
    (void)tag;
    struct sink *s = c;
    if (s->logs < 4)
        snprintf(s->log[s->logs], sizeof s->log[0], "%s", t);
    ++s->logs;
}
static void sink_wpm(void *c, uint8_t w) { struct sink *s = c; ++s->wpm_calls; s->wpm = w; }

static void setup(struct k3_cat *k, struct sink *s, bool ctrl, bool keyer)
{
    struct k3_cat_hal hal = {s, sink_log, sink_wpm};
    memset(s, 0, sizeof *s);
    k3_cat_init(k, &hal);
    k->ctrl_panel = ctrl;
    k->keyer_enabled = keyer;
}

static size_t run(struct k3_cat *k, bool net, const char *line)
{
    char buf[64];
    size_t n = strlen(line);
    memcpy(buf, line, n + 1);
    memset(buf + n + 1, 'x', sizeof buf - n - 1); /* the filter must terminate it itself */
    buf[n] = 'x';
    return k3_cat_filter(k, net, buf, n);
}

static void id17_from_network_is_logged_and_dropped(void)
{
    struct k3_cat k; struct sink s;
    char want[96];
    setup(&k, &s, false, false);
    CHECK_EQ_INT(0, run(&k, true, "ID017"));
    CHECK(k.k3_remote_seen && !k.k3_local_seen);
    snprintf(want, sizeof want, "K3 ID from the remote side [%s]\n", "ID017");   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_INT(1, s.logs);
    CHECK_EQ_STR(want, s.log[0]);
}

static void id17_from_radio_is_logged_and_forwarded(void)
{
    struct k3_cat k; struct sink s;
    char want[96];
    setup(&k, &s, true, true);
    CHECK_EQ_INT(5, run(&k, false, "ID017"));
    CHECK(k.k3_local_seen && !k.k3_remote_seen);
    snprintf(want, sizeof want, "K3 ID from the radio [%s]\n", "ID017");   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR(want, s.log[0]);
}

static void other_ids_only_drop_from_network(void)
{
    struct k3_cat k; struct sink s;
    setup(&k, &s, true, true);
    CHECK_EQ_INT(0, run(&k, true, "ID019"));
    CHECK_EQ_INT(5, run(&k, false, "ID019"));
    CHECK_EQ_INT(0, run(&k, true, "ID"));   /* atoi("") = 0 */
    CHECK_EQ_INT(2, run(&k, false, "ID"));
    CHECK_EQ_INT(0, s.logs);
    /* 17 + 65536 is still 17 after the 16-bit mask */
    CHECK_EQ_INT(0, run(&k, true, "ID65553"));
    CHECK(k.k3_remote_seen);
}

static void ps_without_control_panel_is_always_dropped(void)
{
    struct k3_cat k; struct sink s;
    setup(&k, &s, false, true);
    CHECK_EQ_INT(0, run(&k, true, "PS1"));
    CHECK_EQ_INT(0, run(&k, false, "PS0"));
    CHECK_EQ_INT(3, run(&k, false, "FA0"));
    CHECK_EQ_INT(4, run(&k, true, "KS12"));
    CHECK_EQ_INT(0, s.wpm_calls);   /* keyer needs ctrl panel */
}

static void ps_with_control_panel(void)
{
    struct k3_cat k; struct sink s;
    setup(&k, &s, true, false);
    k.ps_state[0] = k.ps_state[1] = 7;
    CHECK_EQ_INT(0, run(&k, true, "PS0"));
    CHECK_EQ_INT(7, k.ps_state[0]);        /* only PS1 clears */
    CHECK_EQ_INT(0, run(&k, true, "PS1"));
    CHECK_EQ_INT(0, k.ps_state[0]);
    CHECK_EQ_INT(0, k.ps_state[1]);
    CHECK_EQ_INT(3, run(&k, false, "PS1")); /* first radio report passes */
    CHECK_EQ_INT(K3_PS_HOLDOFF, k.ps_holdoff);
    CHECK_EQ_INT(0, run(&k, false, "PS1")); /* then held off */
    k.ps_holdoff = 0;
    CHECK_EQ_INT(3, run(&k, false, "PS1"));
}

static void keyer_speed_follows_only_when_enabled(void)
{
    struct k3_cat k; struct sink s;
    setup(&k, &s, true, true);
    CHECK_EQ_INT(0, run(&k, true, "KS024"));
    CHECK_EQ_INT(1, s.wpm_calls);
    CHECK_EQ_INT(24, s.wpm);
    CHECK_EQ_INT(0, run(&k, false, "KS300"));   /* & 0xff */
    CHECK_EQ_INT(44, s.wpm);
    CHECK_EQ_INT(0, run(&k, true, "KS;"));      /* not a digit: dropped, no speed update */
    CHECK_EQ_INT(2, s.wpm_calls);
    CHECK_EQ_INT(0, run(&k, false, "KS"));
    CHECK_EQ_INT(2, s.wpm_calls);
    k.keyer_enabled = false;
    CHECK_EQ_INT(5, run(&k, true, "KS024"));
    CHECK_EQ_INT(2, s.wpm_calls);
}

static void prefix_and_digit_sets_match_reference(void)
{
    struct k3_cat k; struct sink s;
    setup(&k, &s, true, true);
    for (int c = 1; c < 256; ++c) {
        char line[5] = {FW_PREFIX_KS[0], FW_PREFIX_KS[1], (char)c, '5', 0};
        int digit = 0;
        for (size_t i = 0; i < sizeof FW_CTYPE_DIGIT; ++i)
            digit |= FW_CTYPE_DIGIT[i] == c;
        int before = s.wpm_calls;
        size_t r = run(&k, true, line);
        CHECK_EQ_INT(0, r);   /* a non-digit KS line is dropped too */
        CHECK_EQ_INT(before + (digit ? 1 : 0), s.wpm_calls);
    }
    CHECK_EQ_INT(0, run(&k, true, FW_PREFIX_PS));
    CHECK_EQ_INT(0, run(&k, true, FW_PREFIX_ID));
}

static void terminator_is_written(void)
{
    struct k3_cat k; struct sink s;
    char buf[8] = {'F', 'A', '1', 'x', 'x', 'x', 'x', 'x'};
    setup(&k, &s, false, false);
    CHECK_EQ_INT(3, k3_cat_filter(&k, true, buf, 3));
    CHECK_EQ_INT(0, buf[3]);
}

int main(void)
{
    RUN(rfc4648_vectors);
    RUN(alphabet_matches_reference);
    RUN(whitespace_set_matches_reference);
    RUN(padding_rules);
    RUN(leftover_bits_checked_only_with_buffer);
    RUN(capacity_quirk);
    RUN(id17_from_network_is_logged_and_dropped);
    RUN(id17_from_radio_is_logged_and_forwarded);
    RUN(other_ids_only_drop_from_network);
    RUN(ps_without_control_panel_is_always_dropped);
    RUN(ps_with_control_panel);
    RUN(keyer_speed_follows_only_when_enabled);
    RUN(prefix_and_digit_sets_match_reference);
    RUN(terminator_is_written);
    return test_report("base64_names");
}
