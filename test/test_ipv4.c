/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "util/ipv4.h"
#include "test.h"

#include <string.h>

static void test_accepts_dotted_quads(void)
{
    uint8_t ip[4];

    CHECK(ipv4_parse("10.0.0.1", ip));
    CHECK(memcmp(ip, (uint8_t[]){10, 0, 0, 1}, 4) == 0);
    CHECK(ipv4_parse("192.168.1.50", ip));
    CHECK(memcmp(ip, (uint8_t[]){192, 168, 1, 50}, 4) == 0);
    CHECK(ipv4_parse("255.255.255.255", ip));
    CHECK(memcmp(ip, (uint8_t[]){255, 255, 255, 255}, 4) == 0);
    CHECK(ipv4_parse("0.0.0.0", ip));
    CHECK(memcmp(ip, (uint8_t[]){0, 0, 0, 0}, 4) == 0);
}

/* Leading zeros are fine up to three digits; a fourth digit is refused even when the value would fit. */
static void test_group_length_limit(void)
{
    uint8_t ip[4] = {9, 9, 9, 9};

    CHECK(ipv4_parse("001.002.003.004", ip));
    CHECK(memcmp(ip, (uint8_t[]){1, 2, 3, 4}, 4) == 0);
    CHECK(ipv4_parse("010.1.1.1", ip));
    CHECK(ip[0] == 10);
    CHECK(!ipv4_parse("0001.2.3.4", ip));
    CHECK(!ipv4_parse("1.2.3.0004", ip));
    CHECK(!ipv4_parse("1.00002.3.4", ip));
    CHECK(!ipv4_parse("1000.1.1.1", ip));
    CHECK(!ipv4_parse("32768.1.1.1", ip));
}

/* A refused text leaves the output alone, also when the first groups were good. */
static void test_failure_writes_nothing(void)
{
    static const char *const bad[] = {"", "1", "1.2.3", "1.2.3.4.5", "1.2.3.4 ", " 1.2.3.4", "256.1.1.1", "1.2.3.256",
                                      "1.2.3.-4", "1..2.3", "1.2.3.", ".1.2.3", "1,2,3,4", "1 2 3 4", "1.2.3.4x",
                                      "1.2.3.4abc", "0001.2.3.4", "1.2.3.0004", "a.b.c.d", "1.2.3.d", "1.2.3.4\n"};

    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        uint8_t keep[4] = {7, 7, 7, 7};

        CHECK(!ipv4_parse(bad[i], keep));
        CHECK(memcmp(keep, (uint8_t[]){7, 7, 7, 7}, 4) == 0);
    }
}

/* The loose parser takes any run of non-digits between the four numbers and ignores what follows the fourth. */
static void test_loose_separators(void)
{
    uint8_t ip[4];

    CHECK(ipv4_parse_loose("10.0.0.1", ip));
    CHECK(memcmp(ip, (uint8_t[]){10, 0, 0, 1}, 4) == 0);
    CHECK(ipv4_parse_loose("1 2 3 4", ip));
    CHECK(memcmp(ip, (uint8_t[]){1, 2, 3, 4}, 4) == 0);
    CHECK(ipv4_parse_loose("1,2,3,4", ip));
    CHECK(memcmp(ip, (uint8_t[]){1, 2, 3, 4}, 4) == 0);
    CHECK(ipv4_parse_loose("5, - 6 :: 7 /// 8", ip));
    CHECK(memcmp(ip, (uint8_t[]){5, 6, 7, 8}, 4) == 0);
    CHECK(ipv4_parse_loose("203.0.113.7 </html>", ip));
    CHECK(memcmp(ip, (uint8_t[]){203, 0, 113, 7}, 4) == 0);
    CHECK(ipv4_parse_loose("1.2.3.4.5.6", ip));
    CHECK(memcmp(ip, (uint8_t[]){1, 2, 3, 4}, 4) == 0);
    CHECK(ipv4_parse_loose("1.2.3.4abc", ip));
    CHECK(memcmp(ip, (uint8_t[]){1, 2, 3, 4}, 4) == 0);
    CHECK(ipv4_parse_loose("001.002.003.0004", ip));
    CHECK(memcmp(ip, (uint8_t[]){1, 2, 3, 4}, 4) == 0);
}

