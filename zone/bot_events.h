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


#ifndef EQEMU_BOT_EVENTS_H
#define EQEMU_BOT_EVENTS_H

/*
 * Event contracts (^ring, ^shawl) -- how a bot earns the reward of a long quest
 * line that is open to every class.
 *
 * Tables: utils/sql/git/bots/optional/2026_12_24_bots_event_contracts.sql, and
 * 2026_12_24_bots_event_ring.sql for the ring.
 *
 * Built like the epic contracts (bot_epics.h): errands in the bot's free time,
 * one fight, a quest NPC, the reward bound to the bot. The differences:
 *
 *   - a bot can have one contract for each event, next to its epic.
 *   - nothing is called or spawned here, and the kill takes nothing from the
 *     loot. The mob belongs to the world, and so does what it drops.
 *   - no cooldown on the fight. One kill counts for one bot.
 *   - every bot finishes at the quest NPC, not only the first of its owner.
 *
 * The ring is won in the Ring War (quests: greatdivide/encounters/ring_war.lua),
 * and only by the bot that started it. ^ring summon leaves the bot and its owner
 * on Sentry Badain (contract_bot, contract_owner) and signals him. The script
 * does what the hand-in of the Declaration of War does, and keeps the bot on
 * ringtenmaster (war_bot) until the war is lost or the zone is reset. A war that
 * a player starts by hand has no war_bot, and counts for no contract.
 */

#include <map>
#include <string>
#include <vector>

#include "bot_contracts.h"
#include "../common/types.h"

class Bot;
class Client;
class NPC;

class BotEvents {
public:
	// `event` in the tables
	enum Event : uint8 {
		Ring  = 1, // the 10th Coldain ring
		Shawl = 2, // the Runed Coldain Prayer Shawl
	};

	// The command of the event, on the owner's own bot
	void Status(Client* c, Bot* bot, uint8 event);
	void Start(Client* c, Bot* bot, uint8 event);
	void Pay(Client* c, Bot* bot, uint8 event, bool confirmed); // skips the errands, never the fight
	void Summon(Client* c, Bot* bot, uint8 event);              // the ring: starts the war
	void Finish(Client* c, Bot* bot, uint8 event);
	void List(Client* c, uint8 event);

	// The tables are there. The command checks again, so that the SQL can be
	// run while the server is up.
	bool Available(bool check_again = false);

	// Hooks
	void OnSay(Client* c, Bot* bot, const std::string& text); // plain words instead of the command
	void OnBotSpawn(Bot* bot);
	void OnBotDeath(Bot* bot);    // before it leaves the hate lists
	void OnNPCDeath(NPC* npc);    // before its hate list is wiped
	void OnBotDeleted(uint32 bot_id);

	// What ^botdelete would destroy; empty = nothing.
	std::string DeletionWarning(Bot* bot);

	// The item is a reward a contract can give.
	bool IsContractItem(uint32 item_id);

private:
	enum State : uint8 {
		Errands = 0,
		Ready   = 1,
		Killed  = 2,
		Done    = 3,
	};

	struct Contract {
		uint32 bot_id         = 0;
		uint8  event          = 0;
		uint32 owner_id       = 0;
		uint8  state          = Errands;
		uint32 errand_seconds = 0;
		uint32 credited_at    = 0;
		uint8  steps_told     = 0;
		uint32 reminded_at    = 0;
		uint32 reminded_zone  = 0;
	};

	struct EventDef {
		uint32                   item_id = 0;   // what the contract gives
		std::vector<uint32>      same_items;    // it, and what is as good or better
		std::string              boss_name;
		std::string              boss_zone;
		std::string              boss_zone_name;
		float                    boss_x = 0, boss_y = 0;
		std::string              piece;
		uint32                   turnin_npc_id = 0;
		std::string              turnin_where;
		std::string              turnin_zone;
		std::string              npc_text;
		std::string              finish_text;
		std::vector<uint32>      boss_npc_ids;
		std::vector<std::string> steps;
	};

	bool            LoadDefinitions();
	const EventDef* DefFor(uint8 event) const;

	std::vector<Contract> LoadContracts(uint32 bot_id) const;
	bool LoadContract(uint32 bot_id, uint8 event, Contract& contract) const;
	void Advance(Bot* bot, Contract& contract, const EventDef& def, uint32 free_seconds);
	bool PlayerFinishedEvent(Client* c, uint8 event, const EventDef& def) const;
	bool RestoreMissing(Bot* bot, uint8 event, const EventDef& def, const std::vector<BotContracts::HeldItem>& held);

	bool ShaveHead(Client* c, Bot* bot, NPC* aldikar) const;
	void WarWithoutItsBot(uint32 bot_id, NPC* narandi) const;

	void TellBoss(Bot* bot, uint8 event, const EventDef& def) const;
	void TellWar(Bot* bot, const EventDef& def) const;
	void TellTurnIn(Bot* bot, const Contract& contract, const EventDef& def) const;
	void Remind(Bot* bot, const Contract& contract, const EventDef& def, bool called) const;

	bool                      m_checked   = false;
	bool                      m_available = false;
	std::map<uint8, EventDef> m_events;
};

extern BotEvents bot_events;

#endif // EQEMU_BOT_EVENTS_H
