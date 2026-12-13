#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# MULTI CANBRIDGE bridge test from a Linux PC with two CAN adapter channels.
#
#   adapter channel 1  ->  external channel A of one MCU  (default can2)
#   adapter channel 2  ->  external channel B of the same MCU (default can3)
#   optional: a third channel on the internal bus for the mirror test (-i can1)
#
# Needs: can-utils (cansend, candump, cangen), sudo for "ip link".
#
#   ./bridge_test.sh                       # automatic tests, can2 <-> can3, 500k
#   ./bridge_test.sh -a can2 -b can3 -n 50000
#   ./bridge_test.sh -i can1 --interactive # plus Bridge OFF/ON and mirror tests
#
# Every test prints OK or FAILED; the summary at the end counts them.

set -u

side_a="can2"
side_b="can3"
internal=""
bitrate=500000
internal_bitrate=1000000
frame_count=20000
interactive=0
skip_setup=0

usage() {
	sed -n '3,17p' "$0"
	echo "options: -a IF  -b IF  -i IF  -r BITRATE  -n COUNT  --interactive  --no-setup"
	exit 1
}

while [ $# -gt 0 ]; do
	case "$1" in
	-a) side_a="$2"; shift 2 ;;
	-b) side_b="$2"; shift 2 ;;
	-i) internal="$2"; shift 2 ;;
	-r) bitrate="$2"; shift 2 ;;
	-n) frame_count="$2"; shift 2 ;;
	--interactive) interactive=1; shift ;;
	--no-setup) skip_setup=1; shift ;;
	*) usage ;;
	esac
done

for tool in cansend candump cangen ip; do
	command -v "$tool" >/dev/null || { echo "missing tool: $tool (install can-utils)"; exit 1; }
done

work_directory=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$work_directory"' EXIT

tests_passed=0
tests_failed=0

report() {   # report <name> <0 = ok> <detail>
	if [ "$2" -eq 0 ]; then
		printf '  %-48s OK      %s\n' "$1" "$3"
		tests_passed=$((tests_passed + 1))
	else
		printf '  %-48s FAILED  %s\n' "$1" "$3"
		tests_failed=$((tests_failed + 1))
	fi
}

bring_up() {   # bring_up <interface> <bitrate>
	sudo ip link set "$1" down 2>/dev/null
	sudo ip link set "$1" type can bitrate "$2" restart-ms 100 || return 1
	sudo ip link set "$1" txqueuelen 1000
	sudo ip link set "$1" up
}

# send_and_expect <name> <from> <to> <frame>
# Sends one frame on <from> and expects exactly the same frame on <to>.
send_and_expect() {
	local name="$1" from="$2" to="$3" frame="$4"
	local capture="$work_directory/capture.log"

	candump -L -n 1 -T 1000 "$to" > "$capture" 2>/dev/null &
	local listener=$!
	sleep 0.2
	cansend "$from" "$frame"
	wait "$listener"

	# candump -L prints "(time) interface ID#DATA"; compare the frame part
	local received
	received=$(awk '{print $3}' "$capture")
	local expected
	expected=$(echo "$frame" | tr 'a-f' 'A-F')
	if [ "$received" = "$expected" ]; then
		report "$name" 0 "$from -> $to  $frame"
	else
		report "$name" 1 "sent $frame, got '${received:-nothing}'"
	fi
}

# expect_silence <name> <from> <to> <frame>: the frame must NOT arrive
expect_silence() {
	local name="$1" from="$2" to="$3" frame="$4"
	local capture="$work_directory/silence.log"

	candump -L -T 1000 "$to" > "$capture" 2>/dev/null &
	local listener=$!
	sleep 0.2
	cansend "$from" "$frame"
	wait "$listener"

	local lines
	lines=$(wc -l < "$capture")
	if [ "$lines" -eq 0 ]; then
		report "$name" 0 "nothing arrived on $to"
	else
		report "$name" 1 "$lines frame(s) arrived on $to"
	fi
}

