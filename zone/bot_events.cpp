/*	EQEMu: Everquest Server Emulator
	Copyright (C) 2001-2026 EQEMu Development Team (http://eqemulator.org)

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation; version 2 of the License.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY except by those people which sell it, which
	are required to give you total support for your newly bought product;
	without even the implied warranty of MERCHANTABILITY or FITNESS FOR
	A PARTICULAR PURPOSE. See the GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program; if not, write to the Free Software
	Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
*/


#include "bot_events.h"

#include "bot.h"
#include "bot_database.h"
#include "entity.h"
#include "npc.h"
#include "position.h"
#include "zone.h"
#include "zonedb.h"
#include "../common/rulesys.h"
#include "../common/strings.h"

#include <algorithm>
#include <cctype>

extern Zone* zone;

using namespace BotContracts;

BotEvents bot_events;

namespace {

// What the code has to know about an event. The rest is in bot_event_defs.
struct EventKind {
	uint8                event;
	const char*          word; // the command, and what the bot calls it
	RuleManager::IntType errand_rule;
	RuleManager::IntType skip_rule;
};

const EventKind kEvents[] = {
	{BotEvents::Ring, "ring", RuleManager::Int__RingErrandSeconds, RuleManager::Int__RingSkipCost},
	{BotEvents::Shawl, "shawl", RuleManager::Int__ShawlErrandSeconds, RuleManager::Int__ShawlSkipCost},
};

const EventKind* KindOf(uint8 event)
{
	for (const auto& k : kEvents) {
		if (k.event == event) {
			return &k;
		}
	}
	return nullptr;
}

const char* WordOf(uint8 event)
{
	const auto* kind = KindOf(event);
	return kind ? kind->word : "contract";
}

uint32 ErrandSecondsOf(uint8 event)
{
	const auto* kind = KindOf(event);
	return kind ? RuleSeconds(RuleManager::Instance()->GetIntRule(kind->errand_rule)) : 0;
}

uint32 SkipCostOf(uint8 event)
{
	const auto* kind = KindOf(event);
	return kind ? RuleSeconds(RuleManager::Instance()->GetIntRule(kind->skip_rule)) : 0;
}

bool Contains(const std::vector<uint32>& list, uint32 id)
{
	return std::find(list.begin(), list.end(), id) != list.end();
}

// "your ring", but not "your rings" or "your ringmail"
bool Mentions(const std::string& said, const std::string& words)
{
	for (auto at = said.find(words); at != std::string::npos; at = said.find(words, at + 1)) {
		const auto end = at + words.size();
		if (end >= said.size() || !std::isalpha(static_cast<unsigned char>(said[end]))) {
			return true;
		}
	}
	return false;
}

// ---- The Ring War ----

constexpr uint32      kSentryBadain   = 118067; // the one who takes the Declaration of War
constexpr uint32      kRingTenMaster  = 118170; // runs the war in ring_war.lua
constexpr uint32      kWarAldikar     = 118166; // in the Great Divide, from the council to the end
constexpr uint32      kNarandisHead   = 1739;
constexpr uint32      kShornHead      = 1741;
constexpr uint32      kNinthRing      = 30369;
constexpr int         kStartWarSignal = 1;      // to Sentry Badain

// The bot whose war is going on in this zone; 0 = none, or one started by hand.
uint32 WarBot()
{
	NPC* master = entity_list.GetNPCByNPCTypeID(kRingTenMaster);
	return master ? Strings::ToUnsignedInt(master->GetEntityVariable("war_bot")) : 0;
}

// Sentry Badain leaves with every war and stays away for days.
uint32 BadainAwaySeconds()
{
	if (entity_list.GetNPCByNPCTypeID(kSentryBadain)) {
		return 0;
	}

	auto results = database.QueryDatabase(
		fmt::format(
			"SELECT MAX(r.`start` + r.`duration`) FROM `respawn_times` r JOIN `spawn2` s ON s.`id` = r.`id` "
			"JOIN `spawnentry` e ON e.`spawngroupID` = s.`spawngroupID` WHERE e.`npcID` = {} AND r.`instance_id` = 0",
			kSentryBadain
		)
	);
	if (!results.Success() || !results.RowCount() || !results.begin()[0]) {
		return 0;
	}

	const uint32 back = Strings::ToUnsignedInt(results.begin()[0]);
	return back > Now() ? back - Now() : 0;
}

// In the bags, worn or on the cursor: what can be handed over.
bool Carries(Client* c, uint32 item_id)
{
	return c->GetInv().HasItem(item_id, 0, invWhereWorn | invWherePersonal | invWhereCursor) != EQ::invslot::SLOT_INVALID;
}

} // namespace

bool BotEvents::Available(bool check_again)
{
	if (!m_checked || (check_again && !m_available)) {
		m_checked   = true;
		m_available = LoadDefinitions();
	}

	return m_available;
}

