/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "net/dyndns.h"
#include "util/firmware_version.h"
#include "test.h"

/* The expected requests spell out the firmware version. */
_Static_assert(FIRMWARE_VERSION_MAJOR == 3 && FIRMWARE_VERSION_MINOR == 1, "update the User-Agent in these tests");

static void test_check_request_byte_exact(void)
{
    char buf[256];
    size_t len = 0;
    CHECK(dyndns_build_check_request("checkip.example.com", buf, sizeof(buf), &len));
    /* every LF of the request goes out as CR LF */
    CHECK_EQ_STR("GET / HTTP/1.0\r\nHost: checkip.example.com\r\n"
                  "User-Agent: OpenRRC - RRC-1258 - 3.1\r\n\r\n", buf);
    CHECK_EQ_INT((long)strlen(buf), (long)len);
}

static void test_update_request_byte_exact(void)
{
    char buf[256];
    size_t len = 0;
    CHECK(dyndns_build_update_request("myunit.example.com", "members.example.com", "dXNlcjpwYXNz",
                                       buf, sizeof(buf), &len));
    CHECK_EQ_STR("GET /nic/update?hostname=myunit.example.com HTTP/1.0\r\n"
                  "Host: members.example.com\r\n"
                  "Authorization: Basic dXNlcjpwYXNz \r\n"
                  "User-Agent: OpenRRC - RRC-1258 - 3.1\r\n\r\n", buf);
    CHECK_EQ_INT((long)strlen(buf), (long)len);
}

static void test_request_too_long_rejected(void)
{
    char host[500];
    memset(host, 'h', sizeof(host) - 1);
    host[sizeof(host) - 1] = '\0';
    char buf[1024];
    size_t len = 123;
    CHECK(!dyndns_build_check_request(host, buf, sizeof(buf), &len));
    CHECK_EQ_INT(0, (long)len);
}

static void test_parse_check_answer(void)
{
    const char *reply =
        "HTTP/1.0 200 OK\r\nContent-Type: text/html\r\n\r\n"
        "<html>Current IP Address: 203.0.113.7 </html>";
    uint32_t ip = 0;
    CHECK(dyndns_parse_check_answer(reply, &ip));
    uint8_t *b = (uint8_t *)&ip;
    CHECK_EQ_INT(203, b[0]); CHECK_EQ_INT(0, b[1]); CHECK_EQ_INT(113, b[2]); CHECK_EQ_INT(7, b[3]);
}

static void test_parse_check_answer_missing_marker(void)
{
    const char *reply = "HTTP/1.0 200 OK\r\n\r\nno marker here";
    uint32_t ip = 0xdeadbeef;
    CHECK(!dyndns_parse_check_answer(reply, &ip));
}

static void test_parse_update_answer(void)
{
    CHECK(dyndns_parse_update_answer("HTTP/1.0 200 OK\r\n\r\ngood 203.0.113.7"));
    CHECK(dyndns_parse_update_answer("HTTP/1.0 200 OK\r\n\r\nnochg 203.0.113.7"));
    CHECK(dyndns_parse_update_answer("HTTP/1.0 200 OK\r\n\r\n nochg\r\n"));
    CHECK(!dyndns_parse_update_answer("HTTP/1.0 200 OK\r\n\r\nnochgfoo"));
    CHECK(!dyndns_parse_update_answer("HTTP/1.0 200 OK\r\n\r\nbadauth"));
    CHECK(!dyndns_parse_update_answer("not even http"));
}

/* ---- the state machine against a scripted network ---------------------- */

struct net_fake {
    uint8_t own_ip[4], check_ip[4], provider_ip[4];
    bool resolved;
    bool control_panel;
    struct dyndns_config cfg;
    uint8_t level;
    char written[512];
    int connects;
    int closes;
    int aborts;
    char text[16384];
};

static void dns_submit(void *ctx, const char *host) { (void)ctx; (void)host; }
static bool dns_idle(void *ctx) { (void)ctx; return true; }

static bool dns_lookup(void *ctx, const char *host, uint8_t ip[4])
{
    struct net_fake *nf = ctx;

    if (!nf->resolved)
        return false;
    memcpy(ip, strcmp(host, nf->cfg.hostname) == 0 ? nf->own_ip : strcmp(host, nf->cfg.ip_check_host) == 0 ? nf->check_ip : nf->provider_ip, 4);
    return true;
}

