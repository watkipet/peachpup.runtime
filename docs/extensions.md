# Embedding and extension loading

Link `PeachPup::Runtime` into an ordinary application and include `peachpup/embedded.hpp`. The application decides when to construct and execute each graph, which inputs to provide, and which libraries to load. Each runner or simulator has its own execution state. The standalone `peachpup-runtime` executable uses the simulated OS bootstrap for graph restoration and execution.

```cpp
using namespace peachpup::runtime;

EmbeddedRuntime runtime;
auto module = runtime.load_native(library_path);
auto block = module.create(NativeBinding{"example.echo", 1, {}});
auto view = mermaid(*block);
auto outputs = Runner(block).read({{"source", Value{std::string("hello")}}});
```

Build each extension as a shared module. Pass the path of a trusted library explicitly. The loader resolves relative paths from the working directory. A host can deliberately locate its bundled library beside the executable using `executable_path()`. Blocks and codecs returned to the host retain their module as long as they need its code, including work blocks emitted during evaluation.

## Native block libraries

A native binding supplies an implementation key, version, and configuration bytes. The module declares the block's name and typed ports. A module can expose implementation-independent PeachPup wiring and attach a kernel to execute a composite. Graph inspection and Mermaid use the declared wiring. A primitive without child wiring is inspectable at its port boundary. Graph persistence records the binding and description. A native worker with mutable state can participate in a separately coordinated checkpoint. [Graph persistence](persistence.md)

The scalar ABI in `peachpup/extensions.h` lets C and other languages with C interoperability provide blocks. Export `peachpup_native_c_v1` with the `pp_library_v1` signature. Return a module-lifetime descriptor for a supported key and version. Version 1 supports one named input and one named output of Boolean, signed 64-bit integer, or text type. Use zero or one for Boolean values and pointer-plus-length buffers for text and configuration. Input buffers are valid during the evaluation call. Call the result callback exactly once before returning, with a value or an error. The host copies result bytes during the callback.

For rich graph factories, include `peachpup/extensions.hpp` and export `peachpup_native_cpp_v2` with the `CppModuleEntry` signature. Set the output `BlockPtr` for a supported binding and leave it empty for an unknown binding. Factories can compose blocks, attach native kernels, and emit blocks on block-valued ports. A collection travels as a composite block value. Build the host and the C++ module with matching PeachPup headers, compiler, C++ runtime, and ABI-affecting build flags.

## Graph codec libraries

Load a format with `EmbeddedRuntime::load_codec(path)` and pass the returned codec to the graph I/O functions. A codec library exports `peachpup_codec_cpp_v2` with the `CppCodecEntry` signature and fills in the supplied `GraphCodec`. The same C++ compatibility requirements apply. Rebuild C++ libraries exporting v1 against the v2 headers, which represent collections as blocks. The `peachpup_graph_text` module implements the `PEACHPUP-GRAPH` text format. Build it with `PEACHPUP_BUILD_TEXT_CODEC`; the graph types and executor remain available in core-only builds.