bool BotEvents::LoadDefinitions()
{
	m_events.clear();

	auto results = database.QueryDatabase(
		"SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name IN "
		"('bot_event_contracts', 'bot_event_defs', 'bot_event_bosses', 'bot_event_steps', 'bot_event_finished', 'bot_vault')"
	);
	if (!results.Success() || !results.RowCount() || Strings::ToUnsignedInt(results.begin()[0]) != 6) {
		LogInfo("[BotEvents] off: utils/sql/git/bots/optional/2026_12_24_bots_event_contracts.sql is not applied");
		return false;
	}

	results = database.QueryDatabase(
		"SELECT `event`, `item_id`, `same_items`, `boss_name`, `boss_zone`, `boss_zone_name`, `boss_x`, `boss_y`, "
		"`piece`, `turnin_npc_id`, `turnin_where`, `turnin_zone`, `npc_text`, `finish_text` "
		"FROM `bot_event_defs` WHERE `enabled` = 1"
	);
	if (!results.Success()) {
		return false;
	}

	for (auto row : results) {
		const uint8 event = static_cast<uint8>(Strings::ToUnsignedInt(row[0]));

		EventDef def;
		def.item_id = Strings::ToUnsignedInt(row[1]);
		def.same_items.push_back(def.item_id);
		for (const auto& id : Strings::Split(row[2], ',')) {
			const uint32 item_id = Strings::ToUnsignedInt(id);
			if (item_id && !Contains(def.same_items, item_id)) {
				def.same_items.push_back(item_id);
			}
		}
		def.boss_name      = row[3];
		def.boss_zone      = row[4];
		def.boss_zone_name = row[5];
		def.boss_x         = Strings::ToFloat(row[6]);
		def.boss_y         = Strings::ToFloat(row[7]);
		def.piece          = row[8];
		def.turnin_npc_id  = Strings::ToUnsignedInt(row[9]);
		def.turnin_where   = row[10];
		def.turnin_zone    = row[11];
		def.npc_text       = row[12];
		def.finish_text    = row[13];

		if (!KindOf(event) || !database.GetItem(def.item_id)) {
			LogError("[BotEvents] event [{}] is skipped: it is unknown, or its item [{}] is missing", event, def.item_id);
			continue;
		}

		m_events[event] = def;
	}

	results = database.QueryDatabase("SELECT `event`, `npc_type_id` FROM `bot_event_bosses`");
	for (auto row : results) {
		if (auto it = m_events.find(static_cast<uint8>(Strings::ToUnsignedInt(row[0]))); it != m_events.end()) {
			it->second.boss_npc_ids.push_back(Strings::ToUnsignedInt(row[1]));
		}
	}

	results = database.QueryDatabase("SELECT `event`, `text` FROM `bot_event_steps` ORDER BY `event`, `step`");
	for (auto row : results) {
		if (auto it = m_events.find(static_cast<uint8>(Strings::ToUnsignedInt(row[0]))); it != m_events.end()) {
			it->second.steps.emplace_back(row[1]);
		}
	}

	LogInfo("[BotEvents] loaded [{}] events", m_events.size());

	return true;
}

const BotEvents::EventDef* BotEvents::DefFor(uint8 event) const
{
	const auto it = m_events.find(event);
	return it != m_events.end() ? &it->second : nullptr;
}

std::vector<BotEvents::Contract> BotEvents::LoadContracts(uint32 bot_id) const
{
	std::vector<Contract> contracts;

	auto results = database.QueryDatabase(
		fmt::format(
			"SELECT `bot_id`, `event`, `owner_id`, `state`, `errand_seconds`, `credited_at`, `steps_told`, "
			"`reminded_at`, `reminded_zone` FROM `bot_event_contracts` WHERE `bot_id` = {} ORDER BY `event`",
			bot_id
		)
	);
	for (auto row : results) {
		Contract contract;
		contract.bot_id         = Strings::ToUnsignedInt(row[0]);
		contract.event          = static_cast<uint8>(Strings::ToUnsignedInt(row[1]));
		contract.owner_id       = Strings::ToUnsignedInt(row[2]);
		contract.state          = static_cast<uint8>(Strings::ToUnsignedInt(row[3]));
		contract.errand_seconds = Strings::ToUnsignedInt(row[4]);
		contract.credited_at    = Strings::ToUnsignedInt(row[5]);
		contract.steps_told     = static_cast<uint8>(Strings::ToUnsignedInt(row[6]));
		contract.reminded_at    = Strings::ToUnsignedInt(row[7]);
		contract.reminded_zone  = Strings::ToUnsignedInt(row[8]);
		contracts.push_back(contract);
	}

	return contracts;
}

bool BotEvents::LoadContract(uint32 bot_id, uint8 event, Contract& contract) const
{
	for (const auto& found : LoadContracts(bot_id)) {
		if (found.event == event) {
			contract = found;
			return true;
		}
	}

	return false;
}

// Add free time, tell what was finished with it, and name the fight when the
// errands are complete. The rule is read here, so a changed one applies to
// contracts that are already running.
void BotEvents::Advance(Bot* bot, Contract& contract, const EventDef& def, uint32 free_seconds)
{
	if (contract.state != Errands) {
		return;
	}

	const uint32 total   = ErrandSecondsOf(contract.event);
	const uint32 errands = static_cast<uint32>(
		std::min<uint64>(static_cast<uint64>(contract.errand_seconds) + free_seconds, UINT32_MAX)
	);
	const bool   ready   = errands >= total;
	const size_t steps   = def.steps.size();
	const size_t reached = ready ? steps : static_cast<size_t>(static_cast<uint64>(errands) * steps / total);
	const size_t told    = std::max<size_t>(reached, contract.steps_told);
	const uint32 now     = Now();

	auto results = database.QueryDatabase(
		fmt::format(
			"UPDATE `bot_event_contracts` SET `errand_seconds` = {}, `credited_at` = {}, `steps_told` = {}, "
			"`state` = {}, `ready_at` = {}, `reminded_at` = {}, `reminded_zone` = {} "
			"WHERE `bot_id` = {} AND `event` = {} AND `state` = {}",
			errands,
			now,
			told,
			static_cast<int>(ready ? Ready : Errands),
			ready ? now : 0,
			ready ? now : 0, // it tells its fight below
			ready ? zone->GetZoneID() : 0,
			contract.bot_id,
			contract.event,
			static_cast<int>(Errands)
		)
	);
	if (!results.Success()) {
		return;
	}

	for (size_t i = contract.steps_told; i < reached; ++i) {
		Tell(bot, def.steps[i]);
	}

	contract.errand_seconds = errands;
	contract.credited_at    = now;
	contract.steps_told     = static_cast<uint8>(told);

	if (ready) {
		contract.state = Ready;
		LogInfo("[BotEvents] [{}] finished its errands for its [{}]", bot->GetCleanName(), WordOf(contract.event));
		TellBoss(bot, contract.event, def);
	}
}

