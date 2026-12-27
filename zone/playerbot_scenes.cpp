/*
 * Scenes: short written conversations between two or three bots.
 *
 * The rest of the chat engine answers a line with a random row of the same
 * category, so two bots talking never talk about the same thing. A scene is
 * the opposite: the whole exchange is written in advance, every line answers
 * the one before it, and the engine only casts it, fills in what is true here
 * and now (a named mob of this zone and what it drops, the weapon in a bot's
 * hand, the guild, the player they follow) and types it out at a human pace.
 *
 * Content: playerbot_chat_scenes and playerbot_chat_facts. Without those
 * tables this file does nothing.
 *
 * Script format, one line per utterance:
 *     A: any luck with {named}?
 *     B: [no|nope|not yet], been here since {time_of_day}
 *     A: /em sighs.
 * [x|y|z] picks one at random. A placeholder that has no value in this place
 * makes the scene unavailable; it is never printed empty.
 */

#include "playerbot_chat.h"

#include <algorithm>

#include "../common/classes.h"
#include "../common/item_data.h"
#include "../common/item_instance.h"
#include "../common/eqemu_logsys.h"
#include "../common/races.h"
#include "../common/rulesys.h"
#include "../common/strings.h"

#include "bot.h"
#include "client.h"
#include "entity.h"
#include "guild_mgr.h"
#include "npc.h"
#include "zone.h"
#include "zonedb.h"

extern EntityList   entity_list;
extern Zone        *zone;
extern ZoneDatabase database;

using namespace PlayerBotChat;

namespace {
	constexpr size_t kMaxLiveScenes      = 3;
	constexpr uint32 kSceneRestMinutes   = 360;     // a scene is not reused before this, in any zone
	constexpr uint64 kGuildGapMs         = 150000;  // between two guild chat scenes
	constexpr uint64 kEventGapMs         = 60000;   // between two scenes of the same event
	constexpr int    kGuildScenePct      = 35;      // per opener tick, once the gap is over
	constexpr int    kHeardScenePct      = 85;      // a player said a word a scene knows
	constexpr int    kReadMinMs          = 1300;
	constexpr int    kReadMaxMs          = 3200;
	constexpr uint64 kTypingCapMs        = 7000;
	constexpr uint64 kInterruptedMs      = 6000;    // a player spoke: let them, then go on
	constexpr uint8  kMaxPauses          = 20;

	struct ChannelName {
		const char *name;
		uint8       num;
	};
	const ChannelName kSceneChannels[] = {
		{"say", ChatChannel_Say},     {"group", ChatChannel_Group},     {"guild", ChatChannel_Guild},
		{"ooc", ChatChannel_OOC},     {"shout", ChatChannel_Shout},     {"auction", ChatChannel_Auction},
		{"raid", ChatChannel_Raid},
	};

	std::string Cell(const char *s)
	{
		return s ? std::string(s) : std::string();
	}

	std::vector<std::string> LowerCsv(const std::string &csv)
	{
		std::vector<std::string> out;
		for (std::string part : Strings::Split(csv, ",")) {
			Strings::Trim(part);
			if (!part.empty()) {
				out.push_back(Strings::ToLower(part));
			}
		}
		return out;
	}

	std::string NoSpaces(std::string s)
	{
		s.erase(std::remove(s.begin(), s.end(), ' '), s.end());
		return s;
	}

	uint32 ClassMaskFromCsv(const std::string &csv, bool &bad)
	{
		uint32 mask = 0;
		for (const auto &name : LowerCsv(csv)) {
			bool found = false;
			for (uint8 c = Class::Warrior; c <= Class::Enchanter; ++c) {
				if (NoSpaces(Strings::ToLower(GetClassIDName(c))) == NoSpaces(name)) {
					mask |= 1u << (c - 1);
					found = true;
				}
			}
			bad = bad || !found;
		}
		return mask ? mask : 0xFFFFFFFFu;
	}

