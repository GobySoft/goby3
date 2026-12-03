#!/bin/bash
# Checks that this tree is ABI backward-compatible with the latest release of its MAJOR.MINOR
# series (from CMakeLists.txt), as the SOVERSION scheme requires. Needs libabigail (abidiff).
#
# Usage: scripts/abi_check.sh [--base TAG] [--work-dir DIR] [--jobs N] [-- extra cmake args]
#   --base TAG      compare against TAG instead of the latest release of this series
#   --work-dir DIR  where to build both trees (default: a temporary directory)
#
# Exit status: 0 compatible (only additions), 1 incompatible change, 2 usage or build error.

set -euo pipefail

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BASE_TAG=""
WORK_DIR=""
JOBS="$(nproc 2>/dev/null || echo 2)"
EXTRA_CMAKE_ARGS=()

while [[ $# -gt 0 ]]; do
    case "$1" in
        --base) BASE_TAG="$2"; shift 2 ;;
        --work-dir) WORK_DIR="$2"; shift 2 ;;
        --jobs) JOBS="$2"; shift 2 ;;
        --) shift; EXTRA_CMAKE_ARGS=("$@"); break ;;
        -h|--help) sed -n '2,9p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "Unknown argument: $1" >&2; exit 2 ;;
    esac
done

command -v abidiff >/dev/null || { echo "abidiff not found (install libabigail / abigail-tools)" >&2; exit 2; }

cmake_version_part() {
    sed -n "s/^set(GOBY_VERSION_$1 *\"\\([^\"]*\\)\")/\\1/p" "${SRC_DIR}/CMakeLists.txt"
}
SERIES="$(cmake_version_part MAJOR).$(cmake_version_part MINOR)"
VERSION="${SERIES}.$(cmake_version_part PATCH)"

if [[ -z "${BASE_TAG}" ]]; then
    # final releases only: pre-release tags (3.0.0_beta1) make no ABI promise
    # a tag on HEAD names this tree itself, not an earlier release to compare with
    BASE_TAG="$(git -C "${SRC_DIR}" tag --list "${SERIES}.*" | grep -E "^${SERIES//./\\.}\.[0-9]+$" \
        | grep -vxF -e "$(git -C "${SRC_DIR}" tag --points-at HEAD)" | sort -V | tail -n1 || true)"
    if [[ -z "${BASE_TAG}" ]]; then
        echo "No earlier release of the ${SERIES} series (CMakeLists.txt: ${VERSION}): nothing to compare against."
        exit 0
    fi
fi
git -C "${SRC_DIR}" rev-parse -q --verify "refs/tags/${BASE_TAG}" >/dev/null || { echo "Tag ${BASE_TAG} not found (fetch tags?)" >&2; exit 2; }

echo "Checking ABI of ${VERSION} (this tree) against ${BASE_TAG}"

if [[ -z "${WORK_DIR}" ]]; then
    WORK_DIR="$(mktemp -d)"
    trap 'git -C "${SRC_DIR}" worktree remove --force "${WORK_DIR}/base-src" 2>/dev/null || true; rm -rf "${WORK_DIR}"' EXIT
fi
mkdir -p "${WORK_DIR}"

# Both trees get identical options, so only source changes show up. Optional features are left
# to autodetection, as in the Debian package; the Python and Julia bindings are not a C++ ABI.
CMAKE_ARGS=(
    -DCMAKE_BUILD_TYPE=Debug
    -Denable_testing=OFF
    -Dbuild_doc=OFF
    -Dbuild_python=OFF
    -Dbuild_julia=OFF
    "${EXTRA_CMAKE_ARGS[@]}"
)

build_and_install() {
    local src="$1" name="$2"
    echo "--- Building ${name}"
    cmake -S "${src}" -B "${WORK_DIR}/${name}-build" -DCMAKE_INSTALL_PREFIX="${WORK_DIR}/${name}-install" \
        -DCMAKE_INSTALL_LIBDIR=lib "${CMAKE_ARGS[@]}" > "${WORK_DIR}/${name}-configure.log" 2>&1 \
        || { cat "${WORK_DIR}/${name}-configure.log"; return 1; }
    cmake --build "${WORK_DIR}/${name}-build" -j "${JOBS}" > "${WORK_DIR}/${name}-build.log" 2>&1 \
        || { tail -n 50 "${WORK_DIR}/${name}-build.log"; return 1; }
    cmake --install "${WORK_DIR}/${name}-build" > /dev/null
}

rm -rf "${WORK_DIR}/base-src"
# a reused --work-dir leaves a stale registration that would block re-adding the worktree
git -C "${SRC_DIR}" worktree prune
git -C "${SRC_DIR}" worktree add --force --detach "${WORK_DIR}/base-src" "${BASE_TAG}" > /dev/null 2>&1 \
    || { echo "Could not check out ${BASE_TAG}" >&2; exit 2; }
build_and_install "${WORK_DIR}/base-src" base || exit 2
build_and_install "${SRC_DIR}" current || exit 2

BASE_LIB="${WORK_DIR}/base-install/lib"
CUR_LIB="${WORK_DIR}/current-install/lib"
SUPPRESSIONS="${SRC_DIR}/scripts/abi.supp"

status=0
for base_so in "${BASE_LIB}"/lib*.so; do
    lib="$(basename "${base_so}")"
    base_real="$(readlink -f "${base_so}")"
    cur_real="$(readlink -f "${CUR_LIB}/${lib}" 2>/dev/null || true)"
    if [[ ! -f "${cur_real}" ]]; then
        echo "FAIL ${lib}: present in ${BASE_TAG} but no longer built"
        status=1
        continue
    fi

    run_abidiff() {
        abidiff --drop-private-types "$@" \
            --suppressions "${SUPPRESSIONS}" \
            --headers-dir1 "${WORK_DIR}/base-install/include" \
            --headers-dir2 "${WORK_DIR}/current-install/include" \
            "${base_real}" "${cur_real}" 2>&1
    }

    # abidiff's exit status is a bit field: 1 error, 2 usage, 4 ABI changed, 8 known
    # incompatible. Bit 8 covers only removals and the SONAME; a changed class layout sets just
    # bit 4. So with additions hidden, any change that remains is a break.
    set +e
    report="$(run_abidiff --no-added-syms)"
    rc=$?
    set -e

    if (( rc & 3 )); then
        echo "ERROR ${lib}: abidiff failed"; echo "${report}"; exit 2
    elif (( rc & 12 )); then
        echo "FAIL ${lib}: incompatible ABI change"; echo "${report}" | sed 's/^/    /'
        status=1
    else
        set +e
        report="$(run_abidiff)"
        rc=$?
        set -e
        if (( rc & 4 )); then
            echo "OK   ${lib}: additions only"; echo "${report}" | sed 's/^/    /'
        else
            echo "OK   ${lib}: no ABI change"
        fi
    fi
done

if (( status != 0 )); then
    cat <<EOF

This tree breaks the ABI of ${BASE_TAG}. Patch releases must stay ABI-compatible, so either
avoid the break or move to the next minor series by setting GOBY_VERSION_MINOR in CMakeLists.txt
to $(echo "${SERIES}" | awk -F. '{print $2+1}') and GOBY_VERSION_PATCH to 0 (which also changes the SONAME). If abidiff is
wrong, add a reviewed suppression to scripts/abi.supp.
EOF
fi
exit ${status}
