# Hosted runtime architecture

This document describes the in-process runtime and the proposed operating modes beyond the current prototype.

## Requirements

- C++, CMake, macOS Apple Clang, Windows MSVC, Linux.
- One execution environment for hosted PeachPup and simulation; do not duplicate core execution semantics.
- Proposed defaults: C++20, Linux GCC and Clang, Debug and Release, CTest, minimal dependencies, x86-64 and ARM64 where supported.

## Layers

```mermaid
flowchart TD
    App[Embedding application] --> API[Embedded host interface]
    CLI[Standalone executable] --> OS[Simulated OS bootstrap]
    OS --> API
    OS --> Core[Shared PeachPup core]
    API --> Core
    API --> Native[Optional native block libraries]
    API --> Codec[Optional graph codec libraries]
    API --> Platform[Host library loader]
    Viewer[Optional browser viewer] --> Core
```

The core owns graph definitions, inspection, execution, virtual time, and format-independent persistence. The embedded host interface exposes the same runtime to a conventional application. That application chooses its graphs, manages inputs and execution, and loads the extensions it needs. Embedded applications submit their graphs through `EmbeddedRuntime::evaluate`. The runtime owns evaluation and scheduling. Separate simulator instances hold independent samples and event queues.

The simulated OS bootstrap reads a stored graph, resolves its explicitly registered native implementations, and establishes a simulator. The standalone executable uses the bootstrap. Platform-specific library loading is isolated behind a common interface. The optional browser viewer takes a read-only logical snapshot through the public runtime API and serves a JavaScript interface on loopback. Hosts can also provide a binding registry and native toolchain for editing. Following [P-253–P-257](https://github.com/watkipet/peachpup.knowledgebase/blob/ed16f14/architecture/block-extensions.md), modules declare source mappings explicitly. The graph codec carries only the logical binding. A module publishes compatible kernel replacements together after validation. Dispatch retains the selected library through the call, and blocks returned by that call retain their originating library. Calls within one evaluation can span a reload. Hosts requiring a consistent generation throughout a read should pause evaluation during edits. [Extension loading](extensions.md) · [Browser viewer](viewer.md)

## Proposed operating modes

| Mode | Time | Resources |
| --- | --- | --- |
| Deterministic simulation | Virtual | Simulated |
| Real-time simulation | Wall clock | Simulated |
| Hosted execution | Wall clock | Host resources |
| Hybrid execution | Coordinated | Mixed |

Simulation should support virtual time, replay, resource models, fault injection, multiple virtual nodes, snapshots and instrumentation. Determinism requires explicit control of external inputs, scheduling and nondeterministic services. Hybrid mode needs explicit time coordination and may not be replayable without recording external interactions.

## Proposed source boundaries

- include/peachpup: public C++ interfaces.
- src/core, execution, graph, state: portable runtime semantics.
- src/platform: host library loading and executable path discovery.
- src/os: graph restoration and simulator bootstrap for the standalone application.
- src/persistence: format-independent descriptions and a separately built text codec.
- src/simulation and src/hosted: service implementations.
- apps: executable entry points.
- tests/unit, integration, scenarios: progressively larger tests.
- examples: sample graphs and scenarios.

Only directories with actual files are created initially.

## Next decisions

Define the relationships between blocks, logical nodes, runtime processes and physical resources; determine scheduling and clock contracts; define state ownership, graph identity and portability boundaries. Multiple virtual nodes per process are a proposal. Preserve the ability to test live state duplication, replacement, rollback, network partitions and exception propagation without committing to implementation details prematurely.

## Implementation status

The public C++20 API is in `peachpup/blocks.hpp`. The initial runtime aligns with the nested block, evaluation and invalidity model recorded in the project knowledge base at `54e7c9d`.

### Block definitions and views

- Define a leaf's typed input and output ports and provide a C++ kernel. Use a composite for application behavior as soon as its sub-operations have useful contracts. A composite connects named child instances to one another and to its own ports.
- The runtime validates port names, types, single drivers and combinational cycles when constructing a graph. Connections through clocked outputs read the prior sample and can form feedback loops.
- Use `inspect` with a path of child instance names, then call `describe` or `mermaid` on the returned block. Both views are generated from the same graph as the executor. A primitive's view ends at its documented port boundary.
- A functional composite uses its child graph by default. `with_kernel` returns a definition sharing that exact graph and contract, with an alternate implementation for execution. A backend adapter can use the same interface. The caller supplies the semantic equivalence tests for alternate implementations.
- To refine a coarse implementation, first capture its behavior with fixtures. Add a logical decomposition, run it as blocks, and compare it against the existing kernel. Keep a native implementation available if measurement warrants it. The same logical view can describe either execution.

```cpp
using namespace peachpup::runtime;

const Contract text{{{"source", Type::text}}, {{"result", Type::text}}};
auto copy = Block::primitive("Copy text", text, [](const Signals& in) {
    return Signals{{"result", in.at("source")}};
});
auto example = Block::composite("Example", text, {
    {{"copy", copy}},
    {{{"", "source"}, {"copy", "source"}}, {{"copy", "result"}, {"", "result"}}}
});
auto outputs = EmbeddedRuntime{}.evaluate(example, {{"source", Value{std::string("hello")}}});
auto view = mermaid(inspect(*example, {"copy"}));
```

### Block modification and factories

A template is an ordinary block. A factory is a composite that supplies a template and typed replacements to a modifier. It can carry its own template or receive one through a nominally typed block port. The modifier is an agent that returns a shallow copy of the same type and shares unchanged definitions. [Block modification and factories](block-factories.md)

### Execution and virtual time

The runtime plans the dependencies of requested outputs and evaluates each reached kernel instance once per read. A runtime-managed worker pool grows on demand, with an automatic limit of eight workers or the platform’s reported hardware concurrency if lower. Small plans run on the caller. Parallel workers claim chunks of currently ready kernels and run each chunk sequentially. Chunk size follows the amount of ready work. Outputs and failures follow dependencies and declared port order. Applications should express ordering constraints for external effects in the graph. Native kernels use their supplied execution context for nested evaluations, including across C++ module boundaries. A nested evaluation already on a pool worker runs there sequentially, so it can finish without waiting for more workers.

`Block::map` creates a composite with one named instance per supplied key. Instances share one immutable functional block definition with one input and one output. Each key identifies the corresponding input and output ports at the composite boundary. Use the composite's declared output order when collecting ordered results. The generated block and its children can be inspected or rendered with the usual view functions.

A collection block is a composite that contains its member blocks as named children. `Block::agent` takes an input block, creates one work block per output in declaration order, and emits their enclosing collection block on its `graph` port. Call `Block::collection` with named children to construct the same kind of block directly. The batch collection adds a child that gathers member results in input order. `Block::execute_collection` reads the collection block with the runtime’s scheduling policy. The agent output can be inspected without executing the members. The executor returns a result block with one child per result in input order. Empty collections return an empty block, and failed items carry their errors at their original positions.

An agent can take its factory on a block-valued input. Wiring a stored factory into this input makes the factory, template, and modifier part of the saved generative graph. The runtime restores this agent through its built-in binding. The browser viewer can follow stored block references without evaluating the graph. [Generative and realized graphs](https://github.com/watkipet/peachpup.knowledgebase/blob/b55c4f3/architecture/generative-graphs.md)

`Block::conditional` takes a Boolean `condition`, the `when-true` and `when-false` branch blocks as values, and the data inputs from the common functional branch contract. It evaluates the selected branch through the current execution context and returns its outputs. The edges supplying the condition, branch values, and data inputs remain ordinary dependencies. To defer a branch's work, place it inside that branch block. The text codec restores the built-in `peachpup.conditional` binding and can store both branch definitions as ordinary block-valued constants.

Block-valued signals share immutable definitions. `Block::values` builds an ordinary composite with a child and a typed boundary port for each named signal. `Block::stored_values` borrows the immutable elements of a values block without graph execution. `read_values` returns ordered elements and can also evaluate an arbitrary zero-input functional block. Work blocks have one output and capture their inputs when the agent creates them. The factory runs in-process. Its captures are the caller's responsibility, as with other native kernels.

`Block::enumerable` stores a functional producer and its initial state as an ordinary cursor block. `Block::enumerate_next` runs exactly one producer step on demand. A step made with `Block::yield` carries an arbitrary payload block and new producer state. The resulting FIFO entry contains the item, a next cursor, and the preceding entry when available. The next cursor retains only one preceding payload. End of enumeration is explicit and producer failures propagate separately. Saved graphs use the runtime bindings for the enumerable, yield, and advance blocks. The prototype supports synchronous pull. Asynchronous notification, multiple consumers, and checkpointing opaque producer resources remain open.

A simulator trigger evaluates a clocked block at an instance path and publishes all of its outputs as one sample. A downstream kernel can opt in to receive and recover from invalid inputs. Kernels otherwise produce invalid outputs with a tree of upstream causes. Prior to its first trigger, a clocked block returns an invalid signal.

`Simulator` runs the same runner with caller-scheduled triggers on a virtual clock. It orders simultaneous events by insertion order. Copying a simulator duplicates clocked samples and pending events while sharing immutable block definitions. Kernels must keep simulation state in signals or samples for this to provide independent replay. External effects and mutable native captures are outside the copy contract.

The prototype runs on a single node and supports Boolean, text, signed 64-bit integer, block, and graph-description values. Transport and connection timing constraints, physical placement, uncertainty budgets, live revision activation and state migration, and a VHDL adapter remain open. The C++ core can be embedded through the `PeachPup::Runtime` CMake target.
