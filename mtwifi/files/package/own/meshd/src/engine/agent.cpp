#include <algorithm>
#include <deque>
#include <exception>
#include <map>
#include <set>
#include <utility>

#include "local_link.hpp"
#include "mesh/engine.hpp"
#include "topology.hpp"

namespace mesh {
namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

constexpr seconds kFirstSearchInterval{3};
constexpr seconds kLongestSearchInterval{60};
constexpr seconds kSettingsTimeout{5};
constexpr milliseconds kRepeatM1{1500};
constexpr int kM1Repeats{2};
constexpr seconds kSessionDistance{2};
constexpr seconds kFirstSetupRetry{5};
constexpr seconds kLongestSetupRetry{60};
constexpr seconds kControllerTimeout{180};
constexpr seconds kNotFoundAfter{30};
constexpr seconds kRadioInterval{2};
constexpr seconds kApplyTimeout{180};  // only in case the driver never tells
constexpr seconds kTopologyInterval{60};
constexpr seconds kTopologyRetry{5};
constexpr seconds kNotificationDistance{1};
constexpr seconds kOrderMemory{10};
constexpr seconds kBtmTimeout{5};
constexpr milliseconds kBeaconTimeout{9500};  // the report has to be out within 10 s
constexpr seconds kThresholdInterval{2};
constexpr seconds kLongestBlock{600};
constexpr seconds kJustJoined{3};

constexpr std::size_t kMaxRadios{4};
constexpr std::size_t kMaxSearches{16};
constexpr std::size_t kMaxNetworksPerReply{16};
constexpr std::size_t kMaxOrders{32};
constexpr std::size_t kMaxStations{256};
constexpr std::size_t kMaxBlocks{256};
constexpr std::size_t kMaxPending{64};
constexpr std::size_t kMaxBackhaul{32};
constexpr std::size_t kMaxControllers{16};
constexpr std::size_t kMaxReportsPerStation{16};
constexpr std::size_t kMaxTlvs{kMaxCmduSize - 8 - 3};  // without header and end of message

constexpr std::uint16_t kMediaWifi6{0x0108};
constexpr std::uint16_t kMediaUnknown{0xFFFF};
constexpr std::uint8_t kReasonNotAssociated{0x02};
constexpr std::uint8_t kReasonCapabilityFailed{0x03};
constexpr std::uint8_t kBeaconSuccess{0x00}, kBeaconNoReport{0x40}, kBeaconUnsupported{0x80}, kBeaconUnspecified{0xC0};
constexpr std::uint8_t kAccepted{0}, kAgainstPreference{1}, kBreaksBackhaul{3};

std::size_t size_of(const Cmdu& cmdu) {
	std::size_t size{0};
	for (const auto& tlv : cmdu.tlvs) size += 3 + tlv.value.size();
	return size;
}

// RadioControl does not have the association request. What the other side wants
// from it is whether the client can be steered, and that we know: a minimal frame
// body with the network name and the extended capabilities (bit 19: BSS transition).
Bytes describe_client(const std::string& ssid, bool supports_btm) {
	Writer body;
	body.u16(0).u16(0);  // capability information, listen interval
	const auto name = std::string_view{ssid}.substr(0, 32);
	body.u8(0).u8(static_cast<std::uint8_t>(name.size())).text(name);
	body.u8(127).u8(3).u8(0).u8(0).u8(supports_btm ? 0x08 : 0x00);
	return body.take();
}

// What our own access points may offer. A network for backhaul only is left out.
std::vector<BssConfig> without_backhaul(std::vector<BssConfig> networks) {
	std::erase_if(networks, [](const BssConfig& bss) { return !bss.fronthaul; });
	for (auto& bss : networks) bss.backhaul = false;
	return networks;
}

// The channel of an access point as wireless_info() describes it: 20 MHz wide, so
// that the centre is the primary channel. A device that gives the centre of
// something wider does not tell the primary one; 0 then, as for any nonsense.
std::uint8_t primary_channel(const tlv::LocalInterface& interface) {
	if (!is_wireless_media(interface.media_type) || interface.media_info.size() < 10) return 0;
	const auto width = interface.media_info[7];
	const auto channel = interface.media_info[8];
	return width == 0 && op_class_20mhz(channel) != 0 ? channel : std::uint8_t{0};
}

}  // namespace

struct Agent::Impl {
	struct RadioSetup {
		tlv::RadioBasicCapabilities capabilities;
		wsc::Enrollee enrollee;
		std::optional<std::vector<BssConfig>> networks;
	};
	struct Session {
		MacAddr controller;
		std::vector<RadioSetup> radios;
		Time deadline;
		Time next_repeat;
		int repeats{0};
	};
	struct StationNews {
		std::vector<std::pair<MacAddr, bool>> events;  // BSSID, joined; the latest last
		Time next;
	};
	struct Order {
		MessageType type;
		std::uint16_t mid;
		Time when;
	};
	struct BtmPending {
		MacAddr bssid;
		Time deadline;
	};
	struct Applying {
		std::map<MacAddr, std::vector<BssConfig>> wanted;  // as handed to the driver
		std::map<MacAddr, std::vector<BssConfig>> given;   // as received
		MacAddr controller;
		bool complete{false};
		Time deadline;
	};
	struct Heard {
		std::string name;
		Time when;
	};
	using Block = std::pair<MacAddr, MacAddr>;  // station, BSSID

	Impl(AbstractionLayer& layer, RadioControl& control, Options given, wsc::RandomSource source, std::shared_ptr<LocalLink> joined)
	    : al{layer}, radio{control}, options{std::move(given)}, random{std::move(source)}, link{std::move(joined)}, out{layer, link, Messenger::Side::agent} {
		if (link) {
			bound = al.al_mac();
			link->agent_present = true;
		} else {
			bound = options.controller;
			if (bound) al.protect(*bound, true);
		}
		options.local_controller = nullptr;
	}
	~Impl() {
		if (!link) {
			if (bound) al.protect(*bound, false);
			set_members({});
			return;
		}
		link->agent_present = false;
		link->to_agent.clear();
	}
	Impl(const Impl&) = delete;
	Impl& operator=(const Impl&) = delete;

	[[nodiscard]] bool is_order(const Received& message) const { return bound && message.al_mac == *bound; }
	// Right after a start the driver may not know the address of a radio yet.
	[[nodiscard]] std::vector<RadioInfo> radios() const {
		auto list = radio.radios();
		std::erase_if(list, [](const RadioInfo& info) { return info.ruid.is_zero(); });
		return list;
	}
	[[nodiscard]] std::vector<Port> ports() const { return options.ports ? options.ports() : std::vector<Port>{}; }

	void drain(Time now) {
		for (const auto& message : out.take()) handle(message, now);
	}
	void handle(const Received& message, Time now);
	void tick(Time now);

	// Finding a controller and getting the settings.
	void heard(Time now);
	void search(Time now);
	void on_search_answer(const Received& message, Time now);
	void on_renew(const Received& message, Time now);
	void start_session(const MacAddr& controller, Time now);
	void send_m1(Time now);
	void on_m2(const Received& message, Time now);
	void follow_session(Time now);
	void finish_session(Time now);
	void finish_apply(bool ok, Time now);
	void in_use(const Applying& settings, bool changed, Time now);
	void confirm(const MacAddr& controller);
	void watch_radios(Time now);
	void set_members(std::set<MacAddr> list);
	void search_soon(Time now);
	void retry_setup(Time now);
	[[nodiscard]] bool in_force(const MacAddr& ruid, const std::vector<BssConfig>& networks) const;
	[[nodiscard]] std::vector<BssConfig> all_networks() const;

