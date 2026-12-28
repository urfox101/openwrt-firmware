#include "mesh/cmdu.hpp"

#include <algorithm>
#include <chrono>

#include "codec.hpp"

namespace mesh {
namespace {

constexpr std::size_t kHeaderSize{8};
constexpr std::size_t kMaxContent{kMaxCmduSize - kHeaderSize};
constexpr std::size_t kMaxMessage{std::size_t{64} * 1024};
constexpr std::size_t kMaxPartials{16};
constexpr std::size_t kMinEthernetPayload{46};  // shorter ones are padded
constexpr std::chrono::seconds kPartialLifetime{1};
constexpr std::uint8_t kLastFragment{0x80};
constexpr std::uint8_t kRelay{0x40};
constexpr std::array<std::uint8_t, 3> kEndOfMessage{0, 0, 0};

// `borders`: where fragments that may be padded end inside `content`. Only those:
// in a long one the same zeros are an end of message cut in two.
std::optional<std::vector<Tlv>> parse_tlvs(ByteView content, std::span<const std::size_t> borders) {
	Reader in{content};
	std::vector<Tlv> tlvs;
	while (true) {
		const std::size_t at = content.size() - in.remaining();
		while (!borders.empty() && borders.front() <= at) borders = borders.subspan(1);
		if (!borders.empty() && content[at] == 0) {
			// The end cannot come before the last fragment, so this is padding.
			const auto padding = in.bytes(borders.front() - at);
			if (std::ranges::any_of(padding, [](std::uint8_t octet) { return octet != 0; })) return std::nullopt;
			continue;
		}
		const auto type = in.u8();
		const auto length = in.u16();
		const auto value = in.bytes(length);
		if (!in.ok()) return std::nullopt;
		if (type == 0) {
			// All zeros: the rest is Ethernet padding.
			if (length != 0) return std::nullopt;
			return tlvs;
		}
		tlvs.push_back(Tlv{type, codec::to_bytes(value)});
	}
}

}  // namespace

std::vector<Bytes> encode(const Cmdu& cmdu, bool relay) {
	std::vector<Bytes> contents(1);
	std::size_t total{0};
	const auto append = [&](ByteView piece) {
		total += piece.size();
		if (contents.back().size() + piece.size() > kMaxContent && !contents.back().empty()) contents.emplace_back();
		while (piece.size() > kMaxContent) {
			contents.back().assign(piece.begin(), piece.begin() + kMaxContent);
			contents.emplace_back();
			piece = piece.subspan(kMaxContent);
		}
		contents.back().insert(contents.back().end(), piece.begin(), piece.end());
	};
	for (const auto& tlv : cmdu.tlvs) {
		// Type 0 would end the message early.
		if (tlv.type == 0 || tlv.value.size() > codec::kMaxTlvValue) {
			log(LogLevel::warning, "1905 TLV that cannot be sent was left out");
			continue;
		}
		append(Writer{}.u8(tlv.type).u16(static_cast<std::uint16_t>(tlv.value.size())).bytes(tlv.value).data());
		if (total > kMaxMessage) break;
	}
	append(kEndOfMessage);
	// No receiver would put this together again.
	if (total > kMaxMessage) {
		log(LogLevel::warning, "1905 message is too long to be sent");
		return {};
	}

	std::vector<Bytes> payloads;
	payloads.reserve(contents.size());
	for (std::size_t i = 0; i < contents.size(); ++i) {
		const bool last = i + 1 == contents.size();
		Writer out;
		out.u8(0).u8(0).u16(static_cast<std::uint16_t>(cmdu.type)).u16(cmdu.mid).u8(static_cast<std::uint8_t>(i));
		out.u8(codec::bit(last, kLastFragment) | codec::bit(relay, kRelay)).bytes(contents[i]);
		payloads.push_back(out.take());
	}
	return payloads;
}

std::optional<CmduHeader> decode_header(ByteView payload) {
	Reader in{payload};
	const auto version = in.u8();
	in.u8();  // reserved
	CmduHeader header;
	header.type = static_cast<MessageType>(in.u16());
	header.mid = in.u16();
	header.fragment = in.u8();
	const auto flags = in.u8();
	header.last = (flags & kLastFragment) != 0;
	header.relay = (flags & kRelay) != 0;
	if (!in.ok() || version != 0) return std::nullopt;
	return header;
}

std::optional<Cmdu> Reassembler::add(const MacAddr& source, ByteView payload, Time now) {
	fragments_.clear();
	const auto header = decode_header(payload);
	if (!header) return std::nullopt;

	Cmdu cmdu;
	cmdu.type = header->type;
	cmdu.mid = header->mid;
	const auto parse = [&cmdu](ByteView content, std::span<const std::size_t> borders) -> std::optional<Cmdu> {
		auto tlvs = parse_tlvs(content, borders);
		if (!tlvs) return std::nullopt;
		cmdu.tlvs = std::move(*tlvs);
		return std::move(cmdu);
	};

	if (header->fragment == 0 && header->last) {
		if (payload.size() > kMaxMessage) return std::nullopt;
		auto message = parse(payload.subspan(kHeaderSize), {});
		if (message) fragments_.push_back(codec::to_bytes(payload));
		return message;
	}

	std::erase_if(partials_, [now](const auto& entry) { return now - entry.second.started >= kPartialLifetime; });
	const Key key{source, static_cast<std::uint16_t>(header->type), header->mid};
	auto found = partials_.find(key);
	if (found == partials_.end()) {
		if (partials_.size() >= kMaxPartials)
			partials_.erase(
			    std::min_element(partials_.begin(), partials_.end(), [](const auto& a, const auto& b) { return a.second.started < b.second.started; }));
		found = partials_.emplace(key, Partial{now, {}, std::nullopt, 0}).first;
	}
	auto& partial = found->second;

	if (const auto same = partial.parts.find(header->fragment); same != partial.parts.end()) {
		// A wireless backhaul may deliver a frame twice. Different contents under
		// one number cannot be put together.
		if (!std::ranges::equal(same->second, payload)) partials_.erase(found);
		return std::nullopt;
	}
	const bool contradicts = header->last ? partial.last || (!partial.parts.empty() && partial.parts.rbegin()->first > header->fragment)
	                                      : partial.last && header->fragment > *partial.last;
	if (contradicts || partial.size + payload.size() - kHeaderSize > kMaxMessage) {
		partials_.erase(found);
		return std::nullopt;
	}
	if (header->last) partial.last = header->fragment;
	partial.size += payload.size() - kHeaderSize;
	partial.parts.emplace(header->fragment, codec::to_bytes(payload));
	if (!partial.last || partial.parts.size() != std::size_t{*partial.last} + 1) return std::nullopt;

	Bytes content;
	content.reserve(partial.size);
	std::vector<std::size_t> borders;
	std::vector<Bytes> fragments;
	fragments.reserve(partial.parts.size());
	for (auto& [number, part] : partial.parts) {
		content.insert(content.end(), part.begin() + kHeaderSize, part.end());
		if (number != *partial.last && part.size() <= kMinEthernetPayload) borders.push_back(content.size());
		fragments.push_back(std::move(part));
	}
	partials_.erase(found);
	auto message = parse(content, borders);
	if (message) fragments_ = std::move(fragments);
	return message;
}

}  // namespace mesh
