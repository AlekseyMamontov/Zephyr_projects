#!/bin/bash
# SPDX-FileCopyrightText: Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
# SPDX-License-Identifier: Apache-2.0
#
# Run test_commander_3_responders.ldf on one LIN bus: every node in its own
# terminal window, the commander last. Needs lin-utils and gnome-terminal.
#
#   bash test_commander_3_responders.sh       all responders show every frame
#   bash test_commander_3_responders.sh -I    Responder1 is a strict node
#
# Four usbcanfd_lin adapters become the commander and Responder1..3, in the order
# of "linctl -l". A canbridge_g473, or a fifth adapter, is the monitor (optional).

set -u

directory=$(cd "$(dirname "$0")" && pwd)
ldf_file="$directory/test_commander_3_responders.ldf"
strict_option=""

fail() {
	echo "$(basename "$0"): $*" >&2
	exit 1
}

case "${1:-}" in
"") ;;
-I) strict_option="-I" ;;
*) fail "unknown option '$1', use -I or nothing" ;;
esac

for program in linctl linsend lindump gnome-terminal; do
	command -v "$program" >/dev/null || fail "$program not found"
done
[ -f "$ldf_file" ] || fail "$ldf_file not found"

# "0: bus 003 device 026  1d50:606f  USBCANFD LIN" -> index 0
monitor=""
nodes=()
while IFS= read -r line; do
	[[ "$line" =~ ^([0-9]+): ]] || continue
	index="${BASH_REMATCH[1]}"
	if [ -z "$monitor" ] && [[ "$line" == *CANBRIDGE* ]]; then
		monitor="$index"
	else
		nodes+=("$index")
	fi
done < <(linctl -l)

[ "${#nodes[@]}" -ge 4 ] || fail "4 adapters are needed besides the monitor, found ${#nodes[@]}"
if [ -z "$monitor" ] && [ "${#nodes[@]}" -ge 5 ]; then
	monitor="${nodes[4]}"
fi

# open_window TITLE PROGRAM ARGUMENTS...: the window stays open after Ctrl+C
open_window() {
	local title="$1"
	local program

	program=$(command -v "$2")
	echo "$title: $2 ${*:3}"
	gnome-terminal --title="$title" --geometry=118x14 --working-directory="$directory" -- \
		bash -c 'trap : INT; "$@"; exec bash' bash "$program" "${@:3}"
	sleep 0.5
}

if [ -n "$monitor" ]; then
	open_window "Monitor" lindump -a "$monitor" -T -f "$ldf_file"
else
	echo "Monitor: no adapter left, skipped"
fi
open_window "Responder1${strict_option:+ (strict)}" linsend -a "${nodes[1]}" -T -f "$ldf_file" -N Responder1 $strict_option
open_window "Responder2" linsend -a "${nodes[2]}" -T -f "$ldf_file" -N Responder2
open_window "Responder3" linsend -a "${nodes[3]}" -T -f "$ldf_file" -N Responder3

# The responders must be ready before the first header
sleep 1
open_window "Commander" linsend -a "${nodes[0]}" -T -f "$ldf_file" -S Normal

echo
echo "Sleep and wakeup: press Ctrl+C in the Commander window, then run there"
echo "  linctl -a ${nodes[0]} sleep"
echo "  linctl -a ${nodes[0]} wakeup"
