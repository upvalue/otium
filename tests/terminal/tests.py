"""PTYs and the libghostty-vt bindings, with injected failure paths."""
from harness import case, skip_with_old_ghostty

case('terminal ghostty', 'tests/terminal/ghostty.ot', needs=['ffi'], before=skip_with_old_ghostty)
for name in ('ghostty-cleanup', 'construct-cleanup', 'grapheme-capacity', 'paint-cells',
             'pty', 'pty-write', 'pty-reap', 'pty-construct-cleanup'):
    case('terminal ' + name, 'tests/terminal/' + name + '.ot', needs=['ffi'])
