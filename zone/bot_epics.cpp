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


#include "bot_epics.h"

#include "bot.h"
#include "bot_database.h"
#include "entity.h"
#include "groups.h"
#include "npc.h"
#include "position.h"
#include "raids.h"
#include "zone.h"
#include "zonedb.h"
#include "../common/item_instance.h"
#include "../common/rulesys.h"
#include "../common/strings.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <memory>
#include <set>

extern Zone* zone;

BotEpics bot_epics;

namespace {

constexpr float  kSummonRange       = 300.0f; // of the spot a triggered fight starts at
constexpr uint32 kCalledNpcSeconds  = 180;    // a turn-in NPC we called stays this long
constexpr uint32 kReminderSeconds   = 3600;   // between two reminders of one bot
constexpr uint32 kZoningSeconds     = 120;    // away for less: it came along through a zone line

// Fights in two forms. The contract counts the last one. In the quest the first
// takes the place of somebody who stands there, and its death script brings the
// last with all its loot: ours is there before that, without any.
struct TwoForms {
	uint32 last;
	uint32 first;
	uint32 stands_there;
};

constexpr TwoForms kTwoForms[] = {
	{32085, 32084, 32038}, // Zordak Ragefire, then the dragon (cleric)
	{85208, 85211, 85153}, // Vorash, then Xenevorash (monk)
};

// Near enough to its boss to be in the fight: chain clerics stand well back, and
// fear scatters everybody.
constexpr float kFightRange = 300.0f;

// The hate list alone is not enough. A healer gets on it only by a heal that
// lands, and then half the time (EntityList::AddHealAggro): the cleric Aaar stood
// by for the 18 seconds the dragon lasted, and got nothing (2026-12-23).
bool InFightWith(NPC* npc, Bot* bot)
{
	return npc->CheckAggro(bot) || DistanceSquared(npc->GetPosition(), bot->GetPosition()) <= kFightRange * kFightRange;
}

const TwoForms* FormsOf(uint32 npc_type_id)
{
	for (const auto& f : kTwoForms) {
		if (f.last == npc_type_id || f.first == npc_type_id) {
			return &f;
		}
	}
	return nullptr;
}

uint32 Now()
{
	return static_cast<uint32>(std::time(nullptr));
}

uint32 RuleSeconds(int value)
{
	return static_cast<uint32>(std::max(0, value));
}

uint32 Remaining(uint32 since, uint32 duration)
{
	const uint64 end = static_cast<uint64>(since) + duration;
	return since && end > Now() ? static_cast<uint32>(end - Now()) : 0;
}

// Rounded up: "about 31 hours", "about 5 minutes", "20 seconds".
std::string About(uint32 seconds)
{
	auto say = [](uint32 n, const char* unit) {
		return fmt::format("about {} {}{}", n, unit, n != 1 ? "s" : "");
	};

	if (seconds >= 2 * 3600) {
		return say((seconds + 3599) / 3600, "hour");
	}
	if (seconds >= 2 * 60) {
		return say((seconds + 59) / 60, "minute");
	}

	return fmt::format("{} second{}", seconds, seconds != 1 ? "s" : "");
}

// Both ways a player can look it up: /loc shows y first, #loc shows x first.
std::string Spot(float x, float y)
{
	return fmt::format("/loc {:.0f}, {:.0f} (#loc: x {:.0f}, y {:.0f})", y, x, x, y);
}

// "1700 to the west", for a way of dx, dy. North is +y and west is +x.
std::string FarAndWhere(float dx, float dy)
{
	static const char* names[] = { "north", "northwest", "west", "southwest", "south", "southeast", "east", "northeast" };

	const float distance = std::hypot(dx, dy);
	const int   eighth   = static_cast<int>(std::lround(std::atan2(dx, dy) / (std::acos(-1.0) / 4)));

	return fmt::format(
		"{:.0f} to the {}",
		distance < 1000 ? std::round(distance / 10) * 10 : std::round(distance / 100) * 100,
		names[(eighth + 8) % 8]
	);
}

// Added to a text that names the spot; empty where it does not help.
std::string WayFrom(const Mob* from, const std::string& zone_short, float x, float y)
{
	if (!from || zone_short != zone->GetShortName() || std::hypot(x - from->GetX(), y - from->GetY()) <= kSummonRange) {
		return "";
	}

	return fmt::format(" It is about {} of you.", FarAndWhere(x - from->GetX(), y - from->GetY()));
}

// "the Maestro of Rancor", where a sentence starts with it.
std::string Capital(std::string text)
{
	if (!text.empty()) {
		text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
	}

	return text;
}

// Never through a format string: these texts come from the database.
void Tell(Bot* bot, const std::string& text)
{
	Mob* owner = bot ? bot->GetBotOwner() : nullptr;
	if (owner && owner->IsClient()) {
		owner->Message(Chat::Tell, "%s tells you, '%s'", bot->GetCleanName(), text.c_str());
	}
}

// The player or any of their bots. Not Client::IsEngaged(): players have no
// hate list of their own, so it is never true for them.
bool InFight(Client* c)
{
	if (c->GetAggroCount()) {
		return true;
	}

	const auto bots = entity_list.GetBotListByCharacterID(c->CharacterID());

	return std::any_of(bots.begin(), bots.end(), [](Bot* b) { return b && b->IsEngaged(); });
}

std::string ItemName(uint32 item_id)
{
	const auto* item = database.GetItem(item_id);
	return item ? item->Name : fmt::format("item {}", item_id);
}

// The player characters on the side of `top`, the one that led the damage.
// Bots stand in for their owner, who may have died and left the zone.
std::set<uint32> OwnersOnSideOf(Mob* top)
{
	std::set<uint32> owners;

	if (top && top->IsNPC()) { // a pet; Bot::IsNPC() is false
		const uint32 swarm_owner = top->CastToNPC()->GetSwarmOwner();
		top = swarm_owner ? entity_list.GetMobID(swarm_owner) : top->GetOwner();
	}

	if (!top) {
		return owners;
	}

	auto add = [&owners](Mob* m) {
		if (m && m->IsBot()) {
			owners.insert(m->CastToBot()->GetBotOwnerCharacterID());
		} else if (m && m->IsClient()) {
			owners.insert(m->CastToClient()->CharacterID());
		}
	};

	add(top);

	Raid* raid = nullptr;
	if (top->IsBot()) {
		raid = entity_list.GetRaidByBot(top->CastToBot());
	} else if (top->IsClient()) {
		raid = entity_list.GetRaidByClient(top->CastToClient());
	}

	if (raid) {
		// By name: a raid slot can point at a member that has left the zone.
		for (const auto& m : raid->members) {
			if (m.member_name[0] == '\0') {
				continue;
			}
			if (m.is_bot) {
				add(entity_list.GetBotByBotName(m.member_name));
			} else {
				add(entity_list.GetClientByName(m.member_name));
			}
		}
	} else if (Group* group = entity_list.GetGroupByMob(top)) {
		for (auto* m : group->members) {
			add(m);
		}
	}

	owners.erase(0);

	return owners;
}

} // namespace

bool BotEpics::Available(bool check_again)
{
	if (!m_checked || (check_again && !m_available)) {
		m_checked   = true;
		m_available = LoadDefinitions();
	}

	return m_available;
}

