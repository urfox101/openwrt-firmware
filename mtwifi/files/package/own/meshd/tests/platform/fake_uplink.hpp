#pragma once
#include <optional>
#include <utility>

#include "mesh/uplink.hpp"

struct FakeUplink : mesh::UplinkControl {
	bool configure(mesh::Band, const mesh::BssConfig& network, const mesh::UplinkTarget& to) override {
		++configured;
		backhaul = network;
		target = to;
		return true;
	}
	void disable() override {
		++disabled;
		is_bridged = false;
	}
	void reconnect() override { ++reconnects; }
	bool associated() const override { return is_associated; }
	bool four_address() const override { return true; }
	bool cable_connected() const override { return cable; }
	bool port_settling() const override { return settling; }
	bool loop_detected() override { return std::exchange(loop, false); }
	void start_probe() override { ++probes; }
	std::optional<bool> probe_result() override { return std::exchange(answer, std::nullopt); }
	bool set_bridged(bool value) override {
		++bridge_calls;
		if (works) is_bridged = value;
		return works;
	}
	bool bridged() const override { return is_bridged; }

	bool is_associated{true}, cable{false}, settling{false}, loop{false}, works{true}, is_bridged{false};
	std::optional<bool> answer;
	mesh::BssConfig backhaul;
	mesh::UplinkTarget target;
	int probes{0}, reconnects{0}, bridge_calls{0}, configured{0}, disabled{0};
};
