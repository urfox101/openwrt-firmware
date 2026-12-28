#!/bin/sh
# Assemble an image with the official ImageBuilder of OpenWrt.
# Usage: build.sh <ea0326gmp|re-cp-03> <imagebuilder directory> <output directory>
set -eu
here=$(cd "$(dirname "$0")" && pwd)
device=$1
ib=$(cd "$2" && pwd)
mkdir -p "$3"
out=$(cd "$3" && pwd)
case $device in
ea0326gmp) profile=nokia_ea0326gmp ;;
re-cp-03) profile=jdcloud_re-cp-03 ;;
*) echo "unknown device $device"; exit 1 ;;
esac

# Both lists: our packages above "--", those of OpenWrt below. No arguments of make may hold line breaks.
theirs() { for f in "$here/common/packages" "$here/devices/$device/packages"; do sed -e '1,/^--$/d' -e '/^#/d' "$f"; done; }
own=""
for f in "$here/common/packages" "$here/devices/$device/packages"; do
	own="$own $(sed -e '/^#/d' -e '/^--$/,$d' "$f")"
done

files=$ib/files
rm -rf "$files"
mkdir -p "$files/www" "$files/usr/share/ucode/luci"
for p in $own; do
	dir=$here/packages/$p
	[ -d "$dir" ] || { echo "missing $dir"; exit 1; }
	[ ! -d "$dir/htdocs" ] || cp -a "$dir/htdocs/." "$files/www/"
	[ ! -d "$dir/root" ] || cp -a "$dir/root/." "$files/"
	[ ! -d "$dir/ucode" ] || cp -a "$dir/ucode/." "$files/usr/share/ucode/luci/"
done
for d in etc lib usr; do cp -a "$here/common/$d" "$files/"; done
[ ! -d "$here/devices/$device/files" ] || cp -a "$here/devices/$device/files/." "$files/"
for d in etc/init.d etc/uci-defaults usr/sbin; do
	[ ! -d "$files/$d" ] || find "$files/$d" -type f -exec chmod 755 {} +
done

packages=$(echo $(theirs))
make -C "$ib" image PROFILE="$profile" FILES="$files" PACKAGES="$packages" EXTRA_IMAGE_NAME=stevenke
cp "$ib"/bin/targets/mediatek/filogic/*"$profile"* "$out/"

cd "$out"
missing=0
for p in $packages; do
	case $p in
	-*) ! grep -q "^${p#-} " ./*.manifest || { echo "::error::unwanted ${p#-}"; missing=1; } ;;
	*) grep -q "^$p " ./*.manifest || { echo "::error::missing $p"; missing=1; } ;;
	esac
done
[ "$missing" = 0 ]
test -s ./*squashfs-sysupgrade.itb
sha256sum -- * > SHA256SUMS
cat SHA256SUMS