static bool control_panel(void *ctx) { return ((struct net_fake *)ctx)->control_panel; }
static void settings(void *ctx, struct dyndns_config *out) { *out = ((struct net_fake *)ctx)->cfg; }
static uint8_t debug_level(void *ctx) { return ((struct net_fake *)ctx)->level; }

static void print(void *ctx, const char *text)
{
    struct net_fake *nf = ctx;

    strncat(nf->text, text, sizeof nf->text - strlen(nf->text) - 1);
}

static int tcp_new(void *ctx) { (void)ctx; return 1; }

static int tcp_connect(void *ctx, int pcb, const uint8_t ip[4], uint16_t port)
{
    (void)pcb; (void)ip; (void)port;
    ((struct net_fake *)ctx)->connects++;
    return 0;
}

static int tcp_write(void *ctx, int pcb, const uint8_t *d, size_t n)
{
    struct net_fake *nf = ctx;

    (void)pcb;
    memcpy(nf->written, d, n);
    nf->written[n] = '\0';
    return 0;
}

static int tcp_close(void *ctx, int pcb) { (void)pcb; ((struct net_fake *)ctx)->closes++; return 0; }
static void tcp_abort(void *ctx, int pcb) { (void)pcb; ((struct net_fake *)ctx)->aborts++; }

static void fake_init(struct net_fake *nf, struct dyndns *d)
{
    struct dyndns_hal dhal = { nf, dns_submit, dns_idle, dns_lookup, control_panel, settings, debug_level, print, NULL };
    struct tcp_client_hal thal = { nf, tcp_new, tcp_connect, tcp_write, tcp_close, tcp_abort, debug_level, print };

    memset(nf, 0, sizeof *nf);
    nf->resolved = true;
    memcpy(nf->own_ip, (uint8_t[]){ 203, 0, 113, 5 }, 4);
    memcpy(nf->check_ip, (uint8_t[]){ 198, 51, 100, 7 }, 4);
    memcpy(nf->provider_ip, (uint8_t[]){ 198, 51, 100, 8 }, 4);
    strcpy(nf->cfg.hostname, "myunit.example.com");
    strcpy(nf->cfg.ip_check_host, "checkip.example.com");
    strcpy(nf->cfg.dyndns_update_host, "members.example.com");
    strcpy(nf->cfg.username, "user");
    strcpy(nf->cfg.password, "pass");
    nf->cfg.check_interval_minutes = 5;
    dyndns_init(d, &dhal, &thal);
}

static void ticks(struct dyndns *d, int n)
{
    for (int i = 0; i < n; ++i)
        dyndns_tick(d);
}

static void test_first_check_comes_after_90_ticks_and_loads_the_settings(void)
{
    struct net_fake nf;
    struct dyndns d;

    fake_init(&nf, &d);
    ticks(&d, 90);
    CHECK_EQ_INT((int)DYNDNS_IDLE, (int)d.state);
    CHECK(!d.loaded);
    ticks(&d, 1);
    CHECK(d.loaded);
    CHECK_EQ_INT((int)DYNDNS_LOOKUP_OWN, (int)d.state);
    CHECK_EQ_INT(600, (int)d.reload);   /* 5 minutes is below the 10 minute floor */
    CHECK_EQ_STR("dXNlcjpwYXNz", d.credentials_b64);
}

static void test_a_long_interval_sets_the_reload(void)
{
    struct net_fake nf;
    struct dyndns d;

    fake_init(&nf, &d);
    nf.cfg.check_interval_minutes = 15;
    ticks(&d, 91);
    CHECK_EQ_INT(900, (int)d.reload);
    CHECK_EQ_INT(900, (int)d.prescaler);
}

static void test_rejected_settings_retry_after_ten_ticks(void)
{
    struct net_fake nf;
    struct dyndns d;

    fake_init(&nf, &d);
    strcpy(nf.cfg.ip_check_host, "chk");
    ticks(&d, 91);
    CHECK(!d.loaded);
    CHECK_EQ_INT((int)DYNDNS_ERR_CONFIG_REJECTED, (int)d.last_error);
    CHECK_EQ_INT(DYNDNS_RETRY_TICKS, (int)d.prescaler);
}

static void test_a_control_panel_never_runs_it(void)
{
    struct net_fake nf;
    struct dyndns d;

    fake_init(&nf, &d);
    nf.control_panel = true;
    ticks(&d, 200);
    CHECK_EQ_INT(DYNDNS_FIRST_CHECK_TICKS, (int)d.prescaler);
    CHECK_EQ_INT((int)DYNDNS_IDLE, (int)d.state);
}

