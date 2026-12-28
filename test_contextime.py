import json
import struct
import unittest
from unittest.mock import patch
from pathlib import Path
from contextime import handle, load_profiles, azookey_request, receive_exact


class Tests(unittest.TestCase):
    def setUp(self):
        self.profiles = load_profiles(Path(__file__).parent / "examples/profiles.json")
        self.requests = []

    def backend(self, payload):
        self.requests.append(payload)
        return [{"text": "帰還", "score": 1}]

    def test_context_and_baseline(self):
        req = {"action": "convert", "path": "/work/electronics/report.md",
               "reading": "きかん", "left_context": "負帰還によって"}
        result = handle(req, self.profiles, self.backend, "/model.gguf")
        self.assertEqual(result["profile"], "electronics")
        self.assertIn("電子工学", self.requests[-1]["zenzai"]["profile"])
        self.assertEqual(self.requests[-1]["context"], "負帰還によって")
        handle({**req, "baseline": True}, self.profiles, self.backend, "/model.gguf")
        self.assertNotIn("profile", self.requests[-1]["zenzai"])
        self.assertNotIn("context", self.requests[-1])

    def test_completion_and_scope(self):
        req = {"action": "complete", "path": "/work/nixos/configuration.nix",
               "prefix": "設定は configuration", "revision": 7}
        result = handle(req, self.profiles, self.backend)
        self.assertEqual(result["suggestions"][0]["append"], ".nix")
        self.assertEqual(result["revision"], 7)
        result = handle({**req, "path": "/work/private/file"}, self.profiles, self.backend)
        self.assertEqual(result["suggestions"], [])
        self.assertEqual(self.requests, [])

    def test_sensitive_and_failure(self):
        req = {"action": "convert", "reading": "ひみつ", "sensitive": True}
        self.assertEqual(handle(req, self.profiles, self.backend)["status"], "suppressed")
        self.assertEqual(self.requests, [])
        def broken(payload):
            raise TimeoutError()
        self.assertEqual(handle({**req, "sensitive": False}, self.profiles, broken)
                         ["status"], "backend_unavailable")

    def test_fragmented_socket_response(self):
        body = json.dumps({"candidates": [{"text": "帰還"}]}).encode()
        frame = struct.pack("<I", len(body)) + body
        class FakeConnection:
            def __init__(self):
                self.response = iter(bytes([byte]) for byte in frame)
                self.sent = b""
            def __enter__(self):
                return self
            def __exit__(self, *args):
                pass
            def settimeout(self, timeout):
                self.timeout = timeout
            def connect(self, path):
                self.path = path
            def sendall(self, data):
                self.sent += data
            def recv(self, size):
                return next(self.response, b"")
        conn = FakeConnection()
        with patch("contextime.socket.socket", return_value=conn):
            self.assertEqual(azookey_request("/test.sock", {"input": "きかん"}),
                             [{"text": "帰還"}])
        self.assertEqual(conn.path, "/test.sock")
        size, = struct.unpack("<I", conn.sent[:4])
        self.assertEqual(size, len(conn.sent[4:]))
        self.assertEqual(json.loads(conn.sent[4:]), {"input": "きかん"})

    def test_truncated_response(self):
        class ClosedConnection:
            def recv(self, size):
                return b""
        with self.assertRaises(EOFError):
            receive_exact(ClosedConnection(), 4)

    def test_unknown_path_and_empty_prefix(self):
        self.assertEqual(handle({"action": "complete", "path": "/work/nixos",
                                 "prefix": ""}, self.profiles, self.backend)
                         ["suggestions"], [])
        self.assertEqual(handle({"action": "complete", "path": "/work/not-nixos",
                                 "prefix": "configuration"}, self.profiles, self.backend)
                         ["suggestions"], [])


if __name__ == "__main__":
    unittest.main()
