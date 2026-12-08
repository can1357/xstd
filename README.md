# xstd

[![ci](https://github.com/can1357/xstd/actions/workflows/ci.yml/badge.svg)](https://github.com/can1357/xstd/actions/workflows/ci.yml)

*xstd* is an extremely portable (x64, ARM64, WASM32) and header-only library extending the C++20 STL with useful features. It is mainly extracted from VTIL-Common in an attempt to hopefully completely move it at some point.

## Usage

Add the `includes/` directory to your include path, or consume the CMake target:

```cmake
add_subdirectory(xstd)               # or FetchContent
target_link_libraries(app PRIVATE xstd::xstd)
```

Requires a C++20 compiler. With C++26 reflection (GCC 16+ with `-std=c++26 -freflection`), enum and type names come from `<meta>` instead of parsing compiler signatures, so every enumerator resolves regardless of its value; aggregates hash, serialize, compare and print without a hand-written `tie()` (printing includes member names); and padding bytes are zeroed when trivially copyable types are serialized or hashed, without changing their layout. C++26 structured binding packs provide the same automatic `tie()` without names. `xstd::function_ref`, `xstd::inplace_vector`, `xstd::hive`, `xstd::simd` and `xstd::breakpoint`/`is_debugger_present` follow their C++26 `std` counterparts and alias them when the standard library ships them. Optional CPU instructions follow the compiler's target features or are checked at runtime. On Linux, link `-latomic` when using wide atomics without the CMake target. `xstd/gzip.hpp` and `xstd/zstd.hpp` additionally require zlib and libzstd.

## Development

- Formatting is enforced by `.clang-format` (clang-format >= 19); vendored files are excluded via `.clang-format-ignore`.
- `cmake -B build -DXSTD_BUILD_CHECKS=ON && cmake --build build` compiles the public headers and test programs. Run `ctest --test-dir build --output-on-failure` to execute the tests. CI covers baseline and feature-enabled x64 and ARM64 targets.

## License

BSD-3-Clause, see [LICENSE](LICENSE).
