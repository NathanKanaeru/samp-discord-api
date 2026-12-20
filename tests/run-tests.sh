#!/usr/bin/env bash
# Host-side tests: compile and run the header-only unit tests plus the
# mock gateway self-test. No plugin build, no bot token, no network.
#
# The plugin itself is a 32-bit .so and cannot execute on the 64-bit
# dev VM, so these tests build a plain 64-bit host binary against the
# header-only helpers (src/utils.hpp, src/misc.hpp, src/types.hpp).
# Include paths are resolved relative to this script, so the script
# works from any working directory and any checkout location.
#
# Env overrides: CXX (default g++), PYTHON (default python3),
# SKIP_MOCK_SELF_TEST=1 to skip the Python mock self-test.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
CXX="${CXX:-g++}"
PYTHON="${PYTHON:-python3}"

BUILD_DIR="$(mktemp -d)"
trap 'rm -rf "${BUILD_DIR}"' EXIT

echo "[run-tests] repo: ${REPO_ROOT}"
echo "[run-tests] compiling tests/test_utils.cpp with ${CXX} (host, 64-bit)"

# -DLINUX: src/types.hpp includes src/sdk.hpp -> libs/sdk/amx/amx.h,
# which needs LINUX defined to take its <stdint.h> path (same define
# the plugin build uses). cell stays 32-bit; the test asserts that.
# -Wno-attributes: amx.h packed-attribute warnings on x86_64, not ours.
"${CXX}" -std=c++14 -O1 -Wall -Wextra -Wno-attributes -DLINUX \
	-I"${REPO_ROOT}/src" \
	-I"${REPO_ROOT}/libs/json" \
	-I"${REPO_ROOT}/libs/sdk" \
	"${SCRIPT_DIR}/test_utils.cpp" \
	-o "${BUILD_DIR}/test_utils"

echo "[run-tests] running unit tests"
"${BUILD_DIR}/test_utils"

if [ "${SKIP_MOCK_SELF_TEST:-0}" != "1" ]; then
	echo "[run-tests] running mock gateway self-test (${PYTHON})"
	"${PYTHON}" "${SCRIPT_DIR}/mock_gateway.py" --self-test
fi

echo "[run-tests] ALL TESTS PASSED"