// The player has, or once had, the real reward.
bool BotEvents::PlayerFinishedEvent(Client* c, uint8 event, const EventDef& def) const
{
	auto results = database.QueryDatabase(
		fmt::format(
			"SELECT 1 FROM `bot_event_finished` WHERE `character_id` = {} AND `event` = {}",
			c->CharacterID(),
			event
		)
	);
	if (results.Success() && results.RowCount()) {
		return true;
	}

	const bool found = PlayerOwnsAny(c, def.same_items);
	if (found) {
		database.QueryDatabase(
			fmt::format(
				"INSERT IGNORE INTO `bot_event_finished` (`character_id`, `event`) VALUES ({}, {})",
				c->CharacterID(),
				event
			)
		);
	}

	return found;
}

// A finished contract whose reward is gone (a crash between two writes): give
// it back. Bot-bound items have no way out, so this adds nothing.
bool BotEvents::RestoreMissing(Bot* bot, uint8 event, const EventDef& def, const std::vector<HeldItem>& held)
{
	if (std::any_of(held.begin(), held.end(), [](const HeldItem& h) { return !h.gift; })) {
		return false;
	}

	uint32 vault_id = 0;
	if (!GiveToVault(bot, def.item_id, vault_id)) {
		return false;
	}

	LogInfo("[BotEvents] [{}] had lost its [{}]; restored to its vault", bot->GetCleanName(), WordOf(event));
	Tell(bot, fmt::format("I had mislaid my {}. It is back in my vault.", ItemName(def.item_id)));

	return true;
}

void BotEvents::TellBoss(Bot* bot, uint8 event, const EventDef& def) const
{
	if (event == Ring) {
		TellWar(bot, def);
		return;
	}

	Tell(
		bot,
		fmt::format(
			"I have everything for my {} but one piece, the {}. {} has it, in {}. I must be in that fight.",
			ItemName(def.item_id),
			def.piece,
			Capital(def.boss_name),
			def.boss_zone_name
		)
	);
	Tell(
		bot,
		fmt::format(
			"Look for {} at {}.{}",
			def.boss_name,
			Spot(def.boss_x, def.boss_y),
			WayFrom(bot->GetBotOwner(), def.boss_zone, def.boss_x, def.boss_y)
		)
	);
}

// The ring needs no piece from a boss, but a war, and somebody has to start it.
// boss_x and boss_y are where Sentry Badain stands.
void BotEvents::TellWar(Bot* bot, const EventDef& def) const
{
	if (WarBot() == bot->GetBotID()) {
		Tell(bot, fmt::format("The war for Thurgadin has begun, and it is mine. {} comes last, and I must be in that fight.", def.boss_name));
		return;
	}

	Tell(bot, fmt::format("One task is left for my ring: the war for Thurgadin. I must start it, and be there when {} falls.", def.boss_name));

	if (const uint32 away = BadainAwaySeconds()) {
		Tell(bot, fmt::format("Only Sentry Badain can call the council of war, and he is away. He should be back in {}.", About(away)));
		return;
	}

	Tell(
		bot,
		fmt::format(
			"Take me to Sentry Badain in {}, at {}.{} Then say ^ring summon.",
			def.boss_zone_name,
			Spot(def.boss_x, def.boss_y),
			WayFrom(bot->GetBotOwner(), def.boss_zone, def.boss_x, def.boss_y)
		)
	);
}

void BotEvents::TellTurnIn(Bot* bot, const Contract& contract, const EventDef& def) const
{
	const char* word = WordOf(contract.event);

	if (NPC* aldikar = contract.event == Ring ? entity_list.GetNPCByNPCTypeID(kWarAldikar) : nullptr) {
		Tell(
			bot,
			fmt::format(
				"Take me to {}, here at {}. Then say ^{} finish. He won't stay long. After that he is in Icewell Keep.",
				aldikar->GetCleanName(),
				Spot(aldikar->GetX(), aldikar->GetY()),
				word
			)
		);
		return;
	}

	Tell(bot, fmt::format("I have everything for my {}. Take me to {}. Then say ^{} finish.", word, def.turnin_where, word));
}

// One tell from a bot that waits for its fight or its turn-in: when it is called
// (not when it zones along), and when it comes to the zone where it can go on.
void BotEvents::Remind(Bot* bot, const Contract& contract, const EventDef& def, bool called) const
{
	Mob* owner = bot->GetBotOwner();
	if (!owner || !owner->IsClient() || InFight(owner->CastToClient())) { // raised in the middle of one
		return;
	}

	const char* word = WordOf(contract.event);
	std::string text;
	bool        here = false;

	if (contract.state == Ready && contract.event == Ring) {
		if (WarBot() == contract.bot_id) {
			return; // it is in the middle of it
		}

		here = entity_list.GetNPCByNPCTypeID(kSentryBadain) != nullptr;
		if (here) {
			text = fmt::format(
				"The war for my ring starts here. Sentry Badain is at {}.{} Take me to him and say ^ring summon.",
				Spot(def.boss_x, def.boss_y),
				WayFrom(owner, def.boss_zone, def.boss_x, def.boss_y)
			);
		} else {
			const uint32 away = called ? BadainAwaySeconds() : 0;
			text = fmt::format(
				"Don't forget my ring: we still have to win the war for Thurgadin. {}",
				away ?
					fmt::format("Sentry Badain should be back in {}.", About(away)) :
					fmt::format("It begins at Sentry Badain, in {}.", def.boss_zone_name)
			);
		}
	} else if (contract.state == Ready) {
		here = def.boss_zone == zone->GetShortName();
		text = here ?
			fmt::format(
				"This is the place: for my {} I need to defeat {} here, at {}.{}",
				word,
				def.boss_name,
				Spot(def.boss_x, def.boss_y),
				WayFrom(owner, def.boss_zone, def.boss_x, def.boss_y)
			) :
			fmt::format("Don't forget my {}: I still need to defeat {} in {}.", word, def.boss_name, def.boss_zone_name);
	} else if (contract.state == Killed) {
		here = def.turnin_zone == zone->GetShortName();
		text = fmt::format(
			"{} Take me to {}. Then say ^{} finish.",
			here ? fmt::format("This is the place to finish my {}.", word) : fmt::format("Don't forget my {}: I have everything.", word),
			def.turnin_where,
			word
		);
	} else {
		return;
	}

	if (!here && !called) {
		return;
	}
	if (Remaining(contract.reminded_at, kReminderSeconds) && (!here || contract.reminded_zone == zone->GetZoneID())) {
		return;
	}

	// Noted first: if that fails, better silent than at every zone line.
	auto results = database.QueryDatabase(
		fmt::format(
			"UPDATE `bot_event_contracts` SET `reminded_at` = {}, `reminded_zone` = {} WHERE `bot_id` = {} AND `event` = {}",
			Now(),
			zone->GetZoneID(),
			contract.bot_id,
			contract.event
		)
	);
	if (results.Success()) {
		Tell(bot, text);
	}
}

