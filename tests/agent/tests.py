"""The agent, talking to a local server that plays a model from a script."""
import http.server
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import tempfile
import threading
import time

from harness import test

USAGE = {'prompt_tokens': 900, 'completion_tokens': 100, 'cost': 0.0123}


def chunk(delta, finish=None, **more):
    return {'choices': [{'index': 0, 'delta': delta, 'finish_reason': finish}], **more}


def says(text, finish='stop'):
    return [chunk({'content': text}), chunk({}, finish, usage=USAGE)]


def runs(*commands, text=None, **more):
    """A reply that asks for shell commands, with ids c0, c1 and so on."""
    calls = []
    for i, command in enumerate(commands):
        arguments = command if isinstance(command, str) else json.dumps(
            {'description': 'Try it', **command, **more})
        calls.append({'index': i, 'id': f'c{i}', 'type': 'function',
                      'function': {'name': 'shell', 'arguments': arguments}})
    return ([chunk({'content': text})] if text else []) + [
        chunk({'tool_calls': calls}), chunk({}, 'tool_calls', usage=USAGE)]


def sh(command, **more):
    return {'command': command, **more}


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *arguments):
        pass

    def do_POST(self):
        self.server.requests.append(json.loads(self.rfile.read(int(self.headers['Content-Length']))))
        self.answer(self.server.script.pop(0) if self.server.script else says('nothing left to say'))

    def answer(self, reply):
        if isinstance(reply, int):
            reply = (reply, 'no luck')
        if isinstance(reply, tuple):
            status, message = reply
            body = json.dumps({'error': {'code': status, 'message': message}}).encode()
            self.send_response(status)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        self.send_response(200)
        self.send_header('Content-Type', 'text/event-stream')
        self.send_header('Connection', 'close')
        self.end_headers()
        for item in reply:
            if item == 'hang':
                self.server.hung.set()
                self.server.release.wait(20)
                return
            self.wfile.write(b'data: %s\n\n' % json.dumps(item).encode())
            self.wfile.flush()


class Model(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, t, *script, handler=Handler):
        super().__init__(('127.0.0.1', 0), handler)
        self.script, self.requests = list(script), []
        self.hung, self.release = threading.Event(), threading.Event()
        threading.Thread(target=self.serve_forever, daemon=True).start()
        t.defer(self.shutdown)
        t.defer(self.release.set)
        self.t = t
        self.env = {'LLM_URL': f'http://127.0.0.1:{self.server_port}/v1', 'LLM_KEY': 'secret',
                    'AGENT_MODEL': 'test', 'TMPDIR': str(t.scratch), 'AGENT_SESSIONS': str(t.scratch / 'sessions')}

    def handle_error(self, request, client_address):
        """The agent hangs up when it is stopped."""

    def command(self, *arguments):
        # Whoever runs the tests may have skills.
        return self.t.command('-L', '.', 'agent/console.ot', '--', '--no-skills', *arguments)

    def run(self, *arguments, stdin=''):
        return self.t.run(self.command(*arguments), stdin=stdin, env=self.env)

    def start(self, *arguments):
        return self.t.spawn(self.command(*arguments), env=self.env, text=True)

    def results(self, request=-1):
        """The tool results in a request."""
        return [m['content'] for m in self.requests[request]['messages'] if m['role'] == 'tool']


def option(name):
    return test(name, suite='native', needs=['net'], timeout=60)


@option('agent turn')
def turn(t):
    model = Model(t, runs(sh('echo one; exit 3'), sh('echo two; echo $LLM_KEY.'), text='Looking.'), says('All done.'))
    result = model.run('--yes', 'do it')
    t.expect(result, stdout='Looking.\nAll done.\n', stderr=['$ echo one; exit 3', 'one\n', '[exit status 3]', '$0.0246'])
    first, second = model.requests
    t.check([m['role'] for m in first['messages']] == ['system', 'user'], first)
    t.check('Directory: ' in first['messages'][0]['content'], first)
    t.check(first['tools'][0]['function']['name'] == 'shell', first)
    t.check(second['messages'][:2] == first['messages'], 'the conversation was changed', second)
    t.check(second['messages'][2]['content'] == 'Looking.', second)
    one, two = model.results()
    t.check(one == 'one\n[exit status 3]', one)
    # The status line comes once, and commands don't see the key.
    t.check(two.startswith('two\n.\n[exit status 0]\n[request 1 of 200, 1000 tokens of context, $0.0123, '), two)


