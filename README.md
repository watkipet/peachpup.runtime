# peachpup.runtime

The runtime for the [PeachPup OS](https://github.com/watkipet/peachpup).

The runtime executes hierarchical PeachPup blocks in-process. Hosted code and virtual-time simulation use the same executor. Applications can drill into the logical graph even when a native kernel executes a composite block.

## Build

Requirements: CMake 3.23 or later and a C++20 compiler (Apple Clang on macOS, MSVC on Windows, GCC or Clang on Linux).

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

Use the release preset for an optimized build. On Windows use a Visual Studio installation with the C++ desktop workload. The executable target is `peachpup-runtime`; the embeddable library target is `PeachPup::Runtime`.

An application can use `add_subdirectory` to link `PeachPup::Runtime` and control execution in its own process. The standalone simulated OS and the graph text codec build by default for a top-level checkout. Embedded builds can opt in with `PEACHPUP_BUILD_STANDALONE` and `PEACHPUP_BUILD_TEXT_CODEC`.

## Architecture

See [architecture](docs/architecture.md) for block authoring, inspection, and the current operating modes.

See [extension loading](docs/extensions.md) for the host API and how to build and deploy native block and codec libraries.

See [browser graph viewer](docs/viewer.md) to open a saved graph interactively or embed the viewer in an application.

See [graph persistence](docs/persistence.md) for encoding, restoring, and inspecting saved block graphs and coordinating a native checkpoint.

## App authoring skill

[PeachPup Apps](skills/peachpup-apps/SKILL.md) guides Codex through block graph design, embedding, and project extension loading. Update the skill and validate its examples as part of any app-facing architecture or runtime change.

## License

Apache License 2.0; see [LICENSE](LICENSE).