bool BotEpics::LoadDefinitions()
{
	m_classes.clear();
	m_bosses.clear();

	auto results = database.QueryDatabase(
		"SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name IN "
		"('bot_epic_contracts', 'bot_epic_classes', 'bot_epic_bosses', 'bot_epic_steps', 'bot_epic_finished', 'bot_vault')"
	);
	if (!results.Success() || !results.RowCount() || Strings::ToUnsignedInt(results.begin()[0]) != 6) {
		LogInfo("[BotEpics] off: utils/sql/git/bots/optional/2026_12_23_bots_epic_contracts.sql is not applied");
		return false;
	}

	results = database.QueryDatabase(
		"SELECT `class`, `item_1`, `item_2`, `alt_item`, `player_items`, `turnin_npc_id`, `turnin_where`, "
		"`caller_npc_id`, `call_x`, `call_y`, `call_z`, `call_heading`, `npc_text`, `finish_text`, `turnin_zone` "
		"FROM `bot_epic_classes` WHERE `enabled` = 1"
	);
	if (!results.Success()) {
		return false;
	}

	for (auto row : results) {
		ClassDef def;
		bool     items_ok = true;

		for (int i = 1; i <= 2; ++i) {
			if (const uint32 item_id = Strings::ToUnsignedInt(row[i])) {
				def.items.push_back(item_id);
			}
		}
		def.alt_item = Strings::ToUnsignedInt(row[3]);
		for (const auto& id : Strings::Split(row[4], ',')) {
			if (const uint32 item_id = Strings::ToUnsignedInt(id)) {
				def.player_items.push_back(item_id);
			}
		}
		def.turnin_npc_id = Strings::ToUnsignedInt(row[5]);
		def.turnin_where  = row[6];
		def.caller_npc_id = Strings::ToUnsignedInt(row[7]);
		def.call_x        = Strings::ToFloat(row[8]);
		def.call_y        = Strings::ToFloat(row[9]);
		def.call_z        = Strings::ToFloat(row[10]);
		def.call_heading  = Strings::ToFloat(row[11]);
		def.npc_text      = row[12];
		def.finish_text   = row[13];
		def.turnin_zone   = row[14];

		for (const auto item_id : def.items) {
			items_ok = items_ok && database.GetItem(item_id);
		}
		if (def.items.empty() || !items_ok || (def.alt_item && !database.GetItem(def.alt_item))) {
			LogError("[BotEpics] class [{}] is skipped: its items are missing or invalid", row[0]);
			continue;
		}

		m_classes[static_cast<uint8>(Strings::ToUnsignedInt(row[0]))] = def;
	}

	results = database.QueryDatabase("SELECT `class`, `text` FROM `bot_epic_steps` ORDER BY `class`, `step`");
	for (auto row : results) {
		if (auto it = m_classes.find(static_cast<uint8>(Strings::ToUnsignedInt(row[0]))); it != m_classes.end()) {
			it->second.steps.emplace_back(row[1]);
		}
	}

	results = database.QueryDatabase(
		"SELECT `class`, `npc_type_id`, `name`, `zone`, `zone_name`, `piece`, `triggered`, `x`, `y`, `z`, `heading` "
		"FROM `bot_epic_bosses` ORDER BY `class`, `sort`, `npc_type_id`"
	);
	for (auto row : results) {
		BossDef b;
		b.npc_type_id = Strings::ToUnsignedInt(row[1]);
		b.name        = row[2];
		b.zone        = row[3];
		b.zone_name   = row[4];
		b.piece       = row[5];
		b.triggered   = Strings::ToUnsignedInt(row[6]) != 0;
		b.x           = Strings::ToFloat(row[7]);
		b.y           = Strings::ToFloat(row[8]);
		b.z           = Strings::ToFloat(row[9]);
		b.heading     = Strings::ToFloat(row[10]);

		m_bosses[static_cast<uint8>(Strings::ToUnsignedInt(row[0]))].push_back(b);
	}

	LogInfo("[BotEpics] loaded [{}] classes", m_classes.size());

	return true;
}

const BotEpics::ClassDef* BotEpics::DefFor(uint8 class_id) const
{
	const auto it = m_classes.find(class_id);
	return it != m_classes.end() ? &it->second : nullptr;
}

const BotEpics::BossDef* BotEpics::BossFor(uint8 class_id, uint32 npc_type_id) const
{
	for (const uint8 list : { class_id, static_cast<uint8>(0) }) {
		if (const auto it = m_bosses.find(list); it != m_bosses.end()) {
			for (const auto& b : it->second) {
				if (b.npc_type_id == npc_type_id) {
					return &b;
				}
			}
		}
	}

	return nullptr;
}

// The first boss this owner has used least for this class: the signature
// fight, then the others of the class, then the pool, then over again.
uint32 BotEpics::PickBoss(uint32 owner_id, uint8 class_id) const
{
	std::map<uint32, uint32> used;

	auto results = database.QueryDatabase(
		fmt::format(
			"SELECT `boss_npc_id`, COUNT(*) FROM `bot_epic_contracts` "
			"WHERE `owner_id` = {} AND `class` = {} AND `boss_npc_id` != 0 GROUP BY `boss_npc_id`",
			owner_id,
			class_id
		)
	);
	for (auto row : results) {
		used[Strings::ToUnsignedInt(row[0])] = Strings::ToUnsignedInt(row[1]);
	}

	uint32 best      = 0;
	uint32 best_uses = 0;
	for (const uint8 list : { class_id, static_cast<uint8>(0) }) {
		const auto it = m_bosses.find(list);
		if (it == m_bosses.end()) {
			continue;
		}
		for (const auto& b : it->second) {
			const uint32 uses = used.count(b.npc_type_id) ? used[b.npc_type_id] : 0;
			if (!best || uses < best_uses) {
				best      = b.npc_type_id;
				best_uses = uses;
			}
		}
	}

	return best;
}

bool BotEpics::LoadContract(uint32 bot_id, Contract& contract) const
{
	auto results = database.QueryDatabase(
		fmt::format(
			"SELECT `bot_id`, `owner_id`, `class`, `state`, `errand_seconds`, `credited_at`, `steps_told`, "
			"`boss_npc_id`, `summoned_at`, `reminded_at`, `reminded_zone` FROM `bot_epic_contracts` WHERE `bot_id` = {}",
			bot_id
		)
	);
	if (!results.Success() || !results.RowCount()) {
		return false;
	}

	auto row = results.begin();
	contract.bot_id         = Strings::ToUnsignedInt(row[0]);
	contract.owner_id       = Strings::ToUnsignedInt(row[1]);
	contract.class_id       = static_cast<uint8>(Strings::ToUnsignedInt(row[2]));
	contract.state          = static_cast<uint8>(Strings::ToUnsignedInt(row[3]));
	contract.errand_seconds = Strings::ToUnsignedInt(row[4]);
	contract.credited_at    = Strings::ToUnsignedInt(row[5]);
	contract.steps_told     = static_cast<uint8>(Strings::ToUnsignedInt(row[6]));
	contract.boss_npc_id    = Strings::ToUnsignedInt(row[7]);
	contract.summoned_at    = Strings::ToUnsignedInt(row[8]);
	contract.reminded_at    = Strings::ToUnsignedInt(row[9]);
	contract.reminded_zone  = Strings::ToUnsignedInt(row[10]);

	return true;
}

