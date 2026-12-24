"""Serve the browser test build with the headers threads need.

This computer only: uv run --no-project python Web/serve.py [PORT]
Also phones on the same network, which need https: uv run --no-project python Web/serve.py PORT CERT KEY
"""
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import ssl
import sys


class Handler(SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header('Cross-Origin-Opener-Policy', 'same-origin')
        self.send_header('Cross-Origin-Embedder-Policy', 'require-corp')
        self.send_header('Cache-Control', 'no-cache')
        super().end_headers()


port = int(sys.argv[1]) if len(sys.argv) > 1 else 38190
certificate = sys.argv[2:4]
site = Path(__file__).resolve().parents[1] / 'build-web/site'
server = ThreadingHTTPServer(('' if certificate else '127.0.0.1', port), partial(Handler, directory=site))
if certificate:
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(*certificate)
    # The handshake waits for the first read, in the connection's own thread, so one stuck phone can't block the rest.
    server.socket = context.wrap_socket(server.socket, server_side=True, do_handshake_on_connect=False)
server.serve_forever()
