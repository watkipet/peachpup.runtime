# SPDX-License-Identifier: Apache-2.0
"""Exercise a real C++ rebuild and an already instantiated block through the viewer."""
import http.client
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from urllib.parse import urlsplit

runtime = Path(__file__).resolve().parents[1]


def fixture(root):
    repo = root / "original"
    repo.mkdir()
    shutil.copytree(runtime / "cmake", repo / "cmake")
    shutil.copytree(runtime / "include", repo / "include")
    source = (runtime / "tests/embedding/native.c").read_text().replace(
        "PEACHPUP_EXPORT", 'extern "C" PEACHPUP_EXPORT')
    (repo / ".gitattributes").write_text("*.cpp text eol=lf\n")
    (repo / "echo.cpp").write_bytes(source.encode())
    (repo / "CMakeLists.txt").write_text("""
cmake_minimum_required(VERSION 3.23)
project(EditorFixture LANGUAGES CXX)
include(cmake/NativeSources.cmake)
add_library(echo MODULE echo.cpp)
target_include_directories(echo PRIVATE include)
peachpup_native_sources(echo GIT "${ORIGIN}" SOURCES fixture.echo=echo.cpp OPTIONS "ORIGIN=${ORIGIN}")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/path-$<CONFIG>" CONTENT "$<TARGET_FILE:echo>")
""")
    subprocess.run(["git", "init", "-q"], cwd=repo, check=True)
    subprocess.run(["git", "add", "."], cwd=repo, check=True)
    subprocess.run(["git", "-c", "user.name=Test", "-c", "user.email=test@example.invalid",
                    "-c", "commit.gpgsign=false", "commit", "-qm", "Original"], cwd=repo, check=True)
    build = root / "build"
    subprocess.run(["cmake", "-S", repo, "-B", build, "-DCMAKE_BUILD_TYPE=Release",
                    "-DORIGIN=" + repo.as_uri()], check=True)
    subprocess.run(["cmake", "--build", build, "--config", "Release"], check=True)
    library = Path((build / "path-Release").read_text())
    moved = root / library.name
    shutil.copy(library, moved)
    return moved


def exercise(server, root):
    url = urlsplit(server.stdout.readline().strip())

    def evaluate():
        server.stdin.write("original\n")
        server.stdin.flush()
        return server.stdout.readline().strip()

    def post(action, status, body="", revision="", origin="http://" + url.netloc):
        client = http.client.HTTPConnection(url.netloc, timeout=60)
        try:
            client.request("POST", "/api/source/0/" + action, body.encode(), {
                "Origin": origin, "X-PeachPup-Editor": "1", "X-PeachPup-Revision": revision})
            response = client.getresponse()
            message = response.read().decode()
            assert response.status == status, message
            return message
        finally:
            client.close()

    assert evaluate() == "original"
    post("open", 403, origin="https://example.invalid")
    opened = json.loads(post("open", 200))
    revision = opened["revision"]
    source = opened["source"]
    checkout, = (root / "checkouts").glob("*/repo")
    concurrent = json.loads(post("open", 200))
    post("apply", 422, "#error broken\n" + source, revision)
    post("apply", 422, source.replace('"result"', '"renamed"'), revision)
    assert evaluate() == "original"
    assert (checkout / "echo.cpp").read_text() == source
    edited = source.replace("emit(context, in, success);",
                            'pp_scalar value = *in; value.text = {"new", 3}; emit(context, &value, success);')
    post("apply", 200, edited, revision)
    post("apply", 409, source, revision)
    post("apply", 422, source + "// stale", concurrent["revision"])
    assert evaluate() == "new"
    assert json.loads(post("open", 200))["source"] == edited
    assert (root / "original/echo.cpp").read_text() == source
    assert subprocess.check_output(["git", "rev-list", "--count", "HEAD"], cwd=checkout).strip() == b"2"


with tempfile.TemporaryDirectory(prefix="editor test ") as directory:
    root = Path(directory).resolve()
    with subprocess.Popen([sys.argv[1], fixture(root), root / "checkouts"],
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as server:
        try:
            exercise(server, root)
        finally:
            server.stdin.close()
            server.wait(timeout=5)