void BotEvents::Status(Client* c, Bot* bot, uint8 event)
{
	const char* word = WordOf(event);
	const auto* def  = DefFor(event);
	if (!def) {
		Tell(bot, fmt::format("Nobody can tell me yet how to earn a {}.", word));
		return;
	}

	std::vector<HeldItem> held;
	if (!HeldItems(bot, def->same_items, held)) {
		Tell(bot, "I couldn't reach my vault. Ask me again later.");
		return;
	}

	Contract contract;
	if (!LoadContract(bot->GetBotID(), event, contract)) {
		if (!held.empty()) {
			Tell(bot, fmt::format("I already have {}.", ItemName(held.front().item_id)));
		} else if (bot->GetLevel() < RuleI(Bots, EventMinLevel)) {
			Tell(bot, fmt::format("I am not ready for a {}: I need to be level {}.", word, RuleI(Bots, EventMinLevel)));
		} else {
			Tell(
				bot,
				fmt::format(
					"I would love to earn my own {}. Say ^{} start, and I will work on it whenever I am camped.",
					ItemName(def->item_id),
					word
				)
			);
		}
		return;
	}

	const uint8 state_before = contract.state;
	Advance(bot, contract, *def, 0);
	if (contract.state != state_before) {
		return; // it has just told everything
	}

	switch (contract.state) {
		case Errands: {
			const uint32 total = ErrandSecondsOf(event);
			Tell(
				bot,
				fmt::format(
					"I have done {} of {} errands for my {}. I need {} more of free time, while I am camped. Or ask me about ^{} pay.",
					contract.steps_told,
					def->steps.size(),
					word,
					About(total > contract.errand_seconds ? total - contract.errand_seconds : 0),
					word
				)
			);
			break;
		}
		case Ready:
			TellBoss(bot, event, *def);
			break;
		case Killed:
			TellTurnIn(bot, contract, *def);
			break;
		default:
			if (!RestoreMissing(bot, event, *def, held)) {
				Tell(bot, fmt::format("I have earned my {}.", word));
			}
			break;
	}
}

void BotEvents::Start(Client* c, Bot* bot, uint8 event)
{
	const char* word = WordOf(event);
	const auto* def  = DefFor(event);

	Contract              contract;
	std::vector<HeldItem> held;
	if (
		!def ||
		LoadContract(bot->GetBotID(), event, contract) ||
		bot->GetLevel() < RuleI(Bots, EventMinLevel) ||
		!HeldItems(bot, def->same_items, held) ||
		!held.empty()
	) {
		Status(c, bot, event); // says which of these it is
		return;
	}

	// Of the events the player has finished, no bot counts.
	if (!PlayerFinishedEvent(c, event, *def)) {
		auto results = database.QueryDatabase(
			fmt::format(
				"SELECT COUNT(*) FROM `bot_event_contracts` e WHERE e.`owner_id` = {} AND e.`state` = {} "
				"AND NOT EXISTS (SELECT 1 FROM `bot_event_finished` f WHERE f.`character_id` = e.`owner_id` AND f.`event` = e.`event`)",
				c->CharacterID(),
				static_cast<int>(Errands)
			)
		);
		if (!results.Success() || !results.RowCount()) {
			Tell(bot, "Something went wrong. Ask me again later.");
			return;
		}

		const int limit = RuleI(Bots, EventMaxContracts);
		if (static_cast<int>(Strings::ToUnsignedInt(results.begin()[0])) >= limit) {
			Tell(
				bot,
				fmt::format(
					"Only {} of your bots can be on such errands at once. Let one of them finish those first (^{} list).",
					limit,
					word
				)
			);
			return;
		}
	}

	contract             = Contract();
	contract.bot_id      = bot->GetBotID();
	contract.event       = event;
	contract.owner_id    = c->CharacterID();
	contract.credited_at = Now();

	auto results = database.QueryDatabase(
		fmt::format(
			"INSERT IGNORE INTO `bot_event_contracts` (`bot_id`, `event`, `owner_id`, `credited_at`, `started_at`) "
			"VALUES ({}, {}, {}, {}, {})",
			contract.bot_id,
			contract.event,
			contract.owner_id,
			contract.credited_at,
			contract.credited_at
		)
	);
	if (!results.Success() || !results.RowsAffected()) {
		Tell(bot, "Something went wrong. Ask me again later.");
		return;
	}

	LogInfo("[BotEvents] [{}] starts its [{}] for [{}]", bot->GetCleanName(), word, c->GetCleanName());

	if (const uint32 total = ErrandSecondsOf(event)) {
		Tell(
			bot,
			fmt::format(
				"Thank you! I will work on my {} whenever you camp me, and I will be there for every raid. I need {} of free time.",
				word,
				About(total)
			)
		);
	}

	Advance(bot, contract, *def, 0);
}

