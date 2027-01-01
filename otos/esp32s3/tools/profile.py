#!/usr/bin/env python3
"""Show which C functions the board's Otium CPU spends its time in.

    OTIUM_DEV_TOKEN=... profile.py tcp:HOST:7888 FILE.ot

evaluates FILE.ot on the board with the profiler on, in development mode, and
prints the functions seen most. It samples every 0.2 ms, for up to 4 seconds.
build/otos.elf has to be the firmware that is running.
"""
import bisect
import collections
import glob
import os
import re
import subprocess
import sys

board = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(board))


def symbols():
    nm = glob.glob(os.path.expanduser(
        '~/.espressif/tools/xtensa-esp-elf/*/xtensa-esp-elf/bin/xtensa-esp32s3-elf-nm'))[-1]
    output = subprocess.run([nm, '-nC', f'{board}/build/otos.elf'], check=True,
                            capture_output=True, text=True).stdout
    found = [line.split(' ', 2) for line in output.splitlines() if line[:1] != ' ']
    return [(int(a, 16), name) for a, kind, name in found if kind in 'tTwW']


def evaluate(socket, *code):
    return subprocess.run([f'{root}/tools/otium-dev', 'eval', '--socket', socket, '--timeout', '60',
                           '--max-chars', '0', *code], check=True, capture_output=True,
                          text=True).stdout


def main():
    socket, path = sys.argv[1:]
    evaluate(socket, '(begin (require board) (board/profile-start!))')
    print(evaluate(socket, '--file', path), end='')
    text = evaluate(socket, '(board/profile-stop!)').replace('\\n', '\n')
    table = symbols()
    starts = [address for address, _ in table]
    counts = collections.Counter()
    for address, count in re.findall(r'\b([0-9a-f]{8}) (\d+)', text):
        counts[table[bisect.bisect(starts, int(address, 16)) - 1][1]] += int(count)
    total = sum(counts.values())
    print(f'{total} samples')
    for name, count in counts.most_common(35):
        print(f'{100 * count / total:5.1f}%  {name}')


if __name__ == '__main__':
    main()
