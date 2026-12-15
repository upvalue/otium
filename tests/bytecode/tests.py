"""The bytecode compiler (lib/otium/compiler/bytecode.ot), which compiles
everything a VM process evaluates: representative forms give the same values
and errors on the VM as natively, and every boot source form compiles."""
import os

from harness import ROOT, Skip, test
from otium_tools import BUILD

LIB = ROOT / 'lib'
CHECKS = ROOT / 'tests/bytecode/checks.ot'

# Forms native code evaluates differently, as it did before the bytecode
# compiler: the message for a captured binding read before it's defined, and
# reading a boxed variable after a later argument has assigned it.
NATIVE_DIFFERS = {
    '(let () (def (f) g) (f) (def g 5))',
    '(let ((n 0)) (let ((inc (fn () (set! n (+ n 1)) n))) (inc) (inc) (list n (inc))))',
}


def outcomes(stdout):
    return [line for line in stdout.splitlines() if line.split(' => ')[0].strip() not in NATIVE_DIFFERS]


@test('bytecode checks', timeout=120)
def checks(t):
    arguments = ['--no-project', '-L', LIB, CHECKS, '--', LIB, ROOT / 'c/src/primitives.ot']
    vm = t.expect(t.otium('--c.vm', *arguments), contains=[' 0  failures'])
    if os.environ.get('OTIUM_VM'):
        return
    native = t.expect(t.otium(*arguments), contains=[' 0  failures'])
    t.check(outcomes(native.stdout) == outcomes(vm.stdout), 'forms differ between the VM and native code',
            f'--- vm\n{vm.stdout}--- native\n{native.stdout}')


@test('bytecode seed')
def seed(t):
    """The checked-in seed is the boot file this build makes, so a fresh
    checkout builds the same one; just vm-seed refreshes it."""
    built = BUILD / 'otium-vm.boot'
    if not built.exists():
        raise Skip('this build embeds the seed instead of building a boot file')
    t.check(built.read_bytes() == (ROOT / 'c/otium-vm.boot').read_bytes(),
            'c/otium-vm.boot is out of date: run just vm-seed')
