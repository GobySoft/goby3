#!/bin/sh
# Runs secondary_logs.pb.cfg against gobyd and goby_logger, then checks the files goby_logger wrote:
# a primary and an a_only file opened at startup sharing one time, a second pair from the rotation
# sharing a later time, the _latest symlinks pointing at the second pair, and the number of entries
# of each group in each file.
#
# Usage: secondary_logs.sh <goby tool> <secondary_logs.pb.cfg>
set -eu

GOBY=$1
TEST_FILE=$2

LOG_DIR=$(mktemp -d)
trap 'rm -rf "$LOG_DIR"' EXIT

"$GOBY" test run "$TEST_FILE" -D LOG_DIR="$LOG_DIR" --progress false

fail()
{
    echo "FAIL: $*"
    ls -l "$LOG_DIR"
    exit 1
}

cd "$LOG_DIR"
P=goby_test_logger

PRIMARY_FILES=$(ls ${P}_*.goby | grep -v -e _latest -e _a_only || true)
set -- $PRIMARY_FILES
[ $# -eq 2 ] || fail "expected two primary log files, found: $PRIMARY_FILES"
T1=${1#${P}_}
T1=${T1%.goby}
T2=${2#${P}_}
T2=${T2%.goby}

for f in ${P}_${T1}_a_only.goby ${P}_${T2}_a_only.goby; do
    [ -f "$f" ] && [ ! -L "$f" ] || fail "missing $f"
done
[ "$(ls | wc -l)" -eq 6 ] || fail "expected four log files and two symlinks"

check_link()
{
    target=$(basename "$(readlink "$1")")
    [ "$target" = "$2" ] || fail "$1 points to $target, not $2"
}
check_link ${P}_latest.goby ${P}_${T2}.goby
check_link ${P}_a_only_latest.goby ${P}_${T2}_a_only.goby

check_count()
{
    n=$("$GOBY" log convert "$1" -o - 2>/dev/null | grep -c " | $2 | " || true)
    [ "$n" -eq "$3" ] || fail "$1: $n entries on $2, expected $3"
    echo "$1: $n entries on $2"
}
check_count ${P}_${T1}.goby test::a 17
check_count ${P}_${T1}.goby test::b 10
check_count ${P}_${T1}.goby not_logged 0
check_count ${P}_${T1}_a_only.goby test::a 12
check_count ${P}_${T1}_a_only.goby test::b 0
check_count ${P}_${T2}.goby test::a 3
check_count ${P}_${T2}.goby test::b 2
check_count ${P}_${T2}_a_only.goby test::a 4
check_count ${P}_${T2}_a_only.goby test::b 0

echo "PASS"
