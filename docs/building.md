# Building the standalone SDK

Requires CMake 3.24+, a C++20 compiler, Threads and exactly OpenSSL 3.5.10.
SQLite 3.50.4 and LZ4 1.10.0 are included. The optional dependency helper needs
Python 3.12+, Perl, make and network access on its first run.

## Native Release build

```sh
python3 tools/build_dependencies.py --only openssl --jobs 4
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release \
  -DOPENSSL_ROOT_DIR="$PWD/build-deps/deps-host" -DOPENSSL_USE_STATIC_LIBS=TRUE \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build-release --parallel 4
ctest --test-dir build-release --output-on-failure
python3 tests/check_boundaries.py build-release/compile_commands.json
cmake --install build-release --prefix "$PWD/install"
```

The default static build has 11 CTests. The extended staged restart cases run
separately with `build-release/transfer_test max-compressed` and
`build-release/transfer_test max`, each using 64 MiB original content.
Use `-DBUILD_TESTING=OFF` to build only the library and headers for a device.

For optional media, first build both pinned dependencies with
`python3 tools/build_dependencies.py --jobs 4`, then configure:

```sh
cmake -S . -B build-voice -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_SHARED_LIBS=ON -DPL_ENABLE_VOICE=ON \
  -DCMAKE_PREFIX_PATH="$PWD/build-deps/deps-host" -DOPENSSL_USE_STATIC_LIBS=TRUE
cmake --build build-voice --parallel 4
ctest --test-dir build-voice --output-on-failure
cmake --install build-voice --prefix "$PWD/install-voice"
PYTHONPATH="$PWD/install-voice/share/ProximityLink/python" \
  python3 -P bindings/python/smoke.py "$PWD/install-voice/lib/libproximitylink.so"
```

The shared Opus build has 10 CTests. Adapt the shared-library filename for other
POSIX loaders. See [hosting the SDK](sdk.md) for installed consumer integration.

The dependency helper supports `--root DIRECTORY`, `--jobs N`,
`--only openssl|opus`, and native `--target host`. Its output is isolated from
the system toolchain. A preinstalled exact OpenSSL 3.5.10 is also acceptable;
select its prefix using CMake. Opus builds require 1.6.1 and its installed
`lib/pkgconfig/opus.pc` version metadata.

## Android native library from a Linux host

This produces only the native SDK and installable C headers/CMake package.
It does not build an APK or include platform permissions, JNI or an app.
The helper's Android NDK prebuilt path currently targets a Linux x86-64 host.
For another host, build dependencies with the appropriate native toolchain.

```sh
export ANDROID_NDK_HOME=/absolute/path/to/android-ndk
python3 tools/build_dependencies.py --target arm64-v8a --jobs 4
cmake -S . -B build-android-arm64 \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DPL_ENABLE_VOICE=ON \
  -DCMAKE_PREFIX_PATH="$PWD/build-deps/deps-arm64-v8a" \
  -DOPENSSL_ROOT_DIR="$PWD/build-deps/deps-arm64-v8a" -DOPENSSL_USE_STATIC_LIBS=TRUE
cmake --build build-android-arm64 --parallel 4
cmake --install build-android-arm64 --prefix "$PWD/install-android-arm64"
```

Repeat with `x86_64` and its matching dependency prefix for that ABI. The
minimum native API level is 29; an app's target SDK is separately owned by
its app repository. NDK 29.0.13113456 was used in the source checkout's earlier
cross-builds. No new Android device result follows from this extraction.

## Sanitizers and fuzzing

Configure a separate build with `-DPL_SANITIZERS=ON`; run CTest with
`UBSAN_OPTIONS=halt_on_error=1`. For Clang, add `-DPL_FUZZ=ON`, then run:

```sh
build-sanitized/fuzz_codec -runs=100000 tests/fixtures/fuzz
build-sanitized/fuzz_security -runs=100000 -max_len=65536
```

Use a copied corpus if preserving the checked-in seeds unchanged. The security
target exercises bounded pre-authentication framing/TLS adapter inputs; a
prebuilt OpenSSL dependency is not coverage-instrumented by the SDK build.
Sanitizer builds instrument SDK code and in-tree codecs, not the helper's
prebuilt cryptographic dependency. This does not replace protocol review.