// The bot buys what it needs from other adventurers. Free if the player has
// finished the real quest.
void BotEvents::Pay(Client* c, Bot* bot, uint8 event, bool confirmed)
{
	const char* word = WordOf(event);
	const auto* def  = DefFor(event);

	Contract contract;
	if (!def || !LoadContract(bot->GetBotID(), event, contract) || contract.state != Errands) {
		Status(c, bot, event);
		return;
	}

	Advance(bot, contract, *def, 0);
	if (contract.state != Errands) {
		return; // its errands are done already, and it has said so
	}

	const uint32 platinum = PlayerFinishedEvent(c, event, *def) ? 0 : SkipCostOf(event);
	const uint64 copper   = static_cast<uint64>(platinum) * 1000;

	if (!confirmed) {
		Tell(
			bot,
			platinum ?
				fmt::format(
					"I can buy what I need from other adventurers. That costs {} platinum, and we still have to win the fight. Say ^{} pay confirm.",
					platinum,
					word
				) :
				fmt::format("I can get what I need without my errands, for nothing. We still have to win the fight. Say ^{} pay confirm.", word)
		);
		return;
	}

	if (!c->HasMoney(copper)) {
		Tell(bot, fmt::format("That costs {} platinum. You do not have that much with you.", platinum));
		return;
	}

	// The money and the new state are saved together.
	database.TransactionBegin();
	const uint32 now = Now();
	auto results = database.QueryDatabase(
		fmt::format(
			"UPDATE `bot_event_contracts` SET `errand_seconds` = {}, `credited_at` = {}, `steps_told` = {}, "
			"`state` = {}, `ready_at` = {}, `reminded_at` = {}, `reminded_zone` = {} "
			"WHERE `bot_id` = {} AND `event` = {} AND `state` = {}",
			ErrandSecondsOf(event),
			now,
			def->steps.size(),
			static_cast<int>(Ready),
			now,
			now, // it tells its fight below
			zone->GetZoneID(),
			contract.bot_id,
			contract.event,
			static_cast<int>(Errands)
		)
	);

	const bool changed = results.Success() && results.RowsAffected() == 1;
	const bool paid    = changed && (!copper || c->TakeMoneyFromPP(copper, true));
	if (!paid || !database.QueryDatabase("COMMIT").Success()) {
		database.TransactionRollback();
		if (paid && copper) {
			c->AddMoneyToPP(copper, true);
		}
		LogError("[BotEvents] [{}] could not skip its errands; nothing was changed", bot->GetCleanName());
		Tell(bot, "Something went wrong, and I changed nothing. Ask me again later.");
		return;
	}

	LogInfo("[BotEvents] [{}] skips the errands for its [{}] for [{}] platinum of [{}]", bot->GetCleanName(), word, platinum, c->GetCleanName());
	Tell(bot, "Thank you! Other adventurers had what I needed, and now I have it.");
	TellBoss(bot, event, *def);
}

// The bot has the Declaration of War in its story only, so it hands nothing over.
// The rest is the script's: the council, the orders for the owner, the war.
void BotEvents::Summon(Client* c, Bot* bot, uint8 event)
{
	const auto* def = DefFor(event);

	Contract contract;
	if (event != Ring || !def || !LoadContract(bot->GetBotID(), event, contract) || contract.state != Ready) {
		Status(c, bot, event);
		return;
	}

	NPC* badain = entity_list.GetNPCByNPCTypeID(kSentryBadain);
	if (!badain) {
		if (WarBot() != contract.bot_id && entity_list.GetNPCByNPCTypeID(kWarAldikar)) {
			Tell(bot, "This war is not mine. I have to start my own, when Sentry Badain is back.");
		} else {
			TellWar(bot, *def); // its own war, he is away, or this is another zone
		}
		return;
	}

	const float range = RuleI(Range, Say);
	if (
		Distance(glm::vec3(badain->GetPosition()), glm::vec3(c->GetPosition())) > range ||
		Distance(glm::vec3(badain->GetPosition()), glm::vec3(bot->GetPosition())) > range
	) {
		Tell(
			bot,
			fmt::format(
				"Not here. Take me to Sentry Badain, at {}.{}",
				Spot(badain->GetX(), badain->GetY()),
				WayFrom(c, def->boss_zone, badain->GetX(), badain->GetY())
			)
		);
		return;
	}

	if (InFight(c) || badain->IsEngaged()) {
		Tell(bot, "Not in the middle of a fight.");
		return;
	}

	if (badain->EntityVariableExists("contract_bot")) {
		return; // he has been told, and answers in a moment
	}

	badain->SetEntityVariable("contract_bot", std::to_string(contract.bot_id));
	badain->SetEntityVariable("contract_owner", std::to_string(c->CharacterID()));
	badain->SignalNPC(kStartWarSignal);

	LogInfo("[BotEvents] [{}] starts the Ring War for [{}]", bot->GetCleanName(), c->GetCleanName());
	Tell(bot, "I gave him the Declaration of War. Go with him to the council near Thurgadin, and Seneschal Aldikar will give you the orders.");
	Tell(bot, "Hand the orders to Zrelik within 30 minutes and the war begins. If you don't, there is no war, and Badain is gone for days.");
}