	std::vector<uint16> RacesFromCsv(const std::string &csv, bool &bad)
	{
		static const uint16 player_races[] = {
			Race::Human, Race::Barbarian, Race::Erudite, Race::WoodElf, Race::HighElf, Race::DarkElf, Race::HalfElf,
			Race::Dwarf, Race::Troll,     Race::Ogre,    Race::Halfling, Race::Gnome,  Race::Iksar
		};
		std::vector<uint16> out;
		for (const auto &name : LowerCsv(csv)) {
			const size_t before = out.size();
			for (uint16 race : player_races) {
				if (NoSpaces(Strings::ToLower(GetRaceIDName(race))) == NoSpaces(name)) {
					out.push_back(race);
				}
			}
			bad = bad || out.size() == before;
		}
		return out;
	}

	// [a|b|c], innermost first, so choices can be nested.
	std::string RollChoices(std::string text)
	{
		for (int guard = 0; guard < 32; ++guard) {
			const size_t close = text.find(']');
			if (close == std::string::npos) {
				break;
			}
			const size_t open = text.rfind('[', close);
			if (open == std::string::npos) {
				break;
			}
			std::vector<std::string> options;
			std::string              cur;
			for (size_t i = open + 1; i < close; ++i) {
				if (text[i] == '|') {
					options.push_back(cur);
					cur.clear();
				}
				else {
					cur.push_back(text[i]);
				}
			}
			options.push_back(cur);
			text = text.substr(0, open) +
			       options[zone->random.Int(0, static_cast<int>(options.size()) - 1)] +
			       text.substr(close + 1);
		}
		return text;
	}

	void CollectPlaceholders(const std::string &text, std::unordered_set<std::string> &out)
	{
		for (size_t i = text.find('{'); i != std::string::npos; i = text.find('{', i + 1)) {
			const size_t close = text.find('}', i);
			if (close == std::string::npos) {
				return;
			}
			out.insert(Strings::ToLower(text.substr(i + 1, close - i - 1)));
		}
	}

	// Word match for the "heard" keywords: "train" must not fire on "training".
	bool HasWord(const std::string &lower_msg, const std::string &word)
	{
		for (size_t i = lower_msg.find(word); i != std::string::npos; i = lower_msg.find(word, i + 1)) {
			const size_t end   = i + word.size();
			const bool   left  = i == 0 || !std::isalnum(static_cast<unsigned char>(lower_msg[i - 1]));
			const bool   right = end >= lower_msg.size() || !std::isalnum(static_cast<unsigned char>(lower_msg[end]));
			if (left && right) {
				return true;
			}
		}
		return false;
	}

	std::string WornItem(Mob *m, uint8 slot)
	{
		const EQ::ItemData *item = nullptr;
		if (m->IsBot()) {
			const auto *inst = m->CastToBot()->GetBotItem(slot);
			item = inst ? inst->GetItem() : nullptr;
		}
		else if (m->IsNPC()) {
			const uint32 id = m->CastToNPC()->GetEquippedItemID(slot);
			item = id ? database.GetItem(id) : nullptr;
		}
		std::string name = item ? std::string(item->Name) : std::string();
		while (!name.empty() && (name.back() == '*' || name.back() == ' ')) {
			name.pop_back();
		}
		return name;
	}

	uint32 GuildOf(Mob *m)
	{
		return m && m->IsBot() && m->CastToBot()->IsInAGuild() ? m->CastToBot()->GuildID() : GUILD_NONE;
	}
}

// ------------------------------------------------------------
// content
// ------------------------------------------------------------

