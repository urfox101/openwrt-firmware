#include "rules.hpp"

#include <algorithm>
#include <charconv>

namespace appguard {
namespace {

std::vector<std::string_view> words(std::string_view line) {
	std::vector<std::string_view> out;
	while (true) {
		const std::size_t from = line.find_first_not_of(" \t\r");
		if (from == std::string_view::npos)
			return out;
		line.remove_prefix(from);
		const std::size_t to = line.find_first_of(" \t\r");
		out.push_back(line.substr(0, to));
		if (to == std::string_view::npos)
			return out;
		line.remove_prefix(to);
	}
}

} // namespace

std::expected<void, std::size_t> Rules::load(std::string_view text) {
	domains_.clear();
	persons_.clear();
	std::size_t number = 0;
	while (!text.empty()) {
		++number;
		const std::size_t end = text.find('\n');
		const auto w = words(text.substr(0, end));
		text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
		if (w.empty() || w[0].starts_with('#'))
			continue;
		if (w.size() < 2)
			return std::unexpected(number);
		if (w[0] == "app") {
			for (std::size_t i = 2; i < w.size(); ++i)
				domains_[std::string(w[i])].emplace_back(w[1]);
			continue;
		}
		unsigned person = 0;
		const auto [rest, error] = std::from_chars(w[1].data(), w[1].data() + w[1].size(), person);
		if (error != std::errc{} || rest != w[1].data() + w[1].size() || person == 0 || person > 999)
			return std::unexpected(number);
		if (w[0] == "person")
			persons_[person].apps.insert(w.begin() + 2, w.end());
		else if (w[0] == "site")
			persons_[person].sites.insert(w.begin() + 2, w.end());
		else
			return std::unexpected(number);
	}
	return {};
}

Verdict Rules::judge(unsigned person, std::string_view name) const {
	Verdict v;
	const auto p = persons_.find(person);
	while (!name.empty()) {
		if (const auto d = domains_.find(name); d != domains_.end())
			for (const std::string &app : d->second) {
				const bool blocked = p != persons_.end() && p->second.apps.contains(app);
				// Of two apps with the same domain, name the one that is not allowed.
				if (v.app.empty() || (blocked && !v.block))
					v.app = app;
				v.block |= blocked;
			}
		if (p != persons_.end() && p->second.sites.contains(name))
			v.block = true;
		const std::size_t dot = name.find('.');
		if (dot == std::string_view::npos)
			break;
		name.remove_prefix(dot + 1);
	}
	return v;
}

std::vector<unsigned> Rules::persons() const {
	std::vector<unsigned> out;
	for (const auto &[n, p] : persons_)
		out.push_back(n);
	return out;
}

} // namespace appguard
