"""Shared helpers for the Milestone 7 resilience scripts.

Every script launches its own server on a free port so runs are independent
and never fight over the default 8000.
"""

import os
import socket
import subprocess
import tempfile
import time

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BINARY = os.path.join(REPO, "webserv")


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def write_config(port):
    directory = tempfile.mkdtemp(prefix="webserv-stress-")
    path = os.path.join(directory, "stress.conf")
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(
            "server {\n"
            "\tserver_name localhost;\n"
            f"\tlisten {port};\n"
            "\tindex index.html;\n"
            "\troot www/;\n"
            "\tclient_max_body_size 1024m;\n"
            "\terror_page 404 www/error_pages/404.html;\n"
            "\n"
            "\tlocation / {\n"
            "\t\tmethod GET;\n"
            "\t\tautoindex off;\n"
            "\t}\n"
            "\n"
            "\tlocation /upload {\n"
            "\t\tmethod GET POST DELETE;\n"
            "\t\troot www/uploads;\n"
            "\t\tupload_dir www/uploads;\n"
            "\t}\n"
            "\n"
            "\tlocation /cgi-bin/ {\n"
            "\t\tmethod GET POST;\n"
            "\t\troot cgi-bin;\n"
            "\t\tcgi_pass .sh /bin/bash;\n"
            "\t\tcgi_pass .py /usr/bin/python3;\n"
            "\t}\n"
            "}\n"
        )
    return path


def wait_for_port(port, timeout=5.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                return
        except OSError:
            time.sleep(0.05)
    raise RuntimeError(f"server did not listen on 127.0.0.1:{port}")


def start_server(port, fd_limit=None):
    config = write_config(port)
    log = tempfile.NamedTemporaryFile(
        prefix="webserv-stress-", suffix=".log", delete=False
    )
    if fd_limit is None:
        command = [BINARY, config]
    else:
        command = ["bash", "-c", f"ulimit -n {fd_limit}; exec '{BINARY}' '{config}'"]
    process = subprocess.Popen(
        command, cwd=REPO, stdout=log, stderr=subprocess.STDOUT
    )
    wait_for_port(port)
    return process, log.name


def stop_server(process):
    if process.poll() is not None:
        return
    process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()


def read_until_closed(sock, timeout=3.0):
    sock.settimeout(timeout)
    chunks = []
    while True:
        try:
            chunk = sock.recv(65536)
        except socket.timeout:
            break
        if not chunk:
            break
        chunks.append(chunk)
    return b"".join(chunks)


def valid_get(port, path="/"):
    with socket.create_connection(("127.0.0.1", port), timeout=3) as sock:
        sock.sendall(
            f"GET {path} HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n".encode()
        )
        return read_until_closed(sock)


def report(name, ok, detail):
    print(f"[{'PASS' if ok else 'FAIL'}] {name}: {detail}")
    return ok
