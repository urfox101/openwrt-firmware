// downloads serve <options>        the service
// downloads add|list|pause|...     talks to it

#include <charconv>
#include <cstdio>
#include <cstring>
#include <string>

#include "control.hpp"

namespace {

int usage() {
	std::fprintf(stderr, "usage: downloads add <address or magnet link>\n"
	                     "       downloads add-file <torrent file>\n"
	                     "       downloads list\n"
	                     "       downloads pause|resume|remove <number>\n"
	                     "       downloads serve --mount <disk> --state <directory> [--active <2>] [--uid <1000>] [--gid <1000>] [--down <KB/s>] [--up <KB/s>] [--local]\n"
	                     "All of them take --socket <path> as their first option.\n");
	return 1;
}

int start(int argc, char** argv, const std::string& socket) {
	downloads::Settings settings;
	for (int i{0}; i < argc; ++i) {
		const std::string name{argv[i]};
		if (name == "--local") {
			settings.limits.local = true;
			continue;
		}
		if (++i == argc) return usage();
		const char* value{argv[i]};
		const auto number = [&](unsigned& into) {
			const char* end{value + std::strlen(value)};
			const auto [at, error] = std::from_chars(value, end, into);
			return error == std::errc{} && at == end && into <= 4'000'000;
		};
		bool good{true};
		if (name == "--mount") settings.mount = value;
		else if (name == "--state") settings.state = value;
		else if (name == "--active") good = number(settings.active) && settings.active > 0 && settings.active <= 10;
		else if (name == "--uid") good = number(settings.uid) && settings.uid > 0;
		else if (name == "--gid") good = number(settings.gid) && settings.gid > 0;
		else if (name == "--down") good = number(settings.limits.down_kb);
		else if (name == "--up") good = number(settings.limits.up_kb);
		else good = false;
		if (!good) return std::fprintf(stderr, "downloads: %s %s makes no sense\n", name.c_str(), value), 1;
	}
	return settings.state.empty() ? usage() : downloads::serve(std::move(settings), socket);
}

}  // namespace

int main(int argc, char** argv) {
	std::string socket{"/var/run/downloads.sock"};
	++argv;
	--argc;
	if (argc > 2 && std::strcmp(argv[0], "--socket") == 0) {
		socket = argv[1];
		argv += 2;
		argc -= 2;
	}
	if (argc == 0) return usage();
	const std::string verb{argv[0]};
	if (verb == "serve") return start(argc - 1, argv + 1, socket);
	if (verb == "list" && argc == 1) return downloads::ask(socket, "list", {});
	if (argc != 2) return usage();
	const std::string argument{argv[1]};
	if (verb == "add-file") {
		const auto data = downloads::read_file(argument, 4 * 1024 * 1024);
		if (!data || data->empty()) return std::fprintf(stderr, "downloads: cannot read %s\n", argument.c_str()), 1;
		return downloads::ask(socket, "add-torrent", *data);
	}
	if (verb == "add" || verb == "pause" || verb == "resume" || verb == "remove") return downloads::ask(socket, verb + " " + argument, {});
	return usage();
}
