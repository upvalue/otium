"""Lint fixtures, library behavior, and command-line options."""
import json
import re
from harness import ROOT, case, test

case('lint checks', 'tests/lint/checks.ot')
case('lint unused', 'tests/lint/unused.ot')

@test('lint fixtures')
def fixtures(t):
    for path in sorted((ROOT / 'tests/lint/fixtures').glob('*.ot')):
        expected = sorted(code for line in path.read_text().splitlines()
                          if ';~' in line for code in re.findall(r'L\d{4}', line.split(';~', 1)[1]))
        result = t.run([ROOT / 'otium', 'lint', '--format=json', path])
        actual = [json.loads(line) for line in result.stdout.splitlines()]
        t.check(sorted(d['code'] for d in actual) == expected, path.name, result)
        t.check(result.status == int(any(d['severity'] == 'error' for d in actual)), result)
        for d in actual:
            t.check(d['path'] == str(path) and d['line'] > 0 and d['column'] > 0, d)

@test('lint cli')
def cli(t):
    path = t.scratch / 'example.ot'
    path.write_text('(if #t 1 (if #f 2 3))\n')
    for options, status in [((), 0), (('--deny-warnings',), 1),
                            (('--deny', 'if-chain'), 1), (('--allow', 'if-chain'), 0)]:
        t.expect(t.run([ROOT / 'otium', 'lint', '--format=short', *options, path]), status=status)
    t.expect(t.run([ROOT / 'otium', 'lint', '--allow', 'unknown', path]), status=2)
    t.expect(t.run([ROOT / 'otium', 'lint', '--format=bad', path]), status=2)
    t.expect(t.run([ROOT / 'otium', 'lint', '--rules']), contains=['L0001 if-chain'])
    t.expect(t.run([ROOT / 'otium', 'explain', 'L0001']), contains=['if-chain'])
    (t.scratch / 'project.ot').write_text('(lint :allow (if-chain))\n')
    t.expect(t.run([ROOT / 'otium', 'lint', '--deny-warnings', path]), stdout='')
    t.expect(t.run([ROOT / 'otium', 'lint', '--deny', 'if-chain', path]), status=1)
    (t.scratch / 'project.ot').write_text('(lint :allow (if-chains))\n')
    t.expect(t.run([ROOT / 'otium', 'lint', path]), status=2)
    (t.scratch / 'project.ot').write_text('(lint :oops (if-chain))\n')
    t.expect(t.run([ROOT / 'otium', 'lint', path]), status=2)
    (t.scratch / 'project.ot').unlink()
    path.write_text('(def (f) (def (plus a b) (+ a b)) (plus 2 2))\n')
    for options, status in [((), 0), (('--deny-warnings',), 1),
                            (('--deny', 'liftable-function'), 1),
                            (('--allow', 'liftable-function'), 0)]:
        t.expect(t.run([ROOT / 'otium', 'lint', '--format=short', *options, path]), status=status)
    t.expect(t.run([ROOT / 'otium', 'explain', 'L0002']), contains=['liftable-function', 'def-'])
    path.write_text('(def broken\n')
    result = t.expect(t.run([ROOT / 'otium', 'lint', '--format=json', path]), status=1)
    t.check(json.loads(result.stdout)['code'] == 'E0001', result)

@test('lint unused cli')
def unused_cli(t):
    path = t.scratch / 'example.ot'
    path.write_text('(ns example)\n(def (used) 1)\n(def (dead) 2)\n(used)\n')
    (t.scratch / 'broken.ot').write_text('(def broken\n')
    for options, status in [((), 0), (('--deny-warnings',), 1), (('--deny', 'unused-definition'), 1)]:
        result = t.expect(t.run([ROOT / 'otium', 'unused', '--format=json', *options, path]), status=status)
        found = [json.loads(line) for line in result.stdout.splitlines()]
        t.check([(d['code'], d['line']) for d in found] == [('L0501', 3)], result)
    t.expect(t.run([ROOT / 'otium', 'unused', '--allow', 'unused-definition', path]), stdout='')
    t.expect(t.run([ROOT / 'otium', 'unused', '--api', path]), stdout='')
    t.expect(t.run([ROOT / 'otium', 'unused', '--format=short', t.scratch]), contains=['nothing uses `dead`'])
    for bad in [(), ('--oops', path), ('--deny', 'unknown', path), (t.scratch / 'missing.ot',)]:
        t.expect(t.run([ROOT / 'otium', 'unused', *bad]), status=2)
