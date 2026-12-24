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


#include "bot_contracts.h"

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
#include "../common/strings.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <memory>

extern Zone* zone;

namespace BotContracts {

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

// On the player, in the bank, or lent to one of their bots.
bool PlayerOwnsAny(Client* c, const std::vector<uint32>& item_ids)
{
	if (item_ids.empty()) {
		return false;
	}

	for (const auto item_id : item_ids) {
		if (c->GetInv().HasItem(
			item_id,
			0,
			invWhereWorn | invWherePersonal | invWhereBank | invWhereSharedBank | invWhereCursor
		) != EQ::invslot::SLOT_INVALID) {
			return true;
		}
	}

	// Custom data is "key^value^": the tag Bot::MarkOwnerGift writes.
	auto results = database.QueryDatabase(
		fmt::format(
			"SELECT 1 FROM `bot_inventories` i JOIN `bot_data` b ON b.`bot_id` = i.`bot_id` "
			"WHERE b.`owner_id` = {} AND i.`item_id` IN ({}) AND i.`inst_custom_data` LIKE '%{}^{}^%' LIMIT 1",
			c->CharacterID(),
			fmt::join(item_ids, ","),
			Bot::OWNER_GIFT_KEY,
			c->CharacterID()
		)
	);

	return results.Success() && results.RowCount();
}

// False if the vault could not be read: then nothing may be given or swapped.
bool HeldItems(Bot* bot, const std::vector<uint32>& item_ids, std::vector<HeldItem>& held)
{
	auto wanted = [&item_ids](uint32 item_id) {
		return std::find(item_ids.begin(), item_ids.end(), item_id) != item_ids.end();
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

bool GiveToVault(Bot* bot, uint32 item_id, uint32& vault_id)
{
	const auto* item = database.GetItem(item_id);
	if (!item) {
		return false;
	}

	// No owner-gift tag: bot-bound from the start.
	std::unique_ptr<EQ::ItemInstance> inst(database.CreateItem(item_id, item->MaxCharges ? item->MaxCharges : 1));

	return inst && database.botdb.SaveVaultItem(bot->GetBotID(), inst.get(), vault_id);
}

// given: item id, vault id
void TellHowToEquip(Bot* bot, const std::vector<std::pair<uint32, uint32>>& given)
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

} // namespace BotContracts
