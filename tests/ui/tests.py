"""UI checks: application policy, layout, and GPU captures."""
import json
import subprocess

from harness import BUILD, ROOT, Skip, case, defaults, skip_without_display, test
import ui_capture as runner

defaults(suite='native', needs=['ui'])

case('ui icons', 'tests/ui/icons.ot')
case('ui palette', 'tests/ui/palette.ot')
case('ui demand', 'tests/ui/demand.ot')
case('ui application', 'tests/ui/application.ot', needs=['ffi'], env={'OTIUM_UI_APP_ID': None})
case('ui application app id', 'tests/ui/application.ot', needs=['ffi'],
     env={'OTIUM_UI_APP_ID': 'sh.otium.override'})
case('ui layout', 'tests/ui/layout.ot', paths=['examples'], timeout=90)

@test('ui idle', suite='gpu', needs=['ui'], parallel=False)
def idle(t):
    t.expect(t.otium('tests/ui/idle.ot'), contains=['checks passed'])


@test('ui reuse')
def reuse(t):
    t.expect(skip_without_display(t.otium('tests/ui/reuse.ot')), contains=['checks passed'])


@test('ui relayout', suite='gpu', needs=['ui'], parallel=False)
def relayout(t):
    t.expect(t.otium('tests/ui/relayout.ot'), contains=['checks passed'])


def pixel(rows, x, y):
    return tuple(rows[y][x*3:x*3+3])


def launcher(t):
    def launch(*options, headless=True):
        command = t.command('-L', ROOT/'examples', '-L', ROOT/'tests', ROOT/'examples/ui.ot', '--',
                            *(['--headless'] if headless else []), *options)
        return subprocess.run(command, cwd=ROOT, env=t.environment(), capture_output=True,
                              text=True, timeout=90)
    return launch


def passed(result):
    assert result.returncode == 0, (result.stdout, result.stderr)
    assert 'UI-CLEANUP 0 0 0 0' in result.stdout, result.stdout


@test('ui scrollbar', suite='gpu', needs=['ui'], parallel=False)
def scrollbar(t):
    capture = t.scratch/'scrollbar.bmp'
    t.expect(t.otium('tests/ui/scrollbar.ot', '--', capture))
    _, _, rows = runner.bmp_pixels(capture)
    assert pixel(rows, 50, 20) == (255, 0, 0)
    assert pixel(rows, 96, 20) == (113, 132, 159), 'The rows cover the scrollbar'
    assert pixel(rows, 96, 80) == (255, 0, 0)


@test('ui cpu', suite='gpu', needs=['ui'], timeout=120, parallel=False)
def cpu(t):
    """The CPU renderer draws what the GPU does, give or take rounding."""
    launch = launcher(t)
    for name, options in [('ui', []), ('scaled', ['--scale', 2]),
                          ('paint', ['--scene', 'ui.paint', '--width', 160, '--height', 160])]:
        frames = []
        for driver in ('cpu', ''):
            capture = t.scratch/f'{name}-{driver or "gpu"}.bmp'
            passed(launch('--frames', 3, '--driver', driver, '--capture', capture, *options))
            frames.append(runner.bmp_pixels(capture))
        (width, height, cpu_rows), (*size, gpu_rows) = frames
        assert [width, height] == size
        worst = max(abs(a - b) for rows in zip(cpu_rows, gpu_rows) for a, b in zip(*rows))
        assert worst <= 4, f'{name}: a channel differs by {worst}'


