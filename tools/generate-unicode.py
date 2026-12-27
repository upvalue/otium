"""Write lib/otium/tui/unicode.ot, the character widths, from Python's Unicode data.

  python3 tools/generate-unicode.py > lib/otium/tui/unicode.ot"""
import unicodedata

LAST = 0x110000


def ranges(test):
    out, start = [], None
    for n in range(LAST + 1):
        hit = n < LAST and test(n)
        if hit and start is None:
            start = n
        elif not hit and start is not None:
            out.append((start, n - 1))
            start = None
    return out


def joins(n):
    # Marks, joiners, and the later parts of a Korean syllable. Soft hyphens do
    # take a cell in terminals.
    return (unicodedata.category(chr(n)) in ('Mn', 'Me', 'Mc') or 0x1160 <= n <= 0x11FF
            or 0xD7B0 <= n <= 0xD7FF or 0x1F3FB <= n <= 0x1F3FF
            or unicodedata.category(chr(n)) == 'Cf' and n != 0xAD)


def wide(n):
    # Unassigned characters in the emoji blocks and the CJK planes are wide too.
    return unicodedata.east_asian_width(chr(n)) in 'WF' and not joins(n)


def show(name, doc, pairs):
    print(f'\n(def {name}\n  "{doc}"\n  [', end='')
    line = ''
    for a, b in pairs:
        item = f'{a} {b} '
        if len(line) + len(item) > 100:
            print(line.rstrip() + '\n   ', end='')
            line = ''
        line += item
    print(line.rstrip() + '])')


print(f''';; otium/tui/unicode.ot -- which characters join the one before, and which are wide.
;; Written by tools/generate-unicode.py from Unicode {unicodedata.unidata_version}.

(ns otium.tui.unicode)''')
show('joining', 'First and last code points, in turn, of characters that share the cell before them.', ranges(joins))
show('wide', 'First and last code points, in turn, of characters that take two cells.', ranges(wide))
