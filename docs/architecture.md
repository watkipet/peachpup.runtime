# Hosted runtime architecture

Status: initial design proposal, not an implemented specification.

## Requirements

- C++, CMake, macOS Apple Clang, Windows MSVC, Linux.
- One execution environment for hosted PeachPup and simulation; do not duplicate core execution semantics.
- Proposed defaults: C++20, Linux GCC and Clang, Debug and Release, CTest, minimal dependencies, x86-64 and ARM64 where supported.

## Layers

```mermaid
flowchart TD
    UI[User interfaces and agents] --> Core[PeachPup core]
    Core --> Platform[Platform service interfaces]
    Platform --> Sim[Simulation backend]
    Platform --> Host[Hosted backend]
    Sim --> OS[Host OS]
    Host --> OS
```

Core responsibilities include computational graphs, execution, state, live modification, constraint analysis and exception propagation. Host-specific services should be isolated behind portable interfaces. A future native backend may implement the same contracts where practical.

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
- src/platform: platform contracts and OS-specific implementations (macos, windows, linux).
- src/simulation and src/hosted: service implementations.
- apps: executable entry points.
- tests/unit, integration, scenarios: progressively larger tests.
- examples: sample graphs and scenarios.

Only directories with actual files are created initially.

## Next decisions

Define the relationships between blocks, logical nodes, runtime processes and physical resources; determine scheduling and clock contracts; define state ownership, graph identity and portability boundaries. Multiple virtual nodes per process are a proposal. Preserve the ability to test live state duplication, replacement, rollback, network partitions and exception propagation without committing to implementation details prematurely.

## Implementation status

The current scaffold provides a static library, a version-reporting executable and smoke tests. No graph execution, simulation clock, distributed communication, platform backend or live modification is implemented yet.
