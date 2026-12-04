#!/usr/bin/env python3
"""Issue #183: fuzz the request parser; the server must survive every payload."""

import random
import socket
import sys

from common import free_port, report, start_server, stop_server, valid_get

MALFORMED = [
    b"",
    b"\x00" * 64,
    b"GET\r\n\r\n",
    b"GET / HTTP/1.1\r\n\r\n",
    b"GET / HTTP/1.1\r\nHost: localhost\r\nContent-Length: -1\r\n\r\n",
    b"GET / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 99999999999999999999\r\n\r\n",
    b"POST / HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\n\r\nZZ\r\n",
    b"GET / HTTP/1.1\r\nHost: localhost\r\n" + b"A" * 9000 + b"\r\n\r\n",
    b"GET / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 5\r\n\r\nab",
    b"GET /\x00 HTTP/1.1\r\nHost: localhost\r\n\r\n",
    b"GET /../../etc/passwd HTTP/1.1\r\nHost: localhost\r\n\r\n",
    b"\r\n\r\n\r\n",
]


def send_payload(port, payload, timeout=1.0):
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=timeout) as sock:
            sock.sendall(payload)
            try:
                sock.shutdown(socket.SHUT_WR)
            except OSError:
                pass
            sock.settimeout(timeout)
            while True:
                try:
                    if not sock.recv(4096):
                        break
                except socket.timeout:
                    break
        return True
    except OSError:
        return False


def main():
    random.seed(7)
    port = free_port()
    process, _ = start_server(port)
    results = []
    try:
        survived = 0
        for payload in MALFORMED:
            if send_payload(port, payload):
                survived += 1
        for _ in range(500):
            length = random.randint(0, 2048)
            payload = bytes(random.getrandbits(8) for _ in range(length))
            if send_payload(port, payload):
                survived += 1
        total = len(MALFORMED) + 500
        results.append(
            report(
                "fuzz survival",
                survived == total,
                f"{survived}/{total} payloads completed without a client-side error",
            )
        )
        response = valid_get(port)
        results.append(
            report(
                "valid request after fuzz",
                response.startswith(b"HTTP/1.1 200"),
                response.split(b"\r\n", 1)[0].decode(errors="replace"),
            )
        )
        results.append(
            report("server alive", process.poll() is None, "process still running")
        )
    finally:
        stop_server(process)
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
