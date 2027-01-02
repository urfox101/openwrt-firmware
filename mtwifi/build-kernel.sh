#!/bin/sh
# Compile the kernel, its modules and the few programs that need them. Everything else comes from OpenWrt.
# Usage: build-kernel.sh <prepared openwrt directory> <device> <toolchain directory> <output directory>
# With ONLY="own/meshd ..." (from config/directories) only the packages of these directories, and no kernel image.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src=$(cd "$1" && pwd)
device=$2
toolchain=$(cd "$3" && pwd)
mkdir -p "$4"
out=$(cd "$4" && pwd)
case $device in
ea0326gmp) profile=nokia_ea0326gmp ;;
tuf-ax6000) profile=asus_tuf-ax6000 ;;
re-cp-03) profile=jdcloud_re-cp-03 ;;
*) echo "unknown device $device"; exit 1 ;;
esac
list() { sed -e '/^#/d' "$here/config/$1" | tr '\n' ' '; }
modules=$(list modules)
[ ! -f "$here/config/modules-$device" ] || modules="$modules $(list "modules-$device")"
programs=$(list programs)
[ ! -f "$here/config/programs-$device" ] || programs="$programs $(list "programs-$device")"
dirs=$(list directories)
[ ! -f "$here/config/directories-$device" ] || dirs="$dirs $(list "directories-$device")"
only=${ONLY:-}
if [ -n "$only" ]; then
	set -f
	for d in $only; do
		case " $dirs " in *" $d "*) ;; *) echo "::error::$d is not in config/directories"; exit 1 ;; esac
	done
	set +f
	dirs="kernel/linux $only"  # the other packages depend on its modules
fi

driver_settings=$(sed -n '/^CONFIG_/p; /^# CONFIG_.* is not set$/p' "$here/config/driver" "$here/config/driver-$device")

cd "$src"
jobs=$(nproc)
# Goes on after an error, so one run shows all of them. The log is only printed when something is wrong.
build() {
	make -j"$jobs" -k V=s "$@" > build.log 2>&1 && return 0
	echo "::endgroup::"
	grep -nE '(error|undefined reference|No rule to make|modpost: ".*" |\*\*\* |\(NEW\)|Error in reading).*' build.log | grep -vE ' -Werror|-error|ignored|error\.[cho]|not remade' | sort -u -t: -k2 | head -n 60 | cut -c 1-300
	echo "--- end of the log"
	tail -n 40 build.log | cut -c 1-300
	echo "::error::make $* failed"
	return 1
}

rm -f .config
./scripts/ext-toolchain.sh --toolchain "$toolchain" --overwrite-config --config mediatek/filogic
{
	echo "CONFIG_TARGET_mediatek_filogic_DEVICE_$profile=y"
	# Without this one the next ones are ignored.
	echo "CONFIG_DEVEL=y"
	echo "CONFIG_CCACHE=y"
	echo "CONFIG_CCACHE_DIR=\"${CCACHE_DIR:-}\""
	# Decides by the content of files and not by their time whether the tools from the cache are current.
	echo "CONFIG_AUTOREMOVE=y"
	printf '%s\n' "$driver_settings"
	for p in $modules $programs; do echo "CONFIG_PACKAGE_$p=m"; done
} >> .config
make defconfig
missing=0 failed=0
for p in $modules $programs; do
	grep -Eq "^CONFIG_PACKAGE_$p=[my]" .config || { echo "::error::$p cannot be selected"; missing=1; }
done
while IFS= read -r o; do
	grep -qxF "$o" .config || { echo "::error::$o was not taken"; missing=1; }
done <<EOF
$driver_settings
EOF
# Catch defaults enabled by Kconfig but missing from the board profile.
driver_keys='CONFIG_(MTK_|CONNINFRA_|WARP_|WED_|(first|second|third)_card)'
expected=$(printf '%s\n' "$driver_settings" | grep '^CONFIG_' | LC_ALL=C sort)
actual=$(grep -E "^$driver_keys" .config | LC_ALL=C sort)
if [ "$actual" != "$expected" ]; then
	echo "::error::unexpected effective MediaTek driver options"
	printf '%s\n' "$actual"
	missing=1
