"""Live desktop smoke test. Isolated HTTPS feed, two HTTP upstreams and one origin.
Only accepts loopback clients. Never resolves or contacts a request destination.
"""
import http.server
import pathlib
import socket
import ssl
import subprocess
import sys
import tempfile
import threading


class Peer(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_CONNECT(self):
        if self.path != f"127.0.0.1:{origin.server_port}":
            self.send_error(403)
            return
        self.send_response_only(200, "Connection Established")
        self.end_headers()
        self.close_connection = False

    def do_GET(self):
        if self.server is feed:
            body = ("port: 1\nmode: direct\nproxies:\n" + "".join(
                f"  - name: {peer.label}\n    type: http\n    server: 127.0.0.1\n    port: {peer.server_port}\n"
                for peer in (first, second)) +
                f"  - {{name: Unavailable, type: http, server: 127.0.0.1, port: {closed.getsockname()[1]}}}\n"
                "rules:\n  - MATCH,REJECT\n").encode()
        else:
            body = self.server.label.encode() + b"." * 16384
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Content-Type", "text/plain")
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)


def server(label):
    peer = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Peer)
    peer.label = label
    return peer


with tempfile.TemporaryDirectory() as folder:
    ca = pathlib.Path(folder) / "test.pem"
    key = pathlib.Path(folder) / "test.key"
    subprocess.run(["openssl", "req", "-config", "NUL", "-x509", "-newkey", "rsa:2048", "-noenc",
                    "-days", "1", "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1,DNS:localhost",
                    "-keyout", key, "-out", ca], check=True, stderr=subprocess.DEVNULL)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(ca, key)
    # Reserve a port without listening so a different program cannot take it.
    closed = socket.socket()
    closed.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
    closed.bind(("127.0.0.1", 0))
    first, second, origin, feed = map(server, ("Alpha", "Bravo", "Direct", "Feed"))
    feed.socket = ctx.wrap_socket(feed.socket, server_side=True)
    for item in (first, second, origin, feed):
        threading.Thread(target=item.serve_forever, daemon=True).start()
    sys.stdout.write(f"{feed.server_port}|{first.server_port}|{origin.server_port}|{ca}\n")
    sys.stdout.flush()
    sys.stdin.readline()
