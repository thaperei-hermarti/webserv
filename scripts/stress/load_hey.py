#!/usr/bin/env python3
"""Issue #188: the second, independent load generator (`hey`).

scripts/stress/load.py is the stdlib client; this script drives the same kind
of traffic through `hey` so the server is measured by two unrelated tools.
"""

import os
import re
import shutil
import subprocess
import sys

from common import free_port, report, start_server, stop_server

REQUESTS = 20000
CONCURRENCY = 50


def find_hey():
    found = shutil.which("hey")
    if found:
        return found
    candidate = os.path.join(os.path.expanduser("~"), ".local", "bin", "hey")
    if os.access(candidate, os.X_OK):
        return candidate
    return None


def main():
    hey = find_hey()
    if hey is None:
        print(
            "[FAIL] hey not found: run 'make stress-tools' first",
            file=sys.stderr,
        )
        return 1
    port = free_port()
    process, _ = start_server(port)
    results = []
    try:
        run = subprocess.run(
            [
                hey,
                "-n",
                str(REQUESTS),
                "-c",
                str(CONCURRENCY),
                f"http://127.0.0.1:{port}/",
            ],
            capture_output=True,
            text=True,
            timeout=120,
        )
        output = run.stdout + run.stderr
        served = re.search(r"\[200\]\s+(\d+) responses", output)
        responses = int(served.group(1)) if served else 0
        errors = "Error distribution" in output
        results.append(
            report(
                "hey load",
                run.returncode == 0 and responses == REQUESTS and not errors,
                f"{responses}/{REQUESTS} 200 responses",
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
