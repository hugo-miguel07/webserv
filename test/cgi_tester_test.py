#!/usr/bin/env python3
"""Exercise the supplied CGI executable, including the failing 100 MB POST.

Run `make && python3 -B test/cgi_tester_test.py` from the repository root.
"""

import http.client
import signal
import socket
import subprocess
import tempfile
import time
from pathlib import Path

from integration_test import PROJECT


def main():
    with tempfile.TemporaryDirectory(prefix="webserv-cgi-tester-", dir="/tmp") as temporary:
        work = Path(temporary)
        with socket.socket() as reserve:
            reserve.bind(("127.0.0.1", 0))
            port = reserve.getsockname()[1]
        config = work / "test.config"
        config.write_text((PROJECT / "configurations/tester.config").read_text().replace(
            "listen 8081;", "listen %d;" % port, 1))

        # Mixed case and binary bytes check that the real CGI transforms the
        # complete body, including bytes after embedded NULs.
        block = b"aBz\x00\r\n19" * 125000
        expected = block.upper()

        def request(path, blocks, chunked=False):
            connection = http.client.HTTPConnection("localhost", port, timeout=30)
            try:
                connection.putrequest("POST", path)
                connection.putheader("Content-Type", "application/octet-stream")
                if chunked:
                    connection.putheader("Transfer-Encoding", "chunked")
                else:
                    connection.putheader("Content-Length", str(len(block) * blocks))
                connection.endheaders()
                for _ in range(blocks):
                    if chunked:
                        connection.send(("%x\r\n" % len(block)).encode())
                    connection.send(block)
                    if chunked:
                        connection.send(b"\r\n")
                if chunked:
                    connection.send(b"0\r\n\r\n")
                response = connection.getresponse()
                assert response.status == 200, (path, response.status, response.read()[:500])
                assert int(response.getheader("Content-Length")) == len(block) * blocks
                for _ in range(blocks):
                    assert response.read(len(block)) == expected, "CGI body mismatch"
                assert response.read() == b"", "unexpected trailing output"
                print("[PASS] POST %s: %d bytes, %s, HTTP 200 and complete CGI output" % (
                    path, len(block) * blocks, "chunked" if chunked else "fixed"), flush=True)
            finally:
                connection.close()

        with (work / "server.log").open("w+") as log:
            server = subprocess.Popen([str(PROJECT / "webserv"), str(config)],
                                      cwd=PROJECT, stdout=log, stderr=log)
            try:
                deadline = time.monotonic() + 5
                while True:
                    if server.poll() is not None:
                        raise RuntimeError("server exited during startup")
                    try:
                        with socket.create_connection(("127.0.0.1", port), timeout=.1):
                            break
                    except OSError:
                        if time.monotonic() >= deadline:
                            raise
                        time.sleep(.02)
                request("/directory/youpi.bla", 1)
                request("/directory/youpla.bla", 1)
                request("/directory/youpla.bla", 100)
                request("/directory/youpla.bla", 100, chunked=True)
                request("/directory/after-large.bla", 1)
                print("All supplied CGI tester tests passed. count=5", flush=True)
            except Exception:
                log.seek(0)
                print(log.read())
                raise
            finally:
                if server.poll() is None:
                    server.send_signal(signal.SIGINT)
                try:
                    server.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    server.kill()
                    server.wait()


if __name__ == "__main__":
    main()
