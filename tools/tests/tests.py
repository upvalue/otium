"""The launcher, generated files, the runtime reference and doc locations."""
import json
import re
import shutil
import sys

from harness import ROOT, test
from otium_tools import TARGET


def launcher(t):
    """A copy of ./otium whose runtime is a stub that prints its arguments as JSON."""
    root = t.scratch / 'otium launcher'
    root.mkdir()
    shutil.copy2(ROOT / 'otium', root / 'otium')
    stub = root / f'build/{TARGET}/default/otium'
    stub.parent.mkdir(parents=True)
    stub.write_text('#!/usr/bin/env python3\nimport json,sys\nprint(json.dumps(sys.argv[1:]))\n')
    stub.chmod(0o755)
    env = {'OTIUM_BUILD': None}

    def run(*args, status=0):
        result = t.run([root / 'otium', *args], cwd='/', env=env)
        t.expect(result, status=status)
        return json.loads(result.stdout) if status == 0 else None
    return root, stub, run


@test('launcher')
def launcher_dispatch(t):
    root, stub, run = launcher(t)
    t.check(run() == [])
    args = ['--path', 'with spaces', 'program.ot', '--', '', 'λ', '--', '--help']
    t.check(run(*args) == args, 'arguments were not preserved')
    tools = str(root / 'lib/otium/tools')
    t.check(run('fmt', 'a.ot', '--check') ==
            ['--no-project', f'{tools}/fmt.ot', '--', 'a.ot', '--check'], 'fmt')
    for tool in ('lint', 'explain'):
        t.check(run(tool, 'a.ot') == [f'{tools}/{tool}.ot', '--', 'a.ot'], tool)
    stub.unlink()
    run('x.ot', status=127)


@test('generated')
def generated(t):
    for tool in ('generate-cli.py', 'generate-reference.py', 'generate-diagnostics.py'):
        t.expect(t.run([sys.executable, ROOT / 'tools' / tool, '--check']))


def builtin_names(t):
    """The names in the C runtime's builtin tables, as they are bound."""
    source = ''.join(path.read_text() for path in (ROOT / 'c/src').glob('*.c'))
    names = re.findall(r'^\s*\{"([^"]+)", \d+, (?:\d+|ANY),|\}, \{"([^"]+)", \d+, (?:\d+|ANY),', source, re.M)
    names = [first or second for first, second in names]
    names += ['otium.ffi/' + name for name in re.findall(r'^\s*FFI\("([^"]+)",', source, re.M)]
    t.check(len(names) > 250 and 'car' in names, 'cannot read the builtin tables:', len(names))
    return names


@test('namespaced builtins')
def namespaced_builtins(t):
    """A builtin installed into another namespace, such as otium.ffi/, has a name core
    doesn't use: it would hide core's inside that namespace, where lint can't see it."""
    names = builtin_names(t)
    core = {name for name in names if '/' not in name}
    prelude = (ROOT / 'lib/otium/core.ot').read_text()
    core.update(re.findall(r'^\((?:def-?|defmacro|defonce|defparam)\s+\(?([^\s()]+)', prelude, re.M))
    for name in names:
        if '/' in name:
            t.check(name.split('/', 1)[1] not in core, 'hides a core name:', name)