static void reach_state(struct dyndns *d, enum dyndns_state want)
{
    for (int i = 0; i < 200 && d->state != want; ++i)
        dyndns_tick(d);
    CHECK_EQ_INT((int)want, (int)d->state);
}

static void test_an_unchanged_address_ends_in_close(void)
{
    struct net_fake nf;
    struct dyndns d;

    fake_init(&nf, &d);
    reach_state(&d, DYNDNS_CHECK_CONNECTING);
    tcp_client_on_connected(&d.tcp, 0);
    ticks(&d, 1);
    CHECK_EQ_STR("GET / HTTP/1.0\r\nHost: checkip.example.com\r\nUser-Agent: OpenRRC - RRC-1258 - 3.1\r\n\r\n", nf.written);
    tcp_client_on_sent(&d.tcp, d.request_len);
    ticks(&d, 1);
    CHECK_EQ_INT((int)DYNDNS_CHECK_WAIT_ANSWER, (int)d.state);
    tcp_client_on_recv(&d.tcp, (const uint8_t *)"HTTP/1.0 200 OK\r\n\r\n<body>Current IP Address: 203.0.113.5</body>", 56, 0);
    ticks(&d, 1);
    CHECK_EQ_INT((int)DYNDNS_UPDATE_CLOSE, (int)d.state);
    CHECK_EQ_INT((int)DYNDNS_ERR_NO_UPDATE_NEEDED, (int)d.last_error);
    CHECK_EQ_STR("203.0.113.5", d.external_ip_text);
}

static void test_a_changed_address_updates_the_provider(void)
{
    struct net_fake nf;
    struct dyndns d;
    static const char answer[] = "HTTP/1.0 200 OK\r\n\r\n<body>Current IP Address: 203.0.113.9</body>";

    fake_init(&nf, &d);
    reach_state(&d, DYNDNS_CHECK_CONNECTING);
    tcp_client_on_connected(&d.tcp, 0);
    ticks(&d, 1);
    tcp_client_on_sent(&d.tcp, d.request_len);
    ticks(&d, 1);
    tcp_client_on_recv(&d.tcp, (const uint8_t *)answer, sizeof answer - 1, 0);
    ticks(&d, 1);
    CHECK_EQ_INT((int)DYNDNS_CHECK_CLOSE, (int)d.state);
    reach_state(&d, DYNDNS_UPDATE_CONNECTING);
    tcp_client_on_connected(&d.tcp, 0);
    ticks(&d, 1);
    CHECK(strstr(nf.written, "GET /nic/update?hostname=myunit.example.com HTTP/1.0\r\n") == nf.written);
    CHECK(strstr(nf.written, "Authorization: Basic dXNlcjpwYXNz \r\n") != NULL);
    tcp_client_on_sent(&d.tcp, d.request_len);
    ticks(&d, 1);
    CHECK_EQ_INT((int)DYNDNS_UPDATE_WAIT_ANSWER, (int)d.state);
    tcp_client_on_recv(&d.tcp, (const uint8_t *)"HTTP/1.0 200 OK\r\n\r\ngood 203.0.113.9", 36, 0);
    ticks(&d, 1);
    CHECK_EQ_INT((int)DYNDNS_UPDATE_CLOSE, (int)d.state);
    CHECK_EQ_INT((int)DYNDNS_ERR_NO_UPDATE_NEEDED, (int)d.last_error);
}

/* The token is stored without its hyphens; DuckDNS gets them back, other providers get the password as it is. */
static void test_a_duckdns_token_gets_its_hyphens_back(void)
{
    struct net_fake nf;
    struct dyndns d;

    fake_init(&nf, &d);
    strcpy(nf.cfg.dyndns_update_host, "www.duckdns.org");
    strcpy(nf.cfg.username, "nouser");
    strcpy(nf.cfg.password, "0123456789abcdef0123456789abcdef");
    ticks(&d, 91);
    CHECK_EQ_STR("bm91c2VyOjAxMjM0NTY3LTg5YWItY2RlZi0wMTIzLTQ1Njc4OWFiY2RlZg==", d.credentials_b64);
    fake_init(&nf, &d);
    strcpy(nf.cfg.username, "nouser");
    strcpy(nf.cfg.password, "0123456789abcdef0123456789abcdef");
    ticks(&d, 91);
    CHECK_EQ_STR("bm91c2VyOjAxMjM0NTY3ODlhYmNkZWYwMTIzNDU2Nzg5YWJjZGVm", d.credentials_b64);
}