	// Questions.
	void answer_topology(const Received& request, Time now);
	void answer_links(const Received& request, Time now);
	void answer_capabilities(const Received& request, Time now);
	void answer_channel_preference(const Received& request, Time now);
	void answer_client_capability(const Received& request, Time now);
	void answer_metrics(const Received& request, Time now);
	void answer_station_metrics(const Received& request, Time now);
	void send_metrics(const MacAddr& to, const std::vector<BssInfo>& networks, std::uint16_t mid, Time now);
	[[nodiscard]] tlv::StationLinkMetrics metrics_of(const StationInfo& station) const;

	// Orders.
	[[nodiscard]] bool repeated(const Received& order, Time now);
	void on_policy(const Received& order, Time now);
	void on_channel_selection(const Received& order, Time now);
	[[nodiscard]] std::uint8_t select_channel(const RadioInfo& info, const tlv::ChannelPreference& wish);
	void on_beacon_query(const Received& order, Time now);
	void on_steering(const Received& order, Time now);
	void on_association_control(const Received& order, Time now);

	// Reports.
	void queue_station_event(const MacAddr& station, const MacAddr& bssid, bool joined, Time now);
	void send_notifications(Time now);
	void notify(const std::optional<tlv::ClientAssociationEvent>& event, Time now);
	void report_channel(const MacAddr* ruid, Time now);
	void report_beacons(const MacAddr& station, std::uint8_t status, const std::vector<Bytes>& elements, Time now);
	void watch_thresholds(Time now);
	void on_notification(const Received& message, Time now);
	void on_topology(const Received& message, Time now);
	void find_uplinks(const Cmdu& topology);
	[[nodiscard]] bool is_mesh_device(const MacAddr& al_mac) const;

	[[nodiscard]] std::vector<StationInfo> stations();
	[[nodiscard]] bool is_backhaul(const MacAddr& station) const { return std::ranges::find(backhaul, station) != backhaul.end(); }
	[[nodiscard]] bool carries_backhaul(const RadioInfo& info);

	AbstractionLayer& al;
	RadioControl& radio;
	Options options;
	wsc::RandomSource random;
	std::shared_ptr<LocalLink> link;
	Messenger out;
	ConfiguredHandler configured_handler;

	std::optional<MacAddr> bound;  // the controller the user has confirmed
	std::map<MacAddr, Heard> controllers;
	std::optional<Time> started, last_heard;
	bool configured{false};  // settings of the controller are in force since the start
	bool accepted{false};    // it has given us settings since the start
	bool lost{false};
	bool not_approved{false};  // the controller answers a search, but not an M1
	bool needs_setup{true};
	bool warned_other{false};
	std::string setup_problem, connection_problem;

	Time next_search{};
	seconds search_interval{kFirstSearchInterval};
	std::deque<std::uint16_t> searches;
	std::optional<Session> session;
	std::optional<Applying> applying;
	std::vector<std::pair<MacAddr, MacAddr>> addresses;  // RUID and BSSID as seen last
	std::set<MacAddr> asked;                             // radios the controller was asked about
	Time next_radio_check{};
	std::optional<Time> renew_at;
	Time last_session{};
	seconds setup_retry{kFirstSetupRetry};
	std::map<MacAddr, std::vector<BssConfig>> received, applied;  // applied: without the backhaul role

	std::deque<Order> orders;
	std::uint8_t metric_interval{0};
	Time next_metrics{}, next_threshold_check{};
	std::map<MacAddr, tlv::MetricReportingPolicy::Radio> metric_policy;
	std::vector<MacAddr> no_btm;
	std::map<MacAddr, bool> station_weak, radio_busy;

	std::map<MacAddr, StationNews> news;
	std::map<MacAddr, Time> joined_at;
	std::optional<Time> plain_notification;
	std::map<MacAddr, BtmPending> btm_pending;
	std::map<MacAddr, Time> beacon_pending;
	std::map<Block, Time> blocks;
	std::deque<MacAddr> backhaul;  // wireless uplinks of other units, also while they are away
	Time next_topology_query{}, last_topology_query{};
	std::set<MacAddr> members;  // the other units, as the controller says
	std::map<Band, UplinkTarget> uplinks;
};

// ---- Finding a controller and getting the settings

void Agent::Impl::heard(Time now) {
	last_heard = now;
	if (!lost) return;
	lost = false;
	log(LogLevel::info, "主控恢復連線");
	search_soon(now);
}

void Agent::Impl::search_soon(Time now) {
	search_interval = kFirstSearchInterval;
	next_search = std::min(next_search, now + kFirstSearchInterval);
}

// The controller is known to give us settings, so ask it again without a search.
void Agent::Impl::retry_setup(Time now) {
	const auto at = now + setup_retry;
	renew_at = renew_at ? std::min(*renew_at, at) : at;
	setup_retry = std::min(2 * setup_retry, kLongestSetupRetry);
}

void Agent::Impl::search(Time now) {
	std::set<Band> bands;
	for (const auto& info : radios()) bands.insert(info.band);
	for (const auto band : bands) {
		Cmdu cmdu{MessageType::autoconfig_search, 0, {}};
		cmdu.add(tlv::AlMac{al.al_mac()}).add(tlv::SearchedRole{}).add(tlv::SearchedBand{static_cast<std::uint8_t>(band)});
		tlv::SupportedService service;
		service.agent = true;
		cmdu.add(service).add(tlv::SearchedService{});
		if (searches.size() >= kMaxSearches) searches.pop_front();
		// Before sending, as the answer may already come in meanwhile.
		searches.push_back(0);
		searches.back() = al.send_relayed_multicast(std::move(cmdu), now);
	}
	if (bound && !needs_setup && !lost) {
		search_interval = kFirstSearchInterval;
		next_search = now + kLongestSearchInterval;  // only a sign of life
	} else {
		next_search = now + search_interval;
		search_interval = bands.empty() ? kFirstSearchInterval : std::min(2 * search_interval, kLongestSearchInterval);
	}
}

void Agent::Impl::on_search_answer(const Received& message, Time now) {
	if (link) return;
	const auto role = message.cmdu.find<tlv::SupportedRole>();
	const auto service = message.cmdu.find<tlv::SupportedService>();
	if (message.cmdu.mid == 0 || std::ranges::find(searches, message.cmdu.mid) == searches.end()) return;
	if (!role || role->role != 0 || !service || !service->controller) return;
	if (!controllers.contains(message.al_mac) && controllers.size() >= kMaxControllers)
		controllers.erase(std::ranges::min_element(controllers, {}, [](const auto& entry) { return entry.second.when; }));
	controllers.insert_or_assign(message.al_mac, Heard{identified_name(message.cmdu), now});
	if (!is_order(message)) {
		// Which one to belong to is for the user to say.
		if (bound && !std::exchange(warned_other, true)) log(LogLevel::warning, "網路上有另一個主控 " + message.al_mac.str() + "，不理會");
		return;
	}
	heard(now);
	if (needs_setup && !session && !applying) start_session(message.al_mac, now);
}

void Agent::Impl::on_renew(const Received& message, Time now) {
	const auto role = message.cmdu.find<tlv::SupportedRole>();
	if (link || !role || role->role != 0 || !is_order(message)) return;
	needs_setup = true;
	setup_retry = kFirstSetupRetry;
	renew_at = std::max(now, last_session + kSessionDistance);
}

