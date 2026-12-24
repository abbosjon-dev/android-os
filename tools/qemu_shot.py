#!/usr/bin/env python3
"""Nur OS'ni QEMU'da ekransiz yuklab, ekran rasmini oladi (QMP orqali).

Misollar:
  tools/qemu_shot.py --out out/screenshot.png
  tools/qemu_shot.py --tap 360,760 --out out/app.png   # ikonkaga bosish
"""
import argparse
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


class QMP:
    def __init__(self, path, timeout=30):
        deadline = time.time() + timeout
        while True:
            try:
                self.sock = socket.socket(socket.AF_UNIX)
                self.sock.connect(path)
                break
            except OSError:
                if time.time() > deadline:
                    raise
                time.sleep(0.2)
        self.f = self.sock.makefile("rw")
        self.f.readline()  # salomlashuv
        self.cmd("qmp_capabilities")

    def cmd(self, name, **args):
        self.f.write(json.dumps({"execute": name, "arguments": args}) + "\n")
        self.f.flush()
        while True:
            msg = json.loads(self.f.readline())
            if "return" in msg or "error" in msg:
                if "error" in msg:
                    raise RuntimeError(msg["error"])
                return msg["return"]

    def move(self, x, y, w, h):
        ax, ay = int(x * 32767 / (w - 1)), int(y * 32767 / (h - 1))
        self.cmd("input-send-event", events=[{"type": "abs", "data": {"axis": "x", "value": ax}},
                                                              {"type": "abs", "data": {"axis": "y", "value": ay}}])

    def button(self, down):
        self.cmd("input-send-event", events=[{"type": "btn", "data": {"down": down, "button": "left"}}])

    def pinch(self, cx, cy, d0, d1, w, h, steps=10):
        """Ikki barmoq bilan chimchilash (virtio-multitouch): gorizontal masofa d0 → d1 piksel."""
        def ev(kind, slot, tid, axis=None, value=0):
            d = {"type": kind, "slot": slot, "tracking-id": tid}
            if axis:
                d["axis"] = axis
                d["value"] = value
            return {"type": "mtt", "data": d}

        def fingers(dist, kinds):
            evs = []
            for slot, sign in ((0, -1), (1, 1)):
                x = cx + sign * dist / 2
                # "data" slotni bildirmaydi — begin/update slotni tanlaydi
                evs.append(ev(kinds, slot, slot + 1, "x", int(x * 32767 / (w - 1))))
                evs.append(ev("data", slot, slot + 1, "x", int(x * 32767 / (w - 1))))
                evs.append(ev("data", slot, slot + 1, "y", int(cy * 32767 / (h - 1))))
            self.cmd("input-send-event", events=evs)

        fingers(d0, "begin")
        for i in range(1, steps + 1):
            time.sleep(0.05)
            fingers(d0 + (d1 - d0) * i / steps, "update")
        time.sleep(0.1)
        self.cmd("input-send-event", events=[ev("end", 0, -1, "x", 0), ev("end", 1, -1, "x", 0)])

    def has_mt(self):
        """virtio-multitouch bormi? (bo'lsa QEMU sichqoncha hodisalarini unga yo'naltiradi)"""
        if not hasattr(self, "_mt"):
            try:
                self._mt = any(p["name"] == "mt" for p in self.cmd("qom-list", path="/machine/peripheral"))
            except RuntimeError:
                self._mt = False
        return self._mt

    def finger(self, kind, x, y, w, h):
        """Bitta barmoq (MT slot 0): begin/update/end."""
        d = lambda t, a=None, v=0: {"type": "mtt", "data": dict({"type": t, "slot": 0, "tracking-id": 1},
                                                                  **({"axis": a, "value": v} if a else {}))}
        ax, ay = int(x * 32767 / (w - 1)), int(y * 32767 / (h - 1))
        if kind == "end":
            ev = d("end", "x", ax)
            ev["data"]["tracking-id"] = -1  # QEMU tracking-id'ni o'zgarishsiz uzatadi; -1 = barmoq ko'tarildi
            self.cmd("input-send-event", events=[ev])
            return
        evs = [d("begin", "x", ax)] if kind == "begin" else []
        evs += [d("data", "x", ax), d("data", "y", ay)]
        self.cmd("input-send-event", events=evs)

    def tap(self, x, y, w, h):
        if self.has_mt():
            self.finger("begin", x, y, w, h)
            time.sleep(0.15)
            self.finger("end", x, y, w, h)
            return
        self.move(x, y, w, h)
        time.sleep(0.1)
        self.button(True)
        time.sleep(0.15)
        self.button(False)

    def keys(self, text):
        """Matnni jismoniy klaviatura tugmalari sifatida yuboradi (lotin harflar, raqamlar, bo'sh joy, \\n)."""
        names = {" ": "spc", "\n": "ret", ".": "dot", ",": "comma", "-": "minus", "/": "slash", "=": "equal"}
        import re
        for tok in re.findall(r"\{[a-z0-9-]+\}|.", text, re.S):
            if len(tok) > 1:  # {ctrl-c}, {left}, {end}, {shift-home} ...
                parts = tok[1:-1].split("-")
                keys = [{"type": "qcode", "data": p} for p in parts]
                self.cmd("send-key", keys=keys)
                time.sleep(0.08)
                continue
            ch = tok
            keys = []
            shifted = {":": "semicolon", "#": "3", "?": "slash", "&": "7", "_": "minus", "%": "5", "!": "1"}
            if ch in shifted:
                self.cmd("send-key", keys=[{"type": "qcode", "data": "shift"}, {"type": "qcode", "data": shifted[ch]}])
                time.sleep(0.08)
                continue
            if ch.isupper():
                keys.append({"type": "qcode", "data": "shift"})
            keys.append({"type": "qcode", "data": names.get(ch, ch.lower())})
            self.cmd("send-key", keys=keys)
            time.sleep(0.08)

    def swipe(self, x0, y0, x1, y1, w, h, steps=12):
        if self.has_mt():
            self.finger("begin", x0, y0, w, h)
            for i in range(1, steps + 1):
                time.sleep(0.04)
                self.finger("update", x0 + (x1 - x0) * i // steps, y0 + (y1 - y0) * i // steps, w, h)
            time.sleep(0.1)
            self.finger("end", x1, y1, w, h)
            return
        self.move(x0, y0, w, h)
        time.sleep(0.1)
        self.button(True)
        for i in range(1, steps + 1):
            time.sleep(0.04)
            self.move(x0 + (x1 - x0) * i // steps, y0 + (y1 - y0) * i // steps, w, h)
        time.sleep(0.1)
        self.button(False)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "out", "screenshot.png"))
    ap.add_argument("--wait", type=float, default=float(os.environ.get("BOOT_WAIT", 20)),
                    help="yuklanishni kutish (soniya)")
    ap.add_argument("--tap", action="append", default=[], dest="actions", type=lambda v: ("tap", v),
                    help="X,Y — rasmdan oldin bosish")
    ap.add_argument("--swipe", action="append", dest="actions", type=lambda v: ("swipe", v),
                    help="X0,Y0,X1,Y1 — barmoq bilan surish")
    ap.add_argument("--sh", action="append", dest="actions", type=lambda v: ("sh", v),
                    help="seriya konsolda buyruq bajarish (masalan: 'killall -SEGV calculator')")
    ap.add_argument("--pinch", action="append", dest="actions", type=lambda v: ("pinch", v),
                    help="CX,CY,D0,D1 — ikki barmoq bilan chimchilash (masofa D0 dan D1 gacha)")
    ap.add_argument("--keys", action="append", dest="actions", type=lambda v: ("keys", v),
                    help="klaviaturada matn yozish (\\n — Enter)")
    ap.add_argument("--sleep", action="append", dest="actions", type=lambda v: ("sleep", v),
                    help="soniya kutish")
    ap.add_argument("--after-tap", type=float, default=3.0)
    ap.add_argument("--log", default=os.path.join(ROOT, "out", "serial.log"))
    args = ap.parse_args()

    w, h = int(os.environ.get("WIDTH", 720)), int(os.environ.get("HEIGHT", 1440))
    tmp = tempfile.mkdtemp()
    qmp_path = os.path.join(tmp, "qmp.sock")
    ser_path = os.path.join(tmp, "serial.sock")
    env = dict(os.environ, QEMU_EXTRA=f"-qmp unix:{qmp_path},server=on,wait=off",
               QEMU_SERIAL=f"unix:{ser_path},server=on,wait=off")
    log = open(args.log, "wb")
    proc = subprocess.Popen([os.path.join(ROOT, "scripts", "run-qemu.sh"), "--headless"],
                            stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT, env=env)
    try:
        q = QMP(qmp_path)
        # Seriya konsol: chiqishni log faylga yozib boramiz
        ser = socket.socket(socket.AF_UNIX)
        for _ in range(100):
            try:
                ser.connect(ser_path)
                break
            except OSError:
                time.sleep(0.1)

        def pump():
            while True:
                try:
                    data = ser.recv(4096)
                except OSError:
                    break
                if not data:
                    break
                log.write(data)
                log.flush()
        threading.Thread(target=pump, daemon=True).start()
        time.sleep(args.wait)
        for kind, val in args.actions or []:
            if kind == "sh":
                ser.sendall(val.encode() + b"\n")
                time.sleep(1.0)
                continue
            if kind == "sleep":
                time.sleep(float(val))
                continue
            if kind == "keys":
                q.keys(val.encode().decode("unicode_escape"))
                time.sleep(1.0)
                continue
            nums = list(map(int, val.split(",")))
            if kind == "tap":
                q.tap(*nums, w, h)
            elif kind == "pinch":
                q.pinch(*nums, w, h)
            else:
                q.swipe(*nums, w, h)
            time.sleep(args.after_tap)
        ppm = os.path.join(tmp, "screen.ppm")
        q.cmd("screendump", filename=ppm)
        time.sleep(0.5)
        try:
            from PIL import Image
            Image.open(ppm).save(args.out)
        except ImportError:
            args.out = os.path.splitext(args.out)[0] + ".ppm"
            os.replace(ppm, args.out)
        print(f">> Ekran rasmi: {args.out}")
        q.cmd("quit")
    finally:
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
    return 0


if __name__ == "__main__":
    sys.exit(main())