// Add free time, tell what was finished with it, and name the boss when the
// errands are complete. The rule is read here, so a changed one applies to
// contracts that are already running.
void BotEpics::Advance(Bot* bot, Contract& contract, uint32 free_seconds)
{
	const auto* def = DefFor(contract.class_id);
	if (!def || contract.state != Errands) {
		return;
	}

	const uint32 total   = RuleSeconds(RuleI(Bots, EpicErrandSeconds));
	const uint32 errands = static_cast<uint32>(
		std::min<uint64>(static_cast<uint64>(contract.errand_seconds) + free_seconds, UINT32_MAX)
	);
	const bool   ready   = errands >= total;
	const size_t steps   = def->steps.size();
	const size_t reached = ready ? steps : static_cast<size_t>(static_cast<uint64>(errands) * steps / total);
	const size_t told    = std::max<size_t>(reached, contract.steps_told);
	const uint32 boss    = ready ? PickBoss(contract.owner_id, contract.class_id) : 0;

	auto results = database.QueryDatabase(
		fmt::format(
			"UPDATE `bot_epic_contracts` SET `errand_seconds` = {}, `credited_at` = {}, `steps_told` = {}, "
			"`state` = {}, `boss_npc_id` = {}, `ready_at` = {}, `reminded_at` = {}, `reminded_zone` = {} "
			"WHERE `bot_id` = {} AND `state` = {}",
			errands,
			Now(),
			told,
			static_cast<int>(boss ? Ready : Errands),
			boss,
			boss ? Now() : 0,
			boss ? Now() : 0, // it tells its boss below
			boss ? zone->GetZoneID() : 0,
			contract.bot_id,
			static_cast<int>(Errands)
		)
	);
	if (!results.Success()) {
		return;
	}

	for (size_t i = contract.steps_told; i < reached; ++i) {
		Tell(bot, def->steps[i]);
	}

	contract.errand_seconds = errands;
	contract.credited_at    = Now();
	contract.steps_told     = static_cast<uint8>(told);

	if (boss) {
		contract.state       = Ready;
		contract.boss_npc_id = boss;
		LogInfo("[BotEpics] [{}] finished its errands; boss [{}]", bot->GetCleanName(), boss);
		TellBoss(bot, contract);
	}
}

bool BotEpics::OwnerDidClass(uint32 owner_id, uint8 class_id) const
{
	auto results = database.QueryDatabase(
		fmt::format(
			"SELECT 1 FROM `bot_epic_contracts` WHERE `owner_id` = {} AND `class` = {} AND `state` = {} LIMIT 1",
			owner_id,
			class_id,
			static_cast<int>(Done)
		)
	);

	return results.Success() && results.RowCount();
}

// The player has, or once had, the real epic of the class: on them, in the
// bank, or lent to one of their bots.
bool BotEpics::PlayerFinishedClass(Client* c, uint8 class_id, const ClassDef& def) const
{
	auto results = database.QueryDatabase(
		fmt::format(
			"SELECT 1 FROM `bot_epic_finished` WHERE `character_id` = {} AND `class` = {}",
			c->CharacterID(),
			class_id
		)
	);
	if (results.Success() && results.RowCount()) {
		return true;
	}

	if (def.player_items.empty()) {
		return false;
	}

	bool found = false;
	for (const auto item_id : def.player_items) {
		found = found || c->GetInv().HasItem(
			item_id,
			0,
			invWhereWorn | invWherePersonal | invWhereBank | invWhereSharedBank | invWhereCursor
		) != EQ::invslot::SLOT_INVALID;
	}

	if (!found) {
		// Custom data is "key^value^": the tag Bot::MarkOwnerGift writes.
		results = database.QueryDatabase(
			fmt::format(
				"SELECT 1 FROM `bot_inventories` i JOIN `bot_data` b ON b.`bot_id` = i.`bot_id` "
				"WHERE b.`owner_id` = {} AND i.`item_id` IN ({}) AND i.`inst_custom_data` LIKE '%{}^{}^%' LIMIT 1",
				c->CharacterID(),
				fmt::join(def.player_items, ","),
				Bot::OWNER_GIFT_KEY,
				c->CharacterID()
			)
		);
		found = results.Success() && results.RowCount();
	}

	if (found) {
		database.QueryDatabase(
			fmt::format(
				"INSERT IGNORE INTO `bot_epic_finished` (`character_id`, `class`) VALUES ({}, {})",
				c->CharacterID(),
				class_id
			)
		);
	}

	return found;
}

uint32 BotEpics::BossCooldownLeft(uint32 owner_id, uint32 npc_type_id) const
{
	auto results = database.QueryDatabase(
		fmt::format(
			"SELECT IFNULL(MAX(`killed_at`), 0) FROM `bot_epic_contracts` WHERE `owner_id` = {} AND `boss_npc_id` = {}",
			owner_id,
			npc_type_id
		)
	);
	if (!results.Success() || !results.RowCount()) {
		return 0;
	}

	return Remaining(
		Strings::ToUnsignedInt(results.begin()[0]),
		RuleSeconds(RuleI(Bots, EpicBossCooldownSeconds))
	);
}

// False if the vault could not be read: then nothing may be given or swapped.
bool BotEpics::HeldEpics(Bot* bot, const ClassDef& def, std::vector<HeldItem>& held) const
{
	auto wanted = [&def](uint32 item_id) {
		return (def.alt_item && item_id == def.alt_item) ||
			std::find(def.items.begin(), def.items.end(), item_id) != def.items.end();
	};

	for (int16 slot = EQ::invslot::EQUIPMENT_BEGIN; slot <= EQ::invslot::EQUIPMENT_END; ++slot) {
		const auto* inst = bot->GetBotItem(slot);
		if (inst && wanted(inst->GetID())) {
			HeldItem h;
			h.item_id = inst->GetID();
			h.slot    = slot;
			h.gift    = bot->IsOwnerGift(inst);
			held.push_back(h);
		}
	}

	std::vector<BotVaultItem> vault;
	if (!database.botdb.LoadVaultItems(bot->GetBotID(), vault)) {
		return false;
	}
	for (const auto& v : vault) {
		if (wanted(v.item_id)) {
			HeldItem h;
			h.item_id  = v.item_id;
			h.vault_id = v.vault_id;
			held.push_back(h);
		}
	}

	return true;
}

bool BotEpics::GiveToVault(Bot* bot, uint32 item_id, uint32& vault_id) const
{
	const auto* item = database.GetItem(item_id);
	if (!item) {
		return false;
	}

	// No owner-gift tag: bot-bound from the start.
	std::unique_ptr<EQ::ItemInstance> inst(database.CreateItem(item_id, item->MaxCharges ? item->MaxCharges : 1));

	return inst && database.botdb.SaveVaultItem(bot->GetBotID(), inst.get(), vault_id);
}

// A finished contract whose epic is gone (a crash between two writes): give
// back what is missing. Bot-bound items have no way out, so this adds nothing.
bool BotEpics::RestoreMissing(Bot* bot, const ClassDef& def, const std::vector<HeldItem>& held)
{
	auto has = [&held](uint32 item_id) {
		return std::any_of(held.begin(), held.end(), [item_id](const HeldItem& h) {
			return h.item_id == item_id && !h.gift;
		});
	};

	if (def.alt_item && has(def.alt_item)) {
		return false;
	}

	bool restored = false;
	for (const auto item_id : def.items) {
		uint32 vault_id = 0;
		if (!has(item_id) && GiveToVault(bot, item_id, vault_id)) {
			LogInfo("[BotEpics] [{}] had lost item [{}]; restored to its vault", bot->GetCleanName(), item_id);
			Tell(bot, fmt::format("I had mislaid my {}. It is back in my vault.", ItemName(item_id)));
			restored = true;
		}
	}

	return restored;
}

NPC* BotEpics::SpawnFor(uint32 npc_type_id, float x, float y, float z, float heading, uint32 leave_seconds) const
{
	const NPCType* type = content_db.LoadNPCTypesData(npc_type_id);
	if (!type) {
		LogError("[BotEpics] npc_types [{}] does not exist", npc_type_id);
		return nullptr;
	}

	// No AddLootTable(): a fight that can be asked for must not be a farm.
	auto* npc = new NPC(type, nullptr, glm::vec4(x, y, z, heading), GravityBehavior::Water);
	npc->SetEpicLeave(leave_seconds);
	npc->SetEpicCalled();
	entity_list.AddNPC(npc, true, true);

	return npc;
}

