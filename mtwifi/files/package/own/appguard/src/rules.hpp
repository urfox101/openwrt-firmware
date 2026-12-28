// Which names belong to which app, and who may not use it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace appguard {

struct Verdict {
	bool block = false;
	std::string app; // empty: none we know
};

class Rules {
public:
	// Lines:  app <id> <domain>...   person <number> <blocked app>...   site <number> <blocked domain>...
	// The error is the number of the first line that makes no sense.
	std::expected<void, std::size_t> load(std::string_view text);

	// Subdomains belong to a domain. The longest match names the app, any match can block.
	Verdict judge(unsigned person, std::string_view name) const;

	std::vector<unsigned> persons() const;

private:
	struct Person {
		std::set<std::string, std::less<>> apps;
		std::set<std::string, std::less<>> sites;
	};
	std::map<std::string, std::vector<std::string>, std::less<>> domains_; // domain to apps
	std::map<unsigned, Person> persons_;
};

} // namespace appguard
