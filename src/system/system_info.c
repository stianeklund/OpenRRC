/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "system/system_info.h"
#include "util/fmt.h"

#include <string.h>

enum { BOOTLOADER_LEGACY_MAJOR = 1, BOOTLOADER_LEGACY_MINOR = 7 };

unsigned system_info_version_number(uint8_t hw_revision)
{
    return (unsigned)hw_revision - 1u; /* revision 0 (no resistor fitted) shows as 4294967295 in v2.95 */
}

size_t system_info_format_uptime(uint32_t seconds, char *out, size_t cap)
{
    const bool days = seconds >= 86400u;
    const unsigned big = seconds / (days ? 86400u : 3600u);
    const unsigned small = days ? seconds / 3600u % 24u : seconds / 60u % 60u;
    const char *big_name = days ? "day" : "hour", *small_name = days ? "hour" : "minute";
    int n = 0;

    if (seconds < 60u)
        n = fmt_snprintf(out, cap, "less than a minute");
    else if (big == 0)
        n = fmt_snprintf(out, cap, "%u %s%s", small, small_name, small == 1 ? "" : "s");
    else
        n = fmt_snprintf(out, cap, "%u %s%s, %u %s%s", big, big_name, big == 1 ? "" : "s", small, small_name, small == 1 ? "" : "s");
    return n > 0 ? (size_t)n : 0;
}

unsigned system_info_bootloader_version(const struct system_info_data *d, uint8_t *major, uint8_t *minor)
{
    if (!d->bootloader_magic_ok) {
        *major = BOOTLOADER_LEGACY_MAJOR;
        *minor = BOOTLOADER_LEGACY_MINOR;
        return 1;
    }
    *major = (uint8_t)(d->bootloader_word >> 8);
    *minor = (uint8_t)d->bootloader_word;
    return 2;
}

size_t system_info_format_bootloader(const struct system_info_data *d, char *out, size_t cap)
{
    const int n = d->bootloader_magic_ok
                      ? fmt_snprintf(out, cap, "%u.%u", (unsigned)((d->bootloader_word >> 8) & 0xffu),
                                 (unsigned)(d->bootloader_word & 0xffu))
                      : fmt_snprintf(out, cap, "<= 1.7");
    return n > 0 ? (size_t)n : 0;
}

static bool has_openrrc_build(const struct system_info_data *d)
{
    return d->openrrc_build != NULL && d->openrrc_build[0] != '\0';
}

static const char *product_name(const struct system_info_data *d)
{
    return d->mini_variant ? "1258 K3/0 Mini" : "1258";
}

/* "148 bytes", "66.2 KB" (KB = 1024 bytes, cut to one decimal: free memory is never shown too large). */
static void format_bytes(uint32_t n, char *out, size_t cap)
{
    if (n < 1024u)
        fmt_snprintf(out, cap, "%lu bytes", (unsigned long)n);
    else
        fmt_snprintf(out, cap, "%lu.%lu KB", (unsigned long)(n / 1024u), (unsigned long)(n % 1024u * 10u / 1024u));
}

/* "66.2 KB free of 495.8 KB" */
static void format_free(uint32_t used, uint32_t size, char *out, size_t cap)
{
    char left[20], total[20];

    format_bytes(used < size ? size - used : 0, left, sizeof left);
    format_bytes(size, total, sizeof total);
    fmt_snprintf(out, cap, "%s free of %s", left, total);
}

/* OpenRRC's own layout (console `v` and the boot banner), not that of v2.95: lowercase labels in one column, plain ASCII, under 64
 * columns, no vendor name and no closing rule. The rows of the web Info table and the settings export are system_info_rows. */
