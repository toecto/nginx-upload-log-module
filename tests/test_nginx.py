"""Run a private NGINX instance and a loopback proxy target. No installation needed."""
import http.client
import http.server
import json
import os
from pathlib import Path
import queue
import socket
import subprocess
import tempfile
import threading
import time
import unittest

NGINX = Path(os.environ.get("NGINX", "build/nginx")).resolve()
MODULE = Path(os.environ.get("MODULE", "build/ngx_http_upload_log_module.so")).resolve()
TYPE = 'multipart/form-data; boundary="test"'
PART = b'--test\r\nContent-Disposition: form-data; name="files"; filename="a;b.txt"\r\n\r\n'
END = b"\r\n--test--\r\n"
BODY = (PART + b"abc\r\n--test\r\nContent-Disposition: form-data; name=\"field\"\r\n\r\nprivate"
        b'\r\n--test\r\nContent-Disposition: form-data; name="files"; filename="empty.txt"\r\n\r\n' + END)
FILES = [{"name": "files", "filename": "a;b.txt", "size": 3},
         {"name": "files", "filename": "empty.txt", "size": 0}]
COMPACT = 'files:a%3Bb.txt:3;files:empty.txt:0'
LARGE_SIZE = 5 * 1024 ** 3
LARGE_HEAD = PART.replace(b"a;b.txt", b"big.bin")
LARGE_TAIL = (b"\r\n" + PART.replace(b"a;b.txt", b"small.bin") + b"xyz\r\n"
              + PART.replace(b"files", b"extra").replace(b"a;b.txt", b"empty.txt") + END)
BLOCK = bytes(range(256)) * 256
LARGE_LENGTH = len(LARGE_HEAD) + LARGE_SIZE + len(LARGE_TAIL)