void Agent::Impl::start_session(const MacAddr& controller, Time now) {
	Session next{controller, {}, now + kSettingsTimeout, now + kRepeatM1, 0};
	last_session = now;
	renew_at.reset();
	try {
		for (const auto& info : radios()) {
			if (next.radios.size() >= kMaxRadios) break;
			next.radios.push_back({{info.ruid, std::max<std::uint8_t>(info.max_bss, 1), info.classes},
			                       wsc::Enrollee{al.al_mac(), info.band, options.supports_wpa3, options.device, random},
			                       std::nullopt});
		}
	} catch (const std::exception&) {
		log(LogLevel::error, "無法產生取得設定用的金鑰，稍後重試");
		setup_problem = "無法產生金鑰";
		searches.clear();
		return;
	}
	if (next.radios.empty()) return;
	asked.clear();
	for (const auto& setup : next.radios) asked.insert(setup.capabilities.ruid);
	session = std::move(next);
	send_m1(now);
}

void Agent::Impl::send_m1(Time now) {
	const auto controller = session->controller;
	std::vector<Cmdu> messages;
	for (const auto& setup : session->radios) {
		if (setup.networks) continue;
		messages.emplace_back(Cmdu{MessageType::autoconfig_wsc, 0, {}}).add(setup.capabilities).add(tlv::Wsc{setup.enrollee.m1()});
	}
	// An answer may come in while sending and end the session.
	for (auto& message : messages) out.send(controller, std::move(message), now);
}

void Agent::Impl::on_m2(const Received& message, Time now) {
	if (!session || message.al_mac != session->controller) return;
	const auto id = message.cmdu.find<tlv::RadioId>();
	if (!id) return;
	const auto setup = std::ranges::find_if(session->radios, [&id](const RadioSetup& item) { return item.capabilities.ruid == id->ruid; });
	if (setup == session->radios.end() || setup->networks) return;
	const auto replies = message.cmdu.all<tlv::Wsc>();
	if (replies.empty() || replies.size() > std::min<std::size_t>(setup->capabilities.max_bss, kMaxNetworksPerReply)) return;

	std::vector<BssConfig> networks;
	bool teardown{false};
	for (const auto& reply : replies) {
		auto settings = setup->enrollee.open_m2(reply.message);
		if (!settings || (!settings->teardown && !settings->bss.fronthaul && !settings->bss.backhaul)) {
			log(LogLevel::debug, "收到無效的 Wi-Fi 設定，不採用");
			return;
		}
		teardown = teardown || settings->teardown;
		if (!settings->teardown) networks.push_back(std::move(settings->bss));
	}
	if (teardown) networks.clear();
	setup->networks = std::move(networks);
	session->deadline = now + kSettingsTimeout;
	heard(now);
	if (std::ranges::all_of(session->radios, [](const RadioSetup& item) { return item.networks.has_value(); })) finish_session(now);
}

void Agent::Impl::follow_session(Time now) {
	if (!session) {
		// One change of the Wi-Fi at a time, or its outcome could not be told apart.
		if (renew_at && now >= *renew_at && bound && !applying) start_session(*bound, now);
		return;
	}
	if (now >= session->deadline) return finish_session(now);
	if (session->repeats >= kM1Repeats || now < session->next_repeat) return;
	++session->repeats;
	session->next_repeat = now + kRepeatM1;
	send_m1(now);
}

bool Agent::Impl::in_force(const MacAddr& ruid, const std::vector<BssConfig>& networks) const {
	const auto known = applied.find(ruid);
	if (known == applied.end() || known->second != networks) return false;
	// Somebody may have changed them behind our back.
	const auto present = radio.networks();
	return std::ranges::all_of(networks, [&](const BssConfig& wanted) {
		return std::ranges::any_of(present, [&](const BssInfo& bss) { return bss.ruid == ruid && bss.config.ssid == wanted.ssid; });
	});
}

std::vector<BssConfig> Agent::Impl::all_networks() const {
	std::vector<BssConfig> networks;
	for (const auto& [ruid, list] : received)
		for (const auto& bss : list)
			if (std::ranges::find(networks, bss) == networks.end()) networks.push_back(bss);
	return networks;
}

// Everything that could be got is in.
void Agent::Impl::finish_session(Time now) {
	const auto done = std::move(*session);
	session.reset();
	searches.clear();
	Applying next;
	next.controller = done.controller;
	next.deadline = now + kApplyTimeout;
	for (const auto& setup : done.radios) {
		if (!setup.networks) continue;
		next.wanted.emplace(setup.capabilities.ruid, without_backhaul(*setup.networks));
		next.given.emplace(setup.capabilities.ruid, *setup.networks);
	}
	next.complete = next.wanted.size() == done.radios.size();
	if (next.wanted.empty()) {
		// Settings in force stay. The next answer to a search leads to another try.
		not_approved = !accepted;
		if (accepted && !lost) retry_setup(now);
		return;
	}
	accepted = true;
	not_approved = false;
	needs_setup = false;
	next_search = now + kLongestSearchInterval;
	if (std::ranges::all_of(next.wanted, [this](const auto& entry) { return in_force(entry.first, entry.second); })) return in_use(next, false, now);

	log(LogLevel::info, "套用主控 " + done.controller.str() + " 給的 Wi-Fi 設定");
	configured = false;
	const auto wanted = next.wanted;
	// Before the call, because the outcome may be reported before it returns.
	applying = std::move(next);
	if (!radio.apply(wanted)) finish_apply(false, now);
}

void Agent::Impl::finish_apply(bool ok, Time now) {
	if (!applying) return;
	const auto done = std::move(*applying);
	applying.reset();
	if (bound != done.controller) {
		// Another controller was chosen meanwhile. What is in force now is not its.
		for (const auto& [ruid, networks] : done.wanted) applied.erase(ruid);
		return;
	}
	if (ok) return in_use(done, true, now);
	log(LogLevel::error, "無法套用主控給的 Wi-Fi 設定，稍後重試");
	setup_problem = "無法套用主控給的 Wi-Fi 設定";
	for (const auto& [ruid, networks] : done.wanted) applied.erase(ruid);  // nobody knows what is in force
	needs_setup = true;
	retry_setup(now);
}

void Agent::Impl::in_use(const Applying& settings, bool changed, Time now) {
	bool news_for_uplink{false};
	for (const auto& [ruid, networks] : settings.given) {
		const auto before = received.find(ruid);
		news_for_uplink = news_for_uplink || before == received.end() || before->second != networks;
	}
	// A radio may have got another address. Its old name must not keep an old key.
	const auto present = radios();
	const auto gone = [&](const auto& entry) {
		return !settings.given.contains(entry.first) && std::ranges::find(present, entry.first, &RadioInfo::ruid) == present.end();
	};
	std::erase_if(applied, gone);
	std::erase_if(received, gone);
	for (const auto& [ruid, networks] : settings.wanted) applied.insert_or_assign(ruid, networks);
	for (const auto& [ruid, networks] : settings.given) received.insert_or_assign(ruid, networks);
	configured = true;
	setup_problem = settings.complete ? "" : "主控沒有提供所有無線電的設定";
	if (settings.complete) {
		search_interval = kFirstSearchInterval;
		if (!needs_setup) setup_retry = kFirstSetupRetry;
	} else {
		needs_setup = true;
		retry_setup(now);
	}
	plain_notification = now + kNotificationDistance;
	next_topology_query = now;
	if ((changed || news_for_uplink) && configured_handler) configured_handler(*bound, all_networks());
}

