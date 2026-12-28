#pragma once
// Builds what is written to the driver.

#include <optional>

#include "driver_abi.hpp"
#include "mesh/radio.hpp"

namespace mesh::mtwifi {

[[nodiscard]] Bytes query(abi::Query what, std::uint32_t ifindex);

// Content of a BSS Transition Management Request frame after the token.
[[nodiscard]] Bytes btm_frame(const BtmRequest& request);
// Nullopt when there is nothing sensible to send.
[[nodiscard]] std::optional<Bytes> btm_command(const BtmRequest& request, std::uint32_t ifindex, std::uint8_t token);
[[nodiscard]] std::optional<Bytes> beacon_command(const BeaconRequest& request);

// Values of the capability TLVs after the radio id.
[[nodiscard]] Bytes ht_caps(ByteView driver);
[[nodiscard]] Bytes vht_caps(ByteView driver);
[[nodiscard]] Bytes he_caps(ByteView driver);
[[nodiscard]] std::vector<OperatingClass> operating_classes(ByteView driver, std::int8_t eirp_dbm);

}  // namespace mesh::mtwifi
