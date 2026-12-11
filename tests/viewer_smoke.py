# SPDX-License-Identifier: Apache-2.0
import http.client
import json
import queue
import subprocess
import sys
import threading
from urllib.parse import urlsplit


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def main():
    binary, *arguments = sys.argv[1:]
    with subprocess.Popen([binary, *arguments], stderr=subprocess.PIPE, text=True) as server:
        try:
            lines = queue.Queue()
            threading.Thread(target=lambda: lines.put(server.stderr.readline()), daemon=True).start()
            line = lines.get(timeout=5)
            check(line.startswith("PeachPup graph at "), f"viewer did not announce its URL: {line!r}")
            url = urlsplit(line.removeprefix("PeachPup graph at ").strip())
            check(url.hostname == "127.0.0.1" and url.port, "viewer must bind loopback")

            def request(path, method="GET", headers=None):
                connection = http.client.HTTPConnection(url.hostname, url.port, timeout=3)
                try:
                    connection.request(method, path, headers=headers or {})
                    response = connection.getresponse()
                    return response.status, response.read(), response.getheader("Content-Type")
                finally:
                    connection.close()

            code, html, media = request("/")
            check(code == 200 and b"Graph viewer" in html and media.startswith("text/html"), "viewer page")
            code, script, media = request("/app.js")
            check(code == 200 and b"/api/graph" in script and media.startswith("text/javascript"), "viewer script")
            code, css, media = request("/styles.css")
            check(code == 200 and b".viewport" in css and media.startswith("text/css"), "viewer styles")
            code, graph, media = request("/api/graph")
            check(code == 200 and media.startswith("application/json"), "graph data response")
            data = json.loads(graph)
            root = data["definitions"][data["root"]]
            check(root["name"] and root["outputs"], "graph has its root and ports")
            check("binding" not in root and "configuration" not in root, "graph API omits native details")
            code, body, _ = request("/api/graph", "HEAD")
            check(code == 200 and not body, "HEAD must not send a body")
            check(request("/missing")[0] == 404, "unknown route")
            check(request("/api/graph", "POST")[0] == 405, "viewer is read only")
            check(request("/api/graph", headers={"Host": "example.test"})[0] == 400, "non-loopback Host rejected")
        finally:
            server.terminate()
            server.wait(timeout=5)


if __name__ == "__main__":
    main()
