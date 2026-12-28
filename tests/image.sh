#!/bin/sh
# Usage: tests/image.sh <root of the image> <device>. Runs its own ucode with qemu.
set -eu
root=$1 device=$2
here=$(cd "$(dirname "$0")/.." && pwd)
qemu=$(command -v qemu-aarch64-static)
uc() { "$qemu" -L "$root" -E LD_LIBRARY_PATH="$root/lib:$root/usr/lib" "$root/usr/bin/ucode" -L "$root/usr/lib/ucode/*.so" -L "$root/usr/share/ucode/*.uc" "$@"; }

uc "$here/tests/wifi_test.uc"
for t in "$here"/packages/*/tests/*_test.uc; do
	echo "== $t"
	uc "$t"
done
# Everything written in ucode has to compile with the modules that are in the image.
for f in "$root"/usr/sbin/*; do
	head -n1 "$f" 2>/dev/null | tr -d '\0' | grep -q ucode || continue
	echo "== $f"
	uc -c -o /dev/null "$f"
done

pages="home wifi map parental tailscale wireguard switch"
[ "$device" != ea0326gmp ] || pages="$pages mode mesh guest more adguard protect"
for p in $pages; do test -s "$root/www/luci-static/resources/view/routerpanel/$p.js" || { echo "missing $p"; exit 1; }; done
for f in "$root"/usr/share/luci/menu.d/*.json "$root"/usr/share/rpcd/acl.d/*.json; do python3 -m json.tool "$f" >/dev/null || { echo "$f"; exit 1; }; done
for s in netguard netguard-vpn panel-stats portvlan usteer; do
	find "$root/etc/rc.d" -name "S??$s" | grep -q . || { echo "$s is not enabled"; exit 1; }
done
test -x "$root/etc/uci-defaults/05-wifi-from-mtwifi"
for m in mt7915e wireguard tun; do find "$root/lib/modules" -name "$m.ko" | grep -q . || { echo "no $m"; exit 1; }; done
! find "$root/lib/modules" -name 'mt_wifi.ko' | grep -q .