/* The provider's headers and its verdict in separate segments: the verdict counts. */
static void test_a_split_provider_answer_is_joined(void)
{
    struct net_fake nf;
    struct dyndns d;
    static const char answer[] = "HTTP/1.0 200 OK\r\n\r\n<body>Current IP Address: 203.0.113.9</body>";

    fake_init(&nf, &d);
    reach_state(&d, DYNDNS_CHECK_CONNECTING);
    tcp_client_on_connected(&d.tcp, 0);
    ticks(&d, 1);
    tcp_client_on_sent(&d.tcp, d.request_len);
    ticks(&d, 1);
    tcp_client_on_recv(&d.tcp, (const uint8_t *)answer, sizeof answer - 1, 0);
    ticks(&d, 1);
    reach_state(&d, DYNDNS_UPDATE_CONNECTING);
    tcp_client_on_connected(&d.tcp, 0);
    ticks(&d, 1);
    tcp_client_on_sent(&d.tcp, d.request_len);
    ticks(&d, 1);
    tcp_client_on_recv(&d.tcp, (const uint8_t *)"HTTP/1.0 200 OK\r\n", 17, 0);
    ticks(&d, 1);
    CHECK_EQ_INT((int)DYNDNS_UPDATE_WAIT_ANSWER, (int)d.state);
    tcp_client_on_recv(&d.tcp, (const uint8_t *)"\r\n", 2, 0);
    ticks(&d, 1);
    CHECK_EQ_INT((int)DYNDNS_UPDATE_WAIT_ANSWER, (int)d.state);
    tcp_client_on_recv(&d.tcp, (const uint8_t *)"good 203.0.113.9", 16, 0);
    ticks(&d, 1);
    CHECK_EQ_INT((int)DYNDNS_UPDATE_CLOSE, (int)d.state);
    CHECK_EQ_INT((int)DYNDNS_ERR_NO_UPDATE_NEEDED, (int)d.last_error);
}

static void test_an_interval_above_18_hours_is_kept(void)
{
    struct net_fake nf;
    struct dyndns d;

    fake_init(&nf, &d);
    nf.cfg.check_interval_minutes = 1440;
    ticks(&d, 91);
    CHECK_EQ_INT(86400, (int)d.reload);
    CHECK_EQ_INT(86400, (int)d.prescaler);
}

static void test_an_unanswered_lookup_times_out_into_idle(void)
{
    struct net_fake nf;
    struct dyndns d;

    fake_init(&nf, &d);
    nf.resolved = false;
    ticks(&d, 91);
    CHECK_EQ_INT((int)DYNDNS_LOOKUP_OWN, (int)d.state);
    ticks(&d, 31);
    CHECK_EQ_INT((int)DYNDNS_IDLE, (int)d.state);
    CHECK_EQ_INT((int)DYNDNS_ERR_OWN_DNS_TIMEOUT, (int)d.last_error);
}

static void test_console_text_follows_the_debug_level(void)
{
    struct net_fake nf;
    struct dyndns d;

    fake_init(&nf, &d);
    ticks(&d, 91);
    CHECK(strstr(nf.text, "dyndns: checking the external address\n") != NULL);
    CHECK(strstr(nf.text, "dyndns: started") == NULL);   /* level 1 */
    fake_init(&nf, &d);
    nf.level = 1;
    ticks(&d, 91);
    CHECK(strstr(nf.text, "dyndns: started for myunit.example.com, check every 5 min\n") != NULL);
    ticks(&d, 1);   /* the own-name lookup answers on the next tick */
    CHECK(strstr(nf.text, "dyndns: myunit.example.com is registered as 203.0.113.5\n") != NULL);
}

static void test_rejected_settings_say_why(void)
{
    struct net_fake nf;
    struct dyndns d;

    fake_init(&nf, &d);
    nf.level = 1;
    strcpy(nf.cfg.ip_check_host, "chk");
    ticks(&d, 91);
    CHECK(strstr(nf.text, "dyndns: not started: the check host needs 4 to 32 characters (has 3)\n") != NULL);
}

