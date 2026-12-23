#!/bin/bash
# .github/epoch.sh DIR... -- what a run fetches or makes at its start, dated to the epoch: every regular file under DIR.
# make, ninja and cargo go by files' times, and a build put back from a cache (actions/cache; the keys in build.yml)
# keeps the times it was built with.  Beside a toolchain fetched a minute before, every file of it is the older, and
# it is compiled again, whole: a kernel's tree put back beside the SDK as it came, 1034 files and five minutes for the
# same bytes; Turnip, 570.  The files are not changed, only dated, and nothing under them is written again in the run.
#
#   .github/epoch.sh --in CONTAINER DIR...   the same for files of the build container (its compiler's headers and the
#                                            system's): its image is built at every run, and is as new as the toolchain.
#
# (The other way round, a restored build dated anew, ninja does not take: it keeps the time of each output in its own
# log, and an output whose time is not that one is made again.)
set -e
[ $# -gt 0 ] || { sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 2; }
if [ "$1" = --in ]; then
	c=$2; shift 2
	exec docker exec -u root "$c" find "$@" -type f -exec touch -d @0 {} +
fi
for d in "$@"; do [ -d "$d" ] && find "$d" -type f -exec touch -d @0 {} +; done
