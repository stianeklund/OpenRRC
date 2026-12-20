#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""cat_tap: log the CAT traffic between an RRC and a radio, one frame per line, both directions.

Put it between a serial-to-TCP bridge (VSPE "TCP client", ser2net, socat) and a TCP radio (ts590emu), or any other
pair of TCP endpoints:

    RRC COM port -> bridge -> cat_tap (listens on --listen) -> radio (--target)

    python3 tools/twin_sim/cat_tap.py --listen 7375 --target 127.0.0.1:7374
    python3 tools/twin_sim/cat_tap.py --listen 7375 --target 127.0.0.1:7374 --hide SM,PS --log radio_side.log

Lines look like
    17:40:02.370  rrc   > radio  FR1;
    17:40:02.371  radio > rrc    FR1;FT1;...
Frames are split at ';'. Bytes are passed through unchanged and without delay.
"""
import argparse
import datetime
import select
import socket
import sys


def stamp():
    return datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]


def show(frame):
    return "".join(chr(b) if 0x20 <= b < 0x7f else f"<{b:02X}>" for b in frame)


class Splitter:
    def __init__(self, label, hide, out):
        self.label, self.hide, self.out, self.buf = label, hide, out, b""

    def feed(self, data):
        self.buf += data
        while b";" in self.buf:
            frame, self.buf = self.buf.split(b";", 1)
            frame += b";"
            if frame[:2].decode(errors="replace").upper() in self.hide:
                continue
            line = f"{stamp()}  {self.label}  {show(frame)}"
            for o in self.out:
                print(line, file=o, flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--listen", type=int, default=7375, help="port the bridge connects to (default 7375)")
    ap.add_argument("--bind", default="127.0.0.1")
    ap.add_argument("--target", default="127.0.0.1:7374", help="radio HOST:PORT (default 127.0.0.1:7374)")
    ap.add_argument("--hide", default="", help="comma list of command prefixes to leave out (e.g. SM,PS)")
    ap.add_argument("--log", help="also write the lines to this file")
    args = ap.parse_args()

    hide = {h.strip().upper() for h in args.hide.split(",") if h.strip()}
    out = [sys.stdout]
    if args.log:
        out.append(open(args.log, "a", encoding="utf-8"))
    host, port = args.target.rsplit(":", 1)

    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((args.bind, args.listen))
    srv.listen(1)
    print(f"{stamp()}  cat_tap: waiting on {args.bind}:{args.listen}, radio {host}:{port}", flush=True)
    while True:
        rrc, peer = srv.accept()
        try:
            radio = socket.create_connection((host, int(port)), timeout=5)
        except OSError as e:
            print(f"{stamp()}  cat_tap: radio {host}:{port} not reachable ({e})", flush=True)
            rrc.close()
            continue
        for s in (rrc, radio):
            s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            s.settimeout(None)
        print(f"{stamp()}  cat_tap: bridge {peer[0]}:{peer[1]} connected, radio connected", flush=True)
        to_radio = Splitter("rrc   > radio", hide, out)
        to_rrc = Splitter("radio > rrc  ", hide, out)
        pairs = {rrc: (radio, to_radio), radio: (rrc, to_rrc)}
        try:
            while True:
                ready, _, _ = select.select(list(pairs), [], [])
                for s in ready:
                    data = s.recv(4096)
                    if not data:
                        raise ConnectionError("closed by " + ("bridge" if s is rrc else "radio"))
                    dst, split = pairs[s]
                    dst.sendall(data)
                    split.feed(data)
        except (OSError, ConnectionError) as e:
            print(f"{stamp()}  cat_tap: {e}; waiting for the bridge again", flush=True)
        finally:
            rrc.close()
            radio.close()


if __name__ == "__main__":
    main()