fi
grep -E 'CONFIG_MTK_(DBDC_MODE|DEFAULT_5G_PROFILE|MULTI_PROFILE_SUPPORT|BAND_STEERING|MAC_REPEATER_SUPPORT|PCIE_ASPM_DYM_CTRL_SUPPORT|SNIFFER_RADIOTAP_SUPPORT)[ =]' .config
for o in CCACHE AUTOREMOVE; do
	grep -qx "CONFIG_$o=y" .config || { echo "::error::CONFIG_$o was not taken"; missing=1; }
done
[ "$missing" = 0 ] || exit 1

echo "::group::Tools"; build tools/install || exit 1; touch .tools-ready; echo "::endgroup::"
echo "::group::Toolchain"; build toolchain/install || exit 1; echo "::endgroup::"
echo "::group::Kernel modules"; build target/compile || exit 1; echo "::endgroup::"
grep -H "CONFIG_KERNEL_WERROR\|CONFIG_WERROR" .config build_dir/target-*/linux-mediatek_filogic/linux-[0-9]*/.config || true
# One that fails does not keep the others from showing their errors.
for d in $dirs; do
	echo "::group::$d"
	build "package/$d/compile" || { failed=1; cp build.log "build-$(echo "$d" | tr / -).log"; }
	echo "::endgroup::"
done
[ "$failed" = 0 ] || exit 1
if [ -n "$only" ]; then
	rm -rf "${out:?}"/*
	for d in $only; do
		for p in $(sed -n -e 's/^define Package\/\([A-Za-z0-9_.-]*\)$/\1/p' -e 's/^define KernelPackage\/\([A-Za-z0-9_.-]*\)$/kmod-\1/p' "package/$d/Makefile"); do
			find bin -name "$p-[0-9]*.apk" -exec cp {} "$out/" \;
		done
	done
	cp staging_dir/target-*/kernel.version "$out/kernel.version"
	(cd "$out" && sha256sum -- *.apk > SHA256SUMS && cat kernel.version SHA256SUMS)
	exit 0
fi
echo "::group::Kernel image"
linux=$(echo "$src"/build_dir/target-*/linux-mediatek_filogic)
version=$(echo "$linux"/linux-[0-9]*)
PATH="$src/staging_dir/host/bin:$PATH" make -C target/linux/mediatek TOPDIR="$src" INCLUDE_DIR="$src/include" TARGET_BUILD=1 "$version/.image"
make target/linux/dtb
echo "::endgroup::"

rm -rf "${out:?}"/*
mkdir -p "$out/kernel/dts" "$out/packages"
cp "$linux/Image" "$linux"/image-*.dtb "$out/kernel/"
case $device in
tuf-ax6000)
	# The boot loader of ASUS wants a FIT image with the device tree; the recipe is the one of OpenWrt.
	make -C target/linux/mediatek/image TOPDIR="$src" INCLUDE_DIR="$src/include" TARGET_BUILD= "$linux/$profile-kernel.bin"
	[ "$(od -An -tx1 -N4 "$linux/$profile-kernel.bin" | tr -d ' ')" = d00dfeed ] || { echo "::error::the kernel is no FIT image"; exit 1; }
	cp "$linux/$profile-kernel.bin" "$out/kernel/"
	;;
*)
	# The same as "kernel-bin | gzip", the recipe of these devices.
	gzip -9nc "$linux/Image" > "$out/kernel/$profile-kernel.bin"
	;;
esac
cp "$version/.config" "$out/kernel/config"
grep -E "^(# )?$driver_keys" .config > "$out/kernel/mtwifi.config"
cp staging_dir/target-*/kernel.version "$out/kernel/version"
for p in $modules $programs; do
	f=$(find bin -name "${p}-[0-9]*.apk" -o -name "${p}[0-9]*-[0-9]*.apk")
	[ -n "$f" ] || { echo "::error::no package $p"; missing=1; }
done
[ "$missing" = 0 ] || exit 1
# Whatever was compiled on the way and exists at OpenWrt too is not needed.
find bin -name 'kernel-[0-9]*.apk' -exec cp {} "$out/packages/" \;
find bin -name 'kmod-*.apk' -exec cp {} "$out/packages/" \;
for p in $programs; do find bin \( -name "${p}-[0-9]*.apk" -o -name "${p}[0-9]*-[0-9]*.apk" \) -exec cp {} "$out/packages/" \;; done
ls -la "$out/kernel" "$out/packages"