// Narandi's head without its beard opens the items of the officers. The real quest
// gives it together with the 10th ring, for the head and a ninth ring. An owner
// without a ninth ring gets it here, for the head alone, after their bot's war.
// Returns true if it had something to say.
bool BotEvents::ShaveHead(Client* c, Bot* bot, NPC* aldikar) const
{
	if (aldikar->GetNPCTypeID() != kWarAldikar || WarBot() != bot->GetBotID()) {
		return false;
	}

	if (PlayerOwnsAny(c, { kNinthRing })) { // never cost the player their own 10th ring
		Tell(bot, "Hand him Narandi's head yourself, together with your ninth ring. Then you get your own Ring of Dain Frostreaver IV, and the shorn head.");
		return true;
	}

	if (Carries(c, kShornHead)) {
		Tell(bot, "Show the shorn head to every officer who is still alive. Each of them has something for you.");
		return true;
	}

	if (!Carries(c, kNarandisHead)) {
		Tell(bot, "If you have Narandi's head, bring it here and say ^ring finish again. The officers want to see it.");
		return true;
	}

	const int heads = c->CountItem(kNarandisHead);
	c->RemoveItem(kNarandisHead, 1);
	if (c->CountItem(kNarandisHead) >= heads) { // behind something else on the cursor
		Tell(bot, "Put Narandi's head into your bags first. Then say ^ring finish again.");
		return true;
	}
	if (!c->SummonItem(kShornHead)) {
		LogError("[BotEvents] [{}] could not get the shorn head; the head goes back", c->GetCleanName());
		c->SummonItem(kNarandisHead);
		Tell(bot, "Something went wrong with the head. Make room in your bags, and say ^ring finish again.");
		return true;
	}

	LogInfo("[BotEvents] [{}] gets the shorn head from the war of [{}]", c->GetCleanName(), bot->GetCleanName());
	aldikar->FaceTarget(c);
	aldikar->Emote("%s", "unsheathes a knife, shaves the beard from Narandi's face and returns the head to you.");
	Tell(bot, "Now show the shorn head to every officer who is still alive. Each of them has something for you.");
	return true;
}

void BotEvents::Finish(Client* c, Bot* bot, uint8 event)
{
	const auto* def = DefFor(event);

	// Near enough to be spoken to, by both. Every bot makes this trip, not only
	// the first one of its owner.
	auto near_us = [&](uint32 npc_type_id) -> NPC* {
		const float range = RuleI(Range, Say);
		NPC*        there = entity_list.GetNPCByNPCTypeID(npc_type_id);
		return
			there &&
			Distance(glm::vec3(there->GetPosition()), glm::vec3(c->GetPosition())) <= range &&
			Distance(glm::vec3(there->GetPosition()), glm::vec3(bot->GetPosition())) <= range ? there : nullptr;
	};
	NPC* war_aldikar = event == Ring ? near_us(kWarAldikar) : nullptr;

	Contract contract;
	if (!def || !LoadContract(bot->GetBotID(), event, contract) || contract.state != Killed) {
		if (def && contract.state == Done && war_aldikar && !InFight(c) && ShaveHead(c, bot, war_aldikar)) {
			return;
		}
		Status(c, bot, event);
		return;
	}

	if (InFight(c)) {
		Tell(bot, "Not in the middle of a fight.");
		return;
	}

	NPC* npc = war_aldikar ? war_aldikar : near_us(def->turnin_npc_id);
	if (!npc) {
		if (event == Ring && entity_list.GetNPCByNPCTypeID(kWarAldikar)) {
			TellTurnIn(bot, contract, *def); // with his place in this zone
		} else {
			Tell(bot, fmt::format("Not here. Take me to {}.", def->turnin_where));
		}
		return;
	}

	// All or nothing: the state and the item.
	uint32 vault_id = 0;
	database.TransactionBegin();
	auto results = database.QueryDatabase(
		fmt::format(
			"UPDATE `bot_event_contracts` SET `state` = {}, `finished_at` = {} WHERE `bot_id` = {} AND `event` = {} AND `state` = {}",
			static_cast<int>(Done),
			Now(),
			contract.bot_id,
			contract.event,
			static_cast<int>(Killed)
		)
	);

	const bool ok = results.Success() && results.RowsAffected() == 1 && GiveToVault(bot, def->item_id, vault_id);
	if (!ok || !database.QueryDatabase("COMMIT").Success()) {
		database.TransactionRollback();
		LogError("[BotEvents] [{}] could not finish its [{}]; nothing was changed", bot->GetCleanName(), WordOf(event));
		Tell(bot, "Something went wrong, and I changed nothing. Ask me again later.");
		return;
	}

	LogInfo("[BotEvents] [{}] has finished its [{}]", bot->GetCleanName(), WordOf(event));

	if (!def->npc_text.empty()) {
		npc->FaceTarget(bot);
		npc->Say("%s", def->npc_text.c_str());
	}
	Tell(bot, def->finish_text);
	TellHowToEquip(bot, { { def->item_id, vault_id } });

	if (war_aldikar) {
		ShaveHead(c, bot, war_aldikar);
	}
}

