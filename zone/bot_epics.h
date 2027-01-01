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


#ifndef EQEMU_BOT_EPICS_H
#define EQEMU_BOT_EPICS_H

/*
 * Epic contracts (^epic) -- how a bot earns the epic of its class.
 *
 * Tables: utils/sql/git/bots/optional/2026_12_23_bots_epic_contracts.sql.
 *
 *   1. errands: the bot does its quest in its free time. Nothing runs for it:
 *      the time since the bot was last saved in the world is added when it
 *      spawns.
 *   2. ready: it names one boss. A triggered one is started with ^epic summon.
 *   3. killed: the boss died, the bot had fought it (falling in that fight
 *      counts), and its owner's side made the kill.
 *   4. done: finished at the quest NPC, together with the owner. Once the owner
 *      has done a class, its other bots go alone (trip): ^epic finish sends them
 *      off, and it takes free time, counted like that of the errands.
 *
 * The epic only ever goes into the bot's vault, without the owner-gift tag, so
 * it cannot be handed to a player. Contracts live in the database alone; only
 * the definitions are cached, per zone process. Without the tables all of this
 * is off.
 */

#include <map>
#include <string>
#include <vector>

#include "bot_contracts.h"
#include "../common/types.h"

class Bot;
class Client;
class NPC;

class BotEpics {
public:
	// ^epic, on the owner's own bot
	void Status(Client* c, Bot* bot);
	void Start(Client* c, Bot* bot);
	void Pay(Client* c, Bot* bot, bool confirmed); // skips the errands, never the fight
	void Summon(Client* c, Bot* bot);
	void Finish(Client* c, Bot* bot);
	void Swap(Client* c, Bot* bot);
	void List(Client* c);
	void Use(Client* c, Bot* bot, const std::string& on_off); // needs no tables

	// The tables are there. The command checks again, so that the SQL can be
	// run while the server is up.
	bool Available(bool check_again = false);

	// Hooks
	void OnSay(Client* c, Bot* bot, const std::string& text); // plain words instead of ^epic
	void OnBotSpawn(Bot* bot);
	void OnBotDeath(Bot* bot);    // before it leaves the hate lists
	void OnNPCDeath(NPC* npc);    // before its hate list is wiped
	void OnBotDeleted(uint32 bot_id);

	// What ^botdelete would destroy; empty = nothing.
	std::string DeletionWarning(Bot* bot);

	// The item is part of a class epic a contract can give.
	bool IsContractEpic(uint32 item_id);

private:
	enum State : uint8 {
		Errands = 0,
		Ready   = 1,
		Killed  = 2,
		Done    = 3,
		Trip    = 4, // between Killed and Done; the numbers are in the database
	};

	struct Contract {
		uint32 bot_id         = 0;
		uint32 owner_id       = 0;
		uint8  class_id       = 0;
		uint8  state          = Errands;
		uint32 errand_seconds = 0; // free time collected; from zero again for the trip
		uint32 credited_at    = 0;
		uint8  steps_told     = 0;
		uint32 boss_npc_id    = 0;
		uint32 summoned_at    = 0;
		uint32 reminded_at    = 0;
		uint32 reminded_zone  = 0;
	};

	struct ClassDef {
		std::vector<uint32>      items;           // what the contract gives
		uint32                   alt_item = 0;    // the other form (^epic swap)
		std::vector<uint32>      player_items;
		uint32                   turnin_npc_id = 0;
		std::string              turnin_where;
		std::string              turnin_zone;
		uint32                   caller_npc_id = 0;
		float                    call_x = 0, call_y = 0, call_z = 0, call_heading = 0;
		std::string              npc_text;
		std::string              finish_text;
		std::vector<std::string> steps;
	};

	struct BossDef {
		uint32      npc_type_id = 0;
		std::string name;
		std::string zone;
		std::string zone_name;
		std::string piece;
		bool        triggered = false;
		float       x = 0, y = 0, z = 0, heading = 0;
	};

	using HeldItem = BotContracts::HeldItem;

	bool            LoadDefinitions();
	const ClassDef* DefFor(uint8 class_id) const;
	const BossDef*  BossFor(uint8 class_id, uint32 npc_type_id) const;
	uint32          PickBoss(uint32 owner_id, uint8 class_id) const;

	bool LoadContract(uint32 bot_id, Contract& contract) const;
	void Advance(Bot* bot, Contract& contract, uint32 free_seconds);
	void Depart(Bot* bot, const Contract& contract, const ClassDef& def, uint32 trip_seconds);
	bool Travel(Bot* bot, Contract& contract, const ClassDef& def, uint32 free_seconds); // true = it is back, and has told so
	bool Complete(Bot* bot, const Contract& contract, const ClassDef& def, NPC* npc);
	bool OwnerDidClass(uint32 owner_id, uint8 class_id) const;
	bool PlayerFinishedClass(Client* c, uint8 class_id, const ClassDef& def) const;
	uint32 BossCooldownLeft(uint32 owner_id, uint32 npc_type_id) const;

	bool HeldEpics(Bot* bot, const ClassDef& def, std::vector<HeldItem>& held) const;
	bool RestoreMissing(Bot* bot, const ClassDef& def, const std::vector<HeldItem>& held);

	void TellBoss(Bot* bot, const Contract& contract) const;
	void Remind(Bot* bot, const Contract& contract, const ClassDef& def, bool called) const;
	void TellTurnIn(Bot* bot, const Contract& contract, const ClassDef& def) const;
	NPC* SpawnFor(uint32 npc_type_id, float x, float y, float z, float heading, uint32 leave_seconds) const;

	bool                                   m_checked   = false;
	bool                                   m_available = false;
	std::map<uint8, ClassDef>              m_classes;
	std::map<uint8, std::vector<BossDef>>  m_bosses;    // by class, in order; 0 = pool
};

extern BotEpics bot_epics;

#endif // EQEMU_BOT_EPICS_H
