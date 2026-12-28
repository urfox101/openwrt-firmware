#include "platform/uplink_setup.hpp"

#include <charconv>

#include "mesh/mtwifi.hpp"

namespace mesh::platform {
namespace {
std::string prefix(Band band) { return band == Band::ghz5 ? "5g " : "2g "; }
}  // namespace

bool usable_target(Band band, const UplinkTarget& target) {
	if (target.bssid.is_zero() || target.bssid.is_multicast() || op_class_20mhz(target.channel) == 0) return false;
	return (target.channel > 14) == (band == Band::ghz5);
}

std::string target_text(Band band, const UplinkTarget& target) { return prefix(band) + target.bssid.str() + " " + std::to_string(target.channel) + "\n"; }

std::optional<UplinkTarget> parse_target(std::string_view text, Band band) {
	constexpr std::size_t kMacLength{17};
	const std::string start{prefix(band)};
	if (!text.ends_with('\n')) return std::nullopt;
	text.remove_suffix(1);
	if (!text.starts_with(start) || text.size() < start.size() + kMacLength + 2) return std::nullopt;
	text.remove_prefix(start.size());
	const auto bssid = MacAddr::parse(text.substr(0, kMacLength));
	if (!bssid || text[kMacLength] != ' ') return std::nullopt;
	text.remove_prefix(kMacLength + 1);
	UplinkTarget target{*bssid, 0};
	const char* const end{text.data() + text.size()};
	const auto [rest, error] = std::from_chars(text.data(), end, target.channel);
	if (error != std::errc{} || rest != end || !usable_target(band, target)) return std::nullopt;
	return target;
}

UplinkSetup::UplinkSetup(Band band, const std::optional<SavedUplink>& saved) : band_{band} {
	if (!saved || saved->band != band) return;
	backhaul_ = saved->backhaul;
	target_ = saved->target;
}

void UplinkSetup::set_targets(const std::map<Band, UplinkTarget>& targets) {
	const auto found = targets.find(band_);
	if (found == targets.end() || !usable_target(band_, found->second) || told_ == found->second) return;
	told_ = found->second;
	if (target_ == told_) return;
	target_ = told_;
	written_ = false;
}

void UplinkSetup::follow(const std::optional<UplinkTarget>& configured) {
	if (!target_ || !configured || !usable_target(band_, *configured)) return;
	if (configured->bssid != target_->bssid && !same_unit(configured->bssid, target_->bssid)) return;
	if (written_) target_ = configured;
	written_ = target_ == configured;
}

std::optional<SavedUplink> UplinkSetup::wanted() const {
	if (!backhaul_ || !target_) return std::nullopt;
	return SavedUplink{band_, *backhaul_, *target_};
}

}  // namespace mesh::platform
