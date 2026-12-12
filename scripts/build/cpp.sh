#!/bin/bash
# Build and install C/C++ SDK libraries through the top-level CMake graph.
# This is the monorepo/superbuild replacement for the old per-module
# configure -> build -> install loop.

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_TYPE="Release"
CLEAN=0
DRY_RUN=0
NO_PARALLEL=0
VULKAN_MODE="on"
SDL_MODE="on"
OPENGL_MODE="on"
BUILD_JOBS="${BUILD_JOBS:-$(nproc)}"
CCACHE_MODE="on"
UNITY_MODE="off"
PCH_MODE="on"
SDK_PROFILE="full"
SHADER_ARTIFACT_TARGETS=""
CMAKE_GENERATOR_NAME="${CMAKE_GENERATOR_NAME:-${TERMIN_CMAKE_GENERATOR:-}}"

for arg in "$@"; do
    case "$arg" in
        --profile=*)   SDK_PROFILE="${arg#--profile=}" ;;
        --shader-artifacts=*) SHADER_ARTIFACT_TARGETS="${arg#--shader-artifacts=}" ;;
        --debug|-d)    BUILD_TYPE="Debug" ;;
        --clean|-c)    CLEAN=1 ;;
        --dry-run)     DRY_RUN=1 ;;
        --no-parallel) NO_PARALLEL=1 ;;
        --ccache)      CCACHE_MODE="on" ;;
        --no-ccache)   CCACHE_MODE="off" ;;
        --ninja)       CMAKE_GENERATOR_NAME="Ninja" ;;
        --unity)       UNITY_MODE="on" ;;
        --no-unity)    UNITY_MODE="off" ;;
        --pch)         PCH_MODE="on" ;;
        --no-pch)      PCH_MODE="off" ;;
        --no-vulkan)   VULKAN_MODE="off" ;;
        --vulkan)      VULKAN_MODE="on" ;;
        --no-sdl)      SDL_MODE="off" ;;
        --sdl)         SDL_MODE="on" ;;
        --no-opengl)   OPENGL_MODE="off" ;;
        --opengl)      OPENGL_MODE="on" ;;
        --help|-h)
            echo "Usage: task build:cpp -- [OPTIONS]"
            echo ""
            echo "Options:"
            echo "  --debug, -d       Debug build"
            echo "  --clean, -c       Clean build directory first"
            echo "  --dry-run         Show product paths without configuring, cleaning or installing"
            echo "  --no-parallel     Disable parallel compilation (equivalent to -j1)"
            echo "  --ccache          Use ccache if available (default)"
            echo "  --no-ccache       Disable ccache compiler launcher"
            echo "  --ninja           Use Ninja generator for a new build dir"
            echo "  --unity           Enable CMake unity build (experimental)"
            echo "  --no-unity        Disable CMake unity build (default)"
            echo "  --pch             Enable precompiled headers for selected C++ targets (default)"
            echo "  --no-pch          Disable precompiled headers"
            echo "  --no-vulkan       Disable Vulkan support"
            echo "  --vulkan          Enable Vulkan support (default)"
            echo "  --no-sdl          Disable SDL2 support"
            echo "  --sdl             Enable SDL2 support (default)"
            echo "  --no-opengl       Disable OpenGL backend; keep Vulkan render/editor targets"
            echo "  --opengl          Enable desktop OpenGL targets (default)"
            echo "  --profile=NAME    SDK graph profile: full (default), graphics, or core"
            echo "  --shader-artifacts=TARGETS    Compile the requested built-in shader backends (semicolon-separated)"
            echo "  --help, -h        Show this help"
            echo ""
            echo "Environment:"
            echo "  SDK_PREFIX        Install prefix (default from sdk-profiles.json)"
            echo "  BUILD_DIR         CMake build directory (default from profile and build type)"
            echo "  BUILD_JOBS        Parallel build jobs (default: nproc)"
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


case "$SDK_PROFILE" in
    full|graphics|core) ;;
    *) echo "Unsupported SDK profile: $SDK_PROFILE (expected full, graphics, or core)"; exit 1 ;;
esac
export TERMIN_SDK_PROFILE="$SDK_PROFILE"

if [[ $NO_PARALLEL -eq 1 ]]; then
    BUILD_JOBS=1
fi

if [[ -z "${SDK_PREFIX:-}" || -z "${BUILD_DIR:-}" ]]; then
    paths_python="${PYTHON_BIN:-${PYTHON_EXECUTABLE:-python3}}"
    defaults="$("$paths_python" -I "$SCRIPT_DIR/scripts/build/stage-paths.py" "$SDK_PROFILE" "$BUILD_TYPE")"
    mapfile -t dirs <<< "$defaults"
    if [[ ${#dirs[@]} != 2 ]]; then
        echo "ERROR: expected SDK and build directories from $SDK_PROFILE" >&2
        exit 1
    fi
    SDK_PREFIX="${SDK_PREFIX:-$SCRIPT_DIR/${dirs[0]}}"
    BUILD_DIR="${BUILD_DIR:-$SCRIPT_DIR/build/${dirs[1]}}"
fi

if [[ $DRY_RUN -eq 1 ]]; then
    echo "SDK profile: $SDK_PROFILE"
    echo "Build dir:   $BUILD_DIR"
    echo "SDK prefix:  $SDK_PREFIX"
    exit 0
fi

case "$VULKAN_MODE" in
    off) TERMIN_ENABLE_VULKAN=OFF ;;
    on)  TERMIN_ENABLE_VULKAN=ON ;;
esac

case "$SDL_MODE" in
    off) TERMIN_ENABLE_SDL=OFF ;;
    on)  TERMIN_ENABLE_SDL=ON ;;
