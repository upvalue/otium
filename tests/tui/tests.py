"""The terminal UI library. Ghostty's terminal engine says what a terminal would show."""
from harness import case

for name in ('input', 'edit', 'views', 'ghostty', 'session'):
    case('tui ' + name, f'tui/tests/{name}.ot', paths=['.'], needs=['ffi'],
         contains=['checks passed'])
