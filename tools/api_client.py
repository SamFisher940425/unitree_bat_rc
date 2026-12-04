#!/usr/bin/env python3
"""Unitree Bat RC client. A write is sent once; ambiguous results are never retried."""
import argparse
import http.client
import json
import os
from pathlib import Path
import re
import sys
from urllib.parse import quote, urlencode, urlsplit
import uuid


class ApiError(RuntimeError):
    def __init__(self, status, payload):
        error = payload.get("error", {}) if isinstance(payload, dict) else {}
        super().__init__(f"HTTP {status}: {error.get('code', 'request_failed')}")
        self.status = status
        self.payload = payload


class UnknownOutcome(RuntimeError):
    def __init__(self, request_id):
        super().__init__("Write outcome is unknown; do not resend automatically. request_id=" + str(request_id))
        self.request_id = request_id


def valid_id(value):
    return isinstance(value, str) and re.fullmatch(r"[A-Za-z0-9_.-]{1,64}", value) is not None


def ap_password(bssid):
    value = bssid.replace(":", "").replace("-", "")
    if not re.fullmatch(r"[A-Fa-f0-9]{12}", value):
        raise ValueError("BSSID must contain six hexadecimal octets")
    return "UBRC-" + value[-6:].upper()


class Client:
    def __init__(self, url, token, timeout=5):
        parsed = urlsplit(url)
        if (parsed.scheme != "http" or not parsed.hostname or parsed.username is not None
                or parsed.password is not None or parsed.query or parsed.fragment
                or parsed.path.rstrip("/") not in ("", "/api/v1")):
            raise ValueError("Use http://HOST[:PORT] or http://HOST[:PORT]/api/v1")
        if not re.fullmatch(r"[a-fA-F0-9]{64}", token):
            raise ValueError("Token must be 64 hexadecimal characters")
        if timeout <= 0:
            raise ValueError("Timeout must be positive")
        self.host, self.port, self.token, self.timeout = parsed.hostname, parsed.port, token, timeout

    def _call(self, method, path, payload=None, firmware=None, request_id=None):
        connection = http.client.HTTPConnection(self.host, self.port, timeout=self.timeout)
        data = json.dumps(payload).encode("utf-8") if payload is not None else b""
        file_path = Path(firmware) if firmware is not None else None
        if file_path and (not file_path.is_file() or file_path.stat().st_size <= 0):
            raise ValueError("Firmware must be a nonempty regular file")
        length = file_path.stat().st_size if file_path else len(data)
        try:
            connection.putrequest(method, "/api/v1" + path)
            connection.putheader("Authorization", "Bearer " + self.token)
            if method != "GET":
                connection.putheader("Content-Type", "application/octet-stream" if file_path else "application/json")
                connection.putheader("Content-Length", str(length))
            if file_path:
                connection.putheader("X-Request-ID", request_id)
            connection.endheaders()
            if file_path:
                with file_path.open("rb") as source:
                    while True:
                        chunk = source.read(32768)
                        if not chunk:
                            break
                        connection.send(chunk)
            elif data:
                connection.send(data)
            response = connection.getresponse()
            raw = response.read(1024 * 1024 + 1)
            if len(raw) > 1024 * 1024:
                raise ValueError("Response exceeded client size limit")
            body = json.loads(raw)
            if not 200 <= response.status < 300:
                # http.client does not follow redirects or retry requests.
                raise ApiError(response.status, body)
            return body
        except (OSError, http.client.HTTPException, ValueError) as exc:
            if method != "GET":
                raise UnknownOutcome(request_id) from exc
            raise
        finally:
            connection.close()

    def get(self, path):
        return self._call("GET", path)

    def trigger(self, request_id):
        if not valid_id(request_id):
            raise ValueError("Invalid request_id")
        return self._call("POST", "/trigger", {"request_id": request_id}, request_id=request_id)

    def operation(self, operation_id=None, request_id=None):
        if request_id is not None:
            if not valid_id(request_id):
                raise ValueError("Invalid request_id")
            return self.get("/operations?" + urlencode({"request_id": request_id}))
        if not operation_id:
            raise ValueError("Supply an operation_id or request_id")
        return self.get("/operations/" + quote(operation_id, safe=""))

    def configure(self, request_id, short, release, long):
        if not valid_id(request_id):
            raise ValueError("Invalid request_id")
        return self._call("PUT", "/config", {"request_id": request_id,
            "short_press_ms": short, "release_ms": release, "long_press_ms": long}, request_id=request_id)

    def reboot(self, request_id):
        if not valid_id(request_id):
            raise ValueError("Invalid request_id")
        return self._call("POST", "/reboot", {"request_id": request_id}, request_id=request_id)

    def ota(self, firmware, request_id):
        if not valid_id(request_id):
            raise ValueError("Invalid request_id")
        return self._call("POST", "/ota", firmware=firmware, request_id=request_id)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--url", default=os.environ.get("BAT_RC_URL"))
    parser.add_argument("--timeout", type=float, default=5)
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("info", "status", "config"):
        sub.add_parser(name)
    for name in ("trigger", "reboot"):
        sub.add_parser(name).add_argument("--request-id")
    operation = sub.add_parser("operation")
    which = operation.add_mutually_exclusive_group(required=True)
    which.add_argument("--id")
    which.add_argument("--request-id")
    configure = sub.add_parser("set-config")
    configure.add_argument("--request-id")
    configure.add_argument("--short", type=int, required=True)
    configure.add_argument("--release", type=int, required=True)
    configure.add_argument("--long", type=int, required=True)
    ota = sub.add_parser("ota")
    ota.add_argument("firmware", type=Path)
    ota.add_argument("--request-id")
    sub.add_parser("ap-password").add_argument("bssid")
    args = parser.parse_args()
    try:
        if args.command == "ap-password":
            print(ap_password(args.bssid))
            return 0
        if not args.url:
            raise ValueError("Set --url or BAT_RC_URL to the intended device")
        token = os.environ.get("BAT_RC_TOKEN", "")
        client = Client(args.url, token, args.timeout)
        if args.command in ("trigger", "reboot", "set-config", "ota"):
            request_id = args.request_id or str(uuid.uuid4())
            if not valid_id(request_id):
                raise ValueError("Invalid request_id")
            print("request_id=" + request_id, file=sys.stderr, flush=True)
        if args.command in ("info", "status", "config"):
            result = client.get("/" + args.command)
        elif args.command == "operation":
            result = client.operation(args.id, args.request_id)
        elif args.command == "trigger":
            result = client.trigger(request_id)
        elif args.command == "reboot":
            result = client.reboot(request_id)
        elif args.command == "set-config":
            result = client.configure(request_id, args.short, args.release, args.long)
        else:
            result = client.ota(args.firmware, request_id)
        print(json.dumps(result, ensure_ascii=False, indent=2))
        return 0
    except UnknownOutcome as exc:
        print(str(exc) + "\nUse a read-only operation lookup; a missing record does not prove no execution.", file=sys.stderr)
        return 2
    except (ApiError, OSError, ValueError, http.client.HTTPException) as exc:
        print(str(exc), file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
