#!/bin/sh
# Usage: tests/image.sh <root of the image> <device> <variant>. Runs its own ucode with qemu.
set -eu
root=$1 device=$2 variant=$3
here=$(cd "$(dirname "$0")/.." && pwd)
# In a chroot, so files are written and read again at the same place. The image is finished by now.
sudo cp "$(command -v qemu-aarch64-static)" "$root/qemu"
sudo mkdir -p "$root/t" "$root/tmp" "$root/dev"
sudo cp -r "$here/tests" "$here/packages" "$root/t/"
[ -e "$root/dev/null" ] || sudo mknod -m 666 "$root/dev/null" c 1 3
uc() { sudo chroot "$root" /qemu /usr/bin/ucode "$@"; }

uc /t/tests/wifi_test.uc
test -x "$root/etc/uci-defaults/05-wifi-driver"
test -x "$root/etc/uci-defaults/16-odhcpd-prefixes"
grep -qx "/etc/odhcpd-piodir/" "$root/lib/upgrade/keep.d/openwrt-firmware"
# 99-page-version runs on the first start and can only use what is in the image.
test -x "$root/etc/uci-defaults/99-page-version"
for x in find sort xargs sha256sum cut touch; do
	[ -n "$(find "$root/bin" "$root/usr/bin" -name "$x")" ] || { echo "no $x for 99-page-version"; exit 1; }
