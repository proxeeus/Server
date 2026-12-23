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


/*
 * The epics that have to be clicked: a bot wearing one uses it by itself.
 *
 *   cleric       resurrects the player with the Water Sprinkler, after the fight
 *                (TryRezOwnerCorpse). Never in a fight: clerics stay on their heals.
 *   enchanter    Speed of the Shissar is its only haste: no mana, 30 minutes.
 *   wizard       keeps Barrier of Force up between fights.
 *   druid, shaman, necromancer
 *                the free damage over time spell, on a mob that lives long enough.
 *   monk         Celestial Tranquility, whenever it runs out in melee.
 *   magician     the orb's elemental instead of its own pet. The orb has one
 *                charge: Summon Orb gives it back, as in the quest.
 *
 * ^epic use off: only when the player says so (^clickitem); an enchanter then
 * casts its own hastes again.
 *
 * An item click costs no mana, does not fizzle and does not wait for the spell
 * bar. The other epics work by being worn or by proc.
 */

#include "bot.h"
#include "bot_database.h"
#include "bot_tactics.h"
#include "corpse.h"
#include "npc.h"
#include "zone.h"
#include "../common/item_instance.h"
#include "../common/rulesys.h"

#include <algorithm>
#include <array>

extern Zone* zone;

namespace {

constexpr uint16 kSpellTranquility = 1940; // monk
constexpr uint16 kSpellShissar     = 1939; // enchanter
constexpr uint16 kSpellBarrier     = 1931; // wizard
constexpr uint16 kSpellElemental   = 1936; // magician
constexpr uint16 kSpellSummonOrb   = 1944; // magician: a new Orb of Mastery

constexpr float  kDotStartHPPct   = 98.0f; // as BotCastDOT: the tank has it...
constexpr float  kDotStopHPPct    = 15.0f; // ...and it is not nearly dead
constexpr float  kDotWorth        = 0.5f;  // the mob must live for this much of the spell
constexpr int32  kHasteRefreshTics = 10;   // renew between fights with a minute left
constexpr float  kOrbSpareManaPct = 70.0f; // a pet is up: a new orb only from spare mana
constexpr uint32 kMonkRetryMs     = 2000;
constexpr const char* kUseBucket  = "epic-use"; // "off": ^epic use off

struct EpicClick {
	uint8  class_id;
	uint32 item_id;
	uint16 spell_id;
};

constexpr std::array<EpicClick, 8> kEpicClicks{{
	{Class::Cleric,      5532,         1524},
	{Class::Druid,       20490,        1926},
	{Class::Monk,        10652,        kSpellTranquility},
	{Class::Shaman,      10651,        1932},
	{Class::Necromancer, 20544,        1938},
	{Class::Wizard,      14341,        kSpellBarrier},
	{Class::Magician,    MAG_EPIC_1_0, kSpellElemental},
	{Class::Enchanter,   10650,        kSpellShissar},
}};

const EpicClick* ClickOf(uint8 class_id)
{
	for (const auto& e : kEpicClicks) {
		if (e.class_id == class_id) {
			return &e;
		}
	}
	return nullptr;
}

bool Alive(Mob* m)
{
	return m && m->GetHP() > 0 && !(m->IsClient() && m->CastToClient()->IsDead());
}

} // namespace

// ============================================================
// The item
// ============================================================

EQ::ItemInstance* Bot::WornEpicClick(uint16& slot_id)
{
	const EpicClick* e = ClickOf(GetClass());
	if (!e) {
		return nullptr;
	}

	for (uint16 slot : {EQ::invslot::slotPrimary, EQ::invslot::slotHands}) {
		EQ::ItemInstance* inst = GetBotItem(slot);
		if (inst && inst->GetItem() && inst->GetItem()->ID == e->item_id) {
			slot_id = slot;
			return inst;
		}
	}
	return nullptr;
}

bool Bot::HasEpicClick(uint8 class_id)
{
	return ClickOf(class_id) != nullptr;
}

bool Bot::GetEpicUse()
{
	if (m_epic_use < 0) {
		m_epic_use = GetBucket(kUseBucket) == "off" ? 0 : 1;
	}
	return m_epic_use == 1;
}

void Bot::SetEpicUse(bool on)
{
	if (on) {
		DeleteBucket(kUseBucket);
	} else {
		SetBucket(kUseBucket, "off");
	}
	m_epic_use = on ? 1 : 0;
}

