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

# Without one of these quirks a board boots, but its LAN ports may receive nothing.
root=$(cd "$(dirname "$0")/.." && pwd)
for d in "$root"/devices/*/; do
	d=$(basename "$d")
	grep -q "of_machine_is_compatible(\"[a-z]*,$d\")" "$root/mtwifi/files/target/linux/mediatek/patches-$series"/999-*polarity*.patch || { echo "::error::no polarity of the switch for $d"; failed=1; }
done

# An option without a value makes the build stop and ask. Those of our patches need one.
here=$(cd "$(dirname "$0")" && pwd)/files/target/linux
for o in $({
	sed -n 's/^+[[:space:]]*\(menu\)\{0,1\}config \([A-Z0-9_a-z]*\)$/\2/p' "$here"/*/*-"$series"/*.patch
	find "$here" -name Kconfig -exec sed -n 's/^[[:space:]]*\(menu\)\{0,1\}config \([A-Z0-9_a-z]*\)$/\2/p' {} +
} | sort -u); do
	grep -qE "CONFIG_${o}[ =]" "$g/config-$series" "$t/filogic/config-$series" || { echo "::error::no value for CONFIG_$o"; failed=1; }
done
[ "$failed" = 0 ]
