# Runtime implementation notes

This reference follows the runtime-managed scheduling API introduced on the `collection-blocks` branch. Verify API names and ABI symbols against the runtime revision selected for your app.

## CMake and module loading

Use `add_subdirectory` with the selected runtime source checkout and link the host to `PeachPup::Runtime`. The standalone executable and text codec are optional targets. Put C++ project block factories in a CMake `MODULE`, build it with the same PeachPup headers and C++ toolchain as the host, and export `peachpup_native_cpp_v4` with the `CppModuleEntry` signature. The host uses `EmbeddedRuntime::load_native(path)` and calls `create(NativeBinding{key, version, configuration})` on the resulting module.

For a scalar leaf in C or another language with C interoperability, the v1 C interface supports one scalar input and output. Use the descriptor and synchronous callback contracts in `include/peachpup/extensions.h`. For persisted graphs, load a format module with `EmbeddedRuntime::load_codec(path)`. See `docs/extensions.md` and `docs/persistence.md` in the runtime checkout for details.

## Ordinary blocks for batch data

At this revision, `Block::values` makes a composite with one named child and typed output per entry. `Block::agent` reads an input block, creates work blocks, and emits their enclosing composite. For assembly from known children, call `Block::collection`. Run a batch through `Block::execute_collection` and use `read_values` to read result ports in declaration order. Use `EmbeddedRuntime::evaluate` at the application boundary and the supplied `ExecutionContext::evaluate` for generated work inside a native kernel. Use `Block::stored_values` to inspect a stored record without evaluating it. Inputs, work, and results all travel on ports of type `block`. The graph text codec requires that type spelling at the collection boundary.

## Modify blocks and compose factories

Create a named template with `Block::values` or label an ordinary block with `with_type`. Use a nominal block port such as `{"template", Type::block, "my-app.String"}` when the input requires a particular block type. `Block::modify` exposes one typed port per selected property. `Block::factory` assembles that modifier and its template connection into an ordinary composite. For a native allocation loop, use `with_values` and `with_child` directly to bind immutable parameters without a separate evaluation per field. Keep borrowed `stored_values` tied to the lifetime of the block.

Save the factory through the graph codec and save an evaluated result separately when needed. A template's immutable constants can travel in the graph file. Native effects still require a resolver for their bindings. See `docs/block-factories.md` in the runtime checkout and Formewright’s SVG-copy factory in `src/publishing.cpp`.

## Browser drill-down

Use `Block::agent(name, collection_name)` and wire the factory through its `factory` input when the generating graph needs to be serialized and inspected. A block-valued constant can supply a composite factory, including its template and modifier.

Use `Block::conditional(name, branch_contract)` for a choice between functional branches with the same typed ports. Wire the Boolean to `condition` and pass branch definitions as values on `when-true` and `when-false`. Shared data inputs feed the selected branch. Upstream producers of these inputs still follow ordinary scheduling, so keep branch-specific effects inside the branch graphs.

Create a pull FIFO with `Block::enumerable(name)` using a producer that takes `state` and returns a `step` of type `peachpup.enumeration-step`. Use `Block::yield` to emit a payload and successor state, or supply `Block::enumeration_end()` for exhaustion. Each `Block::enumerate_next(name)` request returns a record with `done` or an item and next cursor. The cursor keeps one preceding entry. An open native input resource can require its own checkpoint implementation.

An application can link `PeachPup::Viewer` with `PEACHPUP_BUILD_VIEWER` and start a `peachpup::viewer::GraphViewer` for an instantiated graph. Keep the viewer alive while the browser should be able to inspect the graph. The viewer follows block-valued constants, so a stored factory and its template are searchable. For editing, use `peachpup_native_sources(my_module GIT "${repo_url}" SOURCES my.key=src/kernel.cpp)` after defining the module target. Pass `GraphViewer(*root, {{"my.key", module}}, cmake_toolchain())` the same module used by the graph. Use a source mapping per binding, including native children of logical composites. The viewer reads the file on demand. See `tests/editor.py` and `tests/editor_host.cpp` for a working Git rebuild and reload. [Viewer API](../../../docs/viewer.md)

## Working examples

- `tests/embedding` in the runtime checkout is an independent CMake consumer. It loads C and C++ modules and tests the simulated OS with `echo.ppgraph`. The runtime's `runtime.embedding` CTest configures, builds, and exercises the consumer.
- `tests/unit/blocks_test.cpp` in the runtime checkout shows a batch whose collection can be inspected before the work runs. It verifies ordering, a failed member, and an empty input block.
- `src/module.cpp`, `src/main.cpp`, and `src/agent_batch.cpp` in the Formewright checkout show a publishing application that loads its project module and builds collections for SVG copies and Markdown table rows. The publishing fixture inspects the generated asset-copy graph and runs both reader paths.
