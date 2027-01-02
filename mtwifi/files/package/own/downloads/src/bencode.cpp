#include "bencode.hpp"

#include <charconv>

namespace downloads {
namespace {

constexpr int kDepth{32};
constexpr std::size_t kValues{200'000};  // against data that is small but takes much memory

class Decoder {
public:
	explicit Decoder(std::string_view text) : text_{text} {}
	[[nodiscard]] std::size_t position() const { return at_; }

	std::optional<Value> value(int depth = 0) {
		if (depth > kDepth || at_ >= text_.size() || ++count_ > kValues) return std::nullopt;
		const auto start = at_;
		Value v;
		const char c{text_[at_]};
		if (c == 'i') {
			++at_;
			const auto n = number('e');
			if (!n) return std::nullopt;
			v.number = *n;
		} else if (c >= '0' && c <= '9') {
			const auto t = text();
			if (!t) return std::nullopt;
			v.kind = Value::Kind::text;
			v.text = *t;
		} else if (c == 'l' || c == 'd') {
			v.kind = c == 'l' ? Value::Kind::list : Value::Kind::dictionary;
			++at_;
			while (true) {
				if (at_ >= text_.size()) return std::nullopt;
				if (text_[at_] == 'e') break;
				std::string_view key;
				if (c == 'd') {
					const auto k = text();
					if (!k) return std::nullopt;
					key = *k;
				}
				auto inner = value(depth + 1);
				if (!inner) return std::nullopt;
				if (c == 'l') {
					v.list.push_back(std::move(*inner));
				} else {
					v.dictionary.emplace_back(key, std::move(*inner));
				}
			}
			++at_;
		} else {
			return std::nullopt;
		}
		v.raw = text_.substr(start, at_ - start);
		return v;
	}

private:
	std::optional<std::int64_t> number(char end) {
		std::int64_t n{};
		const char* const last{text_.data() + text_.size()};
		const auto [p, error] = std::from_chars(text_.data() + at_, last, n);
		if (error != std::errc{} || p == last || *p != end) return std::nullopt;
		at_ = static_cast<std::size_t>(p - text_.data()) + 1;
		return n;
	}

	std::optional<std::string_view> text() {
		const auto size = number(':');
		if (!size || *size < 0 || static_cast<std::uint64_t>(*size) > text_.size() - at_) return std::nullopt;
		const auto t = text_.substr(at_, static_cast<std::size_t>(*size));
		at_ += t.size();
		return t;
	}

	std::string_view text_;
	std::size_t at_{0};
	std::size_t count_{0};
};

}  // namespace

const Value* Value::find(std::string_view key, Kind wanted) const {
	for (const auto& [name, value] : dictionary) {
		if (name == key) return value.kind == wanted ? &value : nullptr;
	}
	return nullptr;
}

std::string_view Value::text_of(std::string_view key) const {
	const auto* v = find(key, Kind::text);
	return v != nullptr ? v->text : std::string_view{};
}

std::optional<std::int64_t> Value::number_of(std::string_view key) const {
	const auto* v = find(key, Kind::number);
	return v != nullptr ? std::optional{v->number} : std::nullopt;
}

std::optional<Value> decode(std::string_view text, std::size_t* used) {
	Decoder decoder{text};
	auto value = decoder.value();
	if (used != nullptr) *used = decoder.position();
	return value;
}

std::string encode(std::string_view text) { return std::to_string(text.size()) + ":" + std::string{text}; }
std::string encode(std::int64_t number) { return "i" + std::to_string(number) + "e"; }

}  // namespace downloads