void BotEvents::List(Client* c, uint8 event)
{
	const char* word = WordOf(event);
	const auto* def  = DefFor(event);

	auto line = [c](const std::string& text) {
		c->Message(Chat::White, "%s", text.c_str());
	};

	int  count   = 0;
	auto results = database.QueryDatabase(
		fmt::format(
			"SELECT b.`name`, b.`class`, e.`state`, e.`errand_seconds`, e.`credited_at`, b.`last_spawn`, e.`bot_id` "
			"FROM `bot_event_contracts` e JOIN `bot_data` b ON b.`bot_id` = e.`bot_id` "
			"WHERE e.`owner_id` = {} AND e.`event` = {} ORDER BY e.`state`, e.`started_at`, e.`bot_id`",
			c->CharacterID(),
			event
		)
	);
	for (auto row : results) {
		std::string where = fmt::format("{} earned", word);

		switch (Strings::ToUnsignedInt(row[2])) {
			case Errands: {
				const uint32 total = ErrandSecondsOf(event);
				uint32       done  = Strings::ToUnsignedInt(row[3]);
				if (!entity_list.GetBotByBotID(Strings::ToUnsignedInt(row[6]))) {
					const uint32 since = std::max(Strings::ToUnsignedInt(row[4]), Strings::ToUnsignedInt(row[5]));
					done += Now() > since ? Now() - since : 0;
				}
				where = done >= total ?
					"errands done; call it to hear the rest" :
					fmt::format("on errands, {} of free time to go", About(total - done));
				break;
			}
			case Ready:
				if (event == Ring) {
					where = WarBot() == Strings::ToUnsignedInt(row[6]) ? "is in its war" : "needs its war: ^ring summon at Sentry Badain";
				} else {
					where = def ? fmt::format("needs {}, in {}", def->boss_name, def->boss_zone_name) : "waits for its fight";
				}
				break;
			case Killed:
				where = def ? fmt::format("can finish. Go to {}", def->turnin_where) : "can finish";
				break;
			default:
				break;
		}

		line(fmt::format("  {} ({}): {}", row[0], GetClassIDName(static_cast<uint8>(Strings::ToUnsignedInt(row[1]))), where));
		++count;
	}

	// Those that have one without a contract, for example lent by the player.
	if (def) {
		const auto ids = fmt::format("{}", fmt::join(def->same_items, ","));
		results = database.QueryDatabase(
			fmt::format(
				"SELECT b.`name`, b.`class` FROM `bot_data` b WHERE b.`owner_id` = {} "
				"AND NOT EXISTS (SELECT 1 FROM `bot_event_contracts` e WHERE e.`bot_id` = b.`bot_id` AND e.`event` = {}) "
				"AND (EXISTS (SELECT 1 FROM `bot_inventories` i WHERE i.`bot_id` = b.`bot_id` AND i.`item_id` IN ({})) "
				"OR EXISTS (SELECT 1 FROM `bot_vault` v WHERE v.`bot_id` = b.`bot_id` AND v.`item_id` IN ({}))) "
				"ORDER BY b.`name`",
				c->CharacterID(),
				event,
				ids,
				ids
			)
		);
		for (auto row : results) {
			line(fmt::format("  {} ({}): has a {}", row[0], GetClassIDName(static_cast<uint8>(Strings::ToUnsignedInt(row[1]))), word));
			++count;
		}
	}

	line(
		count ?
			fmt::format("{} bot{} with a {} or on the way to one.", count, count != 1 ? "s" : "", word) :
			fmt::format("None of your bots has started its {}. Target one and say ^{} start.", word, word)
	);
}

// "How is your shawl going?", said to the bot. It never pays by itself.
void BotEvents::OnSay(Client* c, Bot* bot, const std::string& text)
{
	const std::string said = Strings::ToLower(text);

	auto has = [&said](std::initializer_list<std::string> words) {
		return std::any_of(words.begin(), words.end(), [&said](const std::string& w) { return said.find(w) != std::string::npos; });
	};

	for (const auto& kind : kEvents) {
		const std::string word = kind.word;
		const bool about_it = kind.event == Ring ?
			Mentions(said, "your ring") || Mentions(said, "your coldain ring") || Mentions(said, "your tenth ring") || Mentions(said, "your 10th ring") :
			has({"your " + word, "your prayer " + word});
		if (!about_it || bot->GetBotOwner() != c || !Available()) {
			continue;
		}

		if (has({"pay", "buy", "skip"})) {
			Pay(c, bot, kind.event, false);
		} else if (kind.event == Ring && has({"summon", "the war"})) {
			Summon(c, bot, kind.event);
		} else if (has({"start", "work on", "earn"})) {
			Start(c, bot, kind.event);
		} else if (has({"finish", "complete"})) {
			Finish(c, bot, kind.event);
		} else {
			Status(c, bot, kind.event);
		}
	}
}

void BotEvents::OnBotSpawn(Bot* bot)
{
	if (!bot || !bot->GetBotID() || !Available()) {
		return;
	}

	const uint32 last_seen = bot->GetLastSeenInWorld();
	for (auto& contract : LoadContracts(bot->GetBotID())) {
		const auto* def = DefFor(contract.event);
		if (!def) {
			continue;
		}

		if (contract.state != Errands) {
			Remind(bot, contract, *def, !Remaining(last_seen, kZoningSeconds));
			continue;
		}

		// Camped since its last save in the world (camp, zoning or autosave),
		// but never the same time twice. An epic at the same time takes nothing
		// away from it.
		const uint32 since = std::max(last_seen, contract.credited_at);
		const uint32 now   = Now();

		Advance(bot, contract, *def, last_seen && now > since ? now - since : 0);
	}
}

// A bot that falls while fighting for its contract keeps its claim. The note is
// kept on the mob: it goes away with it, or when it resets.
void BotEvents::OnBotDeath(Bot* bot)
{
	if (!bot || !bot->GetBotID() || !Available()) {
		return;
	}

	for (const auto& contract : LoadContracts(bot->GetBotID())) {
		const auto* def = DefFor(contract.event);
		if (!def || contract.state != Ready) {
			continue;
		}

		for (const auto& e : entity_list.GetNPCList()) {
			NPC* npc = e.second;
			if (npc && Contains(def->boss_npc_ids, npc->GetNPCTypeID()) && npc->IsEngaged() && InFightWith(npc, bot)) {
				npc->NoteEpicFallen(contract.bot_id);
			}
		}
	}
}