void Agent::Impl::confirm(const MacAddr& controller) {
	if (link || controller.is_zero() || controller.is_multicast() || controller == al.al_mac() || bound == controller) return;
	if (bound) al.protect(*bound, false);
	bound = controller;
	al.protect(controller, true);
	set_members({});
	configured = accepted = not_approved = lost = false;
	needs_setup = true;
	session.reset();
	last_heard.reset();
	received.clear();
	uplinks.clear();
	orders.clear();
	metric_interval = 0;
	metric_policy.clear();
	no_btm.clear();
	setup_problem.clear();
	setup_retry = kFirstSetupRetry;
	search_interval = kFirstSearchInterval;
	next_search = Time{};
	renew_at.reset();
	if (controllers.contains(controller)) renew_at = Time{};  // it is there, no need to look for it
}

// A radio may appear after the settings have come, or change its address: the
// driver derives them from the number of networks.
void Agent::Impl::watch_radios(Time now) {
	next_radio_check = now + kRadioInterval;
	const auto present = radios();
	std::vector<std::pair<MacAddr, MacAddr>> seen;
	for (const auto& info : present) seen.emplace_back(info.ruid, MacAddr{});
	for (const auto& bss : radio.networks()) seen.emplace_back(bss.ruid, bss.bssid);
	// Others aim at our addresses, so they have to hear about it, event or not.
	if (seen != addresses && !std::exchange(addresses, seen).empty()) plain_notification = now;
	if (link || !accepted || session || applying) return;
	std::erase_if(asked, [&present](const MacAddr& ruid) { return std::ranges::find(present, ruid, &RadioInfo::ruid) == present.end(); });
	const auto known = [this](const RadioInfo& info) { return asked.contains(info.ruid); };
	if (std::ranges::all_of(present, known) || asked.size() >= kMaxRadios) return;
	if (!needs_setup) log(LogLevel::info, "有新的無線電，重新向主控要設定");
	needs_setup = true;
	const auto at = std::max(now, last_session + kSessionDistance);
	if (!lost) renew_at = renew_at ? std::min(*renew_at, at) : at;
}

void Agent::Impl::set_members(std::set<MacAddr> list) {
	list.erase(al.al_mac());
	for (const auto& mac : members)
		if (!list.contains(mac) && bound != mac) al.protect(mac, false);
	for (const auto& mac : list) al.protect(mac, true);
	members = std::move(list);
}

// ---- Messages

void Agent::Impl::handle(const Received& message, Time now) {
	const bool own = message.al_mac == al.al_mac();  // only through the local link
	if (link && !link->is_approved) return;          // the controller is gone
	if (!link && is_order(message)) heard(now);
	switch (message.cmdu.type) {
		case MessageType::autoconfig_response:
			return on_search_answer(message, now);
		case MessageType::autoconfig_wsc:
			return on_m2(message, now);
		case MessageType::autoconfig_renew:
			return on_renew(message, now);
		case MessageType::topology_notification:
			return on_notification(message, now);
		case MessageType::topology_response:
			return on_topology(message, now);
		default:
			break;
	}
	// Beside a controller nobody but its approved devices learns anything.
	if (link && !own && !link->is_approved(message.al_mac)) return;
	switch (message.cmdu.type) {
		case MessageType::topology_query:
			return answer_topology(message, now);
		case MessageType::link_metric_query:
			return answer_links(message, now);
		case MessageType::ap_capability_query:
			return answer_capabilities(message, now);
		case MessageType::channel_preference_query:
			return answer_channel_preference(message, now);
		case MessageType::client_capability_query:
			return answer_client_capability(message, now);
		case MessageType::ap_metrics_query:
			return answer_metrics(message, now);
		case MessageType::sta_metrics_query:
			return answer_station_metrics(message, now);
		default:
			break;
	}
	if (!is_order(message)) return;
	switch (message.cmdu.type) {
		case MessageType::policy_config_request:
			return on_policy(message, now);
		case MessageType::channel_selection_request:
			return on_channel_selection(message, now);
		case MessageType::beacon_metrics_query:
			return on_beacon_query(message, now);
		case MessageType::client_steering_request:
			return on_steering(message, now);
		case MessageType::client_association_control:
			return on_association_control(message, now);
		default:
			break;
	}
}

std::vector<StationInfo> Agent::Impl::stations() {
	auto list = radio.stations();
	for (const auto& station : list) {
		if (!station.is_backhaul || is_backhaul(station.mac)) continue;
		if (backhaul.size() >= kMaxBackhaul) backhaul.pop_front();
		backhaul.push_back(station.mac);
	}
	return list;
}

void Agent::Impl::answer_topology(const Received& request, Time now) {
	Cmdu cmdu{MessageType::topology_response, request.cmdu.mid, {}};
	const auto present_radios = radios();
	const auto networks = radio.networks();
	const auto local_ports = ports();

	tlv::DeviceInformation device{al.al_mac(), {}};
	std::vector<MacAddr> bridged;
	for (const auto& port : local_ports) {
		const auto role = port.station ? kRoleStation : kRoleAccessPoint;
		bridged.push_back(port.mac);
		// Our own access points are described below, from what the driver says.
		if (std::ranges::find(networks, port.mac, &BssInfo::bssid) != networks.end()) continue;
		device.interfaces.push_back({port.mac, port.media_type, port.wireless ? wireless_info(port.bssid, role, port.channel) : Bytes{}});
	}
	tlv::OperationalBss operational;
	for (const auto& info : present_radios) {
		tlv::OperationalBss::Radio entry{info.ruid, {}};
		for (const auto& bss : networks) {
			if (bss.ruid != info.ruid) continue;
			entry.bss.push_back({bss.bssid, bss.config.ssid});
			const auto port = std::ranges::find(local_ports, bss.bssid, &Port::mac);
			device.interfaces.push_back(
			    {bss.bssid, port != local_ports.end() ? port->media_type : kMediaWifi6, wireless_info(bss.bssid, kRoleAccessPoint, info.channel)});
		}
		operational.radios.push_back(std::move(entry));
	}
	tlv::AssociatedClients clients;
	const auto present = stations();
	for (const auto& bss : networks) {
		tlv::AssociatedClients::Bss entry{bss.bssid, {}};
		for (const auto& station : present)
			if (station.bssid == bss.bssid)
				entry.clients.push_back({station.mac, static_cast<std::uint16_t>(std::min<std::uint32_t>(station.connected_seconds, 0xFFFF))});
		if (!entry.clients.empty()) clients.bss.push_back(std::move(entry));
	}

	cmdu.add(device);
	if (bridged.size() > 1) cmdu.add(tlv::BridgingCapability{{bridged}});
	tlv::SupportedService service;
	service.agent = true;
	service.controller = link != nullptr;
	cmdu.add(service).add(operational).add(clients);
	add_neighbors(cmdu, al, local_ports);
	out.send(request.al_mac, std::move(cmdu), now);
}

