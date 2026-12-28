// Puts the first segments of a connection together until its target is known.
#pragma once

#include "hello.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace appguard {

class Flows {
public:
	// now: seconds of any steady clock.
	Target add(const Segment &segment, std::int64_t now);
	std::size_t size() const { return flows_.size(); }

	static constexpr std::size_t max_flows = 512;
	static constexpr std::size_t max_bytes = 16384;
	static constexpr std::int64_t max_age = 10;

private:
	struct Piece {
		std::uint32_t seq;
		std::vector<std::uint8_t> data;
	};
	struct Flow {
		std::uint32_t first = 0; // number of the first byte
		std::int64_t seen = 0;
		std::vector<std::uint8_t> data;
		std::vector<Piece> early; // arrived before the ones in front of them
	};

	void make_room(std::int64_t now);

	std::unordered_map<std::string, Flow> flows_;
};

} // namespace appguard
