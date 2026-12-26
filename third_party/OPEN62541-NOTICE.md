# open62541 native OPC UA runtime

FluentHMI Studio and exported runtimes statically link **open62541 v1.4.9**, licensed under the **Mozilla Public License 2.0 (MPL-2.0)** (see `LICENSE` in this directory).

The unmodified official source is pinned by the Git submodule at:

https://github.com/open62541/open62541/tree/403f4628c4aa4cb87a789d1063c1c79338384bcc

During CMake configuration (`cmake/OpcUa.cmake` + `tools/gen_open62541.py`), the build generates a minimal multi-architecture single-file amalgamation (`UA_NAMESPACE_ZERO=MINIMAL`, `UA_ENABLE_SUBSCRIPTIONS=ON`, `UA_ENABLE_ENCRYPTION_MBEDTLS=ON`, `UA_ENABLE_DISCOVERY=ON`, `UA_ENABLE_METHODCALLS=ON`, `UA_MULTITHREADING=0`) into the build tree and applies the following public patch to a separate build copy of `src/ua_util.c`:

- `patches/open62541-threadlocal-rng.patch`: marks `static pcg32_random_t UA_rng` as thread-local (`__declspec(thread)` on MSVC, `__thread` on GCC/Clang) so concurrent OPC UA client/browse threads do not race on the non-cryptographic PCG32 state.

The upstream submodule remains unchanged. The patch and full MPL-2.0 license text are included alongside this notice in `licenses/open62541`.