std::string PlayerBotChatEngine::LoadScenes()
{
	m_scenes.clear();
	m_facts.clear();
	m_live_scenes.clear();

	auto have = database.QueryDatabase(
		"SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = DATABASE() "
		"AND table_name IN ('playerbot_chat_scenes', 'playerbot_chat_facts')"
	);
	if (!have.Success() || have.RowCount() == 0 || Strings::ToInt(Cell(have.begin()[0])) != 2) {
		return "no scene tables";
	}

	const std::string zone_name = zone ? Strings::ToLower(zone->GetShortName()) : "";

	auto facts = database.QueryDatabase(fmt::format(
		"SELECT kind, value, extra, level_min, level_max FROM playerbot_chat_facts "
		"WHERE enabled = 1 AND (zone = '' OR zone = '{}')",
		Strings::Escape(zone_name)
	));
	for (auto row : facts) {
		SceneFact f;
		f.value     = Cell(row[1]);
		f.extra     = Cell(row[2]);
		f.level_min = static_cast<uint8>(Strings::ToInt(Cell(row[3])));
		f.level_max = static_cast<uint8>(Strings::ToInt(Cell(row[4])));
		m_facts[Strings::ToLower(Cell(row[0]))].push_back(std::move(f));
	}

	uint32 bad  = 0;
	auto   rows = database.QueryDatabase(
		"SELECT id, name, channels, event, keywords, weight, level_min, level_max, zones, "
		"classes_a, classes_b, classes_c, races_a, races_b, races_c, script FROM playerbot_chat_scenes WHERE enabled = 1"
	);
	for (auto row : rows) {
		Scene s;
		s.id        = Strings::ToUnsignedInt(Cell(row[0]));
		s.name      = Cell(row[1]);
		s.event     = Strings::ToLower(Cell(row[3]));
		s.keywords  = LowerCsv(Cell(row[4]));
		s.weight    = std::max(1, Strings::ToInt(Cell(row[5]), 100));
		s.level_min = static_cast<uint8>(Strings::ToInt(Cell(row[6])));
		s.level_max = static_cast<uint8>(Strings::ToInt(Cell(row[7])));

		const auto zones = LowerCsv(Cell(row[8]));
		if (!zones.empty() && std::find(zones.begin(), zones.end(), zone_name) == zones.end()) {
			continue;
		}

		bool broken = false;
		for (const auto &c : LowerCsv(Cell(row[2]))) {
			bool found = false;
			for (const auto &known : kSceneChannels) {
				if (c == known.name) {
					s.channels |= 1u << known.num;
					found = true;
				}
			}
			broken = broken || !found;
		}
		for (int r = 0; r < kSceneRoles; ++r) {
			s.classes[r] = ClassMaskFromCsv(Cell(row[9 + r]), broken);
			s.races[r]   = RacesFromCsv(Cell(row[12 + r]), broken);
		}

		for (std::string line : Strings::Split(Cell(row[15]), "\n")) {
			Strings::Trim(line);
			if (line.empty()) {
				continue;
			}
			if (line.size() < 3 || line[1] != ':' || line[0] < 'A' || line[0] >= 'A' + kSceneRoles) {
				broken = true;
				break;
			}
			SceneLine l;
			l.role = static_cast<uint8>(line[0] - 'A');
			l.text = line.substr(2);
			Strings::Trim(l.text);
			s.roles = std::max<uint8>(s.roles, l.role + 1);
			CollectPlaceholders(l.text, s.needs);
			s.lines.push_back(std::move(l));
		}

		if (broken || s.lines.empty() || s.channels == 0) {
			LogError("[pbchat] scene [{}] ({}) is not readable (channels, classes or script) and is skipped", s.name, s.id);
			++bad;
			continue;
		}
		m_scenes.push_back(std::move(s));
	}

	return fmt::format("{} scenes, {} unreadable, {} kinds of facts", m_scenes.size(), bad, m_facts.size());
}

// ------------------------------------------------------------
// casting
// ------------------------------------------------------------

bool PlayerBotChatEngine::CanJoinScene(Mob *m, bool in_fight_ok, uint64 now_ms) const
{
	if (!m || !IsChatBot(m) || m->IsCorpse() || m->GetHP() <= 0 || (!in_fight_ok && IsInCombat(m))) {
		return false;
	}
	auto it = m_listener_state.find(m->GetID());
	if (it != m_listener_state.end() && (it->second.muted || it->second.afk_until_ms > now_ms)) {
		return false;
	}
	for (const auto &live : m_live_scenes) {
		if (std::find(live.cast.begin(), live.cast.end(), m->GetID()) != live.cast.end()) {
			return false;
		}
	}
	return true;
}