void BotEpics::TellBoss(Bot* bot, const Contract& contract) const
{
	const auto* boss = BossFor(contract.class_id, contract.boss_npc_id);
	if (!boss) {
		Tell(bot, "I no longer know which boss I need. Ask a GM to look at bot_epic_bosses.");
		return;
	}

	if (boss->piece.empty()) {
		Tell(
			bot,
			fmt::format(
				"My errands are done. Before I finish my epic I want to earn it: help me defeat {} in {}.",
				boss->name,
				boss->zone_name
			)
		);
	} else {
		Tell(
			bot,
			fmt::format(
				"I have everything for my epic but one piece, the {}. {} has it, in {}. I must be in that fight.",
				boss->piece,
				Capital(boss->name),
				boss->zone_name
			)
		);
	}

	if (boss->triggered) {
		Tell(
			bot,
			fmt::format(
				"Take me to {} in {} and say ^epic summon when everybody is ready.{}",
				Spot(boss->x, boss->y),
				boss->zone_name,
				WayFrom(bot->GetBotOwner(), boss->zone, boss->x, boss->y)
			)
		);
		if (const uint32 left = Remaining(contract.summoned_at, RuleSeconds(RuleI(Bots, EpicSummonCooldownSeconds)))) {
			Tell(bot, fmt::format("I can start that fight again in {}.", About(left)));
		}
	}

	if (const uint32 left = BossCooldownLeft(contract.owner_id, contract.boss_npc_id)) {
		Tell(bot, fmt::format("You did this fight for another bot not long ago. It counts again in {}.", About(left)));
	}
}

void BotEpics::TellTurnIn(Bot* bot, const Contract& contract, const ClassDef& def) const
{
	if (!def.turnin_npc_id || OwnerDidClass(contract.owner_id, contract.class_id)) {
		Tell(bot, "I have everything, and I know the way. Say ^epic finish and I will go and complete my epic.");
	} else {
		Tell(bot, fmt::format("I have everything for my epic. Take me to {}. Then say ^epic finish.", def.turnin_where));
	}
}

// One tell from a bot that waits for its boss or its turn-in: when it is called
// (not when it zones along), and when it comes to the zone where it can go on.
void BotEpics::Remind(Bot* bot, const Contract& contract, const ClassDef& def, bool called) const
{
	Mob* owner = bot->GetBotOwner();
	if (!owner || !owner->IsClient() || InFight(owner->CastToClient())) { // raised in the middle of one
		return;
	}

	const BossDef* boss = nullptr;
	bool           trip = false;
	bool           here = false;

	if (contract.state == Ready) {
		boss = BossFor(contract.class_id, contract.boss_npc_id);
		if (!boss) {
			return;
		}
		here = boss->zone == zone->GetShortName();
	} else if (contract.state == Killed) {
		trip = def.turnin_npc_id && !OwnerDidClass(contract.owner_id, contract.class_id);
		here = trip && def.turnin_zone == zone->GetShortName();
	} else {
		return;
	}

	if (!here && !called) {
		return;
	}
	if (Remaining(contract.reminded_at, kReminderSeconds) && (!here || contract.reminded_zone == zone->GetZoneID())) {
		return;
	}

	std::string text;
	if (boss) {
		const uint32 counts_in = BossCooldownLeft(contract.owner_id, contract.boss_npc_id);
		const uint32 calls_in  = boss->triggered ?
			Remaining(contract.summoned_at, RuleSeconds(RuleI(Bots, EpicSummonCooldownSeconds))) : 0;

		if (!here && (counts_in || calls_in)) {
			return; // nothing to be done about it yet
		}

		if (!here) {
			text = fmt::format("Don't forget my epic: I still need to defeat {} in {}.", boss->name, boss->zone_name);
		} else if (counts_in) {
			text = fmt::format(
				"You defeated {} for another bot not long ago. For my epic it counts again in {}.",
				boss->name,
				About(counts_in)
			);
		} else if (calls_in) {
			text = fmt::format("For my epic I need to defeat {} here. I can start that fight again in {}.", boss->name, About(calls_in));
		} else if (boss->triggered) {
			text = fmt::format(
				"For my epic I need to defeat {} here. Take me to {} and say ^epic summon.{}",
				boss->name,
				Spot(boss->x, boss->y),
				WayFrom(owner, boss->zone, boss->x, boss->y)
			);
		} else {
			text = fmt::format("This is the place: for my epic I need to defeat {} here.", boss->name);
		}
	} else if (!trip) {
		text = "Don't forget my epic: I have everything. Say ^epic finish and I will go and complete it.";
	} else if (here) {
		text = fmt::format("This is the place to finish my epic. Take me to {}. Then say ^epic finish.", def.turnin_where);
	} else {
		text = fmt::format("Don't forget my epic: I have everything. Take me to {}. Then say ^epic finish.", def.turnin_where);
	}

	// Noted first: if that fails, better silent than at every zone line.
	auto results = database.QueryDatabase(
		fmt::format(
			"UPDATE `bot_epic_contracts` SET `reminded_at` = {}, `reminded_zone` = {} WHERE `bot_id` = {}",
			Now(),
			zone->GetZoneID(),
			contract.bot_id
		)
	);
	if (results.Success()) {
		Tell(bot, text);
	}
}

// given: item id, vault id
void BotEpics::TellHowToEquip(Bot* bot, const std::vector<std::pair<uint32, uint32>>& given) const
{
	// Name the hand: ^vaultequip alone would put both of a pair in the same
	// one, and a single weapon in the off hand if that is empty.
	int16 slot = EQ::invslot::slotPrimary;
	for (const auto& [item_id, vault_id] : given) {
		const auto* item     = database.GetItem(item_id);
		const bool  one_hand = item && (item->Slots & (1 << EQ::invslot::slotPrimary)) && (item->Slots & (1 << EQ::invslot::slotSecondary));
		Tell(
			bot,
			given.size() > 1 || one_hand ?
				fmt::format("{} is in my vault: ^vaultequip {} {}", ItemName(item_id), vault_id, slot++) :
				fmt::format("{} is in my vault: ^vaultequip {}", ItemName(item_id), vault_id)
		);
	}
}

void BotEpics::Status(Client* c, Bot* bot)
{
	const auto* def = DefFor(bot->GetClass());
	if (!def) {
		Tell(bot, "Nobody can tell me yet how to earn the epic of my class.");
		return;
	}

	std::vector<HeldItem> held;
	if (!HeldEpics(bot, *def, held)) {
		Tell(bot, "I couldn't reach my vault. Ask me again later.");
		return;
	}

	Contract contract;
	if (!LoadContract(bot->GetBotID(), contract)) {
		if (!held.empty()) {
			Tell(bot, "I already have my epic.");
		} else if (bot->GetLevel() < RuleI(Bots, EpicMinLevel)) {
			Tell(bot, fmt::format("I am not ready for my epic: I need to be level {}.", RuleI(Bots, EpicMinLevel)));
		} else {
			Tell(bot, "I would love to earn my epic. Say ^epic start, and I will work on it whenever I am camped.");
		}
		return;
	}

	const uint8 state_before = contract.state;
	Advance(bot, contract, 0);
	if (contract.state != state_before) {
		return; // it has just told everything
	}

	switch (contract.state) {
		case Errands: {
			const uint32 total = RuleSeconds(RuleI(Bots, EpicErrandSeconds));
			Tell(
				bot,
				fmt::format(
					"I have done {} of {} errands for my epic. I need {} more of free time, while I am camped. Or ask me about ^epic pay.",
					contract.steps_told,
					def->steps.size(),
					About(total > contract.errand_seconds ? total - contract.errand_seconds : 0)
				)
			);
			break;
		}
		case Ready:
			TellBoss(bot, contract);
			break;
		case Killed:
			TellTurnIn(bot, contract, *def);
			break;
		default:
			if (!RestoreMissing(bot, *def, held)) {
				Tell(bot, "I have earned my epic.");
			}
			break;
	}
}

