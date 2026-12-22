/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "net/tcp_client.h"
#include "test.h"

struct fake {
    int new_calls;
    int connect_result;
    int write_result;
    int close_result;
    int aborts;
    int closes;
    uint8_t last_ip[4];
    uint16_t last_port;
};

static int fk_new(void *ctx) { ((struct fake *)ctx)->new_calls++; return 9; }
static int fk_connect(void *ctx, int pcb, const uint8_t ip[4], uint16_t port)
{
    struct fake *f = ctx; (void)pcb;
    memcpy(f->last_ip, ip, 4);
    f->last_port = port;
    return f->connect_result;
}
static int fk_write(void *ctx, int pcb, const uint8_t *data, size_t len) { (void)ctx;(void)pcb;(void)data;(void)len; return ((struct fake *)ctx)->write_result; }
static int fk_close(void *ctx, int pcb) { (void)pcb; ((struct fake *)ctx)->closes++; return ((struct fake *)ctx)->close_result; }
static void fk_abort(void *ctx, int pcb) { (void)pcb; ((struct fake *)ctx)->aborts++; }

static struct tcp_client_hal make_hal(struct fake *f)
{
    struct tcp_client_hal h = {0};
    h.ctx = f; h.tcp_new = fk_new; h.tcp_connect = fk_connect; h.tcp_write = fk_write;
    h.tcp_close = fk_close; h.tcp_abort = fk_abort;
    return h;
}

static void test_connect_and_sent_completion(void)
{
    struct fake f = {0};
    f.connect_result = 0;
    struct tcp_client_hal hal = make_hal(&f);
    struct tcp_client c;
    tcp_client_init(&c, &hal);

    uint8_t ip[4] = {192,168,1,1};
    CHECK(tcp_client_connect(&c, ip, 80));
    CHECK_EQ_INT(1, f.new_calls);
    CHECK(!tcp_client_connected(&c));
    tcp_client_on_connected(&c, 0);
    CHECK(tcp_client_connected(&c));

    tcp_client_expect_sent(&c, 5);
    tcp_client_write(&c, (const uint8_t *)"hello", 5);
    CHECK(!tcp_client_send_complete(&c));
    tcp_client_on_sent(&c, 3);
    CHECK(!tcp_client_send_complete(&c));
    tcp_client_on_sent(&c, 2);
    CHECK(!tcp_client_send_complete(&c));   /* only an acknowledgement of the whole write counts */
    tcp_client_on_sent(&c, 5);
    CHECK(tcp_client_send_complete(&c));
    CHECK(tcp_client_take_send_complete(&c));
    CHECK(!tcp_client_take_send_complete(&c));
}

static void test_write_leaves_the_flags_alone(void)
{
    struct fake f = {0};
    struct tcp_client_hal hal = make_hal(&f);
    struct tcp_client c;
    tcp_client_init(&c, &hal);
    c.pcb = 1;
    tcp_client_expect_sent(&c, 4);
    tcp_client_on_sent(&c, 4);
    tcp_client_write(&c, (const uint8_t *)"abcd", 4);
    CHECK(tcp_client_send_complete(&c));
}

static void test_recv_joins_the_parts_of_one_connection(void)
{
    struct fake f = {0};
    struct tcp_client_hal hal = make_hal(&f);
    struct tcp_client c;
    tcp_client_init(&c, &hal);
    c.pcb = 1;

    tcp_client_on_recv(&c, (const uint8_t *)"first", 5, 0);
    CHECK_EQ_STR("first", tcp_client_reply(&c));
    tcp_client_on_recv(&c, (const uint8_t *)"second", 6, 0);
    CHECK_EQ_STR("firstsecond", tcp_client_reply(&c));
    CHECK(tcp_client_recv_complete(&c));
    CHECK(!tcp_client_recv_complete(&c)); /* pops once */

    static uint8_t big[TCP_CLIENT_RECV_MAX + 10];
    memset(big, 'x', sizeof big);
    tcp_client_on_recv(&c, big, sizeof big, 0);
    CHECK_EQ_INT(TCP_CLIENT_RECV_MAX, (int)strlen(tcp_client_reply(&c)));   /* cut, terminated */

    CHECK(tcp_client_open(&c));                                             /* a new connection starts empty */
    CHECK_EQ_STR("", tcp_client_reply(&c));
    CHECK(!tcp_client_recv_complete(&c));
}

/* A reply longer than the buffer, in segments of every size: header lines go, the status line and the body stay. */
static void test_long_headers_keep_the_body(void)
{
    static char reply[1600];
    struct fake f = {0};
    struct tcp_client_hal hal = make_hal(&f);
    struct tcp_client c;

    for (int cookie = 380; cookie < 1200; cookie += 1) {
        for (int step = 1; step < 700; step = step * 3 + 1) {
            const int n = sprintf(reply, "HTTP/1.1 200 OK\r\nDate: today\r\nSet-Cookie: %0*d\r\nServer: x\r\n\r\ngood 203.0.113.9", cookie, 0);
            tcp_client_init(&c, &hal);
            c.pcb = 1;
            for (int i = 0; i < n; i += step)
                tcp_client_on_recv(&c, (const uint8_t *)reply + i, (size_t)(n - i < step ? n - i : step), 0);
            const char *got = tcp_client_reply(&c);
            const char *body = strstr(got, "\r\n\r\n");
            if (strncmp(got, "HTTP/1.1 200 OK\r\n", 17) != 0 || body == NULL || strcmp(body + 4, "good 203.0.113.9") != 0) {
                CHECK_EQ_STR("good 203.0.113.9", got);
                return;
            }
        }
    }
    CHECK(true);
}

static void test_connect_failure_closes_pcb(void)
{
    struct fake f = {0};
    f.connect_result = -1;
    struct tcp_client_hal hal = make_hal(&f);
    struct tcp_client c;
    tcp_client_init(&c, &hal);
    uint8_t ip[4] = {1,2,3,4};
    CHECK(!tcp_client_connect(&c, ip, 80));
    CHECK(!tcp_client_is_open(&c));
    CHECK_EQ_INT(1, f.closes);   /* a failed connect closes the pcb */
}

static void test_err_callback_marks_closed(void)
{
    struct fake f = {0};
    struct tcp_client_hal hal = make_hal(&f);
    struct tcp_client c;
    tcp_client_init(&c, &hal);
    c.pcb = 3;
    c.connected = true;
    tcp_client_on_err(&c, -14);
    CHECK(!tcp_client_connected(&c));
    CHECK(!tcp_client_is_open(&c));
}

int main(void)
{
    RUN(test_connect_and_sent_completion);
    RUN(test_write_leaves_the_flags_alone);
    RUN(test_recv_joins_the_parts_of_one_connection);
    RUN(test_long_headers_keep_the_body);
    RUN(test_connect_failure_closes_pcb);
    RUN(test_err_callback_marks_closed);
    return test_report("tcp_client");
}
