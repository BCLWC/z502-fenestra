#!/usr/bin/env python3
"""Read FENESTRA/TASK_nnn.BIN (src/platform/z63_c201/module_services/boot_report.c): where every task of the Z50II stands.

    read_task_snapshot.py TASK_000.BIN [--port port.elf] [--all]

Shows the tasks that have Fenestra's functions among their return addresses and those that wait for the GUI mutex or
do not wait at all; --all shows every task. The number of the processor is only the order of their blocks in memory:
boot_report.c runs in a task of the first processor, whose entry is in Fenestra. The names of the functions come from port.elf of the same build.
"""
import argparse
import bisect
import re
import struct
import subprocess
import sys
from pathlib import Path

BLOCKS, BLOCK, TASKS = 0xa04b44a68, 0x78, 309
CODE = range(0x40160000, 0x43000000)


class Snapshot:
    def __init__(self, data: bytes) -> None:
        if data[:8] != b'FXTASKS1':
            raise ValueError('not a task snapshot')
        self.anchor, self.seconds, self.pages = struct.unpack_from('<3Q', data, 8)
        self.parts, self.order, at = {}, [], 32
        while at + 16 <= len(data):
            address, size, none = struct.unpack_from('<QII', data, at)
            if none or at + 16 + size > len(data):
                break                                   # the camera was switched off while it was written
            self.parts[address] = data[at + 16:at + 16 + size]
            self.order.append(address)
            at += 16 + size
        self.starts = sorted(self.parts)

    def read(self, at: int, size: int) -> bytes | None:
        out = b''
        while size:
            i = bisect.bisect_right(self.starts, at) - 1
            if i < 0:
                return None
            piece = self.parts[self.starts[i]][at - self.starts[i]:][:size]
            if not piece:
                return None
            out, at, size = out + piece, at + len(piece), size - len(piece)
        return out

    def word(self, at: int) -> int:
        b = self.read(at, 8)
        return struct.unpack('<Q', b)[0] if b else 0


def symbols(elf: Path, nm: str) -> list[tuple[int, str]]:
    text = subprocess.run([nm, str(elf)], capture_output=True, text=True, check=True).stdout
    return sorted((int(m[1], 16), m[2]) for m in re.finditer(r'^(\w+) [tT] (\S+)$', text, re.M))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('file', type=Path)
    ap.add_argument('--port', type=Path, help='port.elf of the build on the card')
    ap.add_argument('--nm', default='llvm-nm')
    ap.add_argument('--all', action='store_true')
    a = ap.parse_args()
    s = Snapshot(a.file.read_bytes())
    names = symbols(a.port, a.nm) if a.port else []
    base = s.anchor - next((v for v, n in names if n == 'save_tasks'), 0)
    low = [v for v, _ in names]

    def name(v: int) -> str | None:
        if names and base <= v < base + low[-1] + 4096:
            i = bisect.bisect_right(low, v - base) - 1
            if i >= 0:
                return f'{names[i][1]}+{v - base - low[i]:#x}'
        return None

    print(f'{s.seconds} s after the start, Port at {base:#x}, {len(s.parts)} pieces')
    cpus = sorted({s.word(BLOCKS + i * BLOCK + 0x20) for i in range(TASKS)} - {0})
    shown = 0
    for i in range(TASKS):
        t = BLOCKS + i * BLOCK
        record, state, sp = s.word(t + 0x10), s.word(t + 0x18), s.word(t + 0x28)
        size, stack = s.word(record + 0x20), s.word(record + 0x28)
        if not stack or not 512 <= size <= 131072:
            continue
        waits = bool(state & 0x60)
        live = s.read(sp, stack + size - sp) if stack <= sp < stack + size else None
        calls = []
        for v in struct.unpack(f'<{len(live) // 8}Q', live[:len(live) & ~7]) if live else ():
            n = name(v)
            if n or (v in CODE and not v & 3):
                calls.append(n or f'{v:x}')
        ours = any('+' in c for c in calls)
        if a.all or ours or not waits:
            shown += 1
            cpu = s.word(t + 0x20)
            print(f'{i:3} cpu {cpus.index(cpu) + 1 if cpu else "?"} state {state & 0xff:02x} prio {state >> 16 & 0xff:2} entry {s.word(record + 0x10):x}'
                  f' {"waits for" if waits else "RUNS, last wait"} {s.word(t):x} stack {size:#x} free {sp - stack if live else "?"}')
            print('      ' + ' '.join(calls[:28]))
    print(f'{shown} of {TASKS} tasks shown')
    return 0


if __name__ == '__main__':
    sys.exit(main())