void BotEpics::Start(Client* c, Bot* bot)
{
	const auto* def = DefFor(bot->GetClass());
	if (!def) {
		Tell(bot, "Nobody can tell me yet how to earn the epic of my class.");
		return;
	}

	Contract contract;
	if (LoadContract(bot->GetBotID(), contract)) {
		Status(c, bot);
		return;
	}

	if (bot->GetLevel() < RuleI(Bots, EpicMinLevel)) {
		Tell(bot, fmt::format("I am not ready for my epic: I need to be level {}.", RuleI(Bots, EpicMinLevel)));
		return;
	}

	std::vector<HeldItem> held;
	if (!HeldEpics(bot, *def, held)) {
		Tell(bot, "I couldn't reach my vault. Ask me again later.");
		return;
	}
	if (!held.empty()) {
		Tell(bot, fmt::format("I already have {}.", ItemName(held.front().item_id)));
		return;
	}

	// Bots of a class whose epic the player has finished do not count.
	if (!PlayerFinishedClass(c, bot->GetClass(), *def)) {
		auto results = database.QueryDatabase(
			fmt::format(
				"SELECT COUNT(*) FROM `bot_epic_contracts` e WHERE e.`owner_id` = {} AND e.`state` = {} "
				"AND NOT EXISTS (SELECT 1 FROM `bot_epic_finished` f WHERE f.`character_id` = e.`owner_id` AND f.`class` = e.`class`)",
				c->CharacterID(),
				static_cast<int>(Errands)
			)
		);
		if (!results.Success() || !results.RowCount()) {
			Tell(bot, "Something went wrong. Ask me again later.");
			return;
		}

		const int limit = RuleI(Bots, EpicMaxContracts);
		if (static_cast<int>(Strings::ToUnsignedInt(results.begin()[0])) >= limit) {
			Tell(
				bot,
				fmt::format(
					"Only {} of your bots can be on epic errands at once. Let one of them finish those first (^epic list).",
					limit
				)
			);
			return;
		}
	}

	contract             = Contract();
	contract.bot_id      = bot->GetBotID();
	contract.owner_id    = c->CharacterID();
	contract.class_id    = bot->GetClass();
	contract.credited_at = Now();

	auto results = database.QueryDatabase(
		fmt::format(
			"INSERT IGNORE INTO `bot_epic_contracts` (`bot_id`, `owner_id`, `class`, `credited_at`, `started_at`) "
			"VALUES ({}, {}, {}, {}, {})",
			contract.bot_id,
			contract.owner_id,
			contract.class_id,
			contract.credited_at,
			contract.credited_at
		)
	);
	if (!results.Success() || !results.RowsAffected()) {
		Tell(bot, "Something went wrong. Ask me again later.");
		return;
	}

	LogInfo("[BotEpics] [{}] starts its epic for [{}]", bot->GetCleanName(), c->GetCleanName());

	if (const uint32 total = RuleSeconds(RuleI(Bots, EpicErrandSeconds))) {
		Tell(
			bot,
			fmt::format(
				"Thank you! I will work on my epic whenever you camp me, and I will be there for every raid. I need {} of free time.",
				About(total)
			)
		);
	}

	Advance(bot, contract, 0);
}

// The bot buys its pieces from other adventurers. Free for a class whose epic
// the player has finished.
void BotEpics::Pay(Client* c, Bot* bot, bool confirmed)
{
	const auto* def = DefFor(bot->GetClass());

	Contract contract;
	if (!def || !LoadContract(bot->GetBotID(), contract) || contract.state != Errands) {
		Status(c, bot);
		return;
	}

	Advance(bot, contract, 0);
	if (contract.state != Errands) {
		return; // its errands are done already, and it has said so
	}

	const bool   free     = PlayerFinishedClass(c, contract.class_id, *def);
	const uint32 platinum = free ? 0 : RuleSeconds(RuleI(Bots, EpicSkipCost));
	const uint64 copper   = static_cast<uint64>(platinum) * 1000;

	if (!confirmed) {
		Tell(
			bot,
			platinum ?
				fmt::format(
					"I can buy my pieces from other adventurers. That costs {} platinum, and we still have to win the fight. Say ^epic pay confirm.",
					platinum
				) :
				std::string("I can get my pieces without my errands, for nothing. We still have to win the fight. Say ^epic pay confirm.")
		);
		return;
	}

	if (!c->HasMoney(copper)) {
		Tell(bot, fmt::format("That costs {} platinum. You do not have that much with you.", platinum));
		return;
	}

	const uint32 boss = PickBoss(contract.owner_id, contract.class_id);

	// The money and the new state are saved together.
	database.TransactionBegin();
	auto results = database.QueryDatabase(
		fmt::format(
			"UPDATE `bot_epic_contracts` SET `errand_seconds` = {}, `credited_at` = {}, `steps_told` = {}, "
			"`state` = {}, `boss_npc_id` = {}, `ready_at` = {}, `reminded_at` = {}, `reminded_zone` = {} "
			"WHERE `bot_id` = {} AND `state` = {}",
			RuleSeconds(RuleI(Bots, EpicErrandSeconds)),
			Now(),
			def->steps.size(),
			static_cast<int>(Ready),
			boss,
			Now(),
			Now(), // it tells its boss below
			zone->GetZoneID(),
			contract.bot_id,
			static_cast<int>(Errands)
		)
	);

	const bool changed = boss && results.Success() && results.RowsAffected() == 1;
	const bool paid    = changed && (!copper || c->TakeMoneyFromPP(copper, true));
	if (!paid || !database.QueryDatabase("COMMIT").Success()) {
		database.TransactionRollback();
		if (paid && copper) {
			c->AddMoneyToPP(copper, true);
		}
		LogError("[BotEpics] [{}] could not skip its errands; nothing was changed", bot->GetCleanName());
		Tell(bot, "Something went wrong, and I changed nothing. Ask me again later.");
		return;
	}

	LogInfo("[BotEpics] [{}] skips its errands for [{}] platinum of [{}]", bot->GetCleanName(), platinum, c->GetCleanName());
	Tell(bot, "Thank you! Other adventurers had the pieces, and now I have them.");

	contract.state       = Ready;
	contract.boss_npc_id = boss;
	TellBoss(bot, contract);
}

// "How is your epic going?", said to the bot. Only "your epic": people say epic
// about other things. It never pays by itself.
void BotEpics::OnSay(Client* c, Bot* bot, const std::string& text)
{
	const std::string said = Strings::ToLower(text);
	if (said.find("your epic") == std::string::npos || bot->GetBotOwner() != c || !Available()) {
		return;
	}

	auto has = [&said](std::initializer_list<const char*> words) {
		return std::any_of(words.begin(), words.end(), [&said](const char* w) { return said.find(w) != std::string::npos; });
	};

	if (has({"pay", "buy", "skip"})) {
		Pay(c, bot, false);
	} else if (has({"start", "work on", "earn"})) {
		Start(c, bot);
	} else if (has({"summon", "call"})) {
		Summon(c, bot);
	} else if (has({"finish", "complete"})) {
		Finish(c, bot);
	} else if (has({"swap"})) {
		Swap(c, bot);
	} else {
		Status(c, bot);
	}
}

