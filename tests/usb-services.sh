#!/bin/sh
# Runs inside the root of an image, without procd and netifd: what do the services for the USB jack make of their settings?
# Changes the settings, so only for a copy or a finished image.
fail() { echo "failed: $*"; exit 1; }
is() { [ "$2" = "$3" ] || fail "$1: '$2' instead of '$3'"; echo "ok $1"; }
has() { case "$2" in *"$3"*) echo "ok $1" ;; *) fail "$1: '$2' without '$3'" ;; esac; }
mkdir -p /proc/sys/kernel /var/run /var/lock /tmp
[ -s /proc/mounts ] && fail "needs an empty /proc"
echo TX-AX6000 > /proc/sys/kernel/hostname
: > /proc/mounts
. /lib/functions.sh

# What a service would start
start() {
	(
		USE_PROCD='' command=''
		procd_open_instance() { :; }
		procd_close_instance() { echo "$command"; }
		procd_set_param() { [ "$1" != command ] || { shift; command=$*; }; }
		procd_append_param() { shift; command="$command $*"; }
		ubus() { return 1; }
		. "/etc/init.d/$1"
		BOOT=$2
		start_service
	)
}
for x in samba4 network firewall; do printf '#!/bin/sh\necho %s >> /tmp/reloads\n' "$x" > "/etc/init.d/$x"; chmod 755 "/etc/init.d/$x"; done
grep -q '^usb:' /etc/passwd || echo 'usb:x:1000:1000:usb:/var:/bin/false' >> /etc/passwd
grep -q '^usb:' /etc/group || echo 'usb:x:1000:' >> /etc/group

for s in ftp-share time-machine downloads mobile-net; do is "$s is off at first" "$(start $s 1)" ""; done

mkdir -p /mnt/usb/sda1
uci set ftp-share.main.enabled=1
is "FTP needs a password" "$(start ftp-share)" ""
echo 'correct horse' > /etc/ftp-share/password.new
ftp-share passwd /etc/ftp-share/password || fail "ftp-share passwd"
has "the hash" "$(cat /etc/ftp-share/password)" '$6$'
uci set ftp-share.main.read_only=1
is FTP "$(start ftp-share)" "/usr/sbin/ftp-share serve --root /mnt/usb --user usb --password-file /etc/ftp-share/password --port 21 --device br-lan --read-only"

uci set downloads.main.enabled=1
is "downloads need a disk" "$(start downloads)" ""
uci set downloads.main.disk='../etc'
is "but not any directory" "$(start downloads)" ""
uci set downloads.main.disk=sda1
uci set downloads.main.up_kb='1; reboot'
is downloads "$(start downloads)" "/usr/sbin/downloads serve --mount /mnt/usb/sda1 --state /etc/downloads --uid 1000 --gid 1000 --active 2 --down 0 --up 100"

uci set time-machine.main.enabled=1
uci set time-machine.main.disk=sda1
is "a backup needs the disk" "$(start time-machine)" ""
echo '/dev/sda1 /mnt/usb/sda1 ext4 rw,noatime 0 0' > /proc/mounts
is "Time Machine" "$(start time-machine)" "/usr/sbin/time-machine announce br-lan TX-AX6000 TimeMachine"
is "its share" "$(uci get samba4.timemachine.path) $(uci get samba4.timemachine.timemachine_maxsize) $(uci get samba4.@samba[0].macos)" "/mnt/usb/sda1/TimeMachine 500 1"
start time-machine > /dev/null
is "Samba is told once" "$(cat /tmp/reloads)" samba4
uci set time-machine.main.enabled=0
is "and off again" "$(start time-machine)$(uci -q get samba4.timemachine)" ""

uci set mobile-net.main.enabled=1
start mobile-net 1
is "mobile network" "$(uci get network.mobile.proto) $(uci get network.mobile.ip4table) $(uci get network.mobile_away.in)" "mobile 100 lan"
zone=$(uci show firewall | sed -n "s/\.name='wan'$//p")
has "behind the firewall" " $(uci get "$zone.network") " " mobile mobile_4 "
start mobile-net 1
is "not twice" "$(uci get "$zone.network" | tr ' ' '\n' | grep -c mobile)" 2
uci set mobile-net.main.enabled=0
start mobile-net 1
is "and gone" "$(uci -q get network.mobile)$(uci show network | grep -c mobile_)$(uci get "$zone.network" | grep -c mobile)" 00
cd /lib/netifd/proto || exit 1
has "the protocol" "$(./mobile.sh mobile dump)" '"name": "mobile"'
: > /proc/mounts
