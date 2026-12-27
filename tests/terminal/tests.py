"""PTYs and the libghostty-vt bindings, with injected failure paths."""
from harness import case

for name in ('ghostty', 'ghostty-cleanup', 'construct-cleanup', 'grapheme-capacity', 'paint-cells',
             'pty', 'pty-write', 'pty-reap', 'pty-construct-cleanup'):
    case('terminal ' + name, 'tests/terminal/' + name + '.ot', needs=['ffi'])
