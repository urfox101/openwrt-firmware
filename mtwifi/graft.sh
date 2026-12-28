#!/bin/sh
# Give the official ImageBuilder our kernel and its modules.
# Usage: graft.sh <imagebuilder directory> <output of build-kernel.sh>
set -eu
ib=$(cd "$1" && pwd)
new=$(cd "$2" && pwd)
linux=$(echo "$ib"/build_dir/target-*/linux-mediatek_filogic)
[ -d "$linux" ] || { echo "no kernel in $ib"; exit 1; }
version=$(cat "$new/kernel/version")
old=$(sed -n 's/^KERNEL_VERSION:=//p' "$ib/include/version.mk")
[ "${version%%~*}" = "${old%%~*}" ] || { echo "::error::our kernel is $version, the one of the ImageBuilder $old"; exit 1; }

# Nothing of the official kernel may stay, or an image could mix both.
rm -f "$linux"/Image* "$linux"/vmlinux* "$linux"/*-kernel.bin "$linux"/image-*.dtb
cp "$new"/kernel/Image "$new"/kernel/*.dtb "$new"/kernel/*-kernel.bin "$linux/"
cp "$new/kernel/config" "$(echo "$linux"/linux-[0-9]*)/.config"
rm -f "$ib"/packages/kernel-*.apk "$ib"/packages/kmod-*.apk "$ib"/packages/packages.adb
cp "$new"/packages/*.apk "$ib/packages/"

hash=${version#*~} hash=${hash%-r*}
oldhash=${old#*~} oldhash=${oldhash%-r*}
sed -i "s/$oldhash/$hash/g" "$ib/include/version.mk" "$ib/include/kernel.mk"
grep -q "$hash" "$ib/include/version.mk"
# The official modules do not fit this kernel.
sed -i '/\/kmods\//d' "$ib/repositories"
echo "kernel $old -> $version"
