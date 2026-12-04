"""Loopback-only protocol tests, never a device or actuator."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import socket
import tempfile
import threading
import unittest
from tools.api_client import ApiError, Client, UnknownOutcome, ap_password


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def respond(self, status, body):
        data = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        self.server.calls.append(("GET", self.path, self.headers.get("Authorization"), b""))
        if self.server.mode == "redirect":
            self.send_response(302)
            self.send_header("Location", "/must-not-visit")
            body = b'{"error":{"code":"redirect"}}'
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        else:
            self.respond(200, {"state": "completed"})

    def do_POST(self):
        data = self.rfile.read(int(self.headers["Content-Length"]))
        self.server.calls.append(("POST", self.path, self.headers.get("Authorization"), data))
        if self.server.mode == "drop":
            self.connection.shutdown(socket.SHUT_RDWR)
            self.connection.close()
            return
        if self.path.endswith("/ota"):
            self.respond(202, {"request_id": self.headers["X-Request-ID"], "state": "rebooting"})
        else:
            self.respond(202, {"request_id": json.loads(data)["request_id"], "operation_id": "00000001-00000001"})


class ClientTests(unittest.TestCase):
    def setUp(self):
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.server.calls, self.server.mode = [], "ok"
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.token = "ab" * 32  # Test fixture, not a device credential.
        self.client = Client(f"http://127.0.0.1:{self.server.server_port}", self.token, timeout=1)

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join()

    def test_trigger_sent_once_with_id_and_auth(self):
        self.assertEqual(self.client.trigger("test-1")["request_id"], "test-1")
        self.assertEqual(len(self.server.calls), 1)
        self.assertEqual(self.server.calls[0][2], "Bearer " + self.token)

    def test_lost_response_is_unknown_and_not_retried(self):
        self.server.mode = "drop"
        with self.assertRaises(UnknownOutcome) as caught:
            self.client.trigger("ambiguous-1")
        self.assertEqual(caught.exception.request_id, "ambiguous-1")
        self.assertEqual(len(self.server.calls), 1)

    def test_redirect_not_followed(self):
        self.server.mode = "redirect"
        with self.assertRaises(ApiError) as caught:
            self.client.get("/status")
        self.assertEqual(caught.exception.status, 302)
        self.assertEqual(len(self.server.calls), 1)

    def test_lookup_is_get(self):
        self.client.operation(request_id="read-only_1")
        self.assertEqual(self.server.calls[0][:2], ("GET", "/api/v1/operations?request_id=read-only_1"))

    def test_invalid_id_makes_no_request(self):
        with self.assertRaises(ValueError):
            self.client.trigger("invalid/id")
        self.assertEqual(len(self.server.calls), 0)

    def test_stream_upload_has_exact_content_and_id(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "application.bin"
            data = bytes(range(256)) * 300
            path.write_bytes(data)
            self.assertEqual(self.client.ota(path, "ota-1")["request_id"], "ota-1")
        self.assertEqual(len(self.server.calls), 1)
        self.assertEqual(self.server.calls[0][3], data)

    def test_setup_password_rule(self):
        self.assertEqual(ap_password("02:11:22:33:44:55"), "UBRC-334455")
        with self.assertRaises(ValueError):
            ap_password("not-a-mac")


if __name__ == "__main__":
    unittest.main()