void BotEpics::Summon(Client* c, Bot* bot)
{
	Contract contract;
	if (!LoadContract(bot->GetBotID(), contract) || contract.state != Ready) {
		Status(c, bot);
		return;
	}

	const auto* boss = BossFor(contract.class_id, contract.boss_npc_id);
	if (!boss) {
		TellBoss(bot, contract);
		return;
	}

	if (!boss->triggered) {
		Tell(bot, fmt::format("I can't call {}. We have to find that one ourselves, in {}.", boss->name, boss->zone_name));
		return;
	}

	if (
		boss->zone != zone->GetShortName() ||
		std::hypot(c->GetX() - boss->x, c->GetY() - boss->y) > kSummonRange
	) {
		Tell(
			bot,
			fmt::format(
				"Not here. Take me to {} in {}.{}",
				Spot(boss->x, boss->y),
				boss->zone_name,
				WayFrom(c, boss->zone, boss->x, boss->y)
			)
		);
		return;
	}

	if (InFight(c)) {
		Tell(bot, "Not in the middle of a fight.");
		return;
	}

	const auto* forms = FormsOf(boss->npc_type_id);
	if (entity_list.GetNPCByNPCTypeID(boss->npc_type_id) || (forms && entity_list.GetNPCByNPCTypeID(forms->first))) {
		Tell(bot, fmt::format("{} is already here!", boss->name));
		return;
	}

	if (const uint32 left = BossCooldownLeft(contract.owner_id, contract.boss_npc_id)) {
		Tell(bot, fmt::format("You did this fight for another bot not long ago. It counts again in {}.", About(left)));
		return;
	}

	const uint32 cooldown = RuleSeconds(RuleI(Bots, EpicSummonCooldownSeconds));
	if (const uint32 left = Remaining(contract.summoned_at, cooldown)) {
		Tell(bot, fmt::format("I can start that fight again in {}.", About(left)));
		return;
	}

	// Taken before the spawn, and only if nobody else has just done it.
	auto results = database.QueryDatabase(
		fmt::format(
			"UPDATE `bot_epic_contracts` SET `summoned_at` = {} WHERE `bot_id` = {} AND `state` = {} AND `summoned_at` = {}",
			Now(),
			contract.bot_id,
			static_cast<int>(Ready),
			contract.summoned_at
		)
	);
	if (!results.Success() || !results.RowsAffected()) {
		Tell(bot, "Something went wrong. Ask me again later.");
		return;
	}

	const uint32 stay = RuleSeconds(RuleI(Bots, EpicSummonedBossSeconds));
	if (!SpawnFor(forms ? forms->first : boss->npc_type_id, boss->x, boss->y, boss->z, boss->heading, stay)) {
		database.QueryDatabase(
			fmt::format(
				"UPDATE `bot_epic_contracts` SET `summoned_at` = {} WHERE `bot_id` = {}",
				contract.summoned_at,
				contract.bot_id
			)
		);
		Tell(bot, "Something went wrong: nobody came. Tell a GM.");
		return;
	}

	if (NPC* there = forms ? entity_list.GetNPCByNPCTypeID(forms->stands_there) : nullptr) {
		there->Depop(true); // its respawn time starts, as in the quest
	}

	LogInfo("[BotEpics] [{}] calls [{}]", bot->GetCleanName(), boss->name);
	Tell(
		bot,
		stay ?
			fmt::format("{} is here! We have {} to start the fight.", boss->name, About(stay)) :
			fmt::format("{} is here!", boss->name)
	);
}

void BotEpics::Finish(Client* c, Bot* bot)
{
	const auto* def = DefFor(bot->GetClass());

	Contract contract;
	if (!def || !LoadContract(bot->GetBotID(), contract) || contract.state != Killed) {
		Status(c, bot);
		return;
	}

	if (InFight(c)) {
		Tell(bot, "Not in the middle of a fight.");
		return;
	}

	NPC* npc    = nullptr;
	bool called = false;
	if (def->turnin_npc_id && !OwnerDidClass(contract.owner_id, contract.class_id)) {
		const float range = RuleI(Range, Say);

		auto near_both = [&](Mob* m) {
			return m &&
				Distance(glm::vec3(m->GetPosition()), glm::vec3(c->GetPosition())) <= range &&
				Distance(glm::vec3(m->GetPosition()), glm::vec3(bot->GetPosition())) <= range;
		};

		npc = entity_list.GetNPCByNPCTypeID(def->turnin_npc_id);
		if (!npc && def->caller_npc_id && near_both(entity_list.GetNPCByNPCTypeID(def->caller_npc_id))) {
			npc = SpawnFor(
				def->turnin_npc_id,
				def->call_x,
				def->call_y,
				def->call_z,
				def->call_heading,
				kCalledNpcSeconds
			);
			called = npc != nullptr;
		}

		if (called && !near_both(npc)) {
			Tell(
				bot,
				fmt::format(
					"{} is here now, {}. Take me closer, and ask me again.",
					npc->GetCleanName(),
					FarAndWhere(npc->GetX() - c->GetX(), npc->GetY() - c->GetY())
				)
			);
			return;
		}

		if (!near_both(npc)) {
			Tell(bot, fmt::format("Not here. Take me to {}.", def->turnin_where));
			return;
		}
	}

	// All or nothing: the state and every item.
	std::vector<std::pair<uint32, uint32>> given;
	database.TransactionBegin();

	auto results = database.QueryDatabase(
		fmt::format(
			"UPDATE `bot_epic_contracts` SET `state` = {}, `finished_at` = {} WHERE `bot_id` = {} AND `state` = {}",
			static_cast<int>(Done),
			Now(),
			contract.bot_id,
			static_cast<int>(Killed)
		)
	);

	bool ok = results.Success() && results.RowsAffected() == 1;
	for (const auto item_id : def->items) {
		uint32 vault_id = 0;
		ok = ok && GiveToVault(bot, item_id, vault_id);
		given.emplace_back(item_id, vault_id);
	}

	if (!ok || !database.QueryDatabase("COMMIT").Success()) {
		database.TransactionRollback();
		LogError("[BotEpics] [{}] could not finish its epic; nothing was changed", bot->GetCleanName());
		Tell(bot, "Something went wrong, and I changed nothing. Ask me again later.");
		return;
	}

	LogInfo("[BotEpics] [{}] has finished its epic", bot->GetCleanName());

	if (npc && !def->npc_text.empty()) {
		npc->FaceTarget(bot);
		npc->Say("%s", def->npc_text.c_str());
	}
	Tell(bot, def->finish_text);
	TellHowToEquip(bot, given);
}

// The epics that have to be clicked (bot_epic_clicks.cpp).
void BotEpics::Use(Client* c, Bot* bot, const std::string& on_off)
{
	if (!Bot::HasEpicClick(bot->GetClass())) {
		Tell(bot, "The epic of my class works by itself. There is nothing to turn on or off.");
		return;
	}

	if (on_off == "on" || on_off == "off") {
		bot->SetEpicUse(on_off == "on");
	} else if (!on_off.empty()) {
		c->Message(Chat::White, "Usage: ^epic use on | off");
		return;
	}

	const bool enchanter = bot->GetClass() == Class::Enchanter;
	if (bot->GetEpicUse()) {
		Tell(bot, enchanter ?
			"I give haste with my epic, and save the mana of my own haste spells." :
			"I use my epic by myself whenever it helps.");
	} else {
		Tell(bot, enchanter ?
			"I cast my own haste spells. I use my epic only when you tell me to." :
			"I use my epic only when you tell me to.");
	}
}