@test('ui gpu', suite='gpu', needs=['ui'], timeout=300, parallel=False)
def gpu(t):
    """Every capture is kept in ui-test-artifacts/ in the build for inspection."""
    launch = launcher(t)
    artifacts = BUILD/'ui-test-artifacts'
    artifacts.mkdir(parents=True, exist_ok=True)
    capture, state = artifacts/'ui.bmp', artifacts/'ui.json'
    result = launch('--frames', 3, '--capture', capture, '--dump-state', state)
    passed(result)
    data = json.loads(state.read_text())
    assert data['frames'] == 3 and data['primitives'] > 150, data
    assert data['remaining_resources'] == [0, 0, 0, 0], data
    width, height, rows = runner.bmp_pixels(capture)
    assert (width, height) == (640, 480)
    assert pixel(rows, 0, 0) == (16, 24, 39)
    assert pixel(rows, 220, 150) == (112, 156, 255)
    assert pixel(rows, 24, 24) == (16, 24, 39), 'Rounded corner should reveal background'
    scaled = artifacts/'scaled.bmp'
    passed(launch('--width', 480, '--height', 320, '--scale', 2, '--capture', scaled))
    sw, sh, scaled_rows = runner.bmp_pixels(scaled)
    assert (sw, sh) == (960, 640)
    assert pixel(scaled_rows, 100, 100) == (103, 217, 192), 'Logical-to-physical scale differs'
    for density in (1, 2):
        icons = artifacts/f'icons-{density}.bmp'
        icons_state = artifacts/f'icons-{density}.json'
        result = launch('--scene', 'ui.icons', '--script', 'ui.icons-script',
                        '--frames', 3, '--width', 240, '--height', 90,
                        '--scale', density, '--capture', icons, '--dump-state', icons_state)
        passed(result)
        assert 'UI-ICONS cache and reload passed' in result.stdout
        iw, ih, icon_rows = runner.bmp_pixels(icons)
        assert (iw, ih) == (240*density, 90*density)
        nodes = json.loads(icons_state.read_text())['nodes']
        for path, x, color in [('0.0.0', 16, (103, 217, 192)),
                               ('0.0.1', 48, (236, 172, 116))]:
            node = next(n for n in nodes if n['path'] == path)
            assert (node['width'], node['height']) == (16, 16)
            pixels = [pixel(icon_rows, px, py)
                      for py in range(16*density, 32*density)
                      for px in range(x*density, (x+16)*density)]
            assert pixels.count(color) > 10*density*density, 'Icon missing or tint lost'
            assert pixels.count((16, 24, 39)) > 30*density*density, 'SVG transparency lost'
    for density in (1, 2):
        resized = artifacts/f'resize-{density}.bmp'
        resized_state = artifacts/f'resize-{density}.json'
        result = launch('--scene', 'ui.resize', '--script', 'ui.resize',
                        '--frames', 4, '--scale', density, '--capture', resized,
                        '--dump-state', resized_state)
        passed(result)
        assert 'UI-RESIZE layout, input and identity passed' in result.stdout
        assert runner.bmp_pixels(resized)[:2] == (480*density, 300*density)
        resize_data = json.loads(resized_state.read_text())
        assert (resize_data['width'], resize_data['height']) == (480, 300)
        assert resize_data['remaining_resources'] == [0, 0, 0, 0]
    contract = launch('--script', 'ui.renderer-contract', '--background')
    passed(contract)
    assert 'UI-RENDERER target contract passed' in contract.stdout
    assert 'UI-RENDER-MODE offscreen' in contract.stdout
    lw, lh, large_rows = runner.bmp_pixels(artifacts/'large-target.bmp')
    assert (lw, lh) == (5000, 32)
    assert pixel(large_rows, 4999, 31) == (103, 217, 192)
    probe = artifacts/'probe.bmp'
    passed(launch('--scene', 'ui.paint', '--width', 160,
                  '--height', 160, '--capture', probe))
    _, _, rows = runner.bmp_pixels(probe)
    assert pixel(rows, 150, 70) == (16, 24, 39), 'Widget paint must be clipped'
    assert pixel(rows, 30, 70) == (255, 0, 0), 'Base rectangle missing'
    overlap = pixel(rows, 80, 70)
    assert abs(overlap[0]-127) <= 1 and overlap[1] == 0 and abs(overlap[2]-128) <= 1, overlap
    assert pixel(rows, 36, 36) == (0, 255, 0)
    assert pixel(rows, 20, 20) == (255, 0, 0), 'Rounded green corner should reveal red'
    assert any(0 < pixel(rows, x, y)[0] < 255 and 0 < pixel(rows, x, y)[1] < 255
               for y in range(20, 32) for x in range(20, 32)), 'Rounded edge should be antialiased'
    text_capture = artifacts/'text.bmp'
    passed(launch('--scene', 'ui.text', '--width', 160, '--height', 120,
                  '--frames', 3, '--capture', text_capture))
    _, _, text_rows = runner.bmp_pixels(text_capture)
    assert any(pixel(text_rows, x, y)[0] > 180
               for y in range(10, 60) for x in range(10, 130)), 'Text is missing'
    assert any(0 < pixel(text_rows, x, y)[0] < 180
               for y in range(10, 60) for x in range(10, 130)), 'Glyphs lack grayscale AA'
    assert all(pixel(text_rows, x, y) == (16, 24, 39)
               for y in range(10, 90) for x in range(150, 160)), 'Text escaped its clip'
    assert any(0 < pixel(text_rows, x, y)[0] <= 128 and pixel(text_rows, x, y)[1] == 0
               for y in range(65, 88) for x in range(90, 140)), 'Text alpha/color missing'
    # Glyph placement and shapes are checked in tests/ui/text-checks.c.
    doubled = artifacts/'text-2x.bmp'
    passed(launch('--scene', 'ui.text', '--width', 160, '--height', 120,
                  '--scale', 2, '--capture', doubled))
    width, height, double_rows = runner.bmp_pixels(doubled)
    assert (width, height) == (320, 240)
    assert any(pixel(double_rows, x, y)[0] == 255
               for y in range(20, 120) for x in range(20, 260)), 'Text at 2x is missing'
    interaction = artifacts/'interaction.bmp'
    scripted = launch('--scene', 'ui.interaction',
                      '--script', 'ui.interaction-script',
                      '--frames', 3, '--width', 160, '--height', 160, '--capture', interaction)
    passed(scripted)
    assert 'UI-RELOAD retained' in scripted.stdout, scripted.stdout
    assert pixel(runner.bmp_pixels(interaction)[2], 50, 50) == (0, 255, 0)
    clicked = artifacts/'clicked.bmp'
    passed(launch('--script', 'ui.pointer-script', '--frames', 3, '--capture', clicked))
    assert pixel(runner.bmp_pixels(clicked)[2], 220, 150) == (103, 217, 192)
    calculator = artifacts/'calculator.bmp'
    calculator_state = artifacts/'calculator.json'
    result = launch('--scene', 'ui.calculator', '--script', 'ui.calculator-script',
                    '--frames', 4, '--height', 600, '--capture', calculator,
                    '--dump-state', calculator_state)
    passed(result)
    assert 'UI-CALCULATOR native keys and widgets passed' in result.stdout
    calculator_rows = runner.bmp_pixels(calculator)[2]
    nodes = json.loads(calculator_state.read_text())['nodes']
    focused = [n for n in nodes if n['focused']]
    assert len(focused) == 1 and focused[0]['pressed'], focused
    assert any(n['disabled'] for n in nodes), 'Disabled composed widget missing'
    button = focused[0]
    x, y = round(button['x']), round(button['y'] + button['height']/2)
    assert pixel(calculator_rows, x+1, y) == (168, 213, 255), 'Focus outline missing'
    assert pixel(calculator_rows, x+5, y) == (66, 89, 118), 'Pressed fill missing'
    terminal = artifacts/'terminal.bmp'
    terminal_state = artifacts/'terminal.json'
    result = launch('--scene', 'ui.terminal', '--script', 'ui.terminal-script',
                    '--frames', 5, '--capture', terminal, '--dump-state', terminal_state)
    passed(result)
    assert 'UI-TERMINAL native text, history, wheel and selection passed' in result.stdout
    terminal_rows = runner.bmp_pixels(terminal)[2]
    field = next(n for n in json.loads(terminal_state.read_text())['nodes'] if n['focused'])
    x, y = round(field['x']), round(field['y'])
    assert pixel(terminal_rows, x+15, y+9) == (66, 89, 118), 'Selection background missing'
    assert any(pixel(terminal_rows, cx, y+9) == (103, 217, 192)
               for cx in range(x+10, x+100)), 'Text caret missing'
    assert all(pixel(terminal_rows, 10, cy) == (16, 24, 39)
               for cy in range(60, 360)), 'Scrollback escaped viewport'
    for cursor_frames in (3, 5):
        cursor_capture = artifacts/f'terminal-cursor-{cursor_frames}.bmp'
        cursor_state = artifacts/f'terminal-cursor-{cursor_frames}.json'
        result = launch('--scene', 'ui.terminal', '--script', 'ui.terminal-cursor',
                        '--frames', cursor_frames, '--capture', cursor_capture, '--dump-state', cursor_state)
        passed(result)
        field = next(n for n in json.loads(cursor_state.read_text())['nodes'] if n['focused'])
        rows = runner.bmp_pixels(cursor_capture)[2]
        y = round(field['y']) + 9
        green = [x for x in range(round(field['x']) + 10, round(field['x'] + field['width']) - 10)
                 if pixel(rows, x, y) == (103, 217, 192)]
        assert len(green) >= 8 and green[-1] - green[0] + 1 == len(green), 'Block cursor is missing or clipped'
        if cursor_frames == 3:
            assert green[0] >= round(field['x']) + 40, 'Cursor did not advance over trailing spaces'
        else:
            assert 'UI-TERMINAL block cursor and spaces passed' in result.stdout
    contract = launch('--script', 'ui.event-contract', '--title', 'Custom test title')
    passed(contract)
    assert 'UI-EVENT copied named events passed' in contract.stdout
    passed(launch('--scene', 'ui.terminal', '--script', 'ui.terminal-script',
                  '--frames', 1, '--title', 'Short terminal test'))
    policy = launch('--scene', 'ui.policy-scene', '--script', 'ui.policy-scene', '--frames', 4)
    passed(policy)
    assert 'UI-POLICY custom native text policy passed' in policy.stdout, policy.stdout
    editor = artifacts/'editor.bmp'
    result = launch('--scene', 'ui.editor', '--script', 'ui.editor', '--frames', 4,
                    '--width', 300, '--height', 160, '--capture', editor)
    passed(result)
    assert 'UI-EDITOR horizontal scrolling and pointer selection passed' in result.stdout
    editor_rows = runner.bmp_pixels(editor)[2]
    assert all(pixel(editor_rows, 250, cy) == (16, 24, 39)
               for cy in range(50, 110)), 'Long input escaped its clip'
    quit_state = artifacts/'quit.json'
    quit_capture = artifacts/'quit.png'
    quitting = launch('--script', 'ui.quit-script', '--frames', 10,
                         '--dump-state', quit_state,
                         '--capture', quit_capture)
    passed(quitting)
    assert json.loads(quit_state.read_text())['frames'] == 3
    assert quit_capture.read_bytes().startswith(b'\x89PNG\r\n\x1a\n')
    failed = launch('--inject-error')
    assert failed.returncode != 0 and 'injected UI failure' in failed.stderr
    assert 'UI-CLEANUP 0 0 0 0' in failed.stdout, failed.stdout
    failed = launch('--driver', 'otium-invalid-driver')
    assert failed.returncode != 0 and 'UI-CLEANUP 0 0 0 0' in failed.stdout


