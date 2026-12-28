#!/bin/sh
# Do the kernel patches apply? The same steps as the build, but within a minute.
# Usage: check-kernel.sh <prepared openwrt directory>
set -eu
src=$(cd "$1" && pwd)
series=$(sed -n 's/^KERNEL_PATCHVER:=//p' "$src/target/linux/mediatek/Makefile")
version=$series$(sed -n "s/^LINUX_VERSION-$series = //p" "$src/target/linux/generic/kernel-$series")
hash=$(sed -n "s/^LINUX_KERNEL_HASH-$version = //p" "$src/target/linux/generic/kernel-$series")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
file=$src/dl/linux-$version.tar.xz
mkdir -p "$src/dl"
[ -s "$file" ] || curl -sSfL --retry 3 -o "$file" "https://cdn.kernel.org/pub/linux/kernel/v${series%%.*}.x/linux-$version.tar.xz"
echo "$hash  $file" | sha256sum -c -
tar -xJf "$file" -C "$work"
k=$work/linux-$version
g=$src/target/linux/generic t=$src/target/linux/mediatek
for d in "$g/files" "$g/files-$series" "$t/files" "$t/files-$series"; do
	[ ! -d "$d" ] || cp -a "$d/." "$k/"
done
failed=0 count=0
for p in "$g/backport-$series"/*.patch "$g/pending-$series"/*.patch "$g/hack-$series"/*.patch "$t/patches-$series"/*.patch; do
	count=$((count + 1))
	out=$(patch -f -p1 -E --no-backup-if-mismatch -d "$k" -i "$p" 2>&1) || {
		failed=$((failed + 1))
		echo "::error::${p#"$src/target/linux/"} does not apply to $version"
		echo "$out" | grep -E 'FAILED|find file|malformed' | head -n 8
	}
done
echo "$count patches for Linux $version, $failed failed"
[ "$failed" = 0 ]
