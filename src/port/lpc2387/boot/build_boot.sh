#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the replacement bootloader with the port toolchain (GCC 4.6.2 arm-none-eabi; run under WSL/Linux).
# Output: build/boot-lpc2387/{boot.elf,boot.map,boot_raw.bin,boot.bin}. boot.bin is the checked 0x3000-byte flash image.
# Env: TOOLCHAIN=<dir of gcc-arm-none-eabi-4_6-2012q4>, default third_party/gcc-arm-none-eabi-4_6-2012q4; PYTHON=<python3 used for mkboot.py>
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../../../.." && pwd)
TOOLCHAIN=${TOOLCHAIN:-$REPO/third_party/gcc-arm-none-eabi-4_6-2012q4}
[ -x "$TOOLCHAIN/bin/arm-none-eabi-gcc" ] || { echo "$(basename "$0"): no arm-none-eabi-gcc in $TOOLCHAIN (set TOOLCHAIN, see README)" >&2; exit 2; }
PYTHON=${PYTHON:-python3}
CC=$TOOLCHAIN/bin/arm-none-eabi-gcc
OUT=$REPO/build/boot-lpc2387
mkdir -p "$OUT"
cd "$REPO"

CFLAGS="-mcpu=arm7tdmi-s -marm -mlittle-endian -ffreestanding -fno-common -ffunction-sections -fdata-sections \
 -fno-unwind-tables -fno-asynchronous-unwind-tables -std=gnu99 -Wall -Wextra -Werror -Isrc -Os"

SRCS="src/port/lpc2387/boot/boot_vectors.S src/port/lpc2387/boot/boot_main.c src/port/lpc2387/boot/boot_board.c
 src/bootloader/boot_app_check.c src/bootloader/serial_loader.c src/bootloader/xmodem_rx.c src/bootloader/loader_staging.c
 src/bootloader/flash_map.c src/bootloader/app_install.c src/system/iap.c src/io/spi_flash.c src/util/crc.c"
# newlib and libgcc only for memset/memcpy and the division helpers; the link script refuses any .data or .bss they could bring.
$CC $CFLAGS -nostartfiles -Wl,--gc-sections -Wl,-Map,"$OUT/boot.map" -T src/port/lpc2387/boot/boot.ld \
    -o "$OUT/boot.elf" $SRCS -Wl,--start-group -lc -lgcc -Wl,--end-group
$TOOLCHAIN/bin/arm-none-eabi-objcopy -O binary --gap-fill 0xff --pad-to 0x3000 "$OUT/boot.elf" "$OUT/boot_raw.bin"
$PYTHON -I tools/mkboot.py "$OUT/boot_raw.bin" "$OUT/boot.bin"
$TOOLCHAIN/bin/arm-none-eabi-size "$OUT/boot.elf"
