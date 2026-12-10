# Runtime implementation notes

This starting reference was checked against runtime commit `fab14e3` and the paired Formewright example at `c4d2f72`. Verify API names and ABI symbols against the runtime revision selected for your app. [Runtime baseline](https://github.com/watkipet/peachpup.runtime/commit/fab14e37ea1c50415d2cd71d0837174ab080deb4) · [Formewright baseline](https://github.com/watkipet/formewright/commit/c4d2f72d67ca85baa67dc7661d0e199f63405573)

## CMake and module loading

Use `add_subdirectory` with the selected runtime source checkout and link the host to `PeachPup::Runtime`. The standalone executable and text codec are optional targets. Put C++ project block factories in a CMake `MODULE`, build it with the same PeachPup headers and C++ toolchain as the host, and export `peachpup_native_cpp_v2` with the `CppModuleEntry` signature. The host uses `EmbeddedRuntime::load_native(path)` and calls `create(NativeBinding{key, version, configuration})` on the resulting module.

For a scalar leaf in C or another language with C interoperability, the v1 C interface supports one scalar input and output. Use the descriptor and synchronous callback contracts in `include/peachpup/extensions.h`. For persisted graphs, load a format module with `EmbeddedRuntime::load_codec(path)`. See `docs/extensions.md` and `docs/persistence.md` in the runtime checkout for details.

## Ordinary blocks for batch data

At this revision, `Block::values` makes a composite with one named child and typed output per entry. `Block::agent` reads an input block, creates work blocks, and emits their enclosing composite. For assembly from known children, call `Block::collection`. Run a batch through `Block::execute_collection` and use `read_values` to read result ports in declaration order. Inputs, work, and results all travel on ports of type `block`. The graph text codec requires that type spelling at the collection boundary.

## Working examples

- `tests/embedding` in the runtime checkout is an independent CMake consumer. It loads C and C++ modules and tests the simulated OS with `echo.ppgraph`. The runtime's `runtime.embedding` CTest configures, builds, and exercises the consumer.
- `tests/unit/blocks_test.cpp` in the runtime checkout shows a batch whose collection can be inspected before the work runs. It verifies ordering, a failed member, and an empty input block.
- `src/module.cpp`, `src/main.cpp`, and `src/agent_batch.cpp` in the Formewright checkout show a publishing application that loads its project module and builds collections for SVG copies and Markdown table rows. The publishing fixture inspects the generated asset-copy graph and runs both reader paths.
