#!/usr/bin/env python3
"""Talk to a controller with a remote access key: docs/API.md "Remotes".

A small reference client, and a way to check a key works before a real remote exists.
Create a key on the controller's Security tab, then:

    tools/remote_client.py relaycontrol-5d73.local            # door status
    tools/remote_client.py relaycontrol-5d73.local stop       # or open, close

The access code (rc1-...) is read from RC_REMOTE_CODE, or asked for without echo, so it
stays out of the shell history. Python 3 only, no packages.
"""
import getpass
import hashlib
import hmac
import json
import os
import re
import sys
import urllib.error
import urllib.request


class Remote:
    def __init__(self, host, code):
        m = re.fullmatch(r"rc1-([0-9a-f]{8})-([0-9a-f]{64})", code.strip())
        if not m:
            sys.exit("That isn't an access code (rc1-xxxxxxxx-...).")
        self.base = host if host.startswith("http") else f"http://{host}"
        self.key, self.secret = m.group(1), bytes.fromhex(m.group(2))
        self.nonce, self.seq = None, 0

    def _send(self, method, path, body, headers):
        data = None if body is None else json.dumps(body).encode()
        if data is not None:
            headers = {**headers, "Content-Type": "application/json"}
        req = urllib.request.Request(self.base + path, data=data, method=method, headers=headers)
        try:
            with urllib.request.urlopen(req, timeout=10) as r:
                return r.status, json.load(r)
        except urllib.error.HTTPError as e:
            try:
                return e.code, json.load(e)
            except ValueError:
                return e.code, {}

    def hello(self):
        """Where to sign from: the controller's nonce (new at each start) and the last number it accepted."""
        status, r = self._send("POST", "/api/remote/hello", {"key": self.key}, {})
        if status != 200:
            sys.exit(f"The controller doesn't know this key ({status}: {r.get('error', '')}).")
        self.nonce, self.seq = r["nonce"], r["seq"]

    def call(self, method, path, body=None):
        for attempt in range(2):
            if self.nonce is None:
                self.hello()
            self.seq += 1
            text = "" if body is None else json.dumps(body)
            msg = f"{self.nonce}\n{self.seq}\n{method}\n{path}\n{text}".encode()
            sig = hmac.new(self.secret, msg, hashlib.sha256).hexdigest()
            status, r = self._send(method, path, body,
                                   {"X-RC-Key": self.key, "X-RC-Seq": str(self.seq), "X-RC-Sig": sig})
            if status != 401 or attempt:
                return status, r
            self.nonce = None  # the controller restarted, or another client used this key: start again
        return status, r


def main():
    if len(sys.argv) not in (2, 3) or (len(sys.argv) == 3 and sys.argv[2] not in ("status", "open", "close", "stop")):
        sys.exit(__doc__)
    code = os.environ.get("RC_REMOTE_CODE") or getpass.getpass("Access code: ")
    remote = Remote(sys.argv[1], code)
    cmd = sys.argv[2] if len(sys.argv) == 3 else "status"
    if cmd != "status":
        status, r = remote.call("POST", "/api/remote/door", {"cmd": cmd})
        if status != 200:
            sys.exit(f"{cmd} refused ({status}): {r.get('error', '')}")
        print(f"{cmd}: accepted")
    status, r = remote.call("GET", "/api/remote/status")
    if status != 200:
        sys.exit(f"status refused ({status}): {r.get('error', '')}")
    d = r["door"]
    print(f"{r['name']} (firmware {r['version']}): door {d['state']}, {d['position']}% open"
          + ("" if d["enabled"] else " (no door relays assigned)"))


if __name__ == "__main__":
    main()
