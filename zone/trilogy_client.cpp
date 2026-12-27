/*  EQEmulator: Everquest Server Emulator
    Copyright (C) 2001-2024 EQEmulator Development Team (https://github.com/EQEmu/Server)

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; version 2 of the License.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY except by those people which sell it, which
    are required to give you total support for your newly bought product;
    without even the implied warranty of MERCHANTABILITY or FITNESS FOR
    A PARTICULAR PURPOSE.  See the GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program; if not, write to the Free Software
    Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
*/

#include "../common/global_define.h"
#include "trilogy_client.h"
#include "trilogy_motion.h"
#include "trilogy_zone.h"
#include "../common/eq_constants.h"
#include "entity.h"
#include "doors.h"
#include "object.h"
#include "npc.h"
#include "corpse.h"
#include "water_map.h"
#include "mob_movement_manager.h"
#include "../common/eq_packet_structs.h"
#include "../common/patches/trilogy_structs.h"
#include "../common/patches/trilogy_weapon_models.h"
#include "../common/item_instance.h"
#include "../common/item_data.h"
#include "../common/strings.h"
#include "../common/crc32.h"
#include "../common/eqemu_logsys.h"
#include "../common/emu_versions.h"
#include "../common/races.h"
#include "../common/classes.h"
#include "../common/textures.h"
#include "string_ids.h"
#include "../common/zone_store.h"
#include "../common/spdat.h"
#include "bot.h"
#include "groups.h"

#ifndef _WINDOWS
#  include <arpa/inet.h>
#  include <netinet/in.h>
#else
#  include <winsock2.h>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <cstring>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

extern EntityList entity_list;

// ============================================================
// Weapon models — see the declarations in trilogy_client.h.
// ============================================================
uint8_t TrilogyWeaponGraphic(const Mob* mob, uint8_t material_slot, uint32_t material)
{
	// Fast path: what v29c can already show goes out exactly as before.
	if (material == 0 || Trilogy::WeaponModels::IsRenderable(material)) {
		return static_cast<uint8_t>(material);
	}

	Trilogy::WeaponModels::EnsureLoaded(content_db);

	// Use the item in that hand only when the number is its model.  A
	// texture-profile override (quest WearChange, illusion) or an ornament
	// supplies a different number, and must not borrow the item's row.
	uint32_t item_id   = 0;
	int      item_type = -1;
	if (mob) {
		const EQ::ItemData* item = database.GetItem(mob->GetEquippedItemFromTextureSlot(material_slot));
		if (item && Trilogy::WeaponModels::ParseIDFile(item->IDFile) == material) {
			item_id   = item->ID;
			item_type = item->ItemType;
		}
	}
	return Trilogy::WeaponModels::Resolve(material, item_id, item_type);
}

uint8_t TrilogyWeaponGraphic(const Mob* mob, uint8_t material_slot)
{
	if (!mob) return 0;
	return TrilogyWeaponGraphic(mob, material_slot, mob->GetEquipmentMaterial(material_slot));
}

std::string TrilogyItemIDFile(const char* idfile, uint32_t item_id, int item_type, uint32_t slots)
{
	Trilogy::WeaponModels::EnsureLoaded(content_db);
	return Trilogy::WeaponModels::ResolveIDFile(idfile, item_id, item_type, slots);
}

// ============================================================
// EncryptNewSpawnPacket — cipher for single OP_NewSpawn (0x4921).
// Same stream as EncryptTrilogyZoneSpawnPacket in trilogy_zone.cpp but
// without the initial dword-swap (which is ZoneSpawns-specific).
// 'size' must be a multiple of 4.
// ============================================================
static void EncryptNewSpawnPacket(uint8_t* buf, uint32_t size)
{
	int32_t* data  = reinterpret_cast<int32_t*>(buf);
	int32_t  crypt = 0;

	for (uint32_t i = 0; i < size / 4; ++i) {
		int32_t next_crypt = crypt + data[i] - 0x65e7;
		data[i] = ((data[i] << 9) | (static_cast<uint32_t>(data[i]) >> 23)) + 0x65e7;
		data[i] = (data[i] << 13) | (static_cast<uint32_t>(data[i]) >> 19);
		data[i] = data[i] - crypt;
		crypt   = next_crypt;
	}
}

// ============================================================
// TrilogyStream
// ============================================================

TrilogyStream::TrilogyStream(const std::string& addr, uint16 port)
{
	SetRemote(addr, port);
}

void TrilogyStream::SetRemote(const std::string& addr, uint16 port)
{
	m_addr = addr;
	m_port = port;
#ifdef _WINDOWS
	m_ip = inet_addr(addr.c_str());
#else
	struct in_addr ia{};
	m_ip = (inet_aton(addr.c_str(), &ia) != 0) ? ia.s_addr : 0;
#endif
}

void TrilogyStream::FastQueuePacket(EQApplicationPacket** p, bool ack_req)
{
	// FastQueuePacket takes ownership and deletes *p.
	safe_delete(*p);
}

uint16 TrilogyStream::GetRemotePort() const
{
	return htons(m_port); // Client stores ntohs(eqs->GetRemotePort()), so return htons.
}

std::string TrilogyStream::Describe() const
{
	return std::string("TrilogyStream(") + m_addr + ":" + std::to_string(m_port) + ")";
}

// ============================================================
// TrilogyClient constructor
// ============================================================

TrilogyClient::TrilogyClient(
	TrilogyZoneServer* tzs,
	uint64_t           session_key,
	uint16_t           player_spawn_id,
	uint32_t           char_id,
	uint32_t           acct_id,
	const char*        acct_name,
	const char*        char_name,
	uint16_t           race,
	uint8_t            class_,
	uint8_t            gender,
	uint8_t            level,
	float              x,
	float              y,
	float              z,
	float              heading,
	const std::string& ip_addr,
	uint16_t           port)
: Client(new TrilogyStream(ip_addr, port))
, m_tzs(tzs)
, m_session_key(session_key)
, m_player_spawn_id(player_spawn_id)
{
	// Set private Client fields that bypass the normal zone-entry handshake.
	const uint32 previous_lastlogin = InitTrilogyFields(char_id, acct_id, acct_name, char_name);

	// Start of the environmental-damage grace window — see HandleEnvDamage.  A
	// TrilogyClient is constructed fresh on every zone-in, so "now" is zone-in.
	m_zonein_ms = static_cast<uint64_t>(
	    std::chrono::duration_cast<std::chrono::milliseconds>(
	        std::chrono::steady_clock::now().time_since_epoch()).count());

	// Mob-level race/class/gender so GetRace()/GetClass()/GetGender() return correct values.
	ChangeRace(race);
	SetClass(class_);
	ChangeGender(gender);
	Mob::SetLevel(level); // bypass Client::SetLevel which fires quest events on an uninitialized client

	// Client::SetBase* mirrors values into m_pp so FillSpawnStruct reads them correctly.
	SetBaseRace(race);
	SetBaseClass(class_);
	SetBaseGender(gender);
	GetPP().level  = level;
	SetDeity(GetPP().deity); // use DB-loaded value; SetDeity sets both m_pp.deity and Mob::deity

	// Racial innates (Troll/Iksar regen, Slam, Infravision, ...) are seeded into
	// m_pp.InnateSkills[] by InitInnates(), whose only caller is
	// client_packet.cpp:1431 in Handle_Connect_OP_ZoneEntry.  The Client ctor
	// sets every slot to InnateDisabled (client.cpp:362), so without this a
	// Troll or Iksar regenerated HP at the non-racial rate (client_mods.cpp
	// CalcHPRegen doubles base on InnateRegen) and the racial skill minimums that
	// live inside InitInnates never ran.  It reads GetRace()/GetClass(), so it
	// must come after ChangeRace()/SetClass() above — not in InitTrilogyFields,
	// which runs before race is known.
	InitInnates();

	// Per-race size.  The Client ctor passes 0 and only Handle_Connect_OP_ZoneEntry
	// (client_packet.cpp:1452-1474) sets it, so a Trilogy PC stayed at size 0:
	// every spawn builder substituted 6.0, sending gnomes and ogres alike at
	// human size, and Shrink/Grow computed 0 * modifier and let ChangeSize
	// clamp the result to 3 — an ogre who cast Grow became gnome-sized.  The
	// table below is a server-side choice (the size travels in the spawn
	// packet; the server picks it) assigned at zone-in.  Same values as
	// EQEmu's table and as the client's own (0x4bc9ba).
	switch (race) {
		case Race::Gnome:                                             size = 3.0f; break;
		case Race::Halfling:                                          size = 3.5f; break;
		case Race::Dwarf:                                             size = 4.0f; break;
		case Race::WoodElf:  case Race::DarkElf:                      size = 5.0f; break;
		case Race::HalfElf:                                           size = 5.5f; break;
		case Race::Barbarian:                                         size = 7.0f; break;
		case Race::Troll:                                             size = 8.0f; break;
		case Race::Ogre:                                              size = 9.0f; break;
		default: /* Human, Erudite, High Elf, Iksar */                size = 6.0f; break;
	}

	// Set initial world position without broadcasting (entity not yet in entity_list).
	SetPosition(x, y, z);
	SetHeading(heading);

	// Seed the /rewind point at the spawn, so a zone cancel before the first
	// position update returns the player here rather than to (0,0,0).
	m_RewindLocation = glm::vec3(x, y, z);

	// Mirror position into m_pp so SaveCharacterData writes the correct location on
	// disconnect (m_pp.x/y/z default to 0 otherwise, placing the character at origin).
	GetPP().x       = x;
	GetPP().y       = y;
	GetPP().z       = z;
	GetPP().heading = heading;

	// Initialize HP/mana from DB-loaded m_pp values. The normal EQStream zone-entry path in
	// client_packet.cpp calls SetHP(m_pp.cur_hp) after CalcBonuses(), but Trilogy clients bypass
	// that path entirely. CalcBonuses() must come after Mob::SetLevel() so GetLevel()/GetSTA()
	// return correct values for CalcBaseHP().
	CalcBonuses();

	// Zone:EnableLoggedOffReplenishments — full HP and mana after a long enough
	// time offline, as Handle_Connect_OP_ZoneEntry does (client_packet.cpp
	// ~L1602).  It needs the lastlogin InitTrilogyFields just replaced, and max
	// HP/mana, which only exist after CalcBonuses.  A zone change counts too,
	// exactly as on the normal path: lastlogin is refreshed by every save.
	if (RuleB(Zone, EnableLoggedOffReplenishments) && previous_lastlogin > 0 &&
	    time(nullptr) - static_cast<time_t>(previous_lastlogin) >=
	        RuleI(Zone, MinOfflineTimeToReplenishments)) {
		GetPP().cur_hp = GetMaxHP();
		GetPP().mana   = GetMaxMana();
		LogInfo("[TrilogyClient] Logged-off replenish: char='{}' offline {}s",
		        char_name, static_cast<long long>(time(nullptr) - static_cast<time_t>(previous_lastlogin)));
	}

	if (GetPP().cur_hp <= 0)
		GetPP().cur_hp = GetMaxHP();
	SetHP(GetPP().cur_hp);
	Mob::SetMana(GetPP().mana);

	LogInfo("[TrilogyClient] Created: char='{}' id={} race={} class={} level={} pos=({:.1f},{:.1f},{:.1f})",
	        char_name, char_id, race, static_cast<int>(class_), static_cast<int>(level), x, y, z);
}

// ============================================================
// CheckLoreConflict — DB-authoritative override (see header comment)
//
// Trilogy direct-DB ops (buy/sell/bank/HandleMoveItem) bypass m_inv, so the
// base Client::CheckLoreConflict (which queries m_inv) is unreliable for
// Trilogy clients after the zone-in load.  We query the `inventory` table
// directly using the same rules as EQ::ItemData::CheckLoreConflict:
//   • LoreFlag must be set and LoreGroup != 0 on the candidate.
//   • LoreGroup == -1 → conflict if an item with the same `itemid` already exists.
//   • LoreGroup  >  0 → conflict if any owned item has that same loregroup.
// Shared-bank slots (DB 2500-2999) are excluded to mirror the base behaviour;
// Trilogy never uses shared bank but staying consistent keeps the rule simple.
// ============================================================

bool TrilogyClient::CheckLoreConflict(const EQ::ItemData* item)
{
	if (!item)             return false;
	if (!item->LoreFlag)   return false;
	if (item->LoreGroup == 0) return false;

	std::string q;
	if (item->LoreGroup == -1) {
		// Standard "Lore Item" — any owned copy of the same item id collides.
		q = fmt::format(
		    "SELECT 1 FROM `inventory` "
		    "WHERE `charid`={} AND `itemid`={} "
		    "AND (`slotid` < 2500 OR `slotid` >= 3000) LIMIT 1",
		    CharacterID(), item->ID);
	} else {
		// Lore group — any owned item sharing that group collides.
		q = fmt::format(
		    "SELECT 1 FROM `inventory` i JOIN `items` it ON i.`itemid` = it.`id` "
		    "WHERE i.`charid`={} AND it.`loregroup`={} "
		    "AND (i.`slotid` < 2500 OR i.`slotid` >= 3000) LIMIT 1",
		    CharacterID(), item->LoreGroup);
	}

	auto r = database.QueryDatabase(q);
	return r.Success() && r.RowCount() > 0;
}

// ============================================================
// PickSummonTargetSlot — pick a visible destination for #summonitem so
// items never land in the invisible cursor queue (DB 8000-8010) that v29c
// can't render.  See trilogy_client.h for the return-value contract.
//
// Kept parallel to FindFreeTrilogyInvSlot in trilogy_zone.cpp (shop-buy
// path) — same layout knowledge (general = DB 23-30, bag content base =
// 251 + (general-23) * 10), so if that helper changes, mirror it here.
// ============================================================
int TrilogyClient::PickSummonTargetSlot() const
{
	bool cursor_busy   = false;
	bool occ_gen[31]   = {}; // DB 23..30 occupied
	int  bagslots[31]  = {}; // container capacity at general DB 23..30 (0 = not a container)
	bool occ_cont[331] = {}; // bag-content DB 251..330 occupied

	auto r = database.QueryDatabase(fmt::format(
	    "SELECT i.`slotid`, it.`itemclass`, it.`bagslots` FROM `inventory` i "
	    "LEFT JOIN `items` it ON i.`itemid` = it.`id` "
	    "WHERE i.`charid`={} AND (i.`slotid`=33 OR i.`slotid` BETWEEN 23 AND 30 "
	    "OR i.`slotid` BETWEEN 251 AND 330)",
	    CharacterID()));
	if (r.Success())
		for (auto row = r.begin(); row != r.end(); ++row) {
			const int sl        = Strings::ToInt(row[0]);
			const int itemclass = row[1] ? Strings::ToInt(row[1]) : 0;
			const int bs        = row[2] ? Strings::ToInt(row[2]) : 0;
			if (sl == EQ::invslot::slotCursor) {
				cursor_busy = true;
			} else if (sl >= 23 && sl <= 30) {
				occ_gen[sl] = true;
				if (itemclass == 1 && bs > 0) bagslots[sl] = bs;
			} else if (sl >= 251 && sl <= 330) {
				occ_cont[sl] = true;
			}
		}

	if (!cursor_busy) return EQ::invslot::slotCursor;

	for (int sl = 23; sl <= 30; ++sl)
		if (!occ_gen[sl]) return sl;

	for (int G = 23; G <= 30; ++G) {
		if (bagslots[G] <= 0) continue;
		const int base = 251 + (G - 23) * 10;
		const int n    = bagslots[G] > 10 ? 10 : bagslots[G];
		for (int j = 0; j < n; ++j)
			if (base + j <= 330 && !occ_cont[base + j]) return base + j;
	}

	return -1;
}

// ============================================================
// PurgeStaleCursorRowsForItem — see trilogy_client.h for the contract.
//
// A cursor row the client isn't showing is invisible to the player, but
// CheckLoreConflict sees it and blocks every future summon of that id.  A GM
// using `#si <same_id>` is asking for a fresh copy, so those rows go first.
// The row of the item the client IS holding stays: it is a real item.
// ============================================================
int TrilogyClient::PurgeStaleCursorRowsForItem(uint32 item_id)
{
	if (item_id == 0) return 0;

	auto r = database.QueryDatabase(fmt::format(
	    "DELETE FROM `inventory` WHERE `charid`={} AND `itemid`={} "
	    "AND (`slotid`=33 OR (`slotid` BETWEEN 8000 AND 8999)) AND `slotid`<>{}",
	    CharacterID(), item_id, std::max(0, m_tzs->HeldCursorDbSlot(this))));
	const int deleted = r.Success() ? static_cast<int>(r.RowsAffected()) : 0;
	m_cursor_queue.Forget(item_id); // or it would still arrive, with no row behind it

	if (deleted > 0) RebuildCursorFromDB();

	if (deleted > 0) {
		LogInfo("[TrilogyClient] PurgeStaleCursorRowsForItem char={} item={} "
		        "deleted {} orphan cursor row(s)",
		        CharacterID(), item_id, deleted);
	}
	return deleted;
}

// ============================================================
// CanMeditate — pre-Luclin meditation gate (override)
//
// In the Trilogy era, "meditating" is literally having the spell book open:
// the book fills the screen, the character sits, and mana returns.  The skill
// description the client shows at level 35 is the other half of the rule —
// from 35 on, a class that can meditate does so seated, book or no book.
//
// v29c reports the book state with OP_Medding 0x5821, a 4-byte packet whose
// first byte is 1 when the book opens and 0 when it closes (confirmed on the
// wire: strictly alternating 01/00 pairs around every book toggle).  Client:
// 0x425d5a sends 0x2158 (4 bytes) each time its meditate flag (player+0xfe4)
// changes; the spell-book routine 0x457617 (run each frame from the UI draw
// 0x43b010) sets it when Meditate (skill 0x1f) is known, 0x4c5e50 clears it.
// TrilogyZoneServer feeds it into Client::medding, which IsMedding() reads.
//
// This is a deliberate server-side choice: the regen tick could force
//   if (GetLevel() > 0) medding = true;
// before testing `medding` — i.e. turn the flag on for every seated player
// so the open-book requirement never applies.  We don't; the packet's value
// is what counts.
//
// Falling through to the base class keeps the mount case and the
// HasSkill(Meditate) requirement, so pure melee and the hybrids (who never
// trained Meditate in this era) still get only the plain seated tick.
// ============================================================

bool TrilogyClient::CanMeditate()
{
	if (!Client::CanMeditate()) return false;
	if (GetLevel() >= kMeditateNoBookLevel) return true;
	return IsMedding();
}

// ============================================================
// CalcHPRegen — 2001 era regen (override, Character:TrilogyEraRegen)
//
// v29c runs its own HP tick every 6000 ms (0x426ee4) and only takes the
// server's number when an HP update arrives, so anything the stock formula
// adds that the client does not (base_data's 8/tick at 60 where v29c has 4,
// the post-2004 ramp to 15x after nine minutes seated, the out-of-combat
// fast regen) shows up as the bar jumping.  Mob::CalcEraHPRegen is the
// client's formula; this supplies its inputs.
//
// "Seated for more than 60 s": v29c stamps actor+0x70 with its clock every
// time its stand state turns to 0x6e (0x4b47b5) and sends that same
// transition as SpawnAppearance 0xf520, which Handle_OP_SpawnAppearance
// turns into tmSitting = now.  Both clocks therefore start on the same sit;
// standing stops the bonus on both sides because `sitting` gates it.
// ============================================================

int64 TrilogyClient::CalcHPRegen(bool bCombat)
{
	if (!RuleB(Character, TrilogyEraRegen)) {
		return Client::CalcHPRegen(bCombat);
	}

	const bool   sitting = IsSitting();
	const uint32 sat_ms  = sitting ? Timer::GetCurrentTime() - tmSitting : 0;
	return CalcEraHPRegen(sitting, sat_ms, IsEraFed());
}

// ============================================================
// CalcManaRegen — 2001 era regen / classic 1999 EQ formula (override)
//
// With Character:TrilogyEraRegen on, the client's own mana tick
// (Mob::CalcEraManaRegen, 0x42721f-0x427332 plus the buff tick's SE15 at
// 0x425366).  At level 60 with Meditate 235, seated with the book open, that
// is 4 + 235/15 = 19 a tick where the formula below gave about 70 — the bar
// crept up 19 at a time and jumped on every server update.  It also
// finally counts Clarity-style SE15 buffs, which the formula below ignored.
// With the rule off, the classic formula:
//
// The classic server-side formula (a server choice; the client's own tick is
// the rule-on path above):
//   if (sitting && level > 0) medding = true;       // always true for live players
//   if (medding):
//     if (cur + skill/10 + level*3/4 + 4 < max/2):  // below half mana
//       regen = skill/10 + (level - level/4) + 4
//     else:                                         // approaching cap
//       regen = level + 6
//   else if (sitting):
//     regen = 4
//   else:
//     regen = 2
//
// The one place we diverge from that listing is which players reach the
// meditation branch: the listing forces `medding` true for everyone seated, so
// its `else regen = 4` arm is dead code and a level-1 caster meditates without
// ever opening the book.  CanMeditate() restores the real rule (open book below
// 35, seated is enough from 35 on) and the +4 seated tick becomes live again —
// it is what a hybrid, or a caster sitting with the book closed, gets.
//
// Bards historically did not med. Mediate skillups are handled by the base
// DoManaRegen() (which calls CheckIncreaseSkill before SetMana, on the same
// CanMeditate() gate) so we don't duplicate that here — we just return the
// per-tick delta.
//
// AreaManaRegen and item/spell mana-regen bonuses are intentionally left out:
// the user wants the classic feel, and those modifiers didn't exist in 1999.
// We do honor IsStarved() (no regen while starved) since that's a basic gate.
// ============================================================

int64 TrilogyClient::CalcManaRegen(bool bCombat)
{
	if (RuleB(Character, TrilogyEraRegen)) {
		// The client reads Meditate through 0x4246a9 → 0x41a3e9: the raw PP
		// skill byte (char+0x9c8), but at least 1 once the class may have the
		// skill at this level (skill table +0x68 / +0x28) — so a level-35+
		// caster who never raised Meditate still gets the meditating tick.
		uint16 meditate = static_cast<uint16>(GetRawSkill(EQ::skills::SkillMeditate));
		if (meditate == 0 && MaxSkill(EQ::skills::SkillMeditate) > 0) {
			meditate = 1;
		}
		return CalcEraManaRegen(IsSitting(), IsMedding(), meditate, IsEraFed());
	}

	if (IsStarved()) return 0;
	if (GetClass() == Class::Bard) return 0;

	const int level = static_cast<int>(GetLevel());

	if (!IsSitting()) {
		return 2;
	}

	// Seated, but not meditating — no Meditate skill, or below 35 with the
	// spell book closed.  The classic formula's own else-arm for this case.
	if (!CanMeditate()) {
		return 4;
	}

	const int skill = static_cast<int>(GetSkill(EQ::skills::SkillMeditate));
	const int high_regen = (skill / 10) + (level - (level / 4)) + 4;
	const int low_regen  = level + 6;

	// Classic: if applying the full regen would still keep us under 50% mana,
	// use the full formula; otherwise fall back to (level + 6).
	if ((static_cast<int>(GetMana()) + high_regen) < (static_cast<int>(GetMaxMana()) / 2)) {
		return high_regen;
	}
	return low_regen;
}

// ============================================================
// GetEXPForLevel — v29c race×class formula
//
// The v29c eqgame.exe computes the XP-bar fill internally with this same
// hardcoded table (0x4807fc: (level-1)^3 × 0x480391's modifier × level band;
// class words at 0x55c2be, race factors at 0x53559c-0x5355a4/0x535194, bands
// at 0x5355b0-0x535610; the bar is drawn by the UI routine 0x43b010); the
// server-side level threshold has to match or the bar visually fills before
// the server-side ding fires.  Applied unconditionally so users don't need to
// flip Character:UseOld{Class,Race}ExpPenalties (those EQEmu rules approximate
// the same numbers but slightly diverge for Rogues).
//
// Formula for level <31: (level-1)^3 × class_modifier × race_modifier
// Levels 31+ multiply by an additional level-band modifier (1.1..3.1).
// ============================================================
uint32 TrilogyClient::GetEXPForLevel(uint16 check_level)
{
	if (check_level < 2) return 0;

	// hum     bar     eru     elf     hie     def     hef     dwa     tro     ogr     hal    gno     iks     vah
	static constexpr float race_mods[14] = {
		100.0f, 105.0f, 100.0f, 100.0f, 100.0f, 100.0f, 100.0f, 100.0f, 120.0f, 115.0f, 95.0f, 100.0f, 120.0f, 120.0f
	};
	// war   cle    pal    ran    shd    dru    mnk    brd    rog    shm    nec    wiz    mag    enc
	static constexpr float class_mods[14] = {
		9.0f, 10.0f, 14.0f, 14.0f, 14.0f, 10.0f, 12.0f, 14.0f, 9.05f, 10.0f, 11.0f, 11.0f, 11.0f, 11.0f
	};

	uint8 base_race = GetBaseRace();
	int   race_idx;
	switch (base_race) {
		case IKSAR:   race_idx = 13 - 1; break; // index 12 (×1.2, as 0x480391 gives race 128)
		case VAHSHIR: race_idx = 14 - 1; break; // index 13
		default:      race_idx = static_cast<int>(base_race) - 1; break;
	}

	uint8 cls = GetClass();
	int   class_idx = static_cast<int>(cls) - 1;

	if (race_idx < 0 || race_idx >= 14 || class_idx < 0 || class_idx >= 14) {
		// Invalid race/class for the v29c table (e.g. Beastlord/Berserker).
		// Fall back to the EQEmu base formula so SetEXP doesn't get 0xFFFFFFFF
		// and abort the entire AddEXP path.
		return Client::GetEXPForLevel(check_level);
	}

	const uint32 lvm1 = static_cast<uint32>(check_level - 1);
	const float  cube = static_cast<float>(lvm1 * lvm1 * lvm1);
	const uint32 calc = static_cast<uint32>(cube * class_mods[class_idx] * race_mods[race_idx]);

	if (check_level < 31) return calc;

	float band =
		(check_level < 36) ? 1.1f :
		(check_level < 41) ? 1.2f :
		(check_level < 46) ? 1.3f :
		(check_level < 52) ? 1.4f :
		(check_level < 53) ? 1.5f :
		(check_level < 54) ? 1.6f :
		(check_level < 55) ? 1.7f :
		(check_level < 56) ? 1.9f :
		(check_level < 57) ? 2.1f :
		(check_level < 58) ? 2.3f :
		(check_level < 59) ? 2.5f :
		(check_level < 60) ? 2.7f :
		(check_level < 61) ? 3.0f :
		                     3.1f;

	return static_cast<uint32>(calc * band);
}

// ============================================================
// QueuePacket / FastQueuePacket — intercept all outgoing packets
// ============================================================

void TrilogyClient::QueuePacket(const EQApplicationPacket* app,
                                bool               ack_req,
                                CLIENT_CONN_STATUS filter_status,
                                eqFilterType       filter)
{
	if (!app) return;
	TranslateAndSend(app);
}

void TrilogyClient::FastQueuePacket(EQApplicationPacket** app,
                                    bool               ack_req,
                                    CLIENT_CONN_STATUS filter_status)
{
	if (!app || !*app) return;
	TranslateAndSend(*app);
	safe_delete(*app);
}

static const char* TrilogySystemStringTemplate(uint32_t string_id);

// Another caster's fizzle or missed note: never shown to a v29c player, see
// HandleOutgoingFormattedMessage.
static bool IsTrilogyFizzleOtherString(uint32_t string_id)
{
	return string_id == SPELL_FIZZLE_OTHER || string_id == MISSED_NOTE_OTHER;
}

// ============================================================
// Trilogy ZoneChange_Struct tail (zc_unknown1[20], struct offsets 48..67)
//
// The 68-byte 0xa320 is a REQUEST/REPLY pair, not a one-way notification.  The
// client's sender is eqgame.exe 0x4dbf94: it copies its own character name to
// +0 and the destination zone short name to +32, ships the 68 bytes, and then
// SPINS for 180 seconds (deadline = GetTickCount() + 0x2bf20 at 0x4dc03a)
// waiting for a 0xa320 to come back.  When one does it reads exactly one byte —
// `mov bl, BYTE PTR [eax+0x42]` at 0x4dc065, i.e. struct offset 0x40 = 64 —
// and returns it as the verdict:
//
//   byte 64 != 0  → caller 0x4dc1b5 prints "LOADING, PLEASE WAIT..." and loads
//                   the zone.
//   byte 64 == 0  → the failure arm: "That zone is currently down, moving you
//                   to safe point within your current zone." (or the home-zone
//                   fallback, which drops to character select).
//   no reply      → 180 s frozen client, then state 0xcb and a silent bail.
//
// So zc_unknown1[16] is the success flag (eqgame.exe 0x4dc065).  The legacy
// 76-byte EQEmu struct puts `success` at offset 72 — wrong for v29c; the byte
// that lands on 64 under that layout is the low byte of zoneID, non-zero for
// most zone ids, which is why code using it appears to work.  The remaining 19 bytes are not read
// by any client path; they are reproduced verbatim from a live capture.
static const uint8_t kTrilogyZoneChangeTail[20] = {
	0x10, 0x00, 0x00, 0x00, 0x04, 0xb5, 0x01, 0x02, 0x43, 0x58,
	0x4f, 0x00, 0xb0, 0xa5, 0xc7, 0x0d, 0x01, 0x00, 0x00, 0x00
};
static constexpr int kTrilogyZoneChangeSuccessIdx = 16; // struct offset 64

// ============================================================
// Combat-event token bucket (see m_pending_combat_q in trilogy_client.h)
//
// Rate: 450 tokens/sec sustained, 800 burst (kCombatBucketRefill /
// kCombatBucketCapacity; was 60/120, then 160/240).  Applies to OP_SpecialMesg
// (0x8021), OP_Attack (0x9F20), and OP_Action (0x5820).  Sized at about three
// times the busiest second measured in a raid (145/s, Temple of Veeshan
// 2026-12-22), so no swing waits long enough to go stale.
//
// Callers use QueueTextPacket(opcode, data, size) for any combat opcode.
// Fast path: queue empty AND token available → send immediately (no latency).
// Slow path: enqueue; DrainPendingText() flushes as tokens refill.
//
// Two overload defenses (both added 2026-08-07 after the 70-bot raid case):
//   1. (Removed 2026-12-22: per-source dedup, a bot's newer swing replacing
//      its older queued one. It dropped animations; the budget now covers
//      every swing.)
//   2. Stale-drop at drain — packets older than kMaxCombatQueueAgeMs are
//      discarded and counted (stale= on the BW line); a backstop now.  Under raid overload, wire traffic carries the
//      newest events instead of a 25-second stale backlog.  Directly fixes
//      the "combat text keeps arriving after the target is dead" symptom.
//
// Subsumes the earlier OP_SpecialMesg-only burst protection (the `^spells`
// case: 9 chat lines in <50 ms): a 120-token bucket absorbs that without
// queueing, so the user sees the list instantly.
// ============================================================

bool TrilogyClient::TryAcquireCombatToken()
{
	const uint64_t now_ms = static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count());

	if (m_combat_tokens_last_ms != 0) {
		double elapsed_s = static_cast<double>(now_ms - m_combat_tokens_last_ms) / 1000.0;
		m_combat_tokens = std::min(
			static_cast<double>(kCombatBucketCapacity),
			m_combat_tokens + elapsed_s * kCombatBucketRefill);
	}
	m_combat_tokens_last_ms = now_ms;

	if (m_combat_tokens >= 1.0) {
		m_combat_tokens -= 1.0;
		return true;
	}
	return false;
}

void TrilogyClient::EnqueueCombatPacket(uint16_t opcode, const uint8_t* data, uint32_t size)
{
	const uint64_t now_ms = static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count());

	// Classify: extract source_id and decide if this packet is eligible for
	// per-source dedup.  Under raid overload, one bot may fire OP_Attack
	// faster than the bucket drains — replacing the older queued entry
	// with the newest one keeps the animation stream current instead of
	// playing stale swings after the fight has ended.
	//
	// Wire structs:
	//   Attack_Struct (0x9F20): int32 spawn_id @ 0, int8 type @ 4       — 12 B
	//   Action_Struct (0x5820): int32 target @ 0, int32 source @ 4,
	//                           int8 type @ 8, int16 spell @ 10,
	//                           int32 damage @ 12                        — 28 B
	uint32_t source_id  = 0;
	bool     supersedes = false;
	if (opcode == 0x9f20 && size >= 4) {
		source_id  = *reinterpret_cast<const uint32_t*>(data);
		supersedes = true;
	}
	else if (opcode == 0x5820 && size >= 16) {
		source_id             = *reinterpret_cast<const uint32_t*>(data + 4);
		const int32_t damage  = *reinterpret_cast<const int32_t*>(data + 12);
		// Damage packets are unique (miss/hit values, spell landings) —
		// never dedup.  Zero-damage OP_Action is a pure animation trigger
		// (spell hit anim, cast complete effect) and IS superseded.
		supersedes = (damage == 0);
	}
	// OP_SpecialMesg (0x8021) chat: each line may carry different text —
	// never dedup.

	const bool reliable = CombatPacketReliable(opcode, data, size);

	// 2026-12-22: a bot's newer swing no longer replaces its older queued one
	// (15 swings lost that way in a Temple of Veeshan raid): every swing is an
	// animation of its own, and the budget (kCombatBucketRefill) is sized to
	// send them all. superseded= on the BW line stays 0.

	if (m_pending_combat_q.size() >= kMaxPendingCombat) {
		// Soft cap: drop oldest.  Hitting this means we're far over rate
		// budget for many seconds; losing leading chatter is the least-bad
		// option to keep latency bounded.
		m_pending_combat_q.pop_front();
		++m_combat_capped;
	}
	PendingCombatPacket p;
	p.opcode      = opcode;
	p.payload.assign(data, data + size);
	p.enqueued_ms = now_ms;
	p.source_id   = source_id;
	p.supersedes  = supersedes;
	p.reliable    = reliable;
	m_pending_combat_q.push_back(std::move(p));
}

bool TrilogyClient::IsBystanderEvent(uint32_t source_id, uint32_t target_id) const
{
	// Wire payloads carry this client as m_player_spawn_id (TranslateId); an
	// untranslated EQEmu id would be GetID().
	auto mine = [this](uint32_t id) {
		return id != 0 && (id == m_player_spawn_id || id == static_cast<uint32_t>(GetID()));
	};

	return !mine(source_id) && !mine(target_id);
}

bool TrilogyClient::CombatPacketReliable(uint16_t opcode, const uint8_t* data, uint32_t size) const
{
	if (!RuleB(Zone, TrilogyBystanderCombatUnreliable)) {
		return true;
	}

	// Same layouts as EnqueueCombatPacket. An OP_Attack names only its
	// attacker: a swing AT us is an animation, its damage comes as OP_Action.
	if (opcode == 0x9f20 && size >= 4) {
		return !IsBystanderEvent(*reinterpret_cast<const uint32_t*>(data), 0);
	}
	if (opcode == 0x5820 && size >= 8) {
		return !IsBystanderEvent(
			*reinterpret_cast<const uint32_t*>(data + 4), // source
			*reinterpret_cast<const uint32_t*>(data)      // target
		);
	}

	return true; // OP_SpecialMesg text and anything else
}

std::string TrilogyClient::TakeCombatStats()
{
	const auto s = fmt::format(
		" combat rel={} unrel={} superseded={} stale={} capped={} cast rel={} unrel={} swings={} waited<={}ms left_out={}",
		m_combat_sent_reliable,
		m_combat_sent_unreliable,
		m_combat_superseded,
		m_combat_stale,
		m_combat_capped,
		m_cast_sent_reliable,
		m_cast_sent_unreliable,
		m_swings.sent,
		m_swings.longest_wait,
		m_swings.dropped
	);

	m_swings.sent         = 0;
	m_swings.longest_wait = 0;
	m_swings.dropped      = 0;

	m_combat_sent_reliable   = 0;
	m_combat_sent_unreliable = 0;
	m_combat_superseded      = 0;
	m_combat_stale           = 0;
	m_combat_capped          = 0;
	m_cast_sent_reliable     = 0;
	m_cast_sent_unreliable   = 0;

	return s;
}

void TrilogyClient::QueueTextPacket(uint16_t opcode, const uint8_t* data, uint32_t size)
{
	// Fast path: nothing queued AND token available → send immediately so
	// short bursts (combat hit, brief chat) don't get artificial latency.
	if (m_pending_combat_q.empty() && TryAcquireCombatToken()) {
		const bool reliable = CombatPacketReliable(opcode, data, size);
		m_tzs->SendToSession(m_session_key, opcode, data, size, reliable);
		++(reliable ? m_combat_sent_reliable : m_combat_sent_unreliable);
		return;
	}
	// Else queue — DrainPendingText() will send it as soon as a token is
	// available, preserving FIFO order across the chat / animation stream.
	EnqueueCombatPacket(opcode, data, size);
}

static uint64_t SwingClock()
{
	return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count());
}

uint32_t TrilogyClient::AnimLength(uint16_t spawn_id, int anim)
{
	Mob* m = entity_list.GetMob(spawn_id);
	return m ? Trilogy::Swings::Length(m->GetRace(), m->GetGender(), anim) : 0;
}

void TrilogyClient::SendSwing(uint32_t spawn_id, int anim)
{
	constexpr float speed = 1.0f; // as the client plays its own (0x4a3c49)

	Trilogy::structs::Attack_Struct out{};
	out.spawn_id = static_cast<int32_t>(spawn_id);
	out.type     = static_cast<int8_t>(anim);
	memcpy(&out.a_unknown2[3], &speed, sizeof(speed)); // float at +8

	// Routed through combat-event token bucket — see QueueTextPacket comment.
	QueueTextPacket(0x9f20, reinterpret_cast<const uint8_t*>(&out),
	                static_cast<uint32_t>(sizeof(out)));
}

void TrilogyClient::SendDueSwings()
{
	m_swings.Due(SwingClock());
}

void TrilogyClient::DrainPendingText()
{
	if (m_pending_combat_q.empty()) return;

	const uint64_t now_ms = static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count());

	// Stale-drop pass: any packet older than kMaxCombatQueueAgeMs is
	// discarded without spending a token or hitting the wire.  This is the
	// primary defense against the "combat text keeps arriving after the
	// target is dead" symptom on Trilogy raid clients — under sustained
	// overload we prefer losing old events to burning wire bandwidth on
	// them.  Entries are FIFO, so we can pop from the front until we hit
	// a fresh one.
	while (!m_pending_combat_q.empty() &&
	       now_ms - m_pending_combat_q.front().enqueued_ms > kMaxCombatQueueAgeMs) {
		m_pending_combat_q.pop_front();
		++m_combat_stale;
	}

	// Refill + spend tokens against remaining queued combat events.
	// Sending multiple per Tick is fine — the bucket is capped at burst 120.
	while (!m_pending_combat_q.empty() && TryAcquireCombatToken()) {
		auto& p = m_pending_combat_q.front();
		m_tzs->SendToSession(m_session_key, p.opcode,
		                     p.payload.data(),
		                     static_cast<uint32_t>(p.payload.size()),
		                     p.reliable);
		++(p.reliable ? m_combat_sent_reliable : m_combat_sent_unreliable);
		m_pending_combat_q.pop_front();
	}
}

bool TrilogyClient::IsCombatEventCloseToObserver(uint16_t source_id, uint16_t target_id) const
{
	const float my_x = GetX();
	const float my_y = GetY();

	auto within = [&](uint16_t id) -> bool {
		if (id == 0) return false;
		Mob* m = entity_list.GetMob(id);
		if (!m) return false;
		float dx = m->GetX() - my_x;
		float dy = m->GetY() - my_y;
		return (dx * dx + dy * dy) <= kCombatVisibilityRadiusSq;
	};
	return within(source_id) || within(target_id);
}

// What the client plays on the caster for a bolt (0x4a3c49, type 9).
static constexpr int kBoltGesture = 44;

// The spell whose bolt the client should draw for this one: the same, or the
// nearest it has when its spdat.eff lacks the spell.  0 = not a bolt.
static uint16 ClientBoltSpell(uint16 spell_id)
{
	if (!IsValidSpell(spell_id)) return 0;
	if (!Trilogy::structs::ClientLacksSpell(spell_id)) return spell_id;
	switch (spells[spell_id].resist_type) {
		case RESIST_FIRE: return 70; // Lava Bolt
		case RESIST_COLD: return 54; // Frost Bolt
		default:          return 38; // Lightning Bolt
	}
}

// ============================================================
// TranslateAndSend — dispatch by EQEmu internal opcode
// ============================================================

void TrilogyClient::TranslateAndSend(const EQApplicationPacket* app)
{
	if (!app) return;

	switch (app->GetOpcode()) {
	case OP_NewSpawn:
		HandleNewSpawn(app);
		break;
	case OP_DeleteSpawn:
		HandleDeleteSpawn(app);
		break;
	case OP_ClientUpdate:
		HandleClientUpdate(app);
		break;
	case OP_TimeOfDay:
		// Internal TimeOfDay_Struct has uint32 year; Trilogy wire wants int16 year.
		// Re-pack into the 6-byte Trilogy struct before forwarding.
		if (app->size >= sizeof(::TimeOfDay_Struct)) {
			const auto* tod_in = reinterpret_cast<const ::TimeOfDay_Struct*>(app->pBuffer);
			Trilogy::structs::TimeOfDay_Struct tod_out{};
			tod_out.hour   = static_cast<int8_t>(tod_in->hour);
			tod_out.minute = static_cast<int8_t>(tod_in->minute);
			tod_out.day    = static_cast<int8_t>(tod_in->day);
			tod_out.month  = static_cast<int8_t>(tod_in->month);
			tod_out.year   = static_cast<int16_t>(tod_in->year);
			m_tzs->SendToSession(m_session_key, 0xf220,
			                     reinterpret_cast<const uint8_t*>(&tod_out),
			                     static_cast<uint32_t>(sizeof(tod_out)));
		}
		break;
	case OP_Weather:
		// {type, intensity}.  Zone::weatherSend and quests send snow as type 1,
		// #weather as type 2; the client only knows 1 (0x40c30a).
		if (app->size == 8) {
			const uint8_t level = app->pBuffer[4];
			m_weather_want  = level == 0 ? 0 : (app->pBuffer[0] == 0 ? 1 : 2);
			m_weather_level = level;
			SyncWeather();
		}
		break;
	case OP_PetitionUpdate:
		// GM petition queue, one row per packet.  The modern struct is wider
		// than the 116-byte v29c row (64-byte name fields, an 8-byte time_t on
		// a 64-bit build), so it cannot be forwarded as-is — re-pack.
		//
		// The client memcpy's the whole 116 bytes into its queue slot
		// (eqgame.exe 0x491c78), matches slots on petnumber, and drops a row
		// whose status reads 0xFFFFFFFF, which is how EntityList::Send
		// PetitionToAdmins and Handle_OP_PetitionDelete both clear entries.
		// accountid is queue column 1 and charname is column 2.
		HandleOutgoingPetitionUpdate(app);
		break;
	case OP_PetitionCheckout:
		// The answer to a GM checking a petition out — the full detail the
		// petition window renders.  See Trilogy::structs::Petition_Struct for
		// where every offset came from; the two that matter most are zone,
		// which is a short name here and a zone id in the modern struct, and
		// senttime, which sits at 160 and not at 148 (eqgame.exe 0x436946).
		HandleOutgoingPetitionCheckout(app);
		break;
	case OP_ChannelMessage:
		HandleOutgoingChannelMessage(app);
		break;
	case OP_SpecialMesg:
		HandleOutgoingSpecialMesg(app);
		break;
	case OP_FormattedMessage:
		HandleOutgoingFormattedMessage(app);
		break;
	case OP_SimpleMessage:
		HandleOutgoingSimpleMessage(app);
		break;
	case OP_WhoAllResponse:
		HandleOutgoingWhoAllResponse(app);
		break;
	case OP_Sound: {
		// quest::ding()/e.other:Ding() → Client::SendSound(), and Client::QuestReward()
		// also emits OP_Sound.  Map to the classic quest "fanfare" trumpet:
		// OP_QuestCompletedMoney (0x8020) with a zeroed 36-byte struct (no money here —
		// any coin reward is reflected by the money reconciliation in
		// TrilogyZoneServer::Tick).  Client: 0x496743 jt[24] plays sound 0x8d
		// (0x4e34fa) and prints a "You receive" line only per non-zero coin.
		uint8_t fanfare[36] = {};
		m_tzs->SendToSession(m_session_key, 0x8020, fanfare, sizeof(fanfare));
		break;
	}
	case OP_ApplyPoison: {
		// Handle_OP_ApplyPoison's answer.  Client: 0x496743 compare 0x21ba ->
		// 0x4955b1, which clears the "applying" state the request set
		// (+0xe5c, +0x94) and prints "You successfully applied the poison." or
		// "You failed to apply the poison." from the dword at +4.  Without this
		// reply the client never learns the result.  The 8-byte layout is the
		// same both ways ({uint32 slot; uint32 success}); the client doesn't read
		// the slot, but it goes back in wire numbering, the inverse of
		// TrilogyWireSlotToEmuSlot (trilogy_zone.cpp).
		if (app->size < sizeof(::ApplyPoison_Struct)) break;
		const auto* emu = reinterpret_cast<const ::ApplyPoison_Struct*>(app->pBuffer);
		const uint32_t s = emu->inventorySlot;
		uint32_t wire_slot = 0; // cursor (EQEmu 33) is wire 0
		if (s >= 1 && s <= 20)         wire_slot = s;
		else if (s >= 22 && s <= 30)   wire_slot = s - 1;
		else if (s >= 251 && s <= 340) wire_slot = s - 1;
		const uint32_t out[2] = { wire_slot, emu->success ? 1u : 0u };
		LogInfo("[Trilogy][Poison] -> OP_ApplyPoison (0xba21) emu_slot={} wire_slot={} success={}",
		        s, wire_slot, out[1]);
		m_tzs->SendToSession(m_session_key, 0xba21,
		                     reinterpret_cast<const uint8_t*>(out), sizeof(out));
		break;
	}
	case OP_Illusion:
		HandleIllusion(app);
		break;
	case OP_Surname: {
		// Accept-echo for the sender only.  Client::Handle_OP_Surname built a
		// 100 B EQEmu Surname_Struct with unknown0064=1; repack into the 56 B
		// Trilogy Surname_Struct (name[16] + s_unknown1[20]=0x01 + Surname[20])
		// so the v29c client marks the request as accepted.  The GMSurname
		// broadcast below is what actually refreshes nameplates.
		if (app->size >= sizeof(::Surname_Struct)) {
			const auto* es = reinterpret_cast<const ::Surname_Struct*>(app->pBuffer);
			Trilogy::structs::Surname_Struct ts{};
			strn0cpy(ts.name, es->name, sizeof(ts.name));
			memset(ts.s_unknown1, 1, sizeof(ts.s_unknown1));
			strn0cpy(ts.Surname, es->lastname, sizeof(ts.Surname));
			m_tzs->SendToSession(m_session_key, 0xc421,
			                     reinterpret_cast<const uint8_t*>(&ts),
			                     static_cast<uint32_t>(sizeof(ts)));
		}
		break;
	}
	case OP_GMLastName: {
		// Broadcast surname change to nearby Trilogy players so their
		// nameplates refresh.  EQEmu's GMLastName_Struct is 200 B (three
		// 64-char name fields + uint16[4]); repack into the 94 B Trilogy
		// GMSurname_Struct with unknown[0]=1 to trigger the client update.
		// Sender is included in the broadcast (ChangeLastName calls
		// entity_list.QueueClients with ignore_sender=false).
		if (app->size >= sizeof(::GMLastName_Struct)) {
			const auto* gmln = reinterpret_cast<const ::GMLastName_Struct*>(app->pBuffer);
			Trilogy::structs::GMSurname_Struct ts{};
			strn0cpy(ts.name,    gmln->name,     sizeof(ts.name));
			strn0cpy(ts.gmname,  gmln->gmname,   sizeof(ts.gmname));
			strn0cpy(ts.Surname, gmln->lastname, sizeof(ts.Surname));
			// The client applies the surname only when the int16 at offset 92 is
			// non-zero (0x496743 case 0x216e); both bytes = 1 is that signal.
			memset(ts.unknown, 1, sizeof(ts.unknown));
			m_tzs->SendToSession(m_session_key, 0x6e21,
			                     reinterpret_cast<const uint8_t*>(&ts),
			                     static_cast<uint32_t>(sizeof(ts)));
		}
		break;
	}
	case OP_WearChange:
		HandleOutgoingWearChange(app);
		break;
	case OP_SpawnAppearance:
		HandleOutgoingSpawnAppearance(app);
		break;
	case OP_Animation:
		HandleAnimation(app);
		break;
	case OP_Emote:
		HandleEmote(app);
		break;
	case OP_LFGAppearance:
		HandleLFGAppearance(app);
		break;
	case OP_BeginCast:
		HandleBeginCast(app);
		break;
	case OP_Action:
		HandleAction(app);
		break;
	case OP_Damage:
		HandleDamage(app);
		break;
	case OP_Stun:
		if (app->size >= sizeof(::Stun_Struct)) {
			const auto* stun = reinterpret_cast<const ::Stun_Struct*>(app->pBuffer);
			// v29c owns the whole stun lifecycle once it has the duration: the
			// 0x5b21 handler (eqgame.exe 0x49ad23 → 0x4246dd) stores now+duration
			// in the profile at +0xc0 and prints "You are stunned!", and its own
			// per-frame timer at 0x4264ff clears the flag and prints "You are
			// unstunned." when that time passes.
			//
			// There is NO unstun opcode.  0x5bd1 (an "unstunned" message opcode
			// in older tables) is not in the client's dispatch chain at all — it tops out
			// at 0x2204 (stage 2) and 0x8005 (stage 1) — and the sole reference
			// to the "You are unstunned." string in the binary is that timer.
			//
			// So Client::UnStun's OP_Stun(duration=0) must not be forwarded.
			// 0x4246dd clamps any duration under 1000 ms up to 1000 ms (0x42471e),
			// so a zero-duration "unstun" either does nothing — the client's own
			// timer is still running, early return at 0x424759 — or, when the
			// client never took the stun in the first place (a PC at level 53+ or
			// under Divine Aura, both refused at 0x4246b5), stuns the player for
			// a fresh full second at the exact moment the server thinks the stun
			// ended.  Mob::Stun with duration <= 0 reaches here the same way.
			if (stun->duration == 0) {
				LogInfo("[TrilogyDiag] 5B21 drop unstun (v29c has no unstun opcode) char=[{}]",
				        GetCleanName());
				break;
			}
			m_tzs->SendToSession(m_session_key, 0x5b21,
			                     app->pBuffer,
			                     static_cast<uint32_t>(sizeof(::Stun_Struct)));
		}
		break;
	case OP_InterruptCast:
	{
		if (app->size < sizeof(InterruptCast_Struct)) break;
		auto* ic = (InterruptCast_Struct*)app->pBuffer;
		// Others' interrupts and song ends go on (the client itself sends
		// those as 0x21d3 and prints others' in 0x108), others' fizzles and
		// missed notes do not: see HandleOutgoingFormattedMessage.
		if (IsTrilogyFizzleOtherString(ic->messageid)) break;
		const char* tmpl = TrilogySystemStringTemplate(ic->messageid);
		if (!tmpl) break;

		std::string text(tmpl);
		// _OTHER variants carry the caster name after the 8-byte header
		if (app->size > sizeof(InterruptCast_Struct)) {
			std::string name(ic->message,
			                 strnlen(ic->message, app->size - sizeof(InterruptCast_Struct)));
			for (size_t pos; (pos = text.find("%1")) != std::string::npos; )
				text.replace(pos, 2, name);
		}

		// Trilogy wire: int16 spawnid + int16 pad(0) + char[] text + null
		uint32_t out_size = 4 + static_cast<uint32_t>(text.size()) + 1;
		auto* out = new uint8_t[out_size]();
		*reinterpret_cast<int16_t*>(out)     = static_cast<int16_t>(TranslateId(ic->spawnid));
		*reinterpret_cast<int16_t*>(out + 2) = 0;
		memcpy(out + 4, text.data(), text.size());
		out[out_size - 1] = 0;
		m_tzs->SendToSession(m_session_key, 0xd321, out, out_size);
		delete[] out;
		break;
	}
	case OP_ManaChange:
		HandleManaChange(app);
		break;
	case OP_HPUpdate:
		HandleHPUpdate(app);
		break;
	case OP_MobHealth:
		HandleMobHealth(app);
		break;
	case OP_MemorizeSpell:
		HandleMemorizeSpellOut(app);
		break;
	case OP_Buff:
		HandleBuff(app);
		break;
	case OP_Death:
		HandleDeath(app);
		break;
	case OP_BecomeCorpse:
		HandleBecomeCorpse(app);
		break;
	case OP_ControlBoat:
		// The echo the client blocks on.  Handle_OP_ControlBoat ends with
		// QueuePacket(app) and lands here; the Trilogy wire form is the same
		// 8-byte ::ControlBoat_Struct that arrived, so forward it unchanged.
		// Without this the client re-sends 0x2621 several times a second for
		// as long as the player keeps clicking and never enters control mode.
		if (app->size >= sizeof(::ControlBoat_Struct))
			m_tzs->SendToSession(m_session_key, 0x2621, app->pBuffer,
			                     static_cast<uint32_t>(sizeof(::ControlBoat_Struct)));
		break;
	case OP_Consider:
		HandleOutgoingConsider(app);
		break;
	case OP_Assist:
		HandleOutgoingAssist(app);
		break;
	case OP_YellForHelp:
		HandleOutgoingYellForHelp(app);
		break;
	case OP_RandomReply:
		HandleOutgoingRandomReply(app);
		break;
	case OP_ConsentResponse:
		HandleOutgoingConsentResponse(app);
		break;
	case OP_RequestDuel:
	case OP_DuelAccept:
	case OP_DuelDecline:
		HandleOutgoingDuel(app);
		break;
	case OP_GuildInvite:
		HandleOutgoingGuildInvite(app);
		break;
	case OP_GuildMOTD:
	case OP_GetGuildMOTDReply:
		HandleOutgoingGuildMOTD(app);
		break;
	case OP_GuildsList:
		HandleOutgoingGuildsList();
		break;
	case OP_GuildDeleteGuild: {
		// The guild was disbanded (ServerOP_DeleteGuild → SendGuildDeletePacket).
		// v29c's 0x2721 handler (eqgame.exe 0x49a530) takes {int32 guild_id;
		// int32 0}, ignores it unless guild_id matches its profile copy (PP 4158,
		// the raw EQEmu id — see SendPlayerProfile), then clears that copy and
		// the rank and prints "Your guild has been disbanded!  You are no longer
		// a member of any guild." itself — the same text as GUILD_DISBANDED
		// (1377), which has no template here and so is not doubled.  The entity
		// copy the guild commands read (actor +0x90) and the tags are cleared by
		// the SpawnAppearance RefreshGuildInfo sends right after this.
		if (app->size < sizeof(::GuildDelete_Struct)) break;
		const auto* gd = reinterpret_cast<const ::GuildDelete_Struct*>(app->pBuffer);
		uint8_t out[8] = {};
		const int32_t gid  = static_cast<int32_t>(gd->guild_id);
		const int32_t zero = 0;
		memcpy(out + 0, &gid,  4);
		memcpy(out + 4, &zero, 4);
		m_tzs->SendToSession(m_session_key, 0x2721, out, sizeof(out));
		LogInfo("[TrilogyGuild] -> 0x2721 guild disbanded char=[{}] guild_id={}",
		        GetName(), gd->guild_id);
		break;
	}
	case OP_ExpUpdate:
		HandleExpUpdate(app);
		break;
	case OP_LevelUpdate:
		HandleLevelUpdate(app);
		break;
	case OP_SkillUpdate: {
		if (app->size >= sizeof(::SkillUpdate_Struct)) {
			const auto* emu = reinterpret_cast<const ::SkillUpdate_Struct*>(app->pBuffer);
			Trilogy::structs::SkillUpdate_Struct sk{};
			sk.skillId = static_cast<uint8_t>(emu->skillId);
			sk.value   = static_cast<uint8_t>(emu->value);
			m_tzs->SendToSession(m_session_key, 0x8921,
			                     reinterpret_cast<const uint8_t*>(&sk),
			                     static_cast<uint32_t>(sizeof(sk)));
		}
		break;
	}
	case OP_MoneyOnCorpse:
		HandleMoneyOnCorpse(app);
		break;
	case OP_LootComplete:
		if (m_pending_loot_echo) {
			// Error path (lore conflict, corpse locked, etc.) — the server sends only
			// the loot echo and returns; it does NOT send LootComplete (4421).
			// Sending 4421 here freezes the client.  Flush the echo only and let the
			// client keep the loot window open; the player closes it via Escape which
			// sends EndLootRequest → EndLoot → another OP_LootComplete (no pending
			// echo at that point) → we send 4421 and close the window cleanly.
			FlushPendingLootEcho();
		} else {
			// Normal end-of-loot (EndLootRequest → EndLoot path, or success path where
			// the echo was already flushed by HandleItemPacket) — close the window.
			m_tzs->SendToSession(m_session_key, 0x4421, nullptr, 0);
			m_loot_window_open = false;
		}
		break;
	case OP_LootRequest:
		// Server echoes the 4-byte corpse ID back to the client.
		if (app->size >= 4) {
			m_loot_corpse_id = static_cast<uint16_t>(
			    *reinterpret_cast<const uint32_t*>(app->pBuffer));
			m_tzs->SendToSession(m_session_key, 0x4e20, app->pBuffer, 4);
		}
		break;
	case OP_LootItem:
		HandleOutgoingLootItem(app);
		break;
	case OP_ItemPacket:
		HandleItemPacket(app);
		break;
	case OP_GroundSpawn:
		HandleGroundSpawn(app);
		break;
	case OP_MoveDoor:
		HandleMoveDoor(app);
		break;
	case OP_SpawnDoor:
		// Mid-session door respawn (#reload static, $entity_list->CreateDoor,
		// #object stage).  Zone-in doors do NOT come through here — see
		// HandleOutgoingSpawnDoor.
		HandleOutgoingSpawnDoor(app);
		break;
	case OP_RemoveAllDoors:
		HandleRemoveAllDoors();
		break;
	case OP_ShopRequest:
		HandleOutgoingShopRequest(app);
		break;
	case OP_ReadBook:
		HandleOutgoingReadBook(app);
		break;
	case OP_RezzRequest:
		HandleOutgoingRezzRequest(app);
		break;
	case OP_Translocate:
		HandleOutgoingTranslocate(app);
		break;
	case OP_Sacrifice: {
		// "%s wants to SACRIFICE you.  You get NO experience back with
		// Resurrection, even GM.  Die & lose exp?" — the third of v29c's yes/no
		// popups, alongside resurrection and translocate.
		//
		// Client::SacrificeConfirm (client.cpp:4218) fires this on SE_Sacrifice,
		// which a v29c client can actually reach: spell 1768 "Sacrifice" is
		// Necromancer 51, single-target, and sits inside the 1..2010 window the
		// client has spell data for.  Before this it hit the default and the
		// victim was never asked, so PendingSacrifice stayed true and every
		// later cast on that character was refused too.
		//
		// The wire struct IS the modern Sacrifice_Struct, 12 bytes, same field
		// order: the handler at eqgame.exe 0x4958b9 reads [payload+4] and
		// compares it against its own spawn id, returning without raising the
		// box on a mismatch, then formats [payload+0] through an entity lookup
		// for the caster's name (falling back to the literal "Someone").  So
		// both ids have to be translated, TargetID above all — an untranslated
		// GetID() there is silently discarded by the client.
		if (app->size < sizeof(::Sacrifice_Struct)) break;
		const auto* in = reinterpret_cast<const ::Sacrifice_Struct*>(app->pBuffer);
		::Sacrifice_Struct out{};
		out.CasterID = TranslateId(in->CasterID);
		out.TargetID = TranslateId(in->TargetID);
		out.Confirm  = in->Confirm;
		m_tzs->SendToSession(m_session_key, 0xea21,
		                     reinterpret_cast<const uint8_t*>(&out),
		                     static_cast<uint32_t>(sizeof(out)));
		break;
	}
	case OP_GroupInvite:
		// Popup invite emitted by Handle_OP_GroupInvite2 → GroupInvite_Struct.
		HandleOutgoingGroupInvite(app);
		break;
	case OP_GroupFollow:
		// Engine doesn't emit OP_GroupFollow outbound to clients in the normal
		// path (Follow is client→server), but include for completeness if
		// quest or world-cross-zone code ever wraps it back.
		HandleOutgoingGroupFollow(app);
		break;
	case OP_GroupCancelInvite:
		// Echoed to the inviter when the invitee declines.
		HandleOutgoingGroupCancelInvite(app);
		break;
	case OP_GroupDisband:
		// Engine never actually pushes OP_GroupDisband outbound — all leave
		// notifications come through OP_GroupUpdate. Kept for safety.
		HandleOutgoingGroupDisband(app);
		break;
	case OP_GroupUpdate:
		// Carries either GroupJoin_Struct (single-member event) or
		// GroupUpdate_Struct/GroupUpdate2_Struct (full roster bulk) — the
		// handler disambiguates by size + action field.
		HandleOutgoingGroupUpdate(app);
		break;
	case OP_ClickObject:
		// Remove a ground item from the client's view (pickup despawn broadcast,
		// also emitted by Object::Process when a dropped item decays).
		// Same layout as ClickObject_Struct: the client handler (0x496743, compare
		// 0x2036) removes the object named by dword 0 and reads the player id
		// from dword 1.  We call 0x3620 OP_PickupItem.
		//
		// player_id has to be translated per recipient: v29c compares it against
		// its OWN spawn id (0x49d06f) and, only on a match, decrements its
		// pending-cursor counters and queues its local pickup feedback event
		// (ds:0x6b6560, reads like a sound/UI cue) — everyone else just
		// deletes the object.  Object::HandleClick fills in the picker's
		// EQEmu entity id, which no client recognises as itself, so without
		// this the picker got a silent pickup.  drop_id == 0 (decay) leaves the
		// player_id at 0, which is the "nobody, silent" case.
		if (app->size >= sizeof(::ClickObject_Struct)) {
			::ClickObject_Struct co{};
			memcpy(&co, app->pBuffer, sizeof(co));
			co.player_id = TranslateId(co.player_id);
			m_tzs->SendToSession(m_session_key, 0x3620,
			                     reinterpret_cast<const uint8_t*>(&co),
			                     static_cast<uint32_t>(sizeof(co)));
		}
		break;
	case OP_ClickObjectAction:
		// Object::HandleClick → SetTradeskillObject() emits this when a player
		// clicks a world tradeskill container (forge, oven, brew barrel, etc).
		// EQEmu's 92-byte ClickObjectAction_Struct collapses to v29c's 22-byte
		// ClickObjectAck_Struct on wire 0xd720 (OP_CraftingStation).  Per-slot
		// item contents follow via OP_ItemPacket(ItemPacketWorldContainer) →
		// OP_StationItem 0xfb20 (handled in HandleItemPacket).
		if (app->size >= sizeof(::ClickObjectAction_Struct)) {
			const auto* in = reinterpret_cast<const ::ClickObjectAction_Struct*>(app->pBuffer);
			Trilogy::structs::ClickObjectAck_Struct out{};
			// Client handler 0x496743 jt[51]: dword 0 must be its own spawn id,
			// int16 @8 open (0 = "Someone else is using that"), byte @10 type,
			// byte @12 slot, int16 @16 icon.  Bytes 4-7 are the ground object's
			// id: stored at state+0x1014, it closes the window once the player
			// walks away from that object (0x40c30a) and echoes it as dword 1 of
			// its own 0xd720 close packet (0x4176a0).  It is the number the object
			// was spawned with (HandleGroundSpawn), and the 20 units the client
			// closes at are the same 20 it lets the player click from (0x4cba05).
			//
			// CRITICAL: translate the EQEmu server-side entity ID to the wire
			// spawn ID v29c knows the player by (m_player_spawn_id).  The
			// v29c client only opens the station UI when the packet's
			// player_id matches its own self-ID — sending the raw EQEmu GetID()
			// makes v29c think the packet is for some other player and ignore it.
			out.player_id  = TranslateId(in->player_id);
			out.drop_id    = in->drop_id;
			out.open       = static_cast<uint8_t>(in->open);
			out.type       = static_cast<uint8_t>(in->type);
			out.slot       = 0x0a; // always 10 slots
			out.icon_nr    = static_cast<uint16_t>(in->icon);
			LogInfo("[TRILOGY-TS] OP_ClickObjectAction → 0xd720 player_id={} drop_id={} open={} type={} icon={} name='{}' struct_size={}",
			        in->player_id, in->drop_id, in->open, in->type, in->icon,
			        in->object_name,
			        static_cast<unsigned>(sizeof(out)));
			// Hex dump so we can verify the wire layout against the client's reads.
			const auto* raw = reinterpret_cast<const uint8_t*>(&out);
			std::string hex;
			for (size_t i = 0; i < sizeof(out); ++i)
				hex += fmt::format(" {:02x}", raw[i]);
			LogInfo("[TRILOGY-TS] 0xd720 HEX:{}", hex);
			m_tzs->SendToSession(m_session_key, 0xd720,
			                     reinterpret_cast<const uint8_t*>(&out),
			                     static_cast<uint32_t>(sizeof(out)));
		}
		break;
	case OP_ClientReady:
		// Object::HandleClick emits OP_ClientReady (0-byte) right before the per-
		// slot item packets to tell modern clients the world-container UI is now
		// listening.  v29c has no equivalent — the client opens its station UI on
		// receipt of OP_CraftingStation (0xd720) and then accepts OP_StationItem
		// (0xfb20) directly.  Drop silently.
		break;
	case OP_ClearObject:
		// Object::HandleCombine emits OP_ClearObject after a world-container
		// combine to wipe the client's bag-content display.  v29c uses a 0-byte
		// OP_CleanStation 0x0522 for the same purpose: the client handler
		// (0x496743, compare 0x2205) frees every item in the open station.
		LogInfo("[TRILOGY-TS] OP_ClearObject → 0x0522 (OP_CleanStation)");
		m_tzs->SendToSession(m_session_key, 0x0522, nullptr, 0);
		break;
	case OP_TradeSkillCombine:
		// Object::HandleCombine emits a 0-byte OP_TradeSkillCombine on every
		// error/success path as an ack.  We answer instead with the original
		// 32-byte Combine_Struct verbatim (a server-side choice: the client's
		// handler, 0x496743 jt[58], reads no body and only decrements its
		// pending-request counter at state+0x94).  We send the echo from
		// TrilogyZoneServer::OnDatagram (right after Handle_OP_TradeSkillCombine
		// returns) where the original payload is still in scope, so drop the
		// empty version here — v29c rejects empty bodies on this opcode.
		break;
	case OP_DeleteItem:
	case OP_DeleteCharge:
	case OP_MoveItem: {
		// Server-initiated inventory delete (clicky charge spent, bandage or bait
		// used, item consumed, etc.).  Modern EQEmu emits three opcodes, all
		// carrying the 12-byte DeleteItem_Struct { from_slot; to_slot;
		// number_in_stack }, that the v29c client doesn't have.  It has two
		// messages for this instead:
		//
		//   0x2146 (wire 0x4621) {slot, -1, delta}: the client's own "spend a
		//     charge" message, which it also sends us when it eats, drinks or
		//     fires.  Its handler (0x496743 compare 0x2146 → 0x491dd7) adds the
		//     negative delta to the charges/stack count at item+0xda and frees
		//     the item only when that takes the count to 0.
		//   0x212c (wire 0x2c21) {slot, -1, n}: move to nowhere.  Its handler
		//     (0x496743 compare 0x212c → 0x492102) frees the whole item in slot
		//     and never reads n.
		//
		// Mapping (DeleteItemInInventory, inventory.cpp, picks the opcode):
		//   OP_DeleteCharge (one clicky charge spent, item kept)
		//     → 0x4621 delta -1.  Sending 0x2c21 here made the client drop the
		//       whole item: the ring vanished on the first click and came back
		//       on the next zone-in, since the server still had it.
		//   OP_DeleteItem (one unit of a stack used, stack kept)
		//     → 0x4621 delta -1, for the same reason.
		//   OP_MoveItem to 0xFFFFFFFF (slot emptied)
		//     → 0x2c21, as before.
		//   OP_MoveItem with any other to_slot
		//     → server-initiated rearrange; not used by the skill bridges in
		//       scope right now, so drop quietly until a use case appears.
		if (app->size < sizeof(::DeleteItem_Struct)) break;
		const auto* del = reinterpret_cast<const ::DeleteItem_Struct*>(app->pBuffer);
		if (app->GetOpcode() == OP_MoveItem && del->to_slot != 0xFFFFFFFFu) break;

		// Skip ammo + range slots.  The v29c client manages projectile-weapon
		// consumption locally on fire — arrows in slotAmmo (archery) AND
		// throwing weapons in slotRange (throwing).  So the server only
		// updates its stored inventory for persistence and never sends a
		// delete packet to the client (server-side choice).  Forwarding our delete here causes the v29c
		// client to refuse the operation with "failed to move item in client
		// application" because the local stack was already decremented when
		// the projectile was fired.  Server-side m_inv + DB still update via
		// DeleteItemInInventory, so the next zone-in reflects reality.
		if (del->from_slot == static_cast<uint32_t>(EQ::invslot::slotAmmo) ||
		    del->from_slot == static_cast<uint32_t>(EQ::invslot::slotRange)) break;

		// Reverse slot translation: modern EQEmu RoF2 → v29c wire.  Mirrors the
		// existing forward map (TrilogyWireSlotToEmuSlot) used inbound, and the
		// HandleItemPacket inventory delivery shifts used outbound.  Both client
		// handlers take a slot >= 30 as bag content of bag (n-30)/10, where bag
		// 30 is the cursor (0x491dd7, 0x496213).
		auto emu_to_wire = [](uint32_t emu) -> uint32_t {
			if (emu == static_cast<uint32_t>(EQ::invslot::slotCursor)) return 0u;
			if (emu >= 22 && emu <= 30)  return emu - 1;  // general inventory shift
			if (emu >= 251 && emu <= 340) return emu - 1; // bag content shift
			if (emu >= static_cast<uint32_t>(EQ::invbag::CURSOR_BAG_BEGIN) &&
			    emu <= static_cast<uint32_t>(EQ::invbag::CURSOR_BAG_END))
				return emu - 21;                          // cursor bag 351-360 → 330-339
			return emu;                                   // equipment 1-20 / primary 13 / etc.
		};
		const uint32_t wire_slot = emu_to_wire(del->from_slot);

		// Both client handlers know only worn and carried slots, 0-339.  For a bank
		// slot they follow a pointer from an unrelated part of the profile.
		if (wire_slot > 339u) break;

		if (app->GetOpcode() == OP_MoveItem) {
			Trilogy::structs::MoveItem_Struct mv{};
			mv.from_slot       = wire_slot;
			mv.to_slot         = 0xFFFFFFFFu;
			mv.number_in_stack = 0u;
			m_tzs->SendToSession(m_session_key, 0x2c21,
			                     reinterpret_cast<const uint8_t*>(&mv),
			                     static_cast<uint32_t>(sizeof(mv)));
			if (wire_slot == 0) m_tzs->OnServerClearedCursor(this);
			break;
		}

		// 0x2146's payload is three int32s, the same layout as MoveItem_Struct;
		// the handler acts only when the second is -1 and the third negative.
		Trilogy::structs::MoveItem_Struct charge{};
		charge.from_slot       = wire_slot;
		charge.to_slot         = 0xFFFFFFFFu;
		charge.number_in_stack = 0xFFFFFFFFu; // delta -1
		m_tzs->SendToSession(m_session_key, 0x4621,
		                     reinterpret_cast<const uint8_t*>(&charge),
		                     static_cast<uint32_t>(sizeof(charge)));

		// The last charge of an item that isn't expendable: the server keeps the
		// item at 0 charges (InventoryProfile::DeleteItem), but 0x491dd7 frees
		// an item whose count reaches 0.  Put it back with 0 charges, which the
		// client's cast check (0x41f381) answers with "Item is out of charges".
		const EQ::ItemInstance* kept = GetInv().GetItem(static_cast<int16>(del->from_slot));
		if (app->GetOpcode() == OP_DeleteCharge && kept && kept->GetCharges() == 0 &&
		    !kept->IsStackable() && del->from_slot != static_cast<uint32_t>(EQ::invslot::slotCursor)) {
			LogInfo("[TrilogyZone] DeleteCharge char={} slot={} item_id={}: last charge spent, "
			        "resending the item with 0 charges",
			        GetCleanName(), del->from_slot, kept->GetID());
			SendItemPacket(static_cast<int16>(del->from_slot), kept, ItemPacketTrade);
		}
		break;
	}
	case OP_SomeItemPacketMaybe: {
		// Archery / throwing projectile animation.  Modern Mob::SendItemAnimation
		// (special_attacks.cpp:1706-1750) builds a 136-byte Arrow_Struct on
		// OP_SomeItemPacketMaybe carrying source xyz, source/target ids, item
		// model name + id, velocity, launch angle, tilt, arc and the in-use
		// skill.  V29c uses OP_SpawnProjectile (0x4520) with a 116-byte
		// SpawnProjectile_Struct (client 0x496743 compare 0x2045 → 0x4ac67c:
		// xyz @12, source/target ids @64/@68, spell @76, bytes @80-84, texture @85)
		// whose extra physics fields (burst velocity / yaw / pitch / spawn
		// behaviour / projectile type / source animation / texture) describe
		// the same physical event with classic-EQ-engine terminology.
		//
		// Without this translation the player sees damage land on the mob
		// but no firing animation and no arrow flight — the v29c client got
		// nothing to render because the modern opcode dropped at default.
		if (app->size < sizeof(::Arrow_Struct)) break;
		const auto* a = reinterpret_cast<const ::Arrow_Struct*>(app->pBuffer);

#pragma pack(push, 1)
		struct VSpawnProjectile {
			int32_t always1;
			int32_t always0;
			int32_t test1;
			float   y;
			float   x;
			float   z;
			float   heading;
			float   tilt;
			float   velocity;
			float   burstVelocity;
			float   burstHorizontal;
			float   burstVertical;
			float   yaw;
			float   pitch;
			float   arc;
			int8_t  test5[4];
			int32_t sourceID;
			int32_t targetID;
			int16_t test6;
			int16_t test7;
			int32_t spellID;
			int8_t  lightSource;
			int8_t  test9;
			int8_t  spawnBehavior;
			int8_t  projectileType;
			int8_t  sourceAnimation;
			char    texture[16];
			char    spacer[15];
		};
#pragma pack(pop)
		static_assert(sizeof(VSpawnProjectile) == 116, "Trilogy SpawnProjectile_Struct must be 116 bytes");

		VSpawnProjectile p{};
		p.always1         = 1;
		p.always0         = 0;
		p.test1           = 0;
		p.y               = a->src_y;
		p.x               = a->src_x;
		p.z               = a->src_z;
		p.heading         = a->launch_angle;
		p.tilt            = a->tilt;
		p.velocity        = a->velocity;
		p.burstVelocity   = 0.0f;
		p.burstHorizontal = 0.0f;
		p.burstVertical   = 0.0f;
		p.yaw             = 0.0f;
		p.pitch           = 0.0f;
		p.arc             = a->arc;
		p.sourceID        = static_cast<int32_t>(TranslateId(a->source_id));
		p.targetID        = static_cast<int32_t>(TranslateId(a->target_id));
		p.spellID         = 0; // physical arrow, not spell bolt
		p.lightSource     = 0;
		p.spawnBehavior   = 1; // enable attack animation + projectile spawn
		// Projectile type: 0x11 = Arrow (default for SkillArchery /
		// SkillThrowing), 0x09 = spell bolt (not applicable here; the client
		// reads the spell id @76 for type 9).  (0x11 not yet confirmed in the
		// client: its own shot, 0x4ac67c, sends the ranged item's type byte
		// here — 5 for a bow, 7 for a thrown type-0/2/3 weapon.)
		p.projectileType  = 0x11;
		// Source animation 9 = archery shoot pose (not yet confirmed in the
		// client: its own shot sends 0x4b422a(type) here, 7 for a bow or 0x11).
		p.sourceAnimation = 9;
		// A thrown weapon the way the client builds one (0x4ac67c): type 7, which
		// plays the one-hand swing instead of the bow shot (0x4a3c49), slower
		// than an arrow, level, and spinning.
		if (a->skill == EQ::skills::SkillThrowing ||
		    a->item_type == EQ::item::ItemTypeSmallThrowing ||
		    a->item_type == EQ::item::ItemTypeLargeThrowing) {
			p.projectileType  = 7;
			p.sourceAnimation = 0x33;
			p.velocity        = 2.5f;
			p.tilt            = 0.0f;
			p.arc             = 0.0f;
			p.pitch           = -20.0f;
		}
		strncpy(p.texture, a->model_name, sizeof(p.texture) - 1);

		// A bolt spell the way the client builds one (0x4ac67c): type 9 and the
		// spell id.  PLAYER_1 is a model with nothing to see; the bolt is the
		// flight stage of the spell's record in spells.eff, which the client ties
		// to it (0x4ad1a4), fire or ice.  It starts at half the caster's height.
		Mob* const   shooter = entity_list.GetMob(static_cast<uint16_t>(a->source_id));
		const uint16 bolt    = ClientBoltSpell(shooter ? shooter->GetProjectileSpell() : 0);
		if (bolt) {
			p.projectileType  = 9;
			p.sourceAnimation = static_cast<int8_t>(0xe7);
			p.spellID         = bolt;
			p.z              += shooter->GetSize() * 0.26f;
			p.tilt            = 0.0f;
			p.arc             = 0.0f;
			memset(p.texture, 0, sizeof(p.texture));
			strncpy(p.texture, "PLAYER_1", sizeof(p.texture) - 1);

			// The client makes the caster's gesture from this packet, so the
			// OP_Animation the server sends right behind it would be a second one.
			m_bolt_gesture_spawn = static_cast<uint32_t>(p.sourceID);
			m_bolt_gesture_ms    = SwingClock();
			m_swings.React(
				m_bolt_gesture_spawn, Trilogy::Swings::Reaction::Landing, kBoltGesture,
				AnimLength(static_cast<uint16_t>(a->source_id), kBoltGesture), m_bolt_gesture_ms, false,
				[this, p] {
					m_tzs->SendToSession(m_session_key, 0x4520,
					                     reinterpret_cast<const uint8_t*>(&p),
					                     static_cast<uint32_t>(sizeof(p)));
				}
			);
			break;
		}

		m_tzs->SendToSession(m_session_key, 0x4520,
		                     reinterpret_cast<const uint8_t*>(&p),
		                     static_cast<uint32_t>(sizeof(p)));
		break;
	}
	case OP_Bind_Wound: {
		// Bind Wound response echo.  Modern BindWound() pushes a sequence of
		// OP_Bind_Wound packets via QueuePacket with `type` carrying the
		// bind-state code (3=Unlock Interface, 0=ack, 1=Complete, 4=Target Died,
		// 5=Target Left Zone, 6=Target Moved Away, 7=You Moved).  The v29c
		// client expects these same codes on opcode 0x9320 with the same
		// 8-byte BindWound_Struct layout (int16 to; int16 unk; int16 type;
		// int16 unk) — direct byte-for-byte forward works.  Without this case
		// the proxy default drops the completion signal so the user sees no
		// HP heal feedback (HP itself still updates server-side via
		// SendHPUpdate, which the proxy already translates).
		if (app->size < sizeof(::BindWound_Struct)) break;
		// Legacy v29c BindWound_Struct is byte-identical to the modern struct
		// (client 0x496743 jt[29] reads type as the int16 @4: 0/1 "The
		// bandaging is complete.", 3 unlock, 4-7 the failure lines), so memcpy
		// the buffer; then translate `to` from modern GetID() back to v29c
		// player_spawn_id for self-bind (that handler never reads `to`).
#pragma pack(push, 1)
		struct VBindWoundStruct {
			int16_t to;
			int16_t unknown2;
			int16_t type;
			int16_t unknown6;
		};
#pragma pack(pop)
		static_assert(sizeof(VBindWoundStruct) == 8, "Trilogy BindWound_Struct must be 8 bytes");
		VBindWoundStruct out{};
		memcpy(&out, app->pBuffer, sizeof(::BindWound_Struct));
		out.to = static_cast<int16_t>(TranslateId(static_cast<uint32_t>(static_cast<uint16_t>(out.to))));
		m_tzs->SendToSession(m_session_key, 0x9320,
		                     reinterpret_cast<const uint8_t*>(&out),
		                     static_cast<uint32_t>(sizeof(out)));
		break;
	}
	case OP_Begging: {
		// Begging result echo.  Modern BeggingResponse_Struct (20 bytes) carries
		// only Result (0=fail, 1=plat, 2=gold, 3=silver, 4=copper) at offset 12
		// and Amount at offset 16.  V29c expects the legacy Beg_Struct (18 bytes)
		// echoed back on opcode 0x2521 with the same success/coins semantics, so
		// the client can display the success/fail line and tick its local coin
		// counter (the proxy's TrilogyZoneServer::Tick reconciliation still
		// pushes the coin delta separately within ~1s as a safety net).
		// Client: 0x496743 compare 0x2125 → 0x4942e4 reads success @9 (0 fail,
		// 1-4 pp/gp/sp/cp) and coins @12, prints the line and adds the coins.
		if (app->size < sizeof(::BeggingResponse_Struct)) break;
		const auto* brs = reinterpret_cast<const ::BeggingResponse_Struct*>(app->pBuffer);
#pragma pack(push, 1)
		struct VBegStruct {
			int32_t target;
			int32_t begger;
			int8_t  skill;
			int8_t  success;
			int16_t time;
			int32_t coins;
			int8_t  unknown[2];
		};
#pragma pack(pop)
		static_assert(sizeof(VBegStruct) == 18, "Trilogy Beg_Struct must be 18 bytes");
		VBegStruct beg{};
		beg.target  = GetTarget() ? static_cast<int32_t>(TranslateId(GetTarget()->GetID())) : 0;
		beg.begger  = static_cast<int32_t>(TranslateId(static_cast<uint32_t>(GetID())));
		beg.skill   = static_cast<int8_t>(GetSkill(EQ::skills::SkillBegging));
		beg.success = static_cast<int8_t>(brs->Result);
		beg.time    = 0;
		beg.coins   = static_cast<int32_t>(brs->Amount);
		m_tzs->SendToSession(m_session_key, 0x2521,
		                     reinterpret_cast<const uint8_t*>(&beg),
		                     static_cast<uint32_t>(sizeof(beg)));
		// Advance the money-display baseline by the amount we just told the
		// client to credit so the next Tick reconciliation doesn't re-push it.
		// Without this the begged coins land on the v29c coin counter twice —
		// once locally (the client adds `coins` of denomination `success` on
		// receipt) and once via Tick when it sees m_pp.copper / m_pp.silver
		// has incremented.  Success codes: 1=pp, 2=gp, 3=sp, 4=cp.
		if (brs->Result != 0 && brs->Amount != 0) {
			int32_t dcp = 0, dsp = 0, dgp = 0, dpp = 0;
			switch (brs->Result) {
				case 1: dpp = static_cast<int32_t>(brs->Amount); break; // platinum
				case 2: dgp = static_cast<int32_t>(brs->Amount); break; // gold
				case 3: dsp = static_cast<int32_t>(brs->Amount); break; // silver
				case 4: dcp = static_cast<int32_t>(brs->Amount); break; // copper
				default: break;
			}
			m_tzs->AdvanceMoneyBaseline(m_session_key, dcp, dsp, dgp, dpp);
		}
		break;
	}
	case OP_PickPocket: {
		// Client::SendPickPocketResponse — the answer every pick-pocket must get.
		// v29c's request (eqgame.exe 0x41e9b8) raises the input-block counter
		// [0x6e4e44]+0x94, and only the 0xad20 reply handler (0x494525) lowers
		// it; while it is held the client refuses spell gems, memorising,
		// scribing and /split.  This was dropped, so one pick-pocket locked all
		// of that until a zone.
		//
		// The handler reads three fields and nothing else: type @9 (0 "Your
		// attempt at stealing was unsuccessful.", 1-4 "You have stolen %d
		// platinum/gold/silver/copper." with the coin @12 credited to its own
		// purse, 5 an item built from the bytes @16), and lowers the counter
		// for any value (0x494525).  A layout with type @6 and coin @8 puts the
		// wrong byte under @9, so the client reports even a successful pick
		// pocket as failed.  The request names the same fields: {u32 to @0, u32 from @4,
		// u8 skill @8, i8 type @9 = -1, u32 coin @12}, 18 bytes.
		if (app->size < sizeof(::sPickPocket_Struct)) break;
		const auto* pp = reinterpret_cast<const ::sPickPocket_Struct*>(app->pBuffer);
#pragma pack(push, 1)
		struct VPickPocketStruct {
			uint32_t to;
			uint32_t from;
			uint8_t  myskill;
			int8_t   type;
			uint8_t  pad[2];
			uint32_t coin;
			uint8_t  tail[2];
		};
#pragma pack(pop)
		static_assert(sizeof(VPickPocketStruct) == 18, "Trilogy pick-pocket reply must be 18 bytes");
		// A type the handler has no case for: it only lowers the counter.  Used
		// for an item, which NPC::PickPocket has already delivered through
		// PutItemInInventory + SendItemPacket; type 5 would make the client build
		// a second copy from bytes we do not have.
		static constexpr int8_t kTrilogyPickPocketReleaseOnly = 6;

		VPickPocketStruct out{};
		out.to      = TranslateId(static_cast<uint32_t>(GetID()));
		out.from    = TranslateId(pp->to);
		out.myskill = static_cast<uint8_t>(std::min<uint32_t>(pp->myskill, 255));
		out.coin    = pp->coin;
		if (pp->type == PickPocketItem) {
			out.type = kTrilogyPickPocketReleaseOnly;
			out.coin = 0;
		} else if (pp->type <= PickPocketCopper) {
			out.type = static_cast<int8_t>(pp->type);
		} else {
			out.type = PickPocketFailed;
		}
		m_tzs->SendToSession(m_session_key, 0xad20,
		                     reinterpret_cast<const uint8_t*>(&out),
		                     static_cast<uint32_t>(sizeof(out)));

		if (pp->type == PickPocketItem) {
			// The client's own line for type 5, in its colour (0x10e).
			Message(Chat::Skills, "You have stolen a %s", pp->itemname[0] ? pp->itemname : "item");
		} else if (pp->type >= PickPocketPlatinum && pp->type <= PickPocketCopper && pp->coin) {
			// The client has added the coin to its purse itself; keep the Tick
			// reconciliation from adding it again (same as OP_Begging above).
			const int32_t amt = static_cast<int32_t>(pp->coin);
			m_tzs->AdvanceMoneyBaseline(m_session_key,
			                            pp->type == PickPocketCopper   ? amt : 0,
			                            pp->type == PickPocketSilver   ? amt : 0,
			                            pp->type == PickPocketGold     ? amt : 0,
			                            pp->type == PickPocketPlatinum ? amt : 0);
		}
		break;
	}
	case OP_RequestClientZoneChange: {
		// Translate EQEmu's RequestClientZoneChange (Titanium) to Trilogy's OP_TeleportPC (0x4d21).
		// The Trilogy client automatically zones or intra-zone teleports based on whether the
		// zone name in TeleportPC matches the current zone.
		if (app->size < sizeof(RequestClientZoneChange_Struct)) break;
		const auto* rc = reinterpret_cast<const RequestClientZoneChange_Struct*>(app->pBuffer);
		const char* zone_name = ZoneName(static_cast<uint32>(rc->zone_id));
		if (!zone_name) break;
		Trilogy::structs::TeleportPC_Struct tpc{};
		memset(&tpc, 0, sizeof(tpc));
		strncpy(tpc.zone, zone_name, sizeof(tpc.zone) - 1);
		tpc.yPos    = rc->y;
		tpc.xPos    = rc->x;
		tpc.zPos    = (rc->z == 0.0f) ? 0.1f : rc->z;
		// Send EQEmu heading (0-512) directly; client divides by 2 to get 0-255 range.
		tpc.heading = rc->heading;
		m_tzs->SendToSession(m_session_key, 0x4d21,
		                     reinterpret_cast<const uint8_t*>(&tpc),
		                     static_cast<uint32_t>(sizeof(tpc)));
		break;
	}
	case OP_ZonePlayerToBind: {
		// Death / bind-point zoning: convert to Trilogy OP_TeleportPC (0x4d21).
		// ZonePlayerToBind_Struct has a variable-length zone_name tail; we only need
		// the fixed header (bind_zone_id, coords, heading).
		if (app->size < sizeof(::ZonePlayerToBind_Struct)) break;
		const auto* zpb = reinterpret_cast<const ::ZonePlayerToBind_Struct*>(app->pBuffer);

		// Client::Death started dead_timer at 5 s just before sending this.  When
		// it fires, Client::Process returns false and the Client is deleted — and
		// v29c's answer to the 0x4d21 below, the 0xa320 that drives the zone-out,
		// can only be handled while the Client exists.  Missed, the client spins
		// 180 s waiting for a reply that never comes (eqgame.exe 0x4dbf94).
		// Measured over 21 logged player deaths: the answer took 0-4 s, so the
		// 5 s window held with one second to spare.  Give it 30.  If the answer
		// never comes the timer still fires and does exactly what it did before.
		if (IsDead()) {
			RestartDeadTimer(30000);
		}
		const bool same_zone = (zpb->bind_zone_id == 0 ||
		                        static_cast<uint32>(zpb->bind_zone_id) == GetZoneID());
		if (same_zone) {
			// Same-zone death respawn.  ZonePC has already overwritten m_Position
			// with bind coords, so zpb->x/y/z and GetX/GetY/GetZ are both bind
			// coords.  We must still send TeleportPC (the client needs it to enter
			// zone-change-pending state and respond with 0xa320), but use the
			// death position saved by HandleBecomeCorpse — this is where the
			// player already is visually, so no visible teleport occurs.
			// The client then responds with 0xa320 → HandleZoneChange drives the
			// normal zone-out flow (DoZoneSuccess → world → 0x0480 → A320+CLOSE
			// → reconnect at bind).
			const char* zname = ZoneName(static_cast<uint32>(GetZoneID()));
			if (!zname) break;
			Trilogy::structs::TeleportPC_Struct tpc{};
			memset(&tpc, 0, sizeof(tpc));
			strncpy(tpc.zone, zname, sizeof(tpc.zone) - 1);
			if (m_has_death_pos) {
				tpc.yPos    = m_death_y;
				tpc.xPos    = m_death_x;
				tpc.zPos    = (m_death_z == 0.0f) ? 0.1f : m_death_z;
				tpc.heading = m_death_heading;
				m_has_death_pos = false;
			} else {
				tpc.yPos    = zpb->y;
				tpc.xPos    = zpb->x;
				tpc.zPos    = (zpb->z == 0.0f) ? 0.1f : zpb->z;
				tpc.heading = zpb->heading;
			}
			m_tzs->SendToSession(m_session_key, 0x4d21,
			                     reinterpret_cast<const uint8_t*>(&tpc),
			                     static_cast<uint32_t>(sizeof(tpc)));
			break;
		}
		// Cross-zone death: convert to TeleportPC (0x4d21).  The different zone
		// name triggers the client to send 0xa320 → HandleZoneChange → full zone-out.
		const char* zname = ZoneName(static_cast<uint32>(zpb->bind_zone_id));
		if (!zname) break;
		Trilogy::structs::TeleportPC_Struct tpc{};
		memset(&tpc, 0, sizeof(tpc));
		strncpy(tpc.zone, zname, sizeof(tpc.zone) - 1);
		tpc.yPos    = zpb->y;
		tpc.xPos    = zpb->x;
		tpc.zPos    = (zpb->z == 0.0f) ? 0.1f : zpb->z;
		tpc.heading = zpb->heading;
		m_tzs->SendToSession(m_session_key, 0x4d21,
		                     reinterpret_cast<const uint8_t*>(&tpc),
		                     static_cast<uint32_t>(sizeof(tpc)));
		break;
	}
	case OP_ZoneChange: {
		// Server→client zone-change approval: translate EQEmu's 88-byte Titanium
		// ZoneChange_Struct to the 68-byte Trilogy ZoneChange_Struct (opcode 0xa320).
		// On receipt the Trilogy client disconnects from the current zone server and
		// connects to the zone whose IP:port it received in 0x0480 from the world server.
		//
		// CRASH PREVENTION (0x004c7752 / 0xff000082):
		// When 0xa320 arrives with zone_name="freportw", the Trilogy client looks up
		// "freportw" in its EQNetwork connection table.  On a revisited zone, the entry
		// holds a freed-pointer sentinel (0xff000000) left over from the previous visit.
		// Reading entry+0x82 (the connection-object pointer) with this value crashes.
		//
		// Fix: send a server-initiated EQNetwork CLOSE immediately after 0xa320.
		// CLOSE is ARQ-sequenced after 0xa320, so the client processes 0xa320 first
		// (starts connecting to the new zone) and then CLOSE (cleanly nulls out this
		// zone's connection-table entry, entry.connection = NULL).  On the next visit
		// 0xa320 finds NULL → creates a fresh connection → no crash.
		//
		// Timed broadcasts (stamina, time-of-day) are also suppressed in Tick() while
		// m_is_zoning=true; packets arriving during the close handshake can corrupt
		// EQNetwork's cleanup and cause it to set the sentinel instead of NULL.
		if (app->size < sizeof(::ZoneChange_Struct)) break;
		const auto* emu = reinterpret_cast<const ::ZoneChange_Struct*>(app->pBuffer);
		if (emu->success < 0) {
			SendZoneChangeDenied(emu);
			break;
		}
		const char* dest_zone = ZoneName(static_cast<uint32>(emu->zoneID));
		if (!dest_zone) break;
		Trilogy::structs::ZoneChange_Struct trio_zc{};
		memset(&trio_zc, 0, sizeof(trio_zc));
		strncpy(trio_zc.char_name, emu->char_name, sizeof(trio_zc.char_name) - 1);
		strncpy(trio_zc.zone_name,  dest_zone,      sizeof(trio_zc.zone_name)  - 1);
		// Tail carrying the success byte at zc_unknown1[16] (struct offset 64) —
		// the one byte 0x4dbf94 reads out of our reply.  See
		// kTrilogyZoneChangeTail for the decode.
		memcpy(trio_zc.zc_unknown1, kTrilogyZoneChangeTail, sizeof(kTrilogyZoneChangeTail));
		// An empty 0x1020 goes out immediately before the A320 approval (server-side
		// choice: the client has no handler for it — 0x49dca9+0x2010 is 72, "not handled").
		m_tzs->SendToSession(m_session_key, 0x1020, nullptr, 0);
		m_tzs->SendToSession(m_session_key, 0xa320,
		                     reinterpret_cast<const uint8_t*>(&trio_zc),
		                     static_cast<uint32_t>(sizeof(trio_zc)));
		// ARQ-sequenced CLOSE: arrives at client after 0xa320, causes EQNetwork to
		// null out this zone's connection-table entry cleanly (see comment above).
		m_tzs->SendCloseToSession(m_session_key);
		// Enter zoning state immediately: the client is tearing down its connection.
		// Suppress further broadcast traffic (mob heartbeats, NPC spawns, ground items)
		// so they don't corrupt the client's teardown state machine.
		m_is_zoning = true;
		m_deferred_spawns.clear(); // discard; this session won't deliver them
		m_deferred_player_spawns.clear();
		break;
	}
	case OP_GMBecomeNPC: {
		// Handle_OP_GMBecomeNPC queues this to the target.  v29c's 0x8c21 handler
		// (eqgame.exe 0x49b0f8) reads no payload: it prints "You are now able to
		// kill anyone (or be killed) as if you were an NPC." and sets its PvP-as-NPC
		// flag.  Same 8 bytes as BecomeNPC_Struct, sent through as-is.
		if (app->size < sizeof(::BecomeNPC_Struct)) break;
		m_tzs->SendToSession(m_session_key, 0x8c21, app->pBuffer,
		                     static_cast<uint32_t>(sizeof(::BecomeNPC_Struct)));
		break;
	}
	case OP_GMKick: {
		// Client::Handle_OP_GMKick answers a GM's /kick against an in-zone target
		// by broadcasting the packet to EVERY client in the zone
		// (entity_list.QueueClients) and relying on each client to notice its own
		// name and disconnect itself.  Do the name match here and turn it into a
		// real kick.  Kick() is the single chokepoint that reaches the wire.
		//
		// v29c has the packet too (0x6d20): it prints "Thou hast been expelled by
		// the gods" and closes its connection.
		uint8_t expelled[61] = {};
		strn0cpy(reinterpret_cast<char*>(expelled), GetName(), 30);

		if (app->size == 0) { // #kick, which calls Kick() itself
			m_tzs->SendToSession(m_session_key, 0x6d20, expelled, sizeof(expelled));
			break;
		}
		if (app->size < sizeof(::GMKick_Struct)) break;
		const auto* gmk = reinterpret_cast<const ::GMKick_Struct*>(app->pBuffer);
		char target[sizeof(gmk->name) + 1]   = {};
		char gm_name[sizeof(gmk->gmname) + 1] = {};
		strn0cpy(target,  gmk->name,   sizeof(target));
		strn0cpy(gm_name, gmk->gmname, sizeof(gm_name));
		if (strcmp(target, GetName()) != 0) break; // broadcast to the whole zone; not us
		m_tzs->SendToSession(m_session_key, 0x6d20, expelled, sizeof(expelled));
		Kick(fmt::format("Kicked by {}", gm_name[0] ? gm_name : "a GM"));
		break;
	}
	case OP_GMKill: {
		// Broadcast like OP_GMKick, each client looking for its own name.  v29c
		// (0x6c20) prints "%s HAS BEEN STRUCK DOWN BY THE GODS" and drops its hit
		// points, but only an 0x4a20 kills it, so the server does the killing.
		if (app->size < sizeof(::GMKill_Struct) || m_is_zoning) break;
		const auto* gmk = reinterpret_cast<const ::GMKill_Struct*>(app->pBuffer);
		if (strncmp(gmk->name, GetName(), sizeof(gmk->name)) != 0) break;
		uint8_t struck[61] = {};
		strn0cpy(reinterpret_cast<char*>(struck), GetName(), 30);
		m_tzs->SendToSession(m_session_key, 0x6c20, struck, sizeof(struck));
		Kill();
		break;
	}
	case OP_NewZone: {
		// The modern way to change a zone's header while people are in it.  v29c
		// reads its own only when it zones in, but can change the sky (0x21e2).
		if (app->size < sizeof(::NewZone_Struct) || m_is_zoning) break;
		const int sky = reinterpret_cast<const ::NewZone_Struct*>(app->pBuffer)->sky;
		if (sky == m_sent_sky) break;
		m_sent_sky = sky;
		const uint32_t out = static_cast<uint32_t>(sky);
		m_tzs->SendToSession(m_session_key, 0xe221,
		                     reinterpret_cast<const uint8_t*>(&out), sizeof(out));
		break;
	}
	case OP_CancelSneakHide:
		// Client::CancelSneakHide — the hider attacked, was hit by a spell or took
		// trap damage.  v29c's 0x5a21 handler (eqgame.exe 0x49b11e -> 0x4d03ce)
		// reads no payload: it clears its hide flag (ds:0x6b65d8), prints "You are
		// no longer hidden.", clears sneak (spawn +0x9f) with "You stop sneaking.",
		// and recomputes its invisibility (0x4255ce), which sends 0xf520 type 3
		// back.  That echo is what clears `hidden` here: it reaches
		// Handle_OP_SpawnAppearance through HandleConnectedSpawnAppearance, the
		// same SoF-and-earlier contract CancelSneakHide relies on.  Dropped, the
		// client stayed hidden while everyone else could see it, and `hidden`
		// never cleared server-side either.
		m_tzs->SendToSession(m_session_key, 0x5a21, nullptr, 0);
		break;
	case OP_OnLevelMessage:
		PrintPopup(app);
		break;
	default:
		// Opcodes without a Trilogy translation are silently dropped.
		break;
	}
}

// ============================================================
// Kick — end the session on the wire, then hand off to Client::Kick
//
// Order matters.  Message() and ForceLogout both need a live session, and
// Client::Kick sets CLIENT_KICKED which makes Client::Process tear this object
// down on the next pass — so everything that has to reach the client goes out
// first.  ForceLogout only flags the session; Tick reaps it a couple of seconds
// later, by which time EQEmu's own kicked-client path has saved the character.
// ============================================================

void TrilogyClient::Kick(const std::string& reason)
{
	LogInfo("[TrilogyZone] Kick: char [{}] reason [{}]", GetName(), reason);

	if (m_tzs) {
		if (!reason.empty()) {
			Message(Chat::Red, "You have been disconnected: %s", reason.c_str());
		}
		m_tzs->ForceLogout(m_session_key, reason);
	}

	Client::Kick(reason);
}

// ============================================================
// SendZoneChangeDenied — answer a zone-change request the server refused
//
// Every 0xa320 the client sends puts it inside eqgame.exe 0x4dbf94's blocking
// wait: 180 seconds, no rendering, no input, until a 0xa320 comes back.  Before
// this, `if (emu->success < 0) break;` dropped the refusal on the floor on the
// grounds that "Trilogy has no error display for this".  It has one — it is the
// same opcode as the approval, with the success byte cleared — and dropping the
// packet bought a three-minute frozen client instead.
//
// Reachable from Client::SendZoneError, i.e. the CanEnterZone gate (min/max
// level, min status, zone flag → ZoneNoExperience) and the expansion gate
// (ZoneNoExpansion) in Client::Handle_OP_ZoneChange.  Both fire before
// DoZoneSuccess, so the player is still standing in our zone with an entity and
// a live session; nothing here tears anything down.
//
// On receiving success=0 the client prints its own generic line ("That zone is
// currently down, moving you to safe point within your current zone.") and
// relocates itself locally.  That line says nothing about WHY, and v29c renders
// no text of its own from the error code the way later clients do, so the real
// reason follows as a red line — after the refusal, for the reason noted below.
// ============================================================

void TrilogyClient::SendZoneChangeDenied(const ::ZoneChange_Struct* emu)
{
	const char* dest_zone = ZoneName(static_cast<uint32>(emu->zoneID));

	LogInfo("[TrilogyZone] ZoneChange DENIED for [{}] -> zone [{}] ([{}]) success=[{}] — "
	        "replying 0xa320 success=0",
	        GetName(), dest_zone ? dest_zone : "unknown", emu->zoneID,
	        static_cast<int>(emu->success));

	Trilogy::structs::ZoneChange_Struct trio_zc{};
	memset(&trio_zc, 0, sizeof(trio_zc));
	strncpy(trio_zc.char_name, GetName(), sizeof(trio_zc.char_name) - 1);
	if (dest_zone) {
		strncpy(trio_zc.zone_name, dest_zone, sizeof(trio_zc.zone_name) - 1);
	}
	memcpy(trio_zc.zc_unknown1, kTrilogyZoneChangeTail, sizeof(kTrilogyZoneChangeTail));
	trio_zc.zc_unknown1[kTrilogyZoneChangeSuccessIdx] = 0; // the refusal

	m_tzs->SendToSession(m_session_key, 0xa320,
	                     reinterpret_cast<const uint8_t*>(&trio_zc),
	                     static_cast<uint32_t>(sizeof(trio_zc)));

	// Reason text goes out AFTER the refusal, not before.  While the client is
	// inside 0x4dbf94's wait it pulls one packet per iteration and frees anything
	// whose opcode is not 0xa320 without processing it (`cmp WORD PTR [eax],di /
	// jne 0x4dc090`), so a chat line sent first would be eaten.  Queued behind the
	// refusal it survives: the loop consumes the 0xa320, exits, and the normal
	// dispatcher picks the rest of the socket up.
	switch (emu->success) {
	case ZoningMessage::ZoneNoExpansion:
		Message(Chat::Red, "You do not have the expansion required to enter that zone.");
		break;
	case ZoningMessage::ZoneNoExperience:
		Message(Chat::Red, "You do not meet the requirements to enter that zone.");
		break;
	case ZoningMessage::ZoneNotReady:
		Message(Chat::Red, "That zone is not ready. Please try again shortly.");
		break;
	default:
		Message(Chat::Red, "You cannot zone there right now.");
		break;
	}

	// Re-arm the zone-line detector.  Client::SendZoneError, unlike
	// SendZoneCancel, leaves zone_mode at ZoneSolicited and bZoning untouched,
	// and CheckTrilogyZoneLines refuses to run unless zone_mode ==
	// ZoneUnsolicited — so without this the player can never use another zone
	// line for the rest of the session.
	zone_mode = ZoneUnsolicited;
	bZoning   = false;
	SetLockSavePosition(false);
}

// ============================================================
// HandleNewSpawn — translate OP_NewSpawn (internal format) to
// Trilogy wire format and send to this client via EQNetwork.
//
// The incoming packet is in EQEmu's internal NewSpawn_Struct.
// We extract spawnId, look up the Mob, build a Trilogy
// Spawn_Struct, apply CRC32 and cipher, then call SendToSession.
// ============================================================

void TrilogyClient::HandleNewSpawn(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::NewSpawn_Struct)) return;

	const auto* ns = reinterpret_cast<const ::NewSpawn_Struct*>(app->pBuffer);
	uint16 spawn_id = static_cast<uint16>(ns->spawn.spawnId);

	// Don't echo our own spawn back to ourselves.
	if (spawn_id == GetID()) return;

	// Look up the mob so we can read its current state.
	Mob* mob = entity_list.GetMob(spawn_id);
	if (!mob) return;

	// Diag: FV Maiden's Voyage invisibility. Log every mid-session 4921 for
	// NPC 84250 with server-side state. See Zone:TrilogyBoatDiag.
	if (RuleB(Zone, TrilogyBoatDiag) && mob->IsNPC() &&
	    mob->CastToNPC()->GetNPCTypeID() == 84250) {
		LogInfo("[BoatDiag] HandleNewSpawn 4921 Maiden 84250: sid={} pos=({:.1f},{:.1f},{:.1f}) "
		        "h={:.1f} moving={} grid={} m_is_zoning={} char=[{}]",
		        spawn_id, mob->GetX(), mob->GetY(), mob->GetZ(),
		        mob->GetHeading(),
		        mob->IsMoving() ? 1 : 0,
		        mob->CastToNPC()->GetGrid(),
		        m_is_zoning ? 1 : 0,
		        GetCleanName());
	}

	// Players, Bots, and Playerbots are sent via 0x6121 (ZN_OP_ZoneSpawns) so
	// the Trilogy client treats them as zone-permanent and never stales them
	// out.  Regular NPCs use 0x4921 (ZN_OP_NewSpawn) which is fine since they
	// appear in the A120 heartbeat whenever they move.
	//
	// Bots (the Bot subsystem — distinct from Playerbots) must reach the
	// client as NPC=0 (player nameplate) so Trilogy players can target them
	// for /invite and the BotAI takes over as a real group member; otherwise
	// v29c renders them with the red NPC nameplate and refuses group invites.
	bool is_playerbot = mob->IsNPC() &&
	                    mob->CastToNPC()->GetNPCTypeID() == static_cast<uint32_t>(RuleI(PlayerBots, PlayerBotId));
	bool is_bot       = mob->IsBot();

	if (mob->IsClient() || is_playerbot || is_bot) {
		// Player/playerbot/bot spawns require multi-packet sequences
		// (ZoneSpawns bulk + illusion + WearChange) that cannot be trivially
		// buffered as a single wire packet.  During zone transition, defer
		// the dispatch by entity ID; OnClientReady will re-resolve the Mob*
		// and call the appropriate permanent-send once m_is_zoning clears.
		// Without the deferred path, Bots loaded by Bot::LoadAndSpawnAllZonedBots
		// during the owner's zone-in restoration block evaporate here and the
		// owner sees no party at the destination.
		if (m_is_zoning) {
			if (m_deferred_player_spawns.size() < kMaxDeferredSpawns) {
				m_deferred_player_spawns.push_back(spawn_id);
			}
			return;
		}
		if (mob->IsClient())
			m_tzs->SendPlayerSpawnPermanent(m_session_key, mob->CastToClient());
		else
			m_tzs->SendPlayerbotSpawnPermanent(m_session_key, mob->CastToNPC());
		return;
	}

	// Corpses spawned via Corpse::Spawn() (DB load, cross-zone move, /corpse summon).
	// Build a Trilogy corpse spawn with NPC=2 (NPC corpse) or NPC=3 (player corpse)
	// and send via the permanent ZoneSpawns opcode so the client doesn't stale them.
	if (mob->IsCorpse()) {
		Corpse* corpse = mob->CastToCorpse();
		m_tzs->SendCorpseSpawnPermanent(m_session_key, corpse);
		return;
	}

	Trilogy::structs::NewSpawn_Struct out{};
	memset(&out, 0, sizeof(out));
	// out.ns_unknown1 will be filled by CRC32::SetEQChecksum below.

	Trilogy::structs::Spawn_Struct& sp = out.spawn;

	sp.size      = mob->GetSize();
	if (sp.size <= 0.0f) sp.size = 6.0f;
	// Speed encoding: derive from DB to match the bulk OP_ZoneSpawns path
	// (trilogy_zone.cpp:6953-6954).  The previous hardcoded 0.7/1.4 fit
	// typical humanoids but broke any NPC with atypical speeds — most
	// visibly boats (race 72, runspeed=12.5 in DB) respawned mid-session
	// via quest::spawn2.  Once the client cached runspeed=1.4 for such a
	// mob, subsequent A120 position broadcasts moving it at ~29 u/s far
	// exceeded that speed model and v29c stopped rendering the entity.
	// Gate behind Zone:TrilogyNewSpawnSpeedFromDB so a regression can be
	// reverted at runtime via `#reloadrules` without a rebuild.
	// ToTrilogySpeed = eqemu_speed / 40.0f (mirrors trilogy_zone.cpp:298).
	if (RuleB(Zone, TrilogyNewSpawnSpeedFromDB)) {
		sp.walkspeed = (static_cast<float>(mob->GetBaseWalkspeed()) / 40.0f) * 1.5f;
		sp.runspeed  =  static_cast<float>(mob->GetBaseRunspeed())  / 40.0f;
	} else {
		sp.walkspeed = 0.7f;
		sp.runspeed  = 1.4f;
	}
	sp.heading   = TrilogyZoneServer::ToWireHeading(mob->GetHeading());
	sp.y_pos     = TrilogyZoneServer::ToWireCoord(mob->GetY());
	sp.x_pos     = TrilogyZoneServer::ToWireCoord(mob->GetX());
	sp.z_pos     = TrilogyZoneServer::ToWireCoord(mob->GetZ() * 10.0f);
	sp.spawn_id  = static_cast<int16_t>(spawn_id);
	sp.body_type = static_cast<int16_t>(mob->GetBodyType());
	// Spawn_Struct::pet_owner_id (offset 66).  This is the path a freshly
	// summoned pet arrives on, so it is the one that decides whether the
	// client will accept /pet commands at all.  TranslateId maps the owner
	// to this client's own synthetic player_spawn_id when the owner is us,
	// which is the comparison v29c makes to decide "is this mine?".
	sp.pet_owner_id = static_cast<int16_t>(
	    TranslateId(static_cast<uint32_t>(mob->GetOwnerID())));
	if (mob->GetOwnerID() != 0) {
		LogInfo("[TrilogyZone] NewSpawn pet: spawn_id={} name=[{}] owner_entity={} wire_owner={} (self={})",
		        spawn_id, mob->GetCleanName(), mob->GetOwnerID(),
		        static_cast<uint16_t>(sp.pet_owner_id), GetPlayerSpawnId());
	}
	sp.cur_hp    = static_cast<int16_t>(mob->GetHPRatio());
	sp.GuildID   = static_cast<uint16_t>(0xFFFF); // no guild by default
	sp.race      = static_cast<int8_t>(mob->GetRace());
	sp.NPC       = 1; // regular NPC (players and Playerbots returned early above)
	// Translate EQEmu class id → Trilogy (Merchant 41→32 so the client opens the
	// shop on right-click, Banker 40→16, GM trainers 20-34→17-31).
	sp.class_    = static_cast<int8_t>(Trilogy::structs::TranslateClassToTrilogy(mob->GetClass()));
	sp.gender    = static_cast<int8_t>(mob->GetGender());
	sp.level     = static_cast<int8_t>(mob->GetLevel());
	sp.anim_type = 0x64; // standing (100 is the client's stand state: 0x4b45cb(100) stands up)
	sp.light     = static_cast<int8_t>(mob->GetEquipmentLightType());
	sp.guildrank = static_cast<int8_t>(0xFF);

	// Every race: see SendZoneSpawns' NPC case.
	sp.face = static_cast<int8_t>(TrilogyWireFace(mob));

	if (IsPlayerRace(mob->GetRace())) {
		sp.npc_armor_graphic = static_cast<int8_t>(0xFF);
		// Helm: v29c does NOT render the helm via equipment[0] for NPC=1 entities
		// even though it renders the body via the equipment[1..6] path.  Drive the
		// helm explicitly via npc_helm_graphic when helmtexture is set (1..7); fall
		// back to 0xFF so a loot-helm item's material in equipment[0] can still
		// drive the helm for NPCs whose helmtexture is left at 0 in npc_types.
		const uint8_t tex     = mob->GetTexture();
		const uint8_t helmtex = mob->GetHelmTexture();
		sp.npc_helm_graphic  = (helmtex == 0 || helmtex > 7)
		                           ? static_cast<int8_t>(0xFF)
		                           : static_cast<int8_t>(helmtex);
		// Texture fallback: when GetEquipmentMaterial(slot) returns 0 (no loot
		// equipped in that slot), substitute the NPC's body texture so the
		// whole body shows uniform armor coverage instead of partial nakedness.
		// Mirrors the bulk SendZoneSpawns path at trilogy_zone.cpp:6347-6352.
		// Playerbots return early via SendPlayerbotSpawnPermanent above, so
		// any mob reaching this branch is a regular NPC — no is_playerbot
		// check needed.
		for (int mi = 0; mi < EQ::textures::weaponPrimary; ++mi) {
			uint8_t mat = mob->GetEquipmentMaterial(static_cast<uint8_t>(mi));
			if (mat == 0) {
				const uint8_t fb = (mi == 0) ? helmtex : tex; // slot 0 = helm
				if (fb > 0 && fb < 0xFF) mat = fb;
			}
			sp.equipment[mi]   = static_cast<int8_t>(mat);
			sp.equipcolors[mi] = static_cast<int32_t>(
				Trilogy::NormalizeTintColor(mob->GetEquipmentColor(static_cast<uint8_t>(mi))));
		}
	} else {
		uint8_t tex     = mob->GetTexture();
		uint8_t helmtex = mob->GetHelmTexture();
		sp.npc_armor_graphic = (tex > 7) ? static_cast<int8_t>(0xFF) : static_cast<int8_t>(tex);
		sp.npc_helm_graphic  = (helmtex > 7) ? static_cast<int8_t>(0xFF) : static_cast<int8_t>(helmtex);
	}
	sp.equipment[EQ::textures::weaponPrimary]   = static_cast<int8_t>(TrilogyWeaponGraphic(mob, EQ::textures::weaponPrimary));
	sp.equipment[EQ::textures::weaponSecondary] = static_cast<int8_t>(TrilogyWeaponGraphic(mob, EQ::textures::weaponSecondary));
	// equipment[7]=primary, equipment[8]=secondary.  v29c has no Range visual slot
	// — bows in slotRange are NOT rendered on the player.  The server fills
	// these two slots from the primary/secondary items only, with no range
	// fallback (server-side choice); that keeps the primary
	// hand empty when the only weapon is a bow.  NPC ranger trainers render bows
	// because their loadout puts the bow into equipment[7], not because the client
	// substitutes from range.

	if (mob->IsPlayerCorpse()) {
		// GetCleanName() strips apostrophe+space from "Name's corpse" → "Namescorpse",
		// so the name is built from GetName() in the client's own corpse form,
		// "Name's_corpse".  It must keep the real apostrophe: untargeted /corpse
		// (eqgame.exe 0x4a6658) cuts each spawn name at the first '\'' and
		// compares the rest with the player's name (see BuildTrilogyCorpseName in
		// trilogy_zone.cpp).
		char raw_copy[64]{};
		strncpy(raw_copy, mob->GetName(), sizeof(raw_copy) - 1);
		EntityList::RemoveNumbers(raw_copy);
		char* apos = strchr(raw_copy, '\'');
		if (apos) {
			*apos = '\0';
			char cname[64]{};
			snprintf(cname, sizeof(cname), "%s's_corpse", raw_copy);
			strncpy(sp.name, cname, sizeof(sp.name) - 1);
		} else {
			strncpy(sp.name, mob->GetCleanName(), sizeof(sp.name) - 1);
		}
	} else {
		strncpy(sp.name, TrilogyWireName(mob), sizeof(sp.name) - 1);
	}
	strncpy(sp.Surname, mob->GetLastName(),  sizeof(sp.Surname) - 1);

	// Seed the client-known-material model BEFORE the encryption below.
	//
	// sp is a reference into `out` (see its declaration at the top of this
	// function) and EncryptNewSpawnPacket works IN PLACE, so every read of sp
	// after that call returns ciphertext.  This seed used to run after the
	// send and was therefore filling m_client_known_material with 9 random
	// bytes per spawn.
	//
	// That matters because the map is the authoritative model of what the
	// client has already rendered, and HandleWearChange SUPPRESSES any
	// WearChange whose material matches it.  Garbage seeds break it both ways:
	// the redundant WearChange bursts EQEmu emits on CompleteConnect / illusion
	// / pet summon / per-loot-slot stopped being suppressed at all (the whole
	// point of the cache), and a real equipment change was silently dropped
	// whenever the new material happened to collide with the random byte for
	// that slot -- 1-in-256 per slot, which over a session in a populated zone
	// is a handful of NPCs quietly wearing the wrong thing.
	//
	// Doing it here also means the deferred zoning branch below gets a seed,
	// which it never did: it returns before the old call site.
	//
	// Only this 4921 path was affected.  The 6121 builders in trilogy_zone.cpp
	// serialise sp into a separate buffer and compress THAT, leaving their own
	// sp plaintext, so their seed calls were always correct.
	SeedKnownMaterials(static_cast<uint16_t>(spawn_id), sp);

	// Diag: log NPC properties when broadcasting NewSpawn — correlates a fresh
	// mob arrival with the freeze trigger so we can identify what's unusual
	// about a specific named when it enters the player's view.  Uses the local
	// spawn_id for the same aliasing reason: sp.spawn_id read post-encryption
	// printed ciphertext, which is why this line used to show ids like -24912
	// and 32601 for entities whose real ids were two digits.
	LogInfo("[TrilogyDiag] 4921 NewSpawn sid={} name='{}' race={} class={} level={} gender={} texture={} helmtex={} size={} npctypeid={} player_race={}",
	        static_cast<int>(spawn_id),
	        mob->GetCleanName(),
	        static_cast<int>(mob->GetRace()),
	        static_cast<int>(mob->GetClass()),
	        static_cast<int>(mob->GetLevel()),
	        static_cast<int>(mob->GetGender()),
	        static_cast<int>(mob->GetTexture()),
	        static_cast<int>(mob->GetHelmTexture()),
	        static_cast<double>(mob->GetSize()),
	        mob->IsNPC() ? static_cast<int>(mob->CastToNPC()->GetNPCTypeID()) : -1,
	        IsPlayerRace(mob->GetRace()) ? 1 : 0);

	// CRC32 over bytes [4..168) stored in out.ns_unknown1 (bytes [0..3]).
	CRC32::SetEQChecksum(reinterpret_cast<unsigned char*>(&out), sizeof(out));

	// Encrypt in-place; 168 bytes is already a multiple of 4.
	EncryptNewSpawnPacket(reinterpret_cast<uint8_t*>(&out), static_cast<uint32_t>(sizeof(out)));

	if (m_is_zoning) {
		if (m_deferred_spawns.size() < kMaxDeferredSpawns) {
			m_deferred_spawns.emplace_back(uint16_t{0x4921},
				std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(&out),
				                     reinterpret_cast<const uint8_t*>(&out) + sizeof(out)));
			// Record now — the deferred drain in OnClientReady sends via
			// SendToSession with an opaque encrypted payload, so the ghost
			// reconcile path won't see the spawn_id at replay time.
			m_tzs->NoteKnownSpawn(m_session_key, static_cast<uint16_t>(spawn_id));
		}
		return;
	}

	m_tzs->SendToSession(m_session_key, 0x4921,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
	m_tzs->NoteKnownSpawn(m_session_key, static_cast<uint16_t>(spawn_id));

	// Explicit OP_WearChange for the helm slot — v29c does not render the helm
	// from the spawn struct's npc_helm_graphic field for player-race NPC=1
	// entities while the body is in player-equipment mode (npc_armor_graphic=
	// 0xFF + equipment[1..6]).  A follow-up WearChange for wear_slot=0 (head)
	// with the helmtexture as the slot graphic forces the helm to render
	// without disrupting the body mechanism.  Players and Playerbots returned
	// early before reaching this point (SendPlayerSpawnPermanent /
	// SendPlayerbotSpawnPermanent handle them), so any IsPlayerRace mob here
	// is a regular NPC.
	if (IsPlayerRace(mob->GetRace())) {
		// Follow-up OP_Illusion (0x9120) so v29c picks up face/race for this
		// player-race NPC.  The spawn carries the face too (sp.face), so this
		// should be redundant; it stays until faces have been checked in game
		// without it.  Target uses
		// TrilogyWireName so duplicate-named NPCs (Dervish Cutthroats etc.)
		// route the face update to the right instance via v29c's by-name
		// lookup of the raw MakeNameUnique-suffixed wire name.
		// texture is 0xFFFF (-1), the worn-armor mode, so the body
		// rendering established by the spawn struct's equipment[1..6] and
		// the helm WearChange below are not disturbed.
		uint8_t il_buf[72];
		memset(il_buf, 0, sizeof(il_buf));
		const char* wire_name = TrilogyWireName(mob);
		const size_t nlen = strlen(wire_name);
		memcpy(il_buf,      wire_name, nlen < 29 ? nlen : 29); // name @ 0
		memcpy(il_buf + 30, wire_name, nlen < 15 ? nlen : 15); // target @ 30
		il_buf[48] = 24; il_buf[49] = 0;                       // jackbauer = 24 LE
		auto put_le16 = [&](size_t off, int16_t v) {
			uint16_t u = static_cast<uint16_t>(v);
			il_buf[off]     = static_cast<uint8_t>(u);
			il_buf[off + 1] = static_cast<uint8_t>(u >> 8);
		};
		put_le16(62, static_cast<int16_t>(mob->GetRace()));
		put_le16(64, static_cast<int16_t>(mob->GetGender()));
		put_le16(66, static_cast<int16_t>(-1));                 // keep current texture
		put_le16(68, static_cast<int16_t>(TrilogyWireHelm(mob))); // never -1: see trilogy_zone.h
		put_le16(70, static_cast<int16_t>(TrilogyWireFace(mob)));
		m_tzs->SendToSession(m_session_key, 0x9120, il_buf, 72);
		SyncSizeAfterIllusion(mob);

		const uint8_t helmtex = mob->GetHelmTexture();
		if (helmtex > 0 && helmtex < 0xFF) {
			Trilogy::structs::WearChange_Struct wc{};
			wc.spawn_id     = static_cast<int32_t>(spawn_id);
			wc.wear_slot_id = 0; // head slot
			wc.slot_graphic = static_cast<int8_t>(helmtex);
			wc.sub_op       = 0;
			wc.color        = static_cast<int32_t>(
				Trilogy::NormalizeTintColor(mob->GetEquipmentColor(EQ::textures::armorHead)));
			// Update the model: the helm now reflects helmtex, not equipment[0].
			RecordKnownMaterial(static_cast<uint16_t>(spawn_id), 0, helmtex,
			                    static_cast<uint32_t>(wc.color));
			m_tzs->SendToSession(m_session_key, 0x9220,
			                     reinterpret_cast<const uint8_t*>(&wc),
			                     static_cast<uint32_t>(sizeof(wc)));
		}
	}
}

// ============================================================
// HandleDeleteSpawn — translate OP_DeleteSpawn (internal format)
// to Trilogy wire format.
// ============================================================

void TrilogyClient::HandleDeleteSpawn(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::DeleteSpawn_Struct)) return;

	const auto* ds_in = reinterpret_cast<const ::DeleteSpawn_Struct*>(app->pBuffer);
	uint16 spawn_id = static_cast<uint16>(ds_in->spawn_id);

	// Don't send delete for our own entity.
	if (spawn_id == GetID()) return;

	m_swings.Forget(spawn_id);

	Trilogy::structs::DeleteSpawn_Struct ds_out{};
	memset(&ds_out, 0, sizeof(ds_out));
	ds_out.spawn_id = static_cast<int16_t>(spawn_id);
	// ds_out.ds_unknown1 = 0

	m_tzs->SendToSession(m_session_key, 0x2b20,
	                     reinterpret_cast<const uint8_t*>(&ds_out),
	                     static_cast<uint32_t>(sizeof(ds_out)));
	m_tzs->ForgetKnownSpawn(m_session_key, static_cast<uint16_t>(spawn_id));

	// Drop any cached SpawnAppearance state for this spawn so a future
	// reuse of the id (rare but possible) starts fresh.
	m_last_appearance.erase(static_cast<uint16_t>(spawn_id));
	m_mob_update_last.erase(static_cast<uint16_t>(spawn_id));
	m_movement_anim_cache.erase(static_cast<uint16_t>(spawn_id));
	m_client_creature_look.erase(static_cast<uint16_t>(spawn_id));

	// Drop all per-slot known-material entries for this spawn — the next
	// reuse of spawn_id will need a fresh seed from its spawn struct's
	// equipment[9].  Key encoding is (spawn_id << 8) | slot, so we walk
	// and prune (range erase isn't natural on unordered_map).
	const uint32_t lo = static_cast<uint32_t>(spawn_id) << 8;
	const uint32_t hi = lo | 0xFFu;
	for (auto it = m_client_known_material.begin(); it != m_client_known_material.end(); ) {
		if (it->first >= lo && it->first <= hi) it = m_client_known_material.erase(it);
		else ++it;
	}
}

// ============================================================
// HandleIllusion — translate OP_Illusion (EQEmu internal) to the
// 72-byte v29c wire format (opcode 0x9120; client 0x496743 jt[28]) so
// the Trilogy client applies live appearance changes (face, texture,
// etc.) without requiring a full respawn.
//
// The Trilogy client identifies the target entity by NAME, not spawn_id
// (0x4b1435 on offset 0; race @62, gender @64, texture @66, helm @68, face @70).
// jackbauer (offset 48) must be 24 or the client ignores the packet.
// ============================================================

void TrilogyClient::HandleIllusion(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::Illusion_Struct)) return;

	const auto* emu = reinterpret_cast<const ::Illusion_Struct*>(app->pBuffer);

	// EQEmu's Mob::SendIllusionPacket sets emu->charname to the already-cleaned
	// name (GetCleanName).  For v29c's by-name illusion lookup to land on the
	// correct entity when duplicates exist, we need the raw MakeNameUnique-
	// suffixed name — same string the spawn struct sent.  Resolve via spawnid.
	Mob* tgt = entity_list.GetMob(static_cast<uint16>(emu->spawnid));
	const char* wire_name = tgt ? TrilogyWireName(tgt) : emu->charname;

	// Build a raw 72-byte buffer so the name can exceed the 15-char struct field
	// limit.  The Trilogy client reads the name as null-terminated from offset 0
	// (jt[28] passes the packet itself to the name lookup 0x4b1435).
	// Names up to 29 chars safely fit before the target field at offset 30.
	uint8_t out[72];
	memset(out, 0, 72);
	size_t nlen = strlen(wire_name);
	memcpy(out,      wire_name, nlen < 29 ? nlen : 29); // name at offset 0
	memcpy(out + 30, wire_name, nlen < 15 ? nlen : 15); // target at offset 30
	out[48] = 24; out[49] = 0;                               // jackbauer = 24 LE
	int16_t race = static_cast<int16_t>(emu->race);
	int16_t gender = static_cast<int16_t>(emu->gender);
	int16_t texture = static_cast<int16_t>(emu->texture);
	int16_t helm = static_cast<int16_t>(emu->helmtexture == 0xFF ? 0 : emu->helmtexture);
	const uint16_t wire_id = static_cast<uint16_t>(TranslateId(static_cast<uint32_t>(emu->spawnid)));
	if (TrilogyAppearance::ShowsWornArmor(IsPlayerRace(emu->race), static_cast<uint8_t>(emu->texture))) {
		// Worn armor: the client still has every slot from before (they are not
		// part of this packet), except the head, which any illusion overwrites.
		texture = -1;
		const uint8_t worn = tgt ? static_cast<uint8_t>(tgt->GetEquipmentMaterial(EQ::textures::armorHead)) : 0;
		const uint8_t head = TrilogyAppearance::IllusionHelm(worn, static_cast<uint8_t>(emu->helmtexture));
		helm = static_cast<int16_t>(head);
		m_client_creature_look.erase(wire_id);
		// The packet has no tint, so forget the one we knew: the next
		// WearChange for the head goes through.
		m_client_known_material.erase(static_cast<uint32_t>(wire_id) << 8);
	} else {
		m_client_creature_look.insert(wire_id);
	}
	int16_t face = static_cast<int16_t>(TrilogyAppearance::WireFace(
		IsPlayerRace(emu->race), static_cast<uint8_t>(emu->face)));
	out[62] = static_cast<uint8_t>(static_cast<uint16_t>(race));    out[63] = static_cast<uint8_t>(static_cast<uint16_t>(race)    >> 8);
	out[64] = static_cast<uint8_t>(static_cast<uint16_t>(gender));  out[65] = static_cast<uint8_t>(static_cast<uint16_t>(gender)  >> 8);
	out[66] = static_cast<uint8_t>(static_cast<uint16_t>(texture)); out[67] = static_cast<uint8_t>(static_cast<uint16_t>(texture) >> 8);
	out[68] = static_cast<uint8_t>(static_cast<uint16_t>(helm));    out[69] = static_cast<uint8_t>(static_cast<uint16_t>(helm)    >> 8);
	out[70] = static_cast<uint8_t>(static_cast<uint16_t>(face));    out[71] = static_cast<uint8_t>(static_cast<uint16_t>(face)    >> 8);

	m_tzs->SendToSession(m_session_key, 0x9120, out, 72);
	SyncSizeAfterIllusion(static_cast<uint32_t>(emu->spawnid), static_cast<uint16_t>(emu->race), emu->size);
}

// The illusion handler sets the spawn's size to -1 and lets the client fall back
// to its table, so a size 8 Champion of Innoruuk became an ordinary dark elf.
void TrilogyClient::SyncSizeAfterIllusion(Mob* mob)
{
	if (!mob) return;
	SyncSizeAfterIllusion(mob->GetID(), mob->GetRace(), mob->GetSize());
}

void TrilogyClient::SyncSizeAfterIllusion(uint32_t spawn_id, uint16_t race, float size)
{
	if (size <= 0.0f) return;

	Trilogy::structs::SpawnAppearance_Struct out{};
	out.spawn_id  = static_cast<int16_t>(TranslateId(spawn_id));
	out.type      = static_cast<int16_t>(AppearanceType::Size);
	out.parameter = TrilogyAppearance::WireSize(size);

	// Either way the client now shows this size, so the Size packet the engine
	// sends after most illusions is a replay for HandleOutgoingSpawnAppearance.
	if (m_last_appearance.size() >= kMaxAppearanceCache) {
		m_last_appearance.clear();
	}
	m_last_appearance[static_cast<uint16_t>(out.spawn_id)] = std::make_pair(out.type, out.parameter);

	if (!TrilogyAppearance::NeedsSizeAfterIllusion(race, size)) return;

	m_tzs->SendToSession(m_session_key, 0xf520,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// ============================================================
// HandleClientUpdate — OP_ClientUpdate per-mob position broadcast.
//
// Event-driven A120 path (server-side design). EQEmu's MovementManager
// fires OP_ClientUpdate frequently per moving mob (observed 100-500/sec
// aggregate in ecommons during prior testing). We throttle PER MOB to
// ~4 Hz via m_mob_update_last; combined with the 600u cull from this
// client's position, total A120 emission stays bounded by the number of
// in-view moving mobs, not by total zone NPC count.
//
// 2026-06-23: accepted updates are pushed to m_pending_mob_updates and
// drained by FlushPendingMobUpdates() once per Tick. The 25-entries-per-
// A120 batching cuts moving-mob ARQ count by ~20×, which is the right
// architectural lever against the v29c ~4870-ARQ session ceiling
// (see [[project-trilogy-resend-explosion]] lesson #2).
// ============================================================

void TrilogyClient::HandleClientUpdate(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(PlayerPositionUpdateServer_Struct)) return;
	const auto* p = reinterpret_cast<const PlayerPositionUpdateServer_Struct*>(app->pBuffer);

	const uint16_t spawn_id = p->spawn_id;
	if (spawn_id == 0) return;

	Mob* m = entity_list.GetMob(spawn_id);
	if (!m) return;

	// GetMob answers from mob_list before the corpse list, so a live entity
	// under a corpse's id hides the corpse's move.  The dead body that kept
	// its corpse's id is gone (TrilogyZoneServer::ClientEntityKey); anything
	// still showing here is another collision.
	if (!m->IsCorpse()) {
		if (Corpse* same_id = entity_list.GetCorpseByID(spawn_id)) {
			static uint32 s_said_ms = 0;
			const uint32  now_ms   = Timer::GetCurrentTime();
			if (now_ms - s_said_ms >= 1000) {
				s_said_ms = now_ms;
				LogInfo("[TrilogyCorpse] char=[{}] id={} is [{}] ({}) at ({:.0f}, {:.0f}) and corpse [{}] at ({:.0f}, {:.0f}): the move goes to the first",
				        GetCleanName(), spawn_id, m->GetName(), m->IsClient() ? "client" : "npc", m->GetX(), m->GetY(),
				        same_id->GetName(), same_id->GetX(), same_id->GetY());
			}
		}
	}

	// A corpse only moves when something moves it (Corpse::Summon -> GMMove:
	// a bot's summon, ^summoncorpse, /corpse). As a row it never showed: in the
	// Temple of Veeshan (2026-12-22) Ralban's corpse was summoned to him twice
	// and he saw it nowhere until a relog put it where the server had it. So
	// send it again, the way a relog does: delete the spawn, spawn it there.
	if (m->IsCorpse()) {
		Trilogy::structs::DeleteSpawn_Struct ds{};
		ds.spawn_id = static_cast<int16_t>(spawn_id);
		m_tzs->SendToSession(m_session_key, 0x2b20, reinterpret_cast<const uint8_t*>(&ds),
		                     static_cast<uint32_t>(sizeof(ds)));
		m_tzs->ForgetKnownSpawn(m_session_key, spawn_id);
		m_mob_update_last.erase(spawn_id);
		m_tzs->SendCorpseSpawnPermanent(m_session_key, m->CastToCorpse());
		LogInfo("[TrilogyCorpse] char=[{}] corpse=[{}] id={} moved to ({:.0f}, {:.0f}, {:.0f}): spawned again",
		        GetCleanName(), m->GetName(), spawn_id, m->GetX(), m->GetY(), m->GetZ());
		return;
	}

	// Self-echo: normally the v29c client tracks its own position locally
	// from F320 input; a server echo would rubber-band.  BUT when the server
	// takes movement authority the client has no local input to advance its
	// position, so dropping the echo leaves it frozen in place while the
	// server-side position walks away (user-visible "controls locked and
	// standing still, like stunned").
	//
	// The predicate is IsAIControlled(), NOT IsFeared().  What matters here is
	// not the gameplay effect but WHO COMPUTES THE POSITION, and that is
	// exactly what Client::AI_Start() flips: it sets pAIControlled, sends
	// SpawnAppearance(Animation=14, Freeze=102) to lock local input, and hands
	// the character to Client::AI_Process, which drives it through
	// MobMovementManager (mob_ai.cpp:698).  Every caller of Client::AI_Start
	// lands in this same trap:
	//
	//   SE_Fear   (spell_effects.cpp:940) — AI_Process runs the player to
	//             m_FearWalkTarget via RunTo (mob_ai.cpp:756).  Fixed in PR#23.
	//   SE_Charm  (spell_effects.cpp:852) — AI_Process runs the player at the
	//             charmer's target via RunTo when out of melee range
	//             (mob_ai.cpp:830), and WalkTo/RunTo/Teleport after the owner
	//             on the pet-follow branch (mob_ai.cpp:866-878).  Identical
	//             mechanism, identical symptom; this is what widening covers.
	//   LD hold   (client.cpp:3951, trilogy_zone.cpp:1451) — harmless either
	//             way, nobody is rendering, but it costs nothing to be correct
	//             if the session comes back.
	//
	// Deliberately NOT covered, because neither is AI-controlled:
	//   SE_Mez    — Mob::Mesmerize (spells.cpp:5838) sets mezzed, sends the
	//               Freeze appearance and calls StopNavigation().  It never
	//               calls AI_Start and never moves the player, so there is no
	//               position for this echo to carry.  The Freeze that locks
	//               input already forwards unconditionally through
	//               HandleOutgoingSpawnAppearance — mez works on v29c today.
	//   Knockback — Mob::DoKnockback (mob.cpp:6694) hand-builds a single
	//               OP_ClientUpdate carrying DELTAS at an unchanged position
	//               and FastQueuePackets it to self, with pAIControlled false.
	//               It would need the deltas relayed (11/11/10 bitfield, see
	//               [[project-trilogy-delta-bitfield]]), which this A120 push
	//               hardcodes to zero — routing it here would send a no-op.
	//               Moot in practice: DoKnockback has no callers anywhere in
	//               the server or the quests tree, only the Lua/Perl bindings.
	//
	// Fear (server-side design): SetFeared(true) + SendAppearance(type 14,
	// value 102) — AppearanceType::Animation + Animation::Freeze; the client
	// hands type 14 to its stand-state setter (0x4939eb → 0x4b45cb), and 102
	// is state 0x66 there — then FearMovement() ticks server-side and pushes
	// the new position, which the v29c client accepts as authoritative while
	// its controls are frozen (the freeze itself not yet confirmed in the client).
	if (m == static_cast<Mob*>(this)) {
		if (IsAIControlled()) {
			SendForcedSelfPositionUpdate(p);
		}
		return;
	}

	// Cull from this client's current position.  600u matches the old
	// SendMobHeartbeat cull and the default QueueCloseClients broadcast
	// radius (600u) — a server-side choice.
	static constexpr float kCullSq = 600.0f * 600.0f;
	const float dx = m->GetX() - GetX();
	const float dy = m->GetY() - GetY();
	const float dist_sq_client_update = dx * dx + dy * dy;
	// Diag: FV Maiden. Log EVERY outgoing OP_ClientUpdate (A120 candidate)
	// including cull outcome so we can see whether the boat's position
	// broadcasts are being culled by distance. See Zone:TrilogyBoatDiag.
	if (RuleB(Zone, TrilogyBoatDiag) && m->IsNPC() &&
	    m->CastToNPC()->GetNPCTypeID() == 84250) {
		LogInfo("[BoatDiag] HandleClientUpdate outgoing Maiden 84250: sid={} "
		        "pos=({:.1f},{:.1f},{:.1f}) player=({:.1f},{:.1f}) dist={:.1f} "
		        "moving={} anim_in={} culled={} char=[{}]",
		        spawn_id, m->GetX(), m->GetY(), m->GetZ(),
		        GetX(), GetY(),
		        std::sqrt(dist_sq_client_update),
		        m->IsMoving() ? 1 : 0,
		        static_cast<int>(p->animation),
		        (dist_sq_client_update > kCullSq) ? 1 : 0,
		        GetCleanName());
	}
	if (dist_sq_client_update > kCullSq) return;

	if (m->IsOnDeck()) return; // on a ferry: TrilogyZoneServer::SendDeckRows

	// Per-mob throttle.  EXPERIMENT 2026-06-27: dropped 2000 → 250 ms now
	// that SendMobHeartbeat skips moving NPCs entirely.  The previous
	// wobble at sub-second rates came from heartbeat firing delta=0
	// between our event-driven delta-bearing broadcasts — the alternation
	// collapsed client extrapolation back to anim_type-only every other
	// update.  With heartbeat out of the way, the event-driven path is
	// the sole source for moving NPCs, and 4 Hz updates with consistent
	// real deltas should let the client interpolate cleanly.
	//
	// Additionally: anim_type-change bypass below skips this throttle on
	// state transitions (walk→run on aggro, run→walk on disengage,
	// moving→stopped at waypoint) so the client never extrapolates with
	// a stale speed for up to a full throttle interval — that was the
	// root cause of the visible "snap forward on aggro" symptom.
	static constexpr uint64_t kMinIntervalMs = 250;
	const uint64_t now_ms = static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count());

	// Compute the wire anim_type up front so we can compare against the
	// last-cached value and bypass the throttle on transitions.
	Trilogy::structs::SpawnPositionUpdate_Struct upd{};
	upd.spawn_id = static_cast<int16_t>(TranslateId(static_cast<uint32_t>(spawn_id)));
	// Nearest, not truncated: see TrilogyZoneServer::ToWireCoord.
	upd.heading  = TrilogyZoneServer::ToWireHeading(m->GetHeading());
	upd.y_pos    = TrilogyZoneServer::ToWireCoord(m->GetY());
	upd.x_pos    = TrilogyZoneServer::ToWireCoord(m->GetX());
	upd.z_pos    = TrilogyZoneServer::GroundedWireZ(m, upd.x_pos, upd.y_pos);

	// A bot on the move: TrilogyZoneServer::SendBotMoves decides what to send,
	// from what this client is drawing.  Here only its stops go out, so note that
	// it moves (its next stop is then a change, never held by the interval below)
	// and drop a stop still waiting: a bot given a new way did not stop.
	if (m->IsBot() && p->animation != 0 && !m->turning) {
		auto& cached  = m_movement_anim_cache[static_cast<uint16_t>(spawn_id)];
		cached.anim   = TrilogyZoneServer::EncodeTrilogyAnim(m, m->CastToBot()->GetMoveSpeed());
		cached.set_ms = now_ms;
		std::erase_if(m_pending_mob_updates, [&](const auto& row) { return row.spawn_id == upd.spawn_id; });
		return;
	}

	if (m->IsMoving() || p->animation != 0) {
		upd.anim_type = TrilogyZoneServer::EncodeTrilogyAnim(m, static_cast<int>(p->animation));
	}

	// Velocity hint, computed here rather than at the encode site below so a
	// change in it can bypass the throttle alongside anim_type.  See the
	// EncodeTrilogyDelta call for why this comes from the observed client
	// rather than from p->delta_*.
	int32_t rel_dx = 0, rel_dy = 0, rel_dz = 0;
	if (m->IsClient() && m->CastToClient()->IsTrilogyClient()) {
		static_cast<TrilogyClient*>(m->CastToClient())
			->GetSelfReportedDelta(now_ms, rel_dx, rel_dy, rel_dz);
	}

	// Throttle gate — but bypass if anim_type or the velocity differs from
	// the last cached value for this spawn (state transition).  Transitions
	// need immediate delivery; the throttle is only there to cap steady-state
	// rate.  Velocity has to be in this test for the same reason anim is:
	// v29c keeps extrapolating from the last delta it received, so a jump's
	// "back to zero" update arriving a throttle interval late would have the
	// observed player still climbing after they have landed.
	//
	// Heading belongs here too (2026-12-19).  MoveToCommand fires this on
	// the first step of every path leg with the new leg's heading, and the
	// v29c client walks a spawn along its last heading until told otherwise
	// (eqgame.exe 0x4e12be).  A new leg starting within 250 ms of the last
	// send used to be swallowed by the throttle, so the client kept walking
	// the old line and was snapped sideways onto the new one later.  Two
	// wire units (~2.8°) keeps a chase's tiny re-paths inside the throttle;
	// the heartbeat's dead-reckoning gate catches what that leaves.
	//
	// Bots on the move do not come this far: TrilogyZoneServer::SendBotMoves.
	auto cache_it = m_movement_anim_cache.find(static_cast<uint16_t>(spawn_id));
	auto heading_turned = [&](int8_t prev) {
		int d = static_cast<int>(static_cast<uint8_t>(upd.heading)) -
		        static_cast<int>(static_cast<uint8_t>(prev));
		if (d >  128) d -= 256;
		if (d < -128) d += 256;
		return std::abs(d) >= 2;
	};
	const bool state_changed =
		(cache_it == m_movement_anim_cache.end()) ||
		(cache_it->second.anim != upd.anim_type) ||
		(cache_it->second.dx   != rel_dx) ||
		(cache_it->second.dy   != rel_dy) ||
		(cache_it->second.dz   != rel_dz) ||
		heading_turned(cache_it->second.heading);
	if (!state_changed) {
		auto it = m_mob_update_last.find(spawn_id);
		if (it != m_mob_update_last.end() && now_ms - it->second < kMinIntervalMs)
			return;
	}
	m_mob_update_last[spawn_id] = now_ms;

	// Stash the MovementManager-authoritative anim so the heartbeat path
	// (SendMobHeartbeat in trilogy_zone.cpp) doesn't override walking
	// patrol NPCs with "run" or running Playerbots with "walk" via its
	// IsEngaged()-based heuristic.  Cache age-bounded inside the getter.
	m_movement_anim_cache[static_cast<uint16_t>(spawn_id)] =
		MovementAnim{ upd.anim_type, now_ms, rel_dx, rel_dy, rel_dz, upd.heading };

	// Velocity hint.  The 2026-06-27 "2× FloatToEQ13" experiment that used
	// to live here was scaffolding for a scale question the client binary
	// has now answered outright: the wire value is EQ-units-per-tick × 16,
	// encoder at eqgame.exe 0x4a36b4 and decoder at 0x4a3807, and the two
	// constants are exact reciprocals (16.0 at ds:0x535638, 0.0625 at
	// ds:0x5356b4).  There is no scale left to guess at, so the guess is
	// gone with it.
	//
	// For an observed Trilogy PC we relay the velocity the moving client
	// reported for itself, verbatim.  p->delta_* cannot serve: the Trilogy
	// inbound path calls SetPosition() and never writes Mob::m_Delta, so
	// those are always zero for a v29c player.
	//
	// NOTE ON WHICH PATH RUNS.  For a v29c player observed by another v29c
	// player this branch does not fire at all — EQEmu emits OP_ClientUpdate
	// only from Mob::SentPositionPacket, which is MovementManager-driven and
	// never called for a client whose position arrives through
	// TrilogyPositionUpdate.  SendMobHeartbeat in trilogy_zone.cpp is the
	// real PC-to-PC carrier and does the same relay there; that is where the
	// jump fix actually lives.  This one covers the server-moved cases that
	// DO come through SentPositionPacket, and costs nothing when the
	// self-report is stale (a feared or charmed client is not reporting, so
	// the getter returns zero).
	//
	// An NPC gets the velocity the client walks it at.  Not part of the test
	// above: it changes with every heading unit, and would lift the throttle.
	if (m->IsNPC()) {
		TrilogyZoneServer::EncodeWalkDelta(&upd, m);
	}
	else {
		TrilogyZoneServer::EncodeTrilogyDelta(&upd, rel_dx, rel_dy, rel_dz);
	}

	// Dedup within the current Tick's flush window: if this spawn_id is
	// already queued, replace its entry in place so only the freshest state
	// hits the wire.  The 250ms per-mob throttle above caps *steady-state*
	// rate, but the state_changed bypass right below the throttle lets state
	// transitions through unthrottled — under a 70-bot follow on the move,
	// bots frequently flip walk↔run to match owner speed, so a single Tick
	// can accumulate 2-3 updates per spawn.  Dedup collapses those to one
	// with the newest position/anim/delta; queue size is bounded by the
	// count of *distinct* visible-moving mobs rather than event volume.
	//
	// Cost: linear scan of the pending vector (typical size < 100 during
	// dense raid scenes), well inside the per-Tick budget.
	for (auto& existing : m_pending_mob_updates) {
		if (existing.spawn_id == upd.spawn_id) {
			existing = upd;
			return;
		}
	}
	m_pending_mob_updates.push_back(upd);
}

// ============================================================
// FlushPendingMobUpdates — drain m_pending_mob_updates into bulk A120
// packets (one per 25 entries). Called once per Tick by
// TrilogyZoneServer::Tick. Mirrors the wire format used by
// SendMobHeartbeat: [int32 count][SpawnPositionUpdate_Struct × count].
// ============================================================
void TrilogyClient::FlushPendingMobUpdates()
{
	if (m_pending_mob_updates.empty()) return;

	// Same cap as SendMobHeartbeat: keeps the datagram under 512 B
	// (4 + 25*15 = 379) so v29c never has to reassemble a fragmented A120.
	static constexpr size_t kMaxPerPkt = 25;

	const size_t total = m_pending_mob_updates.size();
	for (size_t off = 0; off < total; off += kMaxPerPkt) {
		const size_t   batch = std::min(kMaxPerPkt, total - off);
		const uint32_t plen  = static_cast<uint32_t>(
			4 + batch * sizeof(Trilogy::structs::SpawnPositionUpdate_Struct));

		uint8_t pkt[4 + kMaxPerPkt * sizeof(Trilogy::structs::SpawnPositionUpdate_Struct)];
		int32_t n = static_cast<int32_t>(batch);
		memcpy(pkt, &n, 4);
		memcpy(pkt + 4,
		       m_pending_mob_updates.data() + off,
		       batch * sizeof(Trilogy::structs::SpawnPositionUpdate_Struct));

		// A120 unreliable: see flush_packet in SendMobHeartbeat for rationale.
		// SendApp omits dbASQ_low when !ack_req, the unreliable header shape
		// (not yet confirmed in the client); see
		// [[project-trilogy-unreliable-a120-wire-format]].
		m_tzs->SendToSession(m_session_key, 0xa120, pkt, plen, /*ack_req=*/false);

		// Tell the heartbeat what the client now has, so its dirty-flag and
		// dead-reckoning gates measure from this row instead of re-sending
		// the same position a tick later (a re-snap onto the grid).
		for (size_t i = 0; i < batch; ++i)
			m_tzs->NoteMobUpdateSent(m_session_key, &m_pending_mob_updates[off + i]);
	}

	m_pending_mob_updates.clear();
}

// ============================================================
// SendForcedSelfPositionUpdate — server → self OP_MobUpdate (0xa120).
//
// The v29c client normally owns its own position and rejects self-echoes
// (see HandleClientUpdate self-branch).  While IsAIControlled() the server
// is the movement authority instead: AI_Start freezes local controls and
// Client::AI_Process steps the character through MobMovementManager each
// AI_movement_timer tick — toward m_FearWalkTarget under SE_Fear, toward
// the charmer's target or the charmer itself under SE_Charm.  Without a
// wire push the frozen client stays visually stationary while the
// server-side position drifts — the "stunned in place" symptom.
//
// Wire opcode is A120 (OP_MobUpdate), NOT F320 (OP_ClientUpdate) — that
// distinction matters and is why the earlier F320 attempt caused wall
// clipping + jitter.  F320 to self is a hard XY position correction, so
// each push teleports the player past client-side collision.  A120 tells
// the client "this is where this mob is + what animation it's playing";
// v29c then renders the run cycle with LOCAL COLLISION APPLIED, honoring
// walls and terrain.
//
// Server-side design: ONE A120 per fear leg (the fear code calls this once
// per GetFearDestination).  The client extrapolates the animation between
// legs from heading + anim_type (0x4a3717 stores heading and an anim-derived
// speed per spawn; the extrapolation itself not yet confirmed in the client).
// That's why there is no tick heartbeat here; MoveToCommand's natural
// start / speed-change / 5s cadence provides the leg-boundary triggers.
//
// Z encoding is *10 like every other outbound Z in this layer — see the
// inline comment on upd.z_pos below.
// ============================================================
void TrilogyClient::SendForcedSelfPositionUpdate(
	const PlayerPositionUpdateServer_Struct* p)
{
	if (!p) return;

	Trilogy::structs::SpawnPositionUpdate_Struct upd{};
	upd.spawn_id      = static_cast<int16_t>(TranslateId(GetID()));
	upd.heading       = static_cast<int8_t>(static_cast<uint8_t>(GetHeading() / 2.0f));
	upd.delta_heading = 0;
	upd.y_pos         = static_cast<int16_t>(GetY());
	upd.x_pos         = static_cast<int16_t>(GetX());
	// Z encoding: *10 matches EVERY OTHER outbound Z in our Trilogy layer
	// (see trilogy_zone.cpp:3497, 7671, 7810, 7878, 8033, 9208 etc.) and
	// pairs with the inbound decode at trilogy_zone.cpp:4945 (`z_pos / 10`).
	// The client's A120 decode (0x496743 compare 0x20a1 → 0x491075 →
	// 0x4a3717) multiplies the int16 Z by 0.1 for every spawn, self included.
	// Earlier attempt at raw Z made the player "fall from sky" — decoded Z
	// landed 10× above actual.
	upd.z_pos         = static_cast<int16_t>(GetZ() * 10.0f);

	// Encode fear speed as anim_type so the client renders the run cycle
	// while extrapolating position.  EncodeTrilogyAnim converts EQEmu-speed
	// to v29c wire byte; matches how NPC updates encode running speed.
	upd.anim_type = TrilogyZoneServer::EncodeTrilogyAnim(
		this, static_cast<int>(p->animation));

	// Deltas: we send 0 (server-side choice; see trilogy_zone.cpp:395-407
	// for the analysis of /125 rounding).  0x4a3717 reads them as an
	// 11/11/10 bitfield × 0.0625, separate from heading (byte × 2) and the
	// speed it takes from anim_type (× 0.1); zero deltas leave heading × anim.
	TrilogyZoneServer::EncodeTrilogyDelta(&upd, 0, 0, 0);

	m_tzs->SendToSession(m_session_key, 0xa120,
	                     BuildSingleA120Payload(upd).data(),
	                     4 + sizeof(upd),
	                     /*ack_req=*/false);

	// Log only on transition to avoid flooding the zone log across a long
	// fear or charm.  first_push == authority just taken, or previously
	// reset by MaybeResetForcedSelfPushState.  state= names which effect
	// is driving, so one grep covers both: GetOwner() is set for the whole
	// of a charm (SE_Charm calls SetOwnerID + SetPetType(petCharmed)
	// before AI_Start) and clear under fear.
	const bool first_push      = (m_last_forced_self_push_ms == 0);
	const bool anim_transition = (upd.anim_type != m_last_forced_self_anim);
	if (first_push || anim_transition) {
		const char* state = IsFeared()  ? "fear"
		                  : GetOwner()  ? "charm"
		                  : IsLD()      ? "ld"
		                                : "ai";
		LogInfo("[TrilogyAIMove] A120 self-push state={} sid={} pos=({:.1f},{:.1f},{:.1f}) "
		        "heading={:.1f} anim={} char=[{}] first={} trans={}",
		        state,
		        upd.spawn_id, GetX(), GetY(), GetZ(), GetHeading(),
		        static_cast<int>(upd.anim_type),
		        GetCleanName(),
		        first_push ? 1 : 0, anim_transition ? 1 : 0);
	}

	m_last_forced_self_push_ms  = static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count());
	m_last_forced_self_anim = upd.anim_type;
}

// A120 wire is [int32 num_updates][SpawnPositionUpdate_Struct × N].
// For a single-mob self-push we build a 19-byte payload (4 + 15).
std::array<uint8_t, 4 + sizeof(Trilogy::structs::SpawnPositionUpdate_Struct)>
TrilogyClient::BuildSingleA120Payload(
	const Trilogy::structs::SpawnPositionUpdate_Struct& upd)
{
	std::array<uint8_t, 4 + sizeof(Trilogy::structs::SpawnPositionUpdate_Struct)> pkt{};
	int32_t n = 1;
	std::memcpy(pkt.data(),     &n,   4);
	std::memcpy(pkt.data() + 4, &upd, sizeof(upd));
	return pkt;
}

// ============================================================
// MaybeResetForcedSelfPushState — sends nothing; hooks in
// TrilogyZoneServer::Tick still call this but the one-push-per-leg design
// means there's nothing to do per-tick.  Server-authoritative position pushes
// are driven entirely by MoveToCommand's start / speed-change / 5s
// cadence via HandleClientUpdate's self-branch.  The v29c client
// extrapolates heading × anim_type between packets.  The earlier tick
// heartbeat was actively causing jitter by over-correcting.
//
// All this does is clear the log-transition state when the server hands
// movement authority back, so the next fear/charm re-logs its first push.
// The gate MUST match HandleClientUpdate's — while it read !IsFeared() it
// was true for the whole of a charm, resetting the state on every Tick, so
// every single push logged as first=1 and anim transitions never resolved.
// ============================================================
void TrilogyClient::MaybeResetForcedSelfPushState()
{
	if (!IsAIControlled()) {
		if (m_last_forced_self_push_ms != 0) {
			m_last_forced_self_push_ms = 0;
			m_last_forced_self_anim    = 0;
		}
	}
}

// ============================================================
// OnClientReady — called by TrilogyZoneServer on the client's
// first ZN_OP_ClientUpdate, signalling the 3D world is up.
// Clears the zoning flag and flushes any buffered spawn/ground
// packets that were held back during zone-in or zone-out.
// ============================================================
void TrilogyClient::OnClientReady()
{
	LogInfo("[TrilogyClient] OnClientReady: flushing {} deferred spawn(s), {} deferred player/bot spawn(s)",
	        m_deferred_spawns.size(), m_deferred_player_spawns.size());
	m_is_zoning = false;
	for (auto& [opcode, data] : m_deferred_spawns)
		m_tzs->SendToSession(m_session_key, opcode, data.data(), static_cast<uint32_t>(data.size()));
	m_deferred_spawns.clear();

	// Re-resolve each deferred Client/Bot/Playerbot entity by ID and dispatch
	// the permanent-spawn multi-packet sequence.  Entities that despawned in
	// the meantime (left the zone, died, were removed) silently skip.
	for (uint16_t sid : m_deferred_player_spawns) {
		Mob* mob = entity_list.GetMob(sid);
		if (!mob) continue;
		if (mob->IsClient()) {
			m_tzs->SendPlayerSpawnPermanent(m_session_key, mob->CastToClient());
		} else if (mob->IsBot() ||
		           (mob->IsNPC() && mob->CastToNPC()->GetNPCTypeID() ==
		                            static_cast<uint32_t>(RuleI(PlayerBots, PlayerBotId)))) {
			m_tzs->SendPlayerbotSpawnPermanent(m_session_key, mob->CastToNPC());
		}
	}
	m_deferred_player_spawns.clear();
}

// ============================================================
// Stamina bar, berserk strength, carried weight — see the header.
// ============================================================

static uint64_t EraNowMs()
{
	return static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count());
}

void TrilogyClient::InferRunMode(int8_t anim, int32_t dx, int32_t dy)
{
	if (m_run_mode_announced || GetRunMode() || IsAIControlled()) {
		return;
	}
	if (!TrilogyMotion::IsRunning(anim, dx, dy, spellbonuses.movementspeed + itembonuses.movementspeed)) {
		return;
	}
	// A swimmer's speed grows with the skill (0x4d6f06): walking or not.
	if (zone->HasWaterMap() && zone->watermap->InLiquid(glm::vec3(GetPosition()))) {
		return;
	}
	SetRunMode(true);
	LogInfo("[TrilogyZone] SetRunMode: char={} mode=run (from its speed, byte {})", GetCleanName(), static_cast<int>(anim));
}

void TrilogyClient::AddFatigue(int amount)
{
	const int old_penalty = GetFatigueStatPenalty();

	m_fatigue = std::clamp(m_fatigue + amount, 0, 100);

	if (GetFatigueStatPenalty() != old_penalty) {
		CalcBonuses();
	}
}

int TrilogyClient::GetFatigueStatPenalty() const
{
	return std::clamp(m_fatigue - GetSTA(), 0, 10);
}

void TrilogyClient::OnWeaponSwing(int16 slot_id)
{
	const EQ::ItemInstance* inst   = GetInv().GetItem(slot_id);
	const int               weight = (inst && inst->GetItem()) ? inst->GetItem()->Weight : 0;

	if (weight > 100) {
		AddFatigue(2);
	}
	else if (weight > 50 || zone->random.Int(0, weight > 25 ? 1 : 2) == 0) {
		AddFatigue(1);
	}
}

void TrilogyClient::ProcessEraTick()
{
	const bool in_water = zone->HasWaterMap() && zone->watermap->InLiquid(GetPosition());

	int tired = 0;
	if (!IsEraFed()) {
		tired++;
	}
	if (GetRunMode() && IsMoving()) {
		tired++;
	}
	if (in_water) {
		tired++;
	}

	if (GetGM()) {
		AddFatigue(-m_fatigue);
	}
	else if (tired) {
		AddFatigue(tired);
	}
	else if (m_fatigue == m_fatigue_at_last_tick) {
		AddFatigue(-10);
	}
	m_fatigue_at_last_tick = m_fatigue;

	// Whole pounds are all that monk AC and encumbrance look at
	m_carried_weight_ms = 0;
	RecalcWeight();
	if (m_carried_weight / 10 != m_applied_pounds) {
		m_applied_pounds = m_carried_weight / 10;
		CalcBonuses();
	}
}

void TrilogyClient::SetBerserk(bool is_berserk)
{
	if (is_berserk != IsBerserk()) {
		const uint8_t empty = 0;
		m_tzs->SendToSession(m_session_key, is_berserk ? 0xa921 : 0xaa21, &empty, 0);
	}

	Client::SetBerserk(is_berserk);
}

uint32 TrilogyClient::CalcCurrentWeight()
{
	const uint64_t now = EraNowMs();
	if (m_carried_weight_ms && now - m_carried_weight_ms < kEraTickMs / 2) {
		return m_carried_weight;
	}

	// General 23-30 hold bags at 251 + (slot - 23) * 10, the cursor (33) at 351
	// (HandleMoveItem).  Worn, general and cursor rows first, so every bag is
	// known before its contents.
	auto results = database.QueryDatabase(fmt::format(
		"SELECT `slotid`, `itemid` FROM `inventory` WHERE `charid` = {} "
		"AND (`slotid` BETWEEN 0 AND 33 OR `slotid` BETWEEN 251 AND 360) ORDER BY `slotid`",
		CharacterID()));
	if (!results.Success()) {
		return m_carried_weight;
	}

	std::map<int, int> lighter_percent; // by the bag's own slot
	double             total          = 0.0;
	int                purse_percent  = 0;

	for (auto row : results) {
		const int   slot = Strings::ToInt(row[0]);
		const auto* item = database.GetItem(Strings::ToUnsignedInt(row[1]));
		if (!item) {
			continue;
		}

		if (slot > EQ::invslot::slotCursor) {
			const int bag = slot >= EQ::invbag::CURSOR_BAG_BEGIN
				? EQ::invslot::slotCursor
				: EQ::invslot::GENERAL_BEGIN + (slot - EQ::invbag::GENERAL_BAGS_BEGIN) / EQ::invbag::SLOT_COUNT;
			total += item->Weight * (100 - lighter_percent[bag]) / 100.0;
			continue;
		}

		total += item->Weight;
		if (item->IsClassBag()) {
			lighter_percent[slot] = std::clamp(static_cast<int>(item->BagWR), 0, 100);
		}

		// Coin purses, three lines of ten: 17201-17210, 17211-17220, 17221-17230
		if (slot >= EQ::invslot::GENERAL_BEGIN && slot < EQ::invslot::slotCursor && item->ID > 17200 && item->ID <= 17230) {
			purse_percent = std::max(purse_percent, static_cast<int>((item->ID - 17201) % 10 + 1) * 10);
		}
	}

	const double coins = static_cast<double>(m_pp.platinum) + m_pp.gold + m_pp.silver + m_pp.copper +
		m_pp.platinum_cursor + m_pp.gold_cursor + m_pp.silver_cursor + m_pp.copper_cursor;
	total += coins / 4.0 * (100 - purse_percent) / 100.0;

	m_carried_weight    = static_cast<uint32>(std::max(0.0, total) + 0.001);
	m_carried_weight_ms = now;
	return m_carried_weight;
}

// ============================================================
// TrilogyPositionUpdate — called from TrilogyZoneServer when
// the client sends a 0xF320 ClientUpdate datagram.
//
// GMMove updates the entity position in the EQEmu world so that:
//   - NPC aggro / proximity scanning sees the correct position
//   - Titanium clients receive a mob-update broadcast
// ============================================================

void TrilogyClient::TrilogyPositionUpdate(float x, float y, float z, float heading)
{
	// Capture the prior x/y BEFORE SetPosition so the moving flag can be derived
	// from the actual delta — matching the modern Client::Handle_OP_ClientUpdate
	// (client_packet.cpp:5013).  Without this, IsMoving() stays false for the
	// entire session and every passive skill that gates on movement (swimming,
	// mob-close aggro scan cadence, etc.) never fires.
	const float prev_x = GetX();
	const float prev_y = GetY();

	// GMMove would crash inside MobMovementManager::FillCommandStruct when it
	// tries to broadcast position to clients (mob->IsBot() on TrilogyClient
	// triggers an access violation in the movement manager).
	// SetPosition + SetHeading update the mob's world position for NPC aggro
	// and proximity checks without triggering the movement manager broadcast.
	const float prev_heading = GetHeading();

	// /rewind location — mirrors Handle_OP_ClientUpdate (client_packet.cpp
	// ~L4970-4994), and like it, runs against the position from BEFORE this
	// update.  It matters well beyond /rewind: Client::SendZoneCancel moves the
	// player to m_RewindLocation (zoning.cpp ~L715).  Never tracked here, it
	// stayed at (0,0,0), so any zone request the server refused — no matching
	// zone_points row, a request for the current zone, a quest veto — moved
	// the player to (0,0,0), sent it as an approval, and saved it.
	{
		float rewind_x_diff = x - m_RewindLocation.x;
		rewind_x_diff *= rewind_x_diff;
		float rewind_y_diff = y - m_RewindLocation.y;
		rewind_y_diff *= rewind_y_diff;

		if ((rewind_x_diff > 750) || (rewind_y_diff > 750))
			m_RewindLocation = glm::vec3(m_Position);

		if ((rewind_x_diff > 5000) || (rewind_y_diff > 5000))
			m_RewindLocation = glm::vec3(x, y, z);
	}

	SetPosition(x, y, z);
	SetHeading(heading);
	SetMoving(!(x == prev_x && y == prev_y));

	// Client aggro scan cadence — mirrors Handle_OP_ClientUpdate
	// (client_packet.cpp ~L5045-5067).  That timer is the ONLY way an NPC
	// aggroes a player (Client::Process ~L614; NPC AI only scans for NPCs), and
	// it runs at the idle interval (Aggro:ClientAggroCheckIdleInterval, 6000 ms
	// here) until movement switches it to the moving one (1000 ms).  Without
	// this a running Trilogy player was checked every 6 s — well over a hundred
	// units between checks — and could run straight past KOS mobs.
	{
		const uint16 scan_idle   = RuleI(Aggro, ClientAggroCheckIdleInterval);
		const uint16 scan_moving = RuleI(Aggro, ClientAggroCheckMovingInterval);

		if (IsMoving()) {
			if (client_scan_npc_aggro_timer.GetRemainingTime() > scan_moving) {
				client_scan_npc_aggro_timer.Disable();
				client_scan_npc_aggro_timer.Start(scan_moving);
				client_scan_npc_aggro_timer.Trigger();
			}
		}
		else if (client_scan_npc_aggro_timer.GetDuration() == scan_moving) {
			client_scan_npc_aggro_timer.Disable();
			client_scan_npc_aggro_timer.Start(scan_idle);
		}
	}

	// Note a pivot so SendMobHeartbeat can raise this player's refresh rate
	// while it lasts.  Compared against the wire quantum rather than the float:
	// heading goes out as a single byte (heading / 2), so sub-quantum jitter is
	// invisible to observers and must not be allowed to hold the fast cadence
	// open indefinitely.
	if (static_cast<uint8_t>(prev_heading / 2.0f) != static_cast<uint8_t>(heading / 2.0f)) {
		NoteHeadingChanged(static_cast<uint64_t>(
			std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::steady_clock::now().time_since_epoch()).count()));
	}

	// Proximity events — mirrors modern Handle_OP_ClientUpdate
	// (client_packet.cpp:4996-5002).  Without this call, EVENT_ENTER /
	// EVENT_EXIT on NPC proximity boxes (quest::set_proximity), the area
	// EVENT_ENTER_AREA / EVENT_LEAVE_AREA path, and task-system proximity
	// objectives never observe player movement on Trilogy clients — the
	// geometry check itself is client-agnostic, it just needs the position
	// stream to reach it.  Timer + m_Proximity update match the modern block
	// exactly so first-tick behavior matches too.
	if (proximity_timer.Check()) {
		entity_list.ProcessMove(this, glm::vec3(x, y, z));
		if (RuleB(TaskSystem, EnableTaskSystem) && RuleB(TaskSystem, EnableTaskProximity))
			ProcessTaskProximities(x, y, z);
		m_Proximity = glm::vec3(x, y, z);
	}

	// Hide-break on movement — mirrors modern Handle_OP_ClientUpdate
	// (client_packet.cpp:4995-5011).  The proxy bypasses that handler entirely,
	// so without this check `hidden` / `improved_hidden` persisted across every
	// position update.  Effect: a non-sneaking rogue who pressed Hide once
	// stayed server-side hidden forever, bypassing NPC aggro until they
	// re-pressed Hide or zoned — a real stealth exploit, not just a visual gap.
	//
	// The sneak+hide combo (any class) intentionally falls through this guard:
	// `(hidden) && !sneaking` keeps hidden true when both flags are set, which
	// is the correct modern rogue mechanic.  Whether the v29c client renders
	// the player as invisible while moving is a client-side decision the
	// proxy cannot reach — but NPC aggro logic on the server reads `hidden`
	// directly, so the gameplay effect (walking past a KOS NPC undetected)
	// works regardless of what the local render shows.
	if (IsMoving() && (hidden || improved_hidden) && !sneaking) {
		hidden = false;
		improved_hidden = false;
		// Only broadcast the visibility change if the player wasn't already
		// spell-invisible — otherwise the spell would lose its invis render to
		// other observers prematurely.
		if (!invisible) {
			auto outapp = new EQApplicationPacket(
			    OP_SpawnAppearance, sizeof(::SpawnAppearance_Struct));
			auto* sa_out = reinterpret_cast<::SpawnAppearance_Struct*>(outapp->pBuffer);
			sa_out->spawn_id  = GetID();
			sa_out->type      = AppearanceType::Invisibility; // 0x03
			sa_out->parameter = 0; // visible
			entity_list.QueueClients(this, outapp, true); // ignore_self
			safe_delete(outapp);
		}
	}

	// Keep m_pp in sync so SaveCharacterData writes the current position on disconnect.
	GetPP().x       = x;
	GetPP().y       = y;
	GetPP().z       = z;
	GetPP().heading = heading;

	// Trilogy clients never receive OP_ZonePoints data, so zone-line detection
	// happens server-side per position update.
	//
	// Virtual zone lines (rectangular AABB triggers on zone_points.is_virtual=1)
	// stay on the modern EQEmu path — those are typically GM-authored
	// teleporters and coexist with EQClassic content.
	//
	// Server-side classic zoneline detection: prefer the imported-zone-line path
	// (CheckTrilogyZoneLines against trilogy_zone_line_list, imported from
	// EQClassic). When a zone has NO trilogy_zone_points entries loaded, fall
	// back to the legacy sphere+wildcard path (CheckTraditionalZonePoints
	// against zone_point_list) so Trilogy players in non-imported zones aren't
	// stranded. Coverage today is Classic/Kunark/Velious (~121 zones); other
	// zones use the sphere fallback until they're imported.
	CheckVirtualZoneLines();
	if (zone && !zone->trilogy_zone_line_list.empty()) {
		CheckTrilogyZoneLines();
	}
	else {
		CheckTraditionalZonePoints();
	}

	// Swimming skill-up + water-region transition.  Mirrors the watermap block
	// in modern Client::Handle_OP_ClientUpdate (client_packet.cpp:5159-5170) —
	// the proxy never enters that handler, so every gameplay effect that hangs
	// off the watermap (swim skill-up, breath-timer reset on entering/leaving
	// liquid, horse auto-dismount in water) was dead.
	if (zone->watermap) {
		if (zone->watermap->InLiquid(glm::vec3(GetPosition())) && IsMoving()) {
			CheckIncreaseSkill(EQ::skills::SkillSwimming, nullptr, -17);

			if (GetHorseId() && RuleB(Character, DismountWater)) {
				SetHorseId(0);
				BuffFadeByEffect(SE_SummonHorse);
			}
		}
		CheckRegionTypeChanges();
	}
}

// ============================================================
// CheckTrilogyZoneLines — server-side zone-line detection.
//
// A server-side design: the server decides when a line fires and asks the
// client to zone (it is never sent zone points). Iterates the imported
// zone->trilogy_zone_line_list and honors all three modes:
//   UseNewZoning == 0 : old-mode box detection with Z tolerance + eye-level
//                       guard + mandatory LOS.
//   UseNewZoning == 1 : X-based plane crossing with MinVert/MaxVert Z-wall.
//   UseNewZoning == 2 : Y-based plane crossing, same idea.
//
// On fire, computes the destination via the keepX/Y/Z + preloaded
// dest_CenterPoint/dest_MinVert/dest_MaxVert remap, stores it in
// m_ZoneSummonLocation, sets m_trilogy_use_eqclassic_dest so
// Handle_OP_ZoneChange takes it verbatim (no wildcard/delta math), and sends
// OP_RequestClientZoneChange. The client's OP_ZoneChange reply then flows
// through the existing HandleZoneChange -> Handle_OP_ZoneChange -> DoZoneSuccess
// chain unchanged.
//
// DB heading is stored in the 0-255 wire scale (the client doubles the wire
// heading byte, e.g. 0x4a3717); we multiply by 2 at
// fire time to convert to EQEmu's 0-512 internal scale. TrilogyClient's
// outbound heading encoders then divide by 2 back to wire for the client.
//
// Explicitly NOT done:
//   - Cross-zone FindBestZ for arrival Z (documented DEAD END in memory
//     project_trilogy_zone_transition — the departing zone process has not
//     loaded the destination zone's collision map). We pass raw target_z
//     through; destination-side SendPlayerProfile terrain-snap handles bad Z.
//   - LOS check on plane-crossing modes (only old-mode boxes check LOS).
//   - Same-zone teleport special case (not needed
//     here — firing OP_RequestClientZoneChange to the same zone id still
//     works end-to-end via the standard ZoneChange machinery).
// ============================================================
void TrilogyClient::CheckTrilogyZoneLines()
{
	// Same gate as legacy CheckTraditionalZonePoints: only fire during idle,
	// non-zoning state; don't spam OP_RequestClientZoneChange while a zoning
	// handshake is already in flight.
	if (!zone || zone_mode != ZoneUnsolicited || bZoning) {
		return;
	}
	// Server-side choice: zones without imported content get NO server-side
	// detection here. Any Trilogy player in such a zone can still zone via
	// client-autonomous OP_ZoneChange (outdoor zonelines) but nothing fires
	// from this path.
	if (zone->trilogy_zone_line_list.empty()) {
		return;
	}

	const bool zp_dbg = RuleB(Zone, TrilogyZonePointDebug);

	// Zone-in loop guard: same shape as CheckTraditionalZonePoints — suppress
	// detection until player has moved 2*guard_r from spawn (see
	// ArmTrilogyZoneInGuard for the per-line effective_r calculation).
	if (m_trilogy_zonein_guard) {
		const float gdx        = GetX() - m_trilogy_zonein_x;
		const float gdy        = GetY() - m_trilogy_zonein_y;
		const float kGuardDist = 2.0f * m_trilogy_zonein_guard_r;
		const float g_dist2    = gdx * gdx + gdy * gdy;
		if (g_dist2 < kGuardDist * kGuardDist) {
			if (zp_dbg) {
				LogInfo("[TrilogyZP DBG] guard ACTIVE (trilogy) char [{}]"
				        " | player ({:.1f},{:.1f}) spawn ({:.1f},{:.1f})"
				        " | dist={:.1f}/{:.1f}u (guard_r={:.1f})",
				        GetCleanName(), GetX(), GetY(),
				        m_trilogy_zonein_x, m_trilogy_zonein_y,
				        std::sqrt(g_dist2), kGuardDist, m_trilogy_zonein_guard_r);
			}
			return;
		}
		m_trilogy_zonein_guard = false;
		if (zp_dbg) {
			LogInfo("[TrilogyZP DBG] guard CLEARED (trilogy) char [{}]"
			        " | moved {:.1f}u from spawn (threshold {:.1f}u)",
			        GetCleanName(), std::sqrt(g_dist2), kGuardDist);
		}
	}

	// Per-tick iteration — first line that fires wins (server-side choice:
	// stop at the fire point).
	for (const auto &zln : zone->trilogy_zone_line_list) {
		bool  fired        = false;
		float dest_x       = 0.0f;
		float dest_y       = 0.0f;
		float dest_z       = 0.0f;
		float dest_heading = zln.heading * 2.0f; // wire 0-255 -> EQEmu 0-512
		const char* mode_tag = "?";

		if (zln.UseNewZoning == 0) {
			// --- OLD-MODE BOX (~96% of the imported dataset) ---
			mode_tag = "box";
			const int32 zRangeVal = zln.Zrange;
			const int32 zDiffVal  = (zln.maxZDiff == 0) ? 50000 : zln.maxZDiff;

			// Wildcard XY support — mirrors modern EQEmu's CheckTraditionalZonePoints
			// wildcard sentinel (client.cpp:9783). Rows with x == +/-999999 or
			// y == +/-999999 skip the corresponding axis in the box test.
			//
			// Primary use: fall-through zone triggers (e.g. Plane of Sky
			// row: x/y wildcard, z=-2000 -> player falling off the islands
			// zones to freporte docks once Z drops below the threshold).
			// Without wildcards, that mechanism couldn't exist in Trilogy —
			// the box test would always fail on x=999999 vs any real player X.
			//
			// The LOS check + eye-level guard are also skipped for wildcard-
			// XY rows: there's no "trigger point" to raycast from or gate
			// on (the trigger is effectively the whole Z plane). Matches
			// modern EQEmu behavior which only applies those guards to
			// non-wildcard entries.
			const bool xWild = (std::fabs(zln.x) >= 999998.0f);
			const bool yWild = (std::fabs(zln.y) >= 999998.0f);

			if (!xWild && std::fabs(GetX() - zln.x) > zRangeVal) continue;
			if (!yWild && std::fabs(GetY() - zln.y) > zRangeVal) continue;
			if (std::fabs(GetZ() - zln.z) > zDiffVal) continue;
			if (!xWild && !yWild) {
				// Eye-level guard: prevent triggering when the player's
				// head-level (+10u above their feet) is still below the
				// trigger's floor. Only meaningful for real spatial triggers.
				if ((GetZ() + 10.0f) < zln.z) continue;

				// Mandatory LOS in old-mode (server-side). Fail-open when the
				// zone's map isn't loaded (Mob::CheckLosFN returns false on
				// null zonemap in this build), so a map-less zone still
				// gets detection.
				if (zone->zonemap && !CheckLosFN(zln.x, zln.y, zln.z, 5.0f)) {
					if (zp_dbg) {
						LogInfo("[TrilogyZP DBG] trilogy box zp id={} LOS BLOCK"
						        " | player ({:.1f},{:.1f},{:.1f}) trig ({:.1f},{:.1f},{:.1f})",
						        zln.id, GetX(), GetY(), GetZ(),
						        zln.x, zln.y, zln.z);
					}
					continue;
				}
			}

			// Fire: keepX/Y/Z overrides the corresponding coord with the
			// player's current position (EQClassic content authors set these
			// only where zones' axes line up so this is a safe pass-through).
			//
			// Also treat target coord == +/-999999 as an implicit "keep" flag:
			// modern EQEmu uses that sentinel to mean "preserve this axis
			// across the crossing" (zone_points.target_x/y wildcards for
			// outdoor seamless transitions, and dungeon rows where a specific
			// axis carries over between adjacent maps). Many trilogy_zone_points
			// rows have e.g. `target_y=999999` set without also setting
			// `keepY=1` explicitly — prior to this change the engine literally
			// teleported the player to Y=999999 (bogus coord). Recognizing the
			// sentinel makes those rows self-consistent without also toggling
			// the keep flag. Sentinel threshold 999998 is well beyond any
			// legitimate EQ coord (zones range roughly ±3000).
			const bool keepX_effective = (zln.keepX == 1) || (std::fabs(zln.target_x) >= 999998.0f);
			const bool keepY_effective = (zln.keepY == 1) || (std::fabs(zln.target_y) >= 999998.0f);
			const bool keepZ_effective = (zln.keepZ == 1) || (std::fabs(zln.target_z) >= 999998.0f);
			dest_x = keepX_effective ? GetX() : zln.target_x;
			dest_y = keepY_effective ? GetY() : zln.target_y;
			dest_z = keepZ_effective ? GetZ() : zln.target_z;
			fired  = true;
		}
		else if (zln.UseNewZoning == 1) {
			// --- X-based PLANE CROSSING ---
			mode_tag = "planeX";
			const float triggerX = zln.x;
			const float zwallMin = (zln.MinVert == 0.0f) ? -999999.0f : zln.MinVert;
			const float zwallMax = (zln.MaxVert == 0.0f) ?  999999.0f : zln.MaxVert;

			bool crossed = false;
			// Two INDEPENDENT branches (>= and <=) selected by the sign of
			// triggerX (server-side design). A triggerX of exactly 0
			// satisfies both, a mild edge case kept deliberately.
			if (triggerX >= 0.0f) {
				if (GetX() >= triggerX && GetY() >= zwallMin && GetY() <= zwallMax) {
					crossed = true;
				}
			}
			if (!crossed && triggerX <= 0.0f) {
				if (GetX() <= triggerX && GetY() >= zwallMin && GetY() <= zwallMax) {
					crossed = true;
				}
			}
			if (!crossed) continue;

			// Destination X = raw target_x. Destination Y uses keepY logic:
			//   keepY == 1  -> preserve player's Y (clamped to destination Min/Max)
			//   keepY == 0  -> centerpoint-relative remap using the paired
			//                  destination line's CenterPoint/Min/Max (preloaded
			//                  at LoadTrilogyZonePoints). If the paired lookup
			//                  didn't resolve, fall back to raw target_y.
			dest_x = zln.target_x;
			float sendY;
			if (zln.keepY == 1) {
				sendY = GetY();
				if (zln.dest_resolved &&
				    zln.dest_MaxVert != 0.0f && zln.dest_MinVert != 0.0f)
				{
					if (sendY > zln.dest_MaxVert) sendY = zln.dest_MaxVert;
					if (sendY < zln.dest_MinVert) sendY = zln.dest_MinVert;
				}
			}
			else {
				if (zln.dest_resolved) {
					const float dist_from_center = GetY() - zln.CenterPoint;
					sendY = zln.dest_CenterPoint + dist_from_center;
					if (sendY > zln.dest_MaxVert) sendY = zln.dest_MaxVert;
					if (sendY < zln.dest_MinVert) sendY = zln.dest_MinVert;
				}
				else {
					sendY = zln.target_y;
				}
			}
			dest_y = sendY;
			// Z: raw target_z. Cross-zone FindBestZ is not viable here (see
			// module comment). Destination-side terrain-snap catches bad Z.
			dest_z = zln.target_z;
			fired  = true;
		}
		else if (zln.UseNewZoning == 2) {
			// --- Y-based PLANE CROSSING (X/Y roles swapped from planeX) ---
			mode_tag = "planeY";
			const float triggerY = zln.y;
			const float zwallMin = (zln.MinVert == 0.0f) ? -999999.0f : zln.MinVert;
			const float zwallMax = (zln.MaxVert == 0.0f) ?  999999.0f : zln.MaxVert;

			bool crossed = false;
			if (triggerY >= 0.0f) {
				if (GetY() >= triggerY && GetX() >= zwallMin && GetX() <= zwallMax) {
					crossed = true;
				}
			}
			if (!crossed && triggerY <= 0.0f) {
				if (GetY() <= triggerY && GetX() >= zwallMin && GetX() <= zwallMax) {
					crossed = true;
				}
			}
			if (!crossed) continue;

			dest_y = zln.target_y;
			float sendX;
			if (zln.keepX == 1) {
				sendX = GetX();
				if (zln.dest_resolved &&
				    zln.dest_MaxVert != 0.0f && zln.dest_MinVert != 0.0f)
				{
					if (sendX > zln.dest_MaxVert) sendX = zln.dest_MaxVert;
					if (sendX < zln.dest_MinVert) sendX = zln.dest_MinVert;
				}
			}
			else {
				if (zln.dest_resolved) {
					const float dist_from_center = GetX() - zln.CenterPoint;
					sendX = zln.dest_CenterPoint + dist_from_center;
					if (sendX > zln.dest_MaxVert) sendX = zln.dest_MaxVert;
					if (sendX < zln.dest_MinVert) sendX = zln.dest_MinVert;
				}
				else {
					sendX = zln.target_x;
				}
			}
			dest_x = sendX;
			dest_z = zln.target_z;
			fired  = true;
		}
		// Any UseNewZoning value outside {0, 1, 2} is data corruption; skip.

		if (!fired) continue;

		LogInfo(
			"[TrilogyZP] CheckTrilogyZoneLines FIRED: char [{}] zone [{}]"
			" | line id={} mode={} player ({:.1f},{:.1f},{:.1f})"
			" trig ({:.1f},{:.1f},{:.1f})"
			" -> dest ({:.2f},{:.2f},{:.2f},{:.1f}) target_zone={}"
			" keep [{}{}{}]",
			GetCleanName(), zone->GetShortName(),
			zln.id, mode_tag,
			GetX(), GetY(), GetZ(),
			zln.x, zln.y, zln.z,
			dest_x, dest_y, dest_z, dest_heading, zln.target_zone_id,
			zln.keepX ? 'X' : '.', zln.keepY ? 'Y' : '.', zln.keepZ ? 'Z' : '.'
		);

		// Same-zone teleporter fast path (skyshrine pads, erudin pads, guk
		// tunnels, etc.). Use OP_TeleportPC (0x4d21) with the destination
		// zone-name equal to the current zone. v29c handles this as a
		// LOCAL intra-zone teleport (no OP_ZoneChange round-trip, no zone
		// re-connect) and — crucially — accepts the destination Z
		// authoritatively.
		//
		// Prior implementation used a forced OP_ClientUpdate (0xf320) which
		// the v29c client treats as an XY-only position correction: it
		// rejected any large Z delta and kept the pre-teleport Z, causing
		// the player to fall from height when a pad crossed between the
		// upper/lower Skyshrine floors (198 <-> 378). OP_TeleportPC's
		// "hard-teleport" semantics avoid that entirely — verified via
		// same-zone #goto tests where the client landed at the specified Z
		// without any physics settle. Arm the zone-in guard so we don't
		// immediately re-trigger the arrival pad or the return pad.
		if (zln.target_zone_id == zone->GetZoneID()) {
			// Parity with ProcessMovePC's in-zone path: drop any dragged
			// corpses and move any pet along with us. Skipping either would
			// leave state behind that a normal in-zone summon/gate wouldn't.
			ClearDraggedCorpses();
			if (GetPetID() != 0) {
				if (Mob* p = GetPet()) {
					p->SetPetOrder(SPO_Follow);
					// Offset slightly so the pet doesn't stack exactly on us
					// (mirrors ProcessMovePC's `x + 15` for the same reason).
					p->GMMove(dest_x + 15.0f, dest_y, dest_z);
				}
			}

			// Update server-side position first so any concurrent handlers
			// (aggro scan, position save on subsequent tick) see the new
			// coord immediately, independent of when the client acks.
			m_Position.x = dest_x;
			m_Position.y = dest_y;
			m_Position.z = dest_z;
			SetHeading(dest_heading);
			mMovementManager->SendCommandToClients(
				this, 0.0, 0.0, 0.0, 0.0, 0, ClientRangeAny);

			// Send OP_TeleportPC with current zone's shortname. The client
			// keys off zone_name to decide "hard teleport" (same-zone) vs
			// "zone change" (different zone); passing the current zone here
			// gives us the hard-teleport path.
			const char* zname = ZoneName(static_cast<uint32_t>(zone->GetZoneID()));
			if (zname) {
				Trilogy::structs::TeleportPC_Struct tpc{};
				memset(&tpc, 0, sizeof(tpc));
				strncpy(tpc.zone, zname, sizeof(tpc.zone) - 1);
				tpc.yPos    = dest_y;
				tpc.xPos    = dest_x;
				// Same zPos==0 workaround as the OP_RequestClientZoneChange
				// translator: the v29c client sometimes picks a random
				// location for a same-zone teleport when zPos is exactly 0,
				// so nudge to 0.1.  The client's 0x4d21 handler (0x496743
				// compare 0x214d → 0x414ced) has no zPos==0 case: it applies
				// each coord below 999999 and drops a same-zone arrival onto
				// the floor under z+1 (0x41436d).  CLIENT DISAGREES: we still
				// nudge 0 to 0.1.
				tpc.zPos    = (dest_z == 0.0f) ? 0.1f : dest_z;
				tpc.heading = dest_heading;
				m_tzs->SendToSession(
					m_session_key, 0x4d21,
					reinterpret_cast<const uint8_t*>(&tpc), sizeof(tpc));
			}

			ArmTrilogyZoneInGuard(dest_x, dest_y);

			LogInfo(
				"[TrilogyZP] Same-zone teleport applied (0x4d21): char [{}]"
				" line id={} -> ({:.2f},{:.2f},{:.2f}) heading={:.1f}",
				GetCleanName(), zln.id,
				dest_x, dest_y, dest_z, dest_heading
			);

			return; // first fire wins
		}

		// Set up ZoneSolicited state. m_trilogy_use_eqclassic_dest tells
		// Handle_OP_ZoneChange to use m_ZoneSummonLocation verbatim (no
		// wildcard/delta/anti-bounce math) — the destination is already final.
		zone_mode                     = ZoneSolicited;
		zonesummon_id                 = zln.target_zone_id;
		m_ZoneSummonLocation          = glm::vec4(dest_x, dest_y, dest_z, dest_heading);
		zonesummon_ignorerestrictions = 0;
		m_trilogy_use_eqclassic_dest  = true;
		// Wide/narrow classification for downstream (DoZoneSuccess sign-encodes
		// the persisted heading; destination zone reads sign to gate the
		// wide-boundary terrain-snap + SpawnCorrect trap):
		//   UseNewZoning == 0 (old-mode box) : dungeon doors / gates / corridor
		//        mouths — dest coords are DB-authored static points landing on
		//        well-defined dungeon floors. NARROW: no terrain-snap needed,
		//        no SpawnCorrect override needed.
		//   UseNewZoning >= 1 (plane crossing): seamless outdoor transitions
		//        (commons<->ecommons, karana<->EC style). The DB target_z is a
		//        reference not a walkable Y, and destination Z at the slid
		//        arrival XY isn't known here (no cross-zone FindBestZ). WIDE
		//        so the destination-side terrain-snap fires + the SpawnCorrect
		//        trap preserves the pre-computed arrival heading.
		m_trilogy_wide_boundary       = (zln.UseNewZoning != 0);

		auto* rc_app = new EQApplicationPacket(
		    OP_RequestClientZoneChange, sizeof(RequestClientZoneChange_Struct));
		auto* rc     = reinterpret_cast<RequestClientZoneChange_Struct*>(rc_app->pBuffer);
		rc->zone_id     = zln.target_zone_id;
		rc->instance_id = 0;
		rc->x           = dest_x;
		rc->y           = dest_y;
		rc->z           = dest_z;
		rc->heading     = dest_heading;
		rc->type        = 0x01;
		FastQueuePacket(&rc_app);

		return; // first fire wins (server-side choice)
	}
}

// ============================================================
// StripSayLinks — remove SayLink markup for Trilogy clients.
//
// SayLink wire format: '\x12' + <body: EQ::constants::SAY_LINK_BODY_SIZE bytes>
//                      + <display text> + '\x12'
// Trilogy has no SayLink support — discard the opaque body and keep
// only the human-readable display text.
// ============================================================

static std::string StripSayLinks(const char* msg, size_t len)
{
	// Fast path: no SayLink delimiters present.
	if (!memchr(msg, '\x12', len))
		return std::string(msg, len);

	std::string out;
	out.reserve(len);

	for (size_t i = 0; i < len; ) {
		if (static_cast<unsigned char>(msg[i]) == 0x12) {
			++i; // skip opener \x12
			// Skip fixed-size link body.
			i += EQ::constants::SAY_LINK_BODY_SIZE;
			// Append display text until closing \x12 or end of buffer.
			while (i < len && static_cast<unsigned char>(msg[i]) != 0x12)
				out += msg[i++];
			if (i < len) ++i; // skip closer \x12
		} else {
			out += msg[i++];
		}
	}
	return out;
}

// ============================================================
// HandleOutgoingChannelMessage — OP_ChannelMessage (server → client)
//
// EQEmu internal ChannelMessage_Struct uses 64-byte name fields and
// uint32 language/chan_num.  Trilogy wire format uses smaller fields
// and int16 for both.  Translate and send opcode 0x0721.
// ============================================================

void TrilogyClient::HandleOutgoingChannelMessage(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::ChannelMessage_Struct)) return;

	const auto* cm_in = reinterpret_cast<const ::ChannelMessage_Struct*>(app->pBuffer);

	// /channel <x> off (ToggleTrilogyChannel).  Never the player's own line: a
	// shout or gsay can come back to its sender, and turning a channel off is
	// about not hearing others.
	if (cm_in->chan_num < 32 && IsTrilogyChannelOff(static_cast<uint8_t>(cm_in->chan_num)) &&
	    strncasecmp(cm_in->sender, GetName(), sizeof(cm_in->sender)) != 0) {
		return;
	}

	// Strip SayLinks from message tail before forwarding to Trilogy client.
	uint32_t msg_offset = static_cast<uint32_t>(sizeof(::ChannelMessage_Struct));
	std::string msg_str;
	if (app->size > msg_offset) {
		const char* raw = reinterpret_cast<const char*>(app->pBuffer + msg_offset);
		msg_str = StripSayLinks(raw, app->size - msg_offset);
	}
	if (msg_str.empty() || msg_str.back() != '\0') msg_str += '\0';

	uint32_t out_size = static_cast<uint32_t>(sizeof(Trilogy::structs::ChannelMessage_Struct))
	                    + static_cast<uint32_t>(msg_str.size());
	auto* buf = new uint8_t[out_size]();
	auto* cm_out = reinterpret_cast<Trilogy::structs::ChannelMessage_Struct*>(buf);

	strncpy(cm_out->targetname, cm_in->targetname, sizeof(cm_out->targetname) - 1);
	strncpy(cm_out->sender,     cm_in->sender,     sizeof(cm_out->sender)     - 1);
	cm_out->language       = static_cast<int16_t>(cm_in->language);
	cm_out->chan_num        = static_cast<int16_t>(cm_in->chan_num);
	cm_out->cm_unknown4[0] = static_cast<int8_t>(0xFF); // speaker's language skill: 0x4af87f garbles only below 100 (jt[59])
	cm_out->cm_unknown4[1] = static_cast<int8_t>(0xFF);

	memcpy(buf + sizeof(Trilogy::structs::ChannelMessage_Struct),
	       msg_str.data(), msg_str.size());

	// Paced, not sent raw.  Chan-8 used to be only real players typing, bounded
	// by RuleI(Chat, MaxMessagesBeforeKick) and by human hands.  The PlayerBot
	// chat engine removes both limits -- EntityList::EmitChannelLocal puts bot
	// /ooc and /auction on ChannelMessageSend -> 0x0721 -- and a burst of bot
	// lines is exactly the shape that caused the silent-disconnect Trigger B.
	// QueueTextPacket shares the same token bucket, ordering and stale-drop as
	// every other text opcode, which is the invariant the pacing layer exists
	// to hold.  Side effect, deliberately accepted: under overload
	// DrainPendingText discards packets older than kMaxCombatQueueAgeMs, so a
	// bot line can be dropped for a loaded client.  A dropped flavor line beats
	// a frozen client; PlayerBotChatEngine::ZoneTextPressureHigh() exists so it
	// rarely gets that far.
	QueueTextPacket(0x0721, buf, out_size);
	delete[] buf;
}

// ============================================================
// HandleOutgoingWearChange — translate EQEmu OP_WearChange (Titanium format,
// 27 bytes) to Trilogy WearChange_Struct (0x9220, 16 bytes) and send.
//
// Called whenever any mob in the zone changes its worn appearance — including
// when a Trilogy player equips/unequips (via WearChange() in the zone server)
// and when a Titanium player equips.  This ensures all Trilogy clients see
// appearance changes regardless of the source client type.
// ============================================================

void TrilogyClient::HandleOutgoingWearChange(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::WearChange_Struct)) return;

	const auto* src = reinterpret_cast<const ::WearChange_Struct*>(app->pBuffer);

	// A player's own WearChange must not be relayed back to it (ignore_sender=true).
	// Mob::WearChange() uses ignore_sender=false (default), so OP_WearChange for our own
	// appearance change comes back here.  Sending 0x9220 to the Trilogy client for its
	// own equipment change causes a feedback loop — the client re-sends 0x9220.
	if (src->spawn_id == GetID()) return;

	// WearChange policy (server-side design): emit reliably only when the
	// material actually changes from what the v29c client last rendered —
	// i.e. fire WearChange only at the point the equipment actually
	// mutates.  EQEmu's
	// philosophy is the opposite — re-broadcast current state on
	// CompleteConnect, illusion, pet summon, per-loot-slot, etc. — which
	// blasts 7-8 redundant WearChange per event through our reliable pipe
	// for zero rendering benefit (the client already has the value).
	//
	// We bridge by holding the authoritative model of the client's known
	// material per (spawn_id, slot) in m_client_known_material.  Initial
	// values are seeded at spawn-build time from sp.equipment[slot] — the
	// spawn packet IS the first WearChange in effect.  At runtime,
	// any incoming WearChange that matches the cached value is a no-op
	// replay and gets suppressed; any actual mutation is sent reliably and
	// the cache is updated.
	//
	// Lossless: a suppressed packet by definition carries the same material
	// and tint the client already rendered from the prior reliable delivery.  Visual
	// fidelity is preserved across all paths (spawn struct equipment[9],
	// per-slot mutation, unequip→0 transitions, skeleton texture variants
	// — all pass through correctly on the first change).
	const uint16_t spawn_id_w = static_cast<uint16_t>(src->spawn_id);
	const uint8_t slot       = static_cast<uint8_t>(src->wear_slot_id);
	// The client's slot 9 is the face, not a material.
	if (slot >= EQ::textures::materialCount) return;
	// Weapon slots carry model numbers, which v29c takes as one byte (see
	// TrilogyWeaponGraphic); armor slots carry materials and pass as before.
	const bool weapon_slot =
		slot == EQ::textures::weaponPrimary || slot == EQ::textures::weaponSecondary;
	const uint8_t material = weapon_slot
		? TrilogyWeaponGraphic(entity_list.GetMob(spawn_id_w), slot, src->material)
		: static_cast<uint8_t>(src->material & 0xFF);
	const uint32_t cache_key =
		(static_cast<uint32_t>(spawn_id_w) << 8) | static_cast<uint32_t>(slot);

	// Strip the 0xFF000000 "no tint" sentinel that legacy items.color carries
	// (see NormalizeTintColor).  Without this leather/chain gear renders
	// pitch-black on v29c because the client applies the RGB unconditionally.
	const uint32_t color = Trilogy::NormalizeTintColor(static_cast<uint32_t>(src->color.Color));
	const uint32_t known_color = weapon_slot ? 0 : color;

	// Under a creature texture the client ignores armor slots.
	if (!weapon_slot && m_client_creature_look.count(spawn_id_w)) return;

	auto it = m_client_known_material.find(cache_key);
	if (it != m_client_known_material.end() &&
	    it->second.material == material && it->second.color == known_color) {
		return; // client already rendered this exact look — no mutation, no emit
	}
	RecordKnownMaterial(spawn_id_w, slot, material, known_color);

	using TrilWC = Trilogy::structs::WearChange_Struct;
	TrilWC wc{};
	wc.spawn_id     = static_cast<int32_t>(src->spawn_id);
	wc.wear_slot_id = static_cast<int8_t>(src->wear_slot_id);
	wc.slot_graphic = static_cast<int8_t>(material);
	wc.sub_op       = 0;
	wc.color        = static_cast<int32_t>(color);
	wc.wc_unknown3  = 0;
	wc.flag         = 0;

	m_tzs->SendToSession(m_session_key, 0x9220,
	                     reinterpret_cast<const uint8_t*>(&wc),
	                     static_cast<uint32_t>(sizeof(wc)));
}

// ============================================================
// HandleOutgoingSpawnAppearance — translate EQEmu OP_SpawnAppearance
// (8-byte ::SpawnAppearance_Struct) to Trilogy 0xf520 (12 bytes) and send.
//
// Fires when ANY mob in the zone changes appearance state (sit/stand/anon/AFK/
// invisibility/etc.) — needed so this Trilogy client sees other players' state
// transitions. The player's own change is broadcast with ignore_self=true by
// Handle_OP_SpawnAppearance, so we don't usually echo back, but we still guard
// against feedback loops by spawn_id since the type=0x10 self-id packet uses
// spawn_id=0 and would harmlessly skip the check.
// ============================================================

void TrilogyClient::HandleOutgoingSpawnAppearance(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::SpawnAppearance_Struct)) return;
	const auto* src = reinterpret_cast<const ::SpawnAppearance_Struct*>(app->pBuffer);

	// Self-id filter: only drop Animation (sit/stand) echoes — the client
	// animates locally on the button press and a server echo would cause a
	// double-animate.  ALL other self-targeted state updates must reach the
	// v29c client, because they drive local rendering and combo logic that
	// the client cannot derive on its own:
	//
	//   Sneak (15)        — Handle_OP_Sneak QueuePacket → self.  Without
	//                       this, the v29c client never knows the server
	//                       thinks it's sneaking, so the rogue sneak+hide
	//                       combo (move while invisible) never engages —
	//                       movement locally breaks the hide render.
	//                       The client stores type 15 as the spawn's sneak
	//                       flag, self included (0x4939eb: spawn+0x9f).
	//   Invisibility (3)  — spell-invis casts broadcast to all incl. self.
	//   FlyMode (19)      — levitate self-target.
	//   Light (5), etc.   — appearance state the client needs to render.
	//
	// NOTE: no self-Animation filter here.  The server already uses
	// ignore_self=true when broadcasting player-initiated sit/stand
	// (Handle_OP_SpawnAppearance line 14890), so the player never
	// receives their own echo.  The only self-targeted Animation
	// packets that reach here are from AI_Start (Freeze=102, locks
	// controls for fear/charm/mez) and AI_Stop (Standing=100, restores
	// controls) — both must be forwarded.

	// AppearanceType::GuildShow (52) is a post-RoF "may this rank display the
	// guild name" flag with no slot in the v29c SAT enum, which stops at 30.
	// Client::SendGuildSpawnAppearance emits one alongside every guild tag
	// update, so it would otherwise reach v29c as an undefined type on every
	// join, promotion and zone-in.
	if (src->type == AppearanceType::GuildShow) return;

	// ==== Control lock / release — v29c 0xb020 ====
	//
	// v29c gates every player command on the local player's appearance byte.
	// 100 (Standing) is free; 102 (Freeze) makes the client answer "You do not
	// have control of yourself right now." (eqgame.exe 0x41d7dd, 0x41f418,
	// 0x4b33bc and 0x4d8473 all branch on `cmp BYTE PTR [mob+0xa1],0x66`).
	//
	// The LOCK half already works: Client::AI_Start (charm/fear, mob_ai.cpp:478)
	// and Mob::Mesmerize (spells.cpp:5843) both send Animation=Freeze to self
	// and it is forwarded verbatim below.  v29c also prints "You lose control of
	// yourself!" for itself off its own spell-effect processor (0x42217f, effect
	// 22 Charm / 23 Fear), so that line needs nothing from us.
	//
	// The RELEASE half does not work.  Client::AI_Stop (mob_ai.cpp:548) restores
	// Animation=Standing and announces it with MessageString(PLAYER_REGAIN), a
	// string-id with no v29c template — so the announcement is dropped, and more
	// importantly the two input-block counters the client keeps at
	// [0x6e4e44+0x94] and [+0xe5c] are never cleared.  Those are read as
	// "refuse this command" at 0x41eb6a/0x41eb76, independently of the
	// appearance byte.
	//
	// 0xb020 is the client's own release packet and does all three at once —
	// SetAppearance(Standing), print "You have control of yourself again.",
	// zero both counters.  Handler confirmed at 0x4974b8, reached from the
	// 0x200f-based dispatch table (index byte 0x49fcb8+0xa1 = 36, jump table
	// 0x49fb94).  It reads no payload at all, so we send it empty.
	//
	// Fires on ANY self Animation value other than Freeze, not just Standing.
	// AI_Stop re-sends whatever _appearance held when the charm landed, so a
	// player charmed while medding is released with Sitting (110), and a player
	// killed while charmed with Lying (115) — gating on Standing alone would
	// leave both input-blocked with no way back.  0xb020 forces Standing itself,
	// which is why it goes out AHEAD of the 0xf520 below: the real appearance
	// lands second and wins.  Sending it first also means the release survives
	// the m_last_appearance dedup swallowing that 0xf520.
	if (static_cast<uint32>(src->spawn_id) == static_cast<uint32>(GetID()) &&
	    src->type == AppearanceType::Animation) {
		if (src->parameter == Animation::Freeze) {
			m_control_lost = true;
		} else if (m_control_lost) {
			m_control_lost = false;
			LogInfo("[TrilogyDiag] B020 release control param={} char=[{}]",
			        src->parameter, GetCleanName());
			m_tzs->SendToSession(m_session_key, 0xb020, nullptr, 0);
		}
	}

	Trilogy::structs::SpawnAppearance_Struct out{};
	// Trilogy entities use the spawn_id space we hand out via TranslateId.
	out.spawn_id  = static_cast<int16_t>(TranslateId(static_cast<uint32_t>(src->spawn_id)));
	out.type      = static_cast<int16_t>(src->type);
	out.parameter = static_cast<int32_t>(src->parameter);

	// SAT_Guild_Rank carries a GUILDRANK (0 member / 1 officer / 2 leader), not
	// the RoF2-scale rank EQEmu tracks internally — the two run in opposite
	// directions, so an unconverted guild leader (EQEmu rank 1) would display
	// as an officer and a recruit (8) as a value the client has no case for.
	if (src->type == AppearanceType::GuildRank) {
		out.parameter = Trilogy::structs::TranslateGuildRankToTrilogy(
		    static_cast<uint8>(src->parameter), true);
	}

	// EQEmu cuts the fraction off a size (4.7 -> 4).  Round the real one.
	if (src->type == AppearanceType::Size) {
		Mob* sized = entity_list.GetMob(static_cast<uint16>(src->spawn_id));
		if (sized && static_cast<uint32>(sized->GetSize()) == src->parameter) {
			out.parameter = TrilogyAppearance::WireSize(sized->GetSize());
		}
	}

	// Dedup: same (spawn_id, type, parameter) as the last one we already sent
	// for this spawn is pure noise — the v29c client has already applied that
	// state.  See m_last_appearance comment in the header.
	const uint16_t key = static_cast<uint16_t>(out.spawn_id);
	const auto pv = std::make_pair(out.type, out.parameter);
	auto it = m_last_appearance.find(key);
	if (it != m_last_appearance.end() && it->second == pv) {
		LogInfo("[TrilogyDiag] F520 dedup sid={} type={} param={}",
		        out.spawn_id, out.type, out.parameter);
		return;
	}
	if (m_last_appearance.size() >= kMaxAppearanceCache) {
		m_last_appearance.clear();
	}
	m_last_appearance[key] = pv;

	LogInfo("[TrilogyDiag] F520 send sid={} type={} param={}",
	        out.spawn_id, out.type, out.parameter);

	m_tzs->SendToSession(m_session_key, 0xf520,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// ============================================================
// HandleOutgoingSpecialMesg — OP_SpecialMesg (server → client)
//
// EQEmu uses OP_SpecialMesg (Titanium wire format) for colored text.
// v29c uses opcode 0x8021 with a much simpler layout (client 0x496743
// compare 0x2180: splits the text into lines, prints each via 0x4d055e):
//   int32  msg_type  — colour: raw 0-20 or MESSAGETYPE_* (256+)
//   char   message[] — null-terminated text
//
// EQEmu OP_SpecialMesg SerializeBuffer layout (Client::Message):
//   int8  speak_mode  [0]
//   int8  journal_mode [1]
//   int8  language     [2]
//   uint32 type        [3..6]  — Chat::* color code
//   uint32 target_id   [7..10]
//   string sender      [11..]  null-terminated (empty = 1 null byte)
//   int32  x           follows sender
//   int32  y
//   int32  z
//   string message     actual text
//
// EQEmu Chat::* 256-289 and the v29c user colors share the same values.
// EQEmu Chat::* 0-20 are raw color codes and pass through unchanged.
// ============================================================

// Map EQEmu Chat::* type to a v29c OP_SpecialMesg msg_type value.
// v29c interprets msg_type both as a raw color (0-20) AND as a user-colour
// MESSAGETYPE_* (256+; 0x48d452).  EQEmu Chat::* values fall into three buckets:
//   - 0-20:    raw color codes (Chat::Yellow=15, Chat::Red=13).  Pass through;
//              v29c renders these as that color directly.
//   - 256-289: user colors (MESSAGETYPE_Say..).  Pass through; v29c holds 34 of
//              them.  Modern EQEmu types beyond that range with no v29c
//              equivalent (Chat::Experience=334, Chat::PetResponse=337) are
//              remapped through the switch.
//   - 21-255: undefined.  Fall through to the out-of-range rule below.
static uint32_t ChatTypeToTrilogyMsgType(uint32_t chat_type)
{
	// Chat::SpellFailure (289) passes through: it is 0x121, user colour 33, the
	// type the client prints its own spell failures in ("Your spell fizzles!",
	// "You miss a note, bringing your song to a close!" at 0x41f0e7, "Your
	// casting is interrupted!", "You must be standing to cast a spell").  It
	// used to go out as raw palette red 13, which ignores the player's
	// [TextColors] User_34 and is not what the client does.
	switch (chat_type) {
		case 334: return 15;  // Chat::Experience  → YELLOW (palette 15, server-side choice)
		// Chat::PetResponse (337) is a modern-only channel: v29c has no pet
		// user colour, and a pet answering an order is simply a mob talking.
		// Render it as NPC speech, which is also what the client itself does
		// with an index this far out of range (see the clamp below).
		case 337: return 256; // Chat::PetResponse → MESSAGETYPE_Say
	}
	if (chat_type <= 20u) return chat_type; // raw v29c color

	// The real bound comes from the client.
	// eqgame.exe resolves a type >= 256 as user-colour index (type - 256)
	// (0x48d452 `sub eax,0x100` → call GetUserColor) and GetUserColor at
	// 0x40bb3f CLAMPS that index:
	//
	//     cmp eax,0x21 / jg clamp / test eax,eax / jge ok / clamp: xor eax,eax
	//
	// So there are 34 user colours, 256..289 — WIDER than the 256-271 older
	// message-type headers list — and an out-of-range type is
	// NOT dropped: it renders in user colour 0, i.e. MESSAGETYPE_Say.
	//
	// This function used to assume the opposite (closed at 271, out-of-range
	// dropped) and mapped everything above it to MT_Broadcasts (269) to keep it
	// "visible".  269 is a real, distinct colour — yellow — so that turned every
	// modern-only Chat:: type yellow instead of leaving it as the plain speech
	// the client had been painting all along.  Chat::PetResponse was the loud
	// case: every /pet order answered in yellow.  Mirror the client instead.
	if (chat_type >= 256u && chat_type <= 289u) return chat_type;

	return 256u; // out of range — v29c clamps to user colour 0 (MESSAGETYPE_Say)
}

// Pluralise a race or class name for the %Bn(12) / %Bn(13) tokens.  Those tokens
// are plural in every string that uses them ("%B3(13) like you", "Don't you
// %B3(12) have your own merchants?"), and the live client pluralises them out of
// its own string tables — which v29c does not have.  The rule only has to cover
// the player race and class name sets, where the sole irregularity is the -f
// ending: "Dwarf" -> "Dwarves", "Wood Elf" -> "Wood Elves".  Everything else in
// both sets takes a plain -s.
static std::string TrilogyPluralizeName(const std::string& name)
{
	if (name.size() > 1 && (name.back() == 'f' || name.back() == 'F'))
		return name.substr(0, name.size() - 1) + "ves";

	return name + "s";
}

// Resolve a handful of common system string-ids (faction / experience / level) to
// their English templates so they can be relayed to the Trilogy client, which has
// no usable formatted-string path from us.  Arg-bearing ones (GAIN_LEVEL, FACTION_*)
// arrive via OP_FormattedMessage (%1..%9 filled from the message args); the no-arg
// XP ones arrive via OP_SimpleMessage.  Returns nullptr for string-ids we don't relay.
static const char* TrilogySystemStringTemplate(uint32_t string_id)
{
	switch (string_id) {
		case 138:   return "You gain experience!!";                                    // GAIN_XP
		case 139:   return "You gain party experience!!";                             // GAIN_GROUPXP
		case 447:   return "You have gained a level! Welcome to level %1!";           // GAIN_LEVEL
		case 469:   return "Your faction standing with %1 could not possibly get any worse.";
		case 470:   return "Your faction standing with %1 got worse.";
		case 471:   return "Your faction standing with %1 could not possibly get any better.";
		case 472:   return "Your faction standing with %1 got better.";
		// /who all with filters that match nobody.  Sent by the zone as a bare
		// MessageString when world returns a 64-byte (header-only) reply
		// (zone/worldserver.cpp:473) — no OP_WhoAllResponse is sent at all in
		// that case, so without this the search silently produces nothing.
		case 5029:  return "There are no players in EverQuest that match those who filters."; // WHOALL_NO_RESULTS
		case 5085:  return "You gained raid experience!";                             // GAIN_RAIDEXP
		case 9298:  return "You gain party experience (with a bonus)!";               // GAIN_GROUPXP_BONUS
		case 9301:  return "You gain party experience (with a penalty)!";             // GAIN_GROUPXP_PENALTY
		case 14541: return "You gain experience (with a bonus)!";                     // GAIN_XP_BONUS
		case 14542: return "You gain experience (with a penalty)!";                   // GAIN_XP_PENALTY
		// Trap skill feedback — all no-arg templates.  Without these, every
		// Disarm Traps outcome silently drops on the v29c side (success, fail,
		// out-of-range, undetected) because each path goes through
		// MessageString → OP_FormattedMessage rather than literal-text
		// Message → OP_SpecialMesg.  Sense Traps' "no trap" path uses literal
		// text and already works.
		case 305:   return "You have disarmed the trap.";                             // DISARMED_TRAP
		case 367:   return "You have not detected any traps.";                        // LDON_SENSE_TRAP2
		case 368:   return "You are too far away from that trap to affect it.";       // TRAP_TOO_FAR
		case 370:   return "You fail to disarm the detected trap.";                   // FAIL_DISARM_DETECTED_TRAP
		// Rogue-only Hide / Sneak / Evade feedback — sent by Handle_OP_Hide and
		// Handle_OP_Sneak via OP_SimpleMessage (FastQueuePacket → self).  Same
		// drop pattern as the trap strings above.  Non-Rogue classes never get
		// these so this only matters when the v29c client is a Rogue.
		case 343:   return "You have momentarily ducked away from the main combat.";  // EVADE_SUCCESS
		case 344:   return "Your attempts at ducking clear of combat fail.";          // EVADE_FAIL
		case 345:   return "You failed to hide yourself.";                            // HIDE_FAIL
		case 346:   return "You have hidden yourself from view.";                     // HIDE_SUCCESS
		case 347:   return "You are as quiet as a cat stalking its prey.";            // SNEAK_SUCCESS
		case 348:   return "You are as quiet as a herd of running elephants.";        // SNEAK_FAIL
		// Monk Mend feedback — Handle_OP_Mend MessageString paths
		// (client_packet.cpp:10449,10452,10468,10471).  Without these the
		// monk gets zero visible response on press; the HP change happens
		// silently on success / worsen.  Note: handler also silently
		// returns early when GetSkill(SkillMend)==0 (HasSkill gate), so
		// untrained monks see nothing for a separate reason — must
		// #setskill 32 N (or visit a Monk GM) first.
		case 349:   return "You magically mend your wounds and heal considerable damage."; // MEND_CRITICAL
		case 350:   return "You mend your wounds and heal some damage.";              // MEND_SUCCESS
		case 351:   return "You have worsened your wounds!";                          // MEND_WORSEN
		case 352:   return "You have failed to mend your wounds.";                    // MEND_FAIL
		// Feign Death — observer broadcast on failure (MessageCloseString from
		// Handle_OP_FeignDeath line 6542 with player name as %1).  Self gets no
		// message on success OR failure by EQ design; this only reaches NEARBY
		// v29c-connected players so they see who collapsed.
		case 1456:  return "%1 has fallen to the ground.";                            // STRING_FEIGNFAILED
		// Forage feedback — all no-arg templates fired from Client::ForageItem
		// (forage.cpp:434+) via MessageString.  Without these the v29c client
		// gets zero visible feedback on Forage success or failure (the food
		// item still lands on the cursor via the item-packet path, but the
		// success line is dropped).
		case 150:   return "You have scrounged up some fishing grubs.";               // FORAGE_GRUBS
		case 151:   return "You have scrounged up some water.";                       // FORAGE_WATER
		case 152:   return "You have scrounged up some food.";                        // FORAGE_FOOD
		case 153:   return "You have scrounged up some drink.";                       // FORAGE_DRINK
		case 154:   return "You have scrounged up something that doesn't look edible."; // FORAGE_NOEAT
		case 155:   return "You fail to locate any food nearby.";                     // FORAGE_FAILED
		case 6012:  return "Your forage mastery has enabled you to find something else!"; // FORAGE_MASTERY
		// Generic skill helpers — fire from Forage, Bind Wound and others.
		case 290:   return "Duplicate lore items are not allowed.";                   // DUP_LORE
		case 12393: return "You can not use this skill while on a mount.";            // NO_SKILL_WHILE_MOUNTED
		// Merchant / trade busy — fires from bot ^invremove (Chat::Tell) when the
		// player has an open tradeskill container or active trade window.  Without
		// this template the player gets zero feedback and assumes the command is
		// broken.
		case 1143:  return "I'm sorry, I am busy right now.";                         // MERCHANT_BUSY
		// A weapon that rolls its proc below the proc's required level
		// (Mob::TryWeaponProc).  Without these the weapon just never seems to proc.
		case 126:   return "Your will is not sufficient to command this weapon.";      // PROC_TOOLOW
		case 127:   return "Your pet's will is not sufficient to command its weapon."; // PROC_PETTOOLOW
		// Door / lockpick feedback — Doors::HandleClick paths.  All MessageString
		// calls, so without these the v29c client gets zero text on every locked /
		// picked / GM scenario (only the plain-text "This is locked..." at
		// doors.cpp:366 reaches it, and only when the player has nothing on
		// cursor).  Templates cover the GM-bypass success line, the
		// no-pick / wrong-pick / insufficient-skill rejections, and the
		// successful-lockpick confirmation.
		case 130:   return "It's locked and you're not holding the key.";             // DOORS_LOCKED
		case 131:   return "This lock cannot be picked.";                             // DOORS_CANT_PICK
		case 132:   return "You are not sufficiently skilled to pick this lock.";     // DOORS_INSUFFICIENT_SKILL
		case 133:   return "You opened the locked door with your magic GM key.";      // DOORS_GM
		case 1457:  return "You successfully picked the lock.";                       // DOORS_SUCCESSFUL_PICK
		case 7564:  return "You must have a lock pick in your inventory to do this."; // DOORS_NO_PICK
		// Disarm skill feedback — NPC::Disarm + Client::Disarm both fire
		// MessageString(Chat::Skills, DISARM_SUCCESS/FAILED).  Without these
		// the player sees no on-screen confirmation of the disarm attempt's
		// outcome (the WearChange to remove the weapon visual still works,
		// but the text feedback is dropped).
		case 12890: return "You disarmed %1!";                                        // DISARM_SUCCESS
		case 12891: return "Your attempt to disarm failed.";                          // DISARM_FAILED
		// Intimidation feedback — Mob::InstillDoubt fires NOT_SCARING on every
		// failed roll (and the formula's harsh, so most attempts produce this).
		// EQEmu has no corresponding success message (`// is there a success
		// message?` comment at special_attacks.cpp:2384); on success the NPC
		// just flees from the SpellOnTarget(229) fear cast.  Without this
		// allowlist entry the player presses Intimidation, sees the animation,
		// and gets zero text feedback whether it worked or not.
		case 164:   return "You're not scaring anyone.";                              // NOT_SCARING
		// Fishing feedback — CanFish() validation + GoFish() outcome MessageString
		// paths (forage.cpp:197-249, 355-408).  Without these the entire cast
		// cycle is silent on the v29c side: no equip-pole nag, no land/lava
		// rejection, no catch / miss / lost-bait line.  The successful catch
		// also has a %1 variant (421) used when the item is a food type.
		case 160:   return "You can't fish without a fishing pole, go buy one.";      // FISHING_NO_POLE
		case 161:   return "You need to put your fishing pole in your primary hand."; // FISHING_EQUIP_POLE
		case 162:   return "You can't fish without fishing bait, go buy some.";       // FISHING_NO_BAIT
		case 163:   return "You cast your line.";                                     // FISHING_CAST
		case 165:   return "You stop fishing and go on your way.";                    // FISHING_STOP
		case 166:   return "Trying to catch land sharks perhaps?";                    // FISHING_LAND
		case 167:   return "Trying to catch a fire elemental or something?";          // FISHING_LAVA
		case 168:   return "You didn't catch anything.";                              // FISHING_FAILED
		case 169:   return "Your fishing pole broke!";                                // FISHING_POLE_BROKE
		case 170:   return "You caught, something...";                                // FISHING_SUCCESS
		case 421:   return "You caught %1!";                                          // FISHING_SUCCESS_FISH_NAME
		case 171:   return "You spill your beer while bringing in your line.";        // FISHING_SPILL_BEER
		case 172:   return "You lost your bait!";                                     // FISHING_LOST_BAIT
		// Spell resist / fizzle / interrupt feedback — MessageString paths from
		// spells.cpp (ResistSpell, CheckFizzle, InterruptSpell).
		case 173:   return "Your spell fizzles!";                                     // SPELL_FIZZLE
		case 180:   return "You miss a note, bringing your song to a close!";         // MISS_NOTE
		case 425:   return "Your target resisted the %1 spell.";                      // TARGET_RESISTED
		case 426:   return "You resist the %1 spell!";                                // YOU_RESIST
		case 439:   return "Your spell is interrupted.";                              // INTERRUPT_SPELL
		case 1218:  return "%1's spell fizzles!";                                     // SPELL_FIZZLE_OTHER
		case 1219:  return "A missed note brings %1's song to a close!";              // MISSED_NOTE_OTHER
		case 12478: return "%1's casting is interrupted!";                             // INTERRUPT_SPELL_OTHER
		case 12686: return "Your song ends abruptly.";                                // SONG_ENDS_ABRUPTLY
		case 12687: return "Your song ends.";                                         // SONG_ENDS
		case 12688: return "%1's song ends.";                                         // SONG_ENDS_OTHER
		case 12689: return "%1's song ends abruptly.";                                // SONG_ENDS_ABRUPTLY_OTHER
		// Additional spell feedback — resist-immunity messages, insufficient mana,
		// spell-needs-target, and other common caster feedback.
		case 241:   return "Your target is immune to the stun portion of this effect."; // IMMUNE_STUN
		case 199:   return "Insufficient Mana to cast this spell!";                   // INSUFFICIENT_MANA
		case 214:   return "You must first select a target for this spell!";           // SPELL_NEED_TAR
		case 191:   return "Your target has no mana to affect.";                      // TARGET_NO_MANA
		case 108:   return "You cannot see your target.";                             // CANT_SEE_TARGET
		case 5817:  return "Your target avoided your %1 ability.";                    // PHYSICAL_RESIST_FAIL
		// Channeling / movement during casting feedback
		case 270:   return "You regain your concentration and continue your casting."; // REGAIN_AND_CONTINUE
		case 1033:  return "%1 regains concentration and continues casting.";          // OTHER_REGAIN_CAST
		// Missing reagent / spell component feedback
		case 272:   return "You are missing some required spell components.";          // MISSING_SPELL_COMP
		case 433:   return "You are missing %1.";                                     // MISSING_SPELL_COMP_ITEM
		// Tradeskill combine feedback — Object::HandleCombine + TradeskillExecute
		// fire these via MessageString.  Without these the v29c client sees nothing
		// when they press Combine: no "no recipe" line, no fail/success message,
		// no learn-recipe nag.  All routed through HandleOutgoingFormattedMessage.
		case 334:   return "You cannot combine these items in this container type!"; // TRADESKILL_NOCOMBINE
		case 336:   return "You lacked the skills to fashion the items together.";  // TRADESKILL_FAILED
		case 338:   return "You can no longer advance your skill from making this item."; // TRADESKILL_TRIVIAL
		case 339:   return "You have fashioned the items together to create something new!"; // TRADESKILL_SUCCEED
		case 3455:  return "You are missing a %1.";                                  // TRADESKILL_MISSING_ITEM
		case 3456:  return "Sorry, but you don't have everything you need for this recipe in your general inventory."; // TRADESKILL_MISSING_COMPONENTS
		case 3457:  return "You have learned the recipe %1!";                        // TRADESKILL_LEARN_RECIPE
		case 6199:  return "Combine would result in a LORE item (%1) you already possess."; // TRADESKILL_COMBINE_LORE
		// Pet responses.  v29c has no pet opcode — orders arrive as tells and are
		// dispatched into Handle_OP_PetCommands, which answers with MessageString
		// string IDs.  Without these entries the orders execute silently, which
		// reads in-game as "the pet ignored me".  The wording is a server-side
		// choice (the client has none of these pet lines) meant to match what
		// a 2001 client would have shown.
		// 554 is the carrier for every Mob::SayString call in the codebase, not
		// just pets — "%T2" holds the real string id.  See the %T pass in
		// HandleOutgoingFormattedMessage.
		case 554:   return "%1 says '%T2'";                                          // GENERIC_STRINGID_SAY
		case 438:   return "Taunting attacker, Master.";                             // PET_TAUNTING
		case 489:   return "No longer taunting attackers, Master.";                  // PET_NO_TAUNT
		case 490:   return "Taunting attackers as normal, Master.";                  // PET_DO_TAUNT
		case 488:   return "I have %1 percent of my hit points left.";               // PET_REPORT_HP
		case 1130:  return "Changing position, Master.";                             // PET_SIT_STRING
		case 1131:  return "Sorry, Master..calming down.";                           // PET_CALMING
		case 1132:  return "Following you, Master.";                                 // PET_FOLLOWING
		case 1134:  return "Guarding with my life..oh splendid one.";                // PET_GUARDINGLIFE
		case 1135:  return "As you wish, oh great one.";                             // PET_GETLOST_STRING
		case 1136:  return "My leader is %3.";                                       // PET_LEADERIS
		case 1137:  return "I follow no one.";                                       // I_FOLLOW_NOONE
		case 1133:  return "Guarding you, Master.";                                  // PET_GUARDME_STRING
		case 1138:  return "Waiting for your order to attack, Master.";              // PET_ON_HOLD
		case 1139:  return "I beg forgiveness, Master. That is not a legal target."; // NOT_LEGAL_TARGET
		case 6834:  return "Now holding, Master.  I will not start attacks until ordered."; // PET_NOW_HOLDING
		case 6847:  return "Now greater holding master.  I will only attack something new if ordered."; // PET_GHOLD_ON_MSG
		case 6854:  return "Now regrouping, master.";                                // PET_ON_REGROUPING
		case 6855:  return "No longer regrouping, master.";                          // PET_OFF_REGROUPING
		// Combat taunt — a pet (or any mob) landing a taunt, distinct from the
		// /pet taunt toggle above.  This is what surfaced as a bare "1095".
		case 1095:  return "I'll teach you to interfere with me %3.";                // SUCCESSFUL_TAUNT
		case 5811:  return "You have failed to taunt your target.";                  // FAILED_TAUNT
		// /split and /consent feedback.  Both commands worked before these were
		// added — the coin moved and the consent was recorded — but every
		// success AND failure message resolved to nothing, so in-game both read
		// as "the command did nothing at all".
		case 389:   return "The corpse is too far away to summon.";                   // CORPSE_TOO_FAR
		case 390:   return "You do not have consent to summon that corpse.";          // CONSENT_DENIED
		case 397:   return "Not a valid consent name.";                               // CONSENT_INVALID_NAME
		case 398:   return "You cannot consent NPC's.";                               // CONSENT_NPC
		case 399:   return "You cannot consent yourself.";                           // CONSENT_YOURSELF
		case 400:   return "You must wait 2 seconds between consents.";               // CONSENT_WAIT
		case 511:   return "%1 shares money with the group.";                         // SHARE_MONEY
		case 12071: return "You receive %1 as your split.";                           // YOU_RECEIVE_AS_SPLIT
		case 12328: return "You are not in a group! Keep it all.";                    // SPLIT_NO_GROUP
		case 13112: return "There is not enough to split, keep it.";                  // SPLIT_FAIL
		// Remaining Mob::SayString users in the zone code: quest item return and
		// the merchant families.  Every one of these arrives as a NESTED id under
		// GENERIC_STRINGID_SAY (554), so a gap does not go quiet — it renders as a
		// bare number in the player's chat ("a merchant says '1148'").  The three
		// merchant families are each picked with zone->random.Int() over a RANGE
		// (client_process.cpp:1015, client_packet.cpp:2175/14740, client.cpp:8116/
		// 8158/8163), so a partially-filled range shows the number on a dice roll
		// and hides the bug the rest of the time.  Keep each range COMPLETE.
		case 1105:  return "I have no need for this %3, you can have it back.";      // TRADE_BACK
		// Merchant refusal — race (WONT_SELL_RACE1-4, client.cpp:8136 non-sequential).
		case 1154:  return "I don't like to speak to %B3(12) much less sell to them!"; // WONT_SELL_RACE1
		case 1161:  return "It's not enough that you %B3(12) have ruined your own land. Now get lost!"; // WONT_SELL_RACE2
		case 1162:  return "I have something here that %B3(12) use..let me see...it's the EXIT, now get LOST!"; // WONT_SELL_RACE3
		case 1163:  return "Don't you %B3(12) have your own merchants?  Whatever, I'm not selling anything to you!"; // WONT_SELL_RACE4
		// Merchant refusal — class (WONT_SELL_CLASS1-5, client.cpp:8158).
		case 1155:  return "It's %B3(13) like you that are ruining the continent...get OUT!"; // WONT_SELL_CLASS1
		case 1156:  return "Isn't there some kind of ordinance against %B3(13) crawling out from under their rocks?"; // WONT_SELL_CLASS2
		case 1157:  return "%B3(13) like you don't have any place in my shop..now make way for welcome customers."; // WONT_SELL_CLASS3
		case 1158:  return "I thought scumbag %B3(13) like you just stole whatever they need.  Now GET OUT!"; // WONT_SELL_CLASS4
		case 1159:  return "I don't have anything to do with %B3(13)..move along.";   // WONT_SELL_CLASS5
		// Merchant refusal — illusioned into a non-player race (WONT_SELL_NONSTDRACE1-3,
		// client.cpp:8121).  No %B token: the client is not a player race here.
		case 1160:  return "I don't have anything to do with your little gang..move along."; // WONT_SELL_NONSTDRACE1
		case 1164:  return "Members of your little \"club\" have ruined things around here..get lost!"; // WONT_SELL_NONSTDRACE2
		case 1165:  return "I don't have anything to do with your damned club..move along."; // WONT_SELL_NONSTDRACE3
		// Merchant refusal — deity / deeds (WONT_SELL_DEEDS1-6, client.cpp:8116+8163).
		case 1166:  return "Creatures like you make me sick..the things you do..get out of here Pagan!"; // WONT_SELL_DEEDS1
		case 1167:  return "After all the things you've done..the things you believe in..leave my shop!"; // WONT_SELL_DEEDS2
		case 1168:  return "Actions speak louder than beliefs, and I despise both your actions and all you believe in."; // WONT_SELL_DEEDS3
		case 1169:  return "Get out of here now!";                                   // WONT_SELL_DEEDS4
		case 1170:  return "I am tolerant by nature..but infidels like you push me past my limit..get out!"; // WONT_SELL_DEEDS5
		case 1171:  return "I cannot abide you or your actions against all that is right..BE GONE!"; // WONT_SELL_DEEDS6
		// Merchant greeting — fires from BulkSendMerchantInventory (client_process.cpp
		// :1015) every time the shop window opens on a merchant that rolled a "handy
		// item".  Note this call site hands GENERIC_STRINGID_SAY to MessageString
		// DIRECTLY rather than going through Mob::SayString, which is why the PR#36
		// sweep (a grep for "SayString(") never saw it and the greeting has never
		// once rendered on v29c.  %3 = player name, %4 = the handy item.
		case 1144:  return "Welcome to my shop, %3.";                                // MERCHANT_GREETING
		case 1145:  return "Hello there %3, how about a nice %4?";                   // MERCHANT_HANDY_ITEM1
		case 1146:  return "Greetings %3. You look like you could use a %4.";        // MERCHANT_HANDY_ITEM2
		case 1147:  return "Hi there %3, just browsing?  Have you seen the %4 I just got in?"; // MERCHANT_HANDY_ITEM3
		case 1148:  return "Welcome to my shop %3, you would probably find a %4 handy."; // MERCHANT_HANDY_ITEM4
		// Merchant already has a customer (MERCHANT_CLOSED_ONE-THREE, random range).
		case 1199:  return "I don't have time for that now.";                        // MERCHANT_CLOSED_ONE
		case 1200:  return "Can't you see I'm doing something here?";                // MERCHANT_CLOSED_TWO
		case 1201:  return "I am not open for business right now.";                  // MERCHANT_CLOSED_THREE
		// These two are the only pet lines whose live template frames the pet as
		// telling you something rather than saying it ("%1 tells you, '...'").
		// On v29c the pet is an NPC standing next to you, so it talks like one —
		// every order gets the same "<Pet> says '...'" shape as the SayString
		// responses above, rather than switching voice depending on the order.
		case 5501:  return "%1 says 'Attacking %2 Master.'";                         // PET_ATTACKING
		case 555:   return "%1 says 'I am unable to wake %2, Master.'";              // CANNOT_WAKE
		case 9263:  return "No longer focusing on one target, Master.";              // PET_NOT_FOCUSING
		case 9264:  return "Not casting spells, Master.";                            // PET_NOT_CASTING
		// Duels.  v29c prints every message a duel PARTICIPANT sees from its own
		// string table, driven by the packets in TrilogyZoneServer::HandleDuelCommand
		// — these six are the ones EQEmu answers with as a string id instead, and
		// there is no overlap with what the client prints for itself:
		//   1383/1384/1385 are the server's own busy/refusal notices, sent by
		//     Handle_OP_RequestDuel to a challenger whose target cannot duel, and
		//     by Handle_OP_DuelDecline when a NON-Trilogy player declines (a
		//     Trilogy decline is relayed as a 0xd020 packet instead, so this
		//     wording only ever appears on the cross-client path).
		//   13251 is the refusal you get for challenging while already dueling.
		//   1088/1408 are EntityList::DuelMessage, which announces the result to
		//     every OBSERVER — winner and loser are explicitly excluded there, and
		//     the winner's client prints its own line locally.
		// Wording matches the v29c strings byte for byte (eqgame.exe 0x560064,
		// 0x560030, 0x560004, 0x56ac10, 0x55f96c) so a Trilogy player and a
		// Titanium player watching the same duel read the same sentence.
		case 1383:  return "%1 has declined your challenge to duel to the death.";   // DUEL_DECLINE
		case 1384:  return "%1 has already accepted a duel with someone else.";      // DUEL_ACCEPTED
		case 1385:  return "%1 is considering a duel with someone else.";            // DUEL_CONSIDERING
		case 13251: return "You have already accepted a duel with someone else cowardly dog."; // DUEL_INPROGRESS
		case 1088:  return "%1 has defeated %2 in a duel to the death!";             // DUEL_FINISHED
		case 1408:  return "%1 has defeated %2 in a duel to the death! %3 has fled like a cowardly dog!"; // DUEL_FLED
		// The PVP toggle's own confirmation.  Client::SetPVP answers with this
		// string id but with a literal Message() when switching back off, so
		// without the entry "#pvp on" was silent and "#pvp off" was not.
		// Wording matches the v29c string table.
		case 552:   return "You are now player kill and follow the ways of Discord."; // PVP_ON
		default:    return nullptr;
	}
}

// Pet responses that reach us as a plain string id instead of through
// Mob::SayString — they are built by Client::MessageString in
// Handle_OP_PetCommands, so nothing prefixes the speaker the way the
// GENERIC_STRINGID_SAY (554) template "%1 says '%T2'" does.  Without a name
// they arrive as a disembodied sentence ("Taunting attacker, Master.") with no
// clue which mob said it.
static bool IsPetSpeechNeedingSpeaker(uint32_t string_id)
{
	switch (string_id) {
		case 438:  // PET_TAUNTING
		case 488:  // PET_REPORT_HP
		case 489:  // PET_NO_TAUNT
		case 490:  // PET_DO_TAUNT
		case 9263: // PET_NOT_FOCUSING
		case 9264: // PET_NOT_CASTING
			return true;
		default:
			return false;
	}
}

// Every string id that is the PET talking, whether or not we have to supply the
// speaker.  555 and 5501 already carry "%1" (the pet's name) in their template.
// All of them render on MESSAGETYPE_Say so a pet answering an order reads
// exactly like any other NPC speaking, regardless of which modern Chat::
// channel the shared pet code happened to pick for that particular order.
static bool IsPetSpeech(uint32_t string_id)
{
	return IsPetSpeechNeedingSpeaker(string_id) ||
	       string_id == 555 ||  // CANNOT_WAKE
	       string_id == 5501;   // PET_ATTACKING
}

void TrilogyClient::HandleOutgoingSpecialMesg(const EQApplicationPacket* app)
{
	if (!app || app->size < 25) return;

	const uint8_t* buf  = app->pBuffer;
	uint32_t       size = app->size;

	// Extract EQEmu Chat::* type at offset 3 (after 3 int8 header bytes).
	uint32_t eqemu_type = *reinterpret_cast<const uint32_t*>(buf + 3);

	// Skip speak_mode(1) + journal_mode(1) + language(1) + type(4) + target_id(4) = 11 bytes.
	uint32_t o = 11;

	// Skip null-terminated sender string.
	while (o < size && buf[o] != 0) ++o;
	++o; // consume null
	if (o + 12 >= size) return; // need x(4)+y(4)+z(4) + at least 1 message byte

	// Skip x(4) + y(4) + z(4).
	o += 12;
	if (o >= size) return;

	std::string msg_str = StripSayLinks(reinterpret_cast<const char*>(buf + o), size - o);
	if (msg_str.empty() || msg_str.back() != '\0') msg_str += '\0';

	// Build v29c OP_SpecialMesg (0x8021): int32 msg_type + message[] (0x496743 compare 0x2180).
	uint32_t out_size = 4 + static_cast<uint32_t>(msg_str.size());
	auto* out = new uint8_t[out_size]();
	*reinterpret_cast<uint32_t*>(out) = ChatTypeToTrilogyMsgType(eqemu_type);
	memcpy(out + 4, msg_str.data(), msg_str.size());

	QueueTextPacket(0x8021, out, out_size);
	delete[] out;
}

// ============================================================
// HandleOutgoingFormattedMessage — OP_FormattedMessage (server → client)
//
// EQEmu uses OP_FormattedMessage for NPC speech (say/shout) and many
// system messages.  The packet carries a string_id (resolved client-side
// from eqstr_us.txt) plus null-terminated parameter strings.
//
// Trilogy has no OP_FormattedMessage equivalent.  For the NPC speech /
// emote string IDs we know the parameter layout (param0=speaker, param1=text)
// and re-encode them as OP_SpecialMesg (0x8021) with a pre-formatted line and
// the matching MESSAGETYPE_* color so the client renders them properly.
//   GENERIC_SAY   (1032, "%1 says '%2'")   → MESSAGETYPE_Say   (256)
//   GENERIC_SHOUT (1034, "%1 shouts '%2'") → MESSAGETYPE_Shout (262)
//   GENERIC_EMOTE (1036, "%1 %2")          → MESSAGETYPE_Say   (256)  (color match)
// All other string IDs are silently dropped.
// ============================================================

void TrilogyClient::HandleOutgoingFormattedMessage(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(FormattedMessage_Struct)) return;

	const auto* fm = reinterpret_cast<const FormattedMessage_Struct*>(app->pBuffer);

	// Nobody else's fizzle or missed note.  The client rolls its own fizzle
	// (0x41f0e7), prints it to its player in 0x121 and returns before anything
	// is sent, so in 2001 no one ever saw another caster fizzle or miss a note.
	// Mob::DoCastSpell's SPELL_FIZZLE_OTHER / MISSED_NOTE_OTHER is later-era
	// text: every bot's fizzle and missed note came out red here (2026-12-22).
	if (IsTrilogyFizzleOtherString(fm->string_id)) return;

	const char* base      = fm->message;
	uint32_t    remaining = app->size - static_cast<uint32_t>(sizeof(FormattedMessage_Struct));
	if (remaining < 2) return;

	// param0 = first null-terminated parameter string
	const char* param0 = base;
	size_t      p0len  = strnlen(param0, remaining);

	// Loot messages: string_id 467 ("--You have looted a %1--"), param0 = item link.
	// string_id 466 ("-- %1 has looted a %2--"), param0 = player name, param1 = item link.
	if (fm->string_id == LOOTED_MESSAGE) {
		std::string item_name = StripSayLinks(param0, static_cast<uint32_t>(p0len));
		while (!item_name.empty() && item_name.back() == '\0') item_name.pop_back();
		std::string msg = fmt::format("--You have looted a {}--", item_name);
		msg += '\0';
		uint32_t out_size = 4 + static_cast<uint32_t>(msg.size());
		auto* out = new uint8_t[out_size]();
		*reinterpret_cast<uint32_t*>(out) = 4u; // DARK_BLUE — Trilogy MessageFormat color
		memcpy(out + 4, msg.data(), msg.size());
		QueueTextPacket(0x8021, out, out_size);
		delete[] out;
		return;
	}

	if (fm->string_id == OTHER_LOOTED_MESSAGE && p0len < remaining) {
		const char* param1  = base + p0len + 1;
		uint32_t    p1rem   = remaining - static_cast<uint32_t>(p0len + 1);
		std::string item_name = StripSayLinks(param1, p1rem);
		while (!item_name.empty() && item_name.back() == '\0') item_name.pop_back();
		std::string player_name(param0, p0len);
		std::string msg = fmt::format("--{} has looted a {}--", player_name, item_name);
		msg += '\0';
		uint32_t out_size = 4 + static_cast<uint32_t>(msg.size());
		auto* out = new uint8_t[out_size]();
		*reinterpret_cast<uint32_t*>(out) = 4u; // DARK_BLUE — Trilogy MessageFormat color
		memcpy(out + 4, msg.data(), msg.size());
		QueueTextPacket(0x8021, out, out_size);
		delete[] out;
		return;
	}

	// Faction / experience / level system messages: resolve the template and relay
	// as OP_SpecialMesg (verbatim) — the same path that works for the #dev menu /
	// combat records.  %1..%9 are filled from the null-separated message args.
	const char* tmpl = TrilogySystemStringTemplate(fm->string_id);
	if (tmpl) {
		// Resist string IDs: flush deferred OP_CastOn with "not landed" so the
		// v29c client plays the spell animation without adding a buff icon.
		// 425 = TARGET_RESISTED, 426 = YOU_RESIST, 5817 = PHYSICAL_RESIST_FAIL
		if (fm->string_id == 425 || fm->string_id == 426 || fm->string_id == 5817) {
			FlushPendingCastOn(false);

			// Self-cast: suppress the redundant caster-perspective message.
			// The player already sees YOU_RESIST (426); TARGET_RESISTED (425)
			// is the first message that arrives and makes it look like a duplicate.
			if (fm->string_id == 425 && m_last_caston_was_self_resist)
				return;
		}

		// Gather up to 9 null-separated args.
		std::vector<std::string> args;
		const char* p   = base;
		uint32_t    rem = remaining;
		while (rem > 0 && args.size() < 9) {
			size_t l = strnlen(p, rem);
			args.emplace_back(p, l);
			if (l >= rem) break;
			p   += l + 1;
			rem -= static_cast<uint32_t>(l + 1);
		}

		std::string out_text = StripSayLinks(tmpl, strlen(tmpl));


		// %Tn — nested string id.  Every Mob::SayString overload (mob.cpp:5126,
		// 5148, 5170, 5187) sends GENERIC_STRINGID_SAY (554, "%1 says '%T2'")
		// with the REAL string id passed as a text argument rather than as the
		// message id.  The %T marker means "this argument is itself a string id
		// — resolve it".  Without this pass the outer template resolves and the
		// inner one renders as a bare number, or the whole message is dropped.
		//
		// Resolve %Tn BEFORE the plain %n pass, because a nested template may
		// itself contain %n tokens that index the SAME argument array — that is
		// exactly how PET_LEADERIS ("My leader is %3.") reaches its argument.
		for (size_t i = 0; i < args.size(); ++i) {
			const std::string token = "%T" + std::to_string(i + 1);
			size_t pos = out_text.find(token);
			if (pos == std::string::npos) continue;

			const uint32_t nested_id  = static_cast<uint32_t>(Strings::ToInt(args[i]));
			const char*    nested_tmpl = nested_id ? TrilogySystemStringTemplate(nested_id) : nullptr;

			// Fall back to the raw argument rather than dropping the line: an
			// unmapped id then shows up in-game as a visible number instead of
			// silently vanishing, which is how missing entries stayed invisible.
			std::string replacement = nested_tmpl
			                        ? StripSayLinks(nested_tmpl, strlen(nested_tmpl))
			                        : args[i];
			if (!nested_tmpl) {
				LogInfo("[TrilogyClient] FormattedMessage: unmapped nested string_id={} "
				        "(outer={}) - add it to TrilogySystemStringTemplate",
				        nested_id, fm->string_id);
			}
			for (; (pos = out_text.find(token)) != std::string::npos; )
				out_text.replace(pos, token.size(), replacement);
		}

		// %Bn(table) — "argument n is a numeric id; render it as the PLURAL NAME
		// from client string table `table`" (12 = race, 13 = class).  The live
		// client owns those tables; v29c has no string table of any kind — the
		// binary contains neither a "%1..%9" template nor any of these strings —
		// so the lookup has to happen here.  Without it the merchant's refusal
		// reads "It's 7 like you that are ruining the continent...get OUT!",
		// substituting the raw class id for "Monks", which is the same bare-number
		// symptom a missing template gives.  Only the WONT_SELL_RACE /
		// WONT_SELL_CLASS families use these tokens (client.cpp:8136/8158, which
		// pass the id as itoa(GetRace()) / itoa(GetClass())).
		//
		// Runs AFTER the %Tn pass — the token lives inside the nested template,
		// not the outer one — and BEFORE the plain %n pass.  Order is not merely
		// cosmetic: "%B3(13)" does not contain the substring "%3" (the '%' is
		// followed by 'B'), so the %n pass cannot corrupt it, but it would happily
		// leave the token unresolved if it ran last.
		for (size_t i = 0; i < args.size(); ++i) {
			for (const int table : {12, 13}) {
				const std::string token = fmt::format("%B{}({})", i + 1, table);
				if (out_text.find(token) == std::string::npos)
					continue;

				const int   id   = Strings::ToInt(args[i]);
				const char* name = (table == 12)
				                 ? GetRaceIDName(static_cast<uint16>(id))
				                 : GetClassIDName(static_cast<uint8>(id));

				// Both helpers return a sentinel ("Unknown" / "UNKNOWN RACE") rather
				// than nullptr for an id they do not know, so this guard is belt-and-
				// braces; either way the line still renders rather than vanishing.
				const std::string replacement =
					name ? TrilogyPluralizeName(name) : args[i];

				for (size_t pos; (pos = out_text.find(token)) != std::string::npos; )
					out_text.replace(pos, token.size(), replacement);
			}
		}

		for (size_t i = 0; i < args.size(); ++i) {
			const std::string token = "%" + std::to_string(i + 1);
			for (size_t pos; (pos = out_text.find(token)) != std::string::npos; )
				out_text.replace(pos, token.size(), args[i]);
		}

		// Speakerless pet lines (PET_REPORT_HP 488 is the one that reaches this
		// handler — it carries the hp ratio as an argument, so unlike
		// PET_TAUNTING it arrives formatted rather than simple).  Add the prefix
		// after substitution so the percentage is already filled in.
		if (IsPetSpeechNeedingSpeaker(fm->string_id)) {
			if (Mob* mypet = GetPet()) {
				out_text = fmt::format("{} says '{}'", mypet->GetCleanName(), out_text);
			}
		}

		out_text += '\0';

		// Honor the modern Chat::* channel the server picked (fm->type) instead
		// of hardcoding white.  ChatTypeToTrilogyMsgType handles the special
		// modern-only types we care about (Chat::Experience → YELLOW) and
		// passes the v29c user colors through (Chat::SpellFailure is one).
		uint32_t out_color = ChatTypeToTrilogyMsgType(fm->type);

		// A mob talking is a mob talking.  GENERIC_STRINGID_SAY (554) is
		// Mob::SayString's carrier and IsPetSpeech covers the pet lines that
		// bypass it, so both render on MESSAGETYPE_Say — the same colour NPC
		// dialogue uses — rather than on whichever Chat:: channel the shared
		// code chose.  Handle_OP_PetCommands is inconsistent about this on its
		// own (Chat::PetResponse for most orders, Chat::NPCQuestSay for the
		// mezzed-target and illegal-target refusals), which showed up in-game
		// as the pet changing colour depending on the order.
		if (fm->string_id == GENERIC_STRINGID_SAY || IsPetSpeech(fm->string_id))
			out_color = 256u; // MESSAGETYPE_Say

		uint32_t out_size = 4 + static_cast<uint32_t>(out_text.size());
		auto* out = new uint8_t[out_size]();
		*reinterpret_cast<uint32_t*>(out) = out_color;
		memcpy(out + 4, out_text.data(), out_text.size());
		QueueTextPacket(0x8021, out, out_size);
		delete[] out;
		return;
	}

	// GENERIC_EMOTE (1036, "%1 %2") — Mob::Emote / quest::emote / Lua mob:emote.
	// param0 = sender name, param1 = emote text (already verb-phrase, e.g.
	// "bows deeply.").  Render server-side as "<name> <text>" on MESSAGETYPE_Emote
	// (263) — same SpecialMesg path that GENERIC_SAY/SHOUT use, since v29c has
	// no FormattedMessage equivalent and chan-8 ChannelMessage truncates / mangles
	// brackets.
	if (fm->string_id == GENERIC_EMOTE) {
		if (p0len >= remaining) return;
		const char* param1      = base + p0len + 1;
		uint32_t    p1remaining = remaining - static_cast<uint32_t>(p0len + 1);
		if (p1remaining < 1) return;

		std::string text = StripSayLinks(param1, p1remaining);
		while (!text.empty() && text.back() == '\0') text.pop_back();

		std::string sender(param0, p0len);
		std::string line = fmt::format("{} {}", sender, text);
		line += '\0';

		uint32_t out_size = 4 + static_cast<uint32_t>(line.size());
		auto* out = new uint8_t[out_size]();
		// Use MESSAGETYPE_Say (256) — same color as NPC say.  MESSAGETYPE_Emote
		// (263) renders as the channel-emote blue, which doesn't match the
		// EQEmu Mob::Emote intent (Chat::NPCQuestSay color, used for in-world
		// scene flavor like NPC bows / kneels).
		*reinterpret_cast<uint32_t*>(out) = 256u; // MESSAGETYPE_Say
		memcpy(out + 4, line.data(), line.size());
		QueueTextPacket(0x8021, out, out_size);
		delete[] out;
		return;
	}

	bool is_shout;
	if (fm->string_id == GENERIC_SHOUT)
		is_shout = true;
	else if (fm->string_id == GENERIC_SAY)
		is_shout = false;
	else
		return;

	// param1 = message text (second null-terminated string after param0)
	if (p0len >= remaining) return;
	const char* param1      = base + p0len + 1;
	uint32_t    p1remaining = remaining - static_cast<uint32_t>(p0len + 1);
	if (p1remaining < 1) return;

	std::string text = StripSayLinks(param1, p1remaining);
	while (!text.empty() && text.back() == '\0') text.pop_back();

	// Deliver NPC speech as a pre-formatted OP_SpecialMesg (0x8021) string rather
	// than a chan-8 ChannelMessage (0x0721).  The PC Trilogy client's chan-8 SAY
	// renderer truncates long lines and mangles [keyword] brackets (showing only the
	// trailing ']'), but the SpecialMesg path — used for the #dev menu, combat
	// records, etc. — renders long bracketed text verbatim.  So NPC dialogue is
	// formatted server-side ("<name> says, '<text>'", a server-side choice)
	// instead of letting the client wrap a chan-8 message.
	std::string sender(param0, p0len);
	std::string line = fmt::format("{} {}, '{}'", sender, is_shout ? "shouts" : "says", text);
	line += '\0';

	const uint32_t msg_type = is_shout ? 262u   // MESSAGETYPE_Shout
	                                   : 256u;  // MESSAGETYPE_Say

	uint32_t out_size = 4 + static_cast<uint32_t>(line.size());
	auto* out = new uint8_t[out_size]();
	*reinterpret_cast<uint32_t*>(out) = msg_type;
	memcpy(out + 4, line.data(), line.size());
	QueueTextPacket(0x8021, out, out_size);
	delete[] out;
}

// ============================================================
// HandleOutgoingSimpleMessage — OP_SimpleMessage (server → client)
//
// EQEmu sends no-argument system messages (e.g. GAIN_XP "You gain experience!!")
// as OP_SimpleMessage: a bare string_id + color, no text.  The Trilogy client has
// no equivalent, so resolve the known string-ids to text and relay as OP_SpecialMesg.
// ============================================================
// ============================================================
// HandleOutgoingAssist — OP_Assist (0x0022) back to the requester.
//
// Handle_OP_Assist resolves the assisted mob's target and echoes the packet
// with that entity id, which is what actually moves the client's target.  The
// id needs TranslateId: assisting someone who is targeting US must come back
// as this client's synthetic player_spawn_id, not its EQEmu entity id.
// ============================================================
void TrilogyClient::HandleOutgoingAssist(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::EntityId_Struct)) return;
	const auto* emu = reinterpret_cast<const ::EntityId_Struct*>(app->pBuffer);

	uint32_t out_id = TranslateId(emu->entity_id);
	LogInfo("[TrilogyClient] OUT /assist reply entity={} -> wire={}", emu->entity_id, out_id);
	m_tzs->SendToSession(m_session_key, 0x0022,
	                     reinterpret_cast<const uint8_t*>(&out_id), sizeof(out_id));
}

// ============================================================
// HandleOutgoingYellForHelp — OP_YellForHelp (0xda21) to nearby players.
//
// EQEmu broadcasts a 4-byte entity id to close clients; the client reads just
// that spawn id (0x496743 compare 0x21da → 0x495602).  Only the id needs translating.
// ============================================================
void TrilogyClient::HandleOutgoingYellForHelp(const EQApplicationPacket* app)
{
	if (!app || app->size < 4) return;
	uint32_t yeller = 0;
	memcpy(&yeller, app->pBuffer, sizeof(yeller));

	uint32_t out_id = TranslateId(yeller);
	LogInfo("[TrilogyClient] OUT /yell relay yeller={} -> wire={}", yeller, out_id);
	m_tzs->SendToSession(m_session_key, 0xda21,
	                     reinterpret_cast<const uint8_t*>(&out_id), sizeof(out_id));
}

// ============================================================
// HandleOutgoingRandomReply — /random result.
//
// EQEmu answers OP_RandomReq with a structured OP_RandomReply.  v29c has no
// such packet (eqgame.exe has no /random result text at all), so the result
// goes out as ordinary chat (server-side choice).  So render the
// reply into a sentence and send it as OP_SpecialMesg, which is both
// era-accurate and avoids inventing a wire format the client cannot parse.
// ============================================================
void TrilogyClient::HandleOutgoingRandomReply(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::RandomReply_Struct)) return;
	const auto* emu = reinterpret_cast<const ::RandomReply_Struct*>(app->pBuffer);

	char roller[64] = {};
	strncpy(roller, emu->name, sizeof(roller) - 1);

	LogInfo("[TrilogyClient] OUT /random reply low={} high={} result={} name=[{}]", emu->low, emu->high, emu->result, emu->name);
	std::string msg = fmt::format("{} rolled their dice and got a {} out of {} to {}!",
	                              roller[0] ? roller : GetCleanName(),
	                              emu->result, emu->low, emu->high);
	msg += '\0';

	// Colour 8 = light green: the client draws colours 0-20 as PALETTEINDEX(n)
	// (0x40be28), and Windows palette entry 8 is the pale "money green".  Do
	// NOT route Chat::Green through ChatTypeToTrilogyMsgType here: Chat::Green is
	// 2, which passes through raw as DARK_GREEN and reads visibly wrong.
	static constexpr uint32_t kTrilogyLightenGreen = 8;

	uint32_t out_size = 4 + static_cast<uint32_t>(msg.size());
	auto* out = new uint8_t[out_size]();
	*reinterpret_cast<uint32_t*>(out) = kTrilogyLightenGreen;
	memcpy(out + 4, msg.data(), msg.size());
	QueueTextPacket(0x8021, out, out_size);
	delete[] out;
}

// ============================================================
// HandleOutgoingConsentResponse — /consent feedback, OP_ConsentPlayer 0xd520.
//
// /consent for another player round-trips through worldserver
// (Client::ConsentCorpses -> ServerOP_Consent -> ServerOP_Consent_Response),
// which answers with OP_ConsentResponse to BOTH the consenter and the
// consentee.  With no translator that reply was dropped, so consenting another
// player produced no message on either client while the grant itself recorded
// fine — the self-consent case looked like it worked only because it fails
// early with a local CONSENT_YOURSELF message and never reaches world.
//
// OPCODE CORRECTION (2026-09-13).  This shipped on 0xb721 from the day it was
// written, taken from an older opcode table's OP_ConsentResponse 0xb721.  v29c
// has no inbound handler for 0xb721 at all, so every consent reply we have
// ever sent was discarded on arrival and the feature has been silent since it
// merged.  Two independent proofs:
//
//   - Dispatch chain.  Client constant 0x21b7 walks 0x49675f -> 0x49a581 ->
//     0x49abbb -> 0x49bd28 -> 0x4985a0 -> 0x49dd9c -> 0x49f04a -> 0x49f8d3
//     and falls out of the last node's `sub eax,0x21be` ladder into the
//     unhandled epilogue at 0x49fb81.
//   - The ONLY 0x21b7 anywhere in eqgame.exe is a `push 0x21b7` at 0x49bf33 —
//     an opcode the client SENDS, never one it parses.
//
// The handler that actually prints the four consent lines is 0x4966b6, reached
// from the 0xd520 arm (client 0x20d5 -> node 1 idx 50 -> 0x4982de -> 0x4966b6;
// i.e. 0x496743 jt[50]).
//
// Layout read straight off 0x4966b6, which is the whole struct — it touches
// three offsets and nothing else:
//
//   /*0x00*/ char grantee[32];   // the player being granted / denied
//   /*0x20*/ char owner[32];     // the corpse owner doing the consenting
//   /*0x40*/ uint8 permission;   // 0 = denied, non-zero = granted
//
// It stricmps the local player name against +0x20 to pick a voice, then
// branches on the byte at +0x40:
//
//   +0x20 == me, granted    "You have given %s permission to drag your corpse."    (%s = +0x00)
//   +0x20 == me, denied     "You have denied %s permission to drag your corpse."   (%s = +0x00)
//   +0x20 != me, granted    "You have been given permission to drag %s's corpse."  (%s = +0x20)
//   +0x20 != me, denied     "You have been denied permission to drag %s's corpse." (%s = +0x20)
//
// which is EQEmu's (grantname, ownername, permission) field order exactly, just
// truncated from char[64] to char[32].  The grantee branch first runs the name
// at +0x20 through 0x4cff2d (the client's own ignore/filter check) and stays
// silent if it matches, so a player who has the corpse owner ignored sees
// nothing — client-side policy, nothing for us to mirror.
//
// zonename is deliberately not carried: 0x4966b6 never reads past +0x40, and
// the message templates have no room for it.
// ============================================================
void TrilogyClient::HandleOutgoingConsentResponse(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::ConsentResponse_Struct)) return;
	const auto* emu = reinterpret_cast<const ::ConsentResponse_Struct*>(app->pBuffer);

	// 32 + 32 + 1, rounded up to a 4-byte boundary.  The client does not
	// size-check this opcode (the dispatcher hands the payload straight to the
	// handler), so the only requirement is that byte 0x40 exists.
	uint8_t out[68] = {};
	strncpy(reinterpret_cast<char*>(out) + 0x00, emu->grantname, 31);
	strncpy(reinterpret_cast<char*>(out) + 0x20, emu->ownername, 31);
	out[0x40] = emu->permission;

	LogInfo("[TrilogyClient] OUT /consent response grant=[{}] owner=[{}] allow={}",
	        emu->grantname, emu->ownername, static_cast<int>(emu->permission));

	m_tzs->SendToSession(m_session_key, 0xd520, out, sizeof(out));
}

// ============================================================
// HandleOutgoingDuel — OP_RequestDuel / OP_DuelAccept / OP_DuelDecline
//
// Duel_Struct (8 B) and DuelResponse_Struct (12 B) are byte-identical between
// EQEmu and v29c — confirmed against the client itself, which pushes 8 and 12
// as its send sizes and reads its two entity ids with 32-bit moves (the /duel
// handler at VA 0x4aa8da).  So the only real work here is the id space: v29c
// knows THIS player by m_player_spawn_id rather than Client::GetID(), which is
// what TranslateId exists for.  Every other spawn is published under its real
// entity id and passes through untouched.
//
// The three opcodes are not symmetric:
//
//   OP_RequestDuel  -> 0xcf20.  Carries both the challenge and, from
//                      Handle_OP_DuelAccept, the "your challenge was accepted"
//                      echo — v29c distinguishes them by comparing the sender
//                      against its own g_duelPartner.
//   OP_DuelAccept   -> dropped.  0x5d21 exists, but only client -> server:
//                      v29c's inbound dispatcher sends it to jump-table slot
//                      0x1c, which is the default (discard) case.  EQEmu's
//                      Handle_OP_DuelAccept queues three of them per accept,
//                      so dropping them here keeps the reliable pipe clear
//                      instead of spending three sequenced sends on packets
//                      the client will throw away.
//   OP_DuelDecline  -> 0xd020.  EQEmu never emits this by itself; it is sent
//                      from TrilogyZoneServer::HandleDuelCommand so a v29c
//                      challenger gets the refusal as a packet (which also
//                      clears its client-side duel state) rather than as a
//                      line of text.  See the 0xd020 case there.
// ============================================================
void TrilogyClient::HandleOutgoingDuel(const EQApplicationPacket* app)
{
	if (!app) return;

	switch (app->GetOpcode()) {

	case OP_RequestDuel: {
		if (app->size < sizeof(::Duel_Struct)) return;
		const auto* emu = reinterpret_cast<const ::Duel_Struct*>(app->pBuffer);

		::Duel_Struct out{};
		out.duel_initiator = TranslateId(emu->duel_initiator);
		out.duel_target    = TranslateId(emu->duel_target);

		LogInfo("[TrilogyDuel] OUT 0xcf20 to {} initiator={} target={}",
		        GetCleanName(), out.duel_initiator, out.duel_target);

		m_tzs->SendToSession(m_session_key, 0xcf20,
		                     reinterpret_cast<const uint8_t*>(&out),
		                     static_cast<uint32_t>(sizeof(out)));
		break;
	}

	case OP_DuelDecline: {
		if (app->size < sizeof(::DuelResponse_Struct)) return;
		const auto* emu = reinterpret_cast<const ::DuelResponse_Struct*>(app->pBuffer);

		::DuelResponse_Struct out{};
		out.target_id = TranslateId(emu->target_id);
		out.entity_id = TranslateId(emu->entity_id);
		out.unknown   = emu->unknown;   // 0 declined / 1 already dueling / 2 considering

		LogInfo("[TrilogyDuel] OUT 0xd020 to {} from entity={} response={}",
		        GetCleanName(), out.entity_id, out.unknown);

		m_tzs->SendToSession(m_session_key, 0xd020,
		                     reinterpret_cast<const uint8_t*>(&out),
		                     static_cast<uint32_t>(sizeof(out)));
		break;
	}

	case OP_DuelAccept:
	default:
		break;
	}
}

// ============================================================
// HandleOutgoingGuildInvite — OP_GuildInvite -> 0x1721
//
// Client::Handle_OP_GuildInvite forwards the inviter's packet verbatim to the
// invitee, which means the 136-byte modern GuildCommand_Struct arrives here and
// has to be narrowed to the 68-byte v29c one before the popup can open.  The
// same packet is used for a promotion, where the target is already a guild
// member and the client asks them to confirm the new rank.
//
// The rank field goes out on the v29c scale (0 member / 1 officer / 2 leader).
// Handle_OP_GuildInvite only rewrites gc->officer when one of the two parties
// is RoF or newer, so on a Trilogy/Titanium server it is still the 0/1/2 the
// inviter's client sent and needs no conversion.  A promotion pushed from a
// RoF+ client is the one case that arrives on the EQEmu scale; values above 2
// are unambiguously that and get translated, while 1 and 2 cannot be told
// apart from the pre-RoF meaning and are passed through.
// ============================================================
void TrilogyClient::HandleOutgoingGuildInvite(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::GuildCommand_Struct)) return;
	const auto* emu = reinterpret_cast<const ::GuildCommand_Struct*>(app->pBuffer);

	Trilogy::structs::GuildCommand_Struct out{};
	memset(&out, 0, sizeof(out));
	strn0cpy(out.othername, emu->othername, sizeof(out.othername));
	strn0cpy(out.myname,    emu->myname,    sizeof(out.myname));
	out.guildeqid = static_cast<int16_t>(emu->guildeqid);
	out.rank = (emu->officer <= static_cast<uint32>(Trilogy::structs::GUILDRANK_LEADER))
	               ? static_cast<int32_t>(emu->officer)
	               : Trilogy::structs::TranslateGuildRankToTrilogy(
	                     static_cast<uint8>(emu->officer), true);

	LogInfo("[TrilogyGuild] OUT invite to=[{}] from=[{}] guildeqid={} rank={}",
	        out.othername, out.myname, static_cast<int>(out.guildeqid),
	        static_cast<int>(out.rank));

	m_tzs->SendToSession(m_session_key, 0x1721,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// ============================================================
// HandleOutgoingGuildMOTD — OP_GuildMOTD / OP_GetGuildMOTDReply -> guild chat
//
// v29c has no MOTD window.  We deliver the MOTD as a guild-channel chat line
// (Message(MT_Guild, "Guild MOTD: %s"), a server-side choice).  0x0422 does
// exist on the client — its handler (0x496743 compare 0x2204) just prints the
// text at offset 36 in colour 15 — but calling it the MOTD is only a label,
// and sending a guessed layout to this client is how you get a crash rather
// than a message.
//
// Client::SendGuildMOTD fires on zone-in and on every MOTD change, including
// for players with no guild (it deliberately sends an empty one), so an empty
// MOTD is silently dropped rather than announced.
// ============================================================
void TrilogyClient::HandleOutgoingGuildMOTD(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::GuildMOTD_Struct)) return;
	const auto* emu = reinterpret_cast<const ::GuildMOTD_Struct*>(app->pBuffer);

	// The two opcodes mean different things, and the split is what keeps the
	// login line from either doubling up or going missing.  Upstream's own note
	// on Client::SendGuildMOTD draws it too: the plain OP_GuildMOTD is a state
	// update the client compares against what it already has, while the Reply
	// form is an answer to something that was asked for.
	//
	//   OP_GuildMOTD          state update.  Suppressed as a repeat, and dropped
	//                         outright during zone-in because CompleteConnect
	//                         emits one for every guilded player and the client
	//                         is about to ask for its own anyway.
	//   OP_GetGuildMOTDReply  an answer.  Always displayed.
	//
	// The Reply must be exempt from BOTH guards, not just the repeat check.  It
	// is produced only by the 0x0322 request branch, and that request arrives
	// before the first position update — which is what clears m_is_zoning — so a
	// blanket zoning drop here swallows the login display entirely.
	const bool forced = (app->GetOpcode() == OP_GetGuildMOTDReply);
	if (!forced && m_is_zoning) return;

	// Bound the read by the source field, not the destination: motd[] is not
	// guaranteed terminated when the sender fills all 512 bytes.
	char motd[sizeof(emu->motd)] = {};
	strn0cpy(motd, emu->motd, sizeof(motd));
	if (!motd[0]) return;

	if (!forced && m_last_guild_motd == motd) return;
	m_last_guild_motd = motd;

	Message(Chat::Guild, "Guild MOTD: %s", motd);
}

// ============================================================
// HandleOutgoingGuildsList — OP_GuildsList -> 0x9221 from the zone
//
// The client's guild-name table is filled once, by world's 30 KB 0x9221 at
// char-select, so a guild created or renamed while players are already in a
// zone has no name on any client until they relog.  EQEmu answers that by
// resending the whole list (EntityList::SendGuildList) and this is the Trilogy
// form of the same thing — byte-identical to what world sends, only from the
// zone connection.
//
// The first attempt used 0x7b21, the single-slot update (client 0x496743
// case 0x217b: index dword, then 60 bytes into the name table at 0x6e5490).
// That put 122 packets into the ARQ window in one
// tick for 61 guilds and could not be shown to have worked, so it is gone: one
// fragmented send of a format already proven on this client beats sixty-one
// small sends of a format that is not.
// ============================================================
void TrilogyClient::HandleOutgoingGuildsList()
{
	// Skip the zone-in copy.  CompleteConnect calls SendGuildList for every
	// guilded player, and at that point the client's table is already the one
	// world handed it at char-select.
	if (m_is_zoning) return;

	m_tzs->SendGuildsList(m_session_key);
}

void TrilogyClient::HandleOutgoingSimpleMessage(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(SimpleMessage_Struct)) return;

	const auto* sm = reinterpret_cast<const SimpleMessage_Struct*>(app->pBuffer);

	// REZZ_ALREADY_PENDING (1379) has a dedicated v29c opcode, so it does not
	// need a template entry — it needs the packet.  The client's handler
	// (eqgame.exe 0x4967b3) reads nothing at all from the payload: it pushes
	// its own copy of the sentence and the colour 0x108 and tail-jumps into
	// the chat printer, so a zero-byte 0x2220 is the whole message.  Its
	// string is byte-for-byte the text in string_ids.h:295, which is how the
	// opcode was identified in the first place.
	//
	// Three live senders reach this: Corpse::CastRezz twice (corpse.cpp:2319
	// and :2332, the rezzer casting on a corpse whose owner already has a box
	// open) and WorldServer ServerOP_RezzPlayer (worldserver.cpp:963, the
	// cross-zone form of the same refusal).  All three arrive as a bare
	// OP_SimpleMessage, so before this they fell out of the template lookup
	// below and the rezzer saw nothing happen at all.
	if (sm->string_id == REZZ_ALREADY_PENDING) {
		m_tzs->SendToSession(m_session_key, 0x2220, nullptr, 0);
		return;
	}

	const char* tmpl = TrilogySystemStringTemplate(sm->string_id);
	if (!tmpl) return; // not a string-id we relay

	std::string text = tmpl;

	// Pet lines that the server sends WITHOUT a speaker.  With no format
	// arguments these build an OP_SimpleMessage (client.cpp:3615) rather than an
	// OP_FormattedMessage, so they land here as a bare sentence — 438
	// PET_TAUNTING (special_attacks.cpp:1871, once per pet taunt) and the two
	// /pet taunt toggle replies are the ones a v29c player can actually reach.
	//
	// PET_ATTACKING and CANNOT_WAKE do NOT need this: their templates already
	// begin with "%1", so they carry a speaker of their own.
	//
	// Kept in the Trilogy layer so shared combat code and other clients are
	// untouched.
	if (IsPetSpeechNeedingSpeaker(sm->string_id)) {
		if (Mob* mypet = GetPet()) {
			text = fmt::format("{} says '{}'", mypet->GetCleanName(), text);
		}
	}

	text += '\0';

	// Same rule as the formatted path: the pet speaks in the NPC say colour, not
	// in whichever Chat:: channel the shared pet code picked.
	uint32_t out_color = IsPetSpeech(sm->string_id)
	                   ? 256u // MESSAGETYPE_Say
	                   : ChatTypeToTrilogyMsgType(sm->color);

	uint32_t out_size = 4 + static_cast<uint32_t>(text.size());
	auto* out = new uint8_t[out_size]();
	*reinterpret_cast<uint32_t*>(out) = out_color;
	memcpy(out + 4, text.data(), text.size());
	QueueTextPacket(0x8021, out, out_size);
	delete[] out;
}

// ============================================================
// HandleOutgoingPetitionUpdate — OP_PetitionUpdate -> 0x0f20, 116 bytes
//
// One row of the GM petition queue.  Reached from three places, all of which
// already filter on AccountStatus::QuestTroupe before queueing:
// EntityList::SendPetitionToAdmins (both overloads) and
// Client::Handle_OP_PetitionDelete's own echo.
//
// The modern PetitionUpdate_Struct and the v29c row disagree on almost every
// width — 64-byte gmsenttoo and charname against 32, and a time_t that is 8
// bytes on a 64-bit build against 4 — so this is a field-by-field re-pack, not
// a truncation.  The one semantic that has to survive intact is status:
// 0xFFFFFFFF is what makes the client drop the row (eqgame.exe 0x491c81), and
// it is how both the checked-out case and the delete case clear an entry.
// ============================================================
void TrilogyClient::HandleOutgoingPetitionUpdate(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::PetitionUpdate_Struct)) return;

	const auto* in = reinterpret_cast<const ::PetitionUpdate_Struct*>(app->pBuffer);

	Trilogy::structs::PetitionUpdate_Struct out{};
	out.petnumber = in->petnumber;
	out.color     = in->color;
	out.status    = in->status;
	out.senttime  = static_cast<uint32>(in->senttime);
	out.quetotal  = static_cast<uint32>(in->quetotal);
	strn0cpy(out.accountid, in->accountid, sizeof(out.accountid));
	strn0cpy(out.gmsenttoo, in->gmsenttoo, sizeof(out.gmsenttoo));
	strn0cpy(out.charname,  in->charname,  sizeof(out.charname));

	m_tzs->SendToSession(m_session_key, 0x0f20,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// ============================================================
// HandleOutgoingPetitionCheckout — OP_PetitionCheckout -> 0x8e21
//
// The petition detail, sent in answer to a GM checking one out.  Built by
// Petition::SendPetitionToPlayer.
//
// Sent as the 1188-byte body plus a NUL-terminated gmtext, which is the shape
// the client itself uses when it sends the same struct back on check-in
// (eqgame.exe 0x437c90).  Two translations are doing real work:
//
//   zone      the modern struct carries a zone id; v29c wants the short name,
//             which is what its "ZONE: %s" line renders.
//   senttime  32-bit here and fed straight to ctime() by the client, from
//             offset 160 (the petition window 0x436946 passes packet dword
//             0x28 to ctime 0x5213d0) — a layout with it at 148 would render
//             the wrong field as the timestamp.
// ============================================================
void TrilogyClient::HandleOutgoingPetitionCheckout(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::Petition_Struct)) return;

	const auto* in = reinterpret_cast<const ::Petition_Struct*>(app->pBuffer);

	Trilogy::structs::Petition_Struct out{};
	out.petnumber  = in->petnumber;
	out.urgency    = in->urgency;
	out.charlevel  = in->charlevel;
	out.charclass  = in->charclass;
	out.charrace   = in->charrace;
	out.checkouts  = in->checkouts;
	out.unavail    = in->unavail;
	out.senttime   = static_cast<uint32>(in->senttime);

	strn0cpy(out.accountid, in->accountid, sizeof(out.accountid));
	strn0cpy(out.lastgm,    in->lastgm,    sizeof(out.lastgm));
	strn0cpy(out.charname,  in->charname,  sizeof(out.charname));

	const char* zone_name = ZoneName(in->zone);
	strn0cpy(out.zone, zone_name ? zone_name : "unknown", sizeof(out.zone));

	strn0cpy(out.petitiontext, in->petitiontext, sizeof(out.petitiontext));
	strn0cpy(out.gmtext,       in->gmtext,       sizeof(out.gmtext));

	// Body + text + terminator, matching what the client sends back.
	const uint32_t send_len =
		Trilogy::structs::PETITION_FIXED_SIZE +
		static_cast<uint32_t>(strlen(out.gmtext)) + 1;

	m_tzs->SendToSession(m_session_key, 0x8e21,
	                     reinterpret_cast<const uint8_t*>(&out), send_len);
}


// ============================================================
// SendSystemLine — one line of server text as OP_SpecialMesg (0x8021).
//
// The wire form is int32 MESSAGETYPE_* followed by the null-terminated string;
// msg_type doubles as a raw colour below 21 and as a real MESSAGETYPE_* at 256+
// (see ChatTypeToTrilogyMsgType).  Goes through QueueTextPacket so multi-line
// output shares the combat/chat token bucket and stays in FIFO order.
// ============================================================
void TrilogyClient::SendSystemLine(uint32_t msg_type, const std::string& text)
{
	std::string buf = text;
	buf += '\0';

	uint32_t out_size = 4 + static_cast<uint32_t>(buf.size());
	auto* out = new uint8_t[out_size]();
	*reinterpret_cast<uint32_t*>(out) = msg_type;
	memcpy(out + 4, buf.data(), buf.size());
	QueueTextPacket(0x8021, out, out_size);
	delete[] out;
}

// ============================================================
// HandleOutgoingWhoAllResponse — OP_WhoAllResponse (server -> client)
//
// v29c has no /who-all window and no OP_WhoAllResponse handler: in 1999 the
// server answered by writing plain chat lines (a server-side choice: loop the
// client list and send one line per player in colour 10, the client's
// near-white PALETTEINDEX(10)).
//
// Modern EQEmu instead ships a packed struct of eqstr format-string ids that
// the Titanium+ client resolves and lays out itself.  Rather than reimplement
// world's filtering (anon / roleplay / GM visibility / level / class / race /
// name / guild / account, plus the 20-row cap for non-GMs), this takes that
// response and renders it back down to the 1999 line format.  The zone->world->
// zone round trip and every visibility rule stay shared with the other clients.
//
// Wire layout, as written by ClientList::SendWhoAll (world/clientlist.cpp:660):
//
//   header, 64 bytes
//     /*000*/ uint32 id                    requesting entity id
//     /*004*/ uint32 playerineqstring      5001
//     /*008*/ char   line[27]              "---------------------------" (no null)
//     /*035*/ uint8  0x0A
//     /*036*/ uint32 unknown
//     /*040*/ uint32 playersinzonestring   5028 / 5033 / 5036
//     /*044*/ uint32 unknown[2]
//     /*052*/ uint32 totalusers
//     /*056*/ uint32 1
//     /*060*/ uint32 playercount
//
//   then playercount entries, each VARIABLE length:
//     uint32 formatstring                  5022 / 5023 / 5024 / 5025
//     uint32 pidstring                     5003 or 0xFFFFFFFF
//     char   name[]                        null-terminated
//     uint32 rankstring                    5007..5021 (GM rank) or 0xFFFFFFFF
//     char   guild[]                       null-terminated, already "<Name>"
//     uint32 admin                         status, or 0xFFFFFFFF if not visible
//     uint32 unknown
//     uint32 zonestring                    5006, or 0xFFFFFFFF if hidden
//     uint32 zone                          zone id
//     uint32 class / uint32 level / uint32 race
//     char   account[]                     null-terminated, empty unless GM
//     uint32 207                           entry terminator
//
// zonestring is the reliable "this row is hidden" signal: world zeroes class,
// level, race and zone together and sets it to 0xFFFFFFFF whenever the viewer
// is not allowed to see them, so it gates the whole detail half of the line.
// formatstring only decides whether the guild survives on a hidden row (5023
// roleplay keeps it, 5024 anonymous does not).
//
// Known gap: no LFG marker.  A 1999-style line appends " LFG" from the
// player's LFG flag, but the modern response carries no per-player LFG field and every slot
// in an entry is consumed by the client's format strings, so surfacing it means
// changing what world sends to ALL clients.  Left out rather than risk that here.
// ============================================================

// Map a WhoAll rankstring (5007..5021) to its GM tag.  The ids come from the
// descending if-ladder in ClientList::SendWhoAll, so the order below is exact.
static std::string WhoAllRankTag(uint32_t rankstring)
{
	static const uint8 kRanks[] = {
		AccountStatus::Steward,         // 5007
		AccountStatus::ApprenticeGuide, // 5008
		AccountStatus::Guide,           // 5009
		AccountStatus::QuestTroupe,     // 5010
		AccountStatus::SeniorGuide,     // 5011
		AccountStatus::GMTester,        // 5012
		AccountStatus::EQSupport,       // 5013
		AccountStatus::GMStaff,         // 5014
		AccountStatus::GMAdmin,         // 5015
		AccountStatus::GMLeadAdmin,     // 5016
		AccountStatus::QuestMaster,     // 5017
		AccountStatus::GMAreas,         // 5018
		AccountStatus::GMCoder,         // 5019
		AccountStatus::GMMgmt,          // 5020
		AccountStatus::GMImpossible,    // 5021
	};

	if (rankstring < 5007 || rankstring > 5021) return std::string();
	return fmt::format("* {} * ", AccountStatus::GetName(kRanks[rankstring - 5007]));
}

void TrilogyClient::HandleOutgoingWhoAllResponse(const EQApplicationPacket* app)
{
	static constexpr uint32_t kHeaderSize = 64;
	static constexpr uint32_t kWhite      = 10; // PALETTEINDEX(10), near-white (0x40be28)

	if (!app || app->size < kHeaderSize) return;

	const uint8_t* p    = app->pBuffer;
	const uint32_t size = app->size;

	uint32_t playerineqstring    = 0;
	uint32_t playersinzonestring = 0;
	uint32_t playercount         = 0;
	memcpy(&playerineqstring,    p + 4,  sizeof(uint32_t));
	memcpy(&playersinzonestring, p + 40, sizeof(uint32_t));
	memcpy(&playercount,         p + 60, sizeof(uint32_t));

	// /who all friends: world's SendFriendsWho marks its reply 0xFFFFFFFF here
	// (a /who all reply carries 5001), and the v29c client has already printed
	// its own "Friends currently on EverQuest:" header and rule before sending
	// the request (eqgame.exe 0x4ca9f3) — so no second header.
	const bool friends_reply = (playerineqstring == 0xFFFFFFFF);

	if (!friends_reply) {
		// The separator rule is already on the wire; use it verbatim.  It is written
		// without a terminator (memcpy of exactly strlen), so bound the read at 27
		// and cut at the first null in case a future writer shortens it.
		std::string rule(reinterpret_cast<const char*>(p + 8),
		                 strnlen(reinterpret_cast<const char*>(p + 8), 27));
		if (rule.empty()) rule.assign(27, '-');

		SendSystemLine(kWhite, "Players on EverQuest:");
		SendSystemLine(kWhite, rule);
	}

	uint32_t o = kHeaderSize;
	auto room  = [&](uint32_t n) { return o + n <= size; };
	auto rd32  = [&]() -> uint32_t {
		uint32_t v = 0;
		memcpy(&v, p + o, sizeof(v));
		o += sizeof(v);
		return v;
	};
	auto rdstr = [&]() -> std::string {
		const uint32_t start = o;
		while (o < size && p[o] != 0) ++o;
		std::string v(reinterpret_cast<const char*>(p + start), o - start);
		if (o < size) ++o; // consume the terminator
		return v;
	};

	uint32_t shown = 0;
	for (uint32_t i = 0; i < playercount; ++i) {
		if (!room(8)) break;
		const uint32_t formatstring = rd32();
		rd32();                                  // pidstring — the id itself is not shown
		const std::string name = rdstr();

		if (!room(4)) break;
		const uint32_t rankstring = rd32();
		const std::string guild   = rdstr();     // already wrapped in <>, or empty

		if (!room(28)) break;
		const uint32_t admin      = rd32();
		const uint32_t tagstring  = rd32();      // eqstr id: 12314 " LFG", or 0xFFFFFFFF
		const uint32_t zonestring = rd32();
		const uint32_t zone_id    = rd32();
		const uint32_t class_id   = rd32();
		const uint32_t level      = rd32();
		const uint32_t race_id    = rd32();
		const std::string account = rdstr();

		if (!room(4)) break;
		rd32();                                  // entry terminator (207)

		if (name.empty()) continue;

		const std::string gm_tag     = WhoAllRankTag(rankstring);
		const std::string guild_part = guild.empty() ? std::string() : " " + guild;

		std::string line;
		if (zonestring == 0xFFFFFFFF) {
			// Hidden row.  5023 is /roleplay, which still shows the guild;
			// 5024 is /anon, which shows nothing but the name.
			line = fmt::format(" {}[ANONYMOUS] {}{}", gm_tag, name,
			                   formatstring == 5023 ? guild_part : std::string());
		}
		else {
			// 5022 is world's "viewer outranks an anon / roleplaying player" case:
			// full detail, but flagged so the viewer knows the row is hidden from
			// everyone else.  The response does not distinguish anon from roleplay
			// at that point, so both render as [ANON ...].
			const char* class_name = GetClassIDName(static_cast<uint8>(class_id),
			                                        static_cast<uint8>(level));
			const char* race_name  = GetRaceIDName(static_cast<uint16>(race_id));
			const std::string tag  = (formatstring == 5022)
				? fmt::format("[ANON {} {}]", level, class_name)
				: fmt::format("[{} {}]", level, class_name);

			line = fmt::format(" {}{} {} ({}){} ZONE: {}",
			                   gm_tag, tag, name, race_name, guild_part,
			                   zone_store.GetZoneName(zone_id, true));
		}

		// LFG marker.  A 1999-style line appends " LFG" from the player's
		// LFG flag while world is building the text (server-side).
		// Our world sends structured rows, and the row's tag slot carries it:
		// ClientList::SendWhoAll writes eqstr 12314 (" LFG") there from the
		// same world-side flag, so this works for players in every zone.
		//
		// The live-entity check stays as a fallback for a player in this zone
		// whose LFG change has not reached world yet.
		//
		// Worth knowing when testing: a bare /who never reaches the server at
		// all (v29c builds that roster from its own spawn list), so this only
		// shows up under /who all.
		bool lfg = (tagstring == 12314);
		if (!lfg) {
			if (Client* who_c = entity_list.GetClientByName(name.c_str())) {
				lfg = who_c->IsLFG();
			}
		}
		if (lfg) line += " LFG";

		// Account and status are only populated for privileged viewers.
		if (!account.empty()) line += fmt::format(" AccName: {}", account);
		if (admin != 0xFFFFFFFF) line += fmt::format(" Status: {}", admin);

		// One line per row.  /who all is user-initiated and rare, and when a
		// listing looks wrong the question is always "what did world actually
		// send" -- which is exactly this, and is not recoverable from the
		// rendered text alone.
		LogInfo("[TrilogyZone] WhoAllResponse row: fmt={} name='{}' rank={} guild='{}' "
		        "admin={:#x} zonestring={:#x} zone={} class={} level={} race={} acct='{}'",
		        formatstring, name, rankstring, guild, admin, zonestring,
		        zone_id, class_id, level, race_id, account);

		SendSystemLine(kWhite, line);
		++shown;
	}

	if (playersinzonestring == 5033) {
		SendSystemLine(kWhite, "There are more than 20 players in EverQuest.  "
		                       "Type /who all [name] to search for a specific person.");
	}
	else if (playercount == 1) {
		SendSystemLine(kWhite, "There is 1 player in EverQuest.");
	}
	else {
		SendSystemLine(kWhite, fmt::format("There are {} players in EverQuest.", playercount));
	}

	LogInfo("[TrilogyZone] WhoAllResponse: char={} bytes={} playercount={} rendered={} footer={}",
	        GetCleanName(), size, playercount, shown, playersinzonestring);
}

// ============================================================
// SendTrilogyMoneyDelta — refresh the client's money display by the given coin
// delta via OP_TradeMoneyUpdate (0x3d21), one packet per non-zero denomination.
//
// The update is INCREMENTAL — the client adds `amount` (@8) of denomination
// `type` (@4; 0=cp 1=sp 2=gp 3=pp) to its purse (0x496743 compare 0x213d) and
// redraws the coin windows.  It is a plain 32-bit add with no sign check, so a
// negative amount takes coin away.  Relaying what the server did to the
// PlayerProfile keeps the live display in sync without a relog.
//
// The client also has an absolute "set purse" (0x21f9 -> 0x4960ae), not used
// here: it does not redraw, and it would undo a coin move the client has already
// made but whose OP_MoveCoin has not reached us yet.  Deltas cannot.
// ============================================================
void TrilogyClient::SendTrilogyMoneyDelta(int32 copper, int32 silver, int32 gold, int32 platinum)
{
	struct TradeMoneyUpdate { int32_t trader; int32_t type; int32_t amount; };
	auto push = [&](int32_t type, int32_t amount) {
		if (amount == 0) return;
		TradeMoneyUpdate u{ 0, type, amount };
		m_tzs->SendToSession(m_session_key, 0x3d21,
		                     reinterpret_cast<const uint8_t*>(&u), sizeof(u));
	};
	push(0, copper);
	push(1, silver);
	push(2, gold);
	push(3, platinum);
}

// ============================================================
// SendTrilogyCoinSound — the sound of paying for something.
//
// 0x3d21 is silent.  0x2048 {uint32 spawn id, int16 sound (0..719)} plays a
// numbered sound at that spawn (0x496743 compare 0x2048 -> 0x40e3ea ->
// 0x4e286f); sound 0x8a is BuyItem.WAV, what the client plays itself on a
// merchant purchase (0x496743 compare 0x2027).
// ============================================================
void TrilogyClient::SendTrilogyCoinSound()
{
	static constexpr int16_t kBuyItemSound = 0x8a;
#pragma pack(push, 1)
	struct PlaySoundAtSpawn { uint32_t spawn_id; int16_t sound; int16_t pad; };
#pragma pack(pop)
	static_assert(sizeof(PlaySoundAtSpawn) == 8, "0x2048 payload must be 8 bytes");
	PlaySoundAtSpawn out{ TranslateId(static_cast<uint32_t>(GetID())), kBuyItemSound, 0 };
	m_tzs->SendToSession(m_session_key, 0x4820,
	                     reinterpret_cast<const uint8_t*>(&out), sizeof(out));
}

// ============================================================
// HandleBeginCast — OP_BeginCast (server → Trilogy client).
//
// Shows the casting animation and cast bar for any entity in range.
// EQEmu sends this to all nearby clients when anyone begins casting.
//
// EQEmu BeginCast_Struct: { uint16 caster_id, uint16 spell_id, uint32 cast_time }
// Trilogy BeginCast_Struct: { int32 caster_id, int32 spell_id, int32 cast_time }
// ============================================================

void TrilogyClient::HandleBeginCast(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::BeginCast_Struct)) return;
	const auto* emu = reinterpret_cast<const ::BeginCast_Struct*>(app->pBuffer);

	Trilogy::structs::BeginCast_Struct out{};
	out.caster_id = static_cast<int32_t>(TranslateId(emu->caster_id));
	out.spell_id  = static_cast<int32_t>(emu->spell_id);
	out.cast_time = static_cast<int32_t>(emu->cast_time);

	// Diag: log caster NPC race/class/level/model + name when possible — when
	// v29c freezes during a hostile cast, knowing the caster's properties tells
	// us whether it's a PC-race NPC, a specific texture, an unusual model, etc.
	Mob* caster = entity_list.GetMob(static_cast<uint16>(emu->caster_id));
	if (caster) {
		LogInfo("[TrilogyDiag] A920 BeginCast caster_id={} spell_id={} cast_time={} name='{}' race={} class={} level={} gender={} texture={} helmtex={} size={} npc={}",
		        out.caster_id, out.spell_id, out.cast_time,
		        caster->GetCleanName(),
		        static_cast<int>(caster->GetRace()),
		        static_cast<int>(caster->GetClass()),
		        static_cast<int>(caster->GetLevel()),
		        static_cast<int>(caster->GetGender()),
		        static_cast<int>(caster->GetTexture()),
		        static_cast<int>(caster->GetHelmTexture()),
		        static_cast<double>(caster->GetSize()),
		        caster->IsNPC() ? 1 : 0);
	} else {
		LogInfo("[TrilogyDiag] A920 BeginCast caster_id={} spell_id={} cast_time={} (mob not in entity_list)",
		        out.caster_id, out.spell_id, out.cast_time);
	}

	// Someone else's cast start is the casting animation only; ours (the
	// casting bar, the client's own recast handling) stays reliable.
	const bool reliable = !RuleB(Zone, TrilogyBystanderCombatUnreliable) ||
		!IsBystanderEvent(static_cast<uint32_t>(out.caster_id), 0);
	// The client starts the casting gesture from this packet (0x4c86f8).
	const int  gesture = IsValidSpell(emu->spell_id) ? spells[emu->spell_id].casting_animation : 0;
	const bool ours    = static_cast<uint32_t>(out.caster_id) == m_player_spawn_id;
	m_swings.React(
		static_cast<uint32_t>(out.caster_id), Trilogy::Swings::Reaction::Cast,
		gesture, AnimLength(emu->caster_id, gesture), SwingClock(), !ours,
		[this, out, reliable] {
			m_tzs->SendToSession(m_session_key, 0xa920,
			                     reinterpret_cast<const uint8_t*>(&out),
			                     static_cast<uint32_t>(sizeof(out)),
			                     reliable);
			++(reliable ? m_cast_sent_reliable : m_cast_sent_unreliable);
		}
	);
}

// ============================================================
// HandleAction — OP_Action (server → Trilogy client).
//
// For spells (type == 231 / 0xE7):
//   DEFERS OP_CastOn (0x4620) — see FlushPendingCastOn.  EQEmu sends
//   OP_Action before the resist check, but the v29c client's unknown2[1]
//   byte (0x04 = add buff icon, 0x00 = animation only) must vary by
//   outcome, so we store the packet and flush it when the outcome is known.
// For melee types (type != 231):
//   Sends OP_Action (0x5820) immediately.
// ============================================================

// ============================================================
// FindParentSpellForRecourse — reverse-recourse lookup for v29c.
//
// Modern EQEmu splits some classic-era spells into primary + recourse:
// Siphon Strength (343) applies -5 STR on target, then fires spell
// 2463 ("Siphon Strength Recourse") on the caster for the +5 STR
// self-buff.  Classic v29c's local spells file predates this split —
// the client only knows spell 343, whose classic data carried BOTH
// effects in its slots.  Sending recourse spell_ids on the wire makes
// the client fall through to the item icon table (user reported seeing
// "Cloth Choker" on the buff bar), and the client can't compute buff
// stat bonuses because the "spell" doesn't exist in its file.
//
// Used by HandleAction (CastOn 0x4620 with unknown2[1]=0x04 — the
// packet that ADDS the icon) and HandleBuff (OP_Buff 0x3221 — duration
// updates for existing buffs) to translate self-target recourse
// spell_ids back to the parent's ID so the classic client sees the
// spell it knows.
// ============================================================

static uint16 FindParentSpellForRecourse(uint16 recourse_spell_id)
{
	if (recourse_spell_id == 0 || recourse_spell_id >= SPDAT_RECORDS)
		return 0;
	for (int i = 1; i < SPDAT_RECORDS; ++i) {
		if (i == recourse_spell_id) continue;
		if (spells[i].recourse_link == recourse_spell_id)
			return static_cast<uint16>(i);
	}
	return 0;
}

// ============================================================
// NoteUnrenderableSpell — report a spell the v29c client has no data for.
//
// The client's spdat.eff is 3000 records of 608 bytes but only ids 3..2010
// are populated (2010 = "Gathering of the Mind"), minus 225 empty records in
// between (523, 637-639, 1023-1079 ...: CLIENT_EMPTY_SPELL_IDS); the rest are
// all zeroes.  Every ClientLacksSpell gate therefore suppresses a packet that could not
// have rendered — correct, but silent, and the in-game symptom (spell lands,
// no name, no message, no icon, no visual, no client-side knockback) looks
// exactly like a translation-layer bug.
//
// Logs the SERVER's name for the spell, which is the whole point: the fix is
// almost always to point the NPC or item at the era-correct spell that the
// client does know.  Spell 2130 "Horrific Force" (pushback 16 / pushup 2) is
// a later-era duplicate of 904 "Knockback", which has identical push values
// and the message "A massive force knocks you backwards" in the client's own
// table — repointing the proc fixes it completely and costs nothing.
// ============================================================
void TrilogyClient::NoteUnrenderableSpell(uint32 spell_id, const char* where)
{
	if (spell_id == 0 || spell_id == 0xFFFF) return;
	// SPELL_UNKNOWN and other sentinels are not interesting.
	if (spell_id >= SPDAT_RECORDS) return;
	// The ceiling test lives here, not at the call sites, so callers can hand
	// us any spell id unconditionally without having to repeat the condition
	// (HandleDamage does exactly that — its gate is a ternary, not a return).
	if (!Trilogy::structs::ClientLacksSpell(spell_id)) return;

	const uint16_t key = static_cast<uint16_t>(spell_id);
	if (!m_reported_unknown_spells.insert(key).second) return;

	LogInfo("[TrilogyUnknownSpell] id={} name='{}' at={} char=[{}] — not in the "
	        "client's spdat.eff (its record is {}), so it renders with no "
	        "name, message, icon, visual or client-side push.  Repoint to an "
	        "era-correct spell id, or add a record for it.",
	        spell_id,
	        IsValidSpell(spell_id) ? spells[spell_id].name : "?",
	        where,
	        GetCleanName(),
	        spell_id < Trilogy::structs::CLIENT_SPELL_COUNT
	            ? "empty" : "past 2010 and not added by the patched spdat.eff");
}

// ============================================================
// FlushPendingCastOn — send a deferred OP_CastOn (0x4620).
//
// EQEmu fires OP_Action BEFORE the resist check; OP_CastOn has to
// go AFTER, with unknown2[1]=0x04 when the spell lands and 0x00
// when it is resisted.  0x4b3c9d (0x496743 compare 0x2046) runs
// the effect applier 0x420505, which adds the buff/debuff icon,
// only when byte @35 has bit 0x04; without it the animation plays
// but no icon is placed.  We defer OP_CastOn in HandleAction and flush
// here once the outcome is known.
// ============================================================

void TrilogyClient::FlushPendingCastOn(bool spell_landed)
{
	if (!m_pending_caston_active) return;
	m_pending_caston_data.unknown2[1] =
		static_cast<int8_t>(spell_landed ? 0x04 : 0x00);

	LogInfo("[TrilogyDiag] 4620 CastOn source_id={} target_id={} spell_id={} landed={}",
	        m_pending_caston_data.source_id, m_pending_caston_data.target_id,
	        m_pending_caston_data.spell_id, spell_landed ? 1 : 0);

	// A landing on us puts the icon on our buff bar (unknown2[1] = 0x04) and
	// one we cast is ours: both stay reliable. A landing between others is
	// the visual and the emote only.
	const bool caston_reliable = !RuleB(Zone, TrilogyBystanderCombatUnreliable) ||
		!IsBystanderEvent(
			static_cast<uint32_t>(m_pending_caston_data.source_id),
			static_cast<uint32_t>(m_pending_caston_data.target_id)
		);
	// The client makes the caster gesture once more as the spell lands
	// (0x4b3b47). A buff icon of ours never waits.
	const uint32_t caster  = static_cast<uint32_t>(m_pending_caston_data.source_id);
	const uint16_t spell   = static_cast<uint16_t>(m_pending_caston_data.spell_id);
	const int      gesture = IsValidSpell(spell) ? spells[spell].casting_animation : 0;
	const uint16_t mob_id  = caster == m_player_spawn_id ? GetID() : static_cast<uint16_t>(caster);
	const auto     caston  = m_pending_caston_data;
	m_swings.React(
		caster, Trilogy::Swings::Reaction::Landing,
		gesture, AnimLength(mob_id, gesture), SwingClock(), !caston_reliable,
		[this, caston, caston_reliable] {
			m_tzs->SendToSession(m_session_key, 0x4620,
			                     reinterpret_cast<const uint8_t*>(&caston),
			                     static_cast<uint32_t>(sizeof(caston)),
			                     caston_reliable);
			++(caston_reliable ? m_cast_sent_reliable : m_cast_sent_unreliable);
		}
	);
	// Track whether this was a self-cast resist for duplicate-message suppression.
	m_last_caston_was_self_resist = !spell_landed &&
		m_pending_caston_data.target_id == m_pending_caston_data.source_id &&
		m_pending_caston_data.target_id != 0;
	m_pending_caston_active = false;
	memset(&m_pending_caston_data, 0, sizeof(m_pending_caston_data));
}

void TrilogyClient::HandleAction(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::Action_Struct)) return;
	const auto* emu = reinterpret_cast<const ::Action_Struct*>(app->pBuffer);

	// Spells (type 231) use OP_CastOn (0x4620) — that packet carries
	// both the target animation and the buff-icon signal in Trilogy.
	// OP_Action (0x5820) is only for melee/non-spell combat.
	//
	// EQEmu fires OP_Action BEFORE the resist check, but the v29c client
	// needs different unknown2[1] values depending on the outcome (0x04
	// for landed, 0x00 for resisted).  We defer the send until the
	// outcome is known (see FlushPendingCastOn).
	//
	// Silently overwrite any prior pending — do NOT emit landed=false here.
	// spells.cpp sends TWO OP_Actions per successful cast (initial +
	// effect_flag=0x04 resend at line 4667), and recourse spells inject a
	// third pair before the primary's resend.  Flushing prior pending as
	// landed=false on every new stash produced spurious 4620 packets with
	// unknown2[1]=0x00, which the v29c client interpreted as "resisted —
	// no icon added on target" even when the spell truly landed.  The
	// definitive outcome is emitted by the flush points that DO know it:
	// HandleBuff / HandleDamage / HandleManaChange (landed=true) or the
	// resist string_id handler (landed=false).  A dropped pending whose
	// outcome never arrives (e.g., a check failed after action_packet was
	// queued) correctly results in "animation only, no icon" on the wire.
	if (emu->type == 231) {
		m_pending_caston_active = false;
		memset(&m_pending_caston_data, 0, sizeof(m_pending_caston_data));
		m_last_caston_was_self_resist = false;

		// Recourse translation for self-cast buff icons.  See
		// FindParentSpellForRecourse.  The CastOn packet with unknown2[1]=0x04
		// is what tells the v29c client to ADD the icon to the buff bar; if
		// spell_id is a recourse spell the client doesn't know (it predates
		// modern EQEmu's primary/recourse split), the icon-add silently fails
		// and buff stat bonuses can't be computed.  For self-cast recourse
		// spells (source == target), send the parent spell_id so the client
		// sees the classic spell (e.g. Siphon Strength 343 instead of Siphon
		// Strength Recourse 2463).
		uint16 wire_spell_id = static_cast<uint16>(emu->spell);
		if (emu->source == emu->target) {
			uint16 parent = FindParentSpellForRecourse(wire_spell_id);
			if (parent != 0)
				wire_spell_id = parent;
		}

		// Never hand v29c a spell id it has no record for.  The client's spdat.eff
		// is filled only where ClientLacksSpell is false, and it uses the id as a raw
		// index into `ds:0x6e33a4`; several of those reads have no bounds check
		// in front of them, so an id past the end is a read off the end of the
		// table.  Disciplines (4498-4677) are the case that made this reachable
		// — they fire through SpellOnTarget like any other self-buff, and their
		// ids are far outside anything this client shipped with.  Dropping the
		// CastOn costs the animation and the icon, neither of which the client
		// could have drawn (it has no art or name for the spell either way);
		// the effect itself is entirely server-side and unaffected.  The user
		// and nearby players get the discipline message instead — see
		// TrilogyZoneServer::HandleUseDiscipline.
		if (Trilogy::structs::ClientLacksSpell(wire_spell_id))
		{
			NoteUnrenderableSpell(wire_spell_id, "CastOn");
			return;
		}

		Trilogy::structs::CastOn_Struct caston{};
		memset(&caston, 0, sizeof(caston));
		caston.target_id        = static_cast<int32_t>(TranslateId(emu->target));
		caston.source_id        = static_cast<int32_t>(TranslateId(emu->source));
		caston.source_level     = static_cast<int8_t>(emu->level);
		caston.unknown1[1]      = static_cast<int8_t>(0x41);
		// Bard instrument modifier (CastOn +0x0C).  v29c computes the values of
		// a bard song's effects itself, Selo's run speed included, and scales
		// them by this field / 10 when the caster is a Bard (eqgame.exe
		// 0x4220e9).  Left at zero, every song landed at its unmodified value
		// on the client.  EQEmu's Action carries the caster's
		// GetInstrumentMod(spell) on the same scale (10 = 1.0x; spells.cpp sets
		// it on every cast).  The client takes 1..30 and ignores anything
		// else, so a server mod above 30 (the spell's song cap or
		// Character:BaseInstrumentSoftCap can allow more) is sent as 30 rather
		// than dropped back to 1.0x.  Non-bards carry 10 (or a SPA 413 focus),
		// which the client ignores for them.
		caston.instrument_mod   = static_cast<int32_t>(std::min<uint32>(emu->instrument_mod, 30));
		// Spell knockback direction.  This field (CastOn offset 20) is the
		// ONLY thing v29c needs from us to apply spell push — pushback/pushup
		// come from the client's OWN spell table, not from the wire.  There is
		// no force field in any v29c packet; EQEmu's action->force/hit_pitch
		// have no counterpart here and none is needed.
		//
		// eqgame.exe 0x4207ed, reached via OP_CastOn (0x4620) -> 0x49dc5a
		// (memcpy of the full 36-byte struct) -> 0x4b3c9d (type==231 and
		// unknown2[1] & 0x04) -> 0x420505 (spell-effect applier, indexes the
		// client's spell table at [spellid*4 + 0x5fe9a0]):
		//
		//   fld [ebx+0x1a8]          ; spell table PUSHBACK -- skip if this
		//   fld [ebx+0x1ac]          ; and PUSHUP are both 0
		//   fld [eax+0x14]           ; <- THIS field
		//   call sin ; fmul pushback ; fadd/fstp [edi+0x4c]   ; delta +=
		//   fld [eax+0x14]
		//   call cos ; fmul pushback ; fadd/fstp [edi+0x50]   ; delta +=
		//   fld [ebx+0x1ac]          ; fadd/fstp [eax+0x54]   ; delta += pushup
		//
		// The deltas land on the target's own motion struct (entity+0x34,
		// fields +0x18/+0x1c/+0x20 -- the same three the position-update
		// decoder at 0x4a3717 writes, see [[project-trilogy-delta-bitfield]]),
		// so the client integrates the impulse with its local physics.  That
		// is why knockback needs no server-side movement and no self-echo:
		// it is entirely client-applied, exactly as on Titanium.
		//
		// Scale: NOT doubled.  The client's sin/cos helpers (ds:0x6e524c /
		// ds:0x6e5250) take its native heading unit raw with no radian
		// conversion (see 0x40646c for an unscaled call), and that unit is
		// 0-512 -- the position decoder at 0x4a3739 builds it as wire_byte*2.
		// EQEmu's GetHeading() is the same 0-512 scale (mob.cpp:4640 converts
		// with *360/512), so hit_heading passes through as-is.  The old *2.0f
		// mirrored the position wire's byte convention (which halves on send
		// precisely because the client doubles on receive) onto a field that
		// is already a full float, producing a doubled angle -- a caster
		// facing 90 degrees pushed as if facing 180.  Safe to correct: this
		// field is read by nothing in the client except the two fld's above;
		// the spell visual at 0x4b3b47 never touches it.
		caston.heading          = emu->hit_heading;
		caston.unknown_zero2[0] = static_cast<int8_t>(0x0A);
		caston.action           = 231;
		caston.spell_id         = static_cast<int16_t>(wire_spell_id);

		m_pending_caston_data   = caston;
		m_pending_caston_active = true;
		return;
	}

	// Combat-event visibility filter — drop melee actions where neither
	// source nor target is close enough to be visually relevant.
	if (!IsCombatEventCloseToObserver(emu->source, emu->target))
		return;

	Trilogy::structs::Action_Struct out{};
	memset(&out, 0, sizeof(out));
	out.target = static_cast<int32_t>(TranslateId(emu->target));
	out.source = static_cast<int32_t>(TranslateId(emu->source));
	out.type   = static_cast<int8_t>(emu->type);
	// A spell id past the end of the client's own spell table becomes the
	// "no spell" sentinel it already sees on every melee swing (0xFFFF) rather
	// than an out-of-range index into `ds:0x6e33a4` or a blank record.  See
	// ClientLacksSpell.
	out.spell  = Trilogy::structs::ClientLacksSpell(emu->spell)
	           ? static_cast<int16_t>(0xFFFF)
	           : static_cast<int16_t>(emu->spell);

	// Routed through combat-event token bucket — see QueueTextPacket comment.
	QueueTextPacket(0x5820, reinterpret_cast<const uint8_t*>(&out),
	                static_cast<uint32_t>(sizeof(out)));
}

// ============================================================
// HandleDamage — OP_Damage (server → Trilogy client).
//
// Sends the melee/spell damage number. Trilogy uses the same opcode
// (0x5820) and Action_Struct for both OP_Action and OP_Damage; the
// presence of a non-zero damage field distinguishes them client-side.
//
// EQEmu CombatDamage_Struct: { uint16 target, uint16 source, uint8 type,
//   uint16 spellid, uint32 damage, float force, float hit_heading,
//   float hit_pitch, uint32 special }
// ============================================================

void TrilogyClient::HandleDamage(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::CombatDamage_Struct)) return;
	const auto* emu = reinterpret_cast<const ::CombatDamage_Struct*>(app->pBuffer);

	// Spell damage (DD spells): the spell landed — flush pending OP_CastOn.
	// DD spells don't generate OP_Buff, so this is the only flush point.
	// NOTE: FlushPendingCastOn runs even when the event is too far to
	// broadcast — the CastOn buff state must be cleared regardless of
	// whether the damage packet itself is going on the wire.
	if (emu->spellid != 0 && emu->spellid != 0xFFFF &&
	    emu->type < EQ::constants::EnvironmentalDamage::Lava)
		FlushPendingCastOn(true);

	// Combat-event visibility filter — drop damage events where neither
	// source nor target is close enough to be visually relevant.
	if (!IsCombatEventCloseToObserver(emu->source, emu->target))
		return;

	Trilogy::structs::Action_Struct out{};
	memset(&out, 0, sizeof(out));
	out.target = static_cast<int32_t>(TranslateId(emu->target));
	out.source = static_cast<int32_t>(TranslateId(emu->source));
	out.type   = static_cast<int8_t>(emu->type);

	// Another player burning, drowning, falling or in a trap (HandleEnvDamage).
	// The spell field is the kind of trap, and nobody flinches.
	if (emu->type >= EQ::constants::EnvironmentalDamage::Lava &&
	    emu->type <= EQ::constants::EnvironmentalDamage::Trap) {
		out.spell  = static_cast<int16_t>(emu->spellid);
		out.damage = static_cast<int32_t>(emu->damage);
		QueueTextPacket(0x5820, reinterpret_cast<const uint8_t*>(&out),
		                static_cast<uint32_t>(sizeof(out)));
		return;
	}

	// Same ceiling as HandleAction — a spell id the client has no record for
	// goes out as the melee "no spell" sentinel instead of an index off the end
	// of its spell table.  The damage number itself is unaffected, which is what
	// matters here: this is the packet a Trilogy observer reads for the hit.
	NoteUnrenderableSpell(emu->spellid, "Damage");
	out.spell  = Trilogy::structs::ClientLacksSpell(emu->spellid)
	           ? static_cast<int16_t>(0xFFFF)
	           : static_cast<int16_t>(emu->spellid);
	// Reinterpret as signed int32.  EQEmu stores miss/block/parry/dodge/riposte/rune
	// as negative sentinels (DMG_BLOCKED=-1, DMG_PARRIED=-2, … DMG_RUNE=-6) in an
	// int64 that then gets packed into CombatDamage_Struct::damage as uint32.
	// Those values arrive here as 0xFFFFFFFF, 0xFFFFFFFE … — all > INT32_MAX.
	// The old clamp to INT32_MAX turned every miss/block/etc. into a displayed hit
	// of 2,147,483,647 pts that appeared to one-shot the player.
	// Action_Struct::damage is signed (see trilogy_structs.h), so negative values
	// are exactly what the client expects for non-hit outcomes.
	out.damage = static_cast<int32_t>(emu->damage);

	// Routed through combat-event token bucket — see QueueTextPacket comment.
	auto send = [this, out] {
		QueueTextPacket(0x5820, reinterpret_cast<const uint8_t*>(&out),
		                static_cast<uint32_t>(sizeof(out)));
	};

	// A hit makes an idle target flinch (0x4c6fb6).
	if (out.damage > 0) {
		constexpr int flinch = Trilogy::Swings::kFlinch;
		m_swings.React(static_cast<uint32_t>(out.target), Trilogy::Swings::Reaction::Flinch,
		               flinch, AnimLength(emu->target, flinch), SwingClock(), true, send);
	}
	else {
		send();
	}
}

// ============================================================
// HandleManaChange — OP_ManaChange (server → Trilogy client).
//
// Sent after a spell is cast to update the caster's displayed mana bar.
// Trilogy ManaChange_Struct is 4 bytes: { uint16 new_mana, uint16 spell_id }.
//
// When spell_id > 0 and keepcasting == 0 this is the "spell complete,
// enable spellbar" signal (SendSpellBarEnable).  The v29c client may
// un-grey all gems in response, so we immediately re-grey any gems
// whose server-tracked cooldowns are still active.
// ============================================================

void TrilogyClient::HandleManaChange(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::ManaChange_Struct)) return;
	const auto* emu = reinterpret_cast<const ::ManaChange_Struct*>(app->pBuffer);

	// Safety: if a pending OP_CastOn still exists by the time the "spell
	// complete" mana update arrives, flush it now.  This covers edge cases
	// like utility spells that produce neither OP_Buff nor OP_Damage.
	if (emu->keepcasting == 0 && emu->spell_id > 0)
		FlushPendingCastOn(true);

	Trilogy::structs::ManaChange_Struct out{};
	out.new_mana = static_cast<uint16_t>(
	    emu->new_mana > 0xFFFFu ? 0xFFFFu : emu->new_mana);
	// Trilogy wire struct has no keepcasting field.  A non-zero spell_id
	// tells the v29c client "cast complete, re-enable spellbar".  Mid-cast
	// mana updates (keepcasting=1, from regen ticks) must send spell_id=0
	// so the client doesn't dismiss the cast bar prematurely.
	out.spell_id = (emu->keepcasting == 0)
	    ? static_cast<uint16_t>(emu->spell_id) : 0;

	// A regen-only update (spell_id 0) arriving while the client holds its
	// input counter would release that hold — v29c reads every 0x7f21 that is
	// not a bard-song pulse as "your cast is over" (0x4279b4).  Mid-loot that
	// is what produced the 0x4721 {-4,-1,6} reports: the tick dropped the loot
	// window's hold to 0 and closing it took the counter to -1.  Hold the
	// update; FlushDeferredMana sends the current value when the hold ends.
	// Cast-end updates (spell_id != 0) always go, and carry the current mana.
	if (out.spell_id == 0 && InputHoldActive()) {
		m_deferred_mana = true;
		return;
	}
	m_deferred_mana = false;

	m_tzs->SendToSession(m_session_key, 0x7f21,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));

	// No gem re-grey here.  This handler (eqgame.exe 0x49ad3d) touches only the
	// gem being cast (player actor +0x24a) and the global spell-bar lockout
	// (+0x15c); every other gem keeps the recast timer its own 0x8221 started.
	// Re-sending scribing=3 for them restarted each one's FULL recast from now
	// and re-armed the global lockout, so the whole bar greyed out.
}

// ============================================================
// HandleHPUpdate — OP_HPUpdate (server → Trilogy client, self-only).
//
// Sent by the server to the player themselves to update their own HP display.
//
// EQEmu SpawnHPUpdate_Struct: { uint32 cur_hp, int32 max_hp, int16 spawn_id }
// Trilogy SpawnHPUpdate_Struct: { int32 spawn_id, int32 cur_hp, int32 max_hp }
// ============================================================

void TrilogyClient::HandleHPUpdate(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::SpawnHPUpdate_Struct)) return;
	const auto* emu = reinterpret_cast<const ::SpawnHPUpdate_Struct*>(app->pBuffer);

	Trilogy::structs::SpawnHPUpdate_Struct out{};
	out.spawn_id = static_cast<int32_t>(TranslateId(static_cast<uint32_t>(static_cast<uint16_t>(emu->spawn_id))));
	out.cur_hp   = static_cast<int32_t>(emu->cur_hp);
	out.max_hp   = emu->max_hp;

	// B220 unreliable: see HandleHPUpdate notes / Agz EQPacketManager.cpp:412.
	// Next HP change supersedes; loss is harmless.
	m_tzs->SendToSession(m_session_key, 0xb220,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)),
	                     /*ack_req=*/false);
}

// ============================================================
// HandleMobHealth — OP_MobHealth (server → Trilogy client).
//
// Sent by QueueClientsByTarget when a targeted mob's HP changes.
// EQEmu sends a percentage-only struct (SpawnHPUpdate_Struct2); Trilogy
// needs absolute HP values, so look up the mob in the entity list.
//
// EQEmu SpawnHPUpdate_Struct2: { int16 spawn_id, uint8 hp_percent }
// Trilogy SpawnHPUpdate_Struct: { int32 spawn_id, int32 cur_hp, int32 max_hp }
// ============================================================

void TrilogyClient::HandleMobHealth(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::SpawnHPUpdate_Struct2)) return;
	const auto* emu = reinterpret_cast<const ::SpawnHPUpdate_Struct2*>(app->pBuffer);

	Mob* mob = entity_list.GetMob(static_cast<uint16>(emu->spawn_id));
	if (!mob) return;

	Trilogy::structs::SpawnHPUpdate_Struct out{};
	out.spawn_id = static_cast<int32_t>(TranslateId(static_cast<uint32_t>(static_cast<uint16_t>(emu->spawn_id))));
	out.cur_hp   = static_cast<int32_t>(mob->GetHP());
	out.max_hp   = static_cast<int32_t>(mob->GetMaxHP());

	// B220 unreliable: see HandleHPUpdate notes / Agz EQPacketManager.cpp:412.
	m_tzs->SendToSession(m_session_key, 0xb220,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)),
	                     /*ack_req=*/false);
}

// ============================================================
// HandleMemorizeSpellOut — OP_MemorizeSpell (server → Trilogy client).
//
// Server sends this to confirm spell memorization, book scribing, or
// gem un-memorization after processing a client request.
//
// EQEmu scribing: 0=scribe, 1=memorize, 2=forget, 3=memSpellSpellbar.
// Trilogy scribing: 0=scribe, 1=memorize, 3=gray-out gem (forget).
//
// memSpellSpellbar (3) is sent by CastedSpellFinished to update gem
// cooldown state after a spell completes.  For Trilogy we translate
// this into an explicit grey-out (scribing=3) for the cast gem; the client
// runs that gem's recast timer and un-greys it itself.
// ============================================================

void TrilogyClient::HandleMemorizeSpellOut(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::MemorizeSpell_Struct)) return;
	const auto* emu = reinterpret_cast<const ::MemorizeSpell_Struct*>(app->pBuffer);

	// Drop slot >= 8: catches Ability(20), Item(22), Discipline(23)
	// internal slot values that would overflow v29c pp.spell_memory[8].
	if (emu->slot >= Trilogy::structs::SPELL_MEMORY_SIZE) return;

	if (emu->scribing == memSpellSpellbar) {
		// SPELLBAR_UNLOCK (spell_id 0x2bc) is the global "re-enable spellbar"
		// signal from SendSpellBarDisable; v29c handles this via OP_ManaChange
		// so we drop it here.
		if (emu->spell_id == SPELLBAR_UNLOCK) return;
		if (!IsValidSpell(emu->spell_id)) return;

		uint32_t recast_ms   = spells[emu->spell_id].recast_time;
		uint32_t reduction   = emu->reduction;
		uint32_t cooldown_ms = (recast_ms > reduction) ? (recast_ms - reduction) : 0;

		// Every cast from a gem, not only the ones with a long recast.  This is
		// what arms v29c's spell-bar recovery: the cast itself locks the bar for
		// 10 s (eqgame.exe 0x41ff71, actor +0x15c), the cast-end ManaChange
		// clears it (0x49ad8e), and only this packet re-arms it for the spell's
		// recovery time (0x491f45, spdat +0x1b4) — the ~2.25 s between casts.
		// Gated on recast > 1500 ms, as it was, a spell with no recast left the
		// bar free the moment it landed, so a Trilogy player chain-cast with no
		// recovery at all.  It now goes out after every gem cast (a server-side
		// choice; the client arms recovery on every one it gets, 0x491f45).
		// The client exempts a bard itself (class 8 at 0x491f2b
		// clears the lockout instead); a song pulse (EnableBardMelody) keeps the
		// old gate anyway so its gem recasts are not restarted every pulse.
		if (IsBardSong(emu->spell_id) && cooldown_ms <= 1500) return;

		// One scribing=3 per cast is the whole job.  v29c's handler (0x491e6e)
		// starts this gem's recast timer itself — now + the spell's recast from
		// its own spell data, so a spell with none is not greyed — and counts it
		// down and un-greys the gem with no further packet.  It also arms the
		// global spell-bar lockout for the spell's recovery time, so it must not
		// be repeated for other gems.  It clears the casting gem (+0x24a = -1),
		// which is why the SetMana ManaChange that follows it in
		// Mob::CastedSpellFinished leaves the lockout alone (0x49ad62).
		Trilogy::structs::MemorizeSpell_Struct out{};
		out.slot     = static_cast<int32_t>(emu->slot);
		out.spell_id = static_cast<int32_t>(emu->spell_id);
		out.scribing = 3;  // grey-out gem

		m_tzs->SendToSession(m_session_key, 0x8221,
		                     reinterpret_cast<const uint8_t*>(&out),
		                     static_cast<uint32_t>(sizeof(out)));
		return;
	}

	Trilogy::structs::MemorizeSpell_Struct out{};
	out.slot     = static_cast<int32_t>(emu->slot);
	out.spell_id = static_cast<int32_t>(emu->spell_id);
	out.scribing = static_cast<int32_t>(emu->scribing);

	m_tzs->SendToSession(m_session_key, 0x8221,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// ============================================================
// HandleBuff — OP_Buff (server → Trilogy client).
//
// Sent when a buff is applied or removed to update buff icons.
// EQEmu SpellBuffPacket_Struct has a nested SpellBuff_Struct with
// the spell ID; Trilogy Buff_Struct is a flat 20-byte layout.
// ============================================================

void TrilogyClient::HandleBuff(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::SpellBuffPacket_Struct)) return;
	const auto* emu = reinterpret_cast<const ::SpellBuffPacket_Struct*>(app->pBuffer);

	// Buff application (bufffade==0): the spell landed — flush the deferred
	// OP_CastOn with unknown2[1]=0x04 so the v29c client adds the buff icon.
	if (emu->bufffade == 0)
		FlushPendingCastOn(true);

	uint16 wire_spell_id = static_cast<uint16>(emu->buff.spellid);

	// Recourse translation (self-buffs only).  See FindParentSpellForRecourse.
	// Restrict to same-entity packets — a debuff landing on someone else
	// keeps its own spell_id.
	if (emu->entityid == GetID()) {
		uint16 parent = FindParentSpellForRecourse(wire_spell_id);
		if (parent != 0)
			wire_spell_id = parent;
	}

	// Same ceiling as HandleAction: the duration update is a buff-bar lookup by
	// spell id, and the client's table has no record past CLIENT_SPELL_COUNT
	// nor for the empty ids below it (ClientLacksSpell).  A buff it
	// has no record for has no bar entry to refresh, so there is nothing this
	// packet could usefully do even if the index were safe.
	if (Trilogy::structs::ClientLacksSpell(wire_spell_id))
	{
		NoteUnrenderableSpell(wire_spell_id, "Buff");
		return;
	}

	Trilogy::structs::Buff_Struct out{};
	memset(&out, 0, sizeof(out));
	out.target_id = TranslateId(emu->entityid);
	out.spell_id  = wire_spell_id;
	out.buff_slot = emu->slotid;

	m_tzs->SendToSession(m_session_key, 0x3221,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// ============================================================
// HandleDeath — OP_Death (server → Trilogy client).
//
// Sent when any entity in the zone dies. Causes the Trilogy client to
// play the death animation and remove the entity from the world.
//
// EQEmu Death_Struct: { uint32 spawn_id, killer_id, corpseid, bindzoneid,
//   spell_id, attack_skill, damage, unknown028 }
// Trilogy Death_Struct: { int32 spawn_id, killer_id, corpseid,
//   int16 unknown12, int8 attack_skill, int8 unknown15,
//   int16 damage, int16 unknown18 }
// ============================================================

void TrilogyClient::HandleDeath(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::Death_Struct)) return;
	const auto* emu = reinterpret_cast<const ::Death_Struct*>(app->pBuffer);

	m_swings.Forget(TranslateId(emu->spawn_id));

	Trilogy::structs::Death_Struct out{};
	memset(&out, 0, sizeof(out));
	out.spawn_id     = static_cast<int32_t>(TranslateId(emu->spawn_id));
	out.killer_id    = static_cast<int32_t>(TranslateId(emu->killer_id));
	out.corpseid     = static_cast<int32_t>(TranslateId(emu->corpseid));
	out.attack_skill = static_cast<int8_t>(emu->attack_skill);

	// "has burned / choked / fallen to death" (0x4c555f) goes by this byte.
	Client* const victim = entity_list.GetClientByID(static_cast<uint16>(emu->spawn_id));
	if (victim && victim->IsTrilogyClient()) {
		const uint8_t env = static_cast<TrilogyClient*>(victim)->EnvDeathType();
		if (env) {
			out.attack_skill = static_cast<int8_t>(env);
			out.killer_id    = 0;
		}
	}

	out.damage       = static_cast<int16_t>(
	    emu->damage > static_cast<uint32_t>(INT16_MAX) ? INT16_MAX : emu->damage);

	m_tzs->SendToSession(m_session_key, 0x4a20,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));

	// Death camera: SAT_SendToBind(1) AFTER OP_Death triggers the v29c
	// 3rd-person death camera.  A duplicate of the one in HandleBecomeCorpse
	// (which fires before OP_Death to create the corpse entity while the
	// spawn still exists).  param=0 does NOT trigger the camera — only 1 does.
	if (TranslateId(emu->spawn_id) == static_cast<uint32_t>(m_player_spawn_id)) {
		Trilogy::structs::SpawnAppearance_Struct sa{};
		sa.spawn_id  = static_cast<int16_t>(m_player_spawn_id);
		sa.type      = 0; // SAT_SendToBind
		sa.parameter = 1; // >0 = triggers death camera when sent after OP_Death
		m_tzs->SendToSession(m_session_key, 0xf520,
		                     reinterpret_cast<const uint8_t*>(&sa),
		                     static_cast<uint32_t>(sizeof(sa)));
	}
}

// ============================================================
// HandleBecomeCorpse — OP_BecomeCorpse (server → Trilogy client).
//
// EQEmu sends OP_BecomeCorpse to tell clients that an entity has
// transitioned from a living spawn to a corpse (player death).
// The v29c client does not understand OP_BecomeCorpse — it uses
// SpawnAppearance(type=0/Die, parameter=1) for this purpose
// (0x4939eb: type 0 sets the spawn's type byte +0x98 to 2, a corpse).
// ============================================================

void TrilogyClient::HandleBecomeCorpse(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::BecomeCorpse_Struct)) return;
	const auto* bc = reinterpret_cast<const ::BecomeCorpse_Struct*>(app->pBuffer);

	// Save death position before ZonePC (called by GoToDeath moments later)
	// overwrites m_Position with bind coordinates.
	m_death_x       = bc->x;
	m_death_y       = bc->y;
	m_death_z       = bc->z;
	m_death_heading = GetHeading();
	m_has_death_pos = true;

	// Lock UI (SAT_Position_Update=14, SAPP_Lose_Control=102).
	// Sent before Death() (server-side ordering choice).
	Trilogy::structs::SpawnAppearance_Struct cam{};
	cam.spawn_id  = static_cast<int16_t>(TranslateId(bc->spawn_id));
	cam.type      = 14;  // SAT_Position_Update
	cam.parameter = 102; // SAPP_Lose_Control
	m_tzs->SendToSession(m_session_key, 0xf520,
	                     reinterpret_cast<const uint8_t*>(&cam),
	                     static_cast<uint32_t>(sizeof(cam)));

	// NOTE: do NOT send SAT_SendToBind(1) here.  Sending it before OP_Death
	// puts the entity into corpse state, which prevents the post-death
	// SAT_SendToBind(1) in HandleDeath from triggering the 3rd-person
	// death camera.  The corpse is handled by the post-death send +
	// EQEmu's Corpse entity (visible on zone re-entry via OP_NewSpawn).
}

// ============================================================
// HandleLFGAppearance — OP_LFGAppearance (server → Trilogy client), 0xf021.
//
// Client::Handle_OP_LFGCommand broadcasts LFG_Appearance_Struct {spawn_id,
// lfg} to every other client whenever the flag changes (client_packet.cpp:
// 10071).  Nothing translated it, so Trilogy observers dropped it and a
// player's LFG state never left their own screen.
//
// v29c's wire form for this direction is NOT the 36-byte { char name[32];
// int32 value } it sends for /lfg (0x4a8a32): its receive handler (0x496743
// compare 0x21f0 -> 0x49602c) reads { u32 spawn id @0, u32 value @4 }, looks
// the spawn up by id and stores the value at its +0x300.  So the translation
// is to resolve the entity id to the wire id that client knows and restate
// the flag against it.  The id is the authoritative part: the
// inbound packet's own name field is filled by the sender's client and cannot
// be trusted to identify anyone to a third party.
//
// Sent to observers only.  The toggling client already applied
// the state locally when it printed "you are now looking for a group", and an
// echo would be at best redundant; EQEmu's broadcast already passes
// ignore_sender=true, so a self-copy never reaches here anyway.
// ============================================================
void TrilogyClient::HandleLFGAppearance(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::LFG_Appearance_Struct)) return;
	const auto* in = reinterpret_cast<const ::LFG_Appearance_Struct*>(app->pBuffer);

	// 0xf021 is bidirectional but the two directions do NOT share a struct.
	// Inbound (client -> zone) is LFG_Struct { char name[32]; int32 value }.
	// Outbound (zone -> client) is LFG_Appearance_Struct:
	//     int16 entityid; int16 unknown; int32 value;      // 8 bytes
	// Echoing the inbound name form back is what failed every earlier attempt
	// -- the client simply drops it.  It wants the ENTITY ID.
	uint8_t out[8] = {};
	const int16_t eid = static_cast<int16_t>(
		TranslateId(static_cast<uint32_t>(in->spawn_id)));
	const int32_t value = in->lfg ? 1 : 0;
	memcpy(out + 0, &eid,   sizeof(eid));
	memcpy(out + 4, &value, sizeof(value));

	LogInfo("[TrilogyLFG] relay | observer=[{}] eid={} lfg={}",
	        GetCleanName(), static_cast<int>(eid), value);

	m_tzs->SendToSession(m_session_key, 0xf021, out, sizeof(out));
}

// ============================================================
// HandleEmote — OP_Emote (server → Trilogy client), wire opcode 0x1520.
//
// The counterpart to TrilogyZoneServer::HandleSocialText.  Client::Handle_OP_Emote
// has already prepended the actor's name, so `message` is the finished line
// ("Perseus bows.") and all that is left is to strip EQEmu's 4-byte `type`
// header — the v29c wire form is the bare NUL-terminated string, written from
// byte 0 (client 0x496743 compare 0x2015 reads the text straight from the
// packet start, colour 0x107).
//
// A fixed 1026-byte Emote_Text regardless of message length is not needed
// (the handler only reads to the NUL).  We send only what the string needs: anything past ~512 bytes
// fragments, and fragmented packets through our ARQ machinery confuse the v29c
// client (same constraint that caps the A120 batch at 25 entries).  Emote lines
// are far shorter than that in practice, but the cap makes it structural rather
// than incidental.
// ============================================================
void TrilogyClient::HandleEmote(const EQApplicationPacket* app)
{
	if (!app || app->size <= sizeof(uint32)) return;
	const auto* emu = reinterpret_cast<const ::Emote_Struct*>(app->pBuffer);

	// message is not guaranteed NUL-terminated within the received size.
	const uint32_t body_max = app->size - static_cast<uint32_t>(sizeof(uint32));

	char line[400] = {};
	uint32_t n = 0;
	while (n < body_max && n < sizeof(line) - 1 && emu->message[n] != '\0') {
		line[n] = emu->message[n];
		++n;
	}
	line[n] = '\0';
	if (n == 0) return;

	// /channel social off.  Handle_OP_Emote never echoes an emote to its own
	// sender, so this only ever drops other people's.
	if (IsTrilogyChannelOff(1)) return;

	m_tzs->SendToSession(m_session_key, 0x1520,
	                     reinterpret_cast<const uint8_t*>(line), n + 1);
}

// ============================================================
// /channel — v29c's text-channel toggle.
//
// The command handler (eqgame.exe 0x4a7d99, command row 31, not GM-gated)
// matches its argument, singular or plural, and 0x4cc908 sends the channel as
// one byte on 0x7020:
//
//   social(s) 1   gsay(s) 2   shout(s) 3   auction(s) 4   ooc(s) 5
//   tell(s) / msg(s) 7
//
// Anything else prints "Format to toggle text channel on/off is: channel
// <channel>" and sends an empty 0x7120 (0x4d0bb6), which is taken here as a
// request for the current state.  The client parses no reply to either opcode
// and stores nothing itself, so the toggle can only be the server's: it decides
// what reaches the client and says so in text.  The numbers are the
// ChannelMessage chan_num values; socials are the 0x1520 emote lines.
//
// This is not the Options-panel filter set (0xff21, HandleServerFilter).  Those
// are client-side filters the server mirrors only under /serverfilter on, and
// every 0xff21 rewrites them, so a /channel toggle stored there would not last.
// Tells have no panel option at all.
// ============================================================
namespace {
struct TrilogyChannelName { uint8_t chan; const char* name; const char* what; };
constexpr TrilogyChannelName kTrilogyChannels[] = {
	{ 1, "social",  "socials" },
	{ 7, "tell",    "tells" },
	{ 2, "gsay",    "group messages" },
	{ 3, "shout",   "shouts" },
	{ 4, "auction", "auctions" },
	{ 5, "ooc",     "out of character messages" },
};
constexpr const char* kTrilogyChannelsBucket = "trilogy_channels_off";

const TrilogyChannelName* FindTrilogyChannel(uint8_t chan)
{
	for (const auto& c : kTrilogyChannels) {
		if (c.chan == chan) return &c;
	}
	return nullptr;
}
} // namespace

bool TrilogyClient::IsTrilogyChannelOff(uint8_t chan)
{
	if (!m_channels_off_loaded) {
		m_channels_off        = Strings::ToUnsignedInt(GetBucket(kTrilogyChannelsBucket));
		m_channels_off_loaded = true;
	}
	return chan < 32 && (m_channels_off & (1u << chan)) != 0;
}

void TrilogyClient::ToggleTrilogyChannel(uint8_t chan)
{
	const auto* c = FindTrilogyChannel(chan);
	if (!c) {
		LogInfo("[TrilogyChannel] char={} unknown channel {} — ignored", GetCleanName(), chan);
		return;
	}

	const bool now_off = !IsTrilogyChannelOff(chan);
	if (now_off) {
		m_channels_off |= (1u << chan);
	} else {
		m_channels_off &= ~(1u << chan);
	}

	if (m_channels_off) {
		SetBucket(kTrilogyChannelsBucket, std::to_string(m_channels_off));
	} else {
		DeleteBucket(kTrilogyChannelsBucket);
	}

	Message(Chat::Yellow, fmt::format("You will {} receive {}.",
		now_off ? "no longer" : "now", c->what).c_str());
	LogInfo("[TrilogyChannel] char={} {} {} (mask=0x{:x})",
	        GetCleanName(), c->name, now_off ? "OFF" : "ON", m_channels_off);
}

void TrilogyClient::ReportTrilogyChannels()
{
	std::string line = "Text channels:";
	const char* sep  = " ";
	for (const auto& c : kTrilogyChannels) {
		line += fmt::format("{}{} {}", sep, c.name, IsTrilogyChannelOff(c.chan) ? "OFF" : "on");
		sep = ", ";
	}
	Message(Chat::Yellow, line.c_str());
}

// ============================================================
// HandleAnimation — OP_Animation (server → Trilogy client).
//
// Sent by Mob::DoAnim to broadcast entity animations (spell casting
// body gesture, melee swings, etc.) to nearby clients.
//
// EQEmu Animation_Struct: { uint16 spawnid, uint8 speed, uint8 action } = 4 bytes
// Trilogy Attack_Struct (OP_Attack 0x9f20): { int32 spawn_id, int8 type, int8[7] unknown } = 12 bytes
//
// The client plays dword @4 as the animation at float speed @8 (0x496743
// compare 0x209f → 0x48ed3b), one at a time per spawn: trilogy_swings.h.
// ============================================================
void TrilogyClient::HandleAnimation(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::Animation_Struct)) return;
	const auto* emu = reinterpret_cast<const ::Animation_Struct*>(app->pBuffer);

	// Combat-event visibility filter — drop swings from sources too far from
	// the observing player to be visually relevant.  Animation has no target
	// field; source-only check.
	if (!IsCombatEventCloseToObserver(emu->spawnid, 0))
		return;

	// The gesture of a bolt whose projectile packet has just gone out: the
	// client makes it by itself.
	if (m_bolt_gesture_spawn) {
		const bool same = emu->action == kBoltGesture &&
			static_cast<uint32_t>(TranslateId(emu->spawnid)) == m_bolt_gesture_spawn &&
			SwingClock() - m_bolt_gesture_ms < 50;
		m_bolt_gesture_spawn = 0;
		if (same) return;
	}

	// SendDueSwings puts it on the wire this Tick, or when the spawn's swing
	// before it has ended.
	m_swings.Add(TranslateId(emu->spawnid), emu->action, AnimLength(emu->spawnid, emu->action), SwingClock());
}

// ============================================================
// HandleOutgoingConsider — OP_Consider (server → Trilogy client).
//
// EQEmu sends Consider_Struct: { uint32 playerid, targetid, faction (1-9
// post-swap), level (con color), int32 cur_hp, max_hp, uint8 pvpcon }.
// Trilogy expects: { int32 playerid, targetid, faction (hex), unknown_c[3],
//   unworthy }.
//
// After EQEmu's swap, factions 1-9 map 1:1 to the client's nine con lines.
// The client buckets the int32 @8 (0x496743 compare 0x2137 → 0x4c8ebe →
// 0x4c8aba): >=1100 ally, >=750 warmly, >=500 kindly, >=100 amiable,
// >=0 indifferent, >=-100 apprehensive, >=-500 dubious, >=-750 threatening,
// else scowls.  So: ally=0x500, warmly=0x300, kindly=0x200, amiable=0x100,
// indifferent=0x0, apprehensive=0xFFFFFFFF, dubious=0xFFFFFF00,
// threatening=0xFFFFFE00, scowls=0xFFFFFD00.
// ============================================================

void TrilogyClient::HandleOutgoingConsider(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::Consider_Struct)) return;
	const auto* emu = reinterpret_cast<const ::Consider_Struct*>(app->pBuffer);

	static const int32_t kFactionHex[10] = {
		0x00000000, // 0 = unused
		0x00000500, // 1 = ally
		0x00000300, // 2 = warmly
		0x00000200, // 3 = kindly
		0x00000100, // 4 = amiable
		0x00000000, // 5 = indifferent
		(int32_t)0xFFFFFD00, // 6 = scowls (< -750)
		(int32_t)0xFFFFFE00, // 7 = threatening
		(int32_t)0xFFFFFF00, // 8 = dubious
		(int32_t)0xFFFFFFFF, // 9 = apprehensive (-100..-1)
	};

	uint32_t fac = emu->faction;
	int32_t hex_faction = (fac < 10) ? kFactionHex[fac] : 0;

	Trilogy::structs::Consider_Struct out{};
	memset(&out, 0, sizeof(out));
	out.playerid = static_cast<int32_t>(TranslateId(emu->playerid));
	out.targetid = static_cast<int32_t>(emu->targetid);
	out.faction  = hex_faction;

	m_tzs->SendToSession(m_session_key, 0x3721,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// ============================================================
// HandleExpUpdate — OP_ExpUpdate (server → Trilogy client).
//
// EQEmu ExpUpdate_Struct: { uint32 exp, uint32 aaxp } = 8 bytes.
// Trilogy ExpUpdate_Struct: { uint32 exp } = 4 bytes.
//
// The v29c client expects RAW cumulative experience here and computes the
// XP-bar fill internally using its own GetEXPForLevel formula (0x496743
// case 0x2199 stores the dword as the profile's exp; 0x43b010 subtracts the
// 0x4807fc level base from it).  EQEmu pre-
// computes a 0-330 ratio in `emu->exp` (exp.cpp:874), but that's wrong for
// v29c: at level 2+ the small value underflows when the client subtracts the
// level's base exp, and the bar clips to either 0 or 100% (never the right
// percentage).  Use the cumulative value from m_pp.exp, which Client::SetEXP
// sets BEFORE dispatching this packet.
// ============================================================

void TrilogyClient::HandleExpUpdate(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::ExpUpdate_Struct)) return;

	Trilogy::structs::ExpUpdate_Struct out{};
	out.exp = GetEXP();

	m_tzs->SendToSession(m_session_key, 0x9921,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// ============================================================
// HandleLevelUpdate — OP_LevelUpdate (server → Trilogy client).
//
// EQEmu LevelUpdate_Struct:   { uint32 level, level_old, exp } = 12 bytes.
// Trilogy LevelUpdate_Struct: { uint32 level, level_old, exp } = 12 bytes.
//
// The v29c handler (eqgame.exe 0x49494e) reads three dwords: the new level,
// the old level and the cumulative exp.  It ignores the packet unless the new
// level is greater than the current one (signed dword compare), gives +5
// training points when new > old, stores the low byte as the level, and
// writes the exp dword into the profile.  We used to send a 2-byte
// { level, can_delevel = 1 }, so the client read 0x0100 | level plus whatever
// followed in the buffer: the level always applied, but the old-level and exp
// dwords were stray bytes — +5 training points or not depending on them, and
// a garbage exp until the next OP_ExpUpdate.
//
// exp is the cumulative value, the same as OP_ExpUpdate (see HandleExpUpdate
// and PP offset 64).  On a level gained or lost through SetEXP it is still the
// previous total here — Client::SetEXP calls SetLevel before it stores the new
// exp — and the OP_ExpUpdate it sends right after carries the new one.
//
// De-level (new < old): the client drops a plain update, since the new level
// is not above the current one.  For that case alone we keep what the 2-byte
// packet did by accident: dword0 = 0x100 | level is above any level byte, so
// it applies and the low byte becomes the level, and dword1 = dword0 means no
// training points.  Side effect, as before: the client's highest-level byte
// (PP 4172, read by 0x41a3e9) is set to the new, lower level.  EQEmu's "old"
// is the highest level reached (m_pp.level2, see Client::SetLevel), so this
// branch also takes re-gaining a level lost earlier; that update would apply
// either way, and SetLevel grants no points below level2, so neither does
// the client.
// ============================================================

void TrilogyClient::HandleLevelUpdate(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::LevelUpdate_Struct)) return;
	const auto* emu = reinterpret_cast<const ::LevelUpdate_Struct*>(app->pBuffer);

	Trilogy::structs::LevelUpdate_Struct out{};
	if (emu->level >= emu->level_old) {
		out.level     = emu->level;
		out.level_old = emu->level_old;
	} else {
		out.level     = (emu->level & 0xFF) | 0x100;
		out.level_old = out.level;
	}
	out.exp = GetEXP();

	m_tzs->SendToSession(m_session_key, 0x9821,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// ============================================================
// HandleMoneyOnCorpse — OP_MoneyOnCorpse (server → Trilogy client).
//
// EQEmu moneyOnCorpseStruct and Trilogy MoneyOnCorpse_Struct are
// byte-for-byte identical (20 bytes) — pass through directly, except
// for the response byte (below).
// ============================================================

void TrilogyClient::HandleMoneyOnCorpse(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::moneyOnCorpseStruct)) return;

	uint8_t buf[sizeof(::moneyOnCorpseStruct)];
	std::memcpy(buf, app->pBuffer, sizeof(buf));

	// v29c knows four responses (eqgame.exe 0x464e5b): 1 and 3 open the loot
	// window, 0 ("Someone is already looting that corpse.") and 2 ("You may
	// not loot this corpse at this time.") refuse.  Anything else is skipped
	// WITHOUT clearing the pending loot corpse (ds:0x6e4dc0), so the client
	// stops sending loot requests until it zones: every later right-click on
	// a corpse falls through to /consider, "It is futile to consider the
	// dead...".  EQEmu's TooFar (5), Hostiles (4) and LootAll (6) are those
	// unknown values: send them as 2, and say why for TooFar.
	uint8_t response = buf[0];
	if (response != 0 && response != 1 && response != 2 && response != 3) {
		LogInfo("[TRILOGY-LOOT] MoneyOnCorpse response [{}] unknown to v29c, sent as 2", response);
		if (response == static_cast<uint8_t>(LootResponse::TooFar)) {
			Message(Chat::White, "You are too far away to loot that corpse.");
		}
		response = 2;
		buf[0]   = response;
	}

	// Tracked for InputHoldActive.
	if (response == 1 || response == 3) {
		m_loot_window_open = true;
		m_loot_corpse_id   = 0;
	}

	m_tzs->SendToSession(m_session_key, 0x5020, buf,
	                     static_cast<uint32_t>(sizeof(buf)));

	// On 1 and 3 the client adds these coins to its purse itself (0x464e5b), and
	// Corpse::MakeLootRequestPackets has just added the same ones to the
	// PlayerProfile.  Move the baseline along, or Tick() relays them a second time.
	if (response == 1 || response == 3) {
		const auto* money = reinterpret_cast<const ::moneyOnCorpseStruct*>(app->pBuffer);
		m_tzs->AdvanceMoneyBaseline(m_session_key,
		                            static_cast<int32_t>(money->copper), static_cast<int32_t>(money->silver),
		                            static_cast<int32_t>(money->gold),   static_cast<int32_t>(money->platinum));
	}
}

bool TrilogyClient::InputHoldActive() const
{
	bool looting = m_loot_window_open;
	if (looting && m_loot_corpse_id != 0) {
		// Once the corpse is known, the window only counts while that corpse
		// still exists and is still being looted by us.
		Corpse* c = entity_list.GetCorpseByID(m_loot_corpse_id);
		looting = c && c->IsBeingLootedBy(const_cast<TrilogyClient*>(this));
	}
	return IsCasting() || looting || m_tzs->IsSessionTrading(m_session_key);
}

// The client keeps the number of the running discipline on its own actor
// (+0x2dc) and uses it for three things: Resistant raises the resists it shows
// (0x41a7a0 and four like it), Puretone lets a bard sing without the instrument
// (0x423edb), and Unholy Aura and Puretone raise what it works out for Harm
// Touch and Denon's Desperate Dirge (0x420505).
void TrilogyClient::SyncDiscipline()
{
	if (m_is_zoning) return;

	uint32_t running = 0;
	for (int i = 0; i < GetMaxTotalSlots() && running == 0; ++i) {
		if (IsValidSpell(buffs[i].spellid))
			running = TrilogyDisciplineIndex(GetClass(), buffs[i].spellid);
	}

	if (running == m_sent_discipline) return;
	m_sent_discipline = running;
	m_tzs->SendToSession(m_session_key, 0xf221,
	                     reinterpret_cast<const uint8_t*>(&running), sizeof(running));
	LogInfo("[TrilogyClient] discipline [{}] sent to {}", running, GetName());
}

// The client fades rain and snow out separately, each with its own "off"
// packet, and keeps only the last weather packet of a frame (0x40c30a).  So
// stop what is showing first, and start the next kind once it has faded.
void TrilogyClient::SyncWeather()
{
	if (m_is_zoning || m_weather_want == m_weather_shown) return;
	if (m_weather_wait.Enabled() && !m_weather_wait.Check(false)) return;
	m_weather_wait.Disable();

	uint8_t out[8] = {};
	if (m_weather_shown != 0) {
		out[0] = m_weather_shown == 2 ? 1 : 0;
		m_weather_shown = 0;
		m_weather_wait.Start(10000);
	}
	else {
		out[0] = m_weather_want == 2 ? 1 : 0;
		out[4] = m_weather_level;
		m_weather_shown = m_weather_want;
	}
	m_tzs->SendToSession(m_session_key, 0x3621, out, sizeof(out));
}

// /stopsong or a cancelled cast (0x7f21 from the client).  Mob::InterruptSpell
// tells everyone about a cancelled cast, but says nothing about a song that was
// already playing.  The client writes that line itself for others to see
// (0x4279b4 sends it as 0x21d3), so send it from here.
void TrilogyClient::StopCastForClient()
{
	const bool playing = HasActiveSong();

	EQApplicationPacket stop(OP_ManaChange, 0);
	Handle_OP_ManaChange(&stop);
	if (!playing) return;

	const char* name = GetCleanName();
	EQApplicationPacket out(OP_InterruptCast,
	                        static_cast<uint32>(sizeof(InterruptCast_Struct) + strlen(name) + 1));
	auto* ic = reinterpret_cast<InterruptCast_Struct*>(out.pBuffer);
	ic->messageid = SONG_ENDS_OTHER;
	ic->spawnid   = GetID();
	strcpy(ic->message, name);
	entity_list.QueueCloseClients(this, &out, true, RuleI(Range, SongMessages), nullptr, true, FilterPCSpells);
}

void TrilogyClient::FlushDeferredMana()
{
	if (!m_deferred_mana || InputHoldActive()) return;
	m_deferred_mana = false;

	Trilogy::structs::ManaChange_Struct out{};
	const uint32_t mana = static_cast<uint32_t>(GetMana());
	out.new_mana = static_cast<uint16_t>(mana > 0xFFFFu ? 0xFFFFu : mana);
	out.spell_id = 0;
	m_tzs->SendToSession(m_session_key, 0x7f21,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// ============================================================
// HandleOutgoingLootItem — OP_LootItem echo (server → Trilogy client).
//
// EQEmu echoes LootingItem_Struct after processing a loot request.
// The Trilogy client expects the same 16-byte struct on opcode 0xa020.
// Translate entity IDs (lootee/looter) using TranslateId.
// ============================================================

void TrilogyClient::HandleOutgoingLootItem(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::LootingItem_Struct)) return;
	const auto* emu = reinterpret_cast<const ::LootingItem_Struct*>(app->pBuffer);

	const uint32_t in_lootee = static_cast<uint32_t>(emu->lootee);
	const uint32_t in_looter = static_cast<uint32_t>(emu->looter);
	const uint32_t tr_lootee = TranslateId(in_lootee);
	const uint32_t tr_looter = TranslateId(in_looter);

	// Reverse the emu→wire loot slot mapping so the echo carries the same wire
	// slot the client sent us.  A slot we never sent stays -1, which the client
	// reads as "you may not loot that item" (0x4960f2) instead of removing
	// another one from the window.
	const int16_t echo_wire_slot = m_loot_slots.WireSlot(static_cast<int16_t>(emu->slot_id));

	m_pending_echo_out = {};
	m_pending_echo_out.lootee    = static_cast<int32_t>(tr_lootee);
	m_pending_echo_out.looter    = static_cast<int32_t>(tr_looter);
	m_pending_echo_out.slot_id   = echo_wire_slot;
	m_pending_echo_out.auto_loot = static_cast<int32_t>(emu->auto_loot);
	m_pending_loot_echo = true;

	LogInfo("[TRILOGY-LOOT] HandleOutgoingLootItem queued: emu_slot={} → wire_slot={} lootee {}→{} looter {}→{} auto={}",
	        emu->slot_id, m_pending_echo_out.slot_id,
	        in_lootee, tr_lootee,
	        in_looter, tr_looter,
	        m_pending_echo_out.auto_loot);
	if (tr_lootee == 0 || tr_looter == 0) {
		LogInfo("[TRILOGY-LOOT] WARN HandleOutgoingLootItem: zero entity id after translate (lootee={} looter={}) — v29c may stall",
		        tr_lootee, tr_looter);
	}
	// Echo is sent by FlushPendingLootEcho() — either after the item delivery
	// packet (success path) or at OP_LootComplete (error / no-item path).
	// Item first, then echo (server-side ordering choice).
}

void TrilogyClient::FlushPendingLootEcho()
{
	if (!m_pending_loot_echo) {
		LogInfo("[TRILOGY-LOOT] FlushPendingLootEcho: no pending echo (skipped)");
		return;
	}
	m_pending_loot_echo = false;
	LogInfo("[TRILOGY-LOOT] FlushPendingLootEcho sending 0xa020: wire_slot={} lootee={} looter={} auto={}",
	        m_pending_echo_out.slot_id,
	        m_pending_echo_out.lootee,
	        m_pending_echo_out.looter,
	        m_pending_echo_out.auto_loot);
	m_tzs->SendToSession(m_session_key, 0xa020,
	                     reinterpret_cast<const uint8_t*>(&m_pending_echo_out),
	                     static_cast<uint32_t>(sizeof(m_pending_echo_out)));
}

// ============================================================
// v29c cursor — deliveries, and the cursor rows behind them.
//
// The client keeps a list of its own for items sent with 0x7821 (0x7921 for a
// bag, 0x7a21 for a book), but destroys one whose id is already on the cursor or
// on that list (0x494884).  Two of the same gem bought in a row lost the second
// one that way.  So we hold them and send the next when the cursor is empty; see
// trilogy_cursor.h.
// ============================================================

bool BuildClassicItemFromInst(const EQ::ItemInstance* inst,
                              Trilogy::structs::ClassicItem_Struct& ci, int16_t equip_slot);

// What is in the bag about to be sent, if it is the front cursor row: only that
// one can hold anything (BagContentBase).  True if something was sent.
bool TrilogyClient::SendCursorBagContents(uint32_t bag_item_id, int key)
{
	auto r = database.QueryDatabase(fmt::format(
	    "SELECT c.`slotid`, c.`itemid`, c.`charges` FROM `inventory` c "
	    "INNER JOIN `inventory` b ON b.`charid`=c.`charid` AND b.`slotid`={} AND b.`itemid`={} "
	    "WHERE c.`charid`={} AND c.`slotid` BETWEEN {} AND {} ORDER BY c.`slotid`",
	    TrilogyCursor::kCursorSlot, bag_item_id, CharacterID(),
	    TrilogyCursor::kCursorBagBase, TrilogyCursor::kCursorBagBase + 9));
	if (!r.Success()) return false;

	bool any = false;
	for (auto row = r.begin(); row != r.end(); ++row) {
		const int   index   = Strings::ToInt(row[0]) - TrilogyCursor::kCursorBagBase;
		const int16 charges = static_cast<int16>(Strings::ToInt(row[2]));
		auto*       inst    = database.CreateItem(Strings::ToUnsignedInt(row[1]), charges);
		if (!inst) continue;
		if (charges == 0x7FFF)                        inst->SetCharges(-1);
		else if (charges == 0 && inst->IsStackable()) inst->SetCharges(1);

		Trilogy::structs::ClassicItem_Struct ci{};
		if (BuildClassicItemFromInst(inst, ci, TrilogyCursor::BagContentWireSlot(key, index))) {
			m_tzs->SendToSession(m_session_key, TrilogyCursor::CursorOpcode(ci.itemclass),
			                     reinterpret_cast<const uint8_t*>(&ci), static_cast<uint32_t>(sizeof(ci)));
			LogInfo("[TRILOGY-LOOT] Cursor bag {}: sent content item_id={} index={} key={}",
			        bag_item_id, inst->GetItem()->ID, index, key);
			any = true;
		}
		safe_delete(inst);
	}
	return any;
}

void TrilogyClient::SendCursorDelivery(const TrilogyCursor::Delivery* d)
{
	if (!d) return;
	LogInfo("[TRILOGY-LOOT] Cursor free — sending op=0x{:04x} item_id={} charges={} ({} bytes); waiting={}",
	        d->opcode, d->item_id, d->charges, d->wire.size(), m_cursor_queue.Waiting());

	std::vector<uint8_t> wire = d->wire;
	if (d->opcode == TrilogyCursor::CursorOpcode(1) &&
	    wire.size() == sizeof(Trilogy::structs::ClassicItem_Struct) &&
	    SendCursorBagContents(d->item_id, m_cursor_bag_key)) {
		reinterpret_cast<Trilogy::structs::ClassicItem_Struct*>(wire.data())->equipslot =
		    TrilogyCursor::BagWireSlot(m_cursor_bag_key);
		m_cursor_bag_key = (m_cursor_bag_key + 1) % TrilogyCursor::kBagKeys;
	}
	m_tzs->SendToSession(m_session_key, d->opcode, wire.data(), static_cast<uint32_t>(wire.size()));
}

void TrilogyClient::SettleCursorDeliveries()
{
	SendCursorDelivery(m_cursor_queue.Settle());
}

void TrilogyClient::EnqueueOrSendSummonedItem(uint16_t opcode, uint32_t item_id, int16_t charges,
                                              const uint8_t* wire, uint32_t size)
{
	if (!wire || size == 0) return;

	const bool  is_bag = opcode == TrilogyCursor::CursorOpcode(1);
	const auto* now    = m_cursor_queue.Offer(
	    {item_id, charges, std::vector<uint8_t>(wire, wire + size), opcode, is_bag});
	if (!now && !is_bag) {
		LogInfo("[TRILOGY-LOOT] Cursor busy (item_id={}) — holding OP_SummonedItem item_id={}; waiting={}",
		        m_cursor_queue.ItemId(), item_id, m_cursor_queue.Waiting());
	}
	SendCursorDelivery(now);
}

void TrilogyClient::OnClientCursorPulled()
{
	m_cursor_queue.Pulled();
}

void TrilogyClient::OnClientCursorHolding(uint32_t item_id, int16_t charges)
{
	m_cursor_queue.Holding(item_id, charges);
}

void TrilogyClient::OnClientCursorCleared()
{
	SendCursorDelivery(m_cursor_queue.Cleared());
}

bool TrilogyClient::OnClientRefusedDuplicate()
{
	return m_cursor_queue.RefusedDuplicate();
}

int TrilogyClient::AllocCursorDbSlot(uint32 char_id)
{
	auto r = database.QueryDatabase(fmt::format(
	    "SELECT COALESCE(MAX(`slotid`), 0) FROM `inventory` WHERE `charid`={} AND "
	    "(`slotid`={} OR `slotid` BETWEEN {} AND {})",
	    char_id, TrilogyCursor::kCursorSlot,
	    TrilogyCursor::kCursorQueueBegin, TrilogyCursor::kCursorQueueEnd));
	if (!r.Success() || r.RowCount() == 0) return -1;
	const int last = Strings::ToInt(r.begin()[0]);
	if (last == 0) return TrilogyCursor::kCursorSlot;
	if (last == TrilogyCursor::kCursorSlot) return TrilogyCursor::kCursorQueueBegin + 1;
	return last < TrilogyCursor::kCursorQueueEnd ? last + 1 : -1;
}

bool TrilogyClient::StoreItemOnCursor(const EQ::ItemInstance& inst)
{
	const int slot = AllocCursorDbSlot(CharacterID());
	if (slot < 0) {
		LogError("[TrilogyClient] StoreItemOnCursor char={} item={}: no cursor row available",
		         CharacterID(), inst.GetItem() ? inst.GetItem()->ID : 0);
		return false;
	}
	if (!database.SaveInventory(CharacterID(), &inst, static_cast<int16>(slot))) return false;
	RebuildCursorFromDB();
	return true;
}

void TrilogyClient::RebuildCursorFromDB()
{
	auto& inv = GetInv();
	while (!inv.CursorEmpty()) {
		auto* old = inv.PopItem(EQ::invslot::slotCursor);
		safe_delete(old);
	}

	auto r = database.QueryDatabase(fmt::format(
	    "SELECT `slotid`, `itemid`, `charges`, `color`, `augslot1`, `augslot2`, `augslot3`, "
	    "`augslot4`, `augslot5`, `augslot6` FROM `inventory` WHERE `charid`={} AND "
	    "(`slotid`={} OR `slotid` BETWEEN {} AND {} OR `slotid` BETWEEN {} AND {}) ORDER BY `slotid`",
	    CharacterID(), TrilogyCursor::kCursorSlot,
	    TrilogyCursor::kCursorBagBase, TrilogyCursor::kCursorBagBase + 9,
	    TrilogyCursor::kCursorQueueBegin, TrilogyCursor::kCursorQueueEnd));
	if (!r.Success()) return;

	EQ::ItemInstance* front = nullptr; // row 33, held back until its contents are in
	auto push_front_item = [&] {
		if (front) inv.PushCursor(*front);
		safe_delete(front);
	};
	for (auto row = r.begin(); row != r.end(); ++row) {
		const int slot = Strings::ToInt(row[0]);
		uint32    aug[6];
		for (int i = 0; i < 6; ++i) aug[i] = Strings::ToUnsignedInt(row[4 + i]);
		const int16 charges = static_cast<int16>(Strings::ToInt(row[2]));
		auto* inst = database.CreateItem(Strings::ToUnsignedInt(row[1]), charges,
		                                 aug[0], aug[1], aug[2], aug[3], aug[4], aug[5]);
		if (!inst) continue;
		inst->SetColor(Strings::ToUnsignedInt(row[3]));
		if (charges == 0x7FFF)                      inst->SetCharges(-1);
		else if (charges == 0 && inst->IsStackable()) inst->SetCharges(1);

		if (slot == TrilogyCursor::kCursorSlot) {
			front = inst;
			continue;
		}
		if (slot < TrilogyCursor::kCursorQueueBegin) {
			if (front && front->IsClassBag())
				front->PutItem(static_cast<uint8>(slot - TrilogyCursor::kCursorBagBase), *inst);
		} else {
			push_front_item();
			inv.PushCursor(*inst);
		}
		safe_delete(inst);
	}
	push_front_item();
}

// ============================================================
// Corpse loot slot renumbering + retransmit dedup.
// See header for full rationale.
// ============================================================

void TrilogyClient::ResetLootSession()
{
	m_loot_slots.Reset();
	m_last_loot_lootee    = 0;
	m_last_loot_wire_slot = -1;
	m_last_loot_ts_ms     = 0;
}

int16_t TrilogyClient::AssignLootWireSlot(int16_t emu_slot)
{
	const int16_t wire = m_loot_slots.Assign(emu_slot);
	if (wire == TrilogyLoot::kNone) {
		LogInfo("[TRILOGY-LOOT] AssignLootWireSlot: v29c 30-slot corpse array full, "
		        "dropping emu_slot={} (over-cap items are invisible to the client)",
		        emu_slot);
	}
	return wire;
}

int16_t TrilogyClient::LookupLootEmuSlot(int16_t wire_slot) const
{
	return m_loot_slots.EmuSlot(wire_slot);
}

bool TrilogyClient::IsDuplicateLootItem(uint32_t lootee, int16_t wire_slot)
{
	const uint64_t now_ms = static_cast<uint64_t>(
	    std::chrono::duration_cast<std::chrono::milliseconds>(
	        std::chrono::steady_clock::now().time_since_epoch()).count());

	if (lootee == m_last_loot_lootee && wire_slot == m_last_loot_wire_slot &&
	    (now_ms - m_last_loot_ts_ms) <= kLootDedupWindowMs) {
		LogInfo("[TRILOGY-LOOT] IsDuplicateLootItem: dropping ARQ retransmit "
		        "lootee={} wire_slot={} age_ms={} (window={}ms)",
		        lootee, wire_slot, (now_ms - m_last_loot_ts_ms), kLootDedupWindowMs);
		return true;
	}

	m_last_loot_lootee    = lootee;
	m_last_loot_wire_slot = wire_slot;
	m_last_loot_ts_ms     = now_ms;
	return false;
}

bool TrilogyClient::IsDuplicateEnvDamage(uint8_t dmgtype, int32_t damage)
{
	const uint64_t now_ms = static_cast<uint64_t>(
	    std::chrono::duration_cast<std::chrono::milliseconds>(
	        std::chrono::steady_clock::now().time_since_epoch()).count());

	if (dmgtype == m_last_env_dmgtype && damage == m_last_env_damage &&
	    (now_ms - m_last_env_ts_ms) <= kEnvDamageDedupWindowMs) {
		LogInfo("[TrilogyEnvDmg] IsDuplicateEnvDamage: dropping ARQ retransmit "
		        "dmgtype={} damage={} age_ms={} (window={}ms)",
		        dmgtype, damage, (now_ms - m_last_env_ts_ms), kEnvDamageDedupWindowMs);
		return true;
	}

	m_last_env_dmgtype = dmgtype;
	m_last_env_damage  = damage;
	m_last_env_ts_ms   = now_ms;
	return false;
}

// ============================================================
// HandleEnvDamage — apply one client-reported environmental damage tick.
//
// Drowning, lava, falling and traps are all client-authoritative on v29c: the
// client decides it hurt itself and reports the amount up as OP_Action (0x5820)
// with the type in Action_Struct::type.  The simplest server would just apply
// it (`SetHP(GetHP() - s->damage)`); we go
// through the stock Client::Handle_OP_EnvDamage instead so Trilogy inherits the
// whole modern path — GM / invulnerability absorption, fall damage cancelled
// when landing in liquid, ReduceFallDamage bonuses, EnvironmentDamageMulipliter,
// EVENT_ENVIRONMENTAL_DAMAGE, traps breaking invis/sneak, Death() at 0 HP, and
// the SendHPUpdate that the client waits on before it will report another tick.
//
// Until this existed nothing consumed 0x5820 at all: the packets fell through to
// the UNHANDLED logger, the server's HP never moved, and the player only died
// because the CLIENT tracked its own HP locally and eventually sent OP_Death.
// ============================================================
void TrilogyClient::HandleEnvDamage(uint8_t dmgtype, int32_t damage, int16_t detail)
{
	const uint64_t now_ms = static_cast<uint64_t>(
	    std::chrono::duration_cast<std::chrono::milliseconds>(
	        std::chrono::steady_clock::now().time_since_epoch()).count());

	// Zone-in grace.  Modern EQEmu opens Handle_OP_EnvDamage with
	//   if (!ClientFinishedLoading()) { SetHP(GetHP() - 1); return; }
	// (client_packet.cpp:6415) so a client that
	// is still loading cannot hurt itself.  That guard is inert for Trilogy —
	// InitTrilogyFields sets conn_state = ClientConnectFinished immediately, so
	// ClientFinishedLoading() is true before the client has even received its
	// PlayerProfile — so reproduce the intent with our own window.  It matters
	// most for falling damage, which the client can report while it is still
	// settling onto the arrival Z we sent it.
	//
	// The 1 HP is not decoration: both upstream paths carry the comment "needed
	// or else the client wont acknowledge" — without an HP change coming back the
	// client keeps re-reporting the same tick.
	if (m_zonein_ms && (now_ms - m_zonein_ms) < kEnvDamageZoneInGraceMs) {
		LogInfo("[TrilogyEnvDmg] absorbing damage={} dmgtype={} during zone-in grace "
		        "({} ms in, window={}ms)",
		        damage, dmgtype, (now_ms - m_zonein_ms), kEnvDamageZoneInGraceMs);
		SetHP(GetHP() - 1);
		return;
	}

	// ARQ retransmits are normal at 75-250 ms and this handler MUTATES HP, so a
	// duplicate is not a harmless replay — it double-charges the player.
	if (IsDuplicateEnvDamage(dmgtype, damage)) {
		return;
	}

	EQApplicationPacket pkt(OP_EnvDamage, sizeof(EnvDamage2_Struct));
	auto* ed     = reinterpret_cast<EnvDamage2_Struct*>(pkt.pBuffer);
	ed->id       = GetID();
	ed->damage   = static_cast<uint32>(damage);
	ed->dmgtype  = dmgtype;
	ed->constant = 0xFFFF;

	LogInfo("[TrilogyEnvDmg] char='{}' dmgtype={} damage={} hp_before={}/{}",
	        GetCleanName(), dmgtype, damage, GetHP(), GetMaxHP());

	const int64 hp_before = GetHP();
	m_env_death = dmgtype < EQ::constants::EnvironmentalDamage::Trap ? dmgtype : 0;
	Handle_OP_EnvDamage(&pkt);
	m_env_death = 0;

	// Show it to those nearby: "X was injured by falling."  Not when the damage
	// was absorbed (1 HP is taken then, see above), and a death says it itself.
	const int64 taken = hp_before - GetHP();
	if (dead || GetHP() <= 0 || taken <= 0 || (taken == 1 && damage > 1)) return;

	EQApplicationPacket hit(OP_Damage, sizeof(CombatDamage_Struct));
	auto* cd    = reinterpret_cast<CombatDamage_Struct*>(hit.pBuffer);
	cd->target  = GetID();
	cd->source  = 0;
	cd->type    = dmgtype;
	cd->spellid = static_cast<uint16>(detail); // the kind of trap, or 0
	cd->damage  = static_cast<uint32>(taken);
	entity_list.QueueCloseClients(this, &hit, true, RuleI(Range, DamageMessages));
}

void TrilogyClient::DieFromClient(Mob* killer, int32_t damage, uint8_t type)
{
	m_env_death = type >= EQ::constants::EnvironmentalDamage::Lava &&
	              type <  EQ::constants::EnvironmentalDamage::Trap ? type : 0;
	Death(killer, damage, UINT16_MAX, EQ::skills::SkillHandtoHand, KilledByTypes::Killed_NPC);
	m_env_death = 0;
}

// The client asks for 20 seconds, prints "You are now player kill and follow the
// ways of Discord" on Yes, and says nothing on No.
void TrilogyClient::AskPVP()
{
	if (GetPVP() || m_is_zoning) {
		SetPVP(true);
		return;
	}
	m_pvp_asked_ms = SwingClock();
	m_tzs->SendToSession(m_session_key, 0xcf21, nullptr, 0);
}

void TrilogyClient::HandlePVPAnswer()
{
	const bool open = m_pvp_asked_ms && SwingClock() - m_pvp_asked_ms < 30000;
	m_pvp_asked_ms = 0;
	if (open) SetPVP(true, false);
}

// ============================================================
// Bot ^invgive cursor bridge — thin wrappers around the TrilogyZoneServer
// helpers so bot_commands/inventory.cpp can call them via Client*.
// See trilogy_zone.cpp:MaterializeCursorForBotTrade for the full rationale.
// ============================================================
int TrilogyClient::MaterializeCursorForBotTrade()
{
	return m_tzs ? m_tzs->MaterializeCursorForBotTrade(this) : -1;
}

void TrilogyClient::FinalizeCursorAfterBotTrade(int src_db)
{
	if (m_tzs) m_tzs->FinalizeCursorAfterBotTrade(this, src_db);
}

// ============================================================
// SendSensedTrap — Sense Traps found something (0xf421)
//
// The client (0x496060) turns the player to face the spot and prints "You sense
// a trap in this direction".  8 bytes, Y first: it hands them to its heading
// routine 0x4a47f9 after the player's own Y and X.
// ============================================================
bool TrilogyClient::SendSensedTrap(float x, float y)
{
	const float spot[2] = { y, x };
	m_tzs->SendToSession(m_session_key, 0xf421,
	                     reinterpret_cast<const uint8_t*>(spot), sizeof(spot));
	return true;
}

// ============================================================
// HandleGroundSpawn — translate OP_GroundSpawn (EQEmu internal) to the
// v29c object spawn packet (opcode 0x3520, 240 bytes; 0x496743 compare 0x2035).
//
// Handles BOTH player-dropped ground items AND static world objects /
// tradeskill containers (forge, kiln, loom, oven, brew barrel, …), since
// EQEmu serializes both through OP_GroundSpawn / Object_Struct.
//
// EQEmu's Object_Struct carries object_name (IT*_ACTORDEF), position, drop_id,
// and object_type.  The v29c client renders the 3D model from objectname
// (0x49cdd4) and uses dropid to identify the object for interaction: its click
// (0x4cba05) sends { dropid, own spawn id } as OP_PickupItem 0x3620.
//
// EQEmu object_type values (object.h ObjectTypes): 0 = StaticLocked scenery and
// player-dropped items (both leave the wire object_type at 0), 1 = Temporary,
// and 10+ = tradeskill containers (ToolBox=10 … Forge=17 … PotteryKiln=22 …).
// A wire object_type >= ToolBox marks a crafting container.
//
// CRITICAL (as believed): a crafting/world container needs MORE than a dropped
// item to render — a sentinel itemid (17005) and several flag bytes set to
// 0x01; a dropped item leaves those zero.  Without them the client was thought
// not to render the container model — which is why setting only the "type"
// byte did nothing.  We write them here.  CLIENT DISAGREES: the spawn handler
// (0x496743 compare 0x2035) renders from name, position and heading only
// (SpawnActor at 0x49cdd4), and the click (0x4cba05) sends 0x3620 for any
// object without reading itemid or the flag bytes; the code still writes them.
// ============================================================

void TrilogyClient::HandleGroundSpawn(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::Object_Struct)) return;
	const auto* emu = reinterpret_cast<const ::Object_Struct*>(app->pBuffer);

	// Object_Struct layout (240 bytes), read off the v29c handlers
	// themselves — inbound spawn 0x49cd2f, outbound drop 0x4cb7f0,
	// pickup click 0x4cc6e5, despawn 0x49d05f:
	//   [0]   int8[4]  unknown_4b  } the client's own list-node pointers: the
	//   [4]   int8[4]  client_addr } inbound handler saves both, memcpy's the
	//                               packet over the node and restores them
	//                               (0x49cd55-0x49cda5), so bytes 0-7 on the
	//                               wire are DISCARDED.  We write 0x01 into
	//                               them for world containers, which is
	//                               therefore cosmetic.
	//   [8]   int16    itemid          (16-bit: the client writes/reads a WORD here)
	//   [12]  int32    dropid          — entity ID; the ONLY field the client
	//                                    echoes back on pickup (0x3620) and the
	//                                    key it despawns by (0x49d122)
	//   [40]  float    ypos  \  the five fields the client actually renders
	//   [44]  float    xpos   \ from: SpawnActor(objectname, y, x, bestZ(z+1)+0.5,
	//   [48]  float    zpos   / heading, 0, 0, 1, 1) at 0x49cdd4.  Nothing else
	//   [52]  float    heading/ in this struct affects whether a model appears.
	//   [56]  char[16] objectname      (e.g. "IT63_ACTORDEF\0"; the client falls
	//                                   back to IT63_ACTORDEF and then to
	//                                   RED_BLOB_ACTORDEF at 0x411380/0x41139b,
	//                                   so a bad name is always still visible)
	//   [106] int8[6]  unknown_6        (0x01 x6 for world containers)
	//   [112] int32    cost
	//   [116] Object_Data_Struct[11]   — [0] is the object itself, [1..10] the
	//                                    bag contents; 10 bytes each
	//   [122] int8[5]  unknown_5        (0x01 x5 for world containers)
	//   [228] int32    weight           — must NOT be negative: the despawn
	//                                     handler refuses to remove an object
	//                                     whose weight is < 0 (0x49d137)
	//   [232] int8[4]  unknown_12       (0x01; our container fill overruns into icon_nr/type)
	//   [236] int16    icon_nr
	//   [238] int16    type             — left 0 for a dropped item; the client
	//                                     never reads it.
	//   total = 240 bytes
	static constexpr uint32_t CLASSIC_OBJ_SIZE = 240;
	uint8_t buf[CLASSIC_OBJ_SIZE];
	memset(buf, 0, sizeof(buf));

	*reinterpret_cast<int32_t*>(buf + 12)  = static_cast<int32_t>(emu->drop_id);
	*reinterpret_cast<float*>  (buf + 40)  = emu->y;
	*reinterpret_cast<float*>  (buf + 44)  = emu->x;
	*reinterpret_cast<float*>  (buf + 48)  = emu->z;
	*reinterpret_cast<float*>  (buf + 52)  = emu->heading;
	strncpy(reinterpret_cast<char*>(buf + 56), emu->object_name, 15);
	buf[56 + 15] = '\0';

	if (emu->object_type >= ObjectTypes::ToolBox) {
		// World / tradeskill container — sentinel itemid plus these 0x01 flag bytes,
		// believed needed for the container model to render (CLIENT DISAGREES: see
		// the function header — 0x49cdd4 renders from name/position/heading only).
		*reinterpret_cast<int32_t*>(buf + 8) = 17005; // sentinel world-object item id
		memset(buf + 0,   0x01, 4);  // unknown_4b
		memset(buf + 106, 0x01, 6);  // unknown_6
		memset(buf + 122, 0x01, 5);  // unknown_5
		// 8 bytes go to the 4-byte unknown_12, deliberately overrunning into
		// icon_nr/type (safe within the 240-byte buffer).
		memset(buf + 232, 0x01, 8);

		// Diagnostic: hex-dump the full spawn packet so we can compare against
		// the client handler's reads byte-for-byte.  Without this we
		// can't tell whether the v29c client is rejecting the spawn shape (and
		// therefore treating the click as falling through to a default fallback
		// like the inventory window).
		LogInfo("[TRILOGY-TS] HandleGroundSpawn TRADESKILL drop_id={} type={} object_name='{}' (240B)",
		        emu->drop_id, emu->object_type, emu->object_name);
		const size_t row_n = 32;
		for (size_t off = 0; off < CLASSIC_OBJ_SIZE; off += row_n) {
			std::string line = fmt::format("[TRILOGY-TS] spawn @0x{:03x}:", off);
			const size_t end = std::min(off + row_n, (size_t)CLASSIC_OBJ_SIZE);
			for (size_t i = off; i < end; ++i)
				line += fmt::format(" {:02x}", buf[i]);
			LogInfo("{}", line);
		}
	} else {
		// Player-dropped ground item, or a Temporary/StaticLocked scenery object.
		//
		// Only dropid / position / name / heading go out for this case and
		// everything else stays zero — `type` included.  An earlier version set
		// type=1, which the client never reads, so nothing depended on it.
		//
		// Heading is forced to 0 (server-side choice) so all dropped weapons
		// face the same direction — the era-accurate look, a dropped weapon
		// lying north; the client does render this heading (0x49cdd4).
		// EQEmu's Object ctor copies the dropper's
		// heading (0-512 scale, not the client's), so forwarding it gave each
		// drop an arbitrary rotation.
		*reinterpret_cast<float*>(buf + 52) = 0.0f;

		// itemid (8), weight (228), type (238) and icon (236) stay at the zeros
		// from the memset.  Zero weight matters: the despawn handler bails on a
		// negative one.  EQEmu's internal Object_Struct carries no item id, and
		// the client only uses that field in its own debug print, so there is
		// nothing to gain by plumbing one through.

		LogInfo("[TrilogyClient] HandleGroundSpawn drop_id={} type={} object_name='{}' "
		        "pos=({:.1f},{:.1f},{:.1f}) zoning={}",
		        emu->drop_id, emu->object_type, emu->object_name,
		        emu->x, emu->y, emu->z, m_is_zoning ? 1 : 0);
	}

	QueueRawOrDefer(0x3520, buf, static_cast<uint32_t>(sizeof(buf)));
}

// ============================================================
// QueueRawOrDefer — send a finished wire packet now, or hold it until the
// client's 3D world exists.
//
// Anything positional sent while m_is_zoning is true is discarded by the
// client (it has no world to place it in yet), which is why the door and
// ground-object senders both buffer into m_deferred_spawns and let
// OnClientReady() flush them on the first ClientUpdate after zone-in.  Coin
// piles need the same treatment but are not entity_list objects, so they
// cannot go through HandleGroundSpawn to get it.
// ============================================================

void TrilogyClient::QueueRawOrDefer(uint16_t opcode, const uint8_t* data, uint32_t size)
{
	// size == 0 with a null buffer is legal — some Trilogy opcodes are bodiless
	// signals (0x9b20 OP_DespawnDoor) and still have to keep their place in the
	// deferred queue so they replay in order relative to the spawns around them.
	if (size > 0 && !data) return;

	if (m_is_zoning) {
		if (m_deferred_spawns.size() < kMaxDeferredSpawns) {
			m_deferred_spawns.emplace_back(opcode,
				size ? std::vector<uint8_t>(data, data + size)
				     : std::vector<uint8_t>());
		} else {
			LogError("[TrilogyClient] QueueRawOrDefer: deferred queue FULL ({}), "
			         "DROPPING opcode 0x{:04x}", kMaxDeferredSpawns, opcode);
		}
		return;
	}

	m_tzs->SendToSession(m_session_key, opcode, data, size);
}

// ============================================================
// HandleMoveDoor — translate EQEmu OP_MoveDoor (MoveDoor_Struct, 2 bytes)
// to the OP_OpenDoor packet (0x8e20) the Trilogy client expects.
//
// The wire layout is identical: { uint8 doorid, uint8 action }.  The Trilogy
// client uses the same action convention as EQEmu/Titanium — OPEN_DOOR=0x02,
// CLOSE_DOOR=0x03 (and the OPEN_INVDOOR/CLOSE_INVDOOR swap for inverted doors),
// which is exactly what EQEmu's Doors::HandleClick already produces.  The
// client's handler (0x496743 jt[27] → 0x4bdf41) stores the byte as the door
// state and plays the open sound for 0x02, the close sound for 0x03 (e.g.
// 0x87 / 0x88 for opentype 0/5).  So the action byte is forwarded as-is —
// no inversion (an earlier 0x02<->0x03 swap caused 2-3 clicks to open a door,
// because it desynced the client's door state from the server's).
//
// Dedup uses a short TTL (kDoorDedupWindowMs) — see the m_last_door_action
// comment in the header for why a permanent dedup breaks normal door reuse
// after server-side auto-close.
// ============================================================

void TrilogyClient::HandleMoveDoor(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::MoveDoor_Struct)) return;
	const auto* emu = reinterpret_cast<const ::MoveDoor_Struct*>(app->pBuffer);

	// DoorOpen_Struct == MoveDoor_Struct on the wire: { int8 doorid, int8 action }.
	const uint8_t doorid = static_cast<uint8_t>(emu->doorid);
	const uint8_t action = static_cast<uint8_t>(emu->action);

	const auto now = std::chrono::steady_clock::now();
	auto it = m_last_door_action.find(doorid);
	if (it != m_last_door_action.end() && it->second.first == action) {
		const auto elapsed_ms =
			std::chrono::duration_cast<std::chrono::milliseconds>(
				now - it->second.second).count();
		if (elapsed_ms < static_cast<int64_t>(kDoorDedupWindowMs)) {
			LogInfo("[TrilogyDiag] 8E20 MoveDoor dedup doorid={} action={} elapsed_ms={}",
			        static_cast<int>(doorid), static_cast<int>(action),
			        static_cast<long long>(elapsed_ms));
			return;
		}
	}
	m_last_door_action[doorid] = std::make_pair(action, now);

	LogInfo("[TrilogyDiag] 8E20 MoveDoor doorid={} action={}",
	        static_cast<int>(doorid), static_cast<int>(action));

	uint8_t out[2];
	out[0] = doorid;
	out[1] = action;
	m_tzs->SendToSession(m_session_key, 0x8e20, out, sizeof(out));
}

// ============================================================
// BuildTrilogyDoorWire — serialise one door into the 46-byte v29c
// Door_Struct that OP_SpawnDoor (0x9520) carries.  Shared by SendDoorSpawns
// (zone-in, straight off entity_list) and HandleOutgoingSpawnDoor (mid-session
// respawn, off a modern 80-byte Door_Struct) so the layout and the elevator
// rule below can never drift between the two paths.
//
// Layout (see the SendDoorSpawns comment for the field-by-field derivation):
//   [0] char[16] name  [16] yPos  [20] xPos  [24] zPos  [28] heading
//   [32] incline  [36] padding  [40] doorid  [41] opentype
//   [42] doorIsOpen  [43] inverted  [44] int16 parameter
//
// Kelethin elevator parts must spawn at rest regardless of any stale
// server-side m_is_open from prior clicks — a previous test (memory:
// "Elevator triggered itself on zone-in") showed a non-zero doorIsOpen/inverted
// combined with a non-zero parameter caused the platform to start moving the
// moment the player loaded in.  Only elevators get this override; regular doors
// keep their normal open-at-spawn behavior so traps and pre-opened doors still
// render correctly.
// ============================================================

static void BuildTrilogyDoorWire(const char* name,
                                 float x, float y, float z, float heading,
                                 float incline,
                                 uint8_t doorid, uint8_t opentype,
                                 bool open_at_spawn, bool invert,
                                 int16_t door_param,
                                 uint8_t out[46])
{
	memset(out, 0, 46);

	strncpy(reinterpret_cast<char*>(out), name, 15);
	out[15] = '\0';
	*reinterpret_cast<float*>(out + 16) = y;
	*reinterpret_cast<float*>(out + 20) = x;
	*reinterpret_cast<float*>(out + 24) = z;
	*reinterpret_cast<float*>(out + 28) = heading;
	*reinterpret_cast<float*>(out + 32) = incline;
	// out+36 padding stays 0
	out[40] = doorid;

	// v29c treats EVERY opentype-55 door as a message board: its click
	// handler (eqgame.exe 0x41621b) sends 0x0821 for any door with that byte.
	// Only BBBOARD is one.  The other opentype-55 rows (crates, barrels,
	// tents, The Hole debris, provinggrounds walls — door data of this era
	// has most of them) are props, and on v29c clicking one opened a
	// board.  Send those as 56 instead.
	//
	// 56 is the only value that changes nothing else.  Every read of the
	// opentype in the client's door code handles 55 and 56 identically
	// (no click sent 0x4be44e, no sound 0x4bd6a9, default timer 0x4bddf1,
	// generic state change 0x4bdf41) except the board test above and one
	// key-on-cursor packet (0x4dcf74 sends 0x0f21, which we do not handle).
	// NOT 54: that one calls t3dSetActorInvisible on the model at spawn
	// (0x4bdbcf), which would make every prop vanish.  The server-side door
	// keeps its DB opentype; this is wire-only.
	if (opentype == 55 && strncasecmp(name, "BBBOARD", 7) != 0)
		opentype = 56;
	out[41] = opentype;

	const bool is_elevator =
		strncasecmp(name, "FELE",       4)  == 0 ||
		strncasecmp(name, "FAYLEVATOR", 10) == 0;

	if (is_elevator) {
		out[42] = 0;
		out[43] = 0;
	} else {
		out[42] = open_at_spawn ? 1 : 0;
		out[43] = invert ? 1 : 0;
	}

	// int16 parameter at offset 44 — drives v29c's elevator-button detection
	// (FELE2 has door_param=1) and the FAYLEVATOR platform travel distance
	// (door_param=68/98/69 in gfaydark).  For non-elevator doors door_param
	// is typically 0 (no behavior change).
	*reinterpret_cast<int16_t*>(out + 44) = door_param;
}

// ============================================================
// HandleOutgoingSpawnDoor — translate EQEmu OP_SpawnDoor (an array of 80-byte
// modern Door_Struct) into one 46-byte v29c OP_SpawnDoor (0x9520) per
// door, the same format SendDoorSpawns uses.
//
// Trilogy clients do NOT take the modern zone-in door path — client_packet.cpp
// Handle_Connect_OP_ReqClientSpawn never runs for them; their doors come from
// SendDoorSpawns at trilogy_zone.cpp HandleZoneInComplete.  So this translator
// exists purely for the MID-SESSION emitters, which were silently dropped on
// the `default: break;` arm before:
//
//   - EntityList::RespawnAllDoors() — the second half of every door reload:
//     Zone::ReloadStaticData() (#reload static) and EntityList::CreateDoor()
//     (the perl/lua $entity_list->CreateDoor quest API).  Both are always
//     preceded by RemoveAllDoors() → DespawnAllDoors() → OP_RemoveAllDoors,
//     which TranslateAndSend now turns into 0x9b20, so the client's door list
//     is empty when these arrive.  Ordering matters: v29c's 0x9520 handler
//     (eqgame.exe 0x497685) allocates a NEW door object per packet and does no
//     de-duplication, so respawning without the despawn first would leave two
//     overlapping copies of every door in the zone.
//   - #object stage's object→door conversion, which queues a single
//     Door_Struct to every client in the zone.
// ============================================================

void TrilogyClient::HandleOutgoingSpawnDoor(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::Door_Struct)) return;

	const uint32_t count =
		app->size / static_cast<uint32_t>(sizeof(::Door_Struct));

	int sent = 0;
	for (uint32_t i = 0; i < count; ++i) {
		const auto* d = reinterpret_cast<const ::Door_Struct*>(
			app->pBuffer + i * sizeof(::Door_Struct));

		// Same filter MakeDoorSpawnPacket and SendDoorSpawns apply: names of
		// 3 characters or fewer are placeholder rows, not renderable models.
		char name[33];
		memcpy(name, d->name, 32);
		name[32] = '\0';
		if (strlen(name) <= 3) continue;

		// state_at_spawn already carries the inverted-door negation (the
		// sender applied `invert ? !open : open`), so pass it through as-is.
		uint8_t buf[46];
		BuildTrilogyDoorWire(name, d->xPos, d->yPos, d->zPos, d->heading,
		                     static_cast<float>(d->incline),
		                     d->doorId, d->opentype,
		                     d->state_at_spawn != 0,
		                     d->invert_state != 0,
		                     static_cast<int16_t>(d->door_param),
		                     buf);

		QueueRawOrDefer(0x9520, buf, sizeof(buf));
		++sent;
	}

	LogInfo("[TrilogyDiag] 9520 SpawnDoor respawn: {} of {} door(s) sent",
	        sent, count);
}

// ============================================================
// HandleRemoveAllDoors — translate EQEmu OP_RemoveAllDoors (0 bytes) to
// v29c's OP_DespawnDoor (0x9b20, also 0 bytes).
//
// The v29c handler is at eqgame.exe 0x497658: it takes the client's door list
// head at ds:0x6e4d78 and loops destroy-and-free until the list is empty.  It
// reads no payload at all, which makes it an exact match for EQEmu's
// EntityList::DespawnAllDoors() semantics — despawn ALL doors, not one.
//
// (There is no per-door despawn on this client, and none on EQEmu either:
// EntityList::RemoveDoor() deletes the server-side entity and sends nothing,
// on every client version.)
// ============================================================

void TrilogyClient::HandleRemoveAllDoors()
{
	LogInfo("[TrilogyDiag] 9B20 DespawnDoor (all doors)");

	QueueRawOrDefer(0x9b20, nullptr, 0);

	// The client's door objects are gone with the list, so the open/close dedup
	// cache has to go with them — otherwise a stale (doorid, action) entry
	// suppresses the first legitimate click on a freshly respawned door that
	// happens to reuse the same zone-local id.  See kDoorDedupWindowMs.
	m_last_door_action.clear();
}

// ============================================================
// HandleOutgoingShopRequest — OP_ShopRequest (server → Trilogy client).
//
// EQEmu's Handle_OP_ShopRequest replies with MerchantClick_Struct carrying the
// open/close command and a price multiplier `rate` = 1/(buy_cost_mod * CalcPriceMod).
// Translate to the 16-byte Trilogy Merchant_Click_Struct (opcode 0x0b20):
//   unknown[0] = action (1 open / 0 close), unknown[1] = 0x03 (never read: the
//   client, 0x496743 compare 0x200b, uses the merchant id @0, byte @8 and the
//   float @12), pricemultiplier = rate.  The client shows buy = item.price * mult and
//   sell = item.price / mult, which our pricing in HandleItemPacket / the zone
//   server's buy/sell handlers is built around.
//
// A fresh open also resets this client's merchant-window cache; the item rows
// follow as OP_ItemPacket(ItemPacketMerchant) → 0x0c20 from BulkSendMerchantInventory.
// ============================================================

void TrilogyClient::HandleOutgoingShopRequest(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::MerchantClick_Struct)) return;
	const auto* mc = reinterpret_cast<const ::MerchantClick_Struct*>(app->pBuffer);

	m_merchant_npc_id = static_cast<uint16_t>(mc->npc_id);
	m_merchant_rate   = (mc->rate > 0.0001f) ? mc->rate : 1.0f;
	m_merchant_window.clear(); // items for this open arrive next as 0x0c20

	Trilogy::structs::Merchant_Click_Struct out{};
	memset(&out, 0, sizeof(out));
	out.entityid        = static_cast<int32_t>(mc->npc_id);
	out.playerid        = static_cast<int32_t>(GetID());
	out.unknown[0]      = static_cast<int8_t>(mc->command); // 1 = open, 0 = close
	out.unknown[1]      = 0x03;
	out.pricemultiplier = m_merchant_rate;

	m_tzs->SendToSession(m_session_key, 0x0b20,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// ============================================================
// HandleOutgoingReadBook — strip EQEmu's BookText_Struct header so the v29c
// client's book GUI receives just the raw text (its on-wire format).
//
// Internal layout (BookText_Struct, eq_packet_structs.h):
//   uint8 window; uint8 type; int16 invslot; int32 target_id;
//   int8  can_cast; int8 can_scribe; char booktext[]; (variable)
// The first 10 bytes are header; everything after is the text body, already
// language-garbled by Client::ReadBook based on the player's language skill.
// v29c wants exactly that body with no header (0x496743 jt[45] copies the
// text from byte 0 into the book window) — `'`` marks newlines in the GUI.
// ============================================================
void TrilogyClient::HandleOutgoingReadBook(const EQApplicationPacket* app)
{
	if (!app) return;
	// EQEmu allocates `length + sizeof(BookText_Struct)` bytes — header is
	// the first 10 bytes (window, type, invslot, target_id, can_cast, can_scribe);
	// booktext[1] gives a 1-byte trailing slot that's always zero from the
	// EQApplicationPacket ctor.  Strip both the header and the trailing slot
	// so we send exactly the text the v29c book GUI expects.
	if (app->size <= sizeof(::BookText_Struct)) return;
	const uint8_t* text = app->pBuffer + 10;
	const uint32_t len  = app->size - sizeof(::BookText_Struct);
	m_tzs->SendToSession(m_session_key, 0xce20, text, len);
}

// ============================================================
// HandleOutgoingRezzRequest — translate the 228-byte modern Resurrect_Struct
// to the 160-byte v29c layout and fire it out at opcode 0x2a21 so the client
// pops the resurrection window.
//
// The engine (Corpse::CastRezz → worldserver.RezzPlayer → world routes to
// owner's zone → WorldServer::HandleMessage:ServerOP_RezzPlayer) hands us the
// modern struct via QueuePacket.  Handle_OP_RezzAnswer will fire back at
// 0x9b21 with the same 160B layout and the client's chosen action field.
//
// Field mapping (modern → v29c):
//   zone_id (uint16)          -> zoneName[16]  via zone_store.GetZoneName
//   y/x/z   (float)           -> y/x/z         (same order)
//   your_name[64]             -> targetName[30]   (v29c popup uses this)
//   rezzer_name[64]           -> casterName[30]
//   corpse_name[64]           -> corpseName[28]
//   spellid  (uint32)         -> spellID       (uint16; rez spells fit)
// unknown fields left zero — v29c ignores them.
// corpseEntityID is not carried on the outbound path (the caster's zone owns
// the corpse lookup); it's echoed back verbatim on 0x9b21 which we ignore
// because pending-rez state is server-side (SetPendingRezzData).
// ============================================================
void TrilogyClient::HandleOutgoingRezzRequest(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::Resurrect_Struct)) return;

	const auto* r_in = reinterpret_cast<const ::Resurrect_Struct*>(app->pBuffer);

	Trilogy::structs::Resurrect_Struct out{};
	// corpseEntityID left zero; client only uses targetName to route the popup.
	out.corpseEntityID = 0;

	const char* zone_short = zone_store.GetZoneName(r_in->zone_id, false);
	if (zone_short && *zone_short) {
		strn0cpy(out.zoneName, zone_short, sizeof(out.zoneName));
	}

	out.y         = r_in->y;
	out.x         = r_in->x;
	out.z         = r_in->z;
	// How much experience the spell gives back, in percent.  When the rez goes
	// through, 0x495d83 restores health and mana from 100 up and gives itself
	// resurrection sickness below that; Client::OPRezzAnswer does the same.
	out.restorePercent = IsValidSpell(r_in->spellid)
		? static_cast<uint32_t>(std::max(0, spells[r_in->spellid].base_value[0])) : 0;
	out.spellID   = static_cast<uint16_t>(r_in->spellid);

	strn0cpy(out.targetName, r_in->your_name,   sizeof(out.targetName));
	strn0cpy(out.casterName, r_in->rezzer_name, sizeof(out.casterName));
	strn0cpy(out.corpseName, r_in->corpse_name, sizeof(out.corpseName));

	LogSpells(
		"[TrilogyRezz] send OP_RezzRequest target={} caster={} spell={} corpse={} zone={} pos=({:.1f},{:.1f},{:.1f})",
		out.targetName, out.casterName, out.spellID, out.corpseName,
		out.zoneName, out.x, out.y, out.z);

	m_tzs->SendToSession(m_session_key, 0x2a21,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// ============================================================
// HandleOutgoingTranslocate — translate the 92-byte modern Translocate_Struct
// to the 88-byte v29c layout and fire it out at opcode 0x0622 with
// confirmed = 0, which is what makes the client raise the accept/decline box.
//
// Client::SendOPTranslocateConfirm (client.cpp) is the only producer; it runs
// off SE_Translocate in spell_effects.cpp and has already stashed the real
// destination in PendingTranslocateData before queueing this packet.  That
// matters, because the v29c reply carries nothing back (see below) — the
// server is the sole owner of where the player actually ends up.
//
// Field mapping (modern → v29c):
//   ZoneID  (uint32)  -> zone[16]   via zone_store.GetZoneName (SHORT name;
//                                   the client resolves the long name for the
//                                   prompt and strcmp's the short one against
//                                   the current zone to pick move vs zone)
//   SpellID (uint32)  -> spellID    (read as a DWORD at eqgame.exe 0x4959e3;
//                                   1422 / 1334 switch the prompt to the
//                                   "to your bind point?" wording)
//   Caster[64]        -> caster[16]
//   y / x / z         -> y / x / z  (same order, same offsets)
//   Complete          -> confirmed = 0 (always: this is the ASK)
//
// The coords are cosmetic on this leg — the client only reads them once the
// player accepts and we send confirmed = 1, which we never do (see
// TrilogyZoneServer::HandleTranslocateResponse for why).  They are populated
// anyway so a packet capture shows the real destination (server-side choice).
// ============================================================
void TrilogyClient::HandleOutgoingTranslocate(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::Translocate_Struct)) return;

	const auto* t_in = reinterpret_cast<const ::Translocate_Struct*>(app->pBuffer);

	Trilogy::structs::Translocate_Struct out{};

	// Bail rather than prompt with an empty destination: the box would read
	// "...translocated by Bob to ?" and accepting it would MovePC to zone 0.
	// An unresolvable id means bad spells_new.teleport_zone data, so say so.
	// Clear PendingTranslocate on the way out — SendOPTranslocateConfirm set it
	// before queueing us, and leaving it set would block every later cast.
	const char* zone_short = zone_store.GetZoneName(t_in->ZoneID, false);
	if (!zone_short || !*zone_short) {
		LogError("[TrilogyTranslocate] spell {} has unresolvable destination zone id {} — dropping prompt for {}",
		         t_in->SpellID, t_in->ZoneID, GetName());
		PendingTranslocate = false;
		return;
	}
	strn0cpy(out.zone, zone_short, sizeof(out.zone));

	out.spellID   = t_in->SpellID;
	out.y         = t_in->y;
	out.x         = t_in->x;
	out.z         = t_in->z;
	out.confirmed = 0; // 0 = ask the player

	strn0cpy(out.caster, t_in->Caster, sizeof(out.caster));

	LogSpells(
		"[TrilogyTranslocate] send OP_Translocate caster={} spell={} zone={}({}) pos=({:.1f},{:.1f},{:.1f})",
		out.caster, out.spellID, out.zone, t_in->ZoneID, out.x, out.y, out.z);

	m_tzs->SendToSession(m_session_key, 0x0622,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// ============================================================
// Group translators (server → Trilogy client)
//
// EQEmu internal structs use 64-byte names; the v29c wire format uses 32-byte
// names.  All copies use strncpy + an explicit final-byte zero so a truncated
// 32+ char name still terminates cleanly inside the wire field.
// ============================================================

namespace {
inline void CopyTrilogyName(char* dst, size_t dst_size, const char* src)
{
	if (!dst || dst_size == 0) return;
	if (src) {
		strncpy(dst, src, dst_size - 1);
		dst[dst_size - 1] = '\0';
	} else {
		dst[0] = '\0';
	}
}

// Hex dump for group packet diagnostics — caps at 256 bytes so we never spew
// huge GroupUpdate_Struct (228B) blobs but always cover the full payload.
inline std::string HexDumpBytes(const void* data, uint32_t len)
{
	if (!data || len == 0) return std::string{};
	const uint8_t* p = static_cast<const uint8_t*>(data);
	const uint32_t cap = len > 256 ? 256u : len;
	std::string hex;
	hex.reserve(cap * 3 + 8);
	for (uint32_t i = 0; i < cap; ++i) {
		hex += fmt::format("{:02X} ", p[i]);
	}
	if (len > cap) hex += "...";
	return hex;
}
}

// HandleOutgoingGroupInvite — internal GroupGeneric_Struct (128B: name1/name2)
// → wire OP_GroupInvite2 (0x4020) GroupInvite_Struct (91B = 30 + 30 + 31).
//
// EQEmu's Handle_OP_GroupInvite2 sends GroupGeneric_Struct{ name1=invitee,
// name2=inviter } via QueuePacket.  The invitee must receive it on 0x4020:
// the client's handler (0x496743 compare 0x2040 → 0x4cb248) prints "%s
// invites you to join a group" and is what switches the invitee's
// group-window button from "Disband" to "Follow".
// Sending it on 0x3e20 does NOT flip that button in practice, confirmed by
// live test 2026-06-18 — on this client 0x3e20 (compare 0x203e) is not an
// invite at all but "You received a %s from %s".  We send on 0x4020
// regardless of which opcode the inviter used, and the button flips reliably.
void TrilogyClient::HandleOutgoingGroupInvite(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::GroupGeneric_Struct)) return;
	const auto* emu = reinterpret_cast<const ::GroupGeneric_Struct*>(app->pBuffer);

	Trilogy::structs::GroupInvite_Struct out{};
	CopyTrilogyName(out.invitee_name, sizeof(out.invitee_name), emu->name1);
	CopyTrilogyName(out.inviter_name, sizeof(out.inviter_name), emu->name2);
	// unknown[] stays zero.

	LogInfo("[Trilogy][Group] -> OP_GroupInvite2 (0x4020) invitee=[{}] inviter=[{}] size={} bytes=[{}]",
	        out.invitee_name, out.inviter_name, sizeof(out), HexDumpBytes(&out, sizeof(out)));
	m_tzs->SendToSession(m_session_key, 0x4020,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// HandleOutgoingGroupFollow — internal GroupGeneric_Struct or GroupFollow_Struct
// → wire OP_GroupFollow (0x3d20) GroupFollow_Struct (64B).
//
// Not normally pushed outbound by the engine (Follow is client→server only),
// but we translate defensively in case quest/world code echoes it.
void TrilogyClient::HandleOutgoingGroupFollow(const EQApplicationPacket* app)
{
	if (!app) return;

	const char* leader  = nullptr;
	const char* invited = nullptr;

	if (app->size >= sizeof(::GroupFollow_Struct)) {
		const auto* emu = reinterpret_cast<const ::GroupFollow_Struct*>(app->pBuffer);
		leader  = emu->name1;
		invited = emu->name2;
	} else if (app->size >= sizeof(::GroupGeneric_Struct)) {
		const auto* emu = reinterpret_cast<const ::GroupGeneric_Struct*>(app->pBuffer);
		leader  = emu->name1;
		invited = emu->name2;
	} else {
		return;
	}

	Trilogy::structs::GroupFollow_Struct out{};
	CopyTrilogyName(out.leader,  sizeof(out.leader),  leader);
	CopyTrilogyName(out.invited, sizeof(out.invited), invited);

	LogInfo("[Trilogy][Group] -> OP_GroupFollow (0x4220) leader=[{}] invited=[{}] size={} bytes=[{}]",
	        out.leader, out.invited, sizeof(out), HexDumpBytes(&out, sizeof(out)));
	m_tzs->SendToSession(m_session_key, 0x4220,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// HandleOutgoingGroupCancelInvite — internal GroupCancel_Struct (129B) or
// GroupGeneric_Struct (128B) → wire OP_GroupCancelInvite (0x4120)
// GroupInviteDecline_Struct (61B; names are [30] not [32], same trap as Invite/Follow).
void TrilogyClient::HandleOutgoingGroupCancelInvite(const EQApplicationPacket* app)
{
	if (!app) return;

	Trilogy::structs::GroupInviteDecline_Struct out{};

	if (app->size >= sizeof(::GroupCancel_Struct)) {
		const auto* emu = reinterpret_cast<const ::GroupCancel_Struct*>(app->pBuffer);
		CopyTrilogyName(out.leader, sizeof(out.leader), emu->name1);
		CopyTrilogyName(out.leaver, sizeof(out.leaver), emu->name2);
		// EQEmu's `toggle` is the same semantic as v29c `action` (1/2/3).
		out.action = emu->toggle ? emu->toggle : 3; // default reject
	} else if (app->size >= sizeof(::GroupGeneric_Struct)) {
		const auto* emu = reinterpret_cast<const ::GroupGeneric_Struct*>(app->pBuffer);
		CopyTrilogyName(out.leader, sizeof(out.leader), emu->name1);
		CopyTrilogyName(out.leaver, sizeof(out.leaver), emu->name2);
		out.action = 3;
	} else {
		return;
	}

	LogInfo("[Trilogy][Group] -> OP_GroupCancelInvite (0x4120) leader=[{}] leaver=[{}] action={} size={} bytes=[{}]",
	        out.leader, out.leaver, out.action, sizeof(out), HexDumpBytes(&out, sizeof(out)));
	m_tzs->SendToSession(m_session_key, 0x4120,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// HandleOutgoingGroupDisband — translate to v29c-style "you leave" via
// OP_GroupUpdate (0x2640) with action=4.  EQEmu doesn't normally emit
// OP_GroupDisband outbound (leave events flow through OP_GroupUpdate), but
// keep this here so any path that does push it gets the right wire effect:
// clearing the v29c group window.
void TrilogyClient::HandleOutgoingGroupDisband(const EQApplicationPacket* app)
{
	if (!app) return;

	Trilogy::structs::GroupUpdate_Struct out{};
	CopyTrilogyName(out.yourname, sizeof(out.yourname), GetName());
	out.action = 4; // "you leave"

	LogInfo("[Trilogy][Group] -> OP_GroupUpdate (0x2640) action=4 (disband/you leave) size={} bytes=[{}]",
	        sizeof(out), HexDumpBytes(&out, sizeof(out)));
	m_tzs->SendToSession(m_session_key, 0x2640,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));
}

// HandleOutgoingGroupUpdate — the main group bus.
//
// EQEmu re-uses OP_GroupUpdate for several payloads, all 452B (or 836B with
// leadership AAs). At offset 0/4 they share action(uint32) + yourname[64].
// At offset 68 they diverge:
//   • GroupJoin_Struct: single membername[64] (the member acted on)
//   • GroupUpdate_Struct: membername[5][64] (full roster) + leadersname[64]
//
// Both structs put the relevant "other" name at offset 68, so reading it as
// GroupUpdate_Struct lets us pull `membername[0]` whether the source was a
// per-member event or a roster blob.
//
// Wire action codes: 0x496743 compare 0x4026 → 0x491632 → 0x4a3050 switches
// on action @224 against its 6-slot roster (profile +0x1078):
//   0 adds othername (@32)                         — "X has joined the group"
//   1 REMOVES othername (0x4a2f7c)
//   3 REPLACES othername with the name @64 (0x4a2ffc); with @64 empty that is
//     a removal, which is how Leave is sent       — "X has left the group"
//   4 rewrites all six slots from @32, @64, ... @192 (0x4a2fc7); with only
//     @32 = yourname the group empties             — "You leave / disbanded"
//   5 clears the roster and the leader name and prints "You cannot join that
//     group, it is full" (0x491632).
// There is no new-leader action (see groupActMakeLeader below).
//
// Mapping from EQEmu action → v29c action:
//   groupActJoin(0)          → 0  (with othername = membername[0])
//   groupActLeave(1)         → 3  (with othername = membername[0])
//   groupActDisband(6)       → 4  (with othername = yourname)
//   groupActUpdate(7)        → 0  (treat as add — refresh trigger)
//   groupActMakeLeader(8)    → no packet; a text line names the new leader
//   groupActInviteInitial(9) → 0  (the group-creation packet to yourself)
//   groupActAAUpdate(10)     → drop (v29c has no leadership AAs)
//
// v29c maintains its own group roster locally and uses these packets as
// per-event deltas (one packet per (receiver, sender) pair, no roster — a
// server-side choice).  We do NOT populate the membername[] array.
//
// Opcode: 0x2640 (client 0x4026, handled by an explicit compare in
// 0x496743) — NOT 0x2620: client 0x2026 has no handler, so v29c silently
// discards the packet and the group window never paints.
void TrilogyClient::HandleOutgoingGroupUpdate(const EQApplicationPacket* app)
{
	if (!app) return;

	if (app->size != sizeof(::GroupJoin_Struct) &&
	    app->size != sizeof(::GroupUpdate_Struct) &&
	    app->size != sizeof(::GroupUpdate2_Struct)) {
		LogInfo("[Trilogy][Group] OP_GroupUpdate dropped — unexpected size {}", app->size);
		return;
	}

	// Read action + yourname from the shared header.
	const uint32_t emu_action = *reinterpret_cast<const uint32_t*>(app->pBuffer);
	const char* yourname      = reinterpret_cast<const char*>(app->pBuffer + 4);

	if (emu_action == groupActAAUpdate) {
		// Leadership AAs are a SoL+ concept; v29c has no UI for them.
		return;
	}

	// `membername[0]` (offset 68) overlaps both GroupJoin_Struct::membername
	// and GroupUpdate_Struct::membername[0], so it gives us the "other"
	// person in either layout.
	const char* other_member = reinterpret_cast<const char*>(app->pBuffer + 68);

	Trilogy::structs::GroupUpdate_Struct out{};
	CopyTrilogyName(out.yourname, sizeof(out.yourname), yourname);

	switch (emu_action) {
	case groupActJoin:
	case groupActUpdate:
	case groupActInviteInitial:
		CopyTrilogyName(out.othername, sizeof(out.othername), other_member);
		out.action = 0; // ADD_MEMBER
		break;
	case groupActLeave:
		CopyTrilogyName(out.othername, sizeof(out.othername), other_member);
		out.action = 3; // REMOVE_MEMBER
		break;
	case groupActDisband:
		// Sent to the leaving/disbanded member only: tell v29c "you leave".
		CopyTrilogyName(out.othername, sizeof(out.othername), yourname);
		out.action = 4; // DISBAND_YOU
		break;
	case groupActMakeLeader: {
		// GroupUpdate_Struct (452B/836B) has leadersname at offset 388;
		// GroupJoin_Struct does not (offset 388 falls in its unknown blob),
		// but ChangeLeader emits the GroupJoin_Struct path with the new
		// leader's name in `membername` (offset 68) instead.  Prefer the
		// roster's leadersname when present, fall back to membername.
		const char* new_leader = other_member;
		if (app->size >= sizeof(::GroupUpdate_Struct)) {
			const char* leadersname =
			    reinterpret_cast<const char*>(app->pBuffer + 388);
			if (leadersname[0] != '\0') {
				new_leader = leadersname;
			}
		}

		// No roster packet.  The client has no "new leader" action: action 1
		// REMOVES the name (0x4a2f7c), so sending it made every member print
		// "X has left the group" and dropped X from the window, and on X's own
		// client emptied the group ("You have been removed from the group",
		// 0x491632).  The usual trigger is the leader leaving or camping with
		// two or more members left (Group::DelMember -> ChangeLeader).  The
		// roster itself doesn't change, so nothing needs to go out on 0x2640.
		//
		// The client keeps its own leader name (0x5fe968) and only sets it when
		// a group forms ("PENDING", 0x491632), when the player accepts an invite
		// (the inviter, 0x4cb362) or on a follow echo (itself, only if empty or
		// PENDING, 0x4caec9), so no packet can move it to the new leader.  Say
		// it in text instead, in the client's own group colour (0x111 = 273).
		char leader_name[64] = {};
		CopyTrilogyName(leader_name, sizeof(leader_name), new_leader);
		if (leader_name[0] == '\0') return;

		const bool is_me = strcasecmp(leader_name, GetName()) == 0;
		SendSystemLine(273, is_me
		    ? std::string("You are now the leader of the group.")
		    : fmt::format("{} is now the leader of the group.", leader_name));
		LogInfo("[Trilogy][Group] MakeLeader new_leader=[{}] -> text only (no 0x2640 roster packet)",
		        leader_name);
		return;
	}
	default:
		LogInfo("[Trilogy][Group] OP_GroupUpdate emu_action={} unmapped, dropping", emu_action);
		return;
	}

	LogInfo("[Trilogy][Group] -> OP_GroupUpdate (0x2640) emu_action={} v29c_action={} yourname=[{}] othername=[{}] size={} bytes=[{}]",
	        emu_action, out.action, out.yourname, out.othername,
	        sizeof(out), HexDumpBytes(&out, sizeof(out)));
	m_tzs->SendToSession(m_session_key, 0x2640,
	                     reinterpret_cast<const uint8_t*>(&out),
	                     static_cast<uint32_t>(sizeof(out)));

	// v29c learns it leads a group only from an OP_GroupFollow naming it as the
	// leader: the echo a player invitee's accept produces (Handle_OP_GroupFollow2).
	// NEW_LEADER on 0x2640 does not do it. A bot never accepts, and every
	// server-side path that adds one only sends this join:
	//   - ^party and /invite on a bot (Bot::ProcessBotGroupInvite);
	//   - the zone-in group restore.
	// The client then takes a bot for the leader: "Only a leader can invite
	// more members", and no disband. So follow each bot join into a group we
	// lead with that echo, in the order a player accept produces (join, then
	// follow). This used to be forged only in HandleIncomingGroupInvite2, which
	// ^party never reaches.
	if (emu_action == groupActJoin) {
		Mob   *joined = entity_list.GetMob(other_member);
		Group *g      = GetGroup();

		// No group in the entity list yet means ProcessBotGroupInvite is
		// forming one around us: new Group(c) makes c the leader, and
		// entity_list.AddGroup only comes after the first AddBotToGroup.
		if (joined && joined->IsBot() && (!g || g->IsLeader(this))) {
			Trilogy::structs::GroupFollow_Struct follow{};
			CopyTrilogyName(follow.leader, sizeof(follow.leader), GetName());
			CopyTrilogyName(follow.invited, sizeof(follow.invited), joined->GetName());
			LogInfo("[Trilogy][Group] -> OP_GroupFollow (0x4220) forged bot-accept leader=[{}] invited=[{}]",
			        follow.leader, follow.invited);
			m_tzs->SendToSession(m_session_key, 0x4220,
			                     reinterpret_cast<const uint8_t*>(&follow),
			                     static_cast<uint32_t>(sizeof(follow)));
		}
	}
}

// ============================================================
// Group translators (client → server)
//
// Convert v29c wire structs (32B names) to EQEmu internal form (64B names)
// and dispatch to the existing Handle_OP_Group* methods.  Each preserves the
// original sender semantics: invite carries (invitee, inviter), follow
// carries (leader, invited), cancel carries (leader, leaver, action).
// ============================================================

void TrilogyClient::HandleIncomingGroupInvite2(const uint8_t* data, uint32_t len)
{
	LogInfo("[Trilogy][Group] <- OP_GroupInvite2 (0x4020) raw len={} bytes=[{}]",
	        len, HexDumpBytes(data, len));
	if (!data || len < sizeof(Trilogy::structs::GroupInvite_Struct)) {
		LogInfo("[Trilogy][Group] <- OP_GroupInvite2 (0x4020) dropped (len={})", len);
		return;
	}
	const auto* wire = reinterpret_cast<const Trilogy::structs::GroupInvite_Struct*>(data);

	// Forge as OP_GroupInvite2 so Handle_OP_GroupInvite2's app->GetOpcode()
	// branch (which rewraps to OP_GroupInvite before forwarding to the invitee)
	// takes the right path.
	EQApplicationPacket pkt(OP_GroupInvite2, sizeof(::GroupInvite_Struct));
	auto* gi = reinterpret_cast<::GroupInvite_Struct*>(pkt.pBuffer);
	memset(gi, 0, sizeof(::GroupInvite_Struct));
	strn0cpy(gi->invitee_name, wire->invitee_name, sizeof(gi->invitee_name));
	strn0cpy(gi->inviter_name, wire->inviter_name, sizeof(gi->inviter_name));

	LogInfo("[Trilogy][Group] <- OP_GroupInvite2 (0x4020) invitee=[{}] inviter=[{}]",
	         gi->invitee_name, gi->inviter_name);

	// A bot invitee never accepts, so the OP_GroupFollow echo that tells the
	// inviter it leads the group is forged when the bot's join goes out
	// (HandleOutgoingGroupUpdate), which also covers ^party and the zone-in
	// restore.
	Handle_OP_GroupInvite2(&pkt);
}

void TrilogyClient::HandleIncomingGroupFollow(const uint8_t* data, uint32_t len)
{
	LogInfo("[Trilogy][Group] <- OP_GroupFollow (0x4220) raw len={} bytes=[{}]",
	        len, HexDumpBytes(data, len));
	if (!data || len < sizeof(Trilogy::structs::GroupFollow_Struct)) {
		LogInfo("[Trilogy][Group] <- OP_GroupFollow (0x4220) dropped (len={})", len);
		return;
	}
	const auto* wire = reinterpret_cast<const Trilogy::structs::GroupFollow_Struct*>(data);

	// Handle_OP_GroupFollow expects GroupGeneric_Struct { name1=inviter,
	// name2=invitee }.
	EQApplicationPacket pkt(OP_GroupFollow, sizeof(::GroupGeneric_Struct));
	auto* gg = reinterpret_cast<::GroupGeneric_Struct*>(pkt.pBuffer);
	memset(gg, 0, sizeof(::GroupGeneric_Struct));
	strn0cpy(gg->name1, wire->leader,  sizeof(gg->name1));
	strn0cpy(gg->name2, wire->invited, sizeof(gg->name2));

	LogInfo("[Trilogy][Group] <- OP_GroupFollow (0x3d20) inviter=[{}] invitee=[{}]",
	         gg->name1, gg->name2);
	Handle_OP_GroupFollow(&pkt);
}

void TrilogyClient::HandleIncomingGroupCancelInvite(const uint8_t* data, uint32_t len)
{
	LogInfo("[Trilogy][Group] <- OP_GroupCancelInvite (0x4120) raw len={} bytes=[{}]",
	        len, HexDumpBytes(data, len));
	if (!data || len < sizeof(Trilogy::structs::GroupInviteDecline_Struct)) {
		LogInfo("[Trilogy][Group] <- OP_GroupCancelInvite (0x4120) dropped (len={})", len);
		return;
	}
	const auto* wire = reinterpret_cast<const Trilogy::structs::GroupInviteDecline_Struct*>(data);

	// Handle_OP_GroupCancelInvite expects GroupCancel_Struct {name1=inviter,
	// name2=leaver, toggle=action}.
	EQApplicationPacket pkt(OP_GroupCancelInvite, sizeof(::GroupCancel_Struct));
	auto* gc = reinterpret_cast<::GroupCancel_Struct*>(pkt.pBuffer);
	memset(gc, 0, sizeof(::GroupCancel_Struct));
	strn0cpy(gc->name1, wire->leader, sizeof(gc->name1));
	strn0cpy(gc->name2, wire->leaver, sizeof(gc->name2));
	gc->toggle = wire->action;

	LogInfo("[Trilogy][Group] <- OP_GroupCancelInvite (0x4120) inviter=[{}] leaver=[{}] action={}",
	         gc->name1, gc->name2, gc->toggle);
	Handle_OP_GroupCancelInvite(&pkt);
}

void TrilogyClient::HandleIncomingGroupDisband(const uint8_t* data, uint32_t len)
{
	LogInfo("[Trilogy][Group] <- OP_GroupDisband (0x4420) raw len={} bytes=[{}]",
	        len, HexDumpBytes(data, len));
	if (!data || len < sizeof(Trilogy::structs::GroupDisband_Struct)) {
		LogInfo("[Trilogy][Group] <- OP_GroupDisband (0x4420) dropped (len={})", len);
		return;
	}
	const auto* wire = reinterpret_cast<const Trilogy::structs::GroupDisband_Struct*>(data);

	// Handle_OP_GroupDisband expects GroupGeneric_Struct { name1, name2 }.
	// v29c only ships ONE name field (the target — self for /disband, the
	// kicked member name for a leader kick); set both EQEmu name slots from
	// it so the kick path (which probes both name1 and name2 via
	// entity_list.GetMob) finds the right Mob.  The wire field is 15B; we
	// NUL-terminate defensively.
	char target_name[16] = {};
	memcpy(target_name, wire->member, sizeof(wire->member));
	target_name[sizeof(target_name) - 1] = '\0';

	EQApplicationPacket pkt(OP_GroupDisband, sizeof(::GroupGeneric_Struct));
	auto* gg = reinterpret_cast<::GroupGeneric_Struct*>(pkt.pBuffer);
	memset(gg, 0, sizeof(::GroupGeneric_Struct));
	strn0cpy(gg->name1, target_name, sizeof(gg->name1));
	strn0cpy(gg->name2, target_name, sizeof(gg->name2));

	LogInfo("[Trilogy][Group] <- OP_GroupDisband (0x4420) target=[{}]", gg->name1);
	Handle_OP_GroupDisband(&pkt);
}

// ============================================================
// HandleIncomingGroupDisbandAll — inbound 0x9721, the leader disbanding the
// whole party.
//
// v29c's disband routine (eqgame.exe 0x4cb4fa) has three outcomes, and only
// one of them uses 0x4420:
//   - not the leader                     → 0x4420 with its own name (leave)
//   - leader, a member selected          → 0x4420 with that name (kick)
//   - leader, nothing selected           → prints "You disband your party."
//                                           and sends 0x9721 with NO payload
// The client clears its own group window before sending, so dropping this
// left the leader's window empty while the server group carried on.
//
// Not routed through Handle_OP_GroupDisband: that decides between disband,
// leave and kick from the server-side target, but the client's choice came
// from its group-window selection and is already made.  A leader with any
// target at all would only have left the group there.  This mirrors that
// handler's leader-with-no-target branch instead, bots and mercs included.
//
// A raid member has no Group (GetGroup() is null for raid members), and v29c
// has no raid window to disband from, so that case is logged and left alone.
// ============================================================
void TrilogyClient::HandleIncomingGroupDisbandAll(uint32_t len)
{
	Group* group = GetGroup();
	if (!group) {
		LogInfo("[Trilogy][Group] <- OP_GroupDelete (0x9721) len={} char=[{}] not in a group{} — nothing to disband",
		        len, GetName(), entity_list.GetRaidByClient(this) ? " (raid member)" : "");
		return;
	}

	if (!group->IsLeader(this)) {
		// The client only sends this when it believes it leads the group.  If the
		// server disagrees, the player has still dropped the group on their side,
		// so leave rather than leave them half-in.
		LogInfo("[Trilogy][Group] <- OP_GroupDelete (0x9721) char=[{}] is not the leader — leaving instead",
		        GetName());
		LeaveGroup();
		return;
	}

	LogInfo("[Trilogy][Group] <- OP_GroupDelete (0x9721) leader=[{}] members={} — disbanding",
	        GetName(), group->GroupCount());

	if (RuleB(Bots, Enabled) && Bot::GroupHasBot(group)) {
		Bot::ProcessBotGroupDisband(this, std::string());
		group = GetGroup();
		if (!group) {
			return;
		}
	}

	if (group->GroupCount() > 2 && GetMerc() && !GetMerc()->IsSuspended()) {
		group->DisbandGroup();
		GetMerc()->MercJoinClientGroup();
	}
	else {
		group->DisbandGroup();
		if (GetMerc()) {
			GetMerc()->Suspend();
		}
	}
}

// ============================================================
// SendDoorSpawns — send every door in the current zone to this client as
// v29c OP_SpawnDoor (0x9520) packets, one per door.
//
// v29c Door_Struct wire layout (46 bytes; client 0x496743 jt[30] →
// 0x4bd55f reads name, y/x/z/heading/incline @16-@32, doorid @40,
// opentype @41, open @42, inverted @43, and the int16 @44 into door +0x62):
//   [0]   char[16] name        (model/filename, e.g. "DOOR101")
//   [16]  float    yPos
//   [20]  float    xPos
//   [24]  float    zPos
//   [28]  float    heading     (y rotation)
//   [32]  float    incline     (x rotation)
//   [36]  float    padding
//   [40]  uint8    doorid      (zone-local door id, 0-255)
//   [41]  uint8    opentype    (animation style)
//   [42]  uint8    doorIsOpen  (spawn state)
//   [43]  uint8    inverted    (door starts in inverted state)
//   [44]  int16    parameter   (door_param: lift travel distance / button flag)
//
// Why 46 not 44 (previously sent): without parameter, v29c does not register
// a door as a clickable elevator button (FELE2 in gfaydark) and does not know
// how far a FAYLEVATOR platform should travel — clients either silently ignore
// OP_OpenDoor for the platform or animate it indefinitely.  The extra two
// bytes are the int16 parameter at offset 44, which 0x4bd55f copies into
// the door object (+0x62).
//
// The per-door serialisation lives in BuildTrilogyDoorWire, shared with
// HandleOutgoingSpawnDoor (the mid-session respawn path) so the layout and the
// elevator-at-rest rule cannot drift between zone-in and reload.
// ============================================================

void TrilogyClient::SendDoorSpawns()
{
	const auto& doors = entity_list.GetDoorsList();

	int sent = 0;
	for (const auto& kv : doors) {
		Doors* door = kv.second;
		// Match the Titanium MakeDoorSpawnPacket filter: skip placeholder/blank
		// door models (names of 3 chars or fewer are not real renderable doors).
		if (!door || strlen(door->GetDoorName()) <= 3)
			continue;

		const glm::vec4& pos    = door->GetPosition();
		const bool       invert = door->GetInvertState() != 0;
		const char*      name   = door->GetDoorName();

		// Mirror the Titanium state_at_spawn formula: an inverted door reports
		// the negated open state at spawn so its rest position renders correctly.
		uint8_t buf[46];
		BuildTrilogyDoorWire(name, pos.x, pos.y, pos.z, pos.w,
		                     static_cast<float>(door->GetIncline()),
		                     static_cast<uint8_t>(door->GetDoorID()),
		                     static_cast<uint8_t>(door->GetOpenType()),
		                     invert ? !door->IsDoorOpen() : door->IsDoorOpen(),
		                     invert,
		                     static_cast<int16_t>(door->GetDoorParam()),
		                     buf);

		if (m_is_zoning) {
			if (m_deferred_spawns.size() < kMaxDeferredSpawns)
				m_deferred_spawns.emplace_back(uint16_t{0x9520},
					std::vector<uint8_t>(buf, buf + sizeof(buf)));
		} else {
			m_tzs->SendToSession(m_session_key, 0x9520, buf, sizeof(buf));
		}
		++sent;
	}

	LogInfo("[TrilogyClient] SendDoorSpawns: {} door(s) {} (46-byte format)", sent,
	        m_is_zoning ? "deferred" : "sent");
}

// ============================================================
// BuildClassicItemFromInst — shared helper used by HandleItemPacket.
//
// Fills a Trilogy::structs::ClassicItem_Struct from a live EQ::ItemInstance*.
// Returns false if inst or its ItemData is null.
// loot_slot is stored in ci.equipslot (pass -1 for cursor, slot ID otherwise).
// ============================================================

static inline int8_t clamp_i8_tc(int32_t v) {
	return static_cast<int8_t>(v < -128 ? -128 : (v > 127 ? 127 : v));
}

// The language a book is written in (books.language), for the item's
// book_data.language byte.  The v29c client garbles book text itself by the
// reader's skill in that language (eqgame.exe 0x419160 -> 0x4aff13: skill 90+
// reads clean), so Client::ReadBook skips its own garbling for this client.
// An unknown book reports -1, which the client treats as no language.
// Non-static: the zone-in inventory loader in trilogy_zone.cpp uses it too.
int8_t TrilogyBookLanguage(const char* filename)
{
	if (!filename || !filename[0]) {
		return -1;
	}

	static std::unordered_map<std::string, int8_t> cache;
	const std::string key = filename;
	auto cached = cache.find(key);
	if (cached != cache.end()) {
		return cached->second;
	}

	int8_t language = -1;
	auto r = content_db.QueryDatabase(fmt::format(
		"SELECT `language` FROM `books` WHERE `name` = '{}' LIMIT 1",
		Strings::Escape(key)));
	if (r.Success() && r.RowCount() > 0) {
		const int v = Strings::ToInt(r.begin()[0]);
		if (v >= Language::CommonTongue && v <= Language::Unknown27) {
			language = static_cast<int8_t>(v);
		}
	}

	cache.emplace(key, language);
	return language;
}

// Non-static: trilogy_zone.cpp's PC-trade stage notifier needs this same
// serialiser to build a 292-byte ClassicItem_Struct for OP_TradeItemPacket
// (0xdf20).  Declared in trilogy_zone.cpp via a local extern.
bool BuildClassicItemFromInst(const EQ::ItemInstance* inst,
                              Trilogy::structs::ClassicItem_Struct& ci,
                              int16_t equip_slot)
{
	if (!inst) return false;
	const EQ::ItemData* it = inst->GetItem();
	if (!it) return false;

	memset(&ci, 0, sizeof(ci));

	strncpy(ci.name,   it->Name,   sizeof(ci.name)   - 1);
	// Bow IDFile substitution — see comment at the matching site in
	// trilogy_zone.cpp:SendInventoryItems.  v29c renders the bow during
	// archery animations from this idfile; truncated modern IDs collide
	// with sword models.  "IT4" = v29c bow model (NPC ranger trainers
	// confirmed render bow with melee1 texture=4).  Other hand-held items
	// get a classic model when theirs is one v29c lacks — the client
	// draws the player's own hands from this string (TrilogyItemIDFile).
	const std::string src_idfile =
	    (it->ItemType == static_cast<uint8_t>(EQ::item::ItemType::ItemTypeBow))
	    ? std::string("IT4")
	    : TrilogyItemIDFile(it->IDFile, it->ID, it->ItemType, it->Slots);
	strncpy(ci.idfile, src_idfile.c_str(), sizeof(ci.idfile)  - 1);

	// Lore prefix.  The v29c client uses the first character of the Lore
	// string as a flag marker — the item window 0x438ad4 tests item+0x23:
	//   '*' = Lore, '&' = Summoned, '#' = Artifact, '~' = Pending Lore
	// ('*' / '~' first; after one of them the next char may be '#' / '&').
	// EQEmu stores these as separate bool fields (LoreFlag / SummonedFlag /
	// ArtifactFlag / PendingLoreFlag) with a clean Lore name, so we have to
	// reconstruct the marker here or the client never shows the "Lore" tag
	// (the NoDrop tag worked because it has a dedicated wire field).
	const char* src_lore = it->Lore;
	if (src_lore && (src_lore[0] == '*' || src_lore[0] == '#' ||
	                 src_lore[0] == '~' || src_lore[0] == '&')) {
		// Legacy data already carries an embedded prefix — skip it so we don't
		// end up with "**name" when the flag is also set in modern columns.
		++src_lore;
	}

	char lore_prefix = 0;
	if      (it->ArtifactFlag)    lore_prefix = '#';
	else if (it->LoreFlag)        lore_prefix = '*';
	else if (it->PendingLoreFlag) lore_prefix = '~';
	else if (it->SummonedFlag)    lore_prefix = '&';

	if (lore_prefix) {
		ci.lore[0] = lore_prefix;
		strncpy(ci.lore + 1, src_lore ? src_lore : "", sizeof(ci.lore) - 2);
	} else {
		strncpy(ci.lore, src_lore ? src_lore : "", sizeof(ci.lore) - 1);
	}

	ci.weight    = static_cast<uint8>(std::min(255, it->Weight > 0 ? it->Weight : 0));
	ci.norent    = static_cast<int8>(it->NoRent);
	ci.nodrop    = static_cast<int8>(it->NoDrop);
	ci.size      = static_cast<uint8>(it->Size);
	ci.itemclass = static_cast<int8>(it->ItemClass);
	if (it->ID > 65535) return false;
	ci.id        = static_cast<uint16>(it->ID);
	ci.icon      = static_cast<uint16>(it->Icon ? it->Icon : 1);
	ci.equipslot   = equip_slot;
	if (it->ItemClass != 1)
		ci.inv_refnum = ci.id;
	ci.slots       = static_cast<uint32>(it->Slots);
	ci.price       = static_cast<int32>(it->Price);

	bool has_click  = (it->Click.Effect  > 0 && it->Click.Effect  < 3000);
	bool has_proc   = (it->Proc.Effect   > 0 && it->Proc.Effect   < 3000);
	bool has_worn   = (it->Worn.Effect   > 0 && it->Worn.Effect   < 3000);
	bool has_scroll = (it->Scroll.Effect > 0 && it->Scroll.Effect < 3000);
	bool has_effect = has_click || has_proc || has_worn || has_scroll;

	if (it->ItemClass == 2) {
		ci.flag = 0x7669;
	} else if (it->ItemClass == 1) {
		ci.flag = (it->BagType > 8) ? 0x3d00 : 0x5450;
	} else {
		ci.flag = has_effect ? 0x0036 : 0x315f;
	}

	if (it->ItemClass == 2) {
		ci.book_data.book     = static_cast<int8>(it->Book);
		ci.book_data.booktype = static_cast<int8>(it->BookType);
		ci.book_data.language = TrilogyBookLanguage(it->Filename);
		if (it->Filename[0])
			strncpy(ci.book_data.filename, it->Filename, sizeof(ci.book_data.filename) - 1);
	} else if (it->ItemClass == 1) {
		// Containers go out with offsets 144-211 and 217-285 zeroed: non-zero
		// bytes there crash the client or fill the bags with junk (not yet
		// confirmed in the client).  Only the header (0-143) and container
		// union (212-216) may be non-zero.  ci is value-initialized (all zero) so we just set the
		// container fields and leave everything else untouched.
		ci.common.container.bagtype   = it->BagType;
		ci.common.container.bagslots  = it->BagSlots > 0 ? it->BagSlots : 1;
		ci.common.container.isbagopen = 0;
		ci.common.container.bagsize   = static_cast<int8>(it->BagSize > 0 ? it->BagSize : 1);
		ci.common.container.bagwr     = it->BagWR;
	} else {
		ci.common.unknown0282 = static_cast<int8>(0xFF);
		ci.common.unknown0283 = static_cast<int8>(0xFF);

		ci.common.astr    = clamp_i8_tc(it->AStr);
		ci.common.asta    = clamp_i8_tc(it->ASta);
		ci.common.acha    = clamp_i8_tc(it->ACha);
		ci.common.adex    = clamp_i8_tc(it->ADex);
		ci.common.aint_   = clamp_i8_tc(it->AInt);
		ci.common.aagi    = clamp_i8_tc(it->AAgi);
		ci.common.awis    = clamp_i8_tc(it->AWis);
		ci.common.mr      = clamp_i8_tc(it->MR);
		ci.common.fr      = clamp_i8_tc(it->FR);
		ci.common.cr      = clamp_i8_tc(it->CR);
		ci.common.dr      = clamp_i8_tc(it->DR);
		ci.common.pr      = clamp_i8_tc(it->PR);
		ci.common.hp      = clamp_i8_tc(it->HP);
		ci.common.mana    = clamp_i8_tc(it->Mana);
		ci.common.ac      = clamp_i8_tc(it->AC);
		ci.common.stackable = it->Stackable ? 1 : 0;
		ci.common.light   = static_cast<uint8>(it->Light);
		ci.common.delay   = static_cast<uint8>(it->Delay);
		ci.common.damage  = static_cast<uint8>(it->Damage > 255 ? 255 : it->Damage);
		ci.common.range_  = static_cast<uint8>(it->Range);
		ci.common.itemtype= static_cast<uint8>(it->ItemType);
		ci.common.magic   = it->Magic ? 1 : 0;
		ci.common.material= static_cast<uint8>(it->Material);
		// items.color for legacy leather/chain/plate gear carries the sentinel
		// 0xFF000000 (alpha=FF, RGB=0). Modern clients ignore that via
		// PP.item_tint.UseTint; v29c stores this value on the item and later
		// echoes it back inside its own OP_WearChange when the player equips
		// the piece, driving its own local render — which multiplies the helm
		// texture by RGB=0 and paints it pitch-black. See NormalizeTintColor.
		ci.common.color   = static_cast<uint32>(Trilogy::NormalizeTintColor(it->Color));
		ci.common.classes = static_cast<uint16>(it->Classes);

		uint16 eff_id    = 0;
		int8   eff_type  = 0;
		int8   eff_level = 0;

		if (has_click) {
			eff_id    = static_cast<uint16>(it->Click.Effect);
			eff_type  = static_cast<int8>(it->Click.Type);
			// For a click effect, effectlevel1 is the level needed to use the
			// item, not the effect's power.  The click gate (eqgame.exe
			// 0x41f6a0, effect types 4 and 5) refuses "You are not sufficient
			// level to use this item." when it is above the player's level, and
			// CanUseItem (0x41ba72) — which also decides whether the item can be
			// equipped (0x47e5c4, 0x4a23ba) — fails when it is 51..127 and above
			// the player's level.  The only reads that use it as a caster level
			// are the worn-effect sums (0x423b0e, 0x425cf3), for effect type 2
			// alone, which is never a click.  So send the level the server
			// enforces: Client::Handle_OP_CastSpell requires Click.Level2 when it
			// is non-zero and nothing otherwise.  Click.Level is EQEmu's casting
			// level, mostly 0, and sending it let the two disagree on 733 of the
			// 1033 type 4/5 clickies v29c can show (616 must-equip, 117 class
			// clicks): usually the client allowed a click the server refused.
			// Consequence of the CanUseItem rule: a clicky with Level2 51+ now
			// cannot be equipped on this client below that level (113 items).
			eff_level = static_cast<int8>(it->Click.Level2 > 0 ? it->Click.Level2 : 0);
		} else if (has_scroll) {
			eff_id    = static_cast<uint16>(it->Scroll.Effect);
			eff_type  = static_cast<int8>(it->Scroll.Type);
			eff_level = static_cast<int8>(it->Scroll.Level);
		} else if (has_proc) {
			eff_id    = static_cast<uint16>(it->Proc.Effect);
			eff_type  = static_cast<int8>(it->Worn.Type > 0 ? it->Worn.Type : it->Proc.Type);
			eff_level = static_cast<int8>(it->Proc.Level);
		} else if (has_worn) {
			eff_id    = static_cast<uint16>(it->Worn.Effect);
			eff_type  = static_cast<int8>(it->Worn.Type);
			eff_level = static_cast<int8>(it->Worn.Level);
		}

		ci.common.effect1      = eff_id;
		ci.common.effect2      = eff_id;
		ci.common.effecttype1  = eff_type;
		ci.common.effecttype2  = eff_type;
		ci.common.effectlevel1 = static_cast<uint8>(eff_level);
		ci.common.effectlevel2 = static_cast<uint8>(eff_level);

		ci.common.casttime     = static_cast<uint32>(it->CastTime_);
		ci.common.sellrate     = static_cast<float>(it->SellRate);
		ci.common.skillmodtype = static_cast<uint16>(it->SkillModType);
		ci.common.skillmodvalue= static_cast<int16>(it->SkillModValue);
		ci.common.banedmgrace  = static_cast<int16>(it->BaneDmgRace);
		ci.common.banedmgbody  = static_cast<int16>(it->BaneDmgBody);
		ci.common.banedmgamt   = static_cast<uint8>(it->BaneDmgAmt > 255 ? 255 : it->BaneDmgAmt);
		ci.common.reclevel     = static_cast<uint8>(it->RecLevel);
		ci.common.recskill     = static_cast<uint8>(it->RecSkill);
		ci.common.procrate     = static_cast<uint16>(it->ProcRate < 0 ? 0 : it->ProcRate);
		ci.common.elemdmgtype  = static_cast<uint8>(it->ElemDmgType);
		ci.common.elemdmgamt   = static_cast<uint8>(it->ElemDmgAmt);
		ci.common.factionmod1  = static_cast<uint16>(it->FactionMod1 < 0 ? 0 : it->FactionMod1);
		ci.common.factionmod2  = static_cast<uint16>(it->FactionMod2 < 0 ? 0 : it->FactionMod2);
		ci.common.factionmod3  = static_cast<uint16>(it->FactionMod3 < 0 ? 0 : it->FactionMod3);
		ci.common.factionmod4  = static_cast<uint16>(it->FactionMod4 < 0 ? 0 : it->FactionMod4);
		ci.common.factionamt1  = static_cast<uint16>(it->FactionAmt1 < 0 ? 0 : it->FactionAmt1);
		ci.common.factionamt2  = static_cast<uint16>(it->FactionAmt2 < 0 ? 0 : it->FactionAmt2);
		ci.common.factionamt3  = static_cast<uint16>(it->FactionAmt3 < 0 ? 0 : it->FactionAmt3);
		ci.common.factionamt4  = static_cast<uint16>(it->FactionAmt4 < 0 ? 0 : it->FactionAmt4);
		ci.common.deity        = static_cast<uint16>(it->Deity);

		ci.common.normal.races = static_cast<uint16>(it->Races);
		if (has_click)
			ci.common.normal.click_effect_type = (it->Click.Type == 5) ? 3 : static_cast<int8>(it->Click.Type);
		else if (has_worn)
			ci.common.normal.click_effect_type = static_cast<int8>(it->Worn.Type);
		else if (has_scroll)
			ci.common.normal.click_effect_type = static_cast<int8>(it->Scroll.Type);
		else if (has_proc)
			ci.common.normal.click_effect_type = 2;

		// A charged item that has spent them all keeps 0 (the client's cast
		// check, 0x41f381, refuses it with "Item is out of charges"); any other
		// 0 is "no charges", which the client takes as -1.  Same rule as
		// TrilogyZoneServer::SendInventoryItems.
		int16_t ch = inst->GetCharges();
		const bool spent = (ch == 0 && it->MaxCharges > 0 && !inst->IsStackable());
		ci.common.charges = spent     ? static_cast<int8>(0)  :
		                    (ch == 0) ? static_cast<int8>(-1) :
		                                static_cast<int8>(ch > 127 ? 127 : ch);
	}

	return true;
}

// ============================================================
// HandleItemPacket — OP_ItemPacket (server → Trilogy client).
//
// The server sends OP_ItemPacket with a serialised item for loot window
// display (ItemPacketLoot), cursor delivery (ItemPacketLimbo), or
// inventory display (ItemPacketCharInventory).
//
// The packet is: { ItemPacketType PacketType (4 bytes) } followed by
// the binary bytes of InternalSerializedItem_Struct { int16 slot_id;
// const void* inst; } — inst is a live pointer to EQ::ItemInstance.
//
// We extract the pointer, build a ClassicItem_Struct, and send it:
//   ItemPacketLoot      → 0x5220 item / 0x5320 bag / 0x5620 book, slot_id = loot slot
//   ItemPacketLimbo     → 0x7821 item / 0x7921 bag / 0x7a21 book (the cursor)
//   ItemPacketCharInventory → itemclass opcode, translated slot
// ============================================================

void TrilogyClient::HandleItemPacket(const EQApplicationPacket* app)
{
	if (!app) return;

	// Minimum size: ItemPacketType (4) + InternalSerializedItem_Struct (>=10 with pointer)
	if (app->size < 4 + sizeof(EQ::InternalSerializedItem_Struct))
		return;

	const auto pkt_type = static_cast<ItemPacketType>(
	    *reinterpret_cast<const int32_t*>(app->pBuffer));

	const auto* isi = reinterpret_cast<const EQ::InternalSerializedItem_Struct*>(
	    app->pBuffer + 4);

	const auto* inst = reinterpret_cast<const EQ::ItemInstance*>(isi->inst);
	if (!inst) return;

	int16_t slot_id = isi->slot_id;

	// Determine output equip_slot for the ClassicItem_Struct.
	// Trilogy loot slots pass through; cursor (limbo) is slot 0 in v29c.
	int16_t equip_slot;
	uint16_t wire_opcode;
	bool to_cursor = false;
	const int itemclass = inst->GetItem() ? inst->GetItem()->ItemClass : 0;

	switch (pkt_type) {
	case ItemPacketLoot: {
		// EQEmu's Corpse::MakeLootRequestPackets iterates loot_slot from CORPSE_BEGIN
		// (23) skipping bits absent from CORPSE_BITMASK, so emu slots arrive sparse
		// (e.g. 23-30, 33, 34-54, 56) — that's what the `<< 34` mask layout produces
		// to avoid the PossessionsBitmask conflict at slots 31/32.  A raw slot_id-22
		// translation would give the v29c client wire slots 1-8, 11, 12-32, 34 with
		// gaps and a lone slot 34 that overflows the client's 30-entry corpse array.
		//
		// Renumber to sequential 0..29 (the client's 0x5220 handler, 0x496743
		// compare 0x2052, keeps a 30-entry list and takes a slot >= 30 as bag
		// content of slot (n-30)/10) — the wire → emu mapping is stored
		// on TrilogyClient so ZN_OP_LootItem's inbound handler can recover the
		// correct emu slot for Handle_OP_LootItem.  Reset per LootRequest.
		const int16_t wire = AssignLootWireSlot(slot_id);
		if (wire < 0) return; // over-cap; dropped by AssignLootWireSlot
		equip_slot   = wire;
		wire_opcode  = TrilogyCursor::LootOpcode(itemclass);
		LogInfo("[TRILOGY-LOOT] HandleItemPacket ItemPacketLoot: emu_slot={} → wire_slot={} item_id={}",
		        slot_id, equip_slot,
		        inst->GetItem() ? inst->GetItem()->ID : 0);
		break;
	}
	case ItemPacketLimbo:
		// Cursor delivery when cursor was already occupied (pre-RoF path in PutLootInInventory).
		// Treat identically to ItemPacketTrade at slotCursor.
		equip_slot  = 0;
		wire_opcode = TrilogyCursor::CursorOpcode(itemclass);
		to_cursor   = true;
		break;
	case ItemPacketTrade:
		// Looted item delivery.  Same slot translation as ItemPacketCharInventory and
		// SendInventoryItems: EQEmu slots 0-21 (equipment) share the same numbering as
		// v29c, while slot 22+ (ammo, general, bags) are shifted down by 1 because
		// v29c has no charm slot (EQEmu slot 0) and no power-source slot (EQEmu slot 21):
		// the client's 0x3120 handler (0x496743 jt[9] → 0x496213) files slots 0-29
		// (0 = cursor, 1-20 worn, 21 ammo, 22-29 general) and slot n in 30-340 into
		// bag (n-30)/10, index (n-30)%10, where bag 30 means the cursor.
		// Using slot_id-1 for equipment slots would put an item in the wrong worn slot
		// (e.g. slotPrimary=13 → 12=hands) and overwrite whatever is displayed there.
		// • slotCursor (33): cursor delivery (CursorOpcode), equip_slot=0.
		// • cursor bag content (EQEmu 351-360), when the bag was just queued for
		//   the cursor: nothing here.  SendCursorDelivery reads the contents from
		//   the inventory and sends them ahead of the bag.
		// • cursor bag content otherwise: OP_ItemTradeIn (0x3120) at wire 330-339
		//   — the client files wire slots 330-339 into the cursor bag
		//   ((n-30)/10 == 30 → cursor, 0x496213), but EQEmu
		//   internally addresses cursor bag content at invbag::CURSOR_BAG_BEGIN (351).
		//   Without this remap the packet lands in an unmapped wire range and the
		//   client renders the bag as empty — the reported "bag looted but arrives
		//   empty" symptom for right-click loot of bags that landed on cursor.
		// • general bag content (EQEmu 251-330): OP_ItemTradeIn (0x3120) at wire
		//   250-329 (slot_id-1 shift); the client's formula is bag (n-30)/10,
		//   index (n-30)%10, and 250+(bag_wire-22)*10+i matches the
		//   general slot 23-30 → wire 22-29 shift already applied to the parent bag.
		// • all other slots: OP_ItemTradeIn (0x3120) with the correct v29c equip_slot.
		// Bank slots (DB 2000-2110) are owned by SendInventoryItems (its own
		// 0x3120 pass) — drop here so the engine's m_inv post-zone-in pump doesn't
		// double-deliver bank top items.
		if (slot_id >= 2000 && slot_id <= 2110) return;
		if (slot_id == EQ::invslot::slotCursor) {
			equip_slot  = 0;
			wire_opcode = TrilogyCursor::CursorOpcode(itemclass);
			to_cursor   = true;
		} else if (slot_id >= EQ::invbag::CURSOR_BAG_BEGIN &&
		           slot_id <= EQ::invbag::CURSOR_BAG_END) {
			if (m_cursor_queue.FillingBag()) return;
			// Server 351..360 → wire 330..339 (the client's cursor-bag range,
			// 0x496213).
			equip_slot  = static_cast<int16_t>(slot_id - 21);
			wire_opcode = 0x3120;
		} else {
			equip_slot  = (slot_id >= 22) ? static_cast<int16_t>(slot_id - 1)
			                              : static_cast<int16_t>(slot_id);
			wire_opcode = 0x3120;
		}
		LogInfo("[TRILOGY-LOOT] HandleItemPacket ItemPacketTrade: emu_slot={} wire_slot={} wire_op=0x{:04x} item_id={}",
		        slot_id, equip_slot, wire_opcode,
		        inst->GetItem() ? inst->GetItem()->ID : 0);
		break;
	case ItemPacketCharInventory:
		// General inventory delivery: translate EQEmu slot to Trilogy slot.
		// Slots 0-21 pass through; 22-30 → 21-29 (no charm slot in v29c).
		// Bank slots owned by SendInventoryItems — see ItemPacketTrade comment.
		if (slot_id >= 2000 && slot_id <= 2110) return;
		equip_slot  = (slot_id >= 22) ? static_cast<int16_t>(slot_id - 1) : slot_id;
		wire_opcode = (inst->GetItem() && inst->GetItem()->ItemClass == 1) ? 0x6621 :
		              (inst->GetItem() && inst->GetItem()->ItemClass == 2) ? 0x6521 : 0x6421;
		break;
	case ItemPacketWorldContainer:
		// Tradeskill world container slot delivery, fired from Object::HandleClick
		// for each occupied bag slot after the OP_CraftingStation open.  EQEmu's
		// slot_id is the bag interior index 0..9 (EQ::invbag::SLOT_BEGIN..SLOT_END);
		// the client's OP_StationItem 0xfb20 handler (0x496743 jt[55]) takes
		// item.equipSlot as 0..9 (below the station's slot count).  The 4000-4009 wire range only shows up in
		// OP_MoveItem traffic (handled in TrilogyZoneServer::HandleMoveItem).
		equip_slot  = slot_id;
		wire_opcode = TrilogyCursor::StationOpcode(itemclass);
		LogInfo("[TRILOGY-TS] HandleItemPacket ItemPacketWorldContainer: bag_idx={} item_id={}",
		        slot_id, inst->GetItem() ? inst->GetItem()->ID : 0);
		break;
	case ItemPacketMerchant: {
		// Merchant window item.  EQEmu's BulkSendMerchantInventory sends
		// SendItemPacket(ml.slot - 1, inst, ItemPacketMerchant), so slot_id is the
		// 0-based window slot the client echoes back on buy.  The full buy price is
		// already baked into inst->GetPrice(); we divide by the price multiplier so
		// the client's redisplay (cost * pricemultiplier) shows the real buy price.
		//
		// ── v29c merchant window cap (30 items, hard) ────────────────────────
		// The client keeps a fixed 30-entry array of merchant item pointers:
		// its 0x0c20 handler (0x496743 compare 0x200c → 0x4937c3) stores the
		// item at state+0x6c5e0 + slot*4 with no bounds check, and +0x6c658,
		// right after entry 29, is the selected-item pointer.  So the server
		// must guard both initial fill and post-sell adds and silently drop
		// over-cap items (server-side choice).  Sending
		// OP_ShopItem with slot_id >= 30 walks past the array; corruption is
		// latent and surfaces a few transactions later as an AV reading a
		// pointer overwritten with item-name bytes (faulting addr decodes as
		// ASCII string fragment).  Drop here to keep the wire and the client's
		// buffer in sync.  Side effect: sells beyond the cap still complete
		// server-side (player gets money, item is added to merchant temp DB) —
		// the player just can't see it in the open window.
		static constexpr int kTrilogyMerchantWindowCap = 30;
		if (slot_id >= kTrilogyMerchantWindowCap) {
			LogInfo("[TRILOGY-MERCHANT] dropping ItemPacketMerchant slot={} (>= v29c cap {}) item={}",
			        slot_id, kTrilogyMerchantWindowCap,
			        inst->GetItem() ? inst->GetItem()->ID : 0);
			return;
		}

		Trilogy::structs::ClassicItem_Struct mci{};
		if (!BuildClassicItemFromInst(inst, mci, slot_id))
			return;

		const float rate = (m_merchant_rate > 0.0001f) ? m_merchant_rate : 1.0f;
		int64_t shown = static_cast<int64_t>(std::lround(static_cast<double>(inst->GetPrice()) / rate));
		if (shown < 0) shown = 0;
		mci.price = static_cast<int32_t>(shown > INT32_MAX ? INT32_MAX : shown);

		const EQ::ItemData* mit = inst->GetItem();

		// Sell rate is already in the price.  The client's buy price, eqgame.exe
		// 0x438550, is round(qty * price * pricemultiplier * (itemclass == 0 &&
		// sellrate > 1.0 ? sellrate : 1)), with price and sellrate read from
		// this item (+0x8c, +0xe4).  inst->GetPrice() is Price * SellRate
		// (BulkSendMerchantInventory), so the item's own sellrate would apply
		// a second time: the window showed a sellrate-2 scroll at twice our
		// price, and the affordability check before the buy request (0x463a0e)
		// refused it when the player could pay ours.  Merchant copies only;
		// every other item packet keeps the real sellrate.
		if (mit && mit->ItemClass == 0 /* common (has .common union) */) {
			mci.common.sellrate = 1.0f;
		}

		// Finite player-sold/unique stock: surface the stocked quantity in the
		// charges field so the client shows (and lets you buy back) more than one.
		// The Trilogy ClassicItem has no separate merchant-quantity field; charges
		// is the only place the client reads a count from.  (Regular stock has
		// merchant_count == -1 and keeps BuildClassicItemFromInst's charges value.)
		const int32_t mcount = inst->GetMerchantCount();
		if (mit && mit->ItemClass == 0 /* common (has .common union) */ && mcount > 0) {
			mci.common.charges = static_cast<int8_t>(mcount > 127 ? 127 : mcount);
		}

		// Record what the client now sees at this slot for the buy/sell handlers.
		MerchantWindowEntry e{};
		e.item_id        = mit ? mit->ID : 0;
		e.price          = inst->GetPrice();   // charged as-is (per unit)
		e.merchant_count = inst->GetMerchantCount(); // -1 = infinite regular stock
		e.merchant_slot  = inst->GetMerchantSlot();
		e.charges        = inst->GetCharges();
		SetMerchantWindowItem(slot_id, e);

		// Merchant LIST id (NPC MerchantType) for the Item_Shop_Struct header.
		uint32_t merchant_list_id = 0;
		if (Mob* mm = entity_list.GetMob(m_merchant_npc_id))
			if (mm->IsNPC())
				merchant_list_id = mm->CastToNPC()->MerchantType;

		Trilogy::structs::Item_Shop_Struct iss{};
		memset(&iss, 0, sizeof(iss));
		iss.merchantid = merchant_list_id;
		iss.itemtype   = mci.itemclass;
		iss.item       = mci;

		m_tzs->SendToSession(m_session_key, 0x0c20,
		                     reinterpret_cast<const uint8_t*>(&iss),
		                     static_cast<uint32_t>(sizeof(iss)));
		return;
	}
	default:
		return; // Other item packet types not yet translated.
	}

	Trilogy::structs::ClassicItem_Struct ci{};
	if (!BuildClassicItemFromInst(inst, ci, equip_slot))
		return;

	if (pkt_type == ItemPacketLoot || pkt_type == ItemPacketTrade || pkt_type == ItemPacketLimbo) {
		LogInfo("[TRILOGY-LOOT] HandleItemPacket WIRE op=0x{:04x} wire_slot={} item_id={} item_class={} bagtype={} charges={} stack={}",
		        wire_opcode, equip_slot,
		        inst->GetItem() ? inst->GetItem()->ID : 0,
		        inst->GetItem() ? (int)inst->GetItem()->ItemClass : -1,
		        inst->GetItem() ? (int)inst->GetItem()->BagType : -1,
		        inst->GetCharges(),
		        inst->IsStackable() ? 1 : 0);

		// Hex-dump the full 292-byte ClassicItem_Struct so we can diff a working
		// item against a v29c-killing item. Loot crashes are content-dependent —
		// the slot/id/order all check out but some field inside the struct chokes
		// the client. Without the bytes we are guessing.
		const auto* raw = reinterpret_cast<const uint8_t*>(&ci);
		const size_t total = sizeof(ci);
		const size_t row   = 32;
		const char*  iname = (inst->GetItem() && inst->GetItem()->Name) ? inst->GetItem()->Name : "?";
		LogInfo("[TRILOGY-LOOT] HEX DUMP {} bytes for item_id={} name=[{}]",
		        static_cast<unsigned>(total),
		        inst->GetItem() ? inst->GetItem()->ID : 0,
		        iname);
		for (size_t off = 0; off < total; off += row) {
			std::string line = fmt::format("[TRILOGY-LOOT] @0x{:03x}:", off);
			const size_t end = std::min(off + row, total);
			for (size_t i = off; i < end; ++i)
				line += fmt::format(" {:02x}", static_cast<unsigned>(raw[i]));
			LogInfo("{}", line);
		}
	}

	// Cursor deliveries go out one at a time, or the client destroys a second
	// item of the same id (see trilogy_cursor.h).
	if (to_cursor) {
		EnqueueOrSendSummonedItem(wire_opcode, inst->GetItem() ? inst->GetItem()->ID : 0, inst->GetCharges(),
		                          reinterpret_cast<const uint8_t*>(&ci),
		                          static_cast<uint32_t>(sizeof(ci)));
	} else {
		m_tzs->SendToSession(m_session_key, wire_opcode,
		                     reinterpret_cast<const uint8_t*>(&ci),
		                     static_cast<uint32_t>(sizeof(ci)));
	}

	// Loot echo (0xa020) is flushed by the caller in trilogy_zone.cpp
	// AFTER Handle_OP_LootItem returns — a server-side ordering where
	// the echo follows ALL item deliveries (bag + contents), not just the
	// first item.  Flushing here would place the echo between the bag and
	// its content items, which crashes the v29c client.
	if (pkt_type == ItemPacketLimbo) {
		LogInfo("[TRILOGY-LOOT] HandleItemPacket ItemPacketLimbo: flushing echo NOW (cursor path)");
		FlushPendingLootEcho();
	}
}