// Every placeholder of the scene, resolved once, so a name stays the same from
// the first line to the last. False when something the scene talks about does
// not exist here.
bool PlayerBotChatEngine::ResolveSceneFacts(
	const Scene                        &scene,
	const std::vector<Mob *>           &cast,
	std::map<std::string, std::string> &vars
)
{
	const uint8 level = cast[0]->GetLevel();

	std::map<std::string, std::vector<const SceneFact *>> drawn;
	auto draw = [&](const std::string &kind, size_t nth) -> const SceneFact * {
		auto &d = drawn[kind];
		if (d.empty()) {
			auto it = m_facts.find(kind);
			if (it == m_facts.end()) {
				return nullptr;
			}
			for (const auto &f : it->second) {
				if (level >= f.level_min && level <= f.level_max) {
					d.push_back(&f);
				}
			}
			for (size_t i = d.size(); i > 1; --i) {
				std::swap(d[i - 1], d[zone->random.Int(0, static_cast<int>(i) - 1)]);
			}
		}
		return nth < d.size() ? d[nth] : nullptr;
	};

	static const std::unordered_set<std::string> builtin = {
		"self", "name", "class", "race", "level", "self_level", "zone", "time_of_day", "mana", "hp"
	};

	for (const auto &need : scene.needs) {
		if (vars.count(need) || builtin.count(need)) {
			continue;
		}

		std::string value;

		// {b}, {class_b}, {race_b}, {level_b}, {weapon_b}, {gear_b}, {owner_b}
		const size_t us   = need.rfind('_');
		const char   last = need.back();
		const int    role = last - 'a';
		if ((need.size() == 1 || (us != std::string::npos && us == need.size() - 2)) &&
		    role >= 0 && role < static_cast<int>(cast.size())) {
			Mob              *who  = cast[role];
			const std::string what = need.size() == 1 ? "" : need.substr(0, us);
			if (what.empty()) {
				value = ChatDisplayName(who);
			}
			else if (what == "class") {
				value = Strings::ToLower(GetClassIDName(who->GetClass()));
			}
			else if (what == "race") {
				value = Strings::ToLower(GetRaceIDName(who->GetRace()));
			}
			else if (what == "level") {
				value = std::to_string(who->GetLevel());
			}
			else if (what == "weapon") {
				value = WornItem(who, EQ::invslot::slotPrimary);
			}
			else if (what == "gear") {
				static const uint8 slots[] = {
					EQ::invslot::slotChest, EQ::invslot::slotHead, EQ::invslot::slotHands,
					EQ::invslot::slotLegs,  EQ::invslot::slotFeet, EQ::invslot::slotArms
				};
				const int start = zone->random.Int(0, 5);
				for (int i = 0; i < 6 && value.empty(); ++i) {
					value = WornItem(who, slots[(start + i) % 6]);
				}
			}
			else if (what == "owner" && who->IsBot() && who->CastToBot()->GetBotOwner()) {
				value = who->CastToBot()->GetBotOwner()->GetCleanName();
			}
		}
		else if (need == "guild") {
			const uint32 gid = GuildOf(cast[0]);
			value = gid == GUILD_NONE ? "" : guild_mgr.GetGuildName(gid);
		}
		else {
			// {named} and its {drop}, {ware} and its {price} belong together; {place2} is a second, different {place}.
			std::string kind = need;
			size_t      nth  = 0;
			if (std::isdigit(static_cast<unsigned char>(kind.back()))) {
				nth = static_cast<size_t>(kind.back() - '1');
				kind.pop_back();
			}
			static const std::map<std::string, std::string> second_half = {
				{"drop", "named"}, {"price", "ware"}, {"pay", "wanted"}
			};
			const auto half = second_half.find(kind);
			if (const SceneFact *f = draw(half != second_half.end() ? half->second : kind, nth)) {
				value = half != second_half.end() ? f->extra : f->value;
			}
		}

		if (value.empty()) {
			return false;
		}
		vars[need] = value;
	}

	return true;
}

