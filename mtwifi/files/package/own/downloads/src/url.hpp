#pragma once
// Downloads one address with curl, in a process of its own.

#include <string>
#include <string_view>

namespace downloads {

[[nodiscard]] bool usable_url(std::string_view url);
// The name for the file, from the last part of the address.
[[nodiscard]] std::string name_of(std::string_view url);

// Into <directory>/<name>.part, which gets its final name at the end. Returns the exit code.
int run_url(const std::string& url, const std::string& directory, const std::string& name, unsigned down_kb, int progress);

}  // namespace downloads
