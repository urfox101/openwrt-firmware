// time-machine announce <device> <host name> <share>   tells Macs about the share, until SIGTERM
// time-machine password <user> <file>                  gives the password in <file> to Samba and deletes the file

#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "responder.hpp"

namespace {

int set_password(const char* user, const char* file) {
	std::string password;
	if (std::FILE* f{std::fopen(file, "re")}) {
		char part[512];
		password.assign(part, std::fread(part, 1, sizeof part, f));
		std::fclose(f);
	}
	unlink(file);
	password = password.substr(0, password.find_first_of("\r\n"));
	if (password.size() < 8) {
		std::fprintf(stderr, "time-machine: the password needs 8 characters or more\n");
		return 1;
	}
	// Over a pipe: everybody can read the arguments of a program.
	int ends[2];
	if (pipe(ends) != 0) return 1;
	const pid_t child{fork()};
	if (child == 0) {
		dup2(ends[0], STDIN_FILENO);
		close(ends[0]);
		close(ends[1]);
		execlp("smbpasswd", "smbpasswd", "-s", "-a", user, nullptr);
		_exit(127);
	}
	close(ends[0]);
	const std::string twice{password + "\n" + password + "\n"};
	const bool sent{write(ends[1], twice.data(), twice.size()) == static_cast<ssize_t>(twice.size())};
	close(ends[1]);
	int status{1};
	return child > 0 && waitpid(child, &status, 0) == child && sent && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
	if (argc == 5 && std::strcmp(argv[1], "announce") == 0) return timemachine::announce(argv[2], {argv[3], argv[4]});
	if (argc == 4 && std::strcmp(argv[1], "password") == 0) return set_password(argv[2], argv[3]);
	std::fprintf(stderr, "usage: time-machine announce <device> <host name> <share>\n       time-machine password <user> <file>\n");
	return 1;
}
