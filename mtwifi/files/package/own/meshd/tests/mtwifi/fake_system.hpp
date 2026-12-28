#pragma once
// The router as the module sees it, without a router.

#include <cerrno>
#include <deque>
#include <map>
#include <set>

#include "fake_uci.hpp"
#include "sample_config.hpp"
#include "sample_survey.hpp"
#include "system.hpp"

namespace mesh::test {

struct FakeSystem final : mtwifi::System {
	struct Interface {
		std::uint32_t index{0};
		MacAddr mac;
		bool up{true};
		bool carrier{true};
		std::uint8_t role{0x20};
	};
	struct Process {
		std::vector<std::string> arguments;
		std::string input;
		std::optional<mtwifi::ProcessResult> result;
		bool stopped{false};
	};
	struct Write {
		std::string interface;
		std::uint16_t oid;
		Bytes data;
	};

	std::map<std::string, Interface> interfaces;
	std::map<std::string, std::string> files;
	std::map<std::string, int> ports;  // members of br-lan and their state
	std::map<std::string, bool> hairpins;
	bool can_set_hairpin{true};
	std::set<std::string> addresses;  // "interface address"
	std::vector<std::string> sets;    // "interface key=value"
	std::vector<Write> writes;
	std::map<mtwifi::ProcessId, Process> processes;
	std::vector<std::string> commands;  // everything started, for the order
	std::deque<Bytes> messages;
	std::set<std::string> manual;  // programs that end only when the test says so
	int set_error{0};
	std::size_t uci_limit{10000};
	int uci_failures{0};
	std::string uci_refuses;  // lines with this text fail, the others are done
	bool can_write{true}, can_read_role{true};
	int replaces{3};  // for how many ticks "wifi reload" takes the access points away
	int replacing{0};
	std::string counter{"0"};
	int arping_status{0};
	std::vector<std::string> survey;          // records of the access points around
	std::optional<std::set<MacAddr>> on_air;  // when set, the uplink joins one of these by itself
	std::vector<std::uint8_t> offered;        // 5 GHz channels, empty: the driver does not tell

	FakeSystem() {
		std::uint8_t number{1};
		for (const auto* name : {"br-lan", "lan1", "eth1", "ra0", "ra1", "ra2", "rax0", "rax1", "apcli0", "apclix0"}) {
			interfaces[name] = {number, MacAddr{{2, 0, 0, 0, 0, number}}};
			++number;
		}
		interfaces["ra2"].up = interfaces["rax1"].up = false;
		interfaces["apcli0"].carrier = interfaces["apclix0"].carrier = false;
		interfaces["eth1"].carrier = false;
		ports = {{"lan1", 3}, {"eth1", 0}};
		files["/etc/config/wireless"] = kWireless;
		files["/etc/wireless/mediatek/mt7981.dbdc.b0.dat"] = files["/etc/wireless/mediatek/mt7981.dbdc.b1.dat"] = "Default\nMapMode=3\n";
		files["/var/run/meshd.mapmode"] = "3\n";
	}

	int count(std::string_view start) const {
		return static_cast<int>(std::count_if(commands.begin(), commands.end(), [&](const auto& command) { return command.starts_with(start); }));
	}
	bool did_set(const std::string& text) const { return std::find(sets.begin(), sets.end(), text) != sets.end(); }
	void end(std::string_view start, int status) {
		for (auto& [id, process] : processes) {
			if (!process.result && line(process.arguments).starts_with(start)) finish(process, status);
		}
	}