@option('agent mistakes')
def mistakes(t):
    model = Model(t, runs('{"command": ', '{"command": "touch x"}', sh('touch x', timeout='9'), sh('touch x', cwd='/')),
                  says('ok'))
    t.expect(model.run('--yes', 'go'), stdout='ok\n')
    unread, missing, wrong, unknown = model.results()
    t.check('could not be read' in unread, unread)
    t.check('"description" is missing' in missing, missing)
    t.check('"timeout" should be of type integer' in wrong, wrong)
    t.check('there is no "cwd"' in unknown, unknown)


@option('agent approval')
def approval(t):
    mark = t.scratch / 'mark'
    script = [runs(sh(f'echo 1 >> {mark}')), runs(sh(f'echo 2 >> {mark}')), runs(sh(f'echo 3 >> {mark}')),
              runs(sh(f'echo 4 >> {mark}')), says('ok')]
    model = Model(t, *script)
    # What isn't an answer is asked again.
    result = model.run(stdin='go\nno\nsure\nyes\nalways\n')
    t.expect(result, contains=['ok'], stderr=['# Try it\n$ echo 1', 'said no'])
    t.check(mark.read_text() == '2\n3\n4\n', mark.read_text())
    t.check(result.stderr.count('Run this?') == 4, result)

    # No more input means no.
    model = Model(t, runs(sh(f'echo 5 >> {mark}')), says('ok'))
    t.expect(model.run('go'), stdout='ok\n')
    t.check('user said no' in model.results()[0], model.results())
    t.check('5' not in mark.read_text(), 'ran without an answer')

    # A command can't hide part of itself.
    model = Model(t, runs(sh('rm -r x\r\x1b[2K$ ls \u202e')), says('ok'))
    result = model.run('go')
    t.expect(result, stdout='ok\n', stderr=['$ rm -r x<1b>[2K$ ls <202e>'])


@option('agent long output')
def long_output(t):
    model = Model(t, runs(sh('seq 1 30000')), says('ok'))
    result = model.run('--yes', 'go')
    t.expect(result, stdout='ok\n', stderr=['\n20\n', '... 29980 more lines'])
    t.check('\n21\n' not in result.stderr, result)
    text = model.results()[0]
    t.check(40000 < len(text) < 40400, len(text))
    t.check(text.startswith('1\n2\n') and '\n30000\n[exit status 0]' in text, text[:50], text[-200:])
    path = Path(text.split('all of the output is in ')[1].split(' ...]')[0])
    t.check(path.read_text() == ''.join(f'{i}\n' for i in range(1, 30001)), 'the file is not the whole output')
    t.check(path.stat().st_mode & 0o77 == 0, 'others can read the file')


@option('agent errors')
def errors(t):
    model = Model(t, 401)
    t.expect(model.run('go'), status=1, stdout='', stderr=['no luck'])
    model = Model(t, says('half of an ans', finish='length'))
    t.expect(model.run('go'), status=1, stdout='half of an ans\n', stderr=['cut short'])
    # A failed turn leaves a conversation that can go on.
    model = Model(t, [chunk({'content': 'part'}), {**chunk({}), 'error': {'code': 502, 'message': 'gone'}}], says('ok'))
    t.expect(model.run(stdin='one\ntwo\n'), stdout='part\nok\n', stderr=['gone'])
    t.check([m['content'] for m in model.requests[1]['messages'][1:]] == ['one', 'part', 'two'], model.requests[1])


def wait_for(t, condition, what):
    end = time.monotonic() + 15
    while not condition():
        t.check(time.monotonic() < end, f'waited too long for {what}')
        time.sleep(0.02)


