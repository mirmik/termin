#!/bin/bash
# Run C/C++ test suites through the SDK's top-level CMake graph.
# The default build directory is shared with task build so native product
# libraries and bundled third-party dependencies are reused incrementally.

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SDK_PREFIX="${SDK_PREFIX:-}"
SDK_PROFILE=""
BUILD_TYPE="Release"
BUILD_JOBS="${BUILD_JOBS:-$(nproc)}"
BUILD_DIR="${BUILD_DIR:-}"
FULL=0
PYTHON_MODE="auto"
VULKAN_MODE="on"
OPENGL_MODE="on"
SDL_MODE="on"
WINDOW_TESTS_MODE="off"
CCACHE_MODE="on"
UNITY_MODE="off"
PCH_MODE="on"
CMAKE_GENERATOR_NAME="${CMAKE_GENERATOR_NAME:-${TERMIN_CMAKE_GENERATOR:-}}"

while (( $# > 0 )); do
    arg="$1"; shift
    case "$arg" in
        --profile)
            if (( $# == 0 )); then
                echo "ERROR: --profile requires full, graphics, or core." >&2
                exit 1
            fi
            SDK_PROFILE="$1"; shift
            if [[ -z "$SDK_PROFILE" ]]; then echo "ERROR: --profile cannot be empty." >&2; exit 1; fi ;;
        --profile=*) SDK_PROFILE="${arg#--profile=}"
            if [[ -z "$SDK_PROFILE" ]]; then echo "ERROR: --profile cannot be empty." >&2; exit 1; fi ;;

        --debug|-d)  BUILD_TYPE="Debug" ;;
        --full)      FULL=1; WINDOW_TESTS_MODE="on" ;;
        --python)    PYTHON_MODE="on" ;;
        --no-python) PYTHON_MODE="off" ;;
        --no-vulkan) VULKAN_MODE="off" ;;
        --vulkan)    VULKAN_MODE="on" ;;
        --no-opengl) OPENGL_MODE="off" ;;
        --opengl)    OPENGL_MODE="on" ;;
        --no-sdl)    SDL_MODE="off" ;;
        --sdl)       SDL_MODE="on" ;;
        --ccache)    CCACHE_MODE="on" ;;
        --no-ccache) CCACHE_MODE="off" ;;
        --ninja)     CMAKE_GENERATOR_NAME="Ninja" ;;
        --unity)     UNITY_MODE="on" ;;
        --no-unity)  UNITY_MODE="off" ;;
        --pch)       PCH_MODE="on" ;;
        --no-pch)    PCH_MODE="off" ;;
        --window-tests)    WINDOW_TESTS_MODE="on" ;;
        --no-window-tests) WINDOW_TESTS_MODE="off" ;;
        --help|-h)
            echo "Usage: task test:cpp -- [OPTIONS]"
            echo ""
            echo "By default this runs the working CTest set and does not build"
            echo "tests that create windows/GL contexts. Use --full to include them."
            echo ""
            echo "Options:"
            echo "  --profile PRODUCT Select full, graphics, or core SDK product"
            echo "  --debug, -d       Debug build"
            echo "  --full            Include window/full C++ tests"
            echo "  --python          Enable Python bindings and their CTest tests"
            echo "  --no-python       Disable Python bindings and their CTest tests"
            echo "                    Default preserves the configured graph; a new graph defaults OFF"
            echo "  --no-vulkan       Disable Vulkan support"
            echo "  --vulkan          Enable Vulkan support (default)"
            echo "  --no-opengl       Disable OpenGL support"
            echo "  --opengl          Enable OpenGL support (default)"
            echo "  --no-sdl          Disable SDL2 support"
            echo "  --sdl             Enable SDL2 support (default)"
            echo "  --ccache          Use ccache if available (default)"
            echo "  --no-ccache       Disable ccache compiler launcher"
            echo "  --ninja           Use Ninja generator for a new build dir"
            echo "  --unity           Enable CMake unity build (experimental)"
            echo "  --no-unity        Disable CMake unity build (default)"
            echo "  --pch             Enable precompiled headers for selected C++ targets (default)"
            echo "  --no-pch          Disable precompiled headers"
            echo "  --window-tests    Build and run tests that create windows/GL contexts"
            echo "  --no-window-tests Disable tests that require a windowing system"
            echo "  --help, -h        Show this help"
            echo ""
            echo "Environment:"
            echo "  SDK_PREFIX        SDK prefix for installed dependencies (default: ./sdk)"
            echo "  BUILD_DIR         CMake build directory (default: ./build/<BUILD_TYPE>)"
            echo "  BUILD_JOBS        Parallel build jobs (default: nproc)"
            echo "  CTEST_PARALLEL_LEVEL  Concurrent test processes (default: up to 4)"
            echo "  TERMIN_CMAKE_GENERATOR or CMAKE_GENERATOR_NAME"
            echo "                    CMake generator for a new build dir (default: CMake default)"
            exit 0
            ;;
        *)
            echo "Unknown option: $arg"
            exit 1
            ;;
    esac