@test('runtime reference')
def reference(t):
    """Every C builtin and core form is documented, and prelude definitions have docstrings.
    Internal (%) and namespaced builtins, such as otium.ffi/ and otium.process/, are exempt."""
    required = {name for name in builtin_names(t)
                if not name.startswith('%') and '/' not in name}
    expander = (ROOT / 'lib/otium/expander.ot').read_text()
    forms = expander.split('(def- expander-core-forms')[1].split('))')[0]
    required.update(re.findall(r'[^\s()\']+', forms))
    entries = json.loads((ROOT / 'lib/catalog/runtime.json').read_text())
    t.check(not required - entries.keys(), 'undocumented:', sorted(required - entries.keys()))
    prelude = (ROOT / 'lib/otium/core.ot').read_text()
    # A parameter list, allowing two levels of nested parentheses.
    params = r'(?:[^()\n]|\((?:[^()\n]|\([^()\n]*\))*\))*\)'
    pattern = rf'^\((?:def\s+\(([^\s()]+){params}|defmacro\s+([^\s()]+)\s+\({params})'
    for match in re.finditer(pattern, prelude, re.M):
        name = match[1] or match[2]
        if name.startswith('%'):
            continue
        t.check(prelude[match.end():].lstrip().startswith('"'), 'missing source docstring:', name)
        # The prelude may wrap a builtin, such as read-string, which keeps its catalog entry.
        t.check(name in required or name not in entries,
                'documented in both the prelude and lib/catalog/runtime.json:', name)


@test('docs')
def docs(t):
    t.expect(t.run([ROOT / 'tools/check-docs']))


@test('c lint')
def c_lint(t):
    """Runtime errors and text building go through the shared helpers."""
    t.expect(t.run([ROOT / 'c/tools/c-lint']))


@test('library boundary')
def library_boundary(t):
    """otium.* works without other libraries, so it never uses ext.*. Docstrings and comments may name it."""
    for path in sorted((ROOT / 'lib/otium').rglob('*.ot')):
        text = re.sub(r'"(?:\\.|[^"\\])*"|;[^\n]*', '', path.read_text())
        found = re.search(r'\bext\.[a-z][\w.-]*', text)
        t.check(not found, f'{path.relative_to(ROOT)} uses', found and found.group())


@test('namespace reference')
def namespace_reference(t):
    """Export public bindings and module prose without loading the UI backend."""
    (t.scratch / 'lib').symlink_to(ROOT / 'lib', target_is_directory=True)
    (t.scratch / 'c').symlink_to(ROOT / 'c', target_is_directory=True)
    (t.scratch / 'docs').mkdir()
    t.expect(t.run([ROOT / 'otium', ROOT / 'tools/export-reference.ot'], cwd=t.scratch))
    generated = (t.scratch / 'docs/reference.json').read_text()
    t.check(generated == (ROOT / 'docs/reference.json').read_text(), 'reference needs regeneration')
    namespaces = {ns['name']: ns for ns in json.loads(generated)['namespaces']}
    t.check({'otium.core', 'otium.thread', 'otium.ui'} <= set(namespaces))
    for ns in namespaces.values():
        t.check(bool(ns['doc']), 'missing module docstring:', ns['name'])
        names = [entry['name'] for entry in ns['entries']]
        t.check(names == sorted(set(names)), 'entries must be unique and sorted')
        for entry in ns['entries']:
            if 'source' in entry:
                source = entry['source']
                line = (ROOT / source['file']).read_text().splitlines()[source['line'] - 1]
                t.check(entry['name'] in line, 'incorrect source link:', entry['name'])
    ui = {entry['name']: entry for entry in namespaces['otium.ui']['entries']}
    t.check(ui['measure']['signatures'][0]['text'] == '(measure widget limits)')
    window = {entry['name']: entry for entry in namespaces['ext.ui.window']['entries']}
    t.check(window['run']['signatures'][0]['text'] == '(run)')
    t.check('sync-text!' not in window, 'private helper exported')
    t.check(ui['Widget']['kind'] == 'abstract')
    t.check(ui['Widget']['fields'] == [])
    t.check(ui['Label']['kind'] == 'class' and ui['Label']['parent'] == 'Widget')
    label = {field['name']: field for field in ui['Label']['fields']}
    t.check(label['text']['required'] and 'default' not in label['text'])
    t.check(label['wrap']['default'] == '#t')
    text = {field['name']: field for field in ui['TextField']['fields']}
    t.check(text['value']['default'] == '""')
    t.check(text['positions']['state'] and text['positions']['default'] == '[]')
    root = {field['name']: field for field in ui['Root']['fields']}
    t.check(root['focus']['default'] == '(make Focus)')
    t.check(ui['LayoutStyle']['kind'] == 'record' and ui['LayoutStyle']['immutable'])
    t.check([field['name'] for field in ui['MeasureLimits']['fields']] ==
            ['width', 'height', 'width-mode', 'height-mode', 'scale'])
    for entry in ui.values():
        if entry['kind'] in ('class', 'abstract', 'record'):
            t.check(bool(entry['doc']) and entry['doc'] != 'Class or abstract dispatch type.',
                    'missing type documentation:', entry['name'])
    t.check('Resolve a palette keyword' in ui['color']['doc'])
    t.check('`reconcile!`' in namespaces['otium.ui']['doc'])
    core = {entry['name']: entry for entry in namespaces['otium.core']['entries']}
    t.check('+' in core and 'map' in core, 'core must include builtins and prelude')