def large_body():
    yield LARGE_HEAD
    for _ in range(LARGE_SIZE // len(BLOCK)):
        yield BLOCK
    yield LARGE_TAIL


class Backend(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        self.connection.settimeout(5)
        body = bytearray()
        if self.path == "/large":
            # Check every byte against a fresh generator, retaining one block.
            if self.headers.get("Content-Length") != str(LARGE_LENGTH):
                self.send_error(400)
                return
            for expected in large_body():
                if self.rfile.read(len(expected)) != expected:
                    self.send_error(400)
                    return
                self.server.started.set()
        elif self.headers.get("Transfer-Encoding") == "chunked":
            while True:
                n = int(self.rfile.readline(), 16)
                if not n:
                    self.rfile.readline()
                    break
                body.extend(self.rfile.read(n))
                self.rfile.read(2)
                self.server.started.set()
        else:
            remaining = int(self.headers["Content-Length"])
            while remaining:
                chunk = self.rfile.read(min(4096, remaining))
                if not chunk:
                    return
                body.extend(chunk)
                remaining -= len(chunk)
                self.server.started.set()
        self.server.received.put((bytes(body), self.headers.get("X-Early")))
        self.send_response(502 if self.path == "/reject" else 200)
        if self.path == "/redirect":
            self.send_header("X-Accel-Redirect", "/finish")
        self.send_header("Content-Length", "0")
        self.end_headers()


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


class UploadTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.root = root = Path(tmp.name)
        (root / "logs").mkdir()
        cls.backend = backend = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Backend)
        cls.addClassCleanup(backend.server_close)
        backend.received = queue.Queue()
        backend.started = threading.Event()
        threading.Thread(target=backend.serve_forever, daemon=True).start()
        cls.addClassCleanup(backend.shutdown)
        cls.port = free_port()
        version = subprocess.check_output([NGINX, "-V"], stderr=subprocess.STDOUT)
        cls.h2 = b"--with-http_v2_module" in version
        extra = "http2 on;" if cls.h2 else ""
        config = f"""
load_module "{MODULE}";
daemon off;
master_process off;
events {{ worker_connections 128; }}
http {{
    upload_log on;
    log_format diag escape=none '$upload_log_status|$upload_loggable|$upload_log_json|$upload_log_compact|$upload_log_json';
    log_format files escape=none '$upload_log_json';
    access_log logs/diagnostic diag;
    access_log logs/uploads files if=$upload_loggable;
    server {{
        listen 127.0.0.1:{cls.port};
        {extra}
        client_max_body_size 6g;
        proxy_http_version 1.1;
        proxy_request_buffering off;
        proxy_set_header X-Early $upload_log_json;
        location / {{ proxy_pass http://127.0.0.1:{backend.server_port}; }}
        location /off {{ upload_log off; proxy_pass http://127.0.0.1:{backend.server_port}; }}
        location /buffered {{ proxy_request_buffering on; proxy_pass http://127.0.0.1:{backend.server_port}; }}
        location = /finish {{ internal; empty_gif; }}
    }}
}}
"""
        (root / "nginx.conf").write_text(config)
        cmd = [NGINX, "-p", str(root) + "/", "-c", "nginx.conf"]
        subprocess.run(cmd + ["-t"], check=True)
        cls.server = subprocess.Popen(cmd)
        cls.addClassCleanup(cls.stop_server)
        for _ in range(200):
            if cls.server.poll() is not None:
                break
            try:
                with socket.create_connection(("127.0.0.1", cls.port), timeout=1):
                    return
            except OSError:
                time.sleep(.01)
        raise RuntimeError((root / "logs/error.log").read_text())

    @classmethod
    def stop_server(cls):
        cls.server.terminate()
        cls.server.wait(timeout=5)

    def record_offsets(self):
        self.backend.started.clear()
        self.diag = self.root / "logs/diagnostic"
        self.uploads = self.root / "logs/uploads"
        self.before = self.diag.stat().st_size, self.uploads.stat().st_size

    def post(self, body=BODY, path="/", media=TYPE, headers=None, chunks=None):
        self.record_offsets()
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=6)
        try:
            headers = {"Content-Type": media, **(headers or {})}
            conn.request("POST", path, chunks if chunks is not None else body,
                         headers, encode_chunked=chunks is not None and "Content-Length" not in headers)
            res = conn.getresponse()
            res.read()
            self.assertEqual(res.status, 502 if path == "/reject" else 200)
        finally:
            conn.close()
        received, early = self.backend.received.get(timeout=2)
        self.assertEqual(received, body)
        return early

    def check_log(self, status="complete", files=FILES, compact=COMPACT):
        for _ in range(200):
            line = self.diag.read_bytes()[self.before[0]:]
            events = self.uploads.read_bytes()[self.before[1]:]
            if line and (not files or events):
                break
            time.sleep(.005)
        result = json.dumps(files, separators=(",", ":"))
        self.assertEqual(line.decode(), f"{status}|{int(bool(files))}|{result}|{compact}|{result}\n")
        self.assertEqual(events.decode(), result + "\n" if files else "")

    def test_normal(self):
        self.post()
        self.check_log()

    def test_buffered(self):
        data = b"abc\x00" * 32768
        self.post(PART + data + END, path="/buffered")
        self.check_log(files=[dict(FILES[0], size=len(data))], compact=f"files:a%3Bb.txt:{len(data)}")

    def test_redirect(self):
        self.post(path="/redirect")
        self.check_log()

    def test_upstream_error(self):
        self.post(path="/reject")
        self.check_log()

    def test_streaming_chunked(self):
        # Do not finish the upload until the upstream actually reads payload.
        data = b"abc\x00" * 32768
        def chunks():
            yield PART + data
            self.assertTrue(self.backend.started.wait(3), "proxy buffered the entire upload")
            for c in END:
                yield bytes([c])
        self.assertEqual(self.post(PART + data + END, chunks=chunks()), "[]")
        self.check_log(files=[dict(FILES[0], size=len(data))], compact=f"files:a%3Bb.txt:{len(data)}")

    @unittest.skipUnless(os.getenv("UPLOAD_LARGE_TEST") == "1", "set UPLOAD_LARGE_TEST=1 for 5 GiB")
    def test_readme_upload(self):
        def stream():
            for index, block in enumerate(large_body()):
                yield block
                if index == 2:
                    self.assertTrue(self.backend.started.wait(3), "upload did not stream")

        early = self.post(b"", "/large", headers={"Content-Length": str(LARGE_LENGTH)},
                          chunks=stream())
        self.assertEqual(early, "[]")
        readme = Path(__file__).resolve().parents[1].joinpath("README.md").read_text()
        files = json.loads(readme.split("```json\n")[1].split("\n```")[0])
        compact = readme.split("```text\n")[1].split("\n```")[0]
        self.check_log(files=files, compact=compact)

    def test_skip_and_failure(self):
        for status, kwargs in [
            # escape=none renders an unset variable as an empty string.
            ("", {"path": "/off"}),
            ("", {"media": "application/octet-stream"}),
            ("malformed", {"media": "multipart/form-data"}),
            ("malformed", {"body": BODY + b"bad ending"}),
            ("incomplete", {"body": BODY[:-10]}),
            ("unsupported", {"headers": {"Content-Encoding": "gzip"}}),
            ("limit", {"body": (PART + b"abc\r\n") * 17 + b"--test--\r\n"}),
            ("complete", {"body": PART.replace(b'a;b.txt', b'') + END}),
        ]:
            with self.subTest(status=status, kwargs=list(kwargs)):
                self.post(**kwargs)
                self.check_log(status, [], "")

    def test_http2(self):
        if not self.h2 or b"HTTP2" not in subprocess.check_output(["curl", "--version"]):
            self.skipTest("requires HTTP/2 support in curl and NGINX")
        self.record_offsets()
        result = subprocess.check_output([
            "curl", "--noproxy", "*", "--silent", "--show-error", "--fail",
            "--http2-prior-knowledge", "--max-time", "5", "-w", "%{http_version}",
            "-H", "Content-Type: " + TYPE, "--data-binary", "@-",
            f"http://127.0.0.1:{self.port}/",
        ], input=BODY)
        self.assertEqual(result, b"2")
        self.assertEqual(self.backend.received.get(timeout=2)[0], BODY)
        self.check_log()


if __name__ == "__main__":
    unittest.main(verbosity=2)
