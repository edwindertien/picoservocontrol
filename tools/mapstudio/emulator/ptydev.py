#!/usr/bin/env python3
"""Run the PC emulator (mapdev) behind a pseudo serial port (Linux / macOS) so MapStudio can be tried without the Pico.

    g++ -std=gnu++17 -O1 -o mapdev mapdev.cpp ../../../src/anim/anim_map.cpp ../../../src/anim/anim_map_link.cpp
    python3 ptydev.py            # prints the port name, e.g. /dev/pts/5; keep it running
    python3 ../mapstudio.py --port /dev/pts/5
"""
import os
import select
import subprocess
import tty

HERE = os.path.dirname(os.path.abspath(__file__))
master, slave = os.openpty()
tty.setraw(slave)                       # no echo, no CR/LF translation: behave like a USB CDC port
dev = subprocess.Popen([os.path.join(HERE, "mapdev")], stdin=subprocess.PIPE, stdout=subprocess.PIPE, cwd=HERE)
print(os.ttyname(slave), flush=True)    # keep 'slave' open so the port survives pyserial reconnects
try:
    while dev.poll() is None:
        r, _, _ = select.select([master, dev.stdout], [], [], 0.5)
        if master in r:
            data = os.read(master, 4096)
            if data:
                dev.stdin.write(data)
                dev.stdin.flush()
        if dev.stdout in r:
            data = os.read(dev.stdout.fileno(), 4096)
            if not data:
                break
            os.write(master, data)
except (KeyboardInterrupt, BrokenPipeError):
    pass
finally:
    dev.terminate()