bool PlayerBotChatEngine::StartScene(
	const std::vector<Mob *>           &pool,
	uint8                               channel,
	const std::string                  &event,
	uint64                              now_ms,
	std::map<std::string, std::string>  vars,
	Mob                                *first,
	const std::string                  &heard,
	const std::string                  &only
)
{
	if (m_scenes.empty() || m_all_muted || !zone || m_live_scenes.size() >= kMaxLiveScenes || ZoneTextPressureHigh()) {
		return false;
	}

	const bool         in_fight_ok = !event.empty();
	std::vector<Mob *> free;
	for (Mob *m : pool) {
		if (CanJoinScene(m, in_fight_ok, now_ms) && std::find(free.begin(), free.end(), m) == free.end()) {
			free.push_back(m);
		}
	}
	if (free.empty()) {
		return false;
	}

	std::vector<const Scene *> options;
	for (const auto &s : m_scenes) {
		if (s.event != event || !(s.channels & (1u << channel)) || s.roles > free.size()) {
			continue;
		}
		if (!only.empty() && s.name != only) {
			continue;
		}
		if (!heard.empty() &&
		    std::none_of(s.keywords.begin(), s.keywords.end(), [&](const std::string &k) { return HasWord(heard, k); })) {
			continue;
		}
		options.push_back(&s);
	}
	if (options.empty()) {
		return false;
	}

	// Kept in the database: a scene told in one zone should not be told again in
	// the next one ten minutes later, and every zone is its own process.
	std::unordered_set<uint32> resting;
	auto rows = database.QueryDatabase(fmt::format(
		"SELECT id FROM playerbot_chat_scenes WHERE last_used > NOW() - INTERVAL {} MINUTE",
		event.empty() ? kSceneRestMinutes : kSceneRestMinutes / 6
	));
	for (auto row : rows) {
		resting.insert(Strings::ToUnsignedInt(Cell(row[0])));
	}

	while (!options.empty()) {
		std::vector<uint32> weights;
		for (const Scene *s : options) {
			weights.push_back(only.empty() && resting.count(s->id) ? 0 : s->weight);
		}
		const size_t pick = WeightedPick(weights);
		if (pick >= options.size() || weights[pick] == 0) {
			return false;
		}
		const Scene *s = options[pick];
		options.erase(options.begin() + static_cast<std::ptrdiff_t>(pick));

		std::vector<Mob *> cast;
		for (int r = 0; r < s->roles; ++r) {
			std::vector<Mob *> fit;
			for (Mob *m : free) {
				if (std::find(cast.begin(), cast.end(), m) != cast.end() ||
				    m->GetLevel() < s->level_min || m->GetLevel() > s->level_max ||
				    !(s->classes[r] & (1u << (m->GetClass() - 1))) ||
				    (!s->races[r].empty() &&
				     std::find(s->races[r].begin(), s->races[r].end(), m->GetBaseRace()) == s->races[r].end())) {
					continue;
				}
				// Two bots talking in /say have to be able to hear each other.
				if (channel == ChatChannel_Say && !cast.empty() &&
				    Distance(m->GetPosition(), cast[0]->GetPosition()) > static_cast<float>(RuleI(PlayerBotChat, EarshotDistance)) / 2) {
					continue;
				}
				fit.push_back(m);
			}
			Mob *m = (r == 0 && first && std::find(fit.begin(), fit.end(), first) != fit.end()) ? first : PickOpener(fit);
			if (!m) {
				break;
			}
			cast.push_back(m);
		}
		if (cast.size() < s->roles) {
			continue;
		}

		LiveScene live;
		live.vars = vars;
		if (!ResolveSceneFacts(*s, cast, live.vars)) {
			continue;
		}

		live.scene_id = s->id;
		live.name     = s->name;
		live.channel  = channel;
		live.event    = !event.empty();
		for (Mob *m : cast) {
			live.cast.push_back(m->GetID());
		}
		for (const auto &l : s->lines) {
			live.lines.push_back({l.role, RollChoices(l.text)});
		}
		live.due_ms = now_ms + static_cast<uint64>(event.empty() ? 0 : zone->random.Int(kReadMinMs, kReadMaxMs));

		database.QueryDatabase(fmt::format(
			"UPDATE playerbot_chat_scenes SET last_used = NOW(), times_used = times_used + 1 WHERE id = {}", s->id
		));
		LogInfo("[pbchat] scene [{}] chan [{}] event [{}] starts with [{}]", s->name, channel, event, ChatDisplayName(cast[0]));

		m_live_scenes.push_back(std::move(live));
		++m_stat_scenes;
		return true;
	}

	return false;
}

