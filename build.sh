#!/bin/sh
# Assemble an image with the official ImageBuilder of OpenWrt.
# Usage: build.sh <ea0326gmp|re-cp-03|tuf-ax6000> <mtwifi|mt76> <imagebuilder directory> <output directory>
# mtwifi needs an ImageBuilder that went through mtwifi/graft.sh.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
device=$1
variant=$2
ib=$(cd "$3" && pwd)
mkdir -p "$4"
out=$(cd "$4" && pwd)
case $device in
ea0326gmp) profile=nokia_ea0326gmp ;;
tuf-ax6000) profile=asus_tuf-ax6000 ;;
re-cp-03) profile=jdcloud_re-cp-03 ;;
*) echo "unknown device $device"; exit 1 ;;
esac

[ -d "$here/variants/$variant" ] || { echo "unknown variant $variant"; exit 1; }

# In each list our packages are above "--", those of OpenWrt below. No arguments of make may hold line breaks.
lists="$here/common/packages $here/devices/$device/packages $here/variants/$variant/packages"
[ ! -f "$here/variants/$variant/$device.packages" ] || lists="$lists $here/variants/$variant/$device.packages"
own="" packages=""
for f in $lists; do
	own="$own $(sed -e '/^#/d' -e '/^--$/,$d' "$f")"
	packages="$packages $(awk '/^--$/ { packages=1; next } packages && !/^#/' "$f")"
done
packages=$(echo $packages)
disabled=$(cat "$here/variants/$variant/disabled-services" 2>/dev/null || true)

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
cp -a "$here/variants/$variant/files/." "$files/"
[ ! -d "$here/devices/$device/files" ] || cp -a "$here/devices/$device/files/." "$files/"
for d in etc/init.d etc/uci-defaults usr/sbin; do
	[ ! -d "$files/$d" ] || find "$files/$d" -type f -exec chmod 755 {} +
done

make -C "$ib" image PROFILE="$profile" FILES="$files" PACKAGES="$packages" DISABLED_SERVICES="$disabled" EXTRA_IMAGE_NAME="stevenke-$variant"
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
test -s ./*squashfs-sysupgrade.itb || test -s ./*squashfs-sysupgrade.bin
sha256sum -- * > SHA256SUMS
cat SHA256SUMS