done

CONTEXT_BOOTSTRAP='import sys; sys.path.insert(0, sys.argv.pop(1)); from termin_build.sdk_test_context import main; raise SystemExit(main())'
CONTEXT_PYTHON="${TERMIN_TEST_TOOLS_PYTHON:-$(command -v python3 || command -v python || true)}"
if [[ -z "$CONTEXT_PYTHON" ]]; then
    echo "ERROR: Python is required to resolve the SDK test context." >&2
    exit 1
fi
CONTEXT_ARGS=(--repo-root "$SCRIPT_DIR")
if [[ -n "$SDK_PROFILE" ]]; then
    CONTEXT_ARGS+=(--profile "$SDK_PROFILE")
fi
CONTEXT_ARGS+=(--build-type "$BUILD_TYPE")
SDK_PROFILE="$("$CONTEXT_PYTHON" -c "$CONTEXT_BOOTSTRAP" "$SCRIPT_DIR/core/termin-build-tools" "${CONTEXT_ARGS[@]}" --field profile)" || exit 1
SDK_PREFIX="$("$CONTEXT_PYTHON" -c "$CONTEXT_BOOTSTRAP" "$SCRIPT_DIR/core/termin-build-tools" "${CONTEXT_ARGS[@]}" --field sdk-prefix)" || exit 1
BUILD_DIR="$("$CONTEXT_PYTHON" -c "$CONTEXT_BOOTSTRAP" "$SCRIPT_DIR/core/termin-build-tools" "${CONTEXT_ARGS[@]}" --field build-dir)" || exit 1

case "$VULKAN_MODE" in
    off) TERMIN_ENABLE_VULKAN=OFF ;;
    on)  TERMIN_ENABLE_VULKAN=ON ;;
esac

case "$OPENGL_MODE" in
    off) TERMIN_ENABLE_OPENGL=OFF ;;
    on)  TERMIN_ENABLE_OPENGL=ON ;;
esac

case "$SDL_MODE" in
    off) TERMIN_ENABLE_SDL=OFF ;;
    on)  TERMIN_ENABLE_SDL=ON ;;
esac

case "$CCACHE_MODE" in
    off) TERMIN_USE_CCACHE=OFF ;;
    on)  TERMIN_USE_CCACHE=ON ;;
esac

case "$UNITY_MODE" in
    off) TERMIN_ENABLE_UNITY_BUILD=OFF ;;
    on)  TERMIN_ENABLE_UNITY_BUILD=ON ;;
esac

case "$PCH_MODE" in
    off) TERMIN_ENABLE_PCH=OFF ;;
    on)  TERMIN_ENABLE_PCH=ON ;;
esac

case "$WINDOW_TESTS_MODE" in
    off)
        TERMIN_BUILD_WINDOW_TESTS=OFF
        ;;
    on)
        TERMIN_BUILD_WINDOW_TESTS=ON
        ;;
    auto)
        if [[ -n "${DISPLAY:-}" || -n "${WAYLAND_DISPLAY:-}" ]]; then
            TERMIN_BUILD_WINDOW_TESTS=ON
        else
            TERMIN_BUILD_WINDOW_TESTS=OFF
        fi
        ;;
