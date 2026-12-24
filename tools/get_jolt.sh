#!/usr/bin/env bash
# Fetches Jolt Physics at a fixed release into libs/jolt and builds it as a
# static library for the JOLT build flag. libs/jolt is not part of the
# repository. Run from the repository root; needs git and cmake.
set -euo pipefail

# emsdk_env.sh clears DIR, so it is read before that is set.
if [ "${1:-}" = "web" ] && ! command -v emcmake > /dev/null; then
    source ~/cc_wasm/emsdk/emsdk_env.sh > /dev/null 2>&1
fi

TAG=v5.7.0
COMMIT=cf16769bb0ede9c45d57d06068ff0689e9702f5c
DIR=libs/jolt

if [ ! -d "$DIR/Jolt" ]; then
    git clone --depth 1 --branch "$TAG" https://github.com/jrouwe/JoltPhysics.git "$DIR"
fi
if [ "$(git -C "$DIR" rev-parse HEAD)" != "$COMMIT" ]; then
    echo "ERROR: $DIR is not Jolt $TAG ($COMMIT); remove it and run again"; exit 1
fi

# The switches below fix what build.bat, build_rt.bat and build.sh pass as
# JPH_ defines; change them only together. No AVX, so the program runs on
# every x86-64 machine with SSE 4.2.
OPTS="-DCROSS_PLATFORM_DETERMINISTIC=ON -DINTERPROCEDURAL_OPTIMIZATION=OFF
      -DUSE_AVX=OFF -DUSE_AVX2=OFF -DUSE_AVX512=OFF -DUSE_LZCNT=OFF -DUSE_TZCNT=OFF
      -DUSE_F16C=OFF -DUSE_FMADD=OFF -DENABLE_OBJECT_STREAM=OFF
      -DFLOATING_POINT_EXCEPTIONS_ENABLED=OFF -DENABLE_INSTALL=OFF
      -DGENERATE_DEBUG_SYMBOLS=OFF -DJPH_USE_DX12=OFF -DJPH_USE_VK=OFF -DJPH_USE_CPU_COMPUTE=OFF"

# "web" builds the library for build_wasm.sh with Emscripten.
if [ "${1:-}" = "web" ]; then
    emcmake cmake -S "$DIR/Build" -B "$DIR/out-web" -DCMAKE_BUILD_TYPE=Distribution $OPTS
    cmake --build "$DIR/out-web" --target Jolt --parallel
    ls -la "$DIR/out-web/libJolt.a"
    exit 0
fi

case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*)
        cmake -S "$DIR/Build" -B "$DIR/out" -G "Visual Studio 17 2022" -A x64 $OPTS -DUSE_STATIC_MSVC_RUNTIME_LIBRARY=OFF
        cmake --build "$DIR/out" --config Distribution --target Jolt --parallel 16
        ls -la "$DIR/out/Distribution/Jolt.lib"
        ;;
    *)
        cmake -S "$DIR/Build" -B "$DIR/out" -DCMAKE_BUILD_TYPE=Distribution -DCMAKE_POSITION_INDEPENDENT_CODE=ON $OPTS
        cmake --build "$DIR/out" --target Jolt --parallel
        ls -la "$DIR/out/libJolt.a"
        ;;
esac
