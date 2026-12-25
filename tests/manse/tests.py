"""Manse state, programs, Ghostty bindings and injected failure paths. Tests needing ui want a display."""
import os
import shutil
import subprocess
import tempfile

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


def rex_live(name, summary):
    @test('manse ' + name, needs=['ffi'], timeout=60)
    def run(t):
        """Against a private Rex server, where Rex is installed."""
        if not shutil.which('rex') or os.environ.get('OTIUM_VM'):
            raise Skip('needs Rex and native threads')
        root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
        result = subprocess.run([os.path.join(root, 'tools/rex-server'), os.path.join(root, 'otium'),
                                 '-L', root, os.path.join(root, 'manse/tests/' + name + '.ot')],
                                capture_output=True, text=True, timeout=50)
        if summary not in result.stdout:
            raise AssertionError(result.stdout + result.stderr)


rex_live('rex-live', 'rex live: 13 checks passed')
rex_live('rex-workspaces', 'rex workspaces: 27 checks passed')


@test('manse layout', needs=['ffi'])
def layout(t):
    with tempfile.TemporaryDirectory() as directory:
        t.expect(t.otium('-L', '.', 'manse/tests/layout.ot', env={'MANSE_TEST_DIR': directory}),
                 contains=['checks passed'])
