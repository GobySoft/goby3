#!/bin/bash
# Run after a build that used ccache: reports the hit rate, trims the cache to what the build
# used, and writes /tmp/ccache-stamp for the save_cache key.
set -eo pipefail

ccache --show-stats
misses=$(ccache --print-stats | awk '$1 == "cache_miss" {print $2}')
zeroed=$(ccache --print-stats | awk '$1 == "stats_zeroed_timestamp" {print $2}')

# anything not used since the previous build zeroed the statistics is not part of this build
if [ "${zeroed:-0}" -gt 0 ]; then
    ccache --evict-older-than $(($(date +%s) - zeroed))s || echo "ccache could not trim the cache"
fi

# The stamp changes, and so a new cache is saved, only when the build added objects worth
# keeping: the few files that embed the git revision miss on every commit.
stamp="${CCACHE_DIR}/ci-stamp"
# a job that compiled nothing has no cache directory yet
mkdir -p "${CCACHE_DIR}"
if [ "${misses:-99}" -gt 5 ] || [ ! -f "${stamp}" ]; then
    echo "${CIRCLE_SHA1}" > "${stamp}"
fi
cp "${stamp}" /tmp/ccache-stamp

# each build reports only its own hit rate
ccache --zero-stats
