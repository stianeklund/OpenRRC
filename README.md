<h1>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/logo/openrrc-logo-dark.svg">
    <source media="(prefers-color-scheme: light)" srcset="docs/logo/openrrc-logo-light.svg">
    <img alt="OpenRRC" src="docs/logo/openrrc-logo-light.svg" width="238">
  </picture>
</h1>

**Independent, open-source firmware for the RemoteRig RRC-1258 MkII.**

[Status](#development-status) · [Install](#how-to-install) · [Features](#new-features-and-improvements) · [Roadmap](#roadmap) · [Build](#building) · [License](#license)

OpenRRC replaces the vendor firmware on the RRC-1258 MkII. It runs on the original hardware, with no modifications, so
existing units can stay in use longer. The goal is full compatibility with vendor firmware v2.95 and existing
installations. That includes SIP calls, RTP audio, radio control, stored settings, Setup Manager, and the web and Telnet
interfaces.

Because the source code is open, bugs can be fixed and new features can be added.

In this document, "stock" means the original vendor firmware. The **Radio unit** is the RRC at the radio, and the
**Control unit** is the RRC where you operate.

## Web interface

The web interface is built into the unit and works without an Internet connection. It follows your browser's light or dark
theme. The screenshot below shows the System status page with sample data.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/web-status-dark.png">
  <img alt="OpenRRC System status page showing the navigation menu and connection status" src="docs/screenshots/web-status-light.png">
</picture>

[Light screenshot](docs/screenshots/web-status-light.png) · [Dark screenshot](docs/screenshots/web-status-dark.png)

## Development status

> [!NOTE]
> **OpenRRC is under active development.** Most core features have been tested on real RRC-1258 hardware, but not
> extensively. We do not recommend it for unattended use yet.

**Tested on hardware (limited so far):**

- Startup, Ethernet, and saving settings
- Web and Telnet interfaces
- Calls between two units
- Two-way audio (radio, microphone, and most codecs)
- PTT and CW keying
- All COM ports

**Needs broader testing:**

- Everyday use in all program modes and with the remaining codecs
- Hardware revisions and bootloaders other than the two listed below
- The Wi-Fi module, and the audio codec and USB power sensing on revision 5
- Changing a Radio unit to a Control unit, or the other way around

### Tested hardware

| Hardware revision | PCB | Codec | Bootloader | Role |
|---|---|---|---|---|
| 8 | 1258B-9 | WM8985 | V1.14 | Radio |
| 5 | 1258B-3 | WM8510 (no Wi-Fi module) | V1.5 | Control |

## How to install

### Before you start

- **Check your bootloader.** OpenRRC targets bootloader **V1.14** and is compatible with **V1.5**. Do not install it on
  other bootloader versions.
- **Back up your settings.** Open `/exportBin` on the unit's web interface to download the settings file. It covers only the
  current profile, so repeat this for every profile you use. The file contains
  your passwords, so keep it private.
- **Set COM1 mode to `0` (`Inactive`) in every profile.** In any other mode, the bootloader's serial
  console is off and you cannot flash or recover the unit with XMODEM.
- **Use the read-only image on untested hardware revisions.** The `-ro.img` build (`OpenRRC-<version>-<commit>-ro.img`)
  never writes to serial flash.

> [!CAUTION]
> **Never** upload a bootloader file (image type `0x24`), and never run console command `f 9`. When a radio is
> connected, test PTT on a dummy load first.

### Flashing the firmware

#### Option 1: XMODEM over COM1 (recommended)

This is the safest method. You can also use it to recover a unit that no longer starts.

1. Make sure **COM1 mode is set to `0` (`Inactive`)**.
2. Connect to COM1 at **38400 8N1**.
3. Reset the unit and press `X` within the 5-second startup window.
4. Send the `.img` file over XMODEM.

#### Option 2: Web interface

You can also update from the web interface, just like a stock update. Open **Backup & firmware** (under **Maintenance**)
and upload the `.img` file in the **Firmware / Application** section. The unit restarts when the update is done.

#### Rolling back

To go back to the vendor firmware, install its `.img` file the same way, with XMODEM or from the web interface.

### Upgrade and compatibility notes

- **RemoteRig DDNS.** Account details already stored on the unit keep working. OpenRRC cannot create or restore a RemoteRig
  DDNS account, so if the details are lost, for example after a factory reset, you need a settings backup to get
  them back.
- **S-meter in Yaesu twin mode (mode 10: FT-450/950/2000/5000/9000).** OpenRRC uses calibration curves from Hamlib, so the
  S-meter on the local radio may read slightly differently than with stock firmware.
- **MAC address.** A unit without a valid factory MAC address uses `02:00:00:00:00:00`. Valid factory addresses are not
  changed.

## New features and improvements

### New features

- **Program mode 20, "Kenwood CAT controller".** Lets you control a remote TS-590 with a CAT controller such as ARCI
  instead of a second TS-590. It is based on the TS-590 twin mode (mode 18). CAT commands pass through unchanged by default,
  and you can turn on a filter on the **CAT controller** web page or in the console radio menu. Both units must run OpenRRC.
  Stock firmware does not support mode 20, so choose another mode if you go back to it.
- **Audio stream on/off.** Turns off the audio between the units while PTT and the connection keep working. This is useful for
  digital modes when the audio does not go through the RRC. The setting is on the **Audio** web page and in the console radio
  menu, and works in every program mode.
- **Leave the radio on after a call.** Normally the Radio unit turns the radio off when a call ends or the connection is
  lost. With this option it leaves the radio on, so you can keep using it for WSJT-X, for example. PTT is still released.
  Turn it on from the **Radio** web page of the Radio unit, or press `5` and then `s` in the console radio menu. It is
  available in program modes 1-4, 10, 12, 14-16, and 18-20. There are a few limits:
  - If the radio gets its power through OUT0, OUT1, or OUT2, it can still turn off. These outputs turn off when a call ends,
    unless they are set to On/Off. One example is a K3 with its power-on cable on an output set to Connect.
  - The radio can still turn off if your own software sends a power-off command, or if the Radio unit restarts.
  - Some radios may not turn off from the front panel while this option is on. If that happens, turn the option off first.
- **Mute the audio with a CAT command (mode 20).** A CAT controller can mute the audio with `RRM1;`, unmute it with `RRM0;`,
  and check the state with `RRM;`. The mute ends when the call ends. See [the command description](docs/rrm_audio_mute.md).
- **Choose what triggers the local sidetone.** You can turn the sidetone on or off separately for the key input (straight
  key, external keyer, or USB DTR), the paddle, and WinKeyer. The settings are on the **Keyer** web page of the Control unit
  and in the console radio menu (`k`, `p`, `w`). To turn off all local sidetone, set **Sidetone Hz** to `0`.
- **Easier Dynamic DNS setup.** You can now set custom update and IP-check servers from the web interface. Choose
  RemoteRig, No-IP, Dynu, or DuckDNS and the unit fills in the server details; you add your own login and hostname. For
  DuckDNS, the password is your token. The page also shows whether the last update worked, and if not, why. If the
  provider refuses an update, the unit waits for the check interval before it tries again. You can keep up to three DDNS setups on
  the unit and switch between them, so you can try another provider without losing the settings that work. A full
  backup holds all of them. Account names and
  passwords are never written to the log. DuckDNS has been tested with a real account; RemoteRig,
  No-IP, and Dynu have not. Please note that updates are sent over HTTP without encryption.
- **Full backup.** The **Backup & firmware** page offers two files. The **full backup** holds the settings of the current profile
  plus the OpenRRC options and the saved DDNS setups; only OpenRRC versions with this feature can import it. The **v2.95 settings
  file** (`/exportBin`) holds the settings alone and also works with stock firmware. The import takes either file, and a checkbox
  chooses whether the OpenRRC options and DDNS setups are restored too. They are shared by all profiles, so restoring them
  replaces them for every profile. Both files contain passwords. File names include the OpenRRC version and build.
- **Device role page.** Switch a unit between Radio and Control from the web interface without losing your settings. The page
  is under **Maintenance** and requires the main administrator login and JavaScript. It replaces the old `/setrrcdevice`
  address. Role changes still [need broader testing](#development-status).
- **Clear version information.** OpenRRC reports its own version, `3.1`, along with the build date and Git commit. The
  settings format is still `2.95`, so you can move settings and backups between OpenRRC and stock firmware.

#### Receive playout options

These options control how a unit plays the audio it receives. They do not change the audio it sends. Set them separately on
each unit, on the **Audio** web page under **Receive playout** or in the console audio menu (`p`, `n`, `j`). Changes take
effect on the next call. Press `r` in the audio menu to see receive statistics.

| Option | Default | What it does |
|---|---|---|
| Smooth playout | On | Keeps the audio in time when a packet is lost, and fades the audio instead of clicking. |
| Loss concealment | Off | Fills short gaps with quiet noise. |
| Adaptive delay | Off | Adjusts the delay to the connection. The delay goes up when packets arrive late and comes down when the connection is stable. It also corrects for small clock differences between the units by dropping or repeating a packet. |

### Reliability and security improvements

These changes do not affect compatibility with stock units:

- **Safer handling of incoming data.** OpenRRC checks the length and content of network, serial, and USB data more strictly.
  This prevents buffer overruns, corrupted audio queues, cut-off long frames, and serial ports that stop responding.
- **Safer web interface.** If two people upload a file at the same time, the second upload is rejected cleanly. Hidden vendor
  service pages are gone. If you lose your web login, reset it from the serial console.
- **A more accurate NAT test.** The STUN test in the serial console (`s`, then `9`) shows what type of NAT the unit is behind.
  STUN is not used for calls, the same as in the stock firmware. For calls over the internet, the router at the radio unit
  must forward the SIP, audio, and command ports.
- **Cleaner tones and regular time updates.** Tones have less distortion, and the clock syncs over SNTP every 6 hours.

## Roadmap

These are current priorities and ideas, not promises:

- **More testing.** Test the remaining program modes, audio codecs, hardware revisions, and bootloaders, as well as Wi-Fi.
- **Better audio.** Use features built into the audio chip, such as automatic level control, a noise gate, a notch filter,
  and an equalizer, depending on the hardware revision. We may also add wideband G.722 audio between OpenRRC units.
- **Newer network software.** Update lwIP to support IPv6 and mDNS.
- **Using one unit by itself.** Connect directly to the Radio unit without a Control unit, for example for CAT control over
  TCP or a network WinKeyer. We are also considering a simple status API and automation for the external inputs and outputs.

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

The protocol and application code does not access the hardware or operating system directly. Each module uses a small
hardware abstraction layer (HAL), so it can be built and tested on a PC.

## Building

### Host tests

```sh
CC=clang cmake -S . -B build/linux
cmake --build build/linux -j8
(cd build/linux && ctest)
```

Use Clang on Linux. GCC debug builds currently fail with a `-Wformat-truncation` warning, because warnings are treated as
errors. Some test suites need reference data that is not part of this repository, and they are skipped automatically.

### LPC2387 image

To build the firmware image, you need Linux or WSL, GNU Tools for ARM Embedded **4.6-2012-q4-update**
(`gcc-arm-none-eabi-4_6-2012q4-20121016.tar.bz2`, Linux binaries), and lwIP **1.2.0**.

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

- The build writes `OpenRRC-<version>-<commit>.elf`, `.bin`, `.img`, and `.map` to `build/port-lpc2387/`. Names of read-only
  builds end in `-ro`.
- Install only the `.img` file. The `.bin` file is the raw binary. The `.elf` and `.map` files are for debugging and contain
  paths from your computer.
- The standard read-write build has been tested on hardware revisions 5 and 8. For any other revision, start with the
  read-only build.
- `<version>` comes from `src/util/firmware_version.h`, and `<commit>` is the short Git hash. If you have uncommitted changes
  to tracked files, `-dirty` is added to the hash.
- Building the same commit again gives an identical image, because the build uses the commit time as its timestamp. You can
  set your own with `BUILD_TIMESTAMP`. Builds with uncommitted changes use the current time.
- To use a different toolchain or lwIP folder, set `TOOLCHAIN` or `LWIP_DIR`. Set `LWIP_DIR=""` to build without networking.

## License

OpenRRC is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as
published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version. It is
distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See [LICENSE](LICENSE) for the full text.

Each source file carries `SPDX-License-Identifier: GPL-3.0-or-later`. The firmware images also contain lwIP, newlib, and
libgcc code under their own licenses. [THIRD_PARTY.md](THIRD_PARTY.md) lists them and includes the notices required for
binary distribution.

Copyright (C) 2026 Stian Eklund and OpenRRC contributors.
