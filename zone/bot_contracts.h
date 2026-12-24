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


#ifndef EQEMU_BOT_CONTRACTS_H
#define EQEMU_BOT_CONTRACTS_H

// What epic contracts (bot_epics.h) and event contracts (bot_events.h) share.
// Nothing here knows about a table of either.

#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../common/types.h"

class Bot;
class Client;
class Mob;
class NPC;

namespace BotContracts {

constexpr float  kSummonRange     = 300.0f; // of the spot a triggered fight starts at
constexpr uint32 kReminderSeconds = 3600;   // between two reminders of one contract
constexpr uint32 kZoningSeconds   = 120;    // away for less: it came along through a zone line

// One item of a contract on a bot.
struct HeldItem {
	uint32 item_id  = 0;
	int16  slot     = -1;    // worn there, or
	uint32 vault_id = 0;     // in the vault as this
	bool   gift     = false; // the owner's own, on loan to the bot
};

// Time
uint32      Now();
uint32      RuleSeconds(int value);
uint32      Remaining(uint32 since, uint32 duration);
std::string About(uint32 seconds);

// Text
std::string Spot(float x, float y);
std::string FarAndWhere(float dx, float dy);
std::string WayFrom(const Mob* from, const std::string& zone_short, float x, float y);
std::string Capital(std::string text);
std::string ItemName(uint32 item_id);
void        Tell(Bot* bot, const std::string& text); // to its owner

// Fights
bool             InFight(Client* c);
bool             InFightWith(NPC* npc, Bot* bot);
std::set<uint32> OwnersOnSideOf(Mob* top);

// Items
bool PlayerOwnsAny(Client* c, const std::vector<uint32>& item_ids);
bool HeldItems(Bot* bot, const std::vector<uint32>& item_ids, std::vector<HeldItem>& held);
bool GiveToVault(Bot* bot, uint32 item_id, uint32& vault_id);
void TellHowToEquip(Bot* bot, const std::vector<std::pair<uint32, uint32>>& given); // item id, vault id

} // namespace BotContracts

#endif // EQEMU_BOT_CONTRACTS_H
