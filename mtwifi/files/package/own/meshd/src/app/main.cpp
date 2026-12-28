#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "daemon.hpp"
#include "device_state.hpp"
#include "platform/bridge_guard.hpp"
#include "platform/control_protocol.hpp"
#include "platform/control_socket.hpp"
#include "platform/supervisor.hpp"

namespace {

int usage() {
	std::fputs(
	    "用法：\n"
	    "  meshd run                      執行（由 /etc/init.d/meshd 啟動）\n"
	    "  meshd cleanup                  把無線回程移出橋接，移除 nftables 規則\n"
	    "  meshd version\n"
	    "  meshd ctl status\n"
	    "  meshd ctl approve <mac>        核准一台成員，它會取得 Wi-Fi 設定\n"
	    "  meshd ctl remove <mac>\n"
	    "  meshd ctl steering on|dry-run|off [band_steering=0|1] [weak_dbm=-72] [better_by_db=10] [weak_for=20] [quiet_time=300]\n"
	    "  meshd ctl join <mac>           成員：確認要加入的主控，之後才會接受它的設定\n"
	    "  meshd ctl forget-controller    成員：解除與主控的綁定，也停用無線回程\n"
	    "  meshd ctl restore              停用 Mesh 並還原先前的 Wi-Fi 設定\n",
	    stderr);
	return 2;
}

int control(const std::vector<std::string_view>& arguments) {
	const auto line = mesh::platform::request_from_arguments(arguments);
	if (!line) return usage();
	const auto answer = mesh::platform::control_call(mesh::platform::kControlSocket, *line);
	const std::string reply{answer ? *answer : mesh::app::reply_without_daemon(arguments[0] == "status")};
	std::puts(reply.c_str());
	return mesh::platform::reply_ok(reply) ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
	const std::vector<std::string_view> arguments(argv + 1, argv + argc);
	if (arguments.empty()) return usage();
	if (arguments[0] == "ctl") return control({arguments.begin() + 1, arguments.end()});
	if (arguments.size() != 1) return usage();
	if (arguments[0] == "run") return mesh::platform::supervise(mesh::app::run_daemon, mesh::platform::clean_up_bridge);
	if (arguments[0] == "version") return std::puts(mesh::app::kVersion) < 0 ? 1 : 0;
	if (arguments[0] != "cleanup") return usage();
	mesh::platform::clean_up_bridge();
	return 0;
}