uint16 Bot::EpicClickSpell()
{
	uint16      slot = 0;
	const auto* inst = WornEpicClick(slot);
	if (!inst || !GetEpicUse()) {
		return 0;
	}

	const auto* item = inst->GetItem();
	if (
		item->Click.Effect != ClickOf(GetClass())->spell_id || !IsValidSpell(item->Click.Effect) ||
		item->Click.Level2 > GetLevel() || item->ReqLevel > GetLevel() || inst->GetCharges() == 0 ||
		(item->ID == MAG_EPIC_1_0 && !RuleB(Bots, CanClickMageEpicV1)) || !CheckItemReuseTimer(item->ID)
	) {
		return 0;
	}
	return item->Click.Effect;
}

bool Bot::UseEpicClick(Mob* tar)
{
	const uint16 spell_id = EpicClickSpell();
	uint16       slot     = 0;
	const auto*  inst     = WornEpicClick(slot);
	if (!spell_id || !inst || !tar || IsCasting()) {
		return false;
	}

	if (IsSitting()) {
		Stand();
	}
	if (!IsCastWhileInvisibleSpell(spell_id)) {
		CommonBreakInvisible();
	}

	const auto* item = inst->GetItem();
	SetIsUsingItemClick(true);
	if (!CastSpell(spell_id, tar->GetID(), EQ::spells::CastingSlot::Item, item->CastTime, 0, 0, slot)) {
		SetIsUsingItemClick(false);
		return false;
	}

	LogInfo("[BotTactics] [{}] uses [{}] on [{}]", GetCleanName(), item->Name, tar->GetCleanName());
	return true;
}

// ============================================================
// Damage over time (druid, shaman, necromancer)
// ============================================================

bool Bot::TacticsEpicDot(Mob* tar)
{
	const uint8 c = GetClass();
	if (c != Class::Druid && c != Class::Shaman && c != Class::Necromancer) {
		return false;
	}
	if (!Alive(tar) || !tar->IsNPC() || tar->IsMezzed() || tar->GetHPRatio() > kDotStartHPPct || tar->GetHPRatio() <= kDotStopHPPct) {
		return false;
	}

	const uint16 spell_id = EpicClickSpell();
	if (!spell_id) {
		return false;
	}

	// Nine seconds without a heal: not while someone in our care is hurt.
	// Its own mana does not matter, the click is free.
	if (c != Class::Necromancer && TacticsCareUnderPressure()) {
		return false;
	}

	uint16       slot    = 0;
	const uint32 cast_ms = WornEpicClick(slot)->GetItem()->CastTime;
	const auto*  p       = GetTacticsPlan();
	if (p) {
		const int   tics = CalcBuffDuration_formula(GetLevel(), spells[spell_id].buff_duration_formula, spells[spell_id].buff_duration);
		const float ttd  = p->MobSecondsToDeath(tar->GetID()); // 1e6: not known
		if (ttd < cast_ms / 1000.0f + tics * 6 * kDotWorth) {
			return false;
		}
	}

	// The same refusals as any harmful spell of ours (AIDoSpellCast).
	if (
		TacticsMagicImmune(spell_id, tar) || TacticsSpellTooFar(spell_id, tar) || TacticsResistBackoff(spell_id, tar) ||
		!IsValidSpellRange(spell_id, tar, false) || !CheckLosFN(tar) || !CheckWaterLoS(tar) ||
		tar->CanBuffStack(spell_id, GetLevel(), true) < 0 || tar->IsImmuneToSpell(spell_id, this)
	) {
		return false;
	}

	// One of us per mob: the second would only replace the first.
	if (m_tactics_key && !bot_tactics.ClaimCast(m_tactics_key, tar->GetID(), spell_id, GetID(), cast_ms + 2000)) {
		return false;
	}
	return UseEpicClick(tar);
}

// ============================================================
// Monk
// ============================================================

