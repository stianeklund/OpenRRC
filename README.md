# OpenRRC

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/logo/openrrc-logo-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="docs/logo/openrrc-logo-light.svg">
  <img alt="OpenRRC logo" src="docs/logo/openrrc-logo-light.svg" width="238">
</picture>

**An independent, open-source firmware reimplementation for the RemoteRig RRC-1258 MkII.**

OpenRRC runs natively on the original NXP LPC2387 (ARM7TDMI-S) without hardware modifications, extending the useful
lifetime of existing RRC-1258 units. It targets full compatibility with vendor firmware v2.95 and existing
installations, including SIP signaling, RTP audio, radio control, configuration storage, Setup Manager, and the web and
Telnet interfaces.

Beyond preserving existing functionality, OpenRRC provides a readable, maintainable, community-driven codebase for bug
fixes, modernized network services, usability improvements, and new capabilities.

## Web interface

The built-in web interface follows your browser's light or dark theme, runs completely offline with system fonts, and
uses minimal JavaScript. The previews below show the Status page with sample data.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/web-status-dark.png">
  <img alt="OpenRRC Status page showing the navigation menu and connection status" src="docs/screenshots/web-status-light.png">
</picture>

[Light screenshot](docs/screenshots/web-status-light.png) · [Dark screenshot](docs/screenshots/web-status-dark.png)

## Development status

> **Active development.** Most core features have been tested on original RRC-1258 hardware, though not yet extensively.
> OpenRRC is not yet recommended for unattended production use.

**Tested on hardware (limited testing so far):**

- Firmware boot, Ethernet connectivity, and persistent configuration storage
- Web and Telnet interfaces
- End-to-end SIP/VoIP calls
- Bidirectional audio (radio audio, microphone audio, and most audio codecs)
- PTT and CW keying
- All COM ports

**Needs broader testing:**

