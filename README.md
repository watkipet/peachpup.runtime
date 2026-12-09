# peachpup.runtime

The runtime for the [PeachPup OS](https://github.com/watkipet/peachpup).

The long-term goal is a hosted operating environment and simulator sharing a common execution core, rather than separate implementations. This repository currently contains only the portable build and smoke-test scaffold.

## Build

Requirements: CMake 3.23 or later and a C++20 compiler (Apple Clang on macOS, MSVC on Windows, GCC or Clang on Linux).

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

Use the release preset for an optimized build. On Windows use a Visual Studio installation with the C++ desktop workload. The executable target is `peachpup-runtime`; the embeddable library target is `PeachPup::Runtime`.

## Architecture

See [architecture](docs/architecture.md) for the proposed boundaries, operating modes and roadmap.

## License

Apache License 2.0; see [LICENSE](LICENSE).