/* Only 0..255 is a valid group. v2.95 also took 32768..65535 and multiples of 65536 (and kept the low byte): OpenRRC
 * refuses them on purpose. */
static void test_loose_value_range(void)
{
    uint8_t ip[4];

    CHECK(ipv4_parse_loose("255.255.255.255", ip));
    CHECK(memcmp(ip, (uint8_t[]){255, 255, 255, 255}, 4) == 0);
    CHECK(!ipv4_parse_loose("256.1.1.1", ip));
    CHECK(!ipv4_parse_loose("1.2.3.256", ip));
    CHECK(!ipv4_parse_loose("40000.1.1.1", ip));
    CHECK(!ipv4_parse_loose("1.40000.1.1", ip));
    CHECK(!ipv4_parse_loose("32768.1.1.1", ip));
    CHECK(!ipv4_parse_loose("65535.1.1.1", ip));
    CHECK(!ipv4_parse_loose("65536.1.1.1", ip));
    CHECK(!ipv4_parse_loose("1.2.3.65536", ip));
    CHECK(!ipv4_parse_loose("131072.1.1.1", ip));
    /* A long digit string saturates; it must not wrap around to a small value (2^32 + 5, 2^64 + 7 cut to 32/64 bits). */
    CHECK(!ipv4_parse_loose("4294967301.1.1.1", ip));
    CHECK(!ipv4_parse_loose("18446744073709551623.1.1.1", ip));
    CHECK(!ipv4_parse_loose("1.2.3.18446744073709551623", ip));
    CHECK(!ipv4_parse_loose("99999999999999999999.1.1.1", ip));
    CHECK(!ipv4_parse_loose("1.2.3.99999999999999999999", ip));
}

/* Every group must start with a digit, and there must be four of them. */
static void test_loose_rejects(void)
{
    static const char *const bad[] = {"", "x1.2.3.4", " 1.2.3.4", ".1.2.3.4", "-1.2.3.4", "1.2.3", "1.2.3.", "1.2.3.x",
                                      "abc", "1 2 3"};
    uint8_t ip[4];

    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i)
        CHECK(!ipv4_parse_loose(bad[i], ip));
}

/* Each group is stored as soon as it is read: after a failure the earlier groups are written and the rest is
 * untouched. settings_parse keeps that partly read address. */
static void test_loose_partial_write(void)
{
    uint8_t ip[4] = {9, 9, 9, 9};

    CHECK(!ipv4_parse_loose("1.2.x", ip));
    CHECK(memcmp(ip, (uint8_t[]){1, 2, 9, 9}, 4) == 0);

    memset(ip, 9, sizeof ip);
    CHECK(!ipv4_parse_loose("1.2.3.256", ip));
    CHECK(memcmp(ip, (uint8_t[]){1, 2, 3, 9}, 4) == 0);

    memset(ip, 9, sizeof ip);
    CHECK(!ipv4_parse_loose("300.2.3.4", ip));
    CHECK(memcmp(ip, (uint8_t[]){9, 9, 9, 9}, 4) == 0);

    memset(ip, 9, sizeof ip);
    CHECK(!ipv4_parse_loose("x", ip));
    CHECK(memcmp(ip, (uint8_t[]){9, 9, 9, 9}, 4) == 0);
}

int main(void)
{
    RUN(test_accepts_dotted_quads);
    RUN(test_group_length_limit);
    RUN(test_failure_writes_nothing);
    RUN(test_loose_separators);
    RUN(test_loose_value_range);
    RUN(test_loose_rejects);
    RUN(test_loose_partial_write);
    return test_report("ipv4");
}
