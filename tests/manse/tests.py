"""Manse state, programs and injected failure paths. Tests needing ui want a display."""
import os
import shutil
import subprocess
import tempfile

from harness import Skip, case, skip_with_old_ghostty, skip_without_display, test

for name in ('titles', 'workspaces', 'workspace-sidebar', 'inspector', 'apps', 'strip',
             'settings', 'fit', 'keyboard', 'wheel', 'workspace', 'idle', 'rex-stream'):
    case('manse ' + name, 'manse/tests/' + name + '.ot', paths=['.'], needs=['ffi'])
case('manse theme', 'manse/tests/theme.ot', paths=['.'], needs=['ffi'], before=skip_with_old_ghostty)


def drawing(name):
    @test('manse ' + name, needs=['ffi', 'ui'])
    def run(t):
        skip_with_old_ghostty(t)
        t.expect(skip_without_display(t.otium('-L', '.', 'manse/tests/' + name + '.ot')))


for name in ('paint-rows', 'text-render'):
    drawing(name)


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
    skip_with_old_ghostty(t)
    t.expect(t.otium('-L', '.', 'manse/tests/browser-ui.ot'), contains=['browser UI:'])


@test('manse sidebar ui', suite='gpu', needs=['ui'], timeout=60, parallel=False)
def sidebar_ui(t):
    t.expect(t.otium('-L', '.', 'manse/tests/sidebar-ui.ot'), contains=['sidebar layout:'])


def rex_live(name, before=None):
    @test('manse ' + name, needs=['ffi'], timeout=60)
    def run(t):
        """Against a private Rex server, where Rex is installed."""
        if not shutil.which('rex') or os.environ.get('OTIUM_VM'):
            raise Skip('needs Rex and native threads')
        if before:
            before(t)
        root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
        result = subprocess.run([os.path.join(root, 'tools/rex-server'), os.path.join(root, 'otium'),
                                 '-L', root, os.path.join(root, 'manse/tests/' + name + '.ot')],
                                capture_output=True, text=True, timeout=50)
        if result.returncode or 'checks passed' not in result.stdout:
            raise AssertionError(result.stdout + result.stderr)


rex_live('rex-live', before=skip_with_old_ghostty)
rex_live('rex-workspaces')


@test('manse layout', needs=['ffi'])
def layout(t):
    with tempfile.TemporaryDirectory() as directory:
        t.expect(t.otium('-L', '.', 'manse/tests/layout.ot', env={'MANSE_TEST_DIR': directory}),
                 contains=['checks passed'])
