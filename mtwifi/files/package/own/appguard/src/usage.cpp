#include "usage.hpp"

namespace appguard {

void Usage::add(unsigned person, const Verdict &verdict, std::int64_t now) {
	if (verdict.app.empty())
		return;
	Entry &e = persons_[person][verdict.app];
	if (verdict.block)
		++e.blocked;
	else
		++e.count;
	e.last = now;
	changed_ = true;
}

std::string Usage::json(std::int64_t now) {
	std::string out = "{";
	for (auto &[person, apps] : persons_) {
		std::erase_if(apps, [now](const auto &a) { return now - a.second.last > keep; });
		if (out.size() > 1)
			out += ',';
		out += '"' + std::to_string(person) + "\":{";
		bool first = true;
		for (const auto &[app, e] : apps) {
			if (!first)
				out += ',';
			first = false;
			// The ids come from our own list: letters, digits and dashes.
			out += '"' + app + "\":{\"count\":" + std::to_string(e.count) + ",\"blocked\":" + std::to_string(e.blocked) + ",\"last\":" + std::to_string(e.last) + '}';
		}
		out += '}';
	}
	changed_ = false;
	return out + "}\n";
}

} // namespace appguard
