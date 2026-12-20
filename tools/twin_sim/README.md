# twin_sim: the TS-590 twin link on a PC

`twin_sim` runs two copies of the program mode 18 or 20 handler (`src/radio/modes_d.c`, `--mode 18|20`), one as the
radio unit (server) and one as the control panel (client), joined in memory instead of over SIP/UDP. Each end's COM0 is
a TCP connection to a device: the server's to the radio, the client's to the controller. With it you can see what the
twin filter (mode 18) and the Kenwood CAT controller mode with its option byte (mode 20, `enum modes_d_ts590_pass`) do
to real device traffic without two RRC units and without flashing anything. Mode 18 ignores the option byte: it is
always the v2.95 filter.

What it models: the mode 18 handlers exactly as in the firmware (init sequences, polls, the translator on both ends),
and a call that comes up when the client's device answers `PS;`. What it does not: UART timing, SIP/RTP, audio, the
8 V and power-key lines, packet loss.

## Build

POSIX only. On Windows run it in WSL (with `networkingMode=Mirrored`, `127.0.0.1` reaches programs on Windows).

```sh
CC=clang cmake -S . -B build/linux && cmake --build build/linux --target twin_sim
```

## Run

```sh
build/linux/twin_sim --radio 127.0.0.1:7374 --controller 127.0.0.1:7373 --hide EX,PS
```

| Option | Meaning |
|---|---|
| `--radio HOST:PORT` | server COM0: the TS-590 or a ts590emu (default `127.0.0.1:7374`) |
| `--controller HOST:PORT` | client COM0: ARCI, a second TS-590 or a ts590emu (default `127.0.0.1:7373`) |
| `--mode 18\|20` | program mode of both ends (default 18) |
| `--pass XX`, `--server-pass XX`, `--client-pass XX` | mode 20 option value at start (hex): 00 unchanged CAT, 40 the mode 18 filter, 40 + groups |
| `--com1 HOST:PORT` | also send the server's raw COM1 copy (server COM1 mode 7, client COM1 mode 7) there |
| `--hide SM,PS` | leave these commands out of the trace (still counted) |
| `--quiet` | no trace, only statistics and commands |
| `-v`, `-v -v` | handler debug, then trace log lines |
| `--seconds N` | stop after N seconds and print the statistics |

The tool opens the TCP connections itself and reconnects every 2 s. A device that listens on TCP (ts590emu) needs
nothing else; free it from other clients first (VSPE bridges on the same port). A serial device (ARCI, a real
TS-590) goes through a bridge that listens on TCP: VSPE "TCP Server", `ser2net`, or
`socat TCP-LISTEN:7373,reuseaddr FILE:/dev/ttyUSB0,raw,b57600`.

## Commands while it runs

```
p XX     option XX on both ends          ps XX / pc XX   server / client only
r TEXT   inject TEXT as if the radio sent it (e.g. r SM00020;)
c TEXT   inject TEXT as if the controller sent it (e.g. c IF;)
s        statistics    z  zero statistics    t  trace on/off
h        hang up (the client calls again)     q  quit
```

Mode 20 option bits: `40` filter (the mode 18 twin filter), and with it the groups `01` s-meter, `02` rf gain,
`04` status, `08` read-only, `10` queries, `20` errors (`7F` all). Without `40` the groups do nothing and CAT passes
unchanged. On a unit the same value is set in the console radio menu (`r`, then `a`..`g`, `9`, `0`) or on the web page
"CAT controller" (shown in program mode 20).

## Reading the output

Trace lines name the point a frame passed:

```
radio  > server   read from the radio          ctrl   > client   read from the controller
server > net      sent on after the filter     client > net      sent on after the filter
client > ctrl     written to the controller    server > radio    written to the radio
```

A frame that appears at `radio > server` but not at `server > net` was dropped by the server's filter; one that
reaches `server > net` but not `client > ctrl` was dropped or rewritten by the client (the S-meter becomes `RGnnn;`
in mode 18). The `s` table counts the same points per command. The `client > ctrl` and `server > radio`
columns also hold each end's own traffic (init queries, `PS;`, `SM0;` polls).
