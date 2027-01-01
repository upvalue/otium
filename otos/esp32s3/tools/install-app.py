#!/usr/bin/env python3
"""Copy an app to the board over Wi-Fi, and start it.

    OTIUM_DEV_TOKEN=... install-app.py tcp:HOST:7888 FOLDER

FOLDER has app.ot, whose (view) returns the app's widgets, and any other
modules it requires: weather.api is weather/api.ot. The board has to be in
development mode, which shows the address and the token. Every file is sent,
and takes the place of the version on the board once all of them are there.
Files and folders whose names start with a dot are left out.

If the app is already running, its modules are loaded again and keep what they
hold with defonce.
"""
import os
import subprocess
import sys
import tempfile

root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))


def string(text):
    """text as an Otium string literal."""
    escapes = {'"': '\\"', '\\': '\\\\', '\n': '\\n', '\t': '\\t', '\r': '\\r'}
    return '"' + ''.join(escapes.get(c) or (c if c >= ' ' else f'\\x{ord(c):x};') for c in text) + '"'


def evaluate(socket, code):
    """Evaluate code in the home namespace. It goes by file, since it can be
    longer than a command line may be."""
    with tempfile.NamedTemporaryFile('w', suffix='.ot', encoding='utf-8') as file:
        file.write(code)
        file.flush()
        result = subprocess.run([f'{root}/tools/otium-dev', 'eval', '--socket', socket, '--ns', 'home',
                                 '--timeout', '60', '--file', file.name], capture_output=True, text=True)
    if result.returncode:
        sys.exit((result.stderr + result.stdout).strip())


def files(folder):
    for path, folders, names in os.walk(folder):
        folders[:] = sorted(name for name in folders if name[0] != '.')
        for name in sorted(names):
            if name[0] != '.':
                full = os.path.join(path, name)
                yield os.path.relpath(full, folder).replace(os.sep, '/'), full


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__.strip())
    socket, folder = sys.argv[1:]
    if not os.path.isfile(os.path.join(folder, 'app.ot')):
        sys.exit(f'{folder} has no app.ot')
    contents = []
    for name, full in files(folder):
        try:
            with open(full, encoding='utf-8', newline='') as file:
                contents.append((name, file.read()))
        except UnicodeDecodeError:
            sys.exit(f'{name} is not text, which is all this can send')
    evaluate(socket, '(begin-install!)')
    for name, text in contents:
        evaluate(socket, f'(install-file! {string(name)} {string(text)})')
        print(name)
    evaluate(socket, '(finish-install!)')
    print(f'installed {len(contents)} files')


if __name__ == '__main__':
    main()
