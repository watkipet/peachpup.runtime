---
name: peachpup-apps
description: Build or refactor applications that run on PeachPup blocks, including embedded CMake hosts and applications restored by the simulated OS. Use for designing block graphs, decomposing native application logic, and packaging project block extensions.
---

# Write PeachPup apps

Use the target application's pinned runtime revision. Check the current PeachPup knowledgebase for architecture decisions and the selected runtime headers and tests for implemented APIs. Surface any mismatch between them, especially when an app targets a release that predates the design. [PeachPup knowledgebase](https://github.com/watkipet/peachpup.knowledgebase) · [PeachPup Runtime](https://github.com/watkipet/peachpup.runtime)

## Design the graph

- Start with the application boundary, typed ports, effects, and observable behavior. Sketch the top-level composite and break each stage into blocks with useful contracts. Compose behavior from blocks wherever practical. Keep leaf kernels small and isolate external effects.
- When migrating coarse native code, preserve a behavior fixture and split the implementation into smaller blocks in passes. Measure before choosing a native implementation for performance. Test alternate implementations against the same contract and logical graph. Generate drill-down from that graph with `describe`, `inspect`, and `mermaid`. Supply the logical child graph explicitly when a native composite needs drill-down. Opaque primitives expose their declared ports.
- Represent a collection as an ordinary block containing named child blocks. Pass it on a block-valued port and preserve the member order where it matters. Agents can create members, construct the enclosing block, and pass it onward for inspection or execution. Construction, assembly, and execution may be separate stages. Express dependencies and ordering constraints through the graph and let PeachPup schedule independent work. Verify ordered results, per-item failures, and empty input where the batch supports them.
- Use ordinary blocks as templates. Construct a factory as a composite with a typed modifier and either a contained template or a typed template input. Treat a modifier as an agent because it produces a shallow copy of another block. Give repeated native work a shared operation and specialize only its stored parameters.
- Use an enumerable when an ordered consumer can make progress one block at a time. Pull the next member only when the consumer needs it. Buffer the context that the algorithm actually requires.
- Review repeated construction in native readers, scanners, and agents for factory opportunities. Put stable factory rules, templates, and wiring in the saved graph and pass the factory to its consumer as a block value. For streaming input, invoke the factory as each item is read through the supplied execution context. Read the serialized graph or use the text inspection tools to verify that the factory, template, and modifier are expressed in the graph. Use the browser when verifying browser behavior.
- Prefer graph inputs, blocks, and wiring for application decisions. Place deferred work inside branch blocks and use the runtime conditional when only one branch should execute. Identify runtime limitations that force control flow or scheduling into a native leaf and explain the limitation to the user.
- Keep clocked state and external effects explicit. A native worker owns its private state. Graph serialization describes topology and bindings. Live state capture requires explicit worker participation.

## Choose the host and extension boundary

- In an embedded application, link the core and let the application control initialization, graph selection, and I/O. Submit graphs to the runtime. PeachPup owns evaluation, workers, and sequential scheduling chunks. Native kernels that submit generated work should use the execution context supplied by PeachPup.
- For a graph restored by the simulated OS, use its bootstrap layer and supply the codec and native bindings it needs.
- Package project-specific native implementations as dynamically loaded modules. Keep project and codec dependencies outside the shared runtime. Resolve modules by an explicit application-selected path and check the declared ports and binding before use.

For editable native modules, map each bound kernel to its source file, prefer a pinned Git URL and share one loaded module handle across the graph and viewer. Verify a live edit against an existing instance.

Read [current implementation notes](references/runtime.md) for CMake setup, module exports, and the verification fixtures. Build and test through the intended host entry point and inspect the generated graph. For an alternate implementation, compare both outputs and drill-down against the shared logical definition.

## Maintain this skill

The versioned source lives at `skills/peachpup-apps` in `watkipet/peachpup.runtime`. When an accepted architecture decision or a shipped runtime change affects app authoring, update the relevant guidance and examples in the same change and validate them against the new API. Keep architecture rules here and revision-specific implementation details in the reference.
