"""Otium check programs."""
from harness import case, test

case('optional parameters', 'tests/optional/checks.ot')
case('array equality', 'tests/equality/arrays.ot')
case('expander', 'tests/expander/checks.ot')
case('classes', 'tests/classes/checks.ot')
case('method cache', 'tests/classes/method-cache.ot')
case('records', 'tests/records/checks.ot', paths=['tests/records/fixtures'])
case('match', 'tests/match/checks.ot')
case('ui', 'tests/ui/checks.ot')
case('ui calculator', 'tests/ui/calculator-checks.ot', paths=['examples'])
case('ui editing', 'tests/ui/editing-checks.ot', paths=['examples'])
case('ui policy', 'tests/ui/policy-checks.ot')
case('otcl', 'tests/otcl.ot', paths=['examples/otcl'])
case('format', 'tests/format/checks.ot')
case('format corpus', 'tests/format/corpus.ot',
     arguments=['lib', 'examples', 'benchmarks'], timeout=120)
case('date', 'tests/date/checks.ot')
case('random', 'tests/random/checks.ot')
case('command', 'tests/command/checks.ot')
case('socket', 'tests/socket/checks.ot')
case('bytes', 'tests/bytes/checks.ot')
case('9p messages', 'tests/ninep/message.ot')
case('9p', 'tests/ninep/checks.ot')


@test('path')
def path(t):
    """Paths as text in both styles, and files in a directory of the test's own."""
    t.expect(t.otium('tests/path/checks.ot', '--', str(t.scratch)), contains=['checks passed'])
