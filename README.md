<h1>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/logo/openrrc-logo-dark.svg">
    <source media="(prefers-color-scheme: light)" srcset="docs/logo/openrrc-logo-light.svg">
    <img alt="OpenRRC" src="docs/logo/openrrc-logo-light.svg" width="238">
  </picture>
</h1>

**An independent, open-source firmware reimplementation for the RemoteRig RRC-1258 MkII.**

[Status](#development-status) · [Install](#how-to-install) · [Features](#new-features-and-improvements) · [Roadmap](#roadmap) · [Build](#building) · [License](#license)

OpenRRC runs natively on the original NXP LPC2387 (ARM7TDMI-S) without hardware modifications, extending the lifetime of
existing RRC-1258 units. It targets full compatibility with vendor firmware v2.95 and existing installations, including
SIP signaling, RTP audio, radio control, configuration storage, Setup Manager, and the web and Telnet interfaces.

It also gives the hardware a clean, open codebase for bug fixes, modern network services, and new features.

## Web interface

The built-in web interface follows your browser's light or dark theme, runs completely offline with system fonts, and
uses minimal JavaScript. The preview below shows the System status page with sample data.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/web-status-dark.png">
  <img alt="OpenRRC System status page showing the navigation menu and connection status" src="docs/screenshots/web-status-light.png">
</picture>

[Light screenshot](docs/screenshots/web-status-light.png) · [Dark screenshot](docs/screenshots/web-status-dark.png)

## Development status

> [!NOTE]
> **Active development.** Most core features have been tested on original RRC-1258 hardware, though not yet extensively.
> OpenRRC is not yet recommended for unattended production use.

**Tested on hardware (limited so far):**

- Firmware boot, Ethernet connectivity, and persistent configuration storage
- Web and Telnet interfaces
- End-to-end SIP/VoIP calls
- Two-way audio (radio, microphone, and most codecs)
- PTT and CW keying
- All COM ports

**Needs broader testing:**

- Extended real-world operation across all program modes and remaining codecs
- Hardware revisions and bootloaders beyond the two listed below
- Wi-Fi module operation, plus revision 5 audio codec and USB power sense
- Running a Radio unit as a Control unit (or vice versa) through role switching

### Tested hardware

| Hardware revision | PCB | Codec | Bootloader | Role |
|---|---|---|---|---|
| 8 | 1258B-9 | WM8985 | V1.14 | Radio |
| 5 | 1258B-3 | WM8510 (no Wi-Fi module) | V1.5 | Control |

## How to install

### Before you start

- **Check your bootloader.** OpenRRC targets bootloader **V1.14** and is compatible with **V1.5**. Do not install it on
  other bootloader versions.
- **Back up your settings** (`/exportBin`) **including passwords** before upgrading.
- **Set COM1 mode to `0` (`Inactive`) in every profile.** Any other mode disables the bootloader's serial console and
  blocks XMODEM flashing and recovery.
- **Use the read-only image on untested hardware revisions.** The `-ro.img` build (`OpenRRC-<version>-<commit>-ro.img`)
  never writes to serial flash.

> [!CAUTION]
> **Never** upload a bootloader file (image type `0x24`), and never run console command `f 9`. When a radio is
> connected, test PTT on a dummy load first.

### Flashing the firmware

#### Option 1: XMODEM over COM1 (recommended)

XMODEM over COM1 is the safest route and also works for recovery.

1. Make sure **COM1 mode is set to `0` (`Inactive`)**.
2. Connect to COM1 at **38400 8N1**.
3. Reset the unit and press `X` within the 5-second startup window.
4. Send the `.img` file over XMODEM.

#### Option 2: Web interface

Updating through the web interface is also quite safe at this point. Open **Backup & firmware** (under **Maintenance**)
and upload the `.img` file in the **Firmware / Application** section, just like a stock update. The unit restarts
automatically when the upgrade finishes.

#### Rolling back

Flash a stock vendor firmware `.img` the same way, over XMODEM or through the web interface.

### Upgrade and compatibility notes

- **RemoteRig DDNS.** Existing account details stored on the unit keep working after you upgrade, but OpenRRC cannot
  auto-provision or regenerate RemoteRig DDNS accounts. If those values are lost (after a factory reset or restoring a
  backup saved without passwords), they cannot be filled in automatically. Save a backup with passwords before upgrading.
- **Yaesu twin S-meter (mode 10: FT-450/950/2000/5000/9000).** Uses Hamlib calibration curves, so local S-meter needle
  deflection may differ slightly from stock.
- **Fallback MAC address.** Units without a valid factory MAC default to the locally administered address
  `02:00:00:00:00:00`. Valid factory MAC addresses are left unchanged.

## New features and improvements

### New features

- **Program mode 20 ("Kenwood CAT controller").** Runs the TS-590 twin link (mode 18) without twin emulation, for a CAT
  controller such as ARCI at the control end. CAT passes unchanged by default, with an optional filter and selectable
  reply pass-through groups on the **CAT controller** web page or console radio menu. Requires OpenRRC on both units;
  stock v2.95 ignores mode 20 until changed back. Program mode 18 is unchanged from v2.95.
- **Audio stream toggle.** Turns off active audio streaming while keeping RTP keep-alives and PTT signaling active
  (incoming peer audio is dropped). Useful for digital modes whose audio does not go through the RRC link. Available in
  any program mode from the **Audio** web page or console radio menu.
- **Audio mute by CAT command (mode 20).** A CAT controller can mute and release the audio stream with `RRM1;` and
  `RRM0;`, and query it with `RRM;`. The mute ends with the call. See [the command description](docs/rrm_audio_mute.md).
- **Local sidetone source switches.** Separate on/off switches for key input (straight key, external keyer, or USB
  DTR), paddle, and WinKeyer on the **Keyer** web page (under **Sidetone**, Control unit only) and in the radio console
  menu (`k`, `p`, `w`). Setting **Sidetone Hz** to `0` still turns off all local sidetone.
- **Expanded Dynamic DNS setup.** Adds web UI fields for custom update and IP-check servers (previously
  serial-console-only), plus JavaScript presets for RemoteRig, No-IP, and Dynu (credentials and hostname must still be
  entered). Debug output never logs account names, passwords, or Authorization headers. Requests use User-Agent
  `OpenRRC - RRC-1258 - <version>`, and DNS status checks fall back to `example.com` when no SIP contact name is set.
  DDNS updates use unencrypted HTTP, and provider compatibility has not been verified with real accounts.
- **Web UI Device role setting.** Replaces the legacy `/setrrcdevice` GET URL with a **Device role** page (under
  **Maintenance**) for primary web administrators (requires JavaScript and writable settings) to switch between Radio
  and Control across all profiles without resetting defaults. See [Needs broader testing](#development-status)
  regarding untested role swaps.
- **Version and build identification.** Reports firmware version `3.0` (in Setup Manager, discovery replies, the
  **Device info** web page, and system reports) while keeping the settings layout version at `2.95` so settings and
  backups move freely between OpenRRC and stock firmware. Shows real build timestamps and the Git commit hash (`-dirty`
  when built from uncommitted changes). Settings exports include `Firmware: OpenRRC`, and the console report prints
  `firmware OpenRRC 3.0 (...)`; the **Device info** page omits the `Firmware` row because the page header already
  states it.

#### Receive playout options

On the **Audio** web page (under **Receive playout**) or the console audio menu (`p`, `n`, `j`; press `r` to view
receive statistics). Receive side only; outgoing audio is unchanged. Each unit sets its own options, and changes apply
from the next call.

| Option | Default | Behavior |
|---|---|---|
| Smooth playout | On | Keeps audio timing when a packet is lost and fades instead of clicking; no longer replays a frame when the unit is briefly busy. |
| Loss concealment | Off | Fills short gaps with quiet noise. |
| Adaptive delay | Off | Starts at the configured jitter delay and follows the link: raises delay after late packets or underruns, lowers it when the link is calm, and corrects clock drift by dropping or repeating a packet. The PTT release hold covers the highest delay. |

### Reliability and security improvements

None of these changes affect compatibility with stock units:

- **Protocol and I/O hardening.** Stricter bounds checks and input validation across RTP, STUN, radio control, USB/HID,
  serial/UART, and audio tones prevent stale-buffer reads, buffer overruns, jitter-queue corruption, truncated long
  frames, and UART ring hangs. STUN uses random transaction IDs, RFC 3489 change-request bits, and compares both address
  and port.
- **Web and service hardening.** Rejects concurrent uploads cleanly and removes legacy vendor service routes (reset a
  lost web login from the serial console instead).
- **Audio and clock.** Cleaner tone generation without interpolation distortion, and a 6-hour SNTP sync interval.
- **Stock SIP compatibility.** The SIP parser intentionally keeps stock quirks (such as ignoring the Request-URI) so
  stock peers stay compatible.

## Roadmap

Current priorities and ideas under consideration (not committed milestones):

- **Broader hardware and mode validation.** Testing remaining program modes, audio codecs, Wi-Fi, and additional
  hardware revisions and bootloaders.
- **On-chip codec DSP and audio.** Exposing the Wolfson WM8510/WM8985 hardware DSP features (ALC, noise gate, notch
  filter, limiter, and EQ on the WM8985) and exploring wideband G.722 for OpenRRC-to-OpenRRC links.
- **Upgraded network stack.** Upgrading lwIP for IPv6, mDNS, and maintained network services.
- **Single-unit workflows.** Using a radio-side unit directly without a paired control unit (such as TCP CAT control and
  network WinKeyer), along with lightweight status APIs and external I/O automation.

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
| `src/audio` | Audio codecs, DSP (A-law, L12/L16, IMA ADPCM), mixer, tones |
| `src/radio`, `src/keyer`, `src/winkeyer` | Radio control channel, v2.95 program modes 0-19 and OpenRRC mode 20, Kenwood keyer, WinKeyer |
| `src/serial`, `src/usb`, `src/io` | COM ports, USB CDC/HID, external I/O, timers, RTC |
| `src/net` | IP stack glue, TCP routing, Telnet, DNS, DynDNS, STUN, SNTP, ping, discovery, Ethernet PHY and Wi-Fi drivers |
| `src/web` | HTTP server, web pages and forms, status page, settings import/export, embedded style sheets (`ui/`), generated assets ([design guide](docs/web_design.md)) |
| `src/settings`, `src/system` | Settings image, profiles, migration, firmware image staging |
| `src/hal`, `src/util` | HAL interfaces, firmware version (`firmware_version.h`), formatting, CRC, MD5, IPv4, and string helpers |
| `src/app` | Main loop, console menus, wiring of all modules |
| `src/port/lpc2387` | LPC2387 port: startup, drivers, lwIP 1.2 glue, build scripts; `boot/` (replacement bootloader, never flashed) |
| `src/bootloader` | Host-testable parts of the replacement bootloader |
| `test` | Host unit tests (one suite per module) |
| `tools` | Image wrapper (`mkimage.py`), bootloader image (`mkboot.py`), logo and web asset generators, lwIP download (`get_lwip.sh`), TS-590 twin link simulator (`twin_sim`), web UI preview (`web_preview`) |

The protocol and application code has no direct hardware or OS calls. Each module talks to the platform through a small
HAL struct, so it can be built and tested on a PC.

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

The ARM port requires GNU Tools for ARM Embedded **4.6-2012-q4-update**
(`gcc-arm-none-eabi-4_6-2012q4-20121016.tar.bz2`, Linux binaries) and lwIP **1.2.0** under Linux or WSL.

```sh
# Download lwIP 1.2.0 to third_party/lwip-1.2.0 (SHA-256 checked)
sh tools/get_lwip.sh

# Unpack the toolchain to third_party/gcc-arm-none-eabi-4_6-2012q4,
# or set TOOLCHAIN=<path>

# Standard read-write image
sh src/port/lpc2387/build.sh

# Read-only image (never writes serial flash)
SPI_FLASH_READONLY=1 sh src/port/lpc2387/build.sh
```

- Output files are written to `build/port-lpc2387/OpenRRC-<version>-<commit>.{elf,bin,img,map}` (with an `-ro` suffix
  for read-only builds).
- The default read-write build has been tested on hardware revisions 5 and 8. Use the read-only build
  (`SPI_FLASH_READONLY=1`) when trying an untested hardware revision.
- `<version>` comes from `src/util/firmware_version.h` (`3.0`); `<commit>` is the short Git hash (`-dirty` if tracked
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
