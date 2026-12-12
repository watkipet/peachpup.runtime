# Browser graph viewer

The optional graph viewer serves an interactive, read-only snapshot of a PeachPup graph. The browser draws the graph in JavaScript. It can search the hierarchy, drill into a block, inspect its ports and wiring, and pan, zoom, or fit the diagram. The viewer listens on a local loopback address and serves its assets from the executable.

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
