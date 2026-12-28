#pragma once
// One filled-in example of every TLV, for the tests that treat all alike.

#include "mesh/tlv.hpp"

namespace samples {
using namespace mesh;
using namespace mesh::tlv;

constexpr MacAddr mac(std::uint8_t last) { return MacAddr{{0x02, 0x11, 0x22, 0x33, 0x44, last}}; }

inline Bytes beacon_element(std::uint8_t rcpi = 120) {
	Writer w;
	w.u8(39).u8(29).u8(1).u8(0).u8(5).u8(115).u8(36).u32(1).u32(2).u16(50).u8(0).u8(rcpi).u8(255).mac(mac(9)).u8(0).u32(7);
	return w.take();
}

// Calls visit(name, value) with a value of each type.
template <class Visit>
void each(Visit visit) {
	visit("AlMac", AlMac{mac(1)});
	visit("InterfaceMac", InterfaceMac{mac(2)});
	visit("DeviceInformation", DeviceInformation{mac(1), {{mac(2), 0x0001, {}}, {mac(3), 0x0108, {2, 0x11, 0x22, 0x33, 0x44, 3, 0, 2, 42, 0}}}});
	visit("BridgingCapability", BridgingCapability{{{mac(2), mac(3)}, {mac(4)}, {}}});
	visit("Non1905Neighbors", Non1905Neighbors{mac(2), {mac(5), mac(6)}});
	visit("Neighbors1905", Neighbors1905{mac(2), {{mac(7), true}, {mac(8), false}}});
	visit("LinkMetricQuery", LinkMetricQuery{mac(7), 1});
	visit("LinkMetricQuery all", LinkMetricQuery{std::nullopt, 2});
	visit("TxLinkMetric", TxLinkMetric{mac(1), mac(7), {{mac(2), mac(9), 0x0001, true, 3, 4000000000U, 940, 100, 1000}}});
	visit("RxLinkMetric", RxLinkMetric{mac(1), mac(7), {{mac(2), mac(9), 0x0108, 3, 70000, 45}, {mac(3), mac(9), 1, 0, 1, 0xFF}}});
	visit("LinkMetricResult", LinkMetricResult{1});
	visit("SearchedRole", SearchedRole{0});
	visit("SearchedBand", SearchedBand{1});
	visit("SupportedRole", SupportedRole{0});
	visit("SupportedBand", SupportedBand{1});
	visit("Wsc", Wsc{{0x10, 0x4A, 0, 1, 0x10}});
	visit("SupportedService", SupportedService{true, true});
	visit("SearchedService", SearchedService{true});
	visit("RadioId", RadioId{mac(3)});
	visit("OperationalBss", OperationalBss{{{mac(3), {{mac(4), "home"}, {mac(5), ""}}}, {mac(6), {}}}});
	visit("AssociatedClients", AssociatedClients{{{mac(4), {{mac(20), 5}, {mac(21), 0xFFFF}}}, {mac(5), {}}}});
	visit("RadioBasicCapabilities", RadioBasicCapabilities{mac(3), 4, {{81, 20, {}}, {118, -3, {52, 56}}}});
	visit("HtCapabilities", HtCapabilities{mac(3), {0x5E}});
	visit("VhtCapabilities", VhtCapabilities{mac(3), {0xFF, 0xFA, 0xFF, 0xFA, 0x26, 0x30}});
	visit("HeCapabilities", HeCapabilities{mac(3), {4, 0xFF, 0xFA, 0xFF, 0xFA, 0x24, 0xC0}});
	visit("SteeringPolicy", SteeringPolicy{{mac(20)}, {mac(21), mac(22)}, {{mac(3), 0, 200, 70}}});
	visit("MetricReportingPolicy", MetricReportingPolicy{10, {{mac(3), 70, 4, 100, true, false}, {mac(4), 60, 4, 100, false, true}}});
	visit("ChannelPreference", ChannelPreference{mac(3), {{115, {}, 14, 0}, {121, {100, 104}, 0, 7}}});
	visit("TransmitPowerLimit", TransmitPowerLimit{mac(3), -1});
	visit("ChannelSelectionResponse", ChannelSelectionResponse{mac(3), 2});
	visit("OperatingChannelReport", OperatingChannelReport{mac(3), {{115, 36}, {128, 42}}, 23});
	visit("ClientInfo", ClientInfo{mac(4), mac(20)});
	visit("ClientCapability", ClientCapability{true, {1, 2, 3}});
	visit("ClientAssociationEvent", ClientAssociationEvent{mac(20), mac(4), true});
	visit("ApMetricQuery", ApMetricQuery{{mac(4), mac(5)}});
	visit("ApMetrics", ApMetrics{mac(4), 77, 300, {0xC0, 1, 2, 3, 4, 5, 6}});
	visit("StationMac", StationMac{mac(20)});
	visit("StationLinkMetrics", StationLinkMetrics{mac(20), {{mac(4), 1000, 866, 433, 120}}});
	visit("BeaconMetricsQuery", BeaconMetricsQuery{mac(20), 115, 255, mac(9), 1, "home", {{115, {36, 40}}, {81, {}}}, {0, 11}});
	visit("BeaconMetricsResponse", BeaconMetricsResponse{mac(20), 0, {beacon_element(), {39, 0}}});
	visit("SteeringRequest", SteeringRequest{mac(4), true, false, true, 5, 100, {mac(20)}, {{mac(9), 115, 36}}});
	visit("SteeringBtmReport", SteeringBtmReport{mac(4), mac(20), 0, mac(9)});
	visit("SteeringBtmReport refused", SteeringBtmReport{mac(4), mac(20), 6, std::nullopt});
	visit("AssociationControl", AssociationControl{mac(4), false, 30, {mac(20)}});
	visit("ApCapability", ApCapability{true, false, true});
	visit("StationTrafficStats", StationTrafficStats{mac(20), 1, 2, 3, 4, 5, 6, 0xFFFFFFFF});
	visit("ErrorCode", ErrorCode{2, mac(20)});
}

}  // namespace samples