	int set(const std::string& interface, const std::string& command) override {
		sets.push_back(interface + " " + command);
		if (set_error != 0) return set_error;
		auto& role = interfaces[interface].role;
		if (command == "bhbss=1") role |= 0x40;
		if (command == "bhbss=0") role &= 0xBF;
		if (command == "fhbss=1") role |= 0x20;
		if (command == "fhbss=0") role &= 0xDF;
		return 0;
	}
	bool write_oid(const std::string& interface, std::uint16_t oid, ByteView data) override {
		writes.push_back({interface, oid, Bytes(data.begin(), data.end())});
		return up(interface);
	}
	std::optional<Bytes> read_oid(const std::string& interface, std::uint16_t oid, std::size_t size) override {
		if (oid == 0x0999 && !offered.empty() && interface.starts_with("rax")) {
			Bytes classes(size, 0);
			classes[0] = 1;
			classes[1] = 115;
			classes[2] = static_cast<std::uint8_t>(offered.size());
			std::copy(offered.begin(), offered.end(), classes.begin() + 3);
			return classes;
		}
		if (oid != 0x099A || !can_read_role) return std::nullopt;
		Bytes data(size, 0);
		data[46] = interfaces[interface].role;
		return data;
	}
	std::optional<std::uint8_t> channel(const std::string& interface) override { return interface.starts_with("rax") ? channel5 : channel2; }
	std::optional<MacAddr> peer(const std::string& uplink) override { return carrier(uplink) ? std::optional{peer_mac} : std::nullopt; }
	std::optional<std::int8_t> tx_power_dbm(const std::string&) override { return std::int8_t{23}; }
	std::uint32_t index(const std::string& interface) override { return interfaces.contains(interface) ? interfaces[interface].index : 0; }
	std::optional<MacAddr> address(const std::string& interface) override {
		return interfaces.contains(interface) ? std::optional{interfaces[interface].mac} : std::nullopt;
	}
	bool up(const std::string& interface) override {
		return (replacing == 0 || !interface.starts_with("ra")) && interfaces.contains(interface) && interfaces[interface].up;
	}
	bool carrier(const std::string& interface) override { return up(interface) && interfaces[interface].carrier; }
	std::string ipv4(const std::string&) override { return "192.0.2.1"; }
	bool change_address(const std::string& interface, const std::string& ipv4, bool add) override {
		return add ? addresses.insert(interface + " " + ipv4).second : addresses.erase(interface + " " + ipv4) != 0;
	}
	bool change_bridge(const std::string&, const std::string& interface, bool member) override {
		commands.push_back((member ? "bridge + " : "bridge - ") + interface);
		return member ? ports.emplace(interface, 3).second : ports.erase(interface) != 0;
	}
	std::optional<int> bridge_state(const std::string&, const std::string& port) override {
		return ports.contains(port) ? std::optional{ports[port]} : std::nullopt;
	}
	std::optional<bool> hairpin(const std::string&, const std::string& port) override {
		return hairpins.contains(port) ? std::optional{hairpins[port]} : std::nullopt;
	}
	bool set_hairpin(const std::string&, const std::string& port, bool on) override {
		if (!can_set_hairpin || !hairpins.contains(port)) return false;
		hairpins[port] = on;
		return true;
	}
	std::optional<std::string> read_file(const std::string& path) override { return files.contains(path) ? std::optional{files[path]} : std::nullopt; }
	bool write_file(const std::string& path, std::string_view content) override {
		if (can_write) files[path] = content;
		return can_write;
	}
	void remove_file(const std::string& path) override { files.erase(path); }

	mtwifi::ProcessId start(const std::vector<std::string>& arguments, std::string_view input) override {
		commands.push_back(line(arguments));
		auto& process = processes[++last_];
		process.arguments = arguments;
		process.input = input;
		if (!manual.contains(arguments[0])) finish(process, arguments[0] == "arping" && arguments[1] == "-D" ? arping_status : 0);
		return last_;
	}
	std::optional<mtwifi::ProcessResult> result(mtwifi::ProcessId id) override {
		const auto result = processes.at(id).result;
		if (result) processes.erase(id);
		return result;
	}
	void stop(mtwifi::ProcessId id) override { processes.at(id).result = mtwifi::ProcessResult{}; }
	std::optional<Bytes> receive() override {
		if (messages.empty()) return std::nullopt;
		auto message = std::move(messages.front());
		messages.pop_front();
		return message;
	}
	int descriptor() const override { return 42; }

	std::uint8_t channel2{6}, channel5{36};
	MacAddr peer_mac{kAbove};

private:
	static std::string line(const std::vector<std::string>& arguments) {
		std::string out;
		for (const auto& argument : arguments) out += (out.empty() ? "" : " ") + argument;
		return out;
	}
	void finish(Process& process, int status) {
		process.result = mtwifi::ProcessResult{status, {}};
		if (process.arguments[0] == "wifi") replacing = replaces;
		if (process.arguments[0] == "uci") {
			auto& text = files["/etc/config/wireless"];
			if (uci_failures > 0) {
				--uci_failures;
				process.result->status = 1;
			} else {
				std::istringstream lines{process.input};
				std::string done;
				for (std::string command; std::getline(lines, command);) {
					if (uci_refuses.empty() || command.find(uci_refuses) == std::string::npos) done += command + "\n";
				}
				text = run_uci(text, done, uci_limit);
			}
		}
		if (process.arguments[0] == "iwpriv" && process.arguments[2] == "get_site_survey") {
			const std::size_t first{process.arguments.size() > 3 ? std::stoul(process.arguments[3]) : 0};
			// As the driver: only so many at a time, from the given one on.
			auto& output = process.result->output = first == 0 || first < survey.size() ? survey_head(static_cast<int>(survey.size())) : kSurveyPastTheEnd;
			for (auto i = first; i < std::min(survey.size(), first + 20); ++i) output += survey[i];
			return;
		}
		if (process.arguments[0] == "iwpriv" && process.arguments[3].starts_with("Channel=")) {
			(process.arguments[1].starts_with("rax") ? channel5 : channel2) = static_cast<std::uint8_t>(std::stoi(process.arguments[3].substr(8)));
		}
		if (process.arguments[0] == "iwpriv" && on_air) {
			const auto& text = process.arguments[3];
			if (text.starts_with("ApCliBssid=")) peer_mac = *MacAddr::parse(text.substr(11));
			if (text.starts_with("ApCliEnable=")) interfaces[process.arguments[1]].carrier = text.ends_with("1") && on_air->contains(peer_mac);
		}
		if (process.arguments[0] == "nft" && process.arguments[1] == "-j") {
			process.result->output = R"({"nftables": [{"metainfo": {"version": "1.1.6"}}, )";
			process.result->output += R"({"counter": {"name": "loop", "packets": )" + counter + R"(, "bytes": 90}}]})";
		}
	}
	mtwifi::ProcessId last_{0};
};

}  // namespace mesh::test
