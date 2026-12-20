#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the LPC2387 port image with GNU Tools for ARM Embedded 4.6-2012-q4-update (GCC 4.6.2 20121016, arm-none-eabi; the
# Linux binaries: run this under Linux or WSL). Not part of the host build. Output: build/port-lpc2387/OpenRRC-<version>-<build id>[-ro].{elf,bin,img,map}.
#   <version> is the firmware version (FIRMWARE_VERSION_TEXT in src/util/firmware_version.h), <build id> the short commit hash ("-dirty" when tracked files differ).
#   Default: the read-write image, no suffix. SPI_FLASH_READONLY=1 builds the read-only image, which never writes the serial flash;
#   its name ends in -ro. Use it only for a hardware variant that has not been tested with flash writes.
# Usage: sh build.sh [-Os|-O2]
# Env: TOOLCHAIN=<dir of gcc-arm-none-eabi-4_6-2012q4>, default third_party/gcc-arm-none-eabi-4_6-2012q4.
#   LWIP_DIR=<upstream lwIP 1.2.0 source root (has src/core, src/netif)>, default third_party/lwip-1.2.0 (tools/get_lwip.sh).
#   LWIP_DIR set to empty: port_lwip_absent.c is linked and the unit has no network.
#   LWIP_MEMSTATS=1: measurement image (<name>_memstats, build ID <id>-memstats) whose sys menu key 0 also prints the lwIP heap, pool
#   and memp high-water marks. Never a release image: it exists to size MEM_SIZE and the pools.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../../.." && pwd)
TOOLCHAIN=${TOOLCHAIN:-$REPO/third_party/gcc-arm-none-eabi-4_6-2012q4}
[ -x "$TOOLCHAIN/bin/arm-none-eabi-gcc" ] || { echo "build.sh: no arm-none-eabi-gcc in $TOOLCHAIN (set TOOLCHAIN, see README)" >&2; exit 2; }
PYTHON=${PYTHON:-python3}
OPT=${1:--Os}
CC=$TOOLCHAIN/bin/arm-none-eabi-gcc
OUT=$REPO/build/port-lpc2387
SPI_FLASH_READONLY=${SPI_FLASH_READONLY:-0}
if [ "$SPI_FLASH_READONLY" = "1" ]; then
    OBJ_DIR=$OUT/obj-ro
    RO_CFLAGS="-DRRC_SPI_FLASH_READONLY=1"
else
    OBJ_DIR=$OUT/obj
    RO_CFLAGS=""
fi
LWIP_MEMSTATS=${LWIP_MEMSTATS:-0}
MEMSTATS_CFLAGS=""
if [ "$LWIP_MEMSTATS" = "1" ]; then
    MEMSTATS_CFLAGS="-DPORT_LWIP_MEMSTATS=1"     # every file: the normal images contain none of the measurement code
    OBJ_DIR=$OBJ_DIR-memstats
fi
mkdir -p "$OBJ_DIR"
cd "$REPO"

CFLAGS="-mcpu=arm7tdmi-s -marm -mlittle-endian -ffreestanding -fno-common -ffunction-sections -fdata-sections \
 -fno-unwind-tables -fno-asynchronous-unwind-tables -std=gnu99 -Wall -Wextra -Isrc $OPT $RO_CFLAGS $MEMSTATS_CFLAGS"

# Build time (Unix seconds), shown as the build stamp and written to the image header. A clean tree uses the commit time,
# so two builds of one commit are byte-identical. A tree with changes to tracked files uses the current time, since the
# commit time would be older than the code. BUILD_TIMESTAMP can be set from outside.
if [ -z "${BUILD_TIMESTAMP:-}" ]; then
    if [ -n "$(git status --porcelain --untracked-files=no 2>/dev/null)" ]; then
        BUILD_TIMESTAMP=$(date +%s)
    else
        BUILD_TIMESTAMP=$(git log -1 --format=%ct HEAD 2>/dev/null || date +%s)
    fi
fi

# Derive the __DATE__ " " __TIME__ style stamp ("Dec 19 2026 14:02:11", Europe/Stockholm) from BUILD_TIMESTAMP.
BUILD_STAMP=$($PYTHON -I -c '
import datetime, sys
ts = int(sys.argv[1], 0)
try:
    from zoneinfo import ZoneInfo
    tz = ZoneInfo("Europe/Stockholm")
except Exception:
    tz = datetime.timezone(datetime.timedelta(hours=2))
t = datetime.datetime.fromtimestamp(ts, tz)
m = ("Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec")
print(f"{m[t.month-1]} {t.day:2d} {t.year:04d} {t.hour:02d}:{t.minute:02d}:{t.second:02d}")
' "$BUILD_TIMESTAMP")

# OpenRRC build ID: short commit hash, "-dirty" when tracked files differ from it (untracked files do not count).
# The same commit always gives the same ID, so images stay reproducible. OPENRRC_BUILD can be set from outside.
if [ -z "${OPENRRC_BUILD:-}" ]; then
    OPENRRC_BUILD=$(git rev-parse --short=7 HEAD 2>/dev/null || echo unknown)
    if [ "$OPENRRC_BUILD" != unknown ] && [ -n "$(git status --porcelain --untracked-files=no 2>/dev/null)" ]; then
        OPENRRC_BUILD="$OPENRRC_BUILD-dirty"
    fi
fi
if [ "$LWIP_MEMSTATS" = "1" ]; then
    OPENRRC_BUILD="$OPENRRC_BUILD-memstats"
fi
case "$OPENRRC_BUILD" in
    *[!0-9A-Za-z._-]*|'') echo "build.sh: OPENRRC_BUILD may hold only letters, digits, '.', '_' and '-'" >&2; exit 2 ;;