// ------------------------------------------------------------
// running
// ------------------------------------------------------------

void PlayerBotChatEngine::ProcessScenes(uint64 now_ms)
{
	for (size_t i = 0; i < m_live_scenes.size();) {
		LiveScene &live = m_live_scenes[i];
		if (live.due_ms > now_ms) {
			++i;
			continue;
		}

		bool               over = m_all_muted;
		bool               wait = false;
		std::vector<Mob *> cast;
		for (uint16 id : live.cast) {
			Mob *m = entity_list.GetMob(id);
			if (!m || !IsChatBot(m) || m->IsCorpse()) {
				over = true;
				break;
			}
			wait = wait || (!live.event && IsInCombat(m));
			cast.push_back(m);
		}
		if (!over && wait) {
			// Nobody finishes a story in the middle of a fight.
			live.due_ms = now_ms + kInterruptedMs;
			over        = ++live.pauses > kMaxPauses;
			if (!over) {
				++i;
				continue;
			}
		}
		if (over || live.next >= live.lines.size()) {
			m_live_scenes.erase(m_live_scenes.begin() + static_cast<std::ptrdiff_t>(i));
			continue;
		}

		const SceneLine &line   = live.lines[live.next];
		Mob             *talker = cast[line.role];
		Mob             *other  = cast[line.role == 0 && cast.size() > 1 ? 1 : 0];
		const Rendered   r      = Render(talker, line.text, other, live.vars);
		if (!r.parts.empty()) {
			if (RuleB(PlayerBotChat, LogDispatch)) {
				LogInfo("[pbchat] scene [{}] {}: {}", live.name, ChatDisplayName(talker), r.parts[0]);
			}
			StateFor(talker->GetID()).last_msg_time_ms = now_ms;
			// Not on the bus: the next line is already written, a third bot
			// answering this one with a stock row would only get in the way.
			Emit(talker, live.channel, r.parts[0], 0, 0, false, r.emote, r.anim);
			QueueFollowups(talker, live.channel, 0, 0, now_ms, r);
		}

		++live.next;
		if (live.next < live.lines.size()) {
			const SceneLine &next    = live.lines[live.next];
			Mob             *typist  = cast[next.role];
			const uint64     per_chr = static_cast<uint64>(std::max(0, RuleI(PlayerBotChat, StaggerMsPerChar)));
			live.due_ms = now_ms +
			              static_cast<uint64>(zone->random.Int(kReadMinMs, kReadMaxMs)) +
			              std::min<uint64>(kTypingCapMs, next.text.size() * per_chr * PersonaFor(typist).typing_pct / 100) +
			              (r.correction.empty() ? 0 : 2500);
		}
		++i;
	}
}

// A player spoke. True when a scene picks the subject up, and then nobody else
// has to answer. Otherwise the conversations they can hear make room for them.
bool PlayerBotChatEngine::SceneHeard(Mob *speaker, uint8 chan_num, const std::string &msg)
{
	const uint64       now = NowMs();
	std::vector<Mob *> scope;
	CollectScope(speaker, chan_num, scope);

	for (auto &live : m_live_scenes) {
		if (live.channel != chan_num) {
			continue;
		}
		for (Mob *m : scope) {
			if (std::find(live.cast.begin(), live.cast.end(), m->GetID()) != live.cast.end()) {
				live.due_ms = std::max(live.due_ms, now + kInterruptedMs);
				break;
			}
		}
	}

	if (scope.empty() || !m_ignored_speakers.empty() &&
	    m_ignored_speakers.count(Strings::ToLower(ChatDisplayName(speaker))) > 0) {
		return false;
	}

	const std::string lower = Strings::ToLower(msg);
	Mob              *named = nullptr;
	for (Mob *m : scope) {
		if (HasWord(lower, Strings::ToLower(ChatDisplayName(m)))) {
			named = m;
			break;
		}
	}
	if (!zone->random.Roll(kHeardScenePct)) {
		return false;
	}
	return StartScene(scope, chan_num, "heard", now, {{"target", speaker->GetCleanName()}}, named, lower);
}