/* Runs one check that finds a changed address and sends the update; `answer` is the provider's reply. */
static void run_update(struct net_fake *nf, struct dyndns *d, uint8_t level, const char *answer)
{
    static const char check[] = "HTTP/1.0 200 OK\r\n\r\n<body>Current IP Address: 203.0.113.9</body>";

    fake_init(nf, d);
    nf->level = level;
    reach_state(d, DYNDNS_CHECK_CONNECTING);
    tcp_client_on_connected(&d->tcp, 0);
    ticks(d, 1);
    tcp_client_on_sent(&d->tcp, d->request_len);
    ticks(d, 1);
    tcp_client_on_recv(&d->tcp, (const uint8_t *)check, sizeof check - 1, 0);
    ticks(d, 1);
    reach_state(d, DYNDNS_UPDATE_CONNECTING);
    tcp_client_on_connected(&d->tcp, 0);
    ticks(d, 1);
    tcp_client_on_sent(&d->tcp, d->request_len);
    ticks(d, 1);
    tcp_client_on_recv(&d->tcp, (const uint8_t *)answer, strlen(answer), 0);
    ticks(d, 1);
}

/* OpenRRC deviation: v2.95 prints "user:pass" and the update request with its Authorization header at debug level 3. */
static void test_no_debug_level_prints_the_credentials(void)
{
    struct net_fake nf;
    struct dyndns d;

    for (uint8_t level = 0; level <= 4; ++level) {
        run_update(&nf, &d, level, "HTTP/1.0 200 OK\r\n\r\ngood 203.0.113.9");
        CHECK(strstr(nf.written, "Authorization: Basic dXNlcjpwYXNz") != NULL);   /* it did go out on the wire */
        CHECK(strstr(nf.text, "user:pass") == NULL);
        CHECK(strstr(nf.text, "dXNlcjpwYXNz") == NULL);
        CHECK(strstr(nf.text, "Authorization") == NULL);
        CHECK(strstr(nf.text, "pass") == NULL);
    }
}

static void test_update_results_are_reported(void)
{
    struct net_fake nf;
    struct dyndns d;

    run_update(&nf, &d, 0, "HTTP/1.0 200 OK\r\n\r\ngood 203.0.113.9");
    CHECK(strstr(nf.text, "dyndns: address changed, updating myunit.example.com\n") != NULL);
    CHECK(strstr(nf.text, "dyndns: updated myunit.example.com to 203.0.113.9\n") != NULL);
    run_update(&nf, &d, 0, "HTTP/1.0 200 OK\r\n\r\nnochg 203.0.113.9\r\n");
    CHECK_EQ_INT((int)DYNDNS_ERR_NO_UPDATE_NEEDED, (int)d.last_error);
    CHECK(strstr(nf.text, "dyndns: update refused") == NULL);
    run_update(&nf, &d, 0, "HTTP/1.0 200 OK\r\n\r\nbadauth\r\n");
    CHECK(strstr(nf.text, "dyndns: update refused: badauth\n") != NULL);
    CHECK(strstr(nf.text, "dyndns: updated") == NULL);
    CHECK_EQ_INT((int)DYNDNS_ERR_PROVIDER_PARSE_FAILED, (int)d.last_error);
}

static const char *status_of(const struct dyndns *d)
{
    static char text[200];

    dyndns_status_text(d, text, sizeof text);
    return text;
}

