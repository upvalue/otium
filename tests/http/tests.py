"""HTTP requests against a local server, with no network."""
import http.server
import json
import os
import shutil
import socket
import ssl
import subprocess
import tempfile
import threading
import time

from harness import Skip, test


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *arguments):
        pass

    def reply(self, body, status=200, headers=()):
        self.send_response(status)
        self.send_header('Content-Length', str(len(body)))
        for name, value in headers:
            self.send_header(name, value)
        self.end_headers()
        if self.command != 'HEAD':
            self.wfile.write(body)

    def raw(self, text):
        self.wfile.write(text)

    def stream(self, pieces, pause, kind='text/plain'):
        self.send_response(200)
        self.send_header('Content-Type', kind)
        self.send_header('Transfer-Encoding', 'chunked')
        self.end_headers()
        try:
            for piece in pieces:
                self.wfile.write(b'%x\r\n%s\r\n' % (len(piece), piece))
                time.sleep(pause)
            self.wfile.write(b'0\r\n\r\n')
        except OSError:
            self.server.hangups += 1
            self.close_connection = True

    def answer(self):
        body = self.rfile.read(int(self.headers.get('Content-Length', 0)))
        path = self.path.split('?')[0]
        if path == '/echo':
            self.reply(json.dumps({
                'method': self.command, 'path': self.path, 'size': len(body),
                'body': body[:200].decode(), 'port': self.client_address[1],
                'headers': {k.lower(): v for k, v in self.headers.items()},
            }).encode(), headers=[('X-Twice', 'a'), ('X-Twice', 'b')])
        elif path == '/missing':
            self.reply(b'nope', 404)
        elif path == '/loop':
            self.reply(b'', 302, [('Location', '/loop')])
        elif path.startswith('/to/'):
            self.reply(b'moved', int(path[4:7]), [('Location', self.path.split('?', 1)[1])])
        elif path == '/drop':
            # Closes without saying so, as a server does with idle connections.
            self.reply(b'dropped')
            self.close_connection = True
        elif path == '/chunks':
            self.raw(b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n'
                     b'3;name=value\r\nabc\r\n0A\r\n0123456789\r\n0\r\nX-Trailer: 1\r\n\r\n')
        elif path == '/early':
            self.raw(b'HTTP/1.1 103 Early Hints\r\nLink: </a>\r\n\r\nHTTP/1.1 200\r\nX-Name: caf\xe9\r\n'
                     b'Content-Length: 2\r\n\r\nok')
        elif path == '/until-close':
            self.raw(b'HTTP/1.1 200 OK\r\n\r\nall of it')
            self.close_connection = True
        elif path == '/empty':
            self.send_response(204)
            self.end_headers()
        elif path.startswith('/bad/'):
            self.raw({'status': b'nonsense\r\n\r\n', 'header': b'HTTP/1.1 200 OK\r\nno colon\r\n\r\n',
                      'length': b'HTTP/1.1 200 OK\r\nContent-Length: 1, 2\r\n\r\nab',
                      'chunk': b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n',
                      'nothing': b''}[path[5:]])
            self.close_connection = True
        elif path == '/lines':
            text = 'one\r\ntwo é🙂\n\nlast'.encode()
            self.stream([text[i:i + 1] for i in range(len(text))], 0)
        elif path == '/events':
            self.stream([b': hello\n\n', b'data: 1\n\nda', b'ta: 2\ndata:  3\nevent: named\nid: x\n\n',
                         b'retry: 5\n\ndata\n\n', b'data: cut off'], 0.05, 'text/event-stream')
        elif path == '/slow':
            self.stream([b'tick\n'] * 100, 0.1)
        elif path == '/stall':
            self.stream([b'first\n', b'second\n'], 3)
        elif path == '/short':
            self.send_response(200)
            self.send_header('Content-Length', '100')
            self.end_headers()
            self.wfile.write(b'only this')
            self.close_connection = True
        elif path == '/hangups':
            self.reply(str(self.server.hangups).encode())
        else:
            self.reply(b'?', 400)

    do_GET = do_POST = do_PUT = do_HEAD = answer


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True
    # The checks make 20 connections at once; past the default of 5, Linux makes some wait a second.
    request_queue_size = 64
    hangups = 0

    def handle_error(self, request, client_address):
        """Clients here hang up and refuse certificates on purpose."""


def serve(t, context=None):
    server = Server(('127.0.0.1', 0), Handler)
    if context:
        server.socket = context.wrap_socket(server.socket, server_side=True, do_handshake_on_connect=False)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    t.defer(server.shutdown)
    return str(server.server_port)


@test('http', suite='native', needs=['net'], timeout=60)
def http_library(t):
    # A port nothing listens on.
    with socket.socket() as closed:
        closed.bind(('127.0.0.1', 0))
        refused = closed.getsockname()[1]
    t.expect(t.otium('tests/http/checks.ot', '--', serve(t), str(refused)), contains=['checks passed'])


@test('http tls', suite='native', needs=['net'], timeout=60)
def http_tls(t):
    """Against a certificate for localhost that only the first run trusts."""
    if not shutil.which('openssl'):
        raise Skip('openssl not found')
    folder = tempfile.mkdtemp()
    t.defer(lambda: shutil.rmtree(folder))
    certificate, key = os.path.join(folder, 'cert.pem'), os.path.join(folder, 'key.pem')
    subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', key,
                    '-out', certificate, '-days', '2', '-subj', '/CN=localhost',
                    '-addext', 'subjectAltName=DNS:localhost'], check=True, capture_output=True)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(certificate, key)
    port = serve(t, context)
    silent = socket.create_server(('127.0.0.1', 0))
    t.defer(silent.close)
    t.expect(t.otium('tests/http/tls.ot', '--', port, 'trusted', str(silent.getsockname()[1]),
                     env={'SSL_CERT_FILE': certificate}), contains=['checks passed'])
    t.expect(t.otium('tests/http/tls.ot', '--', port, 'untrusted'), contains=['checks passed'])
