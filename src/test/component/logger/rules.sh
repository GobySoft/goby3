#!/bin/sh
# Runs rules.pb.cfg against gobyd and goby_logger, then checks the files goby_logger wrote: the
# primary log has every test:: entry except the sensor messages sent while inside the box, the
# sensors log has only sensor messages sent while driving (4 or 5 of them, each in its own 0.5 s
# window), and the disabled log has no file. Then goby log convert, given the same conditions and
# rules (rules_convert.pb.cfg), must keep exactly the same entries from the "all" log.
#
# Usage: rules.sh <goby tool> <rules.pb.cfg>
set -eu

GOBY=$1
TEST_FILE=$2

LOG_DIR=$(mktemp -d)
trap 'rm -rf "$LOG_DIR"' EXIT

"$GOBY" test run "$TEST_FILE" -D LOG_DIR="$LOG_DIR" -D CFG_DIR="$(dirname "$TEST_FILE")" \
    --progress false

fail()
{
    echo "FAIL: $*"
    ls -l "$LOG_DIR"
    exit 1
}

cd "$LOG_DIR"
P=goby_test_logger_rules

PRIMARY=$(ls ${P}_*.goby | grep -v -e _latest -e _sensors -e _broken -e _all || true)
SENSORS=$(ls ${P}_*_sensors.goby | grep -v _latest || true)
ALL=$(ls ${P}_*_all.goby | grep -v _latest || true)
[ -f "$PRIMARY" ] || fail "expected one primary log file, found: $PRIMARY"
[ -f "$SENSORS" ] || fail "expected one sensors log file, found: $SENSORS"
[ -f "$ALL" ] || fail "expected one all log file, found: $ALL"
! ls | grep -q _broken || fail "the disabled log has a file"

convert()
{
    "$GOBY" log convert "$1" -o - 2>/dev/null
}

check_count()
{
    n=$(convert "$1" | grep " | $2 | " | grep -c "$3" || true)
    [ "$n" -ge "$4" ] && [ "$n" -le "$5" ] || fail "$1: $n entries on $2 matching '$3', expected $4 to $5"
    echo "$1: $n entries on $2 matching '$3'"
}

check_count "$PRIMARY" test::sensor "lat: 1 " 10 10
check_count "$PRIMARY" test::sensor "lat: 2 " 20 20
check_count "$PRIMARY" test::sensor "lat: 3 " 0 0
check_count "$PRIMARY" test::sensor "lat: 4 " 3 3
check_count "$PRIMARY" test::state "" 2 2
check_count "$PRIMARY" test::nav "" 2 2

check_count "$SENSORS" test::sensor "" 4 5
check_count "$SENSORS" test::sensor "lat: 2 " 4 5
check_count "$SENSORS" test::state "" 0 0

# no two kept entries share a 0.5 s window (windows are aligned to the clock)
convert "$SENSORS" | awk -F ' [|] ' '$2 == "test::sensor" {
    split($4, t, " "); split(t[2], hms, ":")
    w = int((hms[1] * 3600 + hms[2] * 60 + hms[3]) * 2)
    if (NR > 1 && w == last) { print "two entries in window " w; bad = 1 }
    last = w
} END { exit bad }' || fail "$SENSORS: more than one entry in a 0.5 s window"

# goby log convert keeps what goby_logger kept from the same messages
CFG="$(dirname "$TEST_FILE")/rules_convert.pb.cfg"
"$GOBY" log convert "$ALL" --format GOBY -o converted_primary.goby -c "$CFG" \
    --rule 'group_regex: "test::sensor" action: OMIT when: "in_box"'
"$GOBY" log convert "$ALL" --format GOBY -o converted_sensors.goby -c "$CFG" \
    --group_regex 'test::sensor' --rule 'action: OMIT unless: "driving"' --rule 'max_frequency: 2'
convert "$PRIMARY" > primary.txt
convert converted_primary.goby > converted_primary.txt
convert "$SENSORS" > sensors.txt
convert converted_sensors.goby > converted_sensors.txt
[ -s primary.txt ] && [ -s sensors.txt ] || fail "nothing to compare"
cmp -s primary.txt converted_primary.txt ||
    fail "goby log convert kept other entries than the primary log: $(diff primary.txt converted_primary.txt)"
cmp -s sensors.txt converted_sensors.txt ||
    fail "goby log convert kept other entries than the sensors log: $(diff sensors.txt converted_sensors.txt)"
echo "goby log convert kept the same $(wc -l < primary.txt) primary and $(wc -l < sensors.txt) sensors entries"

echo "PASS"