// ------------------------------------------------------------
// what starts one
// ------------------------------------------------------------

std::vector<Mob *> PlayerBotChatEngine::GuildVoices(uint32 guild_id) const
{
	std::vector<Mob *> out;
	if (guild_id == GUILD_NONE || guild_id == 0) {
		return out;
	}
	for (Bot *b : entity_list.GetBotList()) {
		if (b && b->GuildID() == guild_id && IsChatBot(b)) {
			out.push_back(b);
		}
	}
	return out;
}

// The opener tick, scenes first. True when the zone has something to listen to
// and the stock one-liners can stay quiet.
bool PlayerBotChatEngine::SceneTick(const std::vector<Mob *> &candidates, double base_prob, bool zone_budget_left, uint64 now_ms)
{
	if (m_scenes.empty()) {
		return false;
	}

	// Guild chat, one guild per tick.
	if (now_ms >= m_next_guild_scene_ms && zone->random.Roll(kGuildScenePct)) {
		std::vector<uint32> guilds;
		for (Mob *m : candidates) {
			const uint32 gid = GuildOf(m);
			if (gid != GUILD_NONE && std::find(guilds.begin(), guilds.end(), gid) == guilds.end()) {
				guilds.push_back(gid);
			}
		}
		if (!guilds.empty()) {
			const uint32 gid = guilds[zone->random.Int(0, static_cast<int>(guilds.size()) - 1)];
			if (StartScene(GuildVoices(gid), ChatChannel_Guild, "", now_ms)) {
				m_next_guild_scene_ms = now_ms + kGuildGapMs;
				return true;
			}
		}
	}

	// Group chat.
	const uint32 group_cap = static_cast<uint32>(std::max(0, RuleI(PlayerBotChat, GroupVoiceMaxPerZonePerHr)));
	if (m_group_opens_this_hour < group_cap && zone->random.Roll(std::min(0.6, base_prob * 1.5))) {
		std::vector<Mob *> grouped;
		for (Mob *m : candidates) {
			if (IsGroupedForChat(m)) {
				grouped.push_back(m);
			}
		}
		if (Mob *starter = PickOpener(grouped)) {
			std::vector<Mob *> pool;
			CollectScope(starter, ChatChannel_Group, pool);
			pool.push_back(starter);
			if (StartScene(pool, ChatChannel_Group, "", now_ms, {}, starter)) {
				++m_group_opens_this_hour;
				return true;
			}
		}
	}

	if (!zone_budget_left || !zone->random.Roll(base_prob)) {
		return false;
	}

	// The room, but only where a player can hear it. Openers used to come from
	// anywhere in the zone, so most of the hourly budget was spent on talk that
	// nobody ever saw.
	const float        hear = static_cast<float>(RuleI(PlayerBotChat, EarshotDistance)) * 0.6f;
	std::vector<Mob *> near;
	bool               anyone = false;
	for (const auto &e : entity_list.GetClientList()) {
		Client *c = e.second;
		if (!c || !c->Connected()) {
			continue;
		}
		anyone = true;
		for (Mob *m : candidates) {
			if (Distance(m->GetPosition(), c->GetPosition()) < hear) {
				near.push_back(m);
			}
		}
	}
	if (!anyone) {
		return true;
	}

	if (near.size() >= 2 && zone->random.Roll(75) && StartScene(near, ChatChannel_Say, "", now_ms, {}, PickOpener(near))) {
		++m_opens_this_hour;
		return true;
	}

	// Zone-wide talk is for the PlayerBots: a player's own bots have the group
	// and the guild for that.
	std::vector<Mob *> strangers;
	for (Mob *m : candidates) {
		if (IsPlayerBot(m)) {
			strangers.push_back(m);
		}
	}
	static const uint8 wide[] = {ChatChannel_OOC, ChatChannel_OOC, ChatChannel_Auction, ChatChannel_Shout};
	const uint8        chan   = wide[zone->random.Int(0, 3)];
	if (StartScene(strangers, chan, "", now_ms)) {
		++m_opens_this_hour;
		return true;
	}
	return false;
}

