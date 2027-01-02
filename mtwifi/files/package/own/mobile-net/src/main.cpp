// mobile-net detect [<sys>]                               all modems, as JSON
// mobile-net first [<sys>]                                the one to use: "net eth2" or "mbim wwan0 /dev/cdc-wdm0"
// mobile-net connect <control> <device> <script> <status> dials, with the settings in MOBILE_*

#include <cstdio>
#include <cstdlib>
#include <string>

#include "detect.hpp"
#include "modem.hpp"

namespace {

// Not as arguments: everybody can see those.
std::string setting(const char* name) {
	const char* value{std::getenv(name)};
	return value != nullptr ? value : "";
}

}  // namespace

int main(int argc, char** argv) {
	const std::string verb{argc > 1 ? argv[1] : ""};
	if ((verb == "detect" || verb == "first") && argc <= 3) {
		const auto found = mobilenet::detect(argc == 3 ? argv[2] : "/sys");
		if (verb == "detect") {
			std::fputs(mobilenet::to_json(found).c_str(), stdout);
			return 0;
		}
		for (const auto& f : found) {
			if (f.kind == "unknown") continue;
			std::printf("%s %s%s%s\n", f.kind.c_str(), f.device.c_str(), f.kind == "mbim" ? " " : "", f.kind == "mbim" ? f.control.c_str() : "");
			return 0;
		}
		return 1;
	}
	if (verb == "connect" && argc == 6) {
		const mobilenet::Dial options{argv[2], argv[3], argv[4], argv[5], setting("MOBILE_PIN"), setting("MOBILE_ROAMING") == "1",
		                              {setting("MOBILE_APN"), setting("MOBILE_USER"), setting("MOBILE_PASSWORD"), setting("MOBILE_AUTH")}};
		return mobilenet::dial(options);
	}
	std::fprintf(stderr, "usage: mobile-net detect\n       mobile-net connect <control> <device> <script> <status>\n");
	return 1;
}
