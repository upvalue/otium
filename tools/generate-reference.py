#!/usr/bin/env python3
"""Compile the Otium runtime reference; no network access required."""
import argparse
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--check', action='store_true')
args = parser.parse_args()
entries = json.loads((ROOT / 'lib/catalog/runtime.json').read_text())


def otium_string(text):
    escaped = (text.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n')
               .replace('\t', '\\t'))
    return f'"{escaped}"'


ot = [';; Generated from lib/catalog/runtime.json by tools/generate-reference.py.',
      '(ns otium.reference)', '',
      '(def entries', '  "Reference text for builtins and special forms, by name."']
for index, (name, text) in enumerate(entries.items()):
    prefix = '  {' if index == 0 else '   '
    ot.append(f'{prefix}{otium_string(name)} {otium_string(text)}')
ot[-1] += '})'
ot.append('')
name = 'lib/otium/reference.ot'
path = ROOT / name
text = '\n'.join(ot)
if args.check:
    assert path.read_text() == text, f'Regenerate {name}: python3 tools/generate-reference.py'
else:
    path.write_text(text)
