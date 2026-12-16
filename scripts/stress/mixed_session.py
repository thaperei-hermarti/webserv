#!/usr/bin/env python3
"""Issue #187: mixed static/upload/delete session used for the valgrind run.

The traffic stays in the stdlib so the same script drives a plain server and a
server started under valgrind:

    valgrind --leak-check=full ./webserv config/default.conf &
    python3 scripts/stress/mixed_session.py 8000
"""

import socket
import sys

from common import free_port, read_until_closed, report, start_server, stop_server

NAME = "valgrind-probe.txt"
BODY = b"resilience probe body\n"


def connect(port):
    return socket.create_connection(("127.0.0.1", port), timeout=5)


def request(port, raw):
    with connect(port) as sock:
        sock.sendall(raw)
        return read_until_closed(sock, timeout=5)


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else None
    process = None
    if port is None:
        port = free_port()
        process, _ = start_server(port)
    results = []
    try:
        static = request(port, b"GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
        results.append(
            report("static get", static.startswith(b"HTTP/1.1 200"), static.split(b"\r\n", 1)[0].decode())
        )

        missing = request(port, b"GET /missing-page HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
        results.append(
            report("404 page", missing.startswith(b"HTTP/1.1 404"), missing.split(b"\r\n", 1)[0].decode())
        )

        created = request(
            port,
            b"POST /upload/" + NAME.encode() + b" HTTP/1.1\r\nHost: localhost\r\n"
            b"Content-Length: " + str(len(BODY)).encode() + b"\r\nConnection: close\r\n\r\n" + BODY,
        )
        results.append(
            report("upload create", created.startswith(b"HTTP/1.1 201"), created.split(b"\r\n", 1)[0].decode())
        )

        fetched = request(
            port,
            b"GET /upload/" + NAME.encode() + b" HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n",
        )
        results.append(
            report(
                "upload read back",
                fetched.startswith(b"HTTP/1.1 200") and BODY in fetched,
                fetched.split(b"\r\n", 1)[0].decode(),
            )
        )

        deleted = request(
            port,
            b"DELETE /upload/" + NAME.encode() + b" HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n",
        )
        results.append(
            report("upload delete", deleted.startswith(b"HTTP/1.1 204"), deleted.split(b"\r\n", 1)[0].decode())
        )

        gone = request(
            port,
            b"GET /upload/" + NAME.encode() + b" HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n",
        )
        results.append(
            report("deleted file gone", gone.startswith(b"HTTP/1.1 404"), gone.split(b"\r\n", 1)[0].decode())
        )

        cgi_get = request(
            port,
            b"GET /cgi-bin/request_info.sh?probe=valgrind HTTP/1.1\r\n"
            b"Host: localhost\r\nConnection: close\r\n\r\n",
        )
        results.append(
            report(
                "cgi get",
                cgi_get.startswith(b"HTTP/1.1 200")
                and b"Method: GET" in cgi_get
                and b"Query: probe=valgrind" in cgi_get,
                cgi_get.split(b"\r\n", 1)[0].decode(),
            )
        )

        cgi_body = b"cgi probe body"
        cgi_post = request(
            port,
            b"POST /cgi-bin/echo.sh HTTP/1.1\r\nHost: localhost\r\n"
            b"Content-Length: " + str(len(cgi_body)).encode()
            + b"\r\nConnection: close\r\n\r\n" + cgi_body,
        )
        results.append(
            report(
                "cgi post",
                cgi_post.startswith(b"HTTP/1.1 200") and cgi_body in cgi_post,
                cgi_post.split(b"\r\n", 1)[0].decode(),
            )
        )

        cgi_missing = request(
            port,
            b"GET /cgi-bin/missing.sh HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n",
        )
        results.append(
            report("cgi missing script", cgi_missing.startswith(b"HTTP/1.1 502"), cgi_missing.split(b"\r\n", 1)[0].decode())
        )

        pipelined = request(
            port,
            b"GET / HTTP/1.1\r\nHost: localhost\r\n\r\n"
            b"GET /index.html HTTP/1.1\r\nHost: localhost\r\n\r\n",
        )
        results.append(
            report(
                "pipelined pair",
                pipelined.count(b"HTTP/1.1 200 OK") == 2,
                f"{pipelined.count(b'HTTP/1.1 200 OK')} responses",
            )
        )

        malformed = request(port, b"GET / HTTP/1.1\r\nHost: localhost\r\nContent-Length: nope\r\n\r\n")
        results.append(
            report("malformed request", malformed.startswith(b"HTTP/1.1 400"), malformed.split(b"\r\n", 1)[0].decode())
        )

        alive = request(port, b"GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
        results.append(
            report("server alive after the session", alive.startswith(b"HTTP/1.1 200"), alive.split(b"\r\n", 1)[0].decode())
        )
    finally:
        if process is not None:
            stop_server(process)
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