size_t system_info_console_report(const struct system_info_data *d, char *out, size_t cap)
{
    char bootloader[16];
    char build[SYSTEM_INFO_ROW_VALUE_MAX + 4] = "";
    char rom[40], ram[40], eth[40], usb[40], battery[40];
    const uint32_t s = d->uptime_seconds;

    system_info_format_bootloader(d, bootloader, sizeof(bootloader));
    if (has_openrrc_build(d))
        fmt_snprintf(build, sizeof(build), " (%s)", d->openrrc_build);
    format_free(d->rom_used, SYSTEM_INFO_FLASH_SIZE, rom, sizeof rom);
    format_free(d->ram_used, SYSTEM_INFO_RAM_SIZE, ram, sizeof ram);
    format_free(d->eth_ram_used, SYSTEM_INFO_ETH_RAM_SIZE, eth, sizeof eth);
    format_free(d->usb_ram_used, SYSTEM_INFO_USB_RAM_SIZE, usb, sizeof usb);
    format_free(d->battery_ram_used, SYSTEM_INFO_BATTERY_RAM_SIZE, battery, sizeof battery);
    const int n = fmt_snprintf(out, cap,
                           "product      RRC-%s%s, hw revision %d\n"
                           "firmware     OpenRRC %u.%u%s\n"
                           "built        %s, gcc %s\n"
                           "bootloader   %s\n"
                           "flash        %s\n"
                           "main ram     %s (stacks included)\n"
                           "eth ram      %s\n"
                           "usb ram      %s\n"
                           "battery ram  %s\n"
                           "reset        source %x, watchdog mode %x\n"
                           "uptime       %ud %02u:%02u:%02u\n",
                           product_name(d), d->hw_revision >= 4 ? " MkII" : "", (int)d->hw_revision,
                           (unsigned)d->sw_major, (unsigned)d->sw_minor, build, d->build_stamp, d->compiler, bootloader,
                           rom, ram, eth, usb, battery, (unsigned)d->reset_source,
                           (unsigned)d->wdt_mode, (unsigned)(s / 86400u), (unsigned)((s / 3600u) % 24u),
                           (unsigned)((s / 60u) % 60u), (unsigned)(s % 60u));
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

/* OpenRRC's own layout (sys menu key 0), plain ASCII under 64 columns. Headroom is how far each stack's deepest use since boot
 * stayed above the memory below it: the free area (or heap break) for the sys stack, the sys stack top for the irq stack. */
size_t system_info_memory_map(const struct system_memory_map *m, char *out, size_t cap)
{
    const int n = fmt_snprintf(out, cap,
                           "region       start     end         bytes\n"
                           "rom          %08x  %08x%9u\n"
                           "ram data     %08x  %08x%9u\n"
                           "sys stack    %08x  %08x%9u\n"
                           "irq stack    %08x  %08x%9u\n"
                           "headroom     sys stack %u, irq stack %u\n"
                           "heap         %d largest free block\n",
                           0u, (unsigned)m->rom_end, (unsigned)m->rom_end,
                           (unsigned)m->ram_start, (unsigned)m->ram_end, (unsigned)(m->ram_end - m->ram_start),
                           (unsigned)m->sys_stack_low, (unsigned)m->sys_stack_top, (unsigned)(m->sys_stack_top - m->sys_stack_low),
                           (unsigned)m->irq_stack_low, (unsigned)m->irq_stack_top, (unsigned)(m->irq_stack_top - m->irq_stack_low),
                           (unsigned)(m->sys_stack_low - m->free_start), (unsigned)(m->irq_stack_low - m->sys_stack_top),
                           (int)m->heap_max_block);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

static const char *const ROW_NAMES[SYSTEM_INFO_FIELD_COUNT] = {
    "Firmware", "Product", "PID", "Version", "Hardware revision", "Firmware version", "Bootloader", "Compiler",
    "Build timestamp", "OpenRRC build", "Program flash", "Main RAM", "Ethernet RAM", "USB RAM", "Battery RAM", "Reset source",
    "Last watchdog reset", "Uptime", "", "Serial number", "MAC address", "IP address", "Netmask", "Gateway", "DNS",
    "Wi-Fi network", "HTTP port",
};

static void copy_value(char *out, const char *value)
{
    fmt_snprintf(out, SYSTEM_INFO_ROW_VALUE_MAX, "%s", value != NULL ? value : "");
}

static void ip_value(char *out, const uint8_t ip[4])
{
    fmt_snprintf(out, SYSTEM_INFO_ROW_VALUE_MAX, "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
}

bool system_info_row(const struct system_info_data *d, enum system_info_field field, struct system_info_row *row)
{
    char *v = row->value;
    const size_t cap = sizeof row->value;

    if ((unsigned)field >= SYSTEM_INFO_FIELD_COUNT || (field == SYSTEM_INFO_OPENRRC && !has_openrrc_build(d)))
        return false;
    row->name = ROW_NAMES[field];
    switch (field) {
    case SYSTEM_INFO_FIRMWARE: copy_value(v, "OpenRRC"); break;
    case SYSTEM_INFO_PRODUCT: copy_value(v, product_name(d)); break;
    case SYSTEM_INFO_PID: fmt_snprintf(v, cap, "%lu", (unsigned long)d->product_id); break;
    case SYSTEM_INFO_VERSION: fmt_snprintf(v, cap, "%d", (int)system_info_version_number(d->hw_revision)); break;
    case SYSTEM_INFO_HW: fmt_snprintf(v, cap, "%d", (int)d->hw_revision); break;
    case SYSTEM_INFO_SOFTWARE: fmt_snprintf(v, cap, "%u.%u", (unsigned)d->sw_major, (unsigned)d->sw_minor); break;
    case SYSTEM_INFO_BOOTLOADER: system_info_format_bootloader(d, v, cap); break;
    case SYSTEM_INFO_COMPILER: copy_value(v, d->compiler); break;
    case SYSTEM_INFO_BUILD: copy_value(v, d->build_stamp); break;
    case SYSTEM_INFO_OPENRRC: copy_value(v, d->openrrc_build); break;
    case SYSTEM_INFO_FLASH: format_free(d->rom_used, SYSTEM_INFO_FLASH_SIZE, v, cap); break;
    case SYSTEM_INFO_RAM: format_free(d->ram_used, SYSTEM_INFO_RAM_SIZE, v, cap); break;
    case SYSTEM_INFO_ETH_RAM: format_free(d->eth_ram_used, SYSTEM_INFO_ETH_RAM_SIZE, v, cap); break;
    case SYSTEM_INFO_USB_RAM: format_free(d->usb_ram_used, SYSTEM_INFO_USB_RAM_SIZE, v, cap); break;
    case SYSTEM_INFO_BATTERY_RAM: format_free(d->battery_ram_used, SYSTEM_INFO_BATTERY_RAM_SIZE, v, cap); break;
    case SYSTEM_INFO_RESET_SOURCE: fmt_snprintf(v, cap, "%x [%x]", (unsigned)d->reset_source, (unsigned)d->wdt_mode); break;
    case SYSTEM_INFO_LAST_WD_RESET: fmt_snprintf(v, cap, "%lu", (unsigned long)d->last_wd_reset_code); break;
    case SYSTEM_INFO_UPTIME: system_info_format_uptime(d->uptime_seconds, v, cap); break;
    case SYSTEM_INFO_BLANK: v[0] = '\0'; break;
    case SYSTEM_INFO_SERIAL: fmt_snprintf(v, cap, "%lu", (unsigned long)d->serial); break;
    case SYSTEM_INFO_MAC:
        fmt_snprintf(v, cap, "%02x:%02x:%02x:%02x:%02x:%02x", d->mac[0], d->mac[1], d->mac[2], d->mac[3], d->mac[4], d->mac[5]);
        break;
    case SYSTEM_INFO_IP: ip_value(v, d->ip); break;
    case SYSTEM_INFO_NETMASK: ip_value(v, d->netmask); break;
    case SYSTEM_INFO_GATEWAY: ip_value(v, d->gateway); break;
    case SYSTEM_INFO_DNS: ip_value(v, d->dns); break;
    case SYSTEM_INFO_WIFI: copy_value(v, d->wifi_network); break;
    case SYSTEM_INFO_WEB_PORT: fmt_snprintf(v, cap, "%u", (unsigned)d->web_port); break;
    default: return false;
    }
    return true;
}

size_t system_info_rows(const struct system_info_data *d, struct system_info_row *rows, size_t max)
{
    size_t count = 0;

    for (unsigned f = 0; f < SYSTEM_INFO_FIELD_COUNT && count < max; ++f)
        if (system_info_row(d, (enum system_info_field)f, &rows[count]))
            ++count;
    return count;
}

bool system_wdt_start(const struct system_wdt_hal *hal, uint32_t timeout_ms)
{
    return hal->start(hal->ctx, timeout_ms * SYSTEM_WDT_TICKS_PER_MS);
}

bool system_reset_after(const struct system_wdt_hal *hal, uint32_t delay_ms, uint32_t reason)
{
    hal->battery_write(hal->ctx, reason);
    hal->usb_quiesce(hal->ctx);
    return system_wdt_start(hal, delay_ms);
}

uint32_t system_last_reset_reason(const struct system_wdt_hal *hal)
{
    return hal->battery_read(hal->ctx);
}
