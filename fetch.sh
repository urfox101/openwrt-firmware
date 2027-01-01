#!/bin/sh
# Download a file of an OpenWrt release and check it. Goes on where a stalled download stopped, if need be at a mirror.
# Usage: fetch.sh <version> <pattern of the file name>. Prints the name.
set -eu
dir=releases/$1/targets/mediatek/filogic
official=${OPENWRT_SITE:-https://downloads.openwrt.org}
mirrors=${OPENWRT_MIRRORS:-https://ftp.snt.utwente.nl/pub/software/openwrt https://mirrors.tuna.tsinghua.edu.cn/openwrt}
get() { curl -fsSL --connect-timeout 20 --speed-limit 200000 --speed-time "${STALL:-30}" "$@" >&2; }

# The checksums only ever come from OpenWrt itself.
for try in 1 2 3 4 5; do
	curl -fsSL --connect-timeout 20 --max-time 60 -o sha256sums "$official/$dir/sha256sums" && break
	[ "$try" != 5 ] || exit 1
	sleep "${PAUSE:-10}"
done
name=$(sed -n "s/^[0-9a-f]* \*\($2\)\$/\1/p" sha256sums)
[ "$(echo "$name" | wc -w)" = 1 ] || { echo "::error::no single file $2" >&2; exit 1; }

for site in $official $official $official $mirrors $official; do
	get -C - -o "$name" "$site/$dir/$name" || { echo "$site stopped, going on" >&2; sleep "${PAUSE:-10}"; continue; }
	grep -F " *$name" sha256sums | sha256sum -c - >&2 && { echo "$name"; exit 0; }
	rm -f "$name"  # all there but wrong, so start again
done
echo "::error::could not download $name" >&2
exit 1
