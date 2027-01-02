#include "detect.hpp"

#include <dirent.h>
#include <limits.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>

namespace mobilenet {
namespace {

std::vector<std::string> names(const std::string& path) {
	std::vector<std::string> result;
	DIR* directory{opendir(path.c_str())};
	if (directory == nullptr) return result;
	while (const dirent* d{readdir(directory)}) {
		if (d->d_name[0] != '.') result.emplace_back(d->d_name);
	}
	closedir(directory);
	std::ranges::sort(result);
	return result;
}

std::string line_of(const std::string& path) {
	std::string text;
	if (std::FILE* f{std::fopen(path.c_str(), "re")}) {
		char part[256];
		text.assign(part, std::fread(part, 1, sizeof part, f));
		std::fclose(f);
	}
	return text.substr(0, text.find('\n'));
}

std::string driver_of(const std::string& device) {
	char target[PATH_MAX];
	const auto n = readlink((device + "/driver").c_str(), target, sizeof target);
	if (n <= 0) return {};
	const std::string_view path{target, static_cast<std::size_t>(n)};
	return std::string{path.substr(path.rfind('/') + 1)};
}

}  // namespace

std::vector<Found> detect(const std::string& sys) {
	std::vector<Found> result;
	for (const auto& name : names(sys + "/class/net")) {
		const auto device = sys + "/class/net/" + name + "/device";
		Found found;
		found.driver = driver_of(device);
		if (found.driver == "cdc_ether" || found.driver == "rndis_host" || found.driver == "cdc_ncm") {
			found.kind = "net";
		} else if (found.driver == "cdc_mbim") {
			found.kind = "mbim";
		} else if (found.driver == "qmi_wwan" || found.driver == "huawei_cdc_ncm") {
			found.kind = "unknown";
		} else {
			continue;
		}
		found.device = name;
		for (const auto& control : names(device + "/usbmisc")) {
			if (control.starts_with("cdc-wdm")) found.control = "/dev/" + control;
		}
		if (found.kind == "mbim" && found.control.empty()) found.kind = "unknown";
		// The interface belongs to a device, which knows its name.
		const auto maker = line_of(device + "/../manufacturer");
		const auto product = line_of(device + "/../product");
		found.name = maker.empty() || product.starts_with(maker) ? product : maker + " " + product;
		found.id = line_of(device + "/../idVendor") + ":" + line_of(device + "/../idProduct");
		result.push_back(std::move(found));
	}
	return result;
}

std::string json_text(std::string_view text) {
	std::string out{"\""};
	for (const char c : text) {
		// The names come from the device. Broken UTF-8 cannot break the structure, only look odd.
		if (static_cast<unsigned char>(c) < 32 || c == 127) continue;
		if (c == '"' || c == '\\') out += '\\';
		out += c;
	}
	return out + '"';
}

std::string to_json(const std::vector<Found>& found) {
	std::string out{"["};
	for (const auto& f : found) {
		if (out.size() > 1) out += ',';
		out += "{\"kind\":" + json_text(f.kind) + ",\"device\":" + json_text(f.device) + ",\"control\":" + json_text(f.control) + ",\"driver\":" + json_text(f.driver) +
		       ",\"name\":" + json_text(f.name) + ",\"id\":" + json_text(f.id) + "}";
	}
	return out + "]\n";
}

}  // namespace mobilenet
