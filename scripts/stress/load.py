#!/usr/bin/env python3
"""Issue #188: sustained keep-alive load from an independent client.

Used together with `hey` (https://github.com/rakyll/hey) as the second,
independent load tool; this script is the stdlib-only one.
"""

import http.client
import sys
import threading
import time

from common import free_port, report, start_server, stop_server

THREADS = 8
DURATION = 5.0


def hammer(port, deadline, counts):
    served = 0
    errors = 0
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
    while time.time() < deadline:
        try:
            connection.request("GET", "/")
            response = connection.getresponse()
            response.read()
            if response.status == 200:
                served += 1
            else:
                errors += 1
        except (OSError, http.client.HTTPException):
            errors += 1
            connection.close()
            connection = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
    connection.close()
    counts.append((served, errors))


def main():
    port = free_port()
    process, _ = start_server(port)
    results = []
    try:
        deadline = time.time() + DURATION
        counts = []
        threads = [
            threading.Thread(target=hammer, args=(port, deadline, counts), daemon=True)
            for _ in range(THREADS)
        ]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()

        served = sum(item[0] for item in counts)
        errors = sum(item[1] for item in counts)
        results.append(
            report(
                "keep-alive load",
                errors == 0 and served > 0,
                f"{served} responses in {DURATION:.0f}s "
                f"({served / DURATION:.0f} req/s), {errors} errors",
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
