# Browser graph viewer

The optional graph viewer serves an interactive snapshot of a PeachPup graph. The browser draws the graph in JavaScript. It can search the hierarchy, drill into a block, inspect its ports and wiring, and pan, zoom, or fit the diagram. The viewer listens on a local loopback address and serves its assets from the executable.

For a block-valued constant, choose **Open stored block** to follow its reference. Search also finds blocks reached through these references, such as stored factory definitions and templates.

## Standalone runtime

```sh
peachpup-runtime --view-graph application.ppgraph
peachpup-runtime --view-graph application.ppgraph --web-no-open
peachpup-runtime --run-graph application.ppgraph --web
```

`--view-graph` opens the default browser. `--web-no-open` shows the URL for manual opening. On `--run-graph`, supply the usual native bindings and inputs. The viewer opens before execution and stays available after a successful run. Press Ctrl+C to stop serving.

`PEACHPUP_BUILD_VIEWER` defaults to enabled in the top-level runtime checkout and disabled when embedded as a CMake subproject.

## Embedded application

Enable `PEACHPUP_BUILD_VIEWER` and link `PeachPup::Viewer`. Construct the viewer from the root of your application graph or a subtree.

```cpp
#include <peachpup/viewer.hpp>

peachpup::viewer::GraphViewer viewer(*application);
viewer.open_browser();
// Evaluate the application through EmbeddedRuntime and keep the viewer alive.
```

`url()` returns the loopback URL, and `wait()` keeps a command-line host serving until it is interrupted. Destroy the viewer to stop serving in a host with its own lifetime. The snapshot covers the block hierarchy, ports, and connections at construction time. To inspect a collection generated during execution, use its returned block as the viewer root.

## Edit native source

Select a block and choose **Edit source**. Check the file and workspace shown in the dialog. **Apply changes** builds the module in a fresh directory, checks the new library against live bindings, then switches subsequent kernel calls to the new code. Compiler diagnostics appear beside the draft. A failed build, incompatible layout or failed commit keeps the previous library active and restores the file if it still contains the submitted text. Concurrent edits invalidate a stale draft.

For example, after the debug embedding test on macOS, run from the runtime checkout:

```sh
build/debug/peachpup-runtime --view-graph tests/embedding/echo.ppgraph \
  --native fixture.echo build/debug/embedded-consumer/libfixture_c.so
```

Supply each key with `--native KEY LIB`. Both viewer commands share registrations for the same library path. `--view-graph` instantiates the selected implementation when opening source. `--run-graph --web` runs the graph once. Applying an edit never replays earlier effects.

An embedded host can keep evaluating its existing block after edits:

```cpp
using namespace peachpup::runtime;
auto module = EmbeddedRuntime{}.load_native(library);
auto block = module.create({"app.echo"});
peachpup::viewer::GraphViewer viewer(*block, {{"app.echo", module}}, cmake_toolchain());
viewer.open_browser();
```

The original snapshot constructor supports inspection. Editing requires a trusted module with a mapped binding, its UTF-8 source file (up to 1 MiB), and the project's build dependencies. The viewer accepts edits from its loopback origin and resolves the binding on the server. Build scripts and native code run with the host's permissions.

### Package an editable module

After adding PeachPup and defining a CMake module or shared library target, include its recipe:

```cmake
peachpup_native_sources(my_blocks
  GIT "${repository_url}"
  SOURCES app.echo=src/echo.cpp app.scale=src/scale.cpp
  OPTIONS ENABLE_NATIVE=ON)
```

Use a credential-free clone URL and a clean checkout. The helper records HEAD at configure time, or accepts `REVISION` with a full commit ID. Set `ROOT` to the repository root when the top-level CMake project is in a subdirectory. Paths in SOURCES are relative to ROOT. Pass required cache settings via OPTIONS. Keep build outputs under the build tree. Omit GIT for a local-only build.

The toolchain first clones and checks out the pinned revision. The default checkout parent is `~/.peachpup/source-checkouts` on POSIX and `%LOCALAPPDATA%/.peachpup/source-checkouts` on Windows. A host can pass its own parent to `cmake_toolchain(path)`. The checkout stays on disk at a detached HEAD. Successful Git edits commit only the selected file there. Publishing is a separate operation. If checkout fails, the toolchain tries the library-relative source root, then the absolute fallback. Local edits update the displayed file directly. The viewer keeps using the resolved workspace for that module throughout the session.

A reload uses a fresh image path for the running process. The original deployed library stays on disk. To use a change on the next launch, build and deploy the edited checkout.

### Metadata and toolchains

The generated module exports `peachpup_sources_v1`, a NUL-terminated UTF-8 character array with C linkage. Each LF-separated line is a unique `key=value` pair. A producer in any language can export this data alongside a supported native entry point.

| Field | Meaning |
| --- | --- |
| `source.<binding key>` | Source file relative to the checkout root |
| `git`, `revision` | Clone URL and full commit hash |
| `relative`, `absolute` | Source roots relative to the module directory and absolute fallback |
| `project`, `target`, `artifact` | Project directory relative to root, CMake target and build-relative library path |
| `generator`, `config`, `cmake.<name>` | CMake generator, build configuration and cache settings |

Implement [NativeToolchain](../include/peachpup/toolchain.hpp) for another build system. Resolve the file in `read`, report its workspace in `location`, and compare the expected bytes in `apply`. Call `module.reload(fresh_path, before_publish)` with a callback for the commit. The callback runs under the module writer lock after validation. Avoid reentering create or reload from it. The module's path and recipe identify the original deployment throughout the session.