// Items, not the contract, decide here: bots that had their epic before
// contracts existed can swap too.
void BotEpics::Swap(Client* c, Bot* bot)
{
	const auto* def = DefFor(bot->GetClass());
	if (!def || !def->alt_item) {
		Tell(bot, "My epic has only one form.");
		return;
	}

	if (InFight(c)) {
		Tell(bot, "Not in the middle of a fight.");
		return;
	}

	std::vector<HeldItem> held;
	if (!HeldEpics(bot, *def, held)) {
		Tell(bot, "I couldn't reach my vault, so I changed nothing.");
		return;
	}

	std::vector<HeldItem> base;
	std::vector<HeldItem> alt;
	for (const auto& h : held) {
		if (h.gift) {
			Tell(bot, fmt::format("The {} is yours, not mine. I can only change my own.", ItemName(h.item_id)));
			return;
		}
		(h.item_id == def->alt_item ? alt : base).push_back(h);
	}

	auto has_base = [&](uint32 item_id) {
		return std::any_of(base.begin(), base.end(), [item_id](const HeldItem& h) { return h.item_id == item_id; });
	};
	const bool full_base = base.size() == def->items.size() &&
		std::all_of(def->items.begin(), def->items.end(), has_base);

	const bool to_alt = full_base && alt.empty();
	if (!to_alt && !(alt.size() == 1 && base.empty())) {
		Tell(bot, "I need my whole epic for that: all of one form, and nothing of the other.");
		return;
	}

	const auto& from = to_alt ? base : alt;
	const auto  into = to_alt ? std::vector<uint32>{ def->alt_item } : def->items;

	const bool worn = from.front().slot >= 0;
	for (const auto& h : from) {
		if ((h.slot >= 0) != worn) {
			Tell(bot, "Let me wear all of it first, or none of it (^vaultlist).");
			return;
		}
	}

	// Worn, the new form takes both hands.
	const std::vector<int16> hands = { EQ::invslot::slotPrimary, EQ::invslot::slotSecondary };
	if (worn) {
		for (const auto slot : hands) {
			const auto* inst = bot->GetBotItem(slot);
			if (inst && std::none_of(from.begin(), from.end(), [slot](const HeldItem& h) { return h.slot == slot; })) {
				Tell(bot, fmt::format("My other hand holds {}. Take that away first.", inst->GetItem()->Name));
				return;
			}
		}
		if (std::any_of(from.begin(), from.end(), [&hands](const HeldItem& h) {
			return std::find(hands.begin(), hands.end(), h.slot) == hands.end();
		})) {
			Tell(bot, "I have to hold it in my hands for that.");
			return;
		}
	}

	std::vector<std::unique_ptr<EQ::ItemInstance>> fresh;
	for (const auto item_id : into) {
		const auto* item = database.GetItem(item_id);
		fresh.emplace_back(item ? database.CreateItem(item_id, item->MaxCharges ? item->MaxCharges : 1) : nullptr);
		if (!fresh.back()) {
			Tell(bot, "Something went wrong, and I changed nothing.");
			return;
		}
	}

	// The old form must be gone before the new one is written, and both
	// happen together or not at all.
	std::vector<std::pair<uint32, uint32>> given;
	bool ok = true;
	database.TransactionBegin();

	for (const auto& h : from) {
		if (worn) {
			auto results = database.QueryDatabase(
				fmt::format(
					"DELETE FROM `bot_inventories` WHERE `bot_id` = {} AND `slot_id` = {} AND `item_id` = {}",
					bot->GetBotID(),
					h.slot,
					h.item_id
				)
			);
			ok = ok && results.Success() && results.RowsAffected() == 1;
		} else {
			ok = ok && database.botdb.DeleteVaultItem(bot->GetBotID(), h.vault_id);
		}
	}

	for (size_t i = 0; ok && i < fresh.size(); ++i) {
		uint32 vault_id = 0;
		ok = worn ?
			database.botdb.SaveItemBySlot(bot, hands[i], fresh[i].get()) :
			database.botdb.SaveVaultItem(bot->GetBotID(), fresh[i].get(), vault_id);
		given.emplace_back(into[i], vault_id);
	}

	if (!ok || !database.QueryDatabase("COMMIT").Success()) {
		database.TransactionRollback();
		LogError("[BotEpics] [{}] could not swap its epic; nothing was changed", bot->GetCleanName());
		Tell(bot, "Something went wrong, and I changed nothing.");
		return;
	}

	LogInfo("[BotEpics] [{}] swaps its epic to [{}]", bot->GetCleanName(), into.front());

	if (!worn) {
		TellHowToEquip(bot, given);
		return;
	}

	for (const auto& h : from) {
		bot->GetInv().DeleteItem(h.slot);
		bot->BotRemoveEquipItem(h.slot);
	}
	for (size_t i = 0; i < fresh.size(); ++i) {
		bot->GetInv().PutItem(hands[i], *fresh[i]);
		bot->BotAddEquipItem(hands[i], into[i]);
	}
	bot->CalcBotStats(false);

	Tell(bot, fmt::format("I now hold {}.", to_alt ? ItemName(into[0]) : fmt::format("{} and {}", ItemName(into[0]), into.size() > 1 ? ItemName(into[1]) : "")));
}

void BotEpics::List(Client* c)
{
	auto line = [c](const std::string& text) {
		c->Message(Chat::White, "%s", text.c_str());
	};

	auto results = database.QueryDatabase(
		fmt::format(
			"SELECT b.`name`, e.`class`, e.`state`, e.`errand_seconds`, e.`credited_at`, b.`last_spawn`, e.`boss_npc_id`, e.`bot_id` "
			"FROM `bot_epic_contracts` e JOIN `bot_data` b ON b.`bot_id` = e.`bot_id` "
			"WHERE e.`owner_id` = {} ORDER BY e.`state`, e.`started_at`, e.`bot_id`",
			c->CharacterID()
		)
	);

	int count = 0;
	for (auto row : results) {
		const uint8 class_id = static_cast<uint8>(Strings::ToUnsignedInt(row[1]));
		const auto* def      = DefFor(class_id);
		std::string where    = "epic earned";

		switch (Strings::ToUnsignedInt(row[2])) {
			case Errands: {
				const uint32 total = RuleSeconds(RuleI(Bots, EpicErrandSeconds));
				uint32       done  = Strings::ToUnsignedInt(row[3]);
				if (!entity_list.GetBotByBotID(Strings::ToUnsignedInt(row[7]))) {
					const uint32 since = std::max(Strings::ToUnsignedInt(row[4]), Strings::ToUnsignedInt(row[5]));
					done += Now() > since ? Now() - since : 0;
				}
				where = done >= total ?
					"errands done; call it to hear the rest" :
					fmt::format("on errands, {} of free time to go", About(total - done));
				break;
			}
			case Ready: {
				const auto* boss = BossFor(class_id, Strings::ToUnsignedInt(row[6]));
				where = boss ? fmt::format("needs {}, in {}", boss->name, boss->zone_name) : "needs a boss that is not in the list";
				break;
			}
			case Killed:
				where = !def || !def->turnin_npc_id || OwnerDidClass(c->CharacterID(), class_id) ?
					"can finish: ^epic finish" :
					fmt::format("can finish. Go to {}", def->turnin_where);
				break;
			default:
				break;
		}

		line(fmt::format("  {} ({}): {}", row[0], GetClassIDName(class_id), where));
		++count;
	}

	// Epics from before contracts, or lent by the player.
	std::vector<uint32> ids;
	for (const auto& [class_id, def] : m_classes) {
		ids.insert(ids.end(), def.items.begin(), def.items.end());
		if (def.alt_item) {
			ids.push_back(def.alt_item);
		}
	}

	if (!ids.empty()) {
		results = database.QueryDatabase(
			fmt::format(
				"SELECT b.`name`, b.`class` FROM `bot_data` b WHERE b.`owner_id` = {} "
				"AND NOT EXISTS (SELECT 1 FROM `bot_epic_contracts` e WHERE e.`bot_id` = b.`bot_id`) "
				"AND (EXISTS (SELECT 1 FROM `bot_inventories` i WHERE i.`bot_id` = b.`bot_id` AND i.`item_id` IN ({})) "
				"OR EXISTS (SELECT 1 FROM `bot_vault` v WHERE v.`bot_id` = b.`bot_id` AND v.`item_id` IN ({}))) "
				"ORDER BY b.`name`",
				c->CharacterID(),
				fmt::join(ids, ","),
				fmt::join(ids, ",")
			)
		);
		for (auto row : results) {
			line(fmt::format("  {} ({}): has its epic", row[0], GetClassIDName(static_cast<uint8>(Strings::ToUnsignedInt(row[1])))));
			++count;
		}
	}

	line(count ? fmt::format("{} bot{} with an epic or on the way to one.", count, count != 1 ? "s" : "") : "None of your bots has started its epic. Target one and say ^epic start.");
}

