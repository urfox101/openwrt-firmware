#pragma once

#include "mesh/types.hpp"

namespace mesh::test {

inline const MacAddr kAbove{{0x02, 0xAB, 0, 0, 0, 1}};  // the unit the uplink leads to
inline const UplinkTarget kTarget{kAbove, 44};

// As on the device: both radios, the guest network and the repeater mode off.
inline constexpr const char* kWireless = R"(
config wifi-device 'MT7981_1_1'
	option type 'mtwifi'
	option phy 'ra0'
	option band '2g'
	option channel 'auto'

config wifi-iface 'default_MT7981_1_1'
	option device 'MT7981_1_1'
	option network 'lan'
	option mode 'ap'
	option ssid 'Home'
	option encryption 'psk2+ccmp'
	option key 'password1'
	option macfilter 'deny'

config wifi-device 'MT7981_1_2'
	option type 'mtwifi'
	option phy 'rax0'
	option band '5g'
	option channel '36'

config wifi-iface 'default_MT7981_1_2'
	option device 'MT7981_1_2'
	option network 'lan'
	option mode 'ap'
	option ssid 'Home'
	option encryption 'psk2+ccmp'
	option key 'password1'

config wifi-iface 'guest_MT7981_1_1'
	option device 'MT7981_1_1'
	option network 'guest'
	option mode 'ap'
	option ssid 'Guest'
	option encryption 'psk2'
	option key 'guestguest'

config wifi-iface 'repeater'
	option device 'MT7981_1_2'
	option mode 'sta'
	option ssid 'Elsewhere'
	option encryption 'psk2'
	option key 'elsewhere1'
	option disabled '1'
)";

inline constexpr const char* kRadio2{"MT7981_1_1"};
inline constexpr const char* kRadio5{"MT7981_1_2"};

}  // namespace mesh::test
