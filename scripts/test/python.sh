#!/bin/bash
# Run Python test suites across projects.
#
# Uses the isolated bundled SDK Python plus a checkout-local source overlay.
#
# Flags:
#   --full       Include pytest tests marked full
#   --jobs N     Run up to N manifest-selected pytest suites concurrently
#   test paths   Run selected pytest targets in isolated manifest-owned suites;
#                selected runs skip the repo-wide Python lint suite.
#   --help, -h   Show this help

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PYTEST_TARGETS=()
FULL=0
SDK_PROFILE=""
PYTEST_JOBS="${TERMIN_PYTEST_JOBS:-}"
if [[ -z "$PYTEST_JOBS" ]]; then
    PYTEST_JOBS="$(nproc)"
    # Leave room for compiler, renderer and CLI processes spawned by each suite.
    if (( PYTEST_JOBS > 8 )); then
        PYTEST_JOBS=$((PYTEST_JOBS / 2))
        if (( PYTEST_JOBS > 12 )); then PYTEST_JOBS=12; fi
    elif (( PYTEST_JOBS > 4 )); then
        PYTEST_JOBS=4
    fi
fi

while (( $# > 0 )); do
    arg="$1"
    shift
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
        --full)
            FULL=1
            ;;
        --jobs)
            if (( $# == 0 )); then
                echo "ERROR: --jobs requires a positive integer." >&2
                exit 1
            fi
            PYTEST_JOBS="$1"
            shift
            ;;
        --jobs=*)
            PYTEST_JOBS="${arg#--jobs=}"
            ;;
        --no-venv)
            echo "--no-venv is no longer supported; run task test:python:setup first." >&2
            exit 1
            ;;
        --help|-h)
            echo "Usage: task test:python -- [pytest-target ...]"
            echo ""
            echo "  (no flags)  Use SDK Python + checkout overlay and run working tests"
            echo "  --profile PRODUCT Select full, graphics, or core SDK product"
            echo "  --full      Include pytest tests marked full"
            echo "  --jobs N    Run up to N manifest-selected pytest suites concurrently"
            echo "  pytest-target"
            echo "              Run selected pytest target(s), e.g. editor/termin-app/tests/test_game_mode_model.py"
            echo "              Targets from different manifest suites run in isolated processes."
            echo "              Selected runs skip the repo-wide Python lint suite."
            exit 0
            ;;
        --*) echo "Unknown option: $arg" >&2; exit 1 ;;
        *) PYTEST_TARGETS+=("$arg") ;;
    esac
done

if [[ ! "$PYTEST_JOBS" =~ ^[1-9][0-9]*$ ]]; then
    echo "ERROR: --jobs must be a positive integer, got: $PYTEST_JOBS" >&2
    exit 1
fi

# --- SDK product context ---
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
CONTEXT_ARGS+=(--installed)
SDK_PROFILE="$("$CONTEXT_PYTHON" -c "$CONTEXT_BOOTSTRAP" "$SCRIPT_DIR/core/termin-build-tools" "${CONTEXT_ARGS[@]}" --field profile)" || exit 1
SDK_PREFIX="$("$CONTEXT_PYTHON" -c "$CONTEXT_BOOTSTRAP" "$SCRIPT_DIR/core/termin-build-tools" "${CONTEXT_ARGS[@]}" --field sdk-prefix)" || exit 1
export TERMIN_SDK="$SDK_PREFIX"
DEFAULT_ENV_ROOT="$("$CONTEXT_PYTHON" -c "$CONTEXT_BOOTSTRAP" "$SCRIPT_DIR/core/termin-build-tools" "${CONTEXT_ARGS[@]}" --field environment-root)" || exit 1

echo "TERMIN_SDK: $TERMIN_SDK"

PYTHON_BIN="${PYTHON_BIN:-$TERMIN_SDK/bin/termin_python}"
OVERLAY_MANIFEST="${TERMIN_PYTHON_OVERLAY:-$DEFAULT_ENV_ROOT/overlay.json}"
export TERMIN_PYTHON_OVERLAY="$OVERLAY_MANIFEST"
BUILD_TOOLS_ROOT="$SCRIPT_DIR/core/termin-build-tools"
TOOLS_REQUIREMENTS="$SCRIPT_DIR/build-system/python-test-requirements.txt"
if [[ ! -x "$PYTHON_BIN" ]]; then
    echo "ERROR: SDK Python launcher is missing: $PYTHON_BIN" >&2
    echo "Run task build first." >&2
    exit 1
fi
if [[ ! -f "$OVERLAY_MANIFEST" ]]; then
    echo "ERROR: Python test overlay is missing: $OVERLAY_MANIFEST" >&2
    echo "Run task test:python:setup first." >&2
    exit 1
fi
ENVIRONMENT_BOOTSTRAP='import sys; sys.path.insert(0, sys.argv.pop(1)); from termin_build.python_test_environment import main; raise SystemExit(main())'
"$PYTHON_BIN" -c "$ENVIRONMENT_BOOTSTRAP" "$BUILD_TOOLS_ROOT" \
    validate \
    --environment-root "$(dirname "$OVERLAY_MANIFEST")" \
    --requirements "$TOOLS_REQUIREMENTS" || exit 1
PYTHON_COMMAND=("$PYTHON_BIN" --termin-overlay "$OVERLAY_MANIFEST")
echo "Python: $PYTHON_BIN"
echo "Overlay: $OVERLAY_MANIFEST"

# --- LD_LIBRARY_PATH ---
SDK_PREFIX="${SDK_PREFIX:-$TERMIN_SDK}"
export LD_LIBRARY_PATH="${SDK_PREFIX}/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

