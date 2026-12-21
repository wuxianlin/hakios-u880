#!/bin/bash
# docker/run.sh [THEOS-DIR] -- make the build container if it is not there, then leave it running.
#
#   docker/run.sh shell          a shell in it, the environment set (docker/env.sh), at /repo
#   HAKIOS_REBUILD=1 docker/run.sh
#                                the image made again from docker/Dockerfile as it is now (what did not change is cached) and the
#                                container anew: after the Dockerfile changed
#
# The container (hakios-u880-build, of the image hakios-build:hakios-u880) mounts this repository at /repo -- its build/ is where
# the kernel's tree and what the builds make go -- and theos (cctools' ld64 and the iPhoneOS 16.5 SDK) at /theos.
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd -P)
NAME="${HAKIOS_CTR:-hakios-u880-build}"
IMAGE="${HAKIOS_IMAGE:-hakios-build:hakios-u880}"
REBUILD=${HAKIOS_REBUILD:-}
THEOS_DIR="${1:-${THEOS_DIR:-$HOME/theos}}"

[ -x "$THEOS_DIR/toolchain/linux/iphone/bin/ld" ] || {
	echo "run.sh: $THEOS_DIR is not theos with its Linux toolchain (BUILDING.md says how it is made)" >&2
	exit 1
}
[ -d "$THEOS_DIR/sdks/iPhoneOS16.5.sdk" ] || {
	echo "run.sh: no iPhoneOS16.5.sdk under $THEOS_DIR/sdks (BUILDING.md)" >&2
	exit 1
}
if [ "${1:-}" = shell ]; then
	docker exec -it -u "$(id -u):$(id -g)" "$NAME" bash -lc "source /repo/docker/env.sh; cd /repo; bash"
	exit
fi
if [ -n "$REBUILD" ]; then
	docker rm -f "$NAME" >/dev/null 2>&1 || true
	docker build -t "$IMAGE" --build-arg UID="$(id -u)" --build-arg GID="$(id -g)" "$REPO/docker"
fi
docker inspect "$NAME" >/dev/null 2>&1 || {
	docker image inspect "$IMAGE" >/dev/null 2>&1 || {
		echo "== building $IMAGE (once)"
		docker build -t "$IMAGE" --build-arg UID="$(id -u)" --build-arg GID="$(id -g)" "$REPO/docker"
	}
	docker run -d --name "$NAME" -v "$REPO":/repo -v "$THEOS_DIR":/theos "$IMAGE" >/dev/null
	echo "== the container $NAME started"
}
[ "$(docker inspect -f '{{.State.Running}}' "$NAME")" = true ] || docker start "$NAME" >/dev/null
