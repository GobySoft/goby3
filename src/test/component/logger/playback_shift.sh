#!/bin/sh
# Records a log with playback_shift_record.pb.cfg and plays it back with playback_shift.pb.cfg
# (shift_time and a group_map), then compares the log written during playback with the recorded
# one: each message with a time is as old when it is published as it was when it was recorded,
# and test::b arrives only on the group it is mapped to.
#
# Usage: playback_shift.sh <goby tool> <playback_shift.pb.cfg> <library defining PlaybackSample>
set -eu

GOBY=$1
TEST_FILE=$2
SAMPLE_LIBRARY=$3
CFG_DIR=$(dirname "$TEST_FILE")

LOG_DIR=$(mktemp -d)
trap 'rm -rf "$LOG_DIR"' EXIT
mkdir "$LOG_DIR/record" "$LOG_DIR/play"

fail()
{
    echo "FAIL: $*"
    ls -lR "$LOG_DIR"
    exit 1
}

one_log()
{
    f=$(ls "$1"/*.goby | grep -v _latest || true)
    [ -f "$f" ] || fail "expected one log file in $1, found: $f"
    echo "$f"
}

convert()
{
    "$GOBY" log convert "$1" -o - 2>/dev/null
}

# seconds from the time in the message on group $2 to the time its entry was logged (both within
# the day, as the entry's date is not read)
age()
{
    convert "$1" | awk -F ' [|] ' -v g="$2" '$2 == g {
        split($4, t, " "); split(t[2], hms, ":")
        logged = hms[1] * 3600 + hms[2] * 60 + hms[3]
        match($5, /time: [0-9.e+]+/)
        in_message = substr($5, RSTART + 6, RLENGTH - 6)
        a = logged - (in_message - 86400 * int(in_message / 86400))
        if (a < -43200) a += 86400
        printf "%.3f", a
    }'
}

RECORD_TIME=$(date +%s)
"$GOBY" test run "$CFG_DIR/playback_shift_record.pb.cfg" -D LOG_DIR="$LOG_DIR/record" \
    -D RECORD_TIME="$RECORD_TIME" -D SAMPLE_LIBRARY="$SAMPLE_LIBRARY" --progress false
RECORDED=$(one_log "$LOG_DIR/record")

"$GOBY" test run "$TEST_FILE" -D LOG_DIR="$LOG_DIR/play" -D INPUT="$RECORDED" \
    -D RECORD_TIME="$RECORD_TIME" -D SAMPLE_LIBRARY="$SAMPLE_LIBRARY" --progress false
PLAYED=$(one_log "$LOG_DIR/play")

for group in test::nav test::dccl; do
    RECORDED_AGE=$(age "$RECORDED" $group)
    PLAYED_AGE=$(age "$PLAYED" $group)
    echo "$group: its time is $RECORDED_AGE s before its entry as recorded, $PLAYED_AGE s as played back"
    [ -n "$RECORDED_AGE" ] && [ -n "$PLAYED_AGE" ] || fail "$group: missing from a log"
    awk -v r="$RECORDED_AGE" -v p="$PLAYED_AGE" 'BEGIN { d = p - r; exit !(d > -0.5 && d < 0.5) }' ||
        fail "$group: the time in the message was not moved by the time between recording and playback"
done

[ "$(convert "$PLAYED" | grep -c " | test::b | ")" -eq 0 ] || fail "test::b was played back on its recorded group"
[ "$(convert "$PLAYED" | grep " | test::reference::test::b | " | grep -c "lat: 99 lon: 20")" -eq 1 ] ||
    fail "test::b was not played back on test::reference::test::b"

echo "PASS"
