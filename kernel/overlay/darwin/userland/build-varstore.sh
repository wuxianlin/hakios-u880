#!/bin/bash
# build-varstore.sh: var_store alone (init/var_store.c: the data volume between boots), as root26-darwin.sh builds it -- for when
# only it changed and the small image is made from a tree made already (mkios26small.py's IOS26_FILES puts it at /bin/var_store):
#   docker/build.sh run "cd build/hakios-xnu-kernel && bash darwin/userland/build-varstore.sh"
# What comes out: darwin/userland/obj-varstore/var_store (static, without libc: libmini).
set -eo pipefail
RN=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)
O=$RN/userland/obj-varstore
mkdir -p "$O"
. "$RN/userland/env.sh"
CC="xnu-clang -arch arm64 -Os -static -nostdlib -ffreestanding -fno-stack-protector -fno-builtin -Wall -Wextra"
LD="-Wl,-e,_start -Wl,-pagezero_size,0x100000000"
$CC -I"$RN/../lib/libmini" -c "$RN/../lib/libmini/mini.c" -o "$O/mini.o"
$CC -c "$RN/../lib/libmini/start.S" -o "$O/start.o"
$CC -I"$RN/../lib/libmini" $LD -o "$O/var_store.new" "$RN/../init/var_store.c" "$O/mini.o" "$O/start.o"
mv -f "$O/var_store.new" "$O/var_store"
ls -la "$O/var_store"
file -b "$O/var_store" | cut -c1-140
