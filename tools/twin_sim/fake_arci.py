#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""fake_arci: a model of ARCI's radio side for twin_sim, and a test run through program mode 20 option values.

ARCI is a TS-590 CAT controller. On its radio side (CommandSource::Remote) it:
  - answers PS; with PS1; and starts a session on PS1; from the radio (it echoes PS1;),
  - then sends a boot sync: about 140 paced queries (IF; FA; ... EX0000000; ... EX0990000;),
  - keeps the radio in AI2: AI2;AI; every 5 s until the radio answers AI2;, then AI; every 5 s,
  - answers AG0; SM0; EXnnn0000; from its cache and treats every other frame as a radio answer: SM must be
    SM<0-2><0000-0030>; or it is rejected; a bare frame (FA;) from the radio side means nothing to it,
  - sends knob changes as absolute FA sets, paced 10 ms per frame at 57600 baud.

Two wirings:
  single  ARCI TX and RX both on the client's COM0 (the pass-through option's case; COM1 stays free)
  home    ARCI TX on the client's COM0, ARCI RX from the client's COM1 (server COM1 mode 7 raw copy); the call is
          started with a connection request because ARCI never hears the client's PS; polls

The script starts twin_sim itself (server COM0 = the radio, a ts590emu by default), runs a warm-up, then one phase per
option value and prints what ARCI would have seen in each. The option is read in program mode 20 only (00 = unchanged CAT,
40 = the mode 18 twin filter, 40 + groups = that filter with groups released); in mode 18 every phase is the v2.95 filter.

  python3 tools/twin_sim/fake_arci.py --wiring single
  python3 tools/twin_sim/fake_arci.py --wiring home --phases 00
