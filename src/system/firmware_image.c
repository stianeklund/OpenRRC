/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "firmware_image.h"
#include "../util/crc.h"
#include "util/fmt.h"

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | (uint32_t)p[0];
}

void fw_image_header_parse(const uint8_t raw[FW_IMAGE_HEADER_SIZE], struct fw_image_header *out)
{
    out->length = be32(raw);
    out->crc = be32(raw + 4);
    out->timestamp = be32(raw + 8);
    out->type = raw[12];
    out->subtype = raw[13];
}

uint16_t fw_image_bootloader_version(const struct fw_image_env *env)
{
    if (env->boot_magic_word != FW_IMAGE_BOOT_MAGIC)
        return FW_IMAGE_DEFAULT_BOOTLOADER_VERSION;
    return (uint16_t)(env->boot_version_word & 0xffffu);
}

static struct fw_image_result result(enum fw_image_verdict verdict, uint32_t a, uint32_t b)
{
    struct fw_image_result r = { verdict, a, b };
    return r;
}

static uint32_t payload_crc(const struct fw_image_env *env, uint32_t payload_len)
{
    uint8_t chunk[FW_IMAGE_CRC_KICK_INTERVAL];
    uint32_t crc = 0;
    for (uint32_t done = 0; done < payload_len; done += FW_IMAGE_CRC_KICK_INTERVAL) {
        uint32_t n = payload_len - done;
        if (n > FW_IMAGE_CRC_KICK_INTERVAL)
            n = FW_IMAGE_CRC_KICK_INTERVAL;
        if (env->kick_watchdog != NULL)
            env->kick_watchdog(env->ctx);
        env->read_staging(env->ctx, FW_IMAGE_HEADER_SIZE + done, chunk, n);
        crc = crc32_update(crc, chunk, n);
    }
    return crc;
}

/* Application images on hardware revision > 6 must carry the marker and a satisfiable minimum
 * bootloader version. */
static struct fw_image_result check_application_compat(const struct fw_image_env *env)
{
    uint8_t words[12];
    env->read_staging(env->ctx, FW_IMAGE_HEADER_SIZE + FW_IMAGE_MARKER_OFFSET, words, sizeof words);
    if (le32(words) != FW_IMAGE_MARKER)
        return result(FW_IMAGE_DOWNGRADE_BLOCKED, (uint32_t)env->hardware_revision - 1u, env->hardware_revision);
    uint32_t required = le32(words + 8) & 0xffffu;
    if (required > fw_image_bootloader_version(env))
        return result(FW_IMAGE_BOOTLOADER_TOO_OLD, required >> 8, required & 0xffu);
    return result(FW_IMAGE_OK, 0, 0);
}

struct fw_image_result fw_image_check_type(const struct fw_image_header *header, bool bootloader)
{
    const uint8_t expected = bootloader ? FW_IMAGE_TYPE_BOOTLOADER : FW_IMAGE_TYPE_APPLICATION;
    if (header->type != expected)
        return result(FW_IMAGE_WRONG_TYPE, header->type, expected);
    if (header->subtype != FW_IMAGE_SUBTYPE)
        return result(FW_IMAGE_WRONG_SUBTYPE, header->subtype, FW_IMAGE_SUBTYPE);
    return result(FW_IMAGE_OK, 0, 0);
}

struct fw_image_result fw_image_validate(const struct fw_image_env *env, uint32_t received_len, bool bootloader)
{
    uint8_t raw[FW_IMAGE_HEADER_SIZE];
    struct fw_image_header header;

    if (received_len <= FW_IMAGE_HEADER_SIZE)
        return result(FW_IMAGE_NO_DATA, 0, 0);
    if (received_len > FW_IMAGE_STAGING_SIZE)
        return result(FW_IMAGE_TOO_LARGE, received_len, FW_IMAGE_STAGING_SIZE);

    if (env->kick_watchdog != NULL)
        env->kick_watchdog(env->ctx);
    env->read_staging(env->ctx, 0, raw, sizeof raw);
    fw_image_header_parse(raw, &header);

    struct fw_image_result check = fw_image_check_type(&header, bootloader);
    if (check.verdict != FW_IMAGE_OK)
        return check;
    if (header.length != received_len)
        return result(FW_IMAGE_SIZE_MISMATCH, header.length, received_len);

    if (!bootloader && env->hardware_revision > FW_IMAGE_HW_REVISION_CHECKED_ABOVE) {
        if (env->kick_watchdog != NULL)
            env->kick_watchdog(env->ctx);
        struct fw_image_result compat = check_application_compat(env);
        if (compat.verdict != FW_IMAGE_OK)
            return compat;
    }

    uint32_t crc = payload_crc(env, received_len - FW_IMAGE_HEADER_SIZE);
    if (crc != header.crc)
        return result(FW_IMAGE_CRC_MISMATCH, header.crc, crc);
    return result(FW_IMAGE_OK, 0, 0);
}

size_t fw_image_describe(const struct fw_image_result *r, char *buf, size_t cap)
{
    int n;
    switch (r->verdict) {
    case FW_IMAGE_OK:
        n = fmt_snprintf(buf, cap, "%s", "OK");
        break;
    case FW_IMAGE_NO_DATA:
        n = fmt_snprintf(buf, cap, "The upload contained no firmware data.");
        break;
    case FW_IMAGE_WRONG_TYPE:
        n = fmt_snprintf(buf, cap, "Not a firmware file for this unit: type %d, expected %d.\n", (int)r->a, (int)r->b);
        break;
    case FW_IMAGE_WRONG_SUBTYPE:
        n = fmt_snprintf(buf, cap, "Wrong file subtype %d, expected %d.\n", (int)r->a, (int)r->b);
        break;
    case FW_IMAGE_SIZE_MISMATCH:
        n = fmt_snprintf(buf, cap, "File size does not match its header: header says %d bytes, received %d.\n", (int)r->a, (int)r->b);
        break;
    case FW_IMAGE_DOWNGRADE_BLOCKED:
        n = fmt_snprintf(buf, cap, "Downgrade not allowed: the file is for hardware revision %u or older, this unit is revision %u.\n", (unsigned)r->a,
                     (unsigned)r->b);
        break;
    case FW_IMAGE_BOOTLOADER_TOO_OLD:
        n = fmt_snprintf(buf, cap,
                     "Update the bootloader to version %u.%u or later before installing this firmware.\n",
                     (unsigned)r->a, (unsigned)r->b);
        break;
    case FW_IMAGE_CRC_MISMATCH:
        n = fmt_snprintf(buf, cap, "Checksum error: header CRC %08lx, computed %08lx.\n", (unsigned long)r->a,
                         (unsigned long)r->b);
        break;
    case FW_IMAGE_TOO_LARGE:
        n = fmt_snprintf(buf, cap, "The firmware file is too large.\n");
        break;
    default:
        n = 0;
        break;
    }
    return n < 0 ? 0 : (size_t)n;
}
