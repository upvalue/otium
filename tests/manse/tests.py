"""Manse state, programs, Ghostty bindings and injected failure paths. Tests needing ui want a display."""
import os
import shutil
import subprocess

from harness import Skip, case, test

for name in ('titles', 'workspaces', 'workspace-sidebar', 'inspector', 'apps', 'strip',
             'settings', 'fit', 'theme', 'pty-write',
             'pty-reap', 'construct-cleanup', 'pty-construct-cleanup',
             'ghostty-cleanup', 'grapheme-capacity', 'ghostty', 'keyboard',
             'paint-cells', 'pty', 'wheel', 'workspace', 'idle', 'rex-stream'):
    case('manse ' + name, 'manse/tests/' + name + '.ot', paths=['.'], needs=['ffi'])
for name in ('paint-rows', 'text-render'):
    case('manse ' + name, 'manse/tests/' + name + '.ot', paths=['.'], needs=['ffi', 'ui'])


def threaded(name):
    @test('manse ' + name, needs=['ffi'])
    def run(t):
        if os.environ.get('OTIUM_VM'):
            raise Skip('threads need native code')
        t.expect(t.otium('-L', '.', 'manse/tests/' + name + '.ot'), contains=['checks passed'])


for name in ('repl', 'workspace-lifecycle'):
    threaded(name)


@test('manse browser ui', suite='gpu', needs=['ui'], timeout=60, parallel=False)
def browser_ui(t):
    t.expect(t.otium('-L', '.', 'manse/tests/browser-ui.ot'), contains=['browser UI:'])


@test('manse sidebar ui', suite='gpu', needs=['ui'], timeout=60, parallel=False)
def sidebar_ui(t):
    t.expect(t.otium('-L', '.', 'manse/tests/sidebar-ui.ot'), contains=['sidebar layout:'])


@test('manse rex live', needs=['ffi'], timeout=60)
def rex_live(t):
    """Against a private Rex server, where Rex is installed."""
    if not shutil.which('rex') or os.environ.get('OTIUM_VM'):
        raise Skip('needs Rex and native threads')
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    result = subprocess.run([os.path.join(root, 'tools/rex-server'), os.path.join(root, 'otium'),
                             '-L', root, os.path.join(root, 'manse/tests/rex-live.ot')],
                            capture_output=True, text=True, timeout=50)
    if 'rex live: 15 checks passed' not in result.stdout:
        raise AssertionError(result.stdout + result.stderr)
