#!/bin/bash
# .github/background.sh -- work the workflow (build.yml) leaves to go on apart from its steps, so that slow things
# that need nothing of each other go on at once: the runner's disk freed while the container's image is built, the
# IPSW fetched and unpacked while the kernel is built.
#
#   .github/background.sh start NAME SCRIPT    SCRIPT runs apart (sh -c), from the repository's root, at once.  What it
#                                              prints goes to build/NAME.log, each line with the hour before it, and its
#                                              exit status to build/NAME.end once it has ended.  The step this is said in
#                                              ends at once, and the work goes on in the next steps' time.
#   .github/background.sh wait NAME [SECONDS]  until that work has ended (at most SECONDS, 2700 by default, and the step
#                                              fails: work that never ends is not waited for until the job's time is up);
#                                              its log is printed here, and the step fails with its status when it failed.
#
# A SCRIPT that needs what another makes first waits for it itself (wait, above, with "|| exit").
# build/ is where the builds put what they make and nothing committed ever is (.gitignore), and a runner is new at
# every job: nothing of a run before is ever waited for.
set -e
cd "$(dirname "$(readlink -f "$0")")/.."
mkdir -p build
case "${1:-}" in
start)
	# (all that the work writes goes to its log: a step does not end while a process begun in it still writes to the
	# step's own output; the status is written by a shell around the work, so that one which exits early is heard of too)
	( setsid nohup sh -c 'sh -c "$1"; echo $? > "$2"' sh "$3" "$PWD/build/$2.end" 2>&1 < /dev/null |
		while IFS= read -r line; do printf '%s %s\n' "$(date -u +%T)" "$line"; done ) > "build/$2.log" 2>&1 < /dev/null &
	;;
wait)
	[ -n "${2:-}" ] || { echo "background.sh: wait wants the work's name" >&2; exit 2; }
	waited=0
	until [ -f "build/$2.end" ] || [ "$waited" -ge "${3:-2700}" ]; do sleep 2; waited=$((waited + 2)); done
	[ -f "build/$2.end" ] || { echo "--- $2, begun in the background, is not done after $waited s"; exit 1; }
	cat "build/$2.log"
	status=$(cat "build/$2.end")
	[ "$status" = 0 ] || { echo "--- $2, in the background, ended with $status"; exit 1; }
	;;
*) sed -n '2,16p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 2 ;;
esac