void BotEvents::OnNPCDeath(NPC* npc)
{
	if (!npc || !Available()) {
		return;
	}

	for (const auto& [event, def] : m_events) {
		if (!Contains(def.boss_npc_ids, npc->GetNPCTypeID())) {
			continue;
		}

		std::vector<uint32> took_part = npc->GetEpicFallen();
		for (auto* b : entity_list.GetBotList()) {
			if (b && InFightWith(npc, b)) {
				took_part.push_back(b->GetBotID()); // on the winning side: checked below
			}
		}

		// The war belongs to the bot that started it: no other bot counts.
		const uint32 war_bot = event == Ring ? WarBot() : 0;
		if (event == Ring) {
			if (!war_bot) {
				LogInfo("[BotEvents] [{}] died in a war that no bot had started", npc->GetCleanName());
				return;
			}
			if (!Contains(took_part, war_bot)) {
				WarWithoutItsBot(war_bot, npc);
				return;
			}
			took_part = { war_bot };
		}

		if (took_part.empty()) {
			return;
		}

		auto results = database.QueryDatabase(
			fmt::format(
				"SELECT e.`bot_id`, e.`owner_id`, b.`name` FROM `bot_event_contracts` e "
				"JOIN `bot_data` b ON b.`bot_id` = e.`bot_id` "
				"WHERE e.`state` = {} AND e.`event` = {} AND e.`bot_id` IN ({}) ORDER BY e.`started_at`, e.`bot_id`",
				static_cast<int>(Ready),
				event,
				fmt::join(took_part, ",")
			)
		);
		if (!results.Success() || !results.RowCount()) {
			LogInfo("[BotEvents] [{}] died, and no bot in the fight was waiting for it", npc->GetCleanName());
			continue;
		}

		const auto owners = OwnersOnSideOf(npc->GetHateDamageTop(npc));
		bool       given  = false;

		// One kill counts for one bot: the one that started first.
		for (auto row : results) {
			const uint32      bot_id   = Strings::ToUnsignedInt(row[0]);
			const uint32      owner_id = Strings::ToUnsignedInt(row[1]);
			const std::string name     = row[2];

			if (event != Ring && !owners.count(owner_id)) { // whoever fought for Thurgadin, it was its war
				continue;
			}

			Client* owner = entity_list.GetClientByCharID(owner_id);
			Bot*    bot   = entity_list.GetBotByBotID(bot_id);

			auto updated = database.QueryDatabase(
				fmt::format(
					"UPDATE `bot_event_contracts` SET `state` = {}, `killed_at` = {}, `reminded_at` = {}, `reminded_zone` = {} "
					"WHERE `bot_id` = {} AND `event` = {} AND `state` = {}",
					static_cast<int>(Killed),
					Now(),
					bot ? Now() : 0, // a fallen bot has not said it yet
					bot ? zone->GetZoneID() : 0,
					bot_id,
					event,
					static_cast<int>(Ready)
				)
			);
			if (!updated.Success() || updated.RowsAffected() != 1) {
				continue;
			}

			given = true;
			LogInfo("[BotEvents] [{}] has its kill: [{}]", name, npc->GetCleanName());

			Contract contract;
			if (bot && LoadContract(bot_id, event, contract)) {
				Tell(bot, def.piece.empty() ? fmt::format("{} is dead! We have won!", def.boss_name) : fmt::format("That is it, the {}!", def.piece));
				TellTurnIn(bot, contract, def);
			} else if (owner) {
				owner->Message(
					Chat::Yellow,
					"%s",
					fmt::format("{} fell in this fight, but it counts for its {}. Ask with ^{} once it is back.", name, WordOf(event), WordOf(event)).c_str()
				);
			}
			break;
		}

		if (!given) {
			LogInfo("[BotEvents] [{}] died, and it counts for none of the [{}] contracts waiting for it here", npc->GetCleanName(), results.RowCount());
		}
	}
}

// Narandi is dead, but the bot that started the war had no part in it. It is not
// its war any more, and the contract stays open for the next one.
void BotEvents::WarWithoutItsBot(uint32 bot_id, NPC* narandi) const
{
	if (NPC* master = entity_list.GetNPCByNPCTypeID(kRingTenMaster)) {
		master->DeleteEntityVariable("war_bot");
	}

	LogInfo("[BotEvents] [{}] died, and the bot [{}] that started the war was not in the fight", narandi->GetCleanName(), bot_id);

	Contract contract;
	Client*  owner = LoadContract(bot_id, Ring, contract) ? entity_list.GetClientByCharID(contract.owner_id) : nullptr;
	if (owner && contract.state == Ready) {
		owner->Message(
			Chat::Yellow,
			"%s",
			fmt::format("{} was not in the fight with {}. It needs another war for its ring.", database.botdb.GetBotNameByID(bot_id), narandi->GetCleanName()).c_str()
		);
	}
}

void BotEvents::OnBotDeleted(uint32 bot_id)
{
	if (!bot_id || !Available()) {
		return;
	}

	database.QueryDatabase(fmt::format("DELETE FROM `bot_event_contracts` WHERE `bot_id` = {}", bot_id));
}

std::string BotEvents::DeletionWarning(Bot* bot)
{
	if (!bot || !Available()) {
		return "";
	}

	std::vector<std::string> lost;
	const auto               contracts = LoadContracts(bot->GetBotID());
	for (const auto& [event, def] : m_events) {
		std::vector<HeldItem> held;
		HeldItems(bot, def.same_items, held);
		if (!held.empty()) {
			lost.push_back(fmt::format("its {}", ItemName(held.front().item_id)));
			continue;
		}

		const uint8 id = event;
		if (std::any_of(contracts.begin(), contracts.end(), [id](const Contract& e) { return e.event == id && e.state != Done; })) {
			lost.push_back(fmt::format("all its work toward its {}", WordOf(event)));
		}
	}

	return fmt::format("{}", fmt::join(lost, " and "));
}

bool BotEvents::IsContractItem(uint32 item_id)
{
	return Available() && std::any_of(m_events.begin(), m_events.end(), [item_id](const auto& e) {
		return Contains(e.second.same_items, item_id);
	});
}
