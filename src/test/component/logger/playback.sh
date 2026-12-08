#!/bin/sh
# Records a log with playback_record.pb.cfg, plays it back at twice the recorded rate with
# playback.pb.cfg, and compares the log written during playback with the recorded one: the same
# test:: entries in the same order but for the omitted Waypoint on test::c, half the time between
# them, and no terminate request. Then plays back a copy of the recorded log with its last entry cut
# short: every whole entry is published once and nothing is published for the partial one.
#
# Usage: playback.sh <goby tool> <playback.pb.cfg>
set -eu

GOBY=$1
TEST_FILE=$2
CFG_DIR=$(dirname "$TEST_FILE")

LOG_DIR=$(mktemp -d)
trap 'rm -rf "$LOG_DIR"' EXIT
mkdir "$LOG_DIR/record" "$LOG_DIR/whole" "$LOG_DIR/cut"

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

# scheme | group | type | data of each entry on a group matching $2, without its time
entries()
{
    "$GOBY" log convert "$1" -o - 2>/dev/null |
        awk -F ' [|] ' -v g="$2" '$2 ~ g { print $1 " | " $2 " | " $3 " | " $5 }'
}

# seconds from the first to the last test::a entry
span()
{
    "$GOBY" log convert "$1" -o - 2>/dev/null | awk -F ' [|] ' '$2 == "test::a" {
        split($4, t, " "); split(t[2], hms, ":")
        s = hms[1] * 3600 + hms[2] * 60 + hms[3]
        if (!n++) first = s
        last = s
    } END { printf "%.3f", last - first }'
}

"$GOBY" test run "$CFG_DIR/playback_record.pb.cfg" -D LOG_DIR="$LOG_DIR/record" --progress false
RECORDED=$(one_log "$LOG_DIR/record")
entries "$RECORDED" "^test::" > "$LOG_DIR/recorded.txt"
[ "$(wc -l < "$LOG_DIR/recorded.txt")" -eq 7 ] || fail "recorded log: expected 7 test:: entries"
[ "$(entries "$RECORDED" "^goby::terminate::request$" | wc -l)" -eq 1 ] ||
    fail "recorded log: expected 1 terminate request"

"$GOBY" test run "$TEST_FILE" -D LOG_DIR="$LOG_DIR/whole" -D INPUT="$RECORDED" -D B_COUNT=1 \
    --progress false
PLAYED=$(one_log "$LOG_DIR/whole")
entries "$PLAYED" "" > "$LOG_DIR/played.txt"
grep -v "test::c" "$LOG_DIR/recorded.txt" | cmp -s - "$LOG_DIR/played.txt" ||
    fail "played back entries differ from the recorded ones: $(diff "$LOG_DIR/recorded.txt" "$LOG_DIR/played.txt")"

RECORDED_SPAN=$(span "$RECORDED")
PLAYED_SPAN=$(span "$PLAYED")
echo "test::a spans $RECORDED_SPAN s as recorded and $PLAYED_SPAN s as played back at rate 2"
awk -v r="$RECORDED_SPAN" -v p="$PLAYED_SPAN" 'BEGIN { exit !(r > 1 && p > 0.4 * r && p < 0.6 * r + 0.1) }' ||
    fail "playback at rate 2 did not take about half the recorded time"

# cut the last entry (test::b) short by removing its CRC and part of its data
SIZE=$(wc -c < "$RECORDED")
head -c $((SIZE - 8)) "$RECORDED" > "$LOG_DIR/cut.goby"
"$GOBY" test run "$TEST_FILE" -D LOG_DIR="$LOG_DIR/cut" -D INPUT="$LOG_DIR/cut.goby" -D B_COUNT=0 \
    --progress false
entries "$(one_log "$LOG_DIR/cut")" "" > "$LOG_DIR/played_cut.txt"
grep "test::a" "$LOG_DIR/recorded.txt" | cmp -s - "$LOG_DIR/played_cut.txt" ||
    fail "playing back a log with a partial last entry: $(cat "$LOG_DIR/played_cut.txt")"

echo "PASS"