"""
import argparse
import collections
import re
import socket
import subprocess
import threading
import time

BOOT_SYNC = (
    "EX0560000; EX0590000; EX0600000; EX0850000; XO; AN; "
    "IF; FR; FT; MD; FA; FB; FL; SH; SL; PC; SQ0; XT; RT; AG0; RG; PA; RA; NB; NR; NT; VX; GC; TO; SP; "
    "FS; GT; KS; MG; ML; NL; PL; PR; RL; SD; VD; VG; VS0;"
).split() + [f"EX{n:03d}0000;" for n in range(100) if n not in (56, 59, 60, 85)]

SM_ANSWER = re.compile(r"^SM[0-2](\d{4});$")
EX_READ = re.compile(r"^EX\d{3}0000;$")


def sync_key(frame):
    """What a boot sync query or its answer is about: the EX menu number, or the two-letter prefix."""
    return frame[:5] if frame.startswith("EX") else frame[:2]


class FakeArci:
    def __init__(self):
        self.lock = threading.RLock()   # on_frame runs under it and sends replies
        self.tx_sock = None
        self.txq = collections.deque()
        self.keepalive = False
        self.ai_radio = None
        self.last_ai = 0.0
        self.cache = {}
        self.sync_pending = {sync_key(f) for f in BOOT_SYNC}   # until ARCI's own session sync has been answered
        self.running = True
        self.reset()

    def reset(self):
        with self.lock:
            self.answers = collections.Counter()
            self.bare = collections.Counter()
            self.rejected = collections.Counter()
            self.reads = collections.Counter()
            self.sent = collections.Counter()
            self.errors = 0
            self.sm = []
            self.rg = []
            self.fa = []
            self.ps_polls = 0
            self.sessions = 0
            self.rx_frames = 0
            self.ignored_bytes = 0

    # ---- TX: one frame per 10 ms ----
    def send(self, frame):
        with self.lock:
            self.txq.append(frame)
            self.sent[frame[:2]] += 1

    def tx_loop(self):
        while self.running:
            frame = None
            with self.lock:
                if self.txq and self.tx_sock:
                    frame = self.txq.popleft()
            if frame:
                try:
                    self.tx_sock.sendall(frame.encode())
                except OSError:
                    pass
            time.sleep(0.010)

    def start_sync(self):
        with self.lock:
            self.sync_pending = {sync_key(f) for f in BOOT_SYNC}
        for f in BOOT_SYNC:
            self.send(f)

    def periodic_loop(self):
        while self.running:
            now = time.monotonic()
            if self.keepalive and now - self.last_ai >= 5.0:
                self.last_ai = now
                if self.ai_radio != 2:
                    self.send("AI2;")
                self.send("AI;")
            time.sleep(0.1)

    # ---- RX: frames from the radio side ----
    def on_frame(self, f):
        self.rx_frames += 1
        if f == "?;":
            self.errors += 1
            return
        prefix, params = f[:2], f[2:-1]
        if prefix == "PS":
            if params == "":
                self.ps_polls += 1
                self.send("PS1;")
            elif params == "1":
                if not self.keepalive:
                    self.keepalive = True
                    self.sessions += 1
                    threading.Thread(target=self.start_sync, daemon=True).start()
                self.send("PS1;")
            elif params == "0":
                self.keepalive = False
                self.send("PS0;")
            return
        # reads ARCI accepts from the radio side, answered from the cache
        if f == "AG0;" or f == "SM0;" or EX_READ.match(f):
            self.reads[prefix] += 1
            cached = self.cache.get(sync_key(f) if prefix == "EX" else prefix)
            if cached:
                self.send(cached)
            return
        if params == "":
            self.bare[prefix] += 1
            return
        if prefix == "SM":
            m = SM_ANSWER.match(f)
            if not m or int(m.group(1)) > 30:
                self.rejected[prefix] += 1
                return
            self.sm.append(int(m.group(1)))
        if prefix == "AI" and params.isdigit():
            self.ai_radio = int(params)
        if prefix == "RG":
            self.rg.append(params)
        if prefix == "FA":
            self.fa.append(params)
        self.answers[prefix] += 1
        key = sync_key(f)
        self.cache[key] = f
        self.sync_pending.discard(key)

    def rx_bytes(self, data, buf):
        buf += data.decode(errors="replace")
        while ";" in buf:
            frame, buf = buf.split(";", 1)
            frame = frame.strip("\r\n\0") + ";"
            with self.lock:
                self.on_frame(frame)
        return buf


def serve(port, on_conn):
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port))
    srv.listen(1)

    def loop():
        while True:
            conn, _ = srv.accept()
            conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            threading.Thread(target=on_conn, args=(conn,), daemon=True).start()

    threading.Thread(target=loop, daemon=True).start()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--wiring", choices=("single", "home"), default="single")
    ap.add_argument("--twin-sim", default="build/linux/twin_sim")
    ap.add_argument("--radio", default="127.0.0.1:7374", help="server COM0 device (ts590emu)")
    ap.add_argument("--port", type=int, default=7380, help="fake ARCI ports: PORT (COM0), PORT+1 (COM1, home)")
    ap.add_argument("--phases", default="00,40,41,42,43,44,48,50,60,7f")
    ap.add_argument("--mode", choices=("18", "20"), default="20", help="program mode of both units")
    ap.add_argument("--server-pass", help="keep the server at this value (a v2.95 radio unit = 00); phases set the client only")
    ap.add_argument("--phase-seconds", type=float, default=12.0)
    ap.add_argument("--warmup", type=float, default=35.0)
    ap.add_argument("--log", default="build/twin_smoke/fake_arci_twin_sim.log")
    args = ap.parse_args()

    arci = FakeArci()

    def com0(conn):
        arci.tx_sock = conn
        buf = ""
        while True:
            data = conn.recv(512)
            if not data:
                return
            if args.wiring == "single":
                buf = arci.rx_bytes(data, buf)
            else:
                arci.ignored_bytes += len(data)   # home: ARCI's RJ12 only transmits

    def com1(conn):
        buf = ""
        while True:
            data = conn.recv(512)
            if not data:
                return
            buf = arci.rx_bytes(data, buf)

    serve(args.port, com0)
    if args.wiring == "home":
        serve(args.port + 1, com1)
    threading.Thread(target=arci.tx_loop, daemon=True).start()
    threading.Thread(target=arci.periodic_loop, daemon=True).start()

    cmd = [args.twin_sim, "--mode", args.mode, "--radio", args.radio, "--controller", f"127.0.0.1:{args.port}", "--quiet", "-v"]
    if args.wiring == "home":
        cmd += ["--com1", f"127.0.0.1:{args.port + 1}"]
    log = open(args.log, "w")
    sim = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True)

    def tw(line):
        sim.stdin.write(line + "\n")
        sim.stdin.flush()

    print(f"wiring {args.wiring}; twin_sim log: {args.log}"
          + (f"; server fixed at {args.server_pass}, phases set the client" if args.server_pass else ""))
    if args.server_pass:
        tw(f"ps {args.server_pass}")
    if args.wiring == "home":
        time.sleep(4)
        tw("w")
    time.sleep(args.warmup)
    with arci.lock:
        print(f"warm-up: ARCI sessions {arci.sessions}, PS; polls answered {arci.ps_polls}, radio AI {arci.ai_radio}, "
              f"boot sync answered {len(BOOT_SYNC) - len(arci.sync_pending)}/{len(BOOT_SYNC)}, "
              f"frames heard {arci.rx_frames}, ?; {arci.errors}")
    tw("s")

    knob = 14100000
    for p in args.phases.split(","):
        tw(f"pc {p}" if args.server_pass else f"p {p}")
        time.sleep(1.0)
        arci.reset()
        tw("z")
        t0 = time.monotonic()
        arci.start_sync()               # as on a new ARCI session: does each query get its answer?
        time.sleep(3.0)
        knob += 1000
        arci.send(f"FA{knob:011d};")    # a knob turn (a TS-590 does not answer a set) ...
        for v in (5, 10, 20, 30):       # S-meter readings from the radio
            tw(f"r SM0{v:04d};")
            time.sleep(0.5)
        arci.send("FA;")                # ... so read it back to see that it reached the radio
        time.sleep(max(0.0, args.phase_seconds - (time.monotonic() - t0)))
        tw("s")
        with arci.lock:
            synced = len(BOOT_SYNC) - len(arci.sync_pending)
            missing = sorted(arci.sync_pending)
            echoed = f"{knob:011d}" in arci.fa
            print(f"\n=== pass {p.upper()}: ARCI heard {arci.rx_frames} frames, ?; {arci.errors}, "
                  f"session {'on' if arci.keepalive else 'OFF'}, radio AI {arci.ai_radio}")
            print(f"  boot sync answered {synced}/{len(BOOT_SYNC)}"
                  + (f"; no answer: {' '.join(missing[:24])}{' ...' if len(missing) > 24 else ''}" if missing else ""))
            print(f"  S-meter values: {sorted(set(arci.sm)) or '-'} ({len(arci.sm)} frames)   "
                  f"RG values: {sorted(set(arci.rg)) or '-'} ({len(arci.rg)} frames)")
            print(f"  IF answers {arci.answers['IF']}, knob FA{knob} read back from the radio: {'yes' if echoed else 'no'}")
            if arci.bare:
                print(f"  bare frames (meaningless to ARCI): {dict(arci.bare)}")
            if arci.rejected:
                print(f"  rejected by ARCI's spec check: {dict(arci.rejected)}")
            if args.wiring == "home":
                print(f"  bytes the client wrote to ARCI's RJ12 (not heard): {arci.ignored_bytes}")
    tw("q")
    try:
        sim.wait(timeout=5)
    except subprocess.TimeoutExpired:
        sim.kill()
    arci.running = False


if __name__ == "__main__":
    main()