static void test_status_text(void)
{
    static const struct { const char *reply; const char *text; } REFUSED[] = {
        {"HTTP/1.0 200 OK\r\n\r\nbadauth\r\n", "Error: members.example.com refused the user name or password. Next try in 11 min."},
        {"HTTP/1.0 200 OK\r\n\r\nbad", "Error: members.example.com refused the user name or password. Next try in 11 min."},
        {"HTTP/1.1 401 Unauthorized\r\n\r\nx", "Error: members.example.com refused the user name or password. Next try in 11 min."},
        {"HTTP/1.0 200 OK\r\n\r\nnohost", "Error: members.example.com refused the host name. Next try in 11 min."},
        {"HTTP/1.0 200 OK\r\n\r\nabuse", "Error: members.example.com refused the update: the host name is blocked for abuse. Next try in 11 min."},
        {"HTTP/1.0 200 OK\r\n\r\nbadagent", "Error: members.example.com refused the update. Next try in 11 min."},
    };
    struct net_fake nf;
    struct dyndns d;

    fake_init(&nf, &d);
    CHECK_EQ_STR("Not checked yet. The first check comes in 90 seconds.", status_of(&d));
    reach_state(&d, DYNDNS_CHECK_CONNECTING);
    CHECK_EQ_STR("Checking now", status_of(&d));
    fake_init(&nf, &d);
    nf.cfg.check_interval_minutes = 0;
    ticks(&d, 100);
    CHECK_EQ_STR("Off", status_of(&d));
    fake_init(&nf, &d);
    nf.cfg.hostname[0] = '\0';
    ticks(&d, 100);
    CHECK(strncmp(status_of(&d), "Error: not started", 18) == 0);
    fake_init(&nf, &d);
    nf.resolved = false;
    reach_state(&d, DYNDNS_LOOKUP_OWN);
    reach_state(&d, DYNDNS_IDLE);
    CHECK_EQ_STR("Error: no DNS entry found for myunit.example.com.", status_of(&d));

    run_update(&nf, &d, 0, "HTTP/1.0 200 OK\r\n\r\ngood 203.0.113.9");
    CHECK(strncmp(status_of(&d), "OK: myunit.example.com is at 203.0.113.9. Next check in ", 56) == 0);
    for (size_t i = 0; i < sizeof REFUSED / sizeof REFUSED[0]; ++i) {
        run_update(&nf, &d, 0, REFUSED[i].reply);
        CHECK_EQ_STR(REFUSED[i].text, status_of(&d));
    }
    run_update(&nf, &d, 0, "HTTP/1.0 200 OK\r\n\r\nbadauth");
    CHECK_EQ_INT(DYNDNS_MIN_CHECK_TICKS, (int)d.prescaler);   /* a refused update waits for the interval */
    reach_state(&d, DYNDNS_IDLE);
    ticks(&d, DYNDNS_MIN_CHECK_TICKS);
    CHECK_EQ_INT((int)DYNDNS_IDLE, (int)d.state);
    ticks(&d, 1);
    CHECK_EQ_INT((int)DYNDNS_LOOKUP_OWN, (int)d.state);       /* the new check keeps the result in view */
    CHECK_EQ_STR(REFUSED[0].text, status_of(&d));
}

static void test_an_unchanged_address_is_reported(void)
{
    struct net_fake nf;
    struct dyndns d;

    fake_init(&nf, &d);
    nf.level = 2;
    reach_state(&d, DYNDNS_CHECK_CONNECTING);
    tcp_client_on_connected(&d.tcp, 0);
    ticks(&d, 1);
    tcp_client_on_sent(&d.tcp, d.request_len);
    ticks(&d, 1);
    tcp_client_on_recv(&d.tcp, (const uint8_t *)"HTTP/1.0 200 OK\r\n\r\n<body>Current IP Address: 203.0.113.5</body>", 56, 0);
    ticks(&d, 1);
    CHECK(strstr(nf.text, "dyndns: connecting to checkip.example.com (198.51.100.7:80)\n") != NULL);
    CHECK(strstr(nf.text, "dyndns: external address 203.0.113.5, registered 203.0.113.5\n") != NULL);
    CHECK(strstr(nf.text, "dyndns: address unchanged, no update needed\n") != NULL);
}

int main(void)
{
    RUN(test_check_request_byte_exact);
    RUN(test_update_request_byte_exact);
    RUN(test_request_too_long_rejected);
    RUN(test_parse_check_answer);
    RUN(test_parse_check_answer_missing_marker);
    RUN(test_parse_update_answer);
    RUN(test_first_check_comes_after_90_ticks_and_loads_the_settings);
    RUN(test_a_long_interval_sets_the_reload);
    RUN(test_rejected_settings_retry_after_ten_ticks);
    RUN(test_a_control_panel_never_runs_it);
    RUN(test_an_unchanged_address_ends_in_close);
    RUN(test_a_changed_address_updates_the_provider);
    RUN(test_a_duckdns_token_gets_its_hyphens_back);
    RUN(test_a_split_provider_answer_is_joined);
    RUN(test_an_interval_above_18_hours_is_kept);
    RUN(test_an_unanswered_lookup_times_out_into_idle);
    RUN(test_console_text_follows_the_debug_level);
    RUN(test_rejected_settings_say_why);
    RUN(test_no_debug_level_prints_the_credentials);
    RUN(test_update_results_are_reported);
    RUN(test_an_unchanged_address_is_reported);
    RUN(test_status_text);
    return test_report("dyndns");
}