void Agent::Impl::answer_links(const Received& request, Time now) {
	const auto query = request.cmdu.find<tlv::LinkMetricQuery>();
	if (!query) return;
	Cmdu cmdu{MessageType::link_metric_response, request.cmdu.mid, {}};
	const auto local_ports = ports();
	std::map<MacAddr, std::pair<tlv::TxLinkMetric, tlv::RxLinkMetric>> links;
	for (const auto& neighbor : al.neighbors()) {
		if (query->neighbor && *query->neighbor != neighbor.al_mac) continue;
		const auto port = std::ranges::find(local_ports, neighbor.port, &Port::name);
		const bool known = port != local_ports.end();
		tlv::TxLink tx;
		tx.local = known ? port->mac : al.al_mac();
		tx.neighbor = neighbor.interface_mac;
		tx.media_type = known ? port->media_type : kMediaUnknown;
		tx.bridged = neighbor.bridged;
		// Only what the kind of cable tells; there are no counters here.
		tx.throughput_mbps = tx.media_type == 0x0000 ? 100 : tx.media_type == 0x0001 ? 1000 : 0;
		tx.phy_rate_mbps = tx.throughput_mbps != 0 ? tx.throughput_mbps : 0xFFFF;
		tlv::RxLink rx;
		rx.local = tx.local;
		rx.neighbor = tx.neighbor;
		rx.media_type = tx.media_type;
		auto& both = links[neighbor.al_mac];
		both.first.links.push_back(tx);
		both.second.links.push_back(rx);
	}
	for (auto& [mac, both] : links) {
		both.first.al_mac = both.second.al_mac = al.al_mac();
		both.first.neighbor_al_mac = both.second.neighbor_al_mac = mac;
		if (query->which != 1) cmdu.add(both.first);
		if (query->which != 0) cmdu.add(both.second);
	}
	if (query->neighbor && links.empty()) cmdu.add(tlv::LinkMetricResult{});
	out.send(request.al_mac, std::move(cmdu), now);
}

void Agent::Impl::answer_capabilities(const Received& request, Time now) {
	Cmdu cmdu{MessageType::ap_capability_report, request.cmdu.mid, {}};
	cmdu.add(tlv::ApCapability{});
	for (const auto& info : radios()) {
		cmdu.add(tlv::RadioBasicCapabilities{info.ruid, info.max_bss, info.classes});
		if (!info.ht_caps.empty()) cmdu.add(tlv::HtCapabilities{info.ruid, info.ht_caps});
		if (!info.vht_caps.empty()) cmdu.add(tlv::VhtCapabilities{info.ruid, info.vht_caps});
		if (!info.he_caps.empty()) cmdu.add(tlv::HeCapabilities{info.ruid, info.he_caps});
	}
	out.send(request.al_mac, std::move(cmdu), now);
}

void Agent::Impl::answer_channel_preference(const Received& request, Time now) {
	Cmdu cmdu{MessageType::channel_preference_report, request.cmdu.mid, {}};
	for (const auto& info : radios()) {
		tlv::ChannelPreference preference{info.ruid, {}};
		// Radar channels are refused later, so say so now: preference 0 is "never".
		for (const auto& item : info.classes)
			if (item.op_class >= 118 && item.op_class <= 123) preference.entries.push_back({item.op_class, {}, 0, 0});
		cmdu.add(preference);
	}
	out.send(request.al_mac, std::move(cmdu), now);
}

void Agent::Impl::answer_client_capability(const Received& request, Time now) {
	const auto client = request.cmdu.find<tlv::ClientInfo>();
	if (!client) return;
	Cmdu cmdu{MessageType::client_capability_report, request.cmdu.mid, {}};
	cmdu.add(*client);
	const auto list = stations();
	const auto station = std::ranges::find_if(list, [&](const StationInfo& item) { return item.mac == client->station && item.bssid == client->bssid; });
	if (station == list.end()) {
		cmdu.add(tlv::ClientCapability{}).add(tlv::ErrorCode{kReasonCapabilityFailed, client->station});
	} else {
		const auto networks = radio.networks();
		const auto bss = std::ranges::find(networks, station->bssid, &BssInfo::bssid);
		cmdu.add(tlv::ClientCapability{true, describe_client(bss != networks.end() ? bss->config.ssid : "", station->supports_btm)});
	}
	out.send(request.al_mac, std::move(cmdu), now);
}

tlv::StationLinkMetrics Agent::Impl::metrics_of(const StationInfo& station) const {
	return {station.mac, {{station.bssid, 0, station.downlink_mbps, station.uplink_mbps, dbm_to_rcpi(station.signal_dbm)}}};
}

void Agent::Impl::send_metrics(const MacAddr& to, const std::vector<BssInfo>& networks, std::uint16_t mid, Time now) {
	const auto list = stations();
	Cmdu cmdu{MessageType::ap_metrics_response, mid, {}};
	const auto flush = [&] {
		if (!cmdu.tlvs.empty()) out.send(to, std::exchange(cmdu, Cmdu{MessageType::ap_metrics_response, 0, {}}), now);
	};
	for (const auto& bss : networks) {
		tlv::ApMetrics metrics;
		metrics.bssid = bss.bssid;
		metrics.channel_utilization = radio.channel_utilization(bss.ruid);
		metrics.station_count = static_cast<std::uint16_t>(std::ranges::count(list, bss.bssid, &StationInfo::bssid));
		const auto policy = metric_policy.find(bss.ruid);
		const bool traffic = policy != metric_policy.end() && policy->second.traffic_stats;

		Cmdu part;
		part.add(metrics);
		if (size_of(cmdu) + size_of(part) > kMaxTlvs) flush();
		cmdu.tlvs.push_back(part.tlvs.front());
		for (const auto& station : list) {
			if (station.bssid != bss.bssid) continue;
			part.tlvs.clear();
			part.add(metrics_of(station));
			if (traffic) {
				part.add(tlv::StationTrafficStats{station.mac, static_cast<std::uint32_t>(station.tx_bytes), static_cast<std::uint32_t>(station.rx_bytes),
				                                  station.tx_packets, station.rx_packets, 0, 0, 0});
			}
			if (size_of(cmdu) + size_of(part) > kMaxTlvs) {
				flush();
				cmdu.add(metrics);  // each message needs one
			}
			for (auto& tlv : part.tlvs) cmdu.tlvs.push_back(std::move(tlv));
		}
	}
	flush();
}

void Agent::Impl::answer_metrics(const Received& request, Time now) {
	const auto query = request.cmdu.find<tlv::ApMetricQuery>();
	if (!query) return;
	auto networks = radio.networks();
	std::erase_if(networks, [&query](const BssInfo& bss) { return std::ranges::find(query->bssids, bss.bssid) == query->bssids.end(); });
	send_metrics(request.al_mac, networks, request.cmdu.mid, now);
}

void Agent::Impl::answer_station_metrics(const Received& request, Time now) {
	const auto query = request.cmdu.find<tlv::StationMac>();
	if (!query) return;
	Cmdu cmdu{MessageType::sta_metrics_response, request.cmdu.mid, {}};
	const auto list = stations();
	if (const auto station = std::ranges::find(list, query->station, &StationInfo::mac); station != list.end()) {
		cmdu.add(metrics_of(*station));
	} else {
		cmdu.add(tlv::StationLinkMetrics{query->station, {}}).add(tlv::ErrorCode{kReasonNotAssociated, query->station});
	}
	out.send(request.al_mac, std::move(cmdu), now);
}

// ---- Orders

// The controller repeats an order when our ack got lost; doing it twice would be wrong.
bool Agent::Impl::repeated(const Received& order, Time now) {
	std::erase_if(orders, [now](const Order& item) { return now - item.when >= kOrderMemory; });
	const auto same = [&order](const Order& item) { return item.type == order.cmdu.type && item.mid == order.cmdu.mid; };
	if (std::ranges::any_of(orders, same)) return true;
	if (orders.size() >= kMaxOrders) orders.pop_front();
	orders.push_back({order.cmdu.type, order.cmdu.mid, now});
	return false;
}

