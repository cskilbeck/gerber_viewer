#!/usr/bin/env bash
#
# Builds (and optionally tests or runs) Gerber Viewer on macOS.
#
# Examples:
#   ./build.sh
#       Builds Release (auto-selects Homebrew LLVM if installed, else Apple Clang).
#   ./build.sh -c Debug -r
#       Builds Debug and launches gerber_viewer.
#   ./build.sh -c Release -t apple --test
#       Builds Release with Apple Clang and runs CTest.
#   ./build.sh -c Release -t llvm --test --run
#       Builds Release with Homebrew LLVM, runs CTest, and launches the app.
#   ./build.sh -c Debug --asan --test
#       Builds Debug with AddressSanitizer and runs CTest.

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

CONFIG="Release"
TOOLCHAIN="auto"
TARGETS=()
RUN_TESTS=0
RUN_APP=0
CLEAN=0
ENABLE_ASAN=0
ENABLE_TSAN=0
RUN_ARGS=()

usage() {
    cat <<'EOF'
Usage: ./build.sh [options] [-- <run-args...>]

Options:
  -c, --config <cfg>      Build configuration: Debug, Release, RelWithDebInfo (default: Release)
  -t, --toolchain <tc>    Toolchain: auto, apple, llvm (default: auto)
      --target <name>     CMake target to build (repeatable; default: gerber_viewer)
      --test              Also build gerber_lib_tests and run CTest
  -r, --run               Launch gerber_viewer after building
      --asan              Configure with -DENABLE_ASAN=ON
      --tsan              Configure with -DENABLE_TSAN=ON
      --clean             Remove the build directory before configuring
  -h, --help              Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        -c|--config)
            [[ $# -ge 2 ]] || { echo "Error: $1 requires a value" >&2; exit 1; }
            CONFIG="$2"
            shift 2
            ;;
        -t|--toolchain)
            [[ $# -ge 2 ]] || { echo "Error: $1 requires a value" >&2; exit 1; }
            TOOLCHAIN="$2"
            shift 2
            ;;
        --target)
            [[ $# -ge 2 ]] || { echo "Error: $1 requires a value" >&2; exit 1; }
            TARGETS+=("$2")
            shift 2
            ;;
        --test)
            RUN_TESTS=1
            shift
            ;;
        -r|--run)
            RUN_APP=1
            shift
            ;;
        --asan)
            ENABLE_ASAN=1
            shift
            ;;
        --tsan)
            ENABLE_TSAN=1
            shift
            ;;
        --clean)
            CLEAN=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        --)
            shift
            RUN_ARGS=("$@")
            break
            ;;
        *)
            echo "Error: Unknown option '$1'" >&2
            usage >&2
            exit 1
            ;;
    esac
done

case "$CONFIG" in
    Debug|Release|RelWithDebInfo) ;;
    *)
        echo "Error: Invalid config '$CONFIG' (expected Debug, Release, or RelWithDebInfo)" >&2
        exit 1
        ;;
esac

case "$TOOLCHAIN" in
    auto|apple|llvm) ;;
    *)
        echo "Error: Invalid toolchain '$TOOLCHAIN' (expected auto, apple, or llvm)" >&2
        exit 1
        ;;
esac