- Extended real-world operation across all program modes and remaining codecs
- Hardware revisions and bootloaders beyond those listed under [How to install](#how-to-install)
- Wi-Fi module operation and board-specific paths on revision 5 (codec, USB power sense)
- Running a Radio unit as a Control unit (or vice versa) via role switching

## New features and improvements

### New features

- **Program mode 20 ("Kenwood CAT controller"):** Runs the TS-590 twin link (mode 18) without twin emulation, for a CAT
  controller such as ARCI at the control end. CAT passes unchanged by default, with an optional filter and selectable
  reply pass-through groups configured on the **CAT controller** web page or console radio menu. Requires OpenRRC on
  both units; stock v2.95 ignores mode 20 until changed back. Program mode 18 is unchanged from v2.95.
- **Audio stream off option:** Disables active audio streaming while keeping RTP keep-alives (and PTT signaling when
  keyed) running and dropping received peer audio—useful for digital modes whose audio does not go through the RRC link.
  Available in any program mode from the **Audio** web page or console radio menu.
- **Receive playout options:** **Smooth playout** (on by default) keeps the audio timing when a packet is lost and
  fades instead of clicking; it no longer replays a frame when the unit is briefly busy. **Loss concealment** (off by
  default) fills short gaps with quiet noise. **Adaptive delay** (off by default) starts at the configured jitter delay
  and follows the link: it raises the delay after late packets or an underrun, lowers it again when the link is calm,
  and corrects clock drift between the units by dropping or repeating a packet. The PTT release hold then covers the
  highest delay. Receive side only: nothing sent changes. On the **Audio** web page under Receive playout, or the console
  audio menu (`p`, `n`, `j`; `r` shows the receive statistics). Each unit sets its own; they apply from the next call.
- **Expanded Dynamic DNS setup:** Adds web UI fields for custom update and IP-check servers (previously
  serial-console-only), plus JavaScript presets for RemoteRig, No-IP, and Dynu (credentials and hostname must still be
  entered). Debug output never logs account names, passwords, or Authorization headers. Requests use User-Agent
  `OpenRRC - RRC-1258 - <version>`, and DNS status checks fall back to `example.com` when no SIP contact name is set.
  Note that DDNS updates use unencrypted HTTP, and provider compatibility has not been verified with real accounts.
- **Web UI Device role setting:** Replaces the legacy `/setrrcdevice` GET URL with a **Device role** setting (on the Radio page) for
  configured primary web admins (requires JavaScript and writable settings) to switch between Radio and Control across
  all profiles without resetting defaults. This preserves existing stock functionality; whether a Radio hardware box can
  operate as a Control box (or vice versa) has not been tested.
- **Version and build identification:** Reports firmware version `3.0` (in Setup Manager, discovery replies, the web
  Info page, and the system report) while keeping the settings layout version at `2.95` so settings and backups move
  freely between OpenRRC and stock firmware. Shows real build timestamps, `Firmware: OpenRRC`, and the git commit hash
  (`-dirty` when built from uncommitted changes).

### Reliability and security improvements

None of these changes affect compatibility with stock units:

- **Protocol and I/O hardening:** Stricter bounds and input validation across RTP, STUN, radio control, USB/HID,
  serial/UART, and audio tones prevent stale-buffer reads, buffer overruns, jitter-queue corruption, truncated long
  frames, and UART ring hangs. STUN uses random transaction IDs, RFC 3489 change-request bits, and compares both address
  and port.
- **Web and service hardening:** Concurrent uploads are rejected cleanly, frame requests wait for a free page buffer, and
  legacy vendor service routes are not served (reset a lost web login from the serial console setup
  instead).
- **Audio and clock:** Cleaner computed tone generation without interpolation distortion, and a 6-hour SNTP sync
  interval.
- **Stock SIP compatibility:** Received SIP messages intentionally retain stock parsing quirks (such as ignoring the
  Request-URI) so stock peers interoperate reliably.

## Roadmap and future ideas

These are current priorities and ideas under consideration (not committed milestones):

- **Broader hardware and mode validation:** Testing remaining program modes, audio codecs, Wi-Fi, and additional
  hardware revisions and bootloaders.
- **On-chip codec DSP and audio:** Exposing the Wolfson WM8510/WM8985 hardware DSP features (ALC, noise gate, notch
  filter, limiter, and EQ on the WM8985) and exploring wideband G.722 for OpenRRC-to-OpenRRC links.
- **Modernized networking:** Upgrading lwIP for IPv6, mDNS, and maintained network services.
- **Single-box workflows:** Using a radio-side unit directly without a paired control unit (such as TCP CAT control and
  network WinKeyer), along with lightweight status APIs and external I/O automation.

## How to install

### Before you start

- **Check your bootloader:** OpenRRC targets bootloader **V1.14** and is compatible with **V1.5**. Do not install on other
  bootloader versions.
- **Back up your settings** (`/exportBin`) **including passwords** before upgrading.
- **Set COM1 mode to `0` (`Inactive`) in every profile:** This is crucial: any other mode disables the bootloader's serial
  console and prevents XMODEM flashing or recovery.
- **Untested hardware revisions:** Start with the read-only image (`OpenRRC-<version>-<commit>-ro.img`), which never
  writes to serial flash.

### Flashing the firmware

- **Option 1: XMODEM over COM1 (recommended):** Reliable and safe, and works even if you ever need to recover. With
  **COM1 mode set to `0` (`Inactive`)**, connect to COM1 at **38400 8N1**, reset the unit, press `X` within the
  5-second startup window, and send the `.img` file over XMODEM.
- **Option 2: Web interface:** Upload the `.img` file from the unit's **Firmware** page, just like a stock firmware
  update. The unit restarts automatically once the upgrade completes.
- **Rolling back:** Flash a stock vendor firmware `.img` the same way via XMODEM or the web interface.

Safety reminders:

- **Never** upload a bootloader file (image type `0x24`), and never run console command `f 9`.
- With a radio connected, test PTT on a dummy load first.

### Tested hardware

| Hardware revision | PCB | Codec | Bootloader | Role |
|---|---|---|---|---|
| 8 | 1258B-9 | WM8985 | V1.14 | Radio |
| 5 | 1258B-3 | WM8510 (no Wi-Fi module) | V1.5 | Control |

Audio and board-specific paths (codec, USB power sense) have less testing on revision 5 than on revision 8.

### Upgrade and compatibility notes

- **RemoteRig DDNS:** Existing account details stored on the unit continue working after upgrading, but OpenRRC cannot
  auto-provision or regenerate RemoteRig DDNS accounts. If those values are lost (factory defaults or restoring a backup
  saved without passwords), they cannot be filled in automatically. Save a backup with passwords before upgrading.
- **Yaesu twin S-meter (mode 10 — FT-450/950/2000/5000/9000):** Uses Hamlib calibration curves, so local S-meter needle
  deflection may differ slightly from stock.
- **Fallback MAC address:** Units without a valid factory MAC default to the locally administered address
  `02:00:00:00:00:00`. Valid factory MAC addresses are never changed.

## Independence and interoperability

OpenRRC is an independent interoperability project. It is not affiliated with, endorsed by, or sponsored by Microbit or
RemoteRig. Development is undertaken for interoperability purposes, with reference to Articles 5(3) and 6 of EU
Directive 2009/24/EC.

The interfaces of vendor firmware v2.95 (network protocols, settings and backup formats, and the application interface
to the bootloader) were studied separately, for interoperability, and written down as specifications. OpenRRC was
written in C from those specifications and from public documents (NXP UM10211, the codec datasheets and the RFCs).
Where another program depends on exact values (wire formats, protocol tokens, the settings image layout, the bootloader
contract), OpenRRC uses the same values. This repository contains no vendor code or firmware images.

Product names and trademarks identify the hardware and software targeted for compatibility. Some protocol-level
identifiers, such as the SDP session name, are retained where necessary for interoperability.

## Repository layout

| Path | Contents |
|---|---|
| `src/sip`, `src/rtp` | SIP dialect (parser, builder, session, digest auth), RTP with jitter buffer |
| `src/audio` | Audio codings, DSP (A-law, L12/L16, IMA ADPCM), mixer, tones |
| `src/radio`, `src/keyer`, `src/winkeyer` | Radio control channel, program modes 0-19 of v2.95 and OpenRRC mode 20, Kenwood keyer, WinKeyer |
| `src/serial`, `src/usb`, `src/io` | COM ports, USB CDC/HID, external I/O, timers, RTC |
| `src/net` | IP stack glue, TCP routing, Telnet, DNS, DynDNS, STUN, SNTP, ping, discovery, Ethernet PHY and Wi-Fi drivers |
| `src/web` | HTTP server, web pages and forms, status page, settings import/export, embedded style sheets (`ui/`), generated assets ([design guide](docs/web_design.md)) |
| `src/settings`, `src/system` | Settings image, profiles, migration, firmware image staging |
| `src/app` | Main loop, console menus, wiring of all modules |
| `src/port/lpc2387` | LPC2387 port: startup, drivers, lwIP 1.2 glue, build scripts; `boot/` (replacement bootloader, never flashed) |
| `src/bootloader` | Host-testable parts of the replacement bootloader |
| `test` | Host unit tests (one suite per module) |
| `tools` | Image wrapper (`mkimage.py`), bootloader image (`mkboot.py`), logo and web asset generators, lwIP download (`get_lwip.sh`), TS-590 twin link simulator (`twin_sim`) |

The protocol and application code has no hardware or OS calls. Each module talks to the platform through a small HAL
struct, so it builds and runs in tests on a PC.

## Building

### Host tests

```sh
CC=clang cmake -S . -B build/linux
cmake --build build/linux -j8
(cd build/linux && ctest)
```

Build with Clang on Linux/PC (GCC Debug builds currently trip `-Wformat-truncation` under `-Werror`). Public builds run
the standalone unit test suites automatically; suites that need optional reference vectors, which are not part of this
repository, are skipped.

### LPC2387 image

The ARM port requires GNU Tools for ARM Embedded **4.6-2012-q4-update** (`gcc-arm-none-eabi-4_6-2012q4-20121016.tar.bz2`,
Linux binaries) and lwIP **1.2.0** under Linux or WSL.

```sh
sh tools/get_lwip.sh                                 # downloads lwIP 1.2.0 to third_party/lwip-1.2.0 (SHA-256 checked)
# unpack the toolchain to third_party/gcc-arm-none-eabi-4_6-2012q4, or set TOOLCHAIN=<path>
sh src/port/lpc2387/build.sh                         # build/port-lpc2387/OpenRRC-<version>-<commit>.{elf,bin,img,map}
SPI_FLASH_READONLY=1 sh src/port/lpc2387/build.sh    # OpenRRC-<version>-<commit>-ro.*: never writes serial flash
```

- The default build is read-write (no suffix), tested on both revisions above. Use the read-only build
  (`SPI_FLASH_READONLY=1`, `-ro` suffix) when trying an untested hardware revision.
- `<version>` comes from `src/util/firmware_version.h` (`3.0`); `<commit>` is the short git hash (`-dirty` if tracked
  files differ). Install only the `.img` file (`.bin` is raw; `.elf` and `.map` are for debugging and contain local
  build paths).
- Builds are reproducible from the commit timestamp (or `BUILD_TIMESTAMP`); dirty trees use the current time.
- Override defaults with `TOOLCHAIN` and `LWIP_DIR` (set `LWIP_DIR=""` to build without networking).

## License

OpenRRC is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as
published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version. It is
distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See [LICENSE](LICENSE) for the full text.

Each source file carries `SPDX-License-Identifier: GPL-3.0-or-later`. The firmware images also contain lwIP, newlib, and
libgcc code under their own licenses. [THIRD_PARTY.md](THIRD_PARTY.md) lists them and includes the notices required for
binary distribution.

Copyright (C) 2026 Stian Eklund and OpenRRC contributors.
