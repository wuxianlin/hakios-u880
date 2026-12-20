#!/bin/bash
# docker/lx-until.sh -- the Wi-Fi driver's object (kernel/lx/build.sh of the tree) until it is made, to three tries: its two
# archives (Linux's ath11k release, FreeBSD's sources, 250 MB) are fetched with curl, which does not see a download cut
# short -- the tree then refuses the archive by its sum.  A refused archive is taken away, that the next try fetches it whole.
# Inside the container, at the tree's root.
D=../xnu-12377-hakios-deps/build/ath11k
for try in 1 2 3; do
	if kernel/lx/build.sh; then
		ls -la "$D/out/ath11k.o"
		exit 0
	fi
	find "$D" -maxdepth 1 \( -name 'freebsd-*.txz' -o -name 'linux-*.tar.xz' \) -print -delete
	echo "lx-until.sh: the try $try failed; the archives taken again in 15 s"
	sleep 15
done
exit 1
