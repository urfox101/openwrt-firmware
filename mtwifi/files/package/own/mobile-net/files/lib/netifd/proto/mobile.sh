#!/bin/sh
# The protocol "mobile" of netifd. The settings are in /etc/config/mobile-net.
[ -n "$INCLUDE_ONLY" ] || {
	. /lib/functions.sh
	. ../netifd-proto.sh
	init_proto "$@"
}

proto_mobile_init_config() {
	no_device=1
	available=1
	proto_config_add_defaults
}

proto_mobile_setup() {
	local interface="$1" modem kind device control ip4table
	modem=$(/usr/sbin/mobile-net first)
	read -r kind device control <<-EOF
		$modem
	EOF
	case "$kind" in
	net)
		# The stick or phone is a router itself and hands out an address.
		ip link set dev "$device" up
		proto_init_update "$device" 1
		proto_send_update "$interface"
		ip4table=$(uci -q get "network.$interface.ip4table")
		json_init
		json_add_string name "${interface}_4"
		json_add_string device "@$interface"
		json_add_string proto dhcp
		proto_add_dynamic_defaults
		[ -z "$ip4table" ] || json_add_string ip4table "$ip4table"
		json_add_boolean peerdns 0
		json_close_object
		ubus call network add_dynamic "$(json_dump)"
		;;
	mbim)
		export INTERFACE="$interface"
		export MOBILE_APN="$(uci -q get mobile-net.main.apn)"
		export MOBILE_USER="$(uci -q get mobile-net.main.user)"
		export MOBILE_PASSWORD="$(uci -q get mobile-net.main.password)"
		export MOBILE_AUTH="$(uci -q get mobile-net.main.auth)"
		export MOBILE_PIN="$(uci -q get mobile-net.main.pin)"
		export MOBILE_ROAMING="$(uci -q get mobile-net.main.roaming)"
		proto_run_command "$interface" /usr/sbin/mobile-net connect "$control" "$device" /lib/netifd/mobile-net-event /var/run/mobile-net.json
		;;
	*)
		# hotplug.d/net/30-mobile-net tries again when one is plugged in.
		proto_notify_error "$interface" NO_DEVICE
		proto_block_restart "$interface"
		return 1
		;;
	esac
}

proto_mobile_teardown() {
	proto_kill_command "$1"
}

[ -n "$INCLUDE_ONLY" ] || add_protocol mobile