# flood <name> <from> <to>: send frame_count frames back to back, count them
# on the other side and check that the counter in the data never skips.
flood() {
	local name="$1" from="$2" to="$3"
	local capture="$work_directory/flood.log"

	candump -L -T 2000 "$to" > "$capture" 2>/dev/null &
	local listener=$!
	sleep 0.3
	local start
	start=$(date +%s.%N)
	# fixed ID 0x123, 8 bytes, data = incrementing counter, no gap,
	# wait on a full transmit queue instead of dropping (-p)
	cangen "$from" -I 123 -L 8 -D i -g 0 -p 10 -n "$frame_count"
	local finish
	finish=$(date +%s.%N)
	wait "$listener"

	local received
	received=$(wc -l < "$capture")
	local lost=$((frame_count - received))
	local rate
	rate=$(awk -v start="$start" -v finish="$finish" -v count="$frame_count" \
		'BEGIN { seconds = finish - start; if (seconds > 0) printf "%d", count / seconds; else print "?" }')

	# with -D i the first data byte counts 00..FF: every step must be +1
	# (hex converted by hand: mawk, Ubuntu's default awk, has no strtonum)
	local gaps
	gaps=$(awk -F'#' 'function hex(text,   i, value) {
			value = 0
			for (i = 1; i <= length(text); i++)
				value = value * 16 + index("0123456789ABCDEF", toupper(substr(text, i, 1))) - 1
			return value }
		{ value = hex(substr($2, 1, 2));
		  if (NR > 1 && value != (previous + 1) % 256) gaps++; previous = value }
		END { print gaps + 0 }' "$capture")

	if [ "$lost" -eq 0 ] && [ "$gaps" -eq 0 ]; then
		report "$name" 0 "$received/$frame_count frames, ~${rate} frames/s, order kept"
	else
		report "$name" 1 "$received/$frame_count frames (lost $lost), $gaps gap(s) in sequence"
	fi
}

wait_for_user() {
	echo
	read -r -p ">>> $1, then press Enter " _
}

echo "MULTI CANBRIDGE bridge test: A = $side_a, B = $side_b, $bitrate bit/s, $frame_count frames"

if [ "$skip_setup" -eq 0 ]; then
	echo "Setting up interfaces (sudo)..."
	bring_up "$side_a" "$bitrate" || { echo "cannot set up $side_a"; exit 1; }
	bring_up "$side_b" "$bitrate" || { echo "cannot set up $side_b"; exit 1; }
	if [ -n "$internal" ]; then
		bring_up "$internal" "$internal_bitrate" || { echo "cannot set up $internal"; exit 1; }
	fi
fi

echo
echo "1. Single frames"
send_and_expect "A -> B  standard ID, 8 bytes"   "$side_a" "$side_b" "123#1122334455667788"
send_and_expect "A -> B  extended ID (29 bit)"   "$side_a" "$side_b" "18FEF100#0102030405060708"
send_and_expect "A -> B  no data (DLC 0)"        "$side_a" "$side_b" "080#"
send_and_expect "A -> B  remote frame (RTR)"     "$side_a" "$side_b" "321#R"
send_and_expect "A -> B  ID 0x000 (CANopen NMT)" "$side_a" "$side_b" "000#0100"
send_and_expect "B -> A  standard ID, 2 bytes"   "$side_b" "$side_a" "456#AABB"
send_and_expect "B -> A  extended ID (29 bit)"   "$side_b" "$side_a" "0CF00400#F0FFFF"

echo
echo "2. Full load, $frame_count frames back to back"
flood "A -> B  no loss, order kept" "$side_a" "$side_b"
flood "B -> A  no loss, order kept" "$side_b" "$side_a"

if [ "$interactive" -eq 1 ]; then
	echo
	echo "3. Bridge OFF / ON (web page, card of this MCU)"
	wait_for_user "Press 'Bridge OFF' for this MCU"
	expect_silence "Bridge OFF: A -> B blocked" "$side_a" "$side_b" "123#DEAD"
	expect_silence "Bridge OFF: B -> A blocked" "$side_b" "$side_a" "456#BEEF"
	# a frame sent while the bridge is off must not come out when it is
	# switched on again: listen on B from now on, across the switch-on
	cansend "$side_a" "7FF#0BAD"
	stale_capture="$work_directory/stale.log"
	candump -L "$side_b" > "$stale_capture" 2>/dev/null &
	stale_listener=$!
	wait_for_user "Press 'Bridge ON' for this MCU"
	sleep 0.5
	kill "$stale_listener" 2>/dev/null; wait "$stale_listener" 2>/dev/null
	if grep -q "7FF#0BAD" "$stale_capture"; then
		report "Bridge ON: no stale frames from OFF time" 1 "old frame 7FF#0BAD came out"
	else
		report "Bridge ON: no stale frames from OFF time" 0 "old frame was dropped"
	fi
	send_and_expect "Bridge ON: A -> B passes again" "$side_a" "$side_b" "123#C0DE"

	if [ -n "$internal" ]; then
		echo
		echo "4. Mirror of channel A onto the internal bus ($internal)"
		wait_for_user "Press 'Mirror A' for this MCU"
		send_and_expect "Mirror: frame copied 1:1" "$side_a" "$internal" "321#55AA"
		send_and_expect "Mirror: 29-bit frame copied 1:1" "$side_a" "$internal" "18FEF100#01020304"
		wait_for_user "Press 'Mirror OFF' for this MCU"
		expect_silence "Mirror OFF: nothing on the internal bus" "$side_a" "$internal" "321#55AA"
	fi
fi

echo
echo "Passed: $tests_passed   Failed: $tests_failed"
[ "$tests_failed" -eq 0 ]