void Bot::TacticsEpicMelee()
{
	if (GetClass() != Class::Monk || FindBuff(kSpellTranquility)) {
		return;
	}

	const uint32 now = Timer::GetCurrentTime();
	if (now < m_epic_click_ms) {
		return;
	}
	m_epic_click_ms = now + kMonkRetryMs;

	// It shares its attack slot with Strength of Nature and the like, and takes
	// their place. Worth that for its 40% haste, not on top of a better one.
	const bool keep_buffs = spellbonuses.haste >= 40;
	if (EpicClickSpell() && CanBuffStack(kSpellTranquility, GetLevel(), keep_buffs) >= 0) {
		UseEpicClick(this);
	}
}

// ============================================================
// Haste (enchanter)
// ============================================================

// Speed of the Shissar would hold on `tar`, or is on it already (`renew`: and
// running out). It replaces a weaker haste, never anything else.
bool Bot::EpicHasteFits(Mob* tar, bool& has_it, bool& renew)
{
	has_it = false;
	renew  = false;

	const auto* buffs     = tar->GetBuffs();
	bool        replaces  = false;
	const int   slots     = tar->GetMaxTotalSlots();
	for (int i = 0; buffs && i < slots; ++i) {
		const uint16 on = buffs[i].spellid;
		if (!IsValidSpell(on)) {
			continue;
		}
		if (on == kSpellShissar) {
			has_it = true;
			renew  = buffs[i].ticsremaining <= kHasteRefreshTics && buffs[i].casterlevel <= GetLevel();
			return true;
		}

		const int stack = tar->CheckStackConflict(on, buffs[i].casterlevel, kSpellShissar, GetLevel(), nullptr, nullptr, i);
		if (stack < 0 || (stack > 0 && !IsEffectInSpell(on, SE_AttackSpeed))) {
			return false;
		}
		replaces |= stack > 0;
	}
	return replaces || tar->GetActiveBuffCount() < tar->GetMaxBuffSlots();
}

// Whoever swings: fighters and hybrids, and the enchanter's own pet in a group.
bool Bot::EpicHasteFor(Mob* tar)
{
	const auto* p = GetTacticsPlan();
	if (!p || !Alive(tar)) {
		return false;
	}
	if (tar->IsPet()) {
		return tar->GetOwner() == this && p->raid_group.empty();
	}
	return tar->GetArchetype() != Archetype::Caster;
}

bool Bot::TacticsEpicHaste()
{
	const auto* p = GetTacticsPlan();
	if (!p || GetClass() != Class::Enchanter || !EpicClickSpell()) {
		return false;
	}

	uint16       slot     = 0;
	const uint32 cast_ms  = WornEpicClick(slot)->GetItem()->CastTime;
	const bool   fighting = p->assist_target_id != 0;

	auto try_on = [&](Mob* m) -> bool {
		bool has_it = false;
		bool renew  = false;
		if (!EpicHasteFor(m) || !EpicHasteFits(m, has_it, renew) || (has_it && (!renew || fighting))) {
			return false;
		}
		if (m->IsBot()) {
			Bot* b = m->CastToBot();
			if (b->IsFDPulling() || b->GetPullingFlag() || b->GetReturningFlag()) {
				return false;
			}
		}
		if (!IsValidSpellRange(kSpellShissar, m, false) || !CheckLosFN(m)) {
			return false;
		}
		if (!bot_tactics.ClaimCast(m_tactics_key, m->GetID(), kSpellShissar, GetID(), cast_ms + 3000)) {
			return false; // another enchanter with the staff is on it
		}
		if (!UseEpicClick(m)) {
			bot_tactics.ReleaseCast(m_tactics_key, m->GetID(), kSpellShissar, GetID());
			return false;
		}
		if (!has_it) {
			TacticsNoteBuffCast();
		}
		return true;
	};

	if (try_on(entity_list.GetMob(p->main_tank_id))) {
		return true;
	}
	for (const uint8 archetype : {Archetype::Melee, Archetype::Hybrid}) {
		for (const uint16 id : p->members) {
			Mob* m = entity_list.GetMob(id);
			if (m && m->GetArchetype() == archetype && try_on(m)) {
				return true;
			}
		}
	}
	return try_on(GetPet());
}