@test('ui gpu direct', suite='gpu', needs=['ui'], timeout=300, parallel=False)
def direct(t):
    """Drawing straight to a window needs the window on screen, so this runs
    only with OTIUM_UI_VISIBLE=1; a window manager may otherwise keep test
    windows out of sight, and a hidden window draws no frames."""
    if t.environment().get('OTIUM_UI_VISIBLE') != '1':
        raise Skip('set OTIUM_UI_VISIBLE=1 to run tests that need a visible window')
    launch = launcher(t)
    artifacts = BUILD/'ui-test-artifacts'
    artifacts.mkdir(parents=True, exist_ok=True)
    state = artifacts/'direct.json'
    result = launch('--scene', 'ui.resize', '--script', 'ui.resize',
                    '--background', '--dump-state', state, headless=False)
    passed(result)
    assert 'UI-RENDER-MODE direct' in result.stdout, result.stdout
    assert 'UI-RESIZE layout, input and identity passed' in result.stdout
    assert json.loads(state.read_text())['width'] == 480
    contract = launch('--script', 'ui.renderer-contract', '--background', headless=False)
    passed(contract)
    assert 'UI-RENDERER target contract passed' in contract.stdout
    assert 'UI-RENDER-MODE direct' in contract.stdout
    _, _, rows = runner.bmp_pixels(artifacts/'direct-capture.bmp')
    assert pixel(rows, 0, 0) == (103, 217, 192)
