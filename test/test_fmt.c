/* SPDX-License-Identifier: GPL-3.0-or-later */
/* fmt_snprintf against the C library's vsnprintf: fixed cases, every conversion specification that occurs in src/, and a random
 * walk over the supported grammar. The text and the return value must be identical. */
#include "util/fmt.h"

#include <stdint.h>
#include <stdlib.h>

#include "test.h"

#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#pragma GCC diagnostic ignored "-Wformat-security"

static unsigned g_cases;

static void same_va(size_t cap, const char *fmt, va_list ap)
{
    char a[512], b[512];
    va_list ap2;
    va_copy(ap2, ap);
    memset(a, 0x5a, sizeof a);
    memset(b, 0x5a, sizeof b);
    const int ra = fmt_vsnprintf(a, cap, fmt, ap);
    const int rb = vsnprintf(b, cap, fmt, ap2);
    va_end(ap2);
    ++g_cases;
    if (ra != rb || memcmp(a, b, sizeof a) != 0) {
        fprintf(stderr, "fmt mismatch for \"%s\" cap %zu: ours %d \"%.*s\", libc %d \"%.*s\"\n", fmt, cap, ra,
                (int)(cap ? cap : 1), a, rb, (int)(cap ? cap : 1), b);
        CHECK(0);
    }
}

static void same(size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    same_va(cap, fmt, ap);
    va_end(ap);
}

static void fixed_cases(void)
{
    same(64, "plain text\n");
    same(64, "%u %d %i %x %X %o", 4000000000u, -12345, 77, 0xbeefu, 0xbeefu, 8u);
    same(64, "%02x:%02x:%02X", 0x0a, 0xff, 0xab);
    same(64, "%3u|%03u|%-3u|%08lx|%08lu|%lx|%lu", 7u, 7u, 7u, 0x1234ul, 99ul, 0xdeadbeeful, 4294967295ul);
    same(64, "% 3i|% 4i|%+d|% d|%+d", 5, -5, 5, 5, -5);
    same(64, "%05d|%05u|%04d|%02d|%-5d|%5d", -42, 42u, 7, -3, -3, -3);
    same(64, "%.8s|%.4s|%10s|%-10s|%.0s|%s", "abcdefghij", "ab", "hi", "hi", "x", "");
    same(64, "%c%c%c|%3c|%-3c|", 'a', 'b', 'c', 'z', 'z');
    same(64, "100%% %%d %d", 1);
    same(64, "%.3d|%.0d|%.0u|%5.3d|%-5.3d|%05.3d", 7, 0, 0u, 7, 7, 7);
    same(64, "%*d|%-*d|%.*s|%*s", 5, 42, 5, 42, 3, "abcdef", -4, "x");
    same(64, "%hu %hd %hhu %hhd %zu", 70000, 40000, 300, 200, (size_t)123456);
    same(64, "%d %d", INT32_MIN, INT32_MAX);
    same(64, "%ld %ld", (long)INT32_MIN, (long)INT32_MAX);
    same(64, "%p", (void *)0x1234);
    /* Truncation and the return value. */
    for (size_t cap = 0; cap < 12; ++cap)
        same(cap, "%s=%u", "abcdef", 12345u);
    same(1, "x");
    char buf[4] = "zzz";
    CHECK_EQ_INT(5, fmt_snprintf(NULL, 0, "%d", 12345));
    CHECK_EQ_INT(5, fmt_snprintf(buf, 0, "%d", 12345));
    CHECK_EQ_INT('z', buf[0]);
}

/* Random walk over the supported grammar. */
static unsigned rng(void)
{
    static uint32_t s = 0x12345678u;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

static void random_cases(void)
{
    static const char *const flag_sets[] = { "", "-", "+", " ", "0", "-0", "+0", " 0", "-+", "- ", "+ ", "0-" };
    static const char *const strs[] = { "", "a", "hello", "1258 Remote Rig", "with\nlf" };
    for (int iter = 0; iter < 20000; ++iter) {
        char fmt[64];
        const char *flags = flag_sets[rng() % (sizeof flag_sets / sizeof flag_sets[0])];
        const int width = (int)(rng() % 3 == 0 ? 0 : rng() % 14);
        const int prec = (int)(rng() % 3 == 0 ? -1 : (int)(rng() % 12));
        char wbuf[8] = "", pbuf[8] = "";
        if (width) (void)snprintf(wbuf, sizeof wbuf, "%d", width);
        if (prec >= 0) (void)snprintf(pbuf, sizeof pbuf, ".%d", prec);
        const unsigned kind = rng() % 9;
        const size_t cap = (rng() % 5 == 0) ? rng() % 16 : 128;
        const uint32_t r = rng();
        const int32_t sv = (int32_t)(rng() % 4 == 0 ? r : r % 2000u - 1000);
        switch (kind) {
        case 0: (void)snprintf(fmt, sizeof fmt, "<%%%s%s%sd>", flags, wbuf, pbuf); same(cap, fmt, (int)sv); break;
        case 1: (void)snprintf(fmt, sizeof fmt, "<%%%s%s%si>", flags, wbuf, pbuf); same(cap, fmt, (int)sv); break;
        case 2: (void)snprintf(fmt, sizeof fmt, "<%%%s%s%su>", flags, wbuf, pbuf); same(cap, fmt, (unsigned)r); break;
        case 3: (void)snprintf(fmt, sizeof fmt, "<%%%s%s%sx>", flags, wbuf, pbuf); same(cap, fmt, (unsigned)r); break;
        case 4: (void)snprintf(fmt, sizeof fmt, "<%%%s%s%sX>", flags, wbuf, pbuf); same(cap, fmt, (unsigned)r); break;
        case 5: (void)snprintf(fmt, sizeof fmt, "<%%%s%s%slu>", flags, wbuf, pbuf); same(cap, fmt, (unsigned long)r); break;
        case 6: (void)snprintf(fmt, sizeof fmt, "<%%%s%s%sld>", flags, wbuf, pbuf); same(cap, fmt, (long)sv); break;
        case 7: (void)snprintf(fmt, sizeof fmt, "<%%%s%s%ss>", strchr(flags, '-') ? "-" : "", wbuf, pbuf);
                same(cap, fmt, strs[rng() % (sizeof strs / sizeof strs[0])]); break;
        default: (void)snprintf(fmt, sizeof fmt, "<%%%s%sc>", strchr(flags, '-') ? "-" : "", wbuf);
                 same(cap, fmt, (int)('A' + rng() % 26)); break;
        }
    }
}

int main(void)
{
    RUN(fixed_cases);
    RUN(random_cases);
    printf("fmt: %u cases compared with the C library\n", g_cases);
    return test_report("fmt");
}