@test('class reference source')
def class_reference_source(t):
    """Keep defaults as source, including multiline expressions, without executing them."""
    (t.scratch / 'fixture.ot').write_text('''; A class with source-preserved defaults.
;; Unicode λ and `code` survive extraction.
(defclass Sample :is Parent
  required
  (optional :init nil :accessor sample-optional)
  (state :state #t :init (error
                         "do not evaluate")))
''')
    exporter = (ROOT / 'tools/export-reference.ot').read_text()
    driver = exporter.rsplit('(export)', 1)[0] + '''
(write-file "type.json"
  (json/encode (json-ready ((get (definitions "fixture.ot") "Sample") :type))))
'''
    script = t.scratch / 'check.ot'
    script.write_text(driver)
    t.expect(t.run([ROOT / 'otium', script], cwd=t.scratch))
    entry = json.loads((t.scratch / 'type.json').read_text())
    t.check(entry['doc'] == 'A class with source-preserved defaults.\nUnicode λ and `code` survive extraction.')
    t.check(entry['parent'] == 'Parent')
    fields = entry['fields']
    t.check(fields[0] == {'name': 'required', 'required': True})
    t.check(fields[1]['default'] == 'nil' and fields[1]['accessor'] == 'sample-optional')
    t.check(fields[2]['state'] and fields[2]['default'] == '(error\n                         "do not evaluate")')


@test('dev data reader')
def dev_data_reader(t):
    from otium_tools import dev

    t.check(dev.read('{:value [1 #f nil :ready]}') ==
            {dev.Keyword('value'): [1, False, None, dev.Keyword('ready')]})
    text = ''.join(map(chr, range(32))) + '"\\λ😀'
    encoded = dev.encode(text)
    t.check(dev.read(encoded) == text, 'string round trip')
    script = t.scratch / 'string.ot'
    script.write_text('(write ' + encoded + ')\n')
    result = t.expect(t.otium(script))
    t.check(dev.read(result.stdout) == text, 'runtime string round trip')
    # A separate process bounds the regression for mismatched delimiters.
    program = '''from otium_tools import dev
for text in [')', '(]', '[}', '{)', '{:a}', '"trailing\\\\', '"\\\\q"', '{[] 1}']:
    try:
        dev.read(text)
    except ValueError:
        continue
    raise AssertionError(repr(text))
'''
    t.expect(t.run([sys.executable, '-c', program], timeout=5,
                   env={'PYTHONPATH': str(ROOT / 'tools')}))


@test('dev raw command status')
def dev_raw_command_status(t):
    import contextlib
    import io
    from otium_tools import dev_cli

    class FailedConnection:
        def request(self, op):
            return {'ok': False, 'condition': {'message': 'cannot ' + op}}

    for operation in ('interrupt', 'continue', 'abort'):
        args = dev_cli.parser().parse_args([operation, '--raw'])
        with contextlib.redirect_stdout(io.StringIO()):
            t.check(dev_cli.command(args, FailedConnection()) == dev_cli.FAILED,
                    operation, 'hid the failure in raw mode')