void Agent::Impl::on_policy(const Received& order, Time now) {
	out.ack(order, {}, now);
	if (auto list = find_members(order.cmdu); list && !link) set_members(std::move(*list));
	if (const auto steering = order.cmdu.find<tlv::SteeringPolicy>()) no_btm = steering->no_btm;
	if (const auto reporting = order.cmdu.find<tlv::MetricReportingPolicy>()) {
		metric_interval = reporting->interval_seconds;
		next_metrics = now + seconds{metric_interval};
		metric_policy.clear();
		for (const auto& entry : reporting->radios)
			if (metric_policy.size() < kMaxRadios) metric_policy.insert_or_assign(entry.ruid, entry);
		station_weak.clear();
		radio_busy.clear();
	}
	// A controller that sends this does not know our channels yet.
	report_channel(nullptr, now);
}

bool Agent::Impl::carries_backhaul(const RadioInfo& info) {
	const auto networks = radio.networks();
	const auto here = [&](const MacAddr& bssid) {
		return std::ranges::any_of(networks, [&](const BssInfo& bss) { return bss.bssid == bssid && bss.ruid == info.ruid; });
	};
	if (std::ranges::any_of(stations(), [&](const StationInfo& station) { return station.is_backhaul && here(station.bssid); })) return true;
	return std::ranges::any_of(ports(), [&](const Port& port) { return port.wireless && port.station && band_of(port.channel) == info.band; });
}

// Channels named with a preference are wishes, 0 excludes. A request without
// wishes leaves the choice to us, and we stay unless the present one is excluded.
std::uint8_t Agent::Impl::select_channel(const RadioInfo& info, const tlv::ChannelPreference& wish) {
	std::vector<std::uint8_t> best, excluded;
	std::set<std::uint8_t> excluded_classes;
	// Pass 1: collect all exclusions first so later preference=0 entries filter earlier wishes too.
	for (const auto& entry : wish.entries) {
		if (entry.preference != 0) continue;
		if (entry.channels.empty()) excluded_classes.insert(entry.op_class);
		for (const auto channel : entry.channels) {
			const auto primaries = primary_channels(entry.op_class, channel);
			excluded.insert(excluded.end(), primaries.begin(), primaries.end());
		}
	}
	const auto is_excluded = [&](std::uint8_t channel) {
		return std::ranges::find(excluded, channel) != excluded.end() ||
		       std::ranges::any_of(excluded_classes, [channel](std::uint8_t op_class) { return op_class_20mhz(channel) == op_class; });
	};
	int highest{0};
	bool has_wishes{false};
	for (const auto& entry : wish.entries) {
		if (entry.preference == 0) continue;
		for (const auto channel : entry.channels) {
			has_wishes = true;
			const auto primaries = primary_channels(entry.op_class, channel);
			const bool usable = !primaries.empty() && std::ranges::none_of(primaries, needs_radar_check) && std::ranges::none_of(primaries, is_excluded) &&
			                    std::ranges::all_of(primaries, [&info](std::uint8_t primary) { return offers_channel(info, primary); });
			if (!usable || entry.preference < highest) continue;
			if (entry.preference > highest) best.clear();
			highest = entry.preference;
			best.insert(best.end(), primaries.begin(), primaries.end());
		}
	}
	if (!has_wishes) {
		if (!is_excluded(info.channel)) return kAccepted;
		for (int channel = 1; channel <= 165; ++channel) {
			const auto candidate_channel = static_cast<std::uint8_t>(channel);
			if (offers_channel(info, candidate_channel) && !needs_radar_check(candidate_channel) && !is_excluded(candidate_channel))
				best.push_back(candidate_channel);
		}
	}
	if (std::ranges::find(best, info.channel) != best.end()) return kAccepted;
	if (best.empty()) return kAgainstPreference;
	if (carries_backhaul(info)) return kBreaksBackhaul;
	return radio.set_channel(info.ruid, best.front()) ? kAccepted : kAgainstPreference;
}

void Agent::Impl::on_channel_selection(const Received& order, Time now) {
	Cmdu cmdu{MessageType::channel_selection_response, order.cmdu.mid, {}};
	const auto present = radios();
	std::vector<std::pair<const RadioInfo*, tlv::ChannelPreference>> wishes;
	for (auto& wish : order.cmdu.all<tlv::ChannelPreference>()) {
		const auto info = std::ranges::find(present, wish.ruid, &RadioInfo::ruid);
		if (info == present.end()) continue;
		const auto same = std::ranges::find(wishes, &*info, &std::pair<const RadioInfo*, tlv::ChannelPreference>::first);
		if (same == wishes.end()) {
			wishes.emplace_back(&*info, std::move(wish));
		} else {
			same->second.entries.insert(same->second.entries.end(), wish.entries.begin(), wish.entries.end());
		}
	}
	for (const auto& [info, wish] : wishes) cmdu.add(tlv::ChannelSelectionResponse{info->ruid, select_channel(*info, wish)});
	out.send(order.al_mac, std::move(cmdu), now);
}

void Agent::Impl::on_beacon_query(const Received& order, Time now) {
	const auto query = order.cmdu.find<tlv::BeaconMetricsQuery>();
	if (!query) return out.ack(order, {}, now);
	const auto list = stations();
	const auto station = std::ranges::find(list, query->station, &StationInfo::mac);
	if (station == list.end()) return out.ack(order, {tlv::ErrorCode{kReasonNotAssociated, query->station}}, now);
	out.ack(order, {}, now);
	if (repeated(order, now)) return;
	// The driver would only write an error to the log.
	if (station->is_backhaul || !station->supports_beacon) return report_beacons(query->station, kBeaconUnsupported, {}, now);

	BeaconRequest request{query->station, query->op_class, query->channel, query->bssid, query->ssid};
	if (request.channel == 0xFF) {
		// The driver asks about one channel at a time.
		for (const auto& report : query->reports) {
			if (report.channels.empty()) continue;
			request.op_class = report.op_class;
			request.channel = report.channels.front();
			break;
		}
	}
	if (beacon_pending.size() >= kMaxPending && !beacon_pending.contains(query->station)) return report_beacons(query->station, kBeaconUnspecified, {}, now);
	beacon_pending.insert_or_assign(query->station, now + kBeaconTimeout);
	if (!radio.request_beacon_report(request)) {
		beacon_pending.erase(query->station);
		report_beacons(query->station, kBeaconUnspecified, {}, now);
	}
}

void Agent::Impl::report_beacons(const MacAddr& station, std::uint8_t status, const std::vector<Bytes>& elements, Time now) {
	if (!bound) return;
	tlv::BeaconMetricsResponse response{station, status, {}};
	std::size_t size{3 + 6 + 2};
	for (const auto& element : elements) {
		if (size + element.size() > kMaxTlvs || response.reports.size() >= 0xFF) break;
		size += element.size();
		response.reports.push_back(element);
	}
	Cmdu cmdu{MessageType::beacon_metrics_response, 0, {}};
	out.send(*bound, std::move(cmdu.add(response)), now, true);
}

