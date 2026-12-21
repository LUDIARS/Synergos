# C++ toolchain

Initial verified build environment: CMake 4.1.2; Visual Studio 2022 Community,
MSVC 19.39.33523.0 / tools 14.39.33519; Windows SDK 10.0.19041.0; target x64.
C++23 is required (since 2026-12-18; C++20 before). MSVC 19.52 or newer compiles
with `/std:c++23`, older MSVC with `/std:c++latest` (`lorica_use_iso_cxx23`).
Native targets compile with warnings as errors, without
compiler language extensions. Every target this repository builds (libraries,
tests, fuzz replay runners and the vendored Monocypher) takes Lorica's baseline
hardening profile through `lorica_harden_target`; the root `CMakeLists.txt`
walks the repository's directories, so a new target needs no extra line. The
`SYNERGOS_FUZZ` build (ASan and coverage instrumentation) is not hardened.
The C++23 build and the hardening were compiled on Windows with clang-cl 22.1
(Ninja, lld-link) and with MSVC 19.52; Linux compilers have not been tried. CMake
minimum 3.25 is an interface requirement,
not a claim that every supported compiler/version has been verified.

JSON uses the LUDIARS common C++ library Lapilli::core (`lapilli::json`, from
LUDIARS/Lapilli `native/`), which is built on nlohmann_json 3.11.3 (MIT) and on
LUDIARS/Lorica. `cmake/SynergosLapilli.cmake` pins all three by commit or release
archive and SHA-256, and builds only `Lapilli::core`. It is the only JSON
implementation and the same one the other LUDIARS C++ code uses (it replaced
Boost.JSON, which had replaced yyjson). Every native target reaches it through
the L1 `synergos_codec` wrapper, which reads with `lapilli::json::parse_strict`:
strict RFC 8259 with UTF-8 validation that also rejects duplicate keys, a byte
order mark, `-0` and numbers that overflow a double (SPEC-SY-json-codec).
Basic building blocks such as this belong in Lapilli rather than in Synergos.
Other transport/crypto/UI dependencies must be pinned and licensed before their
integration. A library build does not establish runtime parity.

Custody SHA-256 and HMAC use Windows CNG (`bcrypt`, supplied by Windows), or
OpenSSL 3 Crypto on Unix. CMake rejects OpenSSL versions below 3. The Unix
implementation and CI matrix have not yet run locally. Record the exact installed
OpenSSL version in release provenance before claiming a reproducible Unix build.
API references: [CNG hashing](https://learn.microsoft.com/en-us/windows/win32/seccng/creating-a-hash-with-cng),
[OpenSSL MAC](https://docs.openssl.org/3.3/man3/EVP_MAC/).

```
cmake -S . -B build-native -G "Visual Studio 17 2022" -A x64 -DBUILD_TESTING=ON
cmake --build build-native --config Release --parallel 4
ctest --test-dir build-native -C Release --output-on-failure
node --test spec/plan/redesign-analysis/workflows/tests/find-verify.test.mjs
```

The above test binaries are finite unit tests, not a daemon/service start.
Service lifecycle and runtime acceptance require the main checkout and Excubitor.

Verified on 2026-10-17: five native CTest cases passed on Windows Release (framing,
version/path rules, manifest/state JSON, SHA-256/HMAC/receipt compatibility,
exclusive durable publication). Node verification-policy tests also passed.
The publication test covers Unicode paths, a binary payload over 2 MiB, empty
files, refusal to overwrite a file/directory, and partial cleanup on failure.
It does not simulate power loss or establish storage-device durability.

There is no production native executable yet. Native peer transport, IPC server,
project lifecycle, user interfaces and the Excubitor service definition remain
required before main-folder execution can meet the user request.

## Dependency budget

Windows native contracts use the C++ standard library, Windows SDK/CNG, and one
C JSON library for exact integer JSON compatibility. OpenSSL is
required only on Unix for the same cryptographic primitives. No GUI toolkit,
network framework, package manager or separate crypto implementation is added.
The Windows build-memory measurement helper uses Python's standard library and
the existing OS process APIs; it installs no monitoring package.

For the lowest measured build-driver overhead on Windows, use an existing x64
Visual Studio Developer Command Prompt and the bundled NMake tool:

```
cmake -S . -B build-native/nmake -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build-native/nmake
ctest --test-dir build-native/nmake --output-on-failure
```

NMake runs serially here. No new build package is needed. The Visual Studio
generator remains supported and tested. Measurements and scope limitations are
recorded in `build-memory.md`.