// #pbchat scene [name]: play one now, whatever was told recently. Around the GM
// first, then their group, their guild, the zone.
bool PlayerBotChatEngine::ForceScene(Client *c, const char *name)
{
	EnsureLoaded();
	if (!zone) {
		return false;
	}

	const std::string only  = name ? Strings::ToLower(name) : "";
	std::string       event = "";
	for (const auto &s : m_scenes) {
		if (s.name == only) {
			event = s.event;
		}
	}
	const std::map<std::string, std::string> vars = {
		{"target", c ? c->GetCleanName() : "Somebody"}, {"ding_level", std::to_string(c ? c->GetLevel() : 1)}
	};

	const uint64 now = NowMs();
	for (uint8 chan : {ChatChannel_Say, ChatChannel_Group, ChatChannel_Guild, ChatChannel_OOC, ChatChannel_Shout, ChatChannel_Auction}) {
		std::vector<Mob *> pool;
		if (c) {
			CollectScope(c, chan, pool);
		}
		else {
			for (const auto &e : entity_list.GetNPCList()) {
				if (IsPlayerBot(e.second)) {
					pool.push_back(e.second);
				}
			}
		}
		if (StartScene(pool, chan, event, now, vars, nullptr, "", only)) {
			return true;
		}
	}
	return false;
}

// Something happened to `who`: their group or their guild talks about it.
bool PlayerBotChatEngine::SceneEvent(Mob *who, const std::string &event, const std::map<std::string, std::string> &vars, bool guild_only)
{
	if (m_scenes.empty() || !RuleB(PlayerBotChat, ChatEnabled) || !who || !zone) {
		return false;
	}

	const uint64 now = NowMs();
	const uint32 gid = who->IsClient() ? who->CastToClient()->GuildID() : GuildOf(who);

	struct Try {
		uint8              chan;
		std::vector<Mob *> pool;
	};
	std::vector<Try> tries;
	if (!guild_only) {
		Try t{ChatChannel_Group, {}};
		CollectScope(who, ChatChannel_Group, t.pool);
		tries.push_back(std::move(t));
	}
	tries.push_back({ChatChannel_Guild, GuildVoices(gid)});
	if (tries.size() > 1 && zone->random.Roll(40)) {
		std::swap(tries[0], tries[1]);
	}

	auto ready = m_event_last.find("scene:" + event);
	if (ready != m_event_last.end() && now - ready->second < kEventGapMs) {
		return false;
	}

	for (auto &t : tries) {
		// The scenes are about {target}; they do not cheer for themselves.
		t.pool.erase(std::remove(t.pool.begin(), t.pool.end(), who), t.pool.end());
		if (StartScene(t.pool, t.chan, event, now, vars)) {
			m_event_last["scene:" + event] = now;
			return true;
		}
	}
	return false;
}

void PlayerBotChatEngine::NotifyGuildJoin(Bot *who)
{
	EnsureLoaded();
	SceneEvent(who, "guild_join", {{"target", ChatDisplayName(who)}}, true);
}

// A kill worth a word: something from this zone's list of named mobs, or a boss.
bool PlayerBotChatEngine::SceneKill(Mob *killer, Mob *victim)
{
	auto it = m_facts.find("named");
	if (it == m_facts.end() && !victim->IsRaidTarget()) {
		return false;
	}

	std::string name = victim->GetCleanName();
	bool        known = victim->IsRaidTarget();
	if (it != m_facts.end()) {
		for (const auto &f : it->second) {
			if (Strings::ToLower(f.value) == Strings::ToLower(name)) {
				known = true;
				name  = f.value;
				break;
			}
		}
	}
	return known && SceneEvent(killer, "named_kill", {{"target", name}});
}