void Agent::Impl::on_steering(const Received& order, Time now) {
	const auto request = order.cmdu.find<tlv::SteeringRequest>();
	if (!request) return out.ack(order, {}, now);
	const auto list = stations();
	std::vector<tlv::ErrorCode> errors;
	std::vector<std::pair<const StationInfo*, std::size_t>> present;  // with the position in the request
	for (std::size_t i = 0; i < request->stations.size(); ++i) {
		const auto station =
		    std::ranges::find_if(list, [&](const StationInfo& item) { return item.mac == request->stations[i] && item.bssid == request->bssid; });
		if (station == list.end()) {
			errors.push_back({kReasonNotAssociated, request->stations[i]});
		} else {
			present.emplace_back(&*station, i);
		}
	}
	out.ack(order, errors, now);
	// Without the mandate it is up to us, and we never move anybody on our own.
	if (repeated(order, now) || !request->mandate || request->targets.empty()) return;
	const bool one_each = request->targets.size() == request->stations.size();
	if (!one_each && request->targets.size() != 1) return;
	for (const auto& [station, position] : present) {
		if (station->is_backhaul || is_backhaul(station->mac)) {
			log(LogLevel::warning, "不引導另一台 Mesh 裝置 " + station->mac.str());
			continue;
		}
		if (!station->supports_btm || std::ranges::find(no_btm, station->mac) != no_btm.end()) continue;
		if (btm_pending.size() >= kMaxPending && !btm_pending.contains(station->mac)) continue;
		const auto& target = request->targets[one_each ? position : 0];
		btm_pending.insert_or_assign(station->mac, BtmPending{station->bssid, now + kBtmTimeout});
		const BtmRequest btm{station->mac,
		                     station->bssid,
		                     {{target.bssid, target.op_class, target.channel}},
		                     request->disassociation_imminent,
		                     request->abridged,
		                     request->disassociation_timer};
		if (!radio.send_btm(btm)) btm_pending.erase(station->mac);
	}
}

void Agent::Impl::on_association_control(const Received& order, Time now) {
	out.ack(order, {}, now);
	if (repeated(order, now)) return;
	(void)stations();  // who is a backhaul station now
	const auto networks = radio.networks();
	for (const auto& control : order.cmdu.all<tlv::AssociationControl>()) {
		if (std::ranges::find(networks, control.bssid, &BssInfo::bssid) == networks.end()) continue;
		for (const auto& station : control.stations) {
			const Block key{station, control.bssid};
			if (control.allow) {
				if (blocks.erase(key) != 0) radio.unblock(station, control.bssid);
				continue;
			}
			if (is_backhaul(station)) {
				log(LogLevel::warning, "不封鎖另一台 Mesh 裝置 " + station.str());
				continue;
			}
			const auto duration = std::min(seconds{control.seconds}, kLongestBlock);
			if (duration == seconds{0} || (blocks.size() >= kMaxBlocks && !blocks.contains(key))) continue;
			if (radio.block(station, control.bssid, duration)) blocks.insert_or_assign(key, now + duration);
		}
	}
}

// ---- Reports

void Agent::Impl::queue_station_event(const MacAddr& station, const MacAddr& bssid, bool joined, Time now) {
	if (joined) {
		if (joined_at.contains(station) || joined_at.size() < kMaxStations) joined_at.insert_or_assign(station, now);
	} else {
		station_weak.erase(station);
	}
	if (!news.contains(station) && news.size() >= kMaxStations) {
		// The controller asks for the whole list then, so this is not lost either.
		if (!plain_notification) plain_notification = now + kNotificationDistance;
		return;
	}
	auto& entry = news[station];
	std::erase_if(entry.events, [&bssid](const auto& event) { return event.first == bssid; });
	if (entry.events.size() >= kMaxReportsPerStation) entry.events.erase(entry.events.begin());
	entry.events.emplace_back(bssid, joined);
	send_notifications(now);
}

void Agent::Impl::send_notifications(Time now) {
	for (auto& [station, entry] : news) {
		if (entry.events.empty() || now < entry.next) continue;
		const auto [bssid, joined] = entry.events.front();
		entry.events.erase(entry.events.begin());
		entry.next = now + kNotificationDistance;
		notify(tlv::ClientAssociationEvent{station, bssid, joined}, now);
	}
	std::erase_if(news, [now](const auto& item) { return item.second.events.empty() && now >= item.second.next; });
	if (plain_notification && now >= *plain_notification) {
		plain_notification.reset();
		notify(std::nullopt, now);
	}
}

void Agent::Impl::notify(const std::optional<tlv::ClientAssociationEvent>& event, Time now) {
	Cmdu cmdu{MessageType::topology_notification, 0, {}};
	cmdu.add(tlv::AlMac{al.al_mac()});
	if (event) cmdu.add(*event);
	if (link) out.send(al.al_mac(), cmdu, now);
	al.send_reliable_multicast(std::move(cmdu), now);
}

void Agent::Impl::report_channel(const MacAddr* ruid, Time now) {
	if (!bound) return;
	Cmdu cmdu{MessageType::operating_channel_report, 0, {}};
	for (const auto& info : radios()) {
		if ((ruid != nullptr && info.ruid != *ruid) || info.channel == 0) continue;
		const auto op_class = info.op_class != 0 ? info.op_class : op_class_20mhz(info.channel);
		cmdu.add(tlv::OperatingChannelReport{info.ruid, {{op_class, info.channel}}, info.tx_power_dbm});
	}
	if (!cmdu.tlvs.empty()) out.send(*bound, std::move(cmdu), now, true);
}

void Agent::Impl::watch_thresholds(Time now) {
	next_threshold_check = now + kThresholdInterval;
	const bool wanted =
	    std::ranges::any_of(metric_policy, [](const auto& entry) { return entry.second.rcpi_threshold != 0 || entry.second.utilization_threshold != 0; });
	if (!bound || !wanted) return;
	const auto networks = radio.networks();
	for (const auto& entry : metric_policy) {
		const MacAddr& ruid = entry.first;
		const auto& policy = entry.second;
		if (policy.utilization_threshold == 0) continue;
		const bool busy = radio.channel_utilization(ruid) >= policy.utilization_threshold;
		if (std::exchange(radio_busy[ruid], busy) == busy) continue;
		auto affected = networks;
		std::erase_if(affected, [&ruid](const BssInfo& bss) { return bss.ruid != ruid; });
		send_metrics(*bound, affected, 0, now);
	}
	std::map<MacAddr, bool> weak;
	for (const auto& station : stations()) {
		const auto bss = std::ranges::find(networks, station.bssid, &BssInfo::bssid);
		if (bss == networks.end() || weak.size() >= kMaxStations) continue;
		const auto policy = metric_policy.find(bss->ruid);
		if (policy == metric_policy.end() || policy->second.rcpi_threshold == 0) continue;
		const auto before = station_weak.find(station.mac);
		const bool was_weak = before != station_weak.end() && before->second;
		const int limit = policy->second.rcpi_threshold + (was_weak ? policy->second.rcpi_hysteresis : 0);
		const bool is_weak = dbm_to_rcpi(station.signal_dbm) < limit;
		weak[station.mac] = is_weak;
		if (is_weak == was_weak) continue;
		Cmdu cmdu{MessageType::sta_metrics_response, 0, {}};
		out.send(*bound, std::move(cmdu.add(metrics_of(station))), now);
	}
	station_weak = std::move(weak);
}

bool Agent::Impl::is_mesh_device(const MacAddr& mac) const {
	if (link) return link->is_approved && link->is_approved(mac);
	// Being a neighbour proves nothing: anything on the LAN can say it speaks 1905.
	return bound && (*bound == mac || members.contains(mac));
}

// The driver may drop the frames of a client at its new access point as long as
// the old one still holds the association, so let go of it at once.
void Agent::Impl::on_notification(const Received& message, Time now) {
	const auto event = message.cmdu.find<tlv::ClientAssociationEvent>();
	// Something other than a client changed at the controller unit, maybe its channel.
	if (!event && !link && is_order(message)) next_topology_query = std::min(next_topology_query, std::max(now, last_topology_query + kNotificationDistance));
	if (!event || !event->joined || message.al_mac == al.al_mac() || !is_mesh_device(message.al_mac)) return;
	const auto networks = radio.networks();
	if (std::ranges::find(networks, event->bssid, &BssInfo::bssid) != networks.end()) return;
	const auto recent = joined_at.find(event->station);
	if (recent != joined_at.end() && now - recent->second < kJustJoined) return;
	for (const auto& station : stations()) {
		if (station.mac != event->station || station.is_backhaul) continue;
		log(LogLevel::debug, station.mac.str() + " 已連到另一台，在這裡中斷");
		radio.disconnect(station.mac, station.bssid);
	}
}

