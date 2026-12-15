#!/usr/bin/env python3
"""serve_docs.py - serve the generated documentation site over HTTP (python3 stdlib only).

Usage: serve_docs.py [--dir <html dir>] [--port 8000] [--bind 127.0.0.1] [--verbose] [--open]
"""
import argparse
import functools
import http.server
import os
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", ".."))


def fail(error, cause):
    print(f"FAIL serve: {error}")
    print(f"cause: {cause}")
    print("log: -")
    sys.exit(1)


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass


def main():
    ap = argparse.ArgumentParser(description="Serve the generated ESP32-S31 Zephyr documentation site.")
    ap.add_argument("--dir", default=os.path.join(REPO, "build", "docs", "html"))
    ap.add_argument("--port", type=int, default=8000)
    ap.add_argument("--bind", default="127.0.0.1")
    ap.add_argument("--verbose", action="store_true")
    ap.add_argument("--open", action="store_true")
    a = ap.parse_args()

    root = os.path.abspath(a.dir)
    shown = os.path.relpath(root, REPO) if root.startswith(REPO + os.sep) else root
    if not os.path.isfile(os.path.join(root, "index.html")):
        fail(f"{shown}/index.html not found", "run fw_docs.sh first")

    base = http.server.SimpleHTTPRequestHandler if a.verbose else QuietHandler
    handler = functools.partial(base, directory=root)
    try:
        httpd = http.server.ThreadingHTTPServer((a.bind, a.port), handler)
    except OSError as e:
        fail(f"cannot bind {a.bind}:{a.port}: {e.strerror or e}",
             "port already in use (stop the other server or pass --port)" if e.errno == 98
             else "check --bind / --port")
    host = a.bind if a.bind not in ("0.0.0.0", "::") else "127.0.0.1"
    print(f"OK   docs http://{host}:{a.port}/  (dir {shown}, Ctrl+C to stop)", flush=True)
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        httpd.server_close()


if __name__ == "__main__":
    main()
