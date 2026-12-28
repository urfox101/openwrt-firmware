#!/bin/sh
# Put our changes on top of an unmodified OpenWrt source tree.
# Usage: prepare.sh <openwrt directory>
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src=$(cd "$1" && pwd)

# The kernel patches are for one series; a new one needs new directories.
want=$(cd "$here/files/target/linux/mediatek" && echo patches-*) want=${want#patches-}
have=$(sed -n 's/^KERNEL_PATCHVER:=//p' "$src/target/linux/mediatek/Makefile")
[ "$want" = "$have" ] || { echo "::error::OpenWrt uses kernel $have, our patches are for $want"; exit 1; }

for p in "$here"/patches/*.patch; do
	echo "${p##*/}"
	patch -d "$src" -p1 -f -s --no-backup-if-mismatch -i "$p" || { echo "::error::${p##*/} does not apply"; exit 1; }
done

# Only new files. If OpenWrt has one of them by now, somebody has to look.
clash=0
for f in $(cd "$here/files" && find . -type f); do
	[ ! -e "$src/$f" ] || { echo "::error::OpenWrt has its own $f"; clash=1; }
done
[ "$clash" = 0 ] || exit 1
cp -a "$here/files/." "$src/"