// The staff gives this one its haste: no mana on another. The enchanter wearing
// it never casts its own; the others leave it to the staff between fights.
bool Bot::TacticsEpicHasteInstead(uint16 spell_id, Mob* tar)
{
	if (!tar || !IsValidSpell(spell_id) || !IsBeneficialSpell(spell_id) || !IsEffectInSpell(spell_id, SE_AttackSpeed)) {
		return false;
	}
	if (spells[spell_id].target_type != ST_Target) {
		return false; // songs, pet hastes, self buffs
	}

	const auto* p = GetTacticsPlan();
	if (!p) {
		return false;
	}

	auto covers = [&](Bot* b) {
		bool has_it = false;
		bool renew  = false;
		return b->GetClass() == Class::Enchanter && b->EpicClickSpell() && b->EpicHasteFor(tar) && b->EpicHasteFits(tar, has_it, renew);
	};

	if (covers(this)) {
		return true;
	}
	if (p->assist_target_id) {
		return false;
	}
	for (const uint16 id : p->members) {
		Mob* m = entity_list.GetMob(id);
		if (m && m != this && m->IsBot() && Alive(m) && covers(m->CastToBot())) {
			return true;
		}
	}
	return false;
}

// ============================================================
// Pet (magician)
// ============================================================

bool Bot::EpicOrbEmpty()
{
	uint16      slot = 0;
	const auto* inst = WornEpicClick(slot);
	return inst && GetClass() == Class::Magician && inst->GetCharges() == 0 && GetEpicUse() && RuleB(Bots, CanClickMageEpicV1);
}

bool Bot::RenewEpicOrb()
{
	if (
		!EpicOrbEmpty() || !IsValidSpell(kSpellSummonOrb) || GetMana() < spells[kSpellSummonOrb].mana ||
		!CheckSpellRecastTimer(kSpellSummonOrb) || IsCasting()
	) {
		return false;
	}
	if (IsSitting()) {
		Stand();
	}
	return CastSpell(kSpellSummonOrb, GetID(), EQ::spells::CastingSlot::Gem2);
}

// Summon Orb landed (SE_SummonItem). For a player it makes a new orb; the bot
// gets the charge back in the one it wears.
void Bot::EpicItemSummoned(uint32 item_id)
{
	uint16 slot = 0;
	auto*  inst = WornEpicClick(slot);
	if (item_id != MAG_EPIC_1_0 || !inst || inst->GetItem()->ID != item_id) {
		return;
	}

	inst->SetCharges(inst->GetItem()->MaxCharges);
	if (!database.botdb.SaveItemBySlot(this, slot, inst)) {
		LogError("[BotTactics] [{}] could not save the charge of [{}]", GetCleanName(), inst->GetItem()->Name);
	}
	SetSpellRecastTimer(kSpellSummonOrb, spells[kSpellSummonOrb].recast_time);
	LogInfo("[BotTactics] [{}] renews [{}]", GetCleanName(), inst->GetItem()->Name);
}

// No pet: the elemental, between fights (20 seconds is too long in one). A pet
// type the player chose (^petsettype) is respected.
bool Bot::TacticsEpicPet()
{
	const auto* p = GetTacticsPlan();
	if (GetClass() != Class::Magician || IsEngaged() || (p && p->assist_target_id) || IsPetChooser()) {
		return false;
	}
	if (EpicClickSpell()) {
		return UseEpicClick(this);
	}
	return RenewEpicOrb();
}

// ============================================================
// Between fights
// ============================================================

bool Bot::TacticsEpicUpkeep()
{
	switch (GetClass()) {
		case Class::Enchanter:
			return TacticsEpicHaste();
		case Class::Wizard: {
			if (
				!EpicClickSpell() || FindBuff(kSpellBarrier) || GetActiveBuffCount() >= GetMaxBuffSlots() ||
				CanBuffStack(kSpellBarrier, GetLevel(), true) < 0 || !UseEpicClick(this)
			) {
				return false;
			}
			TacticsNoteBuffCast();
			return true;
		}
		case Class::Magician: {
			Mob* pet = GetPet();
			if (!pet || !pet->IsNPC() || pet->IsEngaged() || IsPetChooser()) {
				return false; // no pet: BotCastPet
			}
			if (EpicOrbEmpty()) {
				return GetManaRatio() >= kOrbSpareManaPct && RenewEpicOrb();
			}
			// A lesser pet from the last fight makes room for the elemental.
			if (EpicClickSpell() && !pet->IsCharmed() && pet->CastToNPC()->GetPetSpellID() != kSpellElemental) {
				pet->Depop();
				SetPetID(0);
				return UseEpicClick(this);
			}
			return false;
		}
		default:
			return false;
	}
}
