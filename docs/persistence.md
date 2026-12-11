# Graph persistence

The runtime describes a block graph independently of any file encoding. A description stores the root, a versioned table of definitions, child instance names, ordered typed ports, evaluation mode, wiring, and native implementation bindings. It records shared definitions once, including when several instances use the same block. IDs are scoped to the document. Clocked feedback is stored as wiring. A cycle in the definition hierarchy is invalid.

## Save, inspect, and restore

Include `peachpup/persistence.hpp` for descriptions and graph I/O, and `peachpup/embedded.hpp` to load a codec. Use `describe_graph` to get the description, `save_graph` and `load_graph` for disk I/O, and `inspect_graph` to reconstruct a graph for inspection. The standalone executable loads the text codec beside itself by default when built with `PEACHPUP_BUILD_TEXT_CODEC`. Use `--codec LIBRARY` to supply a codec explicitly.

```sh
peachpup-runtime --inspect-graph example.ppgraph
peachpup-runtime --mermaid-graph example.ppgraph > example.mmd
```

A native block can opt into executable restoration by declaring a binding with `with_binding`. Its key, implementation version, and caller-owned configuration are recorded. The caller supplies a resolver for keys and configuration it understands. `restore_graph` validates the entire description before invoking the resolver and rejects unreadable bindings. Opaque native blocks can still be saved and inspected. Use explicit configuration values for portable data and resolve local resources in the application.

```cpp
using namespace peachpup::runtime;

const Contract identity{{{"value", Type::text}}, {{"value", Type::text}}};
Kernel echo = [](const Signals& in) { return in; };
const NativeBinding binding{"example.echo", 1, {}};
auto block = Block::primitive("Echo", identity, echo)->with_binding(binding);

EmbeddedRuntime runtime;
auto codec = runtime.load_codec(codec_path);
save_graph("example.ppgraph", describe_graph(*block), codec);
auto loaded = load_graph("example.ppgraph", codec);
auto restored = restore_graph(*loaded, [&](const NativeBinding& required,
                                           const Contract& contract) -> Kernel {
    return required == binding && contract == identity ? echo : Kernel{};
});
```

`describe_graph_block` and `restore_graph_block` let this flow be wired between PeachPup blocks, including graphs produced at execution time. A codec provides an encoder from `description` to `document` and a decoder in the opposite direction. The runtime represents encoded bytes in a string. The dependency-free `PEACHPUP-GRAPH` text codec is the first implementation. It has a separate format version, quoted strings with byte escapes, and a deterministic record order. Version 2 records nominal types and immutable constants, including block references within the definition table. A factory and its realized output can be saved separately. The text codec still reads version 1 graph files. Collection blocks are stored as composite definitions with children and wiring. All connections carrying a collection use ports of type `block`. Other codecs can use the same description. Saves stage a complete document next to the destination before renaming it into place.

Use `--run-graph` to restore and execute a document. Register each native binding key with its implementation library. The bootstrap checks that the implementation provides the saved contract. Use `--trigger` to publish a clocked root sample at virtual tick zero before reading outputs.

```sh
peachpup-runtime --run-graph echo.ppgraph --native example.echo ./echo-library \
  --text source "hello from disk"
```

Replace `./echo-library` with the actual module path. `--integer` takes a signed 64-bit decimal value and `--boolean` takes `true` or `false`. [Extension loading](extensions.md)

## Cooperative state capture

Graph files store structure and native bindings. To capture live native state, supply the checkpoint coordinator with the participating instances, their `CheckpointParticipant` adapters, and a writer. An adapter can send a synchronization request to its worker and wait for a safe point. After all requests have been sent and all participants have acknowledged, the coordinator collects their snapshots and invokes the writer. Native adapters can share immutable snapshots with the writer. Every requested participant receives completion or cancellation so it can resume.

Participants without an adapter are unsupported. An adapter can refuse. In either case the writer is skipped and the caller receives the outcome. The writer is also skipped when a required capture fails. The supplied writer owns the encoding and publication of checkpoint state. This interface coordinates caller-registered participants within a process. Automatic runner and simulator state capture, restoring captured state, and distributed checkpoints remain open.