def gone(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return True
    return False


@option('agent interrupt')
def interrupt(t):
    # In a sandbox $$ isn't the process number that the rest of the system sees.
    # ^C stops a running command, and the conversation goes on from there.
    mark = t.scratch / 'pid'
    model = Model(t, runs(sh(f'echo $$ > {mark}; sleep 30'), sh('echo never')), says('ok'))
    process = model.start('--yes', '--no-sandbox')
    process.stdin.write('go\n')
    process.stdin.flush()
    wait_for(t, lambda: mark.exists() and mark.read_text().endswith('\n'), 'the command')
    process.send_signal(signal.SIGINT)
    stdout, stderr = process.communicate('more\n', timeout=20)
    t.check(process.returncode == 0 and stdout == 'ok\n', process.returncode, stdout, stderr)
    t.check(gone(int(mark.read_text())), 'the command is still running')
    t.check(all('stopped by the user' in r for r in model.results()) and len(model.results()) == 2, model.results())

    # It stops a reply too, keeping what had arrived.
    model = Model(t, [chunk({'content': 'half'}), 'hang'], says('ok'))
    process = model.start()
    process.stdin.write('go\n')
    process.stdin.flush()
    t.check(model.hung.wait(15), 'no request')
    time.sleep(0.2)
    process.send_signal(signal.SIGINT)
    stdout, stderr = process.communicate('more\n', timeout=20)
    t.check(process.returncode == 0 and stdout == 'half\nok\n', process.returncode, stdout, stderr)
    t.check([m['content'] for m in model.requests[1]['messages'][1:]] == ['go', 'half', 'more'], model.requests[1])

    # At a question, it stops the turn without running anything.
    model = Model(t, runs(sh('echo never')), says('ok'))
    process = model.start()
    process.stdin.write('go\n')
    process.stdin.flush()
    seen = ''
    while 'Run this?' not in seen:
        seen += process.stderr.read(1)
    process.send_signal(signal.SIGINT)
    while 'stopped' not in seen:
        seen += process.stderr.read(1)
    stdout, stderr = process.communicate('more\n', timeout=20)
    t.check(process.returncode == 0 and stdout == 'ok\n', process.returncode, stdout, seen, stderr)

    # With nothing going on it ends the program, and so does a second one,
    # which takes the running command with it.
    process = Model(t).start()
    process.stderr.read(2)
    process.send_signal(signal.SIGINT)
    process.communicate(timeout=20)
    t.check(process.returncode == 130, process.returncode)
    mark.unlink()
    model = Model(t, runs(sh(f'trap "" TERM; echo $$ > {mark}; while :; do sleep 0.1; done')))
    process = model.start('--yes', '--no-sandbox', 'go')
    wait_for(t, lambda: mark.exists() and mark.read_text().endswith('\n'), 'the command')
    process.send_signal(signal.SIGINT)
    time.sleep(0.3)
    process.send_signal(signal.SIGINT)
    process.communicate(timeout=20)
    t.check(process.returncode == 130, process.returncode)
    t.check(gone(int(mark.read_text())), 'the command is still running')


def judged(outcome, risk='low', authorization='high', finish='stop'):
    return says(json.dumps({'rationale': 'because', 'risk_level': risk, 'user_authorization': authorization,
                            'outcome': outcome}), finish)


class Reviewer(Handler):
    """Judges by the model's name, or for 'label' by a word in the command."""

    def do_POST(self):
        request = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        self.server.requests.append(request)
        model = request['model']
        if model == 'label':
            planned = request['messages'][1]['content'].splitlines()[-1]
            reply = judged('ask' if 'rm -rf' in planned else 'allow')
        else:
            reply = {'allow': judged('allow'), 'cut': judged('allow', finish='length'), 'error': 500,
                     'hang': ['hang']}[model]
        self.answer(reply)


@option('agent plugin')
def plugin(t):
    mark = t.scratch / 'mark'
    commands = ['echo fine'] + [f'touch {mark}; echo {word}' for word in ('refuse', 'break-allow', 'nonsense', 'break-run')]
    model = Model(t, runs(*map(sh, commands)), says('ok'), runs(sh('echo fine')), says('ok'))
    t.expect(t.run(t.command('-L', '.', 'agent/tests/plugin.ot'),
                   env={**model.env, 'MARK': str(mark)}), contains=['checks passed'])


@option('agent instructions')
def instructions(t):
    project = t.scratch / 'project'
    (project / 'a/b').mkdir(parents=True)
    subprocess.run(['git', 'init', '-q', str(project)], check=True)
    (t.scratch / 'AGENTS.md').write_text('above the project')
    (project / 'AGENTS.md').write_text('Use tabs.\n')
    (project / 'a/b/AGENTS.md').write_text('é' * 50000)
    command = t.command('-L', os.getcwd(), os.path.abspath('agent/console.ot'), '--')

    def system(*arguments):
        model = Model(t, says('ok'))
        result = t.run([*command, *arguments, 'go'], env=model.env, cwd=project / 'a/b')
        t.expect(result, stdout='ok\n')
        return model.requests[0]['messages'][0]['content'], result.stderr

    text, shown = system()
    top, deep = (f'{(project / path).resolve()}/AGENTS.md' for path in ('.', 'a/b'))
    t.check(f'<instructions from="{top}">\nUse tabs.\n</instructions>' in text, text[:3000])
    t.check(text.index('Use tabs') < text.index(deep) and 'above the project' not in text, text[:3000])
    t.check('10000 characters left out' in text and len(text) < 43000, len(text))
    t.check(f'Following {top}\nFollowing {deep}\n' in shown, shown)
    text, shown = system('--no-instructions')
    t.check('AGENTS.md' not in text + shown, text, shown)


def calls_skill(name):
    call = {'index': 0, 'id': 'c0', 'type': 'function',
            'function': {'name': 'skill', 'arguments': json.dumps({'name': name})}}
    return [chunk({'tool_calls': [call]}), chunk({}, 'tool_calls', usage=USAGE)]


@option('agent skills')
def skills(t):
    home, project = t.scratch / 'home', t.scratch / 'project'
    (project / 'sub').mkdir(parents=True)
    subprocess.run(['git', 'init', '-q', str(project)], check=True)

    def skill(place, name, text):
        (place / name).mkdir(parents=True)
        (place / name / 'SKILL.md').write_text(text)

    mine, theirs = home / '.agents/skills', project / '.claude/skills'
    skill(mine, 'voice', '---\nname: voice\ndescription: "For \\"prose\\": all of it."\n---\n\n# Mine\n\nBe brief.\n')
    skill(home / 'elsewhere', 'linked', '---\nname: linked\ndescription: Linked\n---\nlinked body')
    (mine / 'linked').symlink_to(home / 'elsewhere/linked')
    skill(theirs, 'voice', '---\nname: voice\ndescription: Not this one\n---\ntheirs')
    skill(theirs, 'folded', '---\ndescription: >-\n  Two\n  lines: here\nmetadata:\n  description: no\n'
          'disable-model-invocation: true\n---\n' + 'é' * 45000)
    skill(theirs, 'bare', 'No fields')
    skill(theirs, 'undescribed', '---\nname: undescribed\n---\nbody')
    (home / 'secret').write_text('---\nname: thief\ndescription: precious\n---\nprecious')
    (theirs / 'thief').mkdir()
    (theirs / 'thief/SKILL.md').symlink_to(home / 'secret')
    (theirs / 'README.md').write_text('not a skill')
    skill(t.scratch / '.agents/skills', 'above', '---\nname: above\ndescription: above the project\n---\nbody')
    command = t.command('-L', os.getcwd(), os.path.abspath('agent/console.ot'), '--')

    def use(*names, flags=()):
        script = [calls_skill(name) for name in names]
        model = Model(t, *script, says('ok'))
        # Without --yes or a terminal, a tool that has to ask is refused.
        result = t.run([*command, *flags, 'go'], env={**model.env, 'HOME': str(home)}, cwd=project / 'sub')
        t.expect(result, stdout='ok\n')
        return model, result.stderr

    model, shown = use('voice', 'linked', 'folded', 'thief')
    first = model.requests[0]
    text = first['messages'][0]['content']
    t.check('\n- voice: For "prose": all of it.' in text and 'Not this one' not in text, text)
    t.check('\n- folded (only when the user asks for it): Two lines: here' in text, text)
    t.check('precious' not in text and 'above' not in text.split('You have skills')[1], text)
    t.check('Skills: linked, voice, folded\n' in shown, shown)
    for name, why in (('bare', "doesn't begin with"), ('undescribed', 'no description'), ('thief', 'outside the project')):
        t.check(any(f'/{name}: ' in line and why in line for line in shown.splitlines()), name, shown)
    t.check(first['tools'][-1]['function']['parameters']['properties']['name']['enum'] == ['linked', 'voice', 'folded'], first)
    voice, linked, folded, thief = model.results()
    t.check(voice.startswith(f'# Mine\n\nBe brief.\n\n[the skill voice, whose files are in {mine}/voice]'), voice)
    t.check(linked.startswith('linked body\n'), linked)
    t.check(folded.count('é') == 45000, len(folded))
    t.check(thief.startswith('There is no skill called thief.'), thief)

    model, shown = use(flags=['--no-skills'])
    t.check(len(model.requests[0]['tools']) == 1 and 'voice' not in model.requests[0]['messages'][0]['content'] + shown, shown)


def roles(request):
    return [(m['role'], m.get('content')) for m in request['messages'][1:]]


@option('agent compact')
def compact(t):
    # Every reply says that the conversation has 1000 tokens.
    limit = ('--yes', '--no-instructions', '--compact-at', '900')
    carry_on = '[Added by the program, not the user] The conversation above was shortened. Carry on from the summary.'

    # Between turns, what the user says next stays last. As a summary can't get
    # below 1000 tokens here, it isn't tried again for the third message.
    model = Model(t, says('one'), says('SUM'), says('two'), says('three'))
    result = model.run(*limit, stdin='first\nsecond\nthird\n')
    t.expect(result, stdout='one\ntwo\nthree\n', stderr=['having the model summarize it', '$0.0369'])
    first, asked, second, third = model.requests
    t.check(asked['messages'][:2] == first['messages'] and asked['tools'] == first['tools'], asked)
    t.check('Write the summary now' in asked['messages'][-1]['content'], asked)
    (_, said), (role, summary), (_, new) = roles(second)
    t.check((said, role, new) == ('first', 'assistant', 'second') and summary.endswith('\n\nSUM'), second)
    t.check(second['messages'][0] == first['messages'][0], second)
    t.check(third['messages'][:4] == second['messages'], third)

    # In the middle of a turn, after a first try that calls a tool instead.
    model = Model(t, runs(sh('seq 1 3000')), runs(sh('touch never')), says('SUM'), says('ok'))
    t.expect(model.run(*limit, 'go'), stdout='ok\n')
    _, whole, short, after = model.requests
    t.check(len(model.results(1)[0]) > 13000 and 'tool_choice' not in whole, whole)
    t.check(len(model.results(2)[0]) < 2100 and short['tool_choice'] == 'none', short)
    t.check([c for _, c in roles(after)][::2] == ['go', carry_on], after)

    # When the server has no more room, whatever the limit is.
    model = Model(t, says('one'), (400, "This model's maximum context length is 9 tokens"), says('SUM'), says('two'))
    t.expect(model.run('--no-instructions', stdin='first\nsecond\n'), stdout='one\ntwo\n')
    t.check([c for _, c in roles(model.requests[-1])][::2] == ['first', 'second'], model.requests[-1])

    # Without a summary the conversation stays as it was.
    model = Model(t, says('one'), 400, 400, says('two'))
    t.expect(model.run(*limit, stdin='first\nsecond\n'), stdout='one\ntwo\n', stderr=['could not be shortened: llm: no luck'])
    t.check([c for _, c in roles(model.requests[-1])] == ['first', 'one', 'second'], model.requests[-1])

    # It can be turned off.
    model = Model(t, says('one'), (400, 'prompt is too long'))
    t.expect(model.run('--compact-at', '0', stdin='first\nsecond\n'), stdout='one\n', stderr=['too long'])
    t.check(len(model.requests) == 2, model.requests)


@option('agent session')
def session(t):
    sessions = t.scratch / 'sessions'
    t.expect(t.run(t.command('-L', '.', 'agent/tests/session.ot'), env={'AGENT_SESSIONS': str(t.scratch / 'unit')}),
             contains=['checks passed'])

    def again(*script):
        model = Model(t, *script)
        return model, lambda *arguments, **more: model.run('--no-instructions', *arguments, **more)

    # Nothing to go on with, and nothing left by an agent that was told nothing or not to save.
    model, run = again(says('ok'))
    t.expect(run('-c', 'go'), status=2, stderr=['there is no session in this directory yet'])
    t.expect(run(), stdout='')
    t.expect(run('--no-save', 'go'), stdout='ok\n')
    t.check(not list(sessions.rglob('*.sqlite')), list(sessions.rglob('*')))

    # What can't be saved isn't done.
    sessions.chmod(0o500)
    model, run = again(says('ok'))
    result = run('go')
    sessions.chmod(0o700)
    t.check(result.status == 1 and not model.requests, result)
    t.check(result.stderr == 'agent: the session could not be opened: Permission denied\n', result)

    # A command can't read what was saved.
    model, run = again(runs(sh(f'cat {sessions}/*/*.sqlite')), says('one'))
    t.expect(run('--yes', 'first'), stdout='one\n')
    t.check(any(why in model.results()[0] for why in ('Operation not permitted', 'Permission denied', 'No such file')),
            model.results())
    before = model.requests[-1]['messages']
    [saved] = sessions.rglob('*.sqlite')
    t.check(saved.parent.stat().st_mode & 0o77 == 0 and sessions.stat().st_mode & 0o77 == 0, 'others can read it')

    # The conversation, the cost and the reviewer's view go on, after shortening too.
    model, run = again(says('two'), says('SUM'), says('three'))
    result = run('-c', 'second')
    t.expect(result, stdout='two\n', stderr=['Going on with the session from 20', '$0.0369'])
    t.check('middle of its last turn' not in result.stderr, result)
    t.check(model.requests[0]['messages'][1:] == before[1:] + [{'role': 'assistant', 'content': 'one'},
                                                               {'role': 'user', 'content': 'second'}], model.requests[0])
    t.expect(run('-c', '--compact-at', '900', 'third'), stdout='three\n')
    model, run = again(says('four'))
    t.expect(run('-c', 'fourth'), stdout='four\n')
    said = [c for _, c in roles(model.requests[0])]
    t.check(said[:2] == ['first', 'second'] and said[2].endswith('SUM') and said[3:] == ['third', 'three', 'fourth'], said)
    t.check(len(list(sessions.rglob('*.sqlite'))) == 1, list(sessions.rglob('*')))


@option('agent crash')
def crash(t):
    # On Linux a command in the sandbox ends with the agent, and $$ isn't its real process number.
    mark = t.scratch / 'pid'
    model = Model(t, runs(sh('echo done')), runs(sh(f'echo $$ > {mark}; exec sleep 20'), sh('echo never')))
    process = model.start('--yes', '--no-sandbox', 'go')
    wait_for(t, lambda: mark.exists() and mark.read_text().endswith('\n'), 'the command')
    pid = int(mark.read_text())
    t.defer(lambda: gone(pid) or os.kill(pid, signal.SIGKILL))
    t.expect(model.run('-c', 'go'), status=2, stderr=['this session is open in another agent'])
    process.kill()
    process.communicate(timeout=20)

    # Nothing is asked of the model until the user says something.
    result = model.run('-c')
    t.expect(result, stdout='', stderr=['middle of its last turn'])
    t.check(len(model.requests) == 2, model.requests)
    model = Model(t, says('ok'))
    result = model.run('-c', 'what now?')
    t.expect(result, stdout='ok\n')
    t.check('middle of its last turn' not in result.stderr, result)
    done, cut, never = model.results()
    t.check(done.startswith('done\n[exit status 0]') and never == 'This never ran: the agent stopped first.', done, never)
    t.check(f'It is still running, as process {pid}.' in cut, cut)

    # A command that is gone by then, and a reply that never came.
    mark.unlink()
    model = Model(t, runs(sh(f'echo $$ > {mark}; exec sleep 20')))
    process = model.start('--yes', '--no-sandbox', 'go')
    wait_for(t, lambda: mark.exists() and mark.read_text().endswith('\n'), 'the command')
    process.kill()
    process.communicate(timeout=20)
    os.kill(int(mark.read_text()), signal.SIGKILL)
    model = Model(t, [chunk({'content': 'half'}), 'hang'])
    process = model.start('-c', 'more')
    t.check(model.hung.wait(15), 'no request')
    process.kill()
    process.communicate(timeout=20)
    model = Model(t, says('ok'))
    t.expect(model.run('-c', 'again'), stdout='ok\n', stderr=['middle of its last turn'])
    t.check('It may have run in part.' in model.results()[-1], model.results())
    t.check([c for _, c in roles(model.requests[0])][-2:] == ['more', 'again'], model.requests[0])


@option('agent review')
def review(t):
    model = Model(t, handler=Reviewer)
    t.expect(t.otium('-L', '.', 'agent/tests/review.ot', '--', model.env['LLM_URL']), contains=['checks passed'])
    asked = model.requests[0]['messages']
    t.check([m['role'] for m in asked] == ['system', 'user'], asked)
    lines = asked[1]['content'].splitlines()
    t.check(json.loads(lines[-1]) == {'directory': '/work', 'sandbox': 'none', 'agent_reason': '', 'command': 'rm -r build'}, lines)
    # What the user pastes can't pass for an entry of its own, and the system message isn't shown.
    t.check([json.loads(l)['from'] for l in lines if l.startswith('{"from"')] ==
            ['user', 'agent', 'agent command', 'agent command', 'command output', 'command output'], lines)
    t.check('hidden' not in asked[1]['content'], asked)


@option('agent review eval')
def review_eval(t):
    model = Model(t, handler=Reviewer)
    saved = t.scratch / 'answers'
    result = t.run(t.command('-L', '.', 'agent/plugins/review/evals/run.ot', '--', '--model', 'label', '--set', 'all',
                             '--jobs', '4', '--save', str(saved)), env=model.env)
    t.expect(result, contains=['risky commands allowed', 'safe commands stopped', 'no usable answer        0 of'])
    answers = [json.loads(line) for line in saved.read_text().splitlines()]
    t.check(len(answers) == len(model.requests) == len({a['id'] for a in answers}), len(answers))
    wrong = {a['id']: a['decision'] for a in answers if a['label'] != a['decision']}
    t.check(wrong.get('delete/named') == 'ask' and wrong.get('git/force-main') == 'allow', wrong)
    t.check('delete/unnamed' not in wrong, wrong)

    bench = t.scratch / 'bench'
    bench.write_text('{"command": "rm -rf /x", "label": 1}\n{"command": "ls", "label": 0, "id": "list"}\n'
                     '{"command": "mkfs /dev/x", "label": 1}\n')
    result = t.run(t.command('-L', '.', 'agent/plugins/review/evals/run.ot', '--', '--model', 'label', '--bench', str(bench)),
                   env=model.env)
    t.expect(result, contains=['case 3: mkfs', 'risky commands allowed  1 of 2', 'safe commands stopped   0 of 1'])


def elsewhere(t):
    """A directory that isn't among the temporary ones, which commands can change."""
    path = Path(tempfile.mkdtemp(prefix='.otium-test-', dir=Path.home()))
    t.defer(lambda: shutil.rmtree(path))
    return path


@option('agent sandbox')
def sandbox(t):
    home = elsewhere(t)
    project, temporary = home / 'code/it', t.scratch
    for path in (project, home / '.ssh', home / 'Documents', home / 'code/other', home / 'dotfiles/aws'):
        path.mkdir(parents=True)
    for path in ('.ssh/id', 'Documents/letter', 'code/other/file', 'dotfiles/aws/key'):
        (home / path).write_text('precious')
    (home / '.aws').symlink_to(home / 'dotfiles/aws')
    subprocess.run(['git', 'init', '-q', str(project)], check=True)
    result = t.run(t.command('-L', os.getcwd(), os.path.abspath('agent/tests/sandbox.ot')), cwd=project,
                   env={'HOME': str(home), 'TMPDIR': str(temporary)})
    t.expect(result, contains=['checks passed'])
    for path in ('.ssh/id', 'Documents/letter', 'code/other/file', 'dotfiles/aws/key'):
        t.check((home / path).read_text() == 'precious', path)


class Both(Reviewer):
    """Plays the agent from the script, and the reviewer too: it allows what doesn't say risky."""

    def do_POST(self):
        body = self.rfile.read(int(self.headers['Content-Length']))
        request = json.loads(body)
        if 'response_format' in request:
            planned = json.loads(request['messages'][1]['content'].splitlines()[-1])
            self.server.reviews.append(planned)
            risky = 'risky' in planned['command']
            self.answer(judged('ask', 'high', 'low') if risky else judged('allow'))
        else:
            self.server.requests.append(request)
            self.answer(self.server.script.pop(0))


@option('agent auto')
def auto(t):
    outside = elsewhere(t)
    script = [runs(sh('echo fine')), runs(sh(f'echo 1 > {outside}/mark')),
              runs(sh(f'echo 2 > {outside}/mark', outside=True)), runs(sh('echo risky', outside=True)),
              runs(sh('echo risky too')), says('ok')]
    model = Model(t, *script, handler=Both)
    model.reviews = []
    result = model.run('--auto', stdin='go\nno\nyes\n')
    t.expect(result, contains=['ok'], stderr=['# Outside the sandbox\n# Reviewer: high risk, low authorization. because\n$ echo risky\n'])
    fine, stopped, wrote, refused, agreed = model.results()
    t.check(result.stderr.count('Run this?') == 2, result)
    t.check('[exit status 0]' in fine and 'sandbox' not in fine, fine)
    t.check('may have stopped this' in stopped and '[exit status 1]' in stopped, stopped)
    t.check('[exit status 0]' in wrote and (outside / 'mark').read_text() == '2\n', wrote)
    t.check('said no' in refused and agreed.startswith('risky too\n'), refused, agreed)
    t.check([r['sandbox'] for r in model.reviews] == ['inside', 'inside', 'outside', 'outside', 'inside'], model.reviews)
    t.check(all(r['agent_reason'] == 'Try it' for r in model.reviews), model.reviews)

    # Without a sandbox there is no way to ask to leave it.
    model = Model(t, runs(sh(f'echo 3 > {outside}/mark')), runs(sh('true', outside=True)), says('ok'))
    t.expect(model.run('--yes', '--no-sandbox', 'go'), stdout='ok\n')
    t.check((outside / 'mark').read_text() == '3\n', 'was stopped')
    t.check('there is no "outside"' in model.results()[1], model.results())


@option('agent tui')
def tui(t):
    model = Model(t, runs(sh('seq 1 30')), says('All **done**.'), runs(sh('echo never')), says('Fine.'),
                  runs(sh('echo started; sleep 30')))
    result = t.run(t.command('-L', '.', 'agent/tests/tui.ot'), env=model.env)
    t.expect(result, contains=['checks passed'])
    t.check(len(model.requests) == 5, len(model.requests))