# Python tests exercise the compiler installed in the same verified SDK as the
# bundled Python runtime.  TERMIN_SHADERC remains an explicit override.
if [[ "$SDK_PROFILE" != "core" ]]; then
    if [[ -z "${TERMIN_SHADERC:-}" ]]; then
        ARTIFACT_RESOLUTION_BOOTSTRAP='import sys; sys.path.insert(0, sys.argv.pop(1)); from termin_build.artifact_resolution import main; raise SystemExit(main())'
        if ! TERMIN_SHADERC="$(
            "$PYTHON_BIN" -c "$ARTIFACT_RESOLUTION_BOOTSTRAP" "$BUILD_TOOLS_ROOT" \
                sdk-shader-compiler \
                --sdk-root "$SDK_PREFIX" \
                --platform linux
        )"; then
            echo "ERROR: failed to resolve termin_shaderc from the active SDK." >&2
            exit 1
        fi
    fi
    if [[ ! -x "$TERMIN_SHADERC" ]]; then
        echo "ERROR: TERMIN_SHADERC is not executable: $TERMIN_SHADERC" >&2
        exit 1
    fi
    TERMIN_SHADERC="$(cd "$(dirname "$TERMIN_SHADERC")" && pwd)/$(basename "$TERMIN_SHADERC")"
    export TERMIN_SHADERC
    echo "TERMIN_SHADERC: $TERMIN_SHADERC"
fi

# The launcher deliberately ignores ambient Python configuration.
unset PYTHONHOME PYTHONPATH PYTHONUSERBASE

# --- Run tests ---
echo ""
echo "========================================"
if [[ "$FULL" -eq 1 ]]; then
    echo "  Python tests (full)"
else
    echo "  Python tests (working set)"
fi
echo "========================================"

cd "$SCRIPT_DIR"

failures=()
PYTEST_MARK_ARGS=()
if [[ "$FULL" -eq 0 ]]; then
    PYTEST_MARK_ARGS=(-m "not full")
fi

run_suite() {
    local name="$1"
    shift

    echo ""
    echo "----------------------------------------"
    echo "  $name"
    echo "----------------------------------------"

    if ! "$@"; then
        failures+=("$name")
    fi
}

if (( ${#PYTEST_TARGETS[@]} > 0 )); then
    SELECTED_MARK_ARGS=()
    if [[ "$FULL" -eq 0 ]]; then
        SELECTED_MARK_ARGS=(--mark-expression "not full")
    fi
    run_suite "selected python" \
        "${PYTHON_COMMAND[@]}" -m termin_build.repository_control \
        --repo-root "$SCRIPT_DIR" run-selected-pytest --sdk-profile "$SDK_PROFILE" \
        --python "$PYTHON_BIN" \
        --python-arg=--termin-overlay --python-arg="$OVERLAY_MANIFEST" \
        --pytest-jobs "$PYTEST_JOBS" "${SELECTED_MARK_ARGS[@]}" -- "${PYTEST_TARGETS[@]}"
else
    TEST_PROFILE="pr"
    if [[ "$FULL" -eq 1 ]]; then
        TEST_PROFILE="linux-full"
    fi

    PLANNER_PLAN_ARGS=()
    if [[ -n "${TERMIN_TEST_EXECUTION_MANIFEST:-}" ]]; then
        PLANNER_PLAN_ARGS+=(--report-output "${TERMIN_TEST_EXECUTION_MANIFEST}")
    fi
    TEST_CAPABILITY_ARGS=()
    TEST_CAPABILITIES="${TERMIN_TEST_CAPABILITIES:-host,window}"
    IFS=',; ' read -r -a TEST_CAPABILITY_VALUES <<< "$TEST_CAPABILITIES"
    for capability in "${TEST_CAPABILITY_VALUES[@]}"; do
        if [[ -n "$capability" ]]; then
            TEST_CAPABILITY_ARGS+=(--capability "$capability")
        fi
    done
    if ! "${PYTHON_COMMAND[@]}" -m termin_build.repository_control \
        --repo-root "$SCRIPT_DIR" run "$TEST_PROFILE" --sdk-profile "$SDK_PROFILE" \
        --platform linux --executor pytest --python "$PYTHON_BIN" \
        --pytest-jobs "$PYTEST_JOBS" \
        "${TEST_CAPABILITY_ARGS[@]}" \
        --python-arg=--termin-overlay --python-arg="$OVERLAY_MANIFEST" \
        "${PLANNER_PLAN_ARGS[@]}"; then
        failures+=("manifest Python suites")
    fi

    run_suite "free-threaded SDK import graph" \
        "${PYTHON_COMMAND[@]}" -m termin_build.sdk \
            --repo-root "$SCRIPT_DIR" verify-python-import-graph \
            --sdk-prefix "$TERMIN_SDK"

    if [[ "$SDK_PROFILE" == "full" ]]; then
        run_suite "termin-modules import smoke" \
            "${PYTHON_COMMAND[@]}" -c "import termin_modules; env = termin_modules.ModuleEnvironment(); runtime = termin_modules.ModuleRuntime(); runtime.set_environment(env); runtime.register_cpp_backend(termin_modules.CppModuleBackend()); runtime.register_python_backend(termin_modules.PythonModuleBackend())"
    fi
    run_suite "Python lint" \
        "${PYTHON_COMMAND[@]}" -m ruff check "$SCRIPT_DIR"
fi

if (( ${#failures[@]} > 0 )); then
    echo ""
    echo "========================================"
    echo "  Python test failures"
    echo "========================================"
    printf '  - %s\n' "${failures[@]}"
    exit 1
fi

echo ""
echo "========================================"
echo "  Python tests finished"
echo "========================================"