void Agent::Impl::find_uplinks(const Cmdu& topology) {
	const auto device = topology.find<tlv::DeviceInformation>();
	const auto operational = topology.find<tlv::OperationalBss>();
	if (!device || !operational) return;
	const auto networks = all_networks();
	std::map<Band, UplinkTarget> found;
	std::set<Band> seen_bands;
	for (const auto& info : operational->radios) {
		for (const auto& bss : info.bss) {
			if (bss.bssid.is_zero() || bss.bssid.is_multicast()) continue;
			const auto interface = std::ranges::find(device->interfaces, bss.bssid, &tlv::LocalInterface::mac);
			if (interface == device->interfaces.end()) continue;
			const auto channel = primary_channel(*interface);
			if (channel == 0) continue;
			const auto band = band_of(channel);
			seen_bands.insert(band);
			if (std::ranges::none_of(networks, [&bss](const BssConfig& item) { return item.backhaul && item.ssid == bss.ssid; })) continue;
			found.emplace(band, UplinkTarget{bss.bssid, channel});
		}
	}
	for (const auto band : seen_bands) {
		if (!found.contains(band)) uplinks.erase(band);
	}
	for (const auto& [band, target] : found) uplinks.insert_or_assign(band, target);
}

void Agent::Impl::on_topology(const Received& message, Time now) {
	if (link || !is_order(message)) return;
	next_topology_query = now + kTopologyInterval;
	find_uplinks(message.cmdu);
}

void Agent::Impl::tick(Time now) {
	if (!started) {
		started = now;
		next_search = now;
	}
	drain(now);
	if (now >= next_radio_check) watch_radios(now);
	if (!link) {
		if (last_heard && !lost && now - *last_heard >= kControllerTimeout) {
			not_approved = false;
			lost = true;
			last_heard.reset();
			needs_setup = true;
			search_soon(now);
			log(LogLevel::warning, "失去與主控的連線，沿用現有設定");
		}
		if (applying && now >= applying->deadline) finish_apply(false, now);
		std::erase_if(controllers, [now](const auto& entry) { return now - entry.second.when >= kControllerTimeout; });
		if (now >= next_search) search(now);
		follow_session(now);
		const bool missing = !last_heard && (bound || controllers.empty()) && now - *started >= kNotFoundAfter;
		connection_problem = lost ? "失去與主控的連線，沿用現有的 Wi-Fi 設定" : missing ? "找不到主控" : "";
		if (accepted && !lost && now >= next_topology_query) {
			last_topology_query = now;
			next_topology_query = now + kTopologyRetry;  // until there is an answer
			al.send(*bound, Cmdu{MessageType::topology_query, 0, {}}, now);
		}
	}

	send_notifications(now);
	std::erase_if(joined_at, [now](const auto& entry) { return now - entry.second >= kJustJoined; });
	std::erase_if(btm_pending, [now](const auto& entry) { return now >= entry.second.deadline; });
	std::vector<MacAddr> silent;
	for (const auto& [station, deadline] : beacon_pending)
		if (now >= deadline) silent.push_back(station);
	for (const auto& station : silent) {
		beacon_pending.erase(station);
		report_beacons(station, kBeaconNoReport, {}, now);
	}
	std::vector<Block> over;
	for (const auto& [block, until] : blocks)
		if (now >= until) over.push_back(block);
	for (const auto& block : over) {
		blocks.erase(block);
		radio.unblock(block.first, block.second);
	}
	if (bound && metric_interval != 0 && now >= next_metrics) {
		next_metrics = now + seconds{metric_interval};
		for (const auto& bss : radio.networks()) send_metrics(*bound, {bss}, 0, now);
	}
	if (now >= next_threshold_check) watch_thresholds(now);
}

// ---- Interface

Agent::Agent(AbstractionLayer& al, RadioControl& radio, Options options, wsc::RandomSource random) {
	auto link = options.local_controller != nullptr ? options.local_controller->local_link() : nullptr;
	impl_ = std::make_unique<Impl>(al, radio, std::move(options), std::move(random), std::move(link));
}
Agent::~Agent() = default;

void Agent::confirm(const MacAddr& controller) { impl_->confirm(controller); }

void Agent::on_configured(ConfiguredHandler handler) { impl_->configured_handler = std::move(handler); }

void Agent::receive(const Received& message, Time now) {
	impl_->drain(now);
	impl_->handle(message, now);
}

void Agent::tick(Time now) { impl_->tick(now); }

void Agent::radio_event(const RadioEvent& event, Time now) {
	auto& self = *impl_;
	if (const auto* joined = std::get_if<StationJoined>(&event)) {
		self.queue_station_event(joined->station, joined->bssid, true, now);
	} else if (const auto* left = std::get_if<StationLeft>(&event)) {
		self.queue_station_event(left->station, left->bssid, false, now);
	} else if (const auto* btm = std::get_if<BtmResponse>(&event)) {
		const auto pending = self.btm_pending.find(btm->station);
		if (pending == self.btm_pending.end() || !self.bound) return;
		tlv::SteeringBtmReport report{pending->second.bssid, btm->station, btm->status, btm->target};
		self.btm_pending.erase(pending);
		Cmdu cmdu{MessageType::client_steering_btm_report, 0, {}};
		self.out.send(*self.bound, std::move(cmdu.add(report)), now, true);
	} else if (const auto* beacons = std::get_if<BeaconReports>(&event)) {
		if (self.beacon_pending.erase(beacons->station) == 0) return;
		self.report_beacons(beacons->station, beacons->elements.empty() ? kBeaconNoReport : kBeaconSuccess, beacons->elements, now);
	} else if (const auto* channel = std::get_if<ChannelChanged>(&event)) {
		self.report_channel(&channel->ruid, now);
		// Only the controller gets that report. The agents, whose uplinks have to
		// follow the controller unit, look at its topology again when they hear this.
		self.plain_notification = now;
	} else if (const auto* finished = std::get_if<ApplyFinished>(&event)) {
		self.next_radio_check = now;
		self.finish_apply(finished->ok, now);
		if (!self.plain_notification) self.plain_notification = now + kNotificationDistance;
	} else {
		self.next_radio_check = now;
		if (!self.plain_notification) self.plain_notification = now + kNotificationDistance;
	}
}

AgentStatus Agent::status() const {
	const auto& self = *impl_;
	AgentStatus status;
	status.controller = self.bound;
	if (self.link) {
		status.state = AgentState::configured;
		status.controller_reachable = true;
		return status;
	}
	status.controller_reachable = self.last_heard.has_value();
	for (const auto& [mac, item] : self.controllers) status.controllers.push_back({mac, item.name});
	status.uplinks = self.uplinks;
	status.problem = !self.connection_problem.empty() ? self.connection_problem : self.setup_problem;
	if (!self.bound) {
		if (!self.controllers.empty()) status.state = AgentState::waiting_for_confirmation;
	} else if (self.configured) {
		status.state = self.lost ? AgentState::searching : AgentState::configured;
	} else if (self.not_approved) {
		status.state = AgentState::waiting_for_approval;
	} else if (self.session || self.applying || (self.accepted && !self.lost)) {
		status.state = AgentState::waiting_for_settings;
	}
	return status;
}

}  // namespace mesh