esac

# Windowed SDK consumers also need installed runtime assets such as UI fonts.
export TERMIN_SDK="$SDK_PREFIX"

echo ""
echo "========================================"
echo "  C/C++ tests ($BUILD_TYPE)"
echo "  mode: shared SDK CMake graph"
echo "========================================"
echo ""
echo "Source dir:  $SCRIPT_DIR"
echo "Build dir:   $BUILD_DIR"
echo "SDK prefix:  $SDK_PREFIX"
echo "Vulkan:      $TERMIN_ENABLE_VULKAN"
echo "OpenGL:      $TERMIN_ENABLE_OPENGL"
echo "SDL2:        $TERMIN_ENABLE_SDL"
echo "Window tests:$TERMIN_BUILD_WINDOW_TESTS ($WINDOW_TESTS_MODE)"
echo "Full set:    $FULL"
echo "ccache:      $TERMIN_USE_CCACHE"
echo "Unity build: $TERMIN_ENABLE_UNITY_BUILD"
echo "PCH:         $TERMIN_ENABLE_PCH"
echo "Generator:   ${CMAKE_GENERATOR_NAME:-existing/default}"
echo "Jobs:        $BUILD_JOBS"
echo ""

PYTHON_CAPABILITY_BOOTSTRAP='import sys; from pathlib import Path; sys.path.insert(0, sys.argv.pop(1)); from termin_build.sdk_test_context import load_configured_test_python_bindings; print("ON" if load_configured_test_python_bindings(Path(sys.argv[1])) else "OFF")'
TERMIN_BUILD_PYTHON=OFF
case "$PYTHON_MODE" in
    on) TERMIN_BUILD_PYTHON=ON ;;
    off) TERMIN_BUILD_PYTHON=OFF ;;
    auto)
        if [[ -f "$BUILD_DIR/CMakeCache.txt" ]]; then
            TERMIN_BUILD_PYTHON="$("$CONTEXT_PYTHON" -c "$PYTHON_CAPABILITY_BOOTSTRAP" "$SCRIPT_DIR/core/termin-build-tools" "$BUILD_DIR")" || exit 1
        fi ;;
esac
PYTHON_BUILD_ENV="${TERMIN_PYTHON_BUILD_ENV:-$SCRIPT_DIR/build/python-runtime/build-env}"
PINNED_PYTHON="$PYTHON_BUILD_ENV/bin/python"
PY_EXEC="${PYTHON_BIN:-${PYTHON_EXECUTABLE:-}}"
if [[ -z "$PY_EXEC" ]]; then
    if [[ -x "$PINNED_PYTHON" ]]; then
        PY_EXEC="$PINNED_PYTHON"
    elif [[ "$TERMIN_BUILD_PYTHON" == "ON" ]]; then
        echo "ERROR: pinned Python build frontend is missing: $PINNED_PYTHON. Run task build first." >&2
        exit 1
    else
        PY_EXEC="$CONTEXT_PYTHON"
    fi
fi
if command -v "$PY_EXEC" >/dev/null 2>&1; then
    PY_EXEC="$(command -v "$PY_EXEC")"
fi
if [[ ! -x "$PY_EXEC" ]]; then
    echo "ERROR: Python build interpreter is missing or not executable: $PY_EXEC" >&2
    exit 1
fi
echo "Python bindings: $TERMIN_BUILD_PYTHON ($PYTHON_MODE)"
export PYTHONPATH="$SCRIPT_DIR/core/termin-build-tools${PYTHONPATH:+:$PYTHONPATH}"
REPOSITORY_CONTROL=(
    "$PY_EXEC"
    -m termin_build.repository_control
    --repo-root "$SCRIPT_DIR"
)
if ! "$PY_EXEC" -m termin_build.sdk --repo-root "$SCRIPT_DIR" doctor \
    --profile cpp-tests \
    --vulkan "$TERMIN_ENABLE_VULKAN" \
    --init-submodules; then
    echo "ERROR: Termin build doctor failed" >&2
    exit 1
