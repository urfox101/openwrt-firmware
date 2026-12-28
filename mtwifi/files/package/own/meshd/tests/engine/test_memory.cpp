// A day of traffic with coming and going clients must not need more and more memory.
#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <new>

#include "world.hpp"

namespace {
std::size_t in_use{0};
constexpr std::size_t kHeader{16};
}  // namespace

void* operator new(std::size_t size) {
	auto* block = static_cast<unsigned char*>(std::malloc(size + kHeader));
	if (block == nullptr) throw std::bad_alloc{};
	*reinterpret_cast<std::size_t*>(block) = size;
	in_use += size;
	return block + kHeader;
}
void* operator new[](std::size_t size) { return operator new(size); }
void operator delete(void* pointer) noexcept {
	if (pointer == nullptr) return;
	auto* block = static_cast<unsigned char*>(pointer) - kHeader;
	in_use -= *reinterpret_cast<std::size_t*>(block);
	std::free(block);
}
void operator delete(void* pointer, std::size_t) noexcept { operator delete(pointer); }
void operator delete[](void* pointer) noexcept { operator delete(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { operator delete(pointer); }

using namespace sim;

TEST(Memory, ADayWithoutGrowth) {
	const auto before = in_use;
	World world;
	auto& main = world.add();
	auto& first = world.add();
	auto& second = world.add();
	world.connect(main, first);
	world.connect(first, second);
	SteeringSettings steering;
	steering.enabled = true;
	steering.quiet_time = 60s;
	world.start_controller(main, kHome, {first.al_mac, second.al_mac}, steering);
	world.start_agent(first, main.al_mac);
	world.start_agent(second, main.al_mac);
	world.run(20s);
	world.step = 1000ms;
	world.loss = 0.02;

	std::vector<std::size_t> usage;
	std::uint32_t visitor{0};
	for (int hour = 0; hour < 24; ++hour) {
		for (int minute = 0; minute < 60; ++minute) {
			for (auto* unit : {&main, &first, &second}) {
				// Random addresses, as phones have them today; a fake device now and then.
				++visitor;
				const auto station = mac(210, static_cast<std::uint8_t>(visitor >> 8U), static_cast<std::uint8_t>(visitor));
				while (unit->radio.clients.size() >= 10) {
					const auto old = unit->radio.clients.front();
					unit->radio.clients.erase(unit->radio.clients.begin());
					unit->radio.emit(StationLeft{old.mac, old.bssid, 0});
				}
				unit->radio.join(station, unit->radio.bssid(visitor % 2), -85);
				unit->radio.emit(StationJoined{station, unit->radio.bssid(visitor % 2)});
				unit->radio.btm.clear();
				unit->radio.beacon.clear();
			}
			Cmdu search{MessageType::autoconfig_search, 0, {}};
			search.add(tlv::AlMac{mac(230, static_cast<std::uint8_t>(minute), static_cast<std::uint8_t>(hour))})
			    .add(tlv::SearchedRole{})
			    .add(tlv::SearchedBand{});
			first.al.send_relayed_multicast(search, world.now);
			world.run(60s);
		}
		usage.push_back(in_use - before);
	}
	EXPECT_EQ(first.radio.applies, 1);
	EXPECT_EQ(second.radio.applies, 1);
	const auto early = *std::max_element(usage.begin() + 2, usage.begin() + 6);
	const auto late = *std::max_element(usage.end() - 4, usage.end());
	EXPECT_LT(late, early + early / 10) << early << " -> " << late;
	EXPECT_LT(late, 1024U * 1024U);
	std::printf("in use after a day: %zu bytes, three units with the simulation\n", late);
}
