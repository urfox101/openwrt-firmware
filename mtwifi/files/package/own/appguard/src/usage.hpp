// Which apps were in use during the last day. Kept in memory only.
#pragma once

#include "rules.hpp"

#include <cstdint>
#include <map>
#include <string>

namespace appguard {

class Usage {
public:
	void add(unsigned person, const Verdict &verdict, std::int64_t now);
	bool changed() const { return changed_; }

	// {"1":{"line":{"count":3,"blocked":0,"last":1766600000}}}
	std::string json(std::int64_t now);

	static constexpr std::int64_t keep = 86400;

private:
	struct Entry {
		std::uint64_t count = 0;
		std::uint64_t blocked = 0;
		std::int64_t last = 0;
	};
	std::map<unsigned, std::map<std::string, Entry>> persons_;
	bool changed_ = true;
};

} // namespace appguard