esac

# Firmware version for the file names: the one the unit reports (src/util/firmware_version.h), so there is one place to change it.
VERSION=$(sed -n 's/^#define FIRMWARE_VERSION_TEXT "\([0-9][0-9.]*\)".*/\1/p' "$REPO/src/util/firmware_version.h" | head -n 1)
[ -n "$VERSION" ] || { echo "build.sh: no FIRMWARE_VERSION_TEXT in src/util/firmware_version.h" >&2; exit 2; }
NAME=OpenRRC-$VERSION-$OPENRRC_BUILD
[ "$SPI_FLASH_READONLY" != "1" ] || NAME=$NAME-ro

# lwIP is a library: upstream sources, compiled with the port's lwipopts.h/arch headers (src/port/lpc2387/lwip_port).
if [ -z "${LWIP_DIR+set}" ]; then
    LWIP_DIR=$REPO/third_party/lwip-1.2.0
    [ -d "$LWIP_DIR/src/core" ] || { echo "build.sh: no lwIP in $LWIP_DIR (run sh tools/get_lwip.sh, or set LWIP_DIR; empty = no network)" >&2; exit 2; }
fi
PORT_C=$(ls src/port/lpc2387/*.c | grep -v 'port_lwip')
LWIP_C=""
LWIP_CFLAGS=""
if [ -n "$LWIP_DIR" ]; then
    PORT_C="$PORT_C src/port/lpc2387/port_lwip.c src/port/lpc2387/port_lwip_tcp.c"
    LWIP_CFLAGS="-Isrc/port/lpc2387/lwip_port -I$LWIP_DIR/src/include -I$LWIP_DIR/src/include/ipv4"
    LWIP_C="$(ls "$LWIP_DIR"/src/core/*.c "$LWIP_DIR"/src/core/ipv4/*.c "$LWIP_DIR"/src/netif/etharp.c | grep -v -e igmp -e autoip -e snmp -e sys.c -e inet6.c -e ip_frag.c)"
else
    [ "$LWIP_MEMSTATS" != "1" ] || { echo "build.sh: LWIP_MEMSTATS=1 needs the lwIP sources (LWIP_DIR)" >&2; exit 2; }
    PORT_C="$PORT_C src/port/lpc2387/port_lwip_absent.c"
fi

OBJS=""
for f in $(sed 's/\r$//' src/port/lpc2387/core_sources.txt) $PORT_C $LWIP_C src/port/lpc2387/startup.S; do
    o="$OBJ_DIR/$(echo "$f" | tr '/:' '__').o"
    case "$f" in
    # lwIP 1.2.0 reads addresses through casts to another struct type (etharp.c, struct ip_addr2), which breaks the strict
    # aliasing rule that -Os enables; -w hides the warning, so the rule is turned off for the library.
    "$LWIP_DIR"/*) $CC $CFLAGS $LWIP_CFLAGS -fno-strict-aliasing -w -c "$f" -o "$o" ;;
    */port_lwip.c|*/port_lwip_tcp.c) $CC $CFLAGS $LWIP_CFLAGS -c "$f" -o "$o" ;;
    */port_web.c) $CC $CFLAGS "-DPORT_BUILD_STAMP=\"$BUILD_STAMP\"" "-DPORT_OPENRRC_BUILD=\"$OPENRRC_BUILD\"" -c "$f" -o "$o" ;;
    *) $CC $CFLAGS -c "$f" -o "$o" ;;
    esac
    OBJS="$OBJS $o"
done

$CC -mcpu=arm7tdmi-s -nostartfiles -Wl,--gc-sections -Wl,-Map,"$OUT/${NAME}.map" -T src/port/lpc2387/rrc_lpc2387.ld \
    -o "$OUT/${NAME}.elf" $OBJS -Wl,--start-group -lc -lgcc -lnosys -Wl,--end-group
$TOOLCHAIN/bin/arm-none-eabi-objcopy -O binary "$OUT/${NAME}.elf" "$OUT/${NAME}.bin"
$PYTHON -I tools/mkimage.py "$OUT/${NAME}.bin" "$OUT/${NAME}.img" --timestamp "$BUILD_TIMESTAMP"
$TOOLCHAIN/bin/arm-none-eabi-size "$OUT/${NAME}.elf"