done
test -f "$root/lib/apk/db/installed"
for t in "$here"/packages/*/tests/*_test.uc; do
	p=${t#"$here"/packages/} p=${p%%/*}
	[ "$device" = ea0326gmp ] || [ "$p" != luci-app-ea0326gmp-router ] || continue
	[ "$device" = re-cp-03 ] || [ "$p" != luci-app-routerfilter ] || continue
	echo "== $p"
	sudo rm -rf "$root/tmp/case" && sudo mkdir "$root/tmp/case"
	uc "/t/${t#"$here"/}" /tmp/case
done
# nft itself has the last word on the rules.
for x in nft vpn forced plain inspected chat; do
	uc -L /t/packages/luci-app-parental/root/usr/share/ucode /t/packages/luci-app-parental/tests/logic_test.uc $x > /tmp/rules.nft
	sudo nft -c -f /tmp/rules.nft || { echo "rules $x"; exit 1; }
done
for x in cone symmetric restricted; do
	uc -L /t/packages/luci-app-routerpanel-home/root/usr/share/ucode /t/packages/luci-app-routerpanel-home/tests/nat_test.uc $x > /tmp/nat.nft
	sudo nft -c -f /tmp/nat.nft || { echo "NAT rules $x"; exit 1; }
done
if [ "$variant" = mtwifi ]; then
	uc -L /t/packages/luci-app-parental/root/usr/share/ucode /t/packages/luci-app-parental/tests/logic_test.uc chat > /tmp/chat.nft
	uc -L /t/packages/luci-app-parental/root/usr/share/ucode /t/packages/luci-app-parental/tests/logic_test.uc apps > /tmp/chat.apps
	cmake -S "$here/mtwifi/files/package/own/appguard" -B /tmp/appguard -DAPPGUARD_TESTS=OFF > /dev/null
	cmake --build /tmp/appguard
	sudo sh "$here/tests/appguard.sh" /tmp/appguard/appguard /tmp/chat.nft /tmp/chat.apps
fi
# Everything written in ucode has to compile with the modules that are in the image.
for f in "$root"/usr/sbin/*; do
	head -n1 "$f" 2>/dev/null | tr -d '\0' | grep -q ucode || continue
	echo "== $f"
	uc -c -o /tmp/compiled "${f#"$root"}"
done

pages="home wifi map parental tailscale wireguard switch"
[ "$device" != re-cp-03 ] || pages="$pages filter"
services="netguard netguard-vpn panel-nat panel-stats portvlan"
modules="wireguard tun"
[ "$device" != ea0326gmp ] || pages="$pages mode guest more adguard protect"
case $variant in
mt76)
	services="$services usteer" modules="$modules mt7915e" foreign=mt_wifi
	[ "$device" != ea0326gmp ] || pages="$pages mesh"
	;;
mtwifi)
	pages="$pages easymesh channels" foreign=mt7915e
	services="$services meshd mtk_smp turboacc portcheck"
	[ "$device" = tuf-ax6000 ] || services="$services wan-detect"
	if [ "$device" = tuf-ax6000 ]; then
		pages="$pages ftp timemachine downloads mobile"
		services="$services ftp-share time-machine downloads mobile-net"
		modules="$modules cdc_ether rndis_host cdc_ncm cdc_mbim"
		for f in ftp-share time-machine downloads mobile-net; do
			# Without arguments they only explain themselves, but have to be able to start.
			sudo chroot "$root" /qemu "/usr/sbin/$f" 2>&1 | grep -q "^usage: $f" || { echo "$f does not start"; exit 1; }
		done
		sudo test -x "$root/lib/netifd/proto/mobile.sh" -a -x "$root/lib/netifd/mobile-net-event" -a -x "$root/usr/bin/curl"
		sudo chroot "$root" /qemu /bin/busybox sh /t/tests/usb-services.sh
	fi
	modules="$modules mt_wifi mtk_warp mtk_warp_proxy conninfra mtkhnat nfnetlink_queue nft_queue"
	[ "$device" != ea0326gmp ] || { pages="$pages repeater"; services="$services repeater-link"; }
	# netifd asks the driver for its options with this; an endless loop here means no Wi-Fi at all.
	sudo timeout 60 chroot "$root" /qemu /usr/bin/ucode /lib/netifd/wireless/mtwifi.sh mtwifi dump | python3 -c '
import json, sys
d = json.load(sys.stdin)
assert d["name"] == "mtwifi" and d["device"] and d["iface"], d'
	for f in /usr/sbin/meshd /usr/sbin/switch /usr/sbin/iwpriv /usr/sbin/appguard; do test -x "$root$f" || { echo "no $f"; exit 1; }; done
	# Without this, uploads through the NAT engine stall.
	grep -qx "net.netfilter.nf_conntrack_tcp_be_liberal=1" "$root/etc/sysctl.d/20-hnat-conntrack.conf" || { echo "no sysctl for HNAT"; exit 1; }
	# Every module has to be made for the one kernel of the image.
	test "$(ls "$root/lib/modules" | wc -l)" = 1
	;;
esac
for p in $pages; do test -s "$root/www/luci-static/resources/view/routerpanel/$p.js" || { echo "missing $p"; exit 1; }; done
for f in "$root"/usr/share/luci/menu.d/*.json "$root"/usr/share/rpcd/acl.d/*.json; do python3 -m json.tool "$f" >/dev/null || { echo "$f"; exit 1; }; done
if [ "$device" = re-cp-03 ]; then uc -c -o /tmp/compiled /usr/share/rpcd/ucode/luci.panelfilter; fi
for s in $services; do
	find "$root/etc/rc.d" -name "S??$s" | grep -q . || { echo "$s is not enabled"; exit 1; }
done
if [ "$device" = re-cp-03 ]; then
	modules="$modules nf_nat_ftp pppoe"
	test -x "$root/usr/sbin/pppd"
	# Saving its page reloads the bouncer, which would leave the list of blocked addresses empty.
	test -x "$root/usr/bin/cs-firewall-bouncer"
	sudo chroot "$root" /qemu /bin/busybox sh /etc/uci-defaults/50-crowdsec
	sudo chroot "$root" /qemu /bin/busybox sh -n /etc/init.d/crowdsec-firewall-bouncer
	tail -n 3 "$root/etc/init.d/crowdsec-firewall-bouncer" | grep -q restart
fi
if [ "$device" = tuf-ax6000 ]; then
	modules="$modules xhci-mtk-hcd usb-storage uas usblp vfat exfat ntfs3 nls_utf8"
	for x in usr/sbin/usb-disk usr/sbin/smbd usr/bin/smbpasswd sbin/block; do
		sudo test -x "$root/$x" || { echo "no $x"; exit 1; }
	done
	for s in usb-disk samba4; do
		find "$root/etc/rc.d" -name "S??$s" | grep -q . || { echo "$s is not enabled"; exit 1; }
	done
fi
for m in $modules; do find "$root/lib/modules" -name "$m.ko" | grep -q . || { echo "no $m"; exit 1; }; done
! find "$root/lib/modules" -name "$foreign.ko" | grep -q .
