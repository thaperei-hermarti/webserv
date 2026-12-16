#!/usr/bin/env python3
"""Issue #186: descriptor exhaustion must not spin or flood the log."""

import os
import socket
import sys
import time

from common import free_port, report, start_server, stop_server, valid_get

FD_LIMIT = 64
CONNECTIONS = 200


def cpu_ticks(pid):
    with open(f"/proc/{pid}/stat", encoding="utf-8") as handle:
        fields = handle.read().split()
    return int(fields[13]) + int(fields[14])


def main():
    port = free_port()
    process, log_path = start_server(port, fd_limit=FD_LIMIT)
    results = []
    sockets = []
    try:
        for _ in range(CONNECTIONS):
            try:
                sockets.append(socket.create_connection(("127.0.0.1", port), timeout=1))
            except OSError:
                break
        time.sleep(0.5)

        size_before = os.path.getsize(log_path)
        ticks_before = cpu_ticks(process.pid)
        time.sleep(1.0)
        size_after = os.path.getsize(log_path)
        ticks_after = cpu_ticks(process.pid)

        log_growth = size_after - size_before
        cpu_per_second = ticks_after - ticks_before
        results.append(
            report(
                "no log storm",
                log_growth <= 8192,
                f"{log_growth} bytes appended in one second",
            )
        )
        results.append(
            report(
                "no busy loop",
                cpu_per_second <= 50,
                f"{cpu_per_second} CPU ticks consumed in one second",
            )
        )

        for sock in sockets:
            sock.close()
        time.sleep(0.5)
        response = valid_get(port)
        results.append(
            report(
                "recovery after descriptors free",
                response.startswith(b"HTTP/1.1 200"),
                response.split(b"\r\n", 1)[0].decode(errors="replace"),
            )
        )
        results.append(
            report("server alive", process.poll() is None, "process still running")
        )
    finally:
        for sock in sockets:
            sock.close()
        stop_server(process)
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