fi

cmake_args=()
case "$PYTHON_MODE" in
    on) cmake_args+=(-DTERMIN_BUILD_PYTHON=ON) ;;
    off) cmake_args+=(-DTERMIN_BUILD_PYTHON=OFF) ;;
esac
if [[ -n "$CMAKE_GENERATOR_NAME" && ! -f "$BUILD_DIR/CMakeCache.txt" ]]; then
    cmake_args+=(-G "$CMAKE_GENERATOR_NAME")
fi

FILE_API_QUERY_DIR="$BUILD_DIR/.cmake/api/v1/query"
mkdir -p "$FILE_API_QUERY_DIR"
touch "$FILE_API_QUERY_DIR/codemodel-v2"

TEST_SHADER_ARTIFACTS=OFF
TEST_SHADER_ARTIFACT_TARGETS=""
if [[ "$SDK_PROFILE" != "core" && "$TERMIN_ENABLE_VULKAN" == "ON" ]]; then
    TEST_SHADER_ARTIFACTS=ON
    TEST_SHADER_ARTIFACT_TARGETS="vulkan"
fi
if [[ "$SDK_PROFILE" != "core" && "$TERMIN_ENABLE_OPENGL" == "ON" ]]; then
    TEST_SHADER_ARTIFACTS=ON
    # Keep the SDK's modern GL artifacts in a shared build tree. Dropping
    # a target deletes its outputs. A test-only tree still needs just GL 3.3.
    if [[ -f "$BUILD_DIR/CMakeCache.txt" ]] &&
            grep -Eq '^TERMIN_BUILTIN_SHADER_ARTIFACT_TARGETS:STRING=([^;]+;)*opengl(;|$)' "$BUILD_DIR/CMakeCache.txt"; then
        TEST_SHADER_ARTIFACT_TARGETS="${TEST_SHADER_ARTIFACT_TARGETS:+${TEST_SHADER_ARTIFACT_TARGETS};}opengl"
    fi
    TEST_SHADER_ARTIFACT_TARGETS="${TEST_SHADER_ARTIFACT_TARGETS:+${TEST_SHADER_ARTIFACT_TARGETS};}opengl330"
fi

# Prefer the SDK's pinned compiler over a different slangc on PATH. An
# explicit override wins, and standalone builds can still use system Slang.
if [[ "$TEST_SHADER_ARTIFACTS" == "ON" && -z "${TERMIN_SLANGC:-}" ]]; then
    slang_version="$("$PY_EXEC" -c 'import json, sys; print(json.load(open(sys.argv[1]))["version"])' \
        "$SCRIPT_DIR/build-system/slang-toolchain-lock.json")" || exit 1
    if [[ -d "$SCRIPT_DIR/build/toolchains/slang-$slang_version" ]] ||
            { ! command -v slangc >/dev/null && [[ -z "${VULKAN_SDK:-}" || ! -x "$VULKAN_SDK/Bin/slangc" ]]; }; then
        TERMIN_SLANGC="$("$PY_EXEC" "$SCRIPT_DIR/scripts/install_slang_toolchain.py" \
            --install-root "$SCRIPT_DIR/build/toolchains" --require-installed --no-configure --print-path)" || exit 1
        export TERMIN_SLANGC
        echo "Slang:       $TERMIN_SLANGC"
    fi
fi

