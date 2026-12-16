#!/usr/bin/env python3
"""Issue #184: slow-loris headers must not block service and must expire."""

import socket
import sys
import threading
import time

from common import free_port, report, start_server, stop_server, valid_get

CONNECTIONS = 200
TRICKLE_SECONDS = 12.0
TRICKLE_INTERVAL = 0.5


def trickle(port, stop, outcomes):
    sock = None
    try:
        sock = socket.create_connection(("127.0.0.1", port), timeout=3)
        sock.sendall(b"GET / HTTP/1.1\r\nHost: local")
        while not stop.is_set():
            sock.sendall(b"X")
            time.sleep(TRICKLE_INTERVAL)
        outcomes.append(False)
    except OSError:
        outcomes.append(True)
    finally:
        if sock is not None:
            sock.close()


def main():
    port = free_port()
    process, _ = start_server(port)
    results = []
    try:
        stop = threading.Event()
        outcomes = []
        threads = [
            threading.Thread(target=trickle, args=(port, stop, outcomes), daemon=True)
            for _ in range(CONNECTIONS)
        ]
        for thread in threads:
            thread.start()

        time.sleep(1.0)
        started = time.time()
        response = valid_get(port)
        latency = time.time() - started
        results.append(
            report(
                "normal client during slow-loris",
                response.startswith(b"HTTP/1.1 200") and latency < 1.0,
                f"served in {latency * 1000:.0f} ms with {CONNECTIONS} trickling peers",
            )
        )

        time.sleep(TRICKLE_SECONDS - 1.0)
        stop.set()
        for thread in threads:
            thread.join(timeout=3)
        closed = sum(1 for outcome in outcomes if outcome)
        results.append(
            report(
                "header deadline",
                closed >= CONNECTIONS * 0.9,
                f"{closed}/{CONNECTIONS} trickling connections were closed by the deadline",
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