if [[ ${#TARGETS[@]} -eq 0 ]]; then
    TARGETS=("gerber_viewer")
fi

if [[ $RUN_TESTS -eq 1 ]]; then
    for test_target in gerber_lib_tests i18n_tests; do
        has_test=0
        for t in "${TARGETS[@]}"; do
            if [[ "$t" == "$test_target" ]]; then
                has_test=1
                break
            fi
        done
        if [[ $has_test -eq 0 ]]; then
            TARGETS+=("$test_target")
        fi
    done
fi

# Locate Homebrew LLVM if available
find_homebrew_llvm() {
    local prefix=""
    if command -v brew >/dev/null 2>&1; then
        prefix="$(brew --prefix llvm 2>/dev/null || true)"
    fi
    for candidate in "$prefix" "/opt/homebrew/opt/llvm" "/usr/local/opt/llvm"; do
        if [[ -n "$candidate" && -x "$candidate/bin/clang++" ]]; then
            echo "$candidate/bin"
            return 0
        fi
    done
    return 1
}

CC_COMPILER=""
CXX_COMPILER=""

if [[ "$TOOLCHAIN" == "auto" ]]; then
    if LLVM_BIN="$(find_homebrew_llvm)"; then
        TOOLCHAIN="llvm"
        CC_COMPILER="$LLVM_BIN/clang"
        CXX_COMPILER="$LLVM_BIN/clang++"
    else
        TOOLCHAIN="apple"
        CC_COMPILER="/usr/bin/clang"
        CXX_COMPILER="/usr/bin/clang++"
    fi
elif [[ "$TOOLCHAIN" == "llvm" ]]; then
    if ! LLVM_BIN="$(find_homebrew_llvm)"; then
        echo "Error: Could not locate Homebrew LLVM (install with 'brew install llvm' or use '-t apple')." >&2
        exit 1
    fi
    CC_COMPILER="$LLVM_BIN/clang"
    CXX_COMPILER="$LLVM_BIN/clang++"
else
    CC_COMPILER="/usr/bin/clang"
    CXX_COMPILER="/usr/bin/clang++"
fi

CONFIG_LOWER="$(printf '%s' "$CONFIG" | tr '[:upper:]' '[:lower:]')"
SUFFIX=""
if [[ $ENABLE_ASAN -eq 1 ]]; then
    SUFFIX="${SUFFIX}-asan"
fi
if [[ $ENABLE_TSAN -eq 1 ]]; then
    SUFFIX="${SUFFIX}-tsan"
fi

BUILD_DIR_NAME="cmake-build-${CONFIG_LOWER}-${TOOLCHAIN}${SUFFIX}"
BUILD_DIR="${ROOT_DIR}/${BUILD_DIR_NAME}"

if [[ $CLEAN -eq 1 && -d "$BUILD_DIR" ]]; then
    echo "Cleaning ${BUILD_DIR_NAME}..."
    rm -rf "$BUILD_DIR"
fi

# Prefer Ninja when available, otherwise fall back to Unix Makefiles
GENERATOR="Unix Makefiles"
if command -v ninja >/dev/null 2>&1; then
    GENERATOR="Ninja"
fi

if [[ ! -f "${BUILD_DIR}/CMakeCache.txt" ]]; then
    echo "Configuring ${BUILD_DIR_NAME} (${TOOLCHAIN}, ${GENERATOR})..."
    CMAKE_ARGS=(
        -S "$ROOT_DIR"
        -B "$BUILD_DIR"
        -G "$GENERATOR"
        "-DCMAKE_BUILD_TYPE=${CONFIG}"
        "-DCMAKE_C_COMPILER=${CC_COMPILER}"
        "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}"
        "-DCMAKE_OBJC_COMPILER=${CC_COMPILER}"
        "-DCMAKE_OBJCXX_COMPILER=${CXX_COMPILER}"
    )
    if [[ $ENABLE_ASAN -eq 1 ]]; then
        CMAKE_ARGS+=("-DENABLE_ASAN=ON")
    fi
    if [[ $ENABLE_TSAN -eq 1 ]]; then
        CMAKE_ARGS+=("-DENABLE_TSAN=ON")
    fi
    cmake "${CMAKE_ARGS[@]}"
fi

echo "Building ${TARGETS[*]} in ${BUILD_DIR_NAME}..."
cmake --build "$BUILD_DIR" --parallel --target "${TARGETS[@]}"

if [[ $RUN_TESTS -eq 1 ]]; then
    echo "Running CTest in ${BUILD_DIR_NAME}..."
    ctest --test-dir "$BUILD_DIR" --output-on-failure
fi

# Release / RelWithDebInfo build a .app bundle on macOS; Debug builds a plain binary
BUNDLE_PATH="${BUILD_DIR}/gerber_viewer/gerber_viewer.app"
if [[ -d "$BUNDLE_PATH" ]]; then
    EXE_PATH="${BUNDLE_PATH}/Contents/MacOS/gerber_viewer"
    echo "Built: ${BUNDLE_PATH}"
else
    EXE_PATH="${BUILD_DIR}/gerber_viewer/gerber_viewer"
    echo "Built: ${EXE_PATH}"
fi

if [[ $RUN_APP -eq 1 ]]; then
    echo "Launching ${EXE_PATH}..."
    if [[ ${#RUN_ARGS[@]} -gt 0 ]]; then
        "$EXE_PATH" "${RUN_ARGS[@]}"
    else
        "$EXE_PATH"
    fi
fi
