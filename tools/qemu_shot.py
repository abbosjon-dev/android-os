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

    def tap(self, x, y, w, h):
        ax, ay = int(x * 32767 / (w - 1)), int(y * 32767 / (h - 1))
        move = [{"type": "abs", "data": {"axis": "x", "value": ax}},
                {"type": "abs", "data": {"axis": "y", "value": ay}}]
        self.cmd("input-send-event", events=move)
        time.sleep(0.1)
        self.cmd("input-send-event", events=[{"type": "btn", "data": {"down": True, "button": "left"}}])
        time.sleep(0.15)
        self.cmd("input-send-event", events=[{"type": "btn", "data": {"down": False, "button": "left"}}])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "out", "screenshot.png"))
    ap.add_argument("--wait", type=float, default=float(os.environ.get("BOOT_WAIT", 20)),
                    help="yuklanishni kutish (soniya)")
    ap.add_argument("--tap", action="append", default=[], help="X,Y — rasmdan oldin bosish")
    ap.add_argument("--after-tap", type=float, default=3.0)
    ap.add_argument("--log", default=os.path.join(ROOT, "out", "serial.log"))
    args = ap.parse_args()

    w, h = int(os.environ.get("WIDTH", 720)), int(os.environ.get("HEIGHT", 1440))
    tmp = tempfile.mkdtemp()
    qmp_path = os.path.join(tmp, "qmp.sock")
    env = dict(os.environ, QEMU_EXTRA=f"-qmp unix:{qmp_path},server=on,wait=off")
    with open(args.log, "w") as log:
        proc = subprocess.Popen([os.path.join(ROOT, "scripts", "run-qemu.sh"), "--headless"],
                                stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT, env=env)
    try:
        q = QMP(qmp_path)
        time.sleep(args.wait)
        for t in args.tap:
            x, y = map(int, t.split(","))
            q.tap(x, y, w, h)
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
