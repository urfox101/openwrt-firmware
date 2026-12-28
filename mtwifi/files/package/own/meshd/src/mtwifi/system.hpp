#pragma once
// Everything the module needs from Linux, so that tests can replace it. No call
// may block for long.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "mesh/types.hpp"

namespace mesh::mtwifi {

using ProcessId = std::uint32_t;  // never reused, 0 is none

struct ProcessResult {
	int status{-1};  // exit code, -1 when it could not start or was killed
	std::string output;
};

class System {
public:
	virtual ~System() = default;
	System() = default;
	System(const System&) = delete;
	System& operator=(const System&) = delete;

	// Driver. All of them fail while the interface is down.
	virtual int set(const std::string& interface, const std::string& command) = 0;  // 0 or errno
	virtual bool write_oid(const std::string& interface, std::uint16_t oid, ByteView data) = 0;
	[[nodiscard]] virtual std::optional<Bytes> read_oid(const std::string& interface, std::uint16_t oid, std::size_t size) = 0;
	[[nodiscard]] virtual std::optional<std::uint8_t> channel(const std::string& interface) = 0;
	[[nodiscard]] virtual std::optional<MacAddr> peer(const std::string& uplink) = 0;  // nullopt: not associated
	[[nodiscard]] virtual std::optional<std::int8_t> tx_power_dbm(const std::string& interface) = 0;

	// Network interfaces.
	[[nodiscard]] virtual std::uint32_t index(const std::string& interface) = 0;  // 0 when missing
	[[nodiscard]] virtual std::optional<MacAddr> address(const std::string& interface) = 0;
	[[nodiscard]] virtual bool up(const std::string& interface) = 0;
	[[nodiscard]] virtual bool carrier(const std::string& interface) = 0;
	[[nodiscard]] virtual std::string ipv4(const std::string& interface) = 0;                          // empty when none
	virtual bool change_address(const std::string& interface, const std::string& ipv4, bool add) = 0;  // as /32
	virtual bool change_bridge(const std::string& bridge, const std::string& interface, bool member) = 0;
	[[nodiscard]] virtual std::optional<int> bridge_state(const std::string& bridge, const std::string& port) = 0;  // nullopt: no member
	// Whether the bridge sends frames back to the port they came from.
	[[nodiscard]] virtual std::optional<bool> hairpin(const std::string& bridge, const std::string& port) = 0;  // nullopt: no member
	virtual bool set_hairpin(const std::string& bridge, const std::string& port, bool on) = 0;

	// Files. Written ones are readable by root only, complete or not at all.
	[[nodiscard]] virtual std::optional<std::string> read_file(const std::string& path) = 0;
	virtual bool write_file(const std::string& path, std::string_view content) = 0;  // makes the directory too
	virtual void remove_file(const std::string& path) = 0;

	// Programs, without a shell. The input may contain secrets, the arguments not.
	[[nodiscard]] virtual ProcessId start(const std::vector<std::string>& arguments, std::string_view input) = 0;
	[[nodiscard]] virtual std::optional<ProcessResult> result(ProcessId process) = 0;  // once, nullopt while running
	virtual void stop(ProcessId process) = 0;                                          // its result is -1 then

	// Netlink messages of the kernel. An empty one says that some were lost.
	[[nodiscard]] virtual std::optional<Bytes> receive() = 0;
	[[nodiscard]] virtual int descriptor() const = 0;
};

}  // namespace mesh::mtwifi