if ! cmake -S "$SCRIPT_DIR" -B "$BUILD_DIR" "${cmake_args[@]}" \
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
    -DCMAKE_PREFIX_PATH="$SDK_PREFIX" \
    -DCMAKE_INSTALL_PREFIX="$SDK_PREFIX" \
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF \
    -DPython_EXECUTABLE="$PY_EXEC" \
    -DTERMIN_USE_CCACHE="$TERMIN_USE_CCACHE" \
    -DTERMIN_ENABLE_UNITY_BUILD="$TERMIN_ENABLE_UNITY_BUILD" \
    -DTERMIN_ENABLE_PCH="$TERMIN_ENABLE_PCH" \
    -DTERMIN_SDK_PROFILE="$SDK_PROFILE" \
    -DTERMIN_BUILD_TESTS=ON \
    -DTERMIN_BUILD_TGFX2_TESTS=ON \
    -DTERMIN_BUILD_WINDOW_TESTS="$TERMIN_BUILD_WINDOW_TESTS" \
    -DTERMIN_ENABLE_VULKAN="$TERMIN_ENABLE_VULKAN" \
    -DTERMIN_ENABLE_OPENGL="$TERMIN_ENABLE_OPENGL" \
    -DTERMIN_BUILD_BUILTIN_SHADER_ARTIFACTS="$TEST_SHADER_ARTIFACTS" \
    -DTERMIN_BUILTIN_SHADER_ARTIFACT_TARGETS="$TEST_SHADER_ARTIFACT_TARGETS" \
    -DTERMIN_ENABLE_SDL="$TERMIN_ENABLE_SDL"; then
    echo "ERROR: CMake configure failed" >&2
    exit 1
fi

CONFIGURED_PROFILE="$("$PY_EXEC" -c 'import sys; from pathlib import Path; from termin_build.sdk_test_context import load_configured_test_sdk_profile; print(load_configured_test_sdk_profile(Path(sys.argv[1])))' "$BUILD_DIR")" || exit 1
if [[ "$CONFIGURED_PROFILE" != "$SDK_PROFILE" ]]; then
    echo "ERROR: configured SDK profile differs from requested test context." >&2
    exit 1
fi
TERMIN_BUILD_PYTHON="$("$CONTEXT_PYTHON" -c "$PYTHON_CAPABILITY_BOOTSTRAP" "$SCRIPT_DIR/core/termin-build-tools" "$BUILD_DIR")" || exit 1
if [[ "$PYTHON_MODE" == "on" && "$TERMIN_BUILD_PYTHON" != "ON" ]] \
    || [[ "$PYTHON_MODE" == "off" && "$TERMIN_BUILD_PYTHON" != "OFF" ]]; then
    echo "ERROR: configured Python bindings conflict with the requested --python/--no-python mode." >&2
    exit 1
fi
REPOSITORY_PROFILE="pr"
REPOSITORY_CAPABILITIES=(--capability host)
if [[ "$TERMIN_BUILD_PYTHON" == "ON" ]]; then
    REPOSITORY_CAPABILITIES+=(--capability python-bindings)
fi
if [[ "$FULL" -eq 1 ]]; then
    REPOSITORY_PROFILE="linux-full"
fi
if [[ "$TERMIN_BUILD_WINDOW_TESTS" == "ON" ]]; then
    REPOSITORY_CAPABILITIES+=(--capability window)
fi
if [[ "$TERMIN_ENABLE_VULKAN" == "ON" ]]; then
    REPOSITORY_CAPABILITIES+=(--capability vulkan)
fi
if [[ "$TERMIN_ENABLE_OPENGL" == "ON" ]]; then
    REPOSITORY_CAPABILITIES+=(--capability opengl)
fi
if [[ -f "$BUILD_DIR/CMakeCache.txt" ]] \
    && grep -q '^TERMIN_TGFX2_GLFW_AVAILABLE:INTERNAL=TRUE$' "$BUILD_DIR/CMakeCache.txt"; then
    REPOSITORY_CAPABILITIES+=(--capability glfw)
fi
if ! "${REPOSITORY_CONTROL[@]}" check-ctest \
    --build-dir "$BUILD_DIR" \
    --profile "$REPOSITORY_PROFILE" --sdk-profile "$SDK_PROFILE" \
    "${REPOSITORY_CAPABILITIES[@]}"; then
    echo "ERROR: CTest inventory validation failed" >&2
    exit 1
fi
CTEST_PLAN_COMMAND=(
    "${REPOSITORY_CONTROL[@]}"
    ctest-plan
    --build-dir "$BUILD_DIR"
    --profile "$REPOSITORY_PROFILE"
    --sdk-profile "$SDK_PROFILE"
    --platform linux
    "${REPOSITORY_CAPABILITIES[@]}"
)
CTEST_SELECTION_JSON="$BUILD_DIR/ctest-selection.json"
if ! "${CTEST_PLAN_COMMAND[@]}" --json > "$CTEST_SELECTION_JSON"; then
    echo "ERROR: CTest planner selection failed" >&2
    exit 1