esac

case "$OPENGL_MODE" in
    off) TERMIN_ENABLE_OPENGL=OFF ;;
    on)  TERMIN_ENABLE_OPENGL=ON ;;
esac

if [[ -n "$SHADER_ARTIFACT_TARGETS" ]]; then
    TERMIN_BUILD_BUILTIN_SHADER_ARTIFACTS=ON
    TERMIN_BUILTIN_SHADER_ARTIFACT_TARGETS="$SHADER_ARTIFACT_TARGETS"
elif [[ "$TERMIN_ENABLE_OPENGL" == "ON" ]]; then
    TERMIN_BUILD_BUILTIN_SHADER_ARTIFACTS=ON
    if [[ "$OSTYPE" == msys* || "$OSTYPE" == cygwin* ]]; then
        TERMIN_BUILTIN_SHADER_ARTIFACT_TARGETS="d3d11;opengl330"
    else
        TERMIN_BUILTIN_SHADER_ARTIFACT_TARGETS="opengl330"
    fi
else
    TERMIN_BUILD_BUILTIN_SHADER_ARTIFACTS=OFF
    TERMIN_BUILTIN_SHADER_ARTIFACT_TARGETS=""
fi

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

echo ""
echo "========================================"
echo "  Building Termin C/C++ SDK ($BUILD_TYPE)"
echo "  mode: top-level CMake graph"
echo "========================================"
echo ""
echo "Source dir:  $SCRIPT_DIR"
echo "Build dir:   $BUILD_DIR"
echo "SDK prefix:  $SDK_PREFIX"
echo "Vulkan:      $TERMIN_ENABLE_VULKAN"
echo "SDL2:        $TERMIN_ENABLE_SDL"
echo "OpenGL:      $TERMIN_ENABLE_OPENGL"
echo "Shaders:     ${TERMIN_BUILTIN_SHADER_ARTIFACT_TARGETS:-source-only}"
echo "ccache:      $TERMIN_USE_CCACHE"
echo "Unity build: $TERMIN_ENABLE_UNITY_BUILD"
echo "PCH:         $TERMIN_ENABLE_PCH"
echo "SDK profile: $SDK_PROFILE"
echo "Generator:   ${CMAKE_GENERATOR_NAME:-existing/default}"
echo "Jobs:        $BUILD_JOBS"
echo ""

if [[ $CLEAN -eq 1 ]]; then
    echo "Cleaning $BUILD_DIR..."
    rm -rf "$BUILD_DIR"
fi

PY_EXEC="$(command -v python3 || command -v python || true)"
if [[ -z "$PY_EXEC" ]]; then
    echo "ERROR: python3 not found; cannot run build doctor" >&2
    exit 1
fi
DOCTOR_PROFILE="sdk-cpp"
if [[ "$SDK_PROFILE" == "graphics" ]]; then
    DOCTOR_PROFILE="sdk-cpp-graphics"
fi
PYTHONPATH="$SCRIPT_DIR/core/termin-build-tools${PYTHONPATH:+:$PYTHONPATH}" \
    "$PY_EXEC" -m termin_build.sdk --repo-root "$SCRIPT_DIR" doctor \
    --profile "$DOCTOR_PROFILE" \
    --sdk-prefix "$SDK_PREFIX" \
    --vulkan "$TERMIN_ENABLE_VULKAN" \
    --init-submodules

cmake_args=()
if [[ -n "$CMAKE_GENERATOR_NAME" && ! -f "$BUILD_DIR/CMakeCache.txt" ]]; then
    cmake_args+=(-G "$CMAKE_GENERATOR_NAME")
fi

PYTHON_FOR_CMAKE="${PYTHON_BIN:-${PYTHON_EXECUTABLE:-$(command -v python3 || command -v python)}}"

cmake -S "$SCRIPT_DIR" -B "$BUILD_DIR" "${cmake_args[@]}" \
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
    -DCMAKE_INSTALL_PREFIX="$SDK_PREFIX" \
    -DCMAKE_PREFIX_PATH="$SDK_PREFIX" \
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF \
    -DPython_EXECUTABLE="$PYTHON_FOR_CMAKE" \
    -DTERMIN_USE_CCACHE="$TERMIN_USE_CCACHE" \
    -DTERMIN_ENABLE_UNITY_BUILD="$TERMIN_ENABLE_UNITY_BUILD" \
    -DTERMIN_ENABLE_PCH="$TERMIN_ENABLE_PCH" \
    -DTERMIN_SDK_PROFILE="$SDK_PROFILE" \
    -DTERMIN_BUILD_PYTHON=OFF \
    -DTERMIN_BUILD_TESTS=OFF \
    -DTERMIN_ENABLE_VULKAN="$TERMIN_ENABLE_VULKAN" \
    -DTERMIN_ENABLE_SDL="$TERMIN_ENABLE_SDL" \
    -DTERMIN_ENABLE_OPENGL="$TERMIN_ENABLE_OPENGL" \
    -DTERMIN_BUILD_BUILTIN_SHADER_ARTIFACTS="$TERMIN_BUILD_BUILTIN_SHADER_ARTIFACTS" \
    -DTERMIN_BUILTIN_SHADER_ARTIFACT_TARGETS="$TERMIN_BUILTIN_SHADER_ARTIFACT_TARGETS" \
    -DTERMIN_BUILD_EDITOR_MINIMAL=OFF \
    -DTERMIN_BUILD_LAUNCHER=OFF

cmake --build "$BUILD_DIR" --parallel "$BUILD_JOBS"
cmake --install "$BUILD_DIR"

echo ""
echo "========================================"
echo "  C/C++ SDK installed to $SDK_PREFIX"
echo "========================================"
