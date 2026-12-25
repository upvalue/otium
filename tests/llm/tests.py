"""The llm library against a local server that answers as OpenRouter documents."""
import http.server
import json
import threading
import time

from harness import test


def chunk(delta=None, finish=None, **more):
    choices = [{'index': 0, 'delta': delta or {}, 'finish_reason': finish}]
    return {'id': 'gen-1', 'model': 'test/model', 'object': 'chat.completion.chunk',
            'choices': choices, **more}


def call(index, id=None, name=None, arguments=None, **more):
    function = {k: v for k, v in (('name', name), ('arguments', arguments)) if v is not None}
    return {'index': index, **({'id': id, 'type': 'function'} if id else {}), 'function': function, **more}


USAGE = {'prompt_tokens': 3, 'completion_tokens': 5, 'total_tokens': 8}
OVERLOADED = {'code': 502, 'message': 'Provider disconnected', 'metadata': {'error_type': 'provider_unavailable'}}
HELLO = [chunk({'role': 'assistant', 'content': ''}), chunk({'content': 'Hel'}), chunk({'content': 'lo é🙂'}),
         chunk(finish='stop'), chunk({'content': ''}, 'stop', usage=USAGE)]

REPLIES = {
    'hello': HELLO,
    # OpenAI sends the usage with no choices.
    'usage-alone': HELLO[:4] + [{**chunk(usage=USAGE), 'choices': []}],
    'tools': [
        chunk({'content': None, 'tool_calls': [call(0, 'a', 'add', '')]}),
        chunk({'tool_calls': [call(0, arguments='{"x": 1,')]}),
        chunk({'tool_calls': [call(1, 'b', 'now', '', extra_content={'signature': 's'})]}),
        chunk({'tool_calls': [call(0, arguments=' "y": 2}')]}),
        chunk({'tool_calls': [call(2, 'c', 'bad', '{"x": ')]}),
        chunk({'tool_calls': [call(3, 'd', 'list', '[1]')]}),
        chunk(finish='tool_calls')],
    'whole-tools': [
        chunk({'tool_calls': [{'id': i, 'type': 'function', 'function': {'name': 'f', 'arguments': '{}'}}
                              for i in 'ab']}, 'tool_calls')],
    'reasoning': [
        chunk({'reasoning': 'Let me', 'reasoning_details': [
            {'type': 'reasoning.text', 'text': 'Let me', 'signature': None, 'index': 0}]}),
        chunk({'reasoning': ' think', 'reasoning_details': [
            {'type': 'reasoning.text', 'text': ' think', 'index': 0}]}),
        chunk({'reasoning_details': [{'type': 'reasoning.text', 'signature': 'sig', 'index': 0}]}),
        chunk({'reasoning_details': [{'type': 'reasoning.encrypted', 'data': 'xyz', 'index': 1}]}),
        chunk({'content': 'done'}, 'stop')],
    'local-reasoning': [chunk({'reasoning_content': 'hmm'}), chunk({'content': 'ok'}, 'stop')],
    'breaks': [chunk({'content': 'part'}), {**chunk({'content': ''}, 'error'), 'error': OVERLOADED}],
    'cut': [chunk({'content': 'part'})],
    'garbage': [chunk({'content': 'part'}), 'not json'],
}


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *arguments):
        pass

    def refuse(self, status, body, **headers):
        body = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(status)
        self.send_header('Content-Length', str(len(body)))
        for name, value in headers.items():
            self.send_header(name.replace('_', '-'), value)
        self.end_headers()
        self.wfile.write(body)

    def stream(self, chunks, done=True):
        self.send_response(200)
        self.send_header('Content-Type', 'text/event-stream')
        self.send_header('Transfer-Encoding', 'chunked')
        self.end_headers()
        text = ': OPENROUTER PROCESSING\n\n'
        for item in chunks:
            text += 'data: %s\n\n' % (item if isinstance(item, str) else json.dumps(item, ensure_ascii=False))
        text = text.encode() + (b'data: [DONE]\n\n' if done else b'')
        # Sizes that split lines and characters.
        for i in range(0, len(text), 47):
            piece = text[i:i + 47]
            self.wfile.write(b'%x\r\n%s\r\n' % (len(piece), piece))
        self.wfile.write(b'0\r\n\r\n')

    def do_POST(self):
        request = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        model, seen = request['model'], self.server.seen
        seen[model] = tries = seen.get(model, 0) + 1
        error = {'code': 429, 'message': 'Rate limit exceeded'}
        if self.path != '/v1/chat/completions':
            self.refuse(404, b'not here')
        elif model == 'echo':
            echo = {'request': request, 'key': self.headers['Authorization'], 'more': self.headers['X-More']}
            self.stream([chunk({'content': json.dumps(echo)}, 'stop')])
        elif model == 'bad-key':
            self.refuse(401, {'error': {'code': 401, 'message': 'No auth credentials found'}})
        elif model == 'plain-error':
            self.refuse(400, {'error': 'model not loaded'})
        elif model == 'limited-once' and tries == 1:
            self.refuse(429, {'error': error}, Retry_After='0.2')
        elif model == 'reset-once' and tries == 1:
            self.refuse(429, {'error': error}, X_RateLimit_Reset=str(int(time.time() * 1000) + 300))
        elif model == 'breaks-first' and tries == 1:
            self.stream([{**chunk({'content': ''}, 'error'), 'error': OVERLOADED}])
        elif model == 'limited-long':
            self.refuse(429, {'error': error}, Retry_After='3600')
        elif model == 'too-large':
            self.refuse(429, {'error': error}, X_Should_Retry='false')
        elif model == 'down':
            self.refuse(503, b'<html>down</html>')
        elif model == 'no-done':
            self.stream(HELLO, done=False)
        elif model == 'seen':
            self.stream([chunk({'content': str(seen.get(request['messages'][0]['content'], 0))}, 'stop')])
        else:
            self.stream(REPLIES.get(model, HELLO))


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, request, client_address):
        """The client hangs up once it has what it needs."""


@test('llm chat', suite='native', needs=['net'], timeout=60)
def llm_chat(t):
    server = Server(('127.0.0.1', 0), Handler)
    server.seen = {}
    threading.Thread(target=server.serve_forever, daemon=True).start()
    t.defer(server.shutdown)
    t.expect(t.otium('-L', '.', 'llm/tests/chat.ot', '--', 'http://127.0.0.1:%d/v1' % server.server_port),
             contains=['checks passed'])