fi
CTEST_REGEX="$("${CTEST_PLAN_COMMAND[@]}" --regex)"
if [[ "$CTEST_REGEX" == "^()$" ]]; then
    echo "ERROR: CTest planner selected no tests" >&2
    exit 1
fi

if ! CTEST_BUILD_AGGREGATE="$("${CTEST_PLAN_COMMAND[@]}" --build-aggregate)"; then
    echo "ERROR: CTest build aggregate resolution failed" >&2
    exit 1
fi
if [[ -z "$CTEST_BUILD_AGGREGATE" ]]; then
    echo "ERROR: CTest planner resolved no CMake build aggregate" >&2
    exit 1
fi
echo "Building selected CTest graph: $CTEST_BUILD_AGGREGATE"
if ! cmake --build "$BUILD_DIR" \
    --target "$CTEST_BUILD_AGGREGATE" \
    --parallel "$BUILD_JOBS"; then
    echo "ERROR: C++ test build failed" >&2
    exit 1
fi

# The compiler fingerprints LD_LIBRARY_PATH. Only the test executables
# need this extra search path, so build with the same environment as the SDK.
export LD_LIBRARY_PATH="${BUILD_DIR}/bin:${SDK_PREFIX}/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
CTEST_JUNIT="$BUILD_DIR/ctest-results.xml"
# Keep test-owned temporary files and shader artifacts inside the build tree.
# This makes CTest independent of user-profile ACLs and prevents automatic
# tests from reading or writing the developer's persistent shader cache.
CTEST_RUNTIME_ROOT="$BUILD_DIR/ctest-runtime"
CTEST_TEMP_ROOT="$CTEST_RUNTIME_ROOT/temp"
CTEST_SHADER_CACHE_ROOT="$CTEST_RUNTIME_ROOT/shader-cache"
mkdir -p "$CTEST_TEMP_ROOT" "$CTEST_SHADER_CACHE_ROOT"
export TMPDIR="$CTEST_TEMP_ROOT"
export TEMP="$CTEST_TEMP_ROOT"
export TMP="$CTEST_TEMP_ROOT"
export TERMIN_SDK_SHADER_CACHE_ROOT="$CTEST_SHADER_CACHE_ROOT"
export TERMIN_SHADER_ARTIFACT_ROOT="$BUILD_DIR/share/termin"
# CTest does not reliably replace an existing JUnit document. A stale failure
# must never be reported as the result of a later successful run.
rm -f -- "$CTEST_JUNIT"
CTEST_EXIT=0
# Most tests are small independent executables. Limit concurrency because
# render tests can each use a pool of software rasterizer threads.
if [[ -z "${CTEST_PARALLEL_LEVEL:-}" ]]; then
    test_jobs="$(nproc)"
    if ((test_jobs > 4)); then test_jobs=4; fi
    export CTEST_PARALLEL_LEVEL="$test_jobs"
fi
echo "CTest parallelism: $CTEST_PARALLEL_LEVEL"
ctest --test-dir "$BUILD_DIR" -R "$CTEST_REGEX" --output-on-failure \
    --output-junit "$CTEST_JUNIT" || CTEST_EXIT=$?
if ! "${REPOSITORY_CONTROL[@]}" report-ctest \
    --selection "$CTEST_SELECTION_JSON" \
    --junit "$CTEST_JUNIT" \
    --output "$BUILD_DIR/ctest-execution-manifest.json"; then
    echo "ERROR: CTest execution manifest contains failed or unreported tests" >&2
    exit 1
fi
if [[ "$CTEST_EXIT" -ne 0 ]]; then
    echo "ERROR: C++ tests failed" >&2
    exit 1
fi

echo ""
echo "========================================"
echo "  C/C++ tests finished"
echo "========================================"