void BotEpics::OnBotSpawn(Bot* bot)
{
	if (!bot || !bot->GetBotID() || !Available()) {
		return;
	}

	const auto* def = DefFor(bot->GetClass());
	Contract    contract;
	if (!def || !LoadContract(bot->GetBotID(), contract)) {
		return;
	}

	if (contract.state != Errands) {
		Remind(bot, contract, *def, !Remaining(bot->GetLastSeenInWorld(), kZoningSeconds));
		return;
	}

	// Camped since its last save in the world (camp, zoning or autosave), but
	// never the same time twice.
	const uint32 last_seen = bot->GetLastSeenInWorld();
	const uint32 since     = std::max(last_seen, contract.credited_at);
	const uint32 now       = Now();

	Advance(bot, contract, last_seen && now > since ? now - since : 0);
}

// A bot that falls while fighting its boss keeps its claim. The note is kept on
// the boss: it goes away with it, or when it resets.
void BotEpics::OnBotDeath(Bot* bot)
{
	if (!bot || !bot->GetBotID() || !Available() || !DefFor(bot->GetClass())) {
		return;
	}

	Contract contract;
	if (!LoadContract(bot->GetBotID(), contract) || contract.state != Ready) {
		return;
	}

	const auto* forms = FormsOf(contract.boss_npc_id);
	for (const auto& e : entity_list.GetNPCList()) {
		NPC*       npc = e.second;
		const bool its = npc && (npc->GetNPCTypeID() == contract.boss_npc_id || (forms && npc->GetNPCTypeID() == forms->first));
		if (its && npc->IsEngaged() && InFightWith(npc, bot)) {
			npc->NoteEpicFallen(contract.bot_id);
		}
	}
}

void BotEpics::OnNPCDeath(NPC* npc)
{
	if (!npc || !Available()) {
		return;
	}

	const uint32 npc_type_id = npc->GetNPCTypeID();
	const auto*  forms       = FormsOf(npc_type_id);
	if (forms && forms->first == npc_type_id) {
		if (npc->IsEpicCalled() && !entity_list.GetNPCByNPCTypeID(forms->last)) {
			const uint32 stay = RuleSeconds(RuleI(Bots, EpicSummonedBossSeconds));
			NPC* last = SpawnFor(forms->last, npc->GetX(), npc->GetY(), npc->GetZ(), npc->GetHeading(), stay);
			for (const uint32 bot_id : npc->GetEpicFallen()) {
				if (last) {
					last->NoteEpicFallen(bot_id); // it is all one fight
				}
			}
		}
		return;
	}

	const bool   is_boss     = std::any_of(m_bosses.begin(), m_bosses.end(), [npc_type_id](const auto& list) {
		return std::any_of(list.second.begin(), list.second.end(), [npc_type_id](const BossDef& b) {
			return b.npc_type_id == npc_type_id;
		});
	});
	if (!is_boss) {
		return;
	}

	std::vector<uint32> took_part = npc->GetEpicFallen();
	for (auto* b : entity_list.GetBotList()) {
		if (b && InFightWith(npc, b)) {
			took_part.push_back(b->GetBotID()); // on the winning side: checked below
		}
	}
	if (took_part.empty()) {
		return;
	}

	auto results = database.QueryDatabase(
		fmt::format(
			"SELECT e.`bot_id`, e.`owner_id`, e.`class`, b.`name` FROM `bot_epic_contracts` e "
			"JOIN `bot_data` b ON b.`bot_id` = e.`bot_id` "
			"WHERE e.`state` = {} AND e.`boss_npc_id` = {} AND e.`bot_id` IN ({}) ORDER BY e.`started_at`, e.`bot_id`",
			static_cast<int>(Ready),
			npc_type_id,
			fmt::join(took_part, ",")
		)
	);
	if (!results.Success() || !results.RowCount()) {
		LogInfo("[BotEpics] [{}] died, and no bot in the fight was waiting for it", npc->GetCleanName());
		return;
	}

	const auto owners = OwnersOnSideOf(npc->GetHateDamageTop(npc));

	// One kill counts for one bot: the one that started first.
	for (auto row : results) {
		const uint32      bot_id   = Strings::ToUnsignedInt(row[0]);
		const uint32      owner_id = Strings::ToUnsignedInt(row[1]);
		const uint8       class_id = static_cast<uint8>(Strings::ToUnsignedInt(row[2]));
		const std::string name     = row[3];

		if (!owners.count(owner_id)) {
			continue;
		}

		Client* owner = entity_list.GetClientByCharID(owner_id);
		Bot*    bot   = entity_list.GetBotByBotID(bot_id);

		if (const uint32 left = BossCooldownLeft(owner_id, npc_type_id)) {
			if (owner) {
				owner->Message(
					Chat::Yellow,
					"%s",
					fmt::format(
						"This fight does not count for {}: you did it for another bot not long ago. It counts again in {}.",
						name,
						About(left)
					).c_str()
				);
			}
			continue;
		}

		auto updated = database.QueryDatabase(
			fmt::format(
				"UPDATE `bot_epic_contracts` SET `state` = {}, `killed_at` = {}, `reminded_at` = {}, `reminded_zone` = {} "
				"WHERE `bot_id` = {} AND `state` = {} AND `boss_npc_id` = {}",
				static_cast<int>(Killed),
				Now(),
				bot ? Now() : 0, // a fallen bot has not said it yet
				bot ? zone->GetZoneID() : 0,
				bot_id,
				static_cast<int>(Ready),
				npc_type_id
			)
		);
		if (!updated.Success() || updated.RowsAffected() != 1) {
			continue;
		}

		const auto* boss = BossFor(class_id, npc_type_id);
		LogInfo("[BotEpics] [{}] has its kill: [{}]", name, npc->GetCleanName());

		if (bot && boss && !boss->piece.empty()) {
			Tell(bot, fmt::format("That is it, the {}!", boss->piece));
		}
		if (bot) {
			Contract contract;
			const auto* def = DefFor(class_id);
			if (def && LoadContract(bot_id, contract)) {
				TellTurnIn(bot, contract, *def);
			}
		} else if (owner) {
			owner->Message(
				Chat::Yellow,
				"%s",
				fmt::format("{} fell in this fight, but it counts for its epic. Ask with ^epic once it is back.", name).c_str()
			);
		}

		return;
	}

	LogInfo("[BotEpics] [{}] died, and it counts for none of the [{}] contracts waiting for it here", npc->GetCleanName(), results.RowCount());
}

void BotEpics::OnBotDeleted(uint32 bot_id)
{
	if (!bot_id || !Available()) {
		return;
	}

	// A finished one stays: the owner has done that class, and that boss.
	database.QueryDatabase(
		fmt::format(
			"DELETE FROM `bot_epic_contracts` WHERE `bot_id` = {} AND `state` != {}",
			bot_id,
			static_cast<int>(Done)
		)
	);
}

std::string BotEpics::DeletionWarning(Bot* bot)
{
	if (!bot || !Available()) {
		return "";
	}

	if (const auto* def = DefFor(bot->GetClass())) {
		std::vector<HeldItem> held;
		HeldEpics(bot, *def, held);
		if (!held.empty()) {
			return fmt::format("its epic, {}", ItemName(held.front().item_id));
		}
	}

	Contract contract;
	if (LoadContract(bot->GetBotID(), contract) && contract.state != Done) {
		return "all its work toward its epic";
	}

	return "";
}

bool BotEpics::IsContractEpic(uint32 item_id)
{
	if (!Available()) {
		return false;
	}

	return std::any_of(m_classes.begin(), m_classes.end(), [item_id](const auto& c) {
		return c.second.alt_item == item_id ||
			std::find(c.second.items.begin(), c.second.items.end(), item_id) != c.second.items.end();
	});
}
