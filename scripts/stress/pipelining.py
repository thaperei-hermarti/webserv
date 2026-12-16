#!/usr/bin/env python3
"""Issue #185: keep-alive, pipelining and Connection: close on a live server."""

import socket
import sys

from common import free_port, report, start_server, stop_server


def read_response(sock, timeout=0.5):
    sock.settimeout(timeout)
    data = b""
    closed = False
    while True:
        try:
            chunk = sock.recv(65536)
        except socket.timeout:
            break
        if not chunk:
            closed = True
            break
        data += chunk
    return data, closed


def connect(port):
    return socket.create_connection(("127.0.0.1", port), timeout=3)


def main():
    port = free_port()
    process, _ = start_server(port)
    results = []
    try:
        with connect(port) as sock:
            sock.sendall(
                b"GET / HTTP/1.1\r\nHost: localhost\r\n\r\n"
                b"GET /index.html HTTP/1.1\r\nHost: localhost\r\n\r\n"
            )
            data, _ = read_response(sock)
        count = data.count(b"HTTP/1.1 200 OK")
        results.append(
            report("pipelining", count == 2, f"{count} responses from one write")
        )
        results.append(
            report(
                "keep-alive header",
                b"Connection: keep-alive" in data,
                "HTTP/1.1 response advertises keep-alive",
            )
        )

        with connect(port) as sock:
            sock.sendall(
                b"GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n"
            )
            data, closed = read_response(sock, timeout=2)
        results.append(
            report(
                "connection close",
                b"Connection: close" in data and closed,
                "close header sent and the socket reached EOF",
            )
        )

        with connect(port) as sock:
            sock.sendall(b"GET / HTTP/1.0\r\nHost: localhost\r\n\r\n")
            data, closed = read_response(sock, timeout=2)
        results.append(
            report(
                "http/1.0 default",
                b"Connection: close" in data and closed,
                "closes unless keep-alive is requested",
            )
        )

        with connect(port) as sock:
            sock.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\n\r\n")
            first, _ = read_response(sock)
            sock.sendall(b"GET /index.html HTTP/1.1\r\nHost: localhost\r\n\r\n")
            second, _ = read_response(sock)
        results.append(
            report(
                "keep-alive reuse",
                first.startswith(b"HTTP/1.1 200") and second.startswith(b"HTTP/1.1 200"),
                "two requests served on one socket",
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
