/*	EQEMu: Everquest Server Emulator
	Copyright (C) 2001-2016 EQEMu Development Team (http://eqemulator.org)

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

#include "bot.h"
#include "object.h"
#include "raids.h"
#include "doors.h"
#include "quest_parser_collection.h"
#include "lua_parser.h"
#include "playerbot_chat.h"
#include "guild_mgr.h"
#include "bot_epics.h"
#include "bot_events.h"
#include "bot_tactics.h"
#include "../common/repositories/bot_inventories_repository.h"
#include "../common/repositories/bot_spell_settings_repository.h"
#include "../common/repositories/bot_starting_items_repository.h"
#include "../common/data_verification.h"
#include "../common/repositories/criteria/content_filter_criteria.h"
#include "../common/skill_caps.h"
#include "../../common/repositories/bot_data_repository.h"
#include "../common/features.h"
#include "trilogy_motion.h"

#include <algorithm>
#include <cmath>
#include <memory>

// This constructor is used during the bot create command
Bot::Bot(NPCType *npcTypeData, Client* botOwner) : NPC(npcTypeData, nullptr, glm::vec4(), Ground, false), rest_timer(1), ping_timer(1) {
	GiveNPCTypeData(npcTypeData);

	if (botOwner) {
		SetBotOwner(botOwner);
		_botOwnerCharacterID = botOwner->CharacterID();
	} else {
		SetBotOwner(nullptr);
		_botOwnerCharacterID = 0;
	}

	m_inv.SetInventoryVersion(EQ::versions::MobVersion::Bot);
	m_inv.SetGMInventory(false); // bot expansions are not currently implemented (defaults to static)

	_guildRank = 0;
	_guildId = 0;
	_lastTotalPlayTime = 0;
	_startTotalPlayTime = time(&_startTotalPlayTime);
	_lastZoneId = 0;
	_baseMR = npcTypeData->MR;
	_baseCR = npcTypeData->CR;
	_baseDR = npcTypeData->DR;
	_baseFR = npcTypeData->FR;
	_basePR = npcTypeData->PR;
	_baseCorrup = npcTypeData->Corrup;
	_baseAC = npcTypeData->AC;
	_baseSTR = npcTypeData->STR;
	_baseSTA = npcTypeData->STA;
	_baseDEX = npcTypeData->DEX;
	_baseAGI = npcTypeData->AGI;
	_baseINT = npcTypeData->INT;
	_baseWIS = npcTypeData->WIS;
	_baseCHA = npcTypeData->CHA;
	_baseATK = npcTypeData->ATK;
	_baseRace = npcTypeData->race;
	_baseGender = npcTypeData->gender;
	RestRegenHP = 0;
	RestRegenMana = 0;
	RestRegenEndurance = 0;
	m_enforce_spell_settings = false;
	m_bot_archery_setting = false;
	m_expansion_bitmask = -1;
	m_bot_caster_range = 0;
	SetBotID(0);
	SetBotSpellID(0);
	SetSpawnStatus(false);
	SetBotCharmer(false);
	SetPetChooser(false);
	SetRangerAutoWeaponSelect(false);
	SetTaunting(GetClass() == Class::Warrior || GetClass() == Class::Paladin || GetClass() == Class::ShadowKnight);
	SetDefaultBotStance();

	SetAltOutOfCombatBehavior(GetClass() == Class::Bard); // will need to be updated if more classes make use of this flag
	SetShowHelm(true);
	SetPauseAI(false);

	m_auto_defend_timer.Disable();
	SetGuardFlag(false);
	SetHoldFlag(false);
	SetAttackFlag(false);
	SetAttackingFlag(false);
	SetPullFlag(false);
	SetPullingFlag(false);
	SetReturningFlag(false);
	m_fd_pull_state     = FDPullState::None;
	m_fd_pull_target_id = 0;
	m_fd_manual         = false;
	m_rooted_reposition_target_id = 0;
	m_fd_tag_timer.Disable();
	m_fd_feign_check_timer.Disable();
	m_fd_reuse_timer.Disable();
	SetIsUsingItemClick(false);
	m_previous_pet_order = SPO_Guard;

	rest_timer.Disable();
	ping_timer.Disable();
	SetFollowDistance(BOT_FOLLOW_DISTANCE_DEFAULT);
	if (IsCasterClass(GetClass()))
		SetStopMeleeLevel((uint8)RuleI(Bots, CasterStopMeleeLevel));
	else
		SetStopMeleeLevel(255);
	feigned = false;
	// Do this once and only in this constructor
	GenerateAppearance();
	GenerateBaseStats();
	bot_timers.clear();

	// Calculate HitPoints Last As It Uses Base Stats
	current_hp = GenerateBaseHitPoints();
	current_mana = GenerateBaseManaPoints();
	cur_end = CalcBaseEndurance();
	hp_regen = CalcHPRegen();
	mana_regen = CalcManaRegen();
	end_regen = CalcEnduranceRegen();

	SetExtraHaste(database.botdb.GetBotExtraHasteByID(GetBotID()), false);

	strcpy(name, GetCleanName());
	memset(&_botInspectMessage, 0, sizeof(InspectMessage_Struct));
}

// This constructor is used when the bot is loaded out of the database
Bot::Bot(
	uint32 botID,
	uint32 botOwnerCharacterID,
	uint32 botSpellsID,
	double totalPlayTime,
	uint32 lastZoneId,
	NPCType *npcTypeData,
	int32 expansion_bitmask
)
	: NPC(npcTypeData, nullptr, glm::vec4(), Ground, false), rest_timer(1), ping_timer(1)
{
	GiveNPCTypeData(npcTypeData);

	_botOwnerCharacterID = botOwnerCharacterID;
	if (_botOwnerCharacterID > 0)
		SetBotOwner(entity_list.GetClientByCharID(_botOwnerCharacterID));

	auto bot_owner = GetBotOwner();

	m_inv.SetInventoryVersion(EQ::versions::MobVersion::Bot);
	m_inv.SetGMInventory(false); // bot expansions are not currently implemented (defaults to static)

	_guildRank = 0;
	_guildId = database.botdb.LoadBotGuild(botID);
	if (IsInAGuild()) {
		_guildRank = GUILD_MEMBER;
	}
	_lastTotalPlayTime = totalPlayTime;
	_startTotalPlayTime = time(&_startTotalPlayTime);
	_lastZoneId = lastZoneId;
	berserk = false;
	_baseMR = npcTypeData->MR;
	_baseCR = npcTypeData->CR;
	_baseDR = npcTypeData->DR;
	_baseFR = npcTypeData->FR;
	_basePR = npcTypeData->PR;
	_baseCorrup = npcTypeData->Corrup;
	_baseAC = npcTypeData->AC;
	_baseSTR = npcTypeData->STR;
	_baseSTA = npcTypeData->STA;
	_baseDEX = npcTypeData->DEX;
	_baseAGI = npcTypeData->AGI;
	_baseINT = npcTypeData->INT;
	_baseWIS = npcTypeData->WIS;
	_baseCHA = npcTypeData->CHA;
	_baseATK = npcTypeData->ATK;
	_baseRace = npcTypeData->race;
	_baseGender = npcTypeData->gender;
	current_hp = npcTypeData->current_hp;
	current_mana = npcTypeData->Mana;
	RestRegenHP = 0;
	RestRegenMana = 0;
	RestRegenEndurance = 0;
	m_expansion_bitmask = expansion_bitmask;
	SetBotID(botID);
	SetBotSpellID(botSpellsID);
	SetSpawnStatus(false);
	SetBotCharmer(false);
	SetPetChooser(false);
	SetRangerAutoWeaponSelect(false);
	feigned = false;
	bool stance_flag = false;
	if (!database.botdb.LoadStance(this, stance_flag) && bot_owner) {
		bot_owner->Message(
			Chat::White,
			fmt::format(
				"Failed to load stance for '{}'.",
				GetCleanName()
			).c_str()
		);
	}

	if (!stance_flag && bot_owner) {
		bot_owner->Message(
			Chat::White,
			fmt::format(
				"Could not locate stance for '{}'.",
				GetCleanName()
			).c_str()
		);
	}

	SetTaunting((GetClass() == Class::Warrior || GetClass() == Class::Paladin || GetClass() == Class::ShadowKnight) && (GetBotStance() == Stance::Aggressive));
	SetPauseAI(false);

	m_auto_defend_timer.Disable();
	SetGuardFlag(false);
	SetHoldFlag(false);
	SetAttackFlag(false);
	SetAttackingFlag(false);
	SetPullFlag(false);
	SetPullingFlag(false);
	SetReturningFlag(false);
	m_fd_pull_state     = FDPullState::None;
	m_fd_pull_target_id = 0;
	m_rooted_reposition_target_id = 0;
	m_fd_tag_timer.Disable();
	m_fd_feign_check_timer.Disable();
	m_fd_reuse_timer.Disable();
	SetIsUsingItemClick(false);
	m_previous_pet_order = SPO_Guard;

	rest_timer.Disable();
	ping_timer.Disable();
	SetFollowDistance(BOT_FOLLOW_DISTANCE_DEFAULT);
	if (IsCasterClass(GetClass()))
		SetStopMeleeLevel((uint8)RuleI(Bots, CasterStopMeleeLevel));
	else
		SetStopMeleeLevel(255);

	strcpy(name, GetCleanName());

	memset(&_botInspectMessage, 0, sizeof(InspectMessage_Struct));

	database.botdb.LoadInspectMessage(GetBotID(), _botInspectMessage);

	EquipBot();

	if (GetClass() == Class::Rogue) {
		m_evade_timer.Start();
	}

	if (GetClass() == Class::Monk || GetClass() == Class::Necromancer || GetClass() == Class::ShadowKnight)
		forget_timer.Start();

	m_CastingRoles.GroupHealer = false;
	m_CastingRoles.GroupSlower = false;
	m_CastingRoles.GroupNuker = false;
	m_CastingRoles.GroupDoter = false;

	GenerateBaseStats();

	bot_timers.clear();

	database.botdb.LoadTimers(this);

	//LoadAAs();

	if (database.botdb.LoadBuffs(this)) {
		//reapply some buffs
		uint32 buff_count = GetMaxBuffSlots();
		for (uint32 j1 = 0; j1 < buff_count; j1++) {
			if (!IsValidSpell(buffs[j1].spellid)) {
				continue;
			}

			const SPDat_Spell_Struct& spell = spells[buffs[j1].spellid];

			if (int NimbusEffect = GetSpellNimbusEffect(buffs[j1].spellid); NimbusEffect && !IsNimbusEffectActive(NimbusEffect)) {
				SendSpellEffect(NimbusEffect, 500, 0, 1, 3000, true);
			}

			for (int x1 = 0; x1 < EFFECT_COUNT; x1++) {
				switch (spell.effect_id[x1]) {
				case SE_IllusionCopy:
				case SE_Illusion: {
					if (spell.base_value[x1] == -1) {
						if (gender == Gender::Female) {
							gender = Gender::Male;
						} else if (gender == Gender::Male) {
							gender = Gender::Female;
						}

						SendIllusionPacket(
							AppearanceStruct{
								.gender_id = gender,
								.race_id = GetRace(),
							}
						);
					} else if (spell.base_value[x1] == -2) // WTF IS THIS
					{
						if (GetRace() == IKSAR || GetRace() == VAHSHIR || GetRace() <= GNOME) {
							SendIllusionPacket(
								AppearanceStruct{
									.gender_id = GetGender(),
									.helmet_texture = static_cast<uint8>(spell.max_value[x1]),
									.race_id = GetRace(),
									.texture = static_cast<uint8>(spell.limit_value[x1]),
								}
							);
						}
					} else if (spell.max_value[x1] > 0) {
						SendIllusionPacket(
							AppearanceStruct{
								.helmet_texture = static_cast<uint8>(spell.max_value[x1]),
								.race_id = static_cast<uint16>(spell.base_value[x1]),
								.texture = static_cast<uint8>(spell.limit_value[x1]),
							}
						);
					} else {
						SendIllusionPacket(
							AppearanceStruct{
								.helmet_texture = static_cast<uint8>(spell.max_value[x1]),
								.race_id = static_cast<uint16>(spell.base_value[x1]),
								.texture = static_cast<uint8>(spell.limit_value[x1]),
							}
						);
					}

					// SendIllusionPacket set the size of the new race.
					SendAppearancePacket(AppearanceType::Size, static_cast<uint32>(GetSize()));
					break;
				}
				case SE_Silence:
				{
					Silence(true);
					break;
				}
				case SE_Amnesia:
				{
					Amnesia(true);
					break;
				}
				case SE_DivineAura:
				{
					invulnerable = true;
					break;
				}
				case SE_Invisibility2:
				case SE_Invisibility:
				{
					invisible = true;
					SendAppearancePacket(AppearanceType::Invisibility, 1);
					break;
				}
				case SE_Levitate:
				{
					if (!zone->CanLevitate())
					{
							SendAppearancePacket(AppearanceType::FlyMode, 0);
							BuffFadeByEffect(SE_Levitate);
					}
					else {
						SendAppearancePacket(AppearanceType::FlyMode, 2);
					}
					break;
				}
				case SE_InvisVsUndead2:
				case SE_InvisVsUndead:
				{
					invisible_undead = true;
					break;
				}
				case SE_InvisVsAnimals:
				{
					invisible_animals = true;
					break;
				}
				case SE_AddMeleeProc:
				case SE_WeaponProc:
				{
					AddProcToWeapon(GetProcID(buffs[j1].spellid, x1), false, 100 + spells[buffs[j1].spellid].limit_value[x1], buffs[j1].spellid, buffs[j1].casterlevel);
					break;
				}
				case SE_DefensiveProc:
				{
					AddDefensiveProc(GetProcID(buffs[j1].spellid, x1), 100 + spells[buffs[j1].spellid].limit_value[x1], buffs[j1].spellid);
					break;
				}
				case SE_RangedProc:
				{
					AddRangedProc(GetProcID(buffs[j1].spellid, x1), 100 + spells[buffs[j1].spellid].limit_value[x1], buffs[j1].spellid);
					break;
				}
				}
			}
		}
	}

	CalcBotStats(false);
	hp_regen = CalcHPRegen();
	mana_regen = CalcManaRegen();
	end_regen = CalcEnduranceRegen();
	if (current_hp > max_hp)
		current_hp = max_hp;

	if (current_hp <= 0) {
		if (RuleB(Spells, BuffsFadeOnDeath)) {
			BuffFadeNonPersistDeath();
		}

		if (RuleB(Bots, ResurrectionSickness)) {
			int resurrection_sickness_spell_id = (
				RuleB(Bots, OldRaceRezEffects) &&
				(
					GetRace() == BARBARIAN ||
					GetRace() == DWARF ||
					GetRace() == TROLL ||
					GetRace() == OGRE
				) ?
				RuleI(Bots, OldResurrectionSicknessSpell) :
				RuleI(Bots, ResurrectionSicknessSpell)
			);
			SetHP(max_hp / 5);
			SetMana(0);
			SpellOnTarget(resurrection_sickness_spell_id, this); // Rezz effects
		} else {
			SetHP(GetMaxHP() / 20);
			SetMana(GetMaxMana() / 20);
			SetEndurance(GetMaxEndurance() / 20);
		}
	}

	if (current_mana > max_mana) {
		current_mana = max_mana;
	}

	cur_end = max_end;

	SetExtraHaste(database.botdb.GetBotExtraHasteByID(GetBotID()), false);
}

// In or out of a guild, for good and at once: the row is written first, then
// everybody in the zone sees the tag change without the bot being respawned.
void Bot::SetGuild(uint32 guild_id)
{
	const bool in = guild_id != GUILD_NONE && guild_id != 0;
	const bool ok = in
		? database.botdb.SaveBotGuild(GetBotID(), guild_id)
		: database.botdb.DeleteBotGuild(GetBotID());
	if (!ok) {
		LogError("Could not save the guild of bot [{}] ({})", GetCleanName(), GetBotID());
		return;
	}

	_guildId   = in ? guild_id : GUILD_NONE;
	_guildRank = in ? GUILD_MEMBER : GUILD_RANK_NONE;
	SendAppearancePacket(AppearanceType::GuildID, _guildId, true);
	SendAppearancePacket(AppearanceType::GuildRank, _guildRank, true);
}

void Bot::JoinOwnersGuild(Client* owner)
{
	if (!owner || GetBotOwnerCharacterID() != owner->CharacterID()) {
		if (owner) {
			owner->Message(Chat::White, "%s belongs to somebody else.", GetCleanName());
		}
		return;
	}
	if (IsInGuild(owner->GuildID())) {
		owner->Message(Chat::White, "%s is already in your guild.", GetCleanName());
		return;
	}
	if (IsInAGuild() && guild_mgr.GuildExists(GuildID())) {
		owner->Message(Chat::White, "%s is in another guild. Use ^guildremove first.", GetCleanName());
		return;
	}

	SetGuild(owner->GuildID());
	owner->Message(Chat::White, "%s joined %s.", GetCleanName(), guild_mgr.GetGuildName(GuildID()));
	playerbot_chat.NotifyGuildJoin(this);
}

Bot::~Bot() {
	AI_Stop();
	LeaveHealRotationMemberPool();

	// Still holding camp for a dead owner as it goes (its zone went to sleep
	// or shut down): nothing holds it any more, so drop the hold that tells
	// every other zone "not here". Left for its 600s, it made ^spawn refuse
	// the bot (qeynos 2026-10-23: ^spawn malbik typed 31 times).
	if (IsHoldingForOwner()) {
		DataBucket::DeleteData(OwnerHoldBucketKey(GetBotID()));
	}
	DataBucket::DeleteCachedBuckets(DataBucketLoadType::Bot, GetBotID());

	if (HasPet()) {
		GetPet()->Depop();
	}

	entity_list.RemoveBot(GetID());
	entity_list.RemoveBotPointer(this); // an id zeroed in death would leave us listed, freed

	if (GetGroup()) {
		GetGroup()->MemberZoned(this);
	}

	if (GetRaid()) {
		GetRaid()->MemberZoned(CastToClient());
	}
}

void Bot::SetBotID(uint32 botID) {
	_botID = botID;
	npctype_id = botID;
}

void Bot::SetBotSpellID(uint32 newSpellID) {
	npc_spells_id = newSpellID;
}

void Bot::SetSurname(std::string_view bot_surname) {

	_surname = bot_surname.substr(0, 31);

	if (spawned) {

		auto outapp = new EQApplicationPacket(OP_GMLastName, sizeof(GMLastName_Struct));
		auto gmn = (GMLastName_Struct*)outapp->pBuffer;

		strcpy(gmn->name, GetCleanName());
		strcpy(gmn->gmname, GetCleanName());
		strcpy(gmn->lastname, GetSurname().c_str());
		gmn->unknown[0] = 1;
		gmn->unknown[1] = 1;
		gmn->unknown[2] = 1;
		gmn->unknown[3] = 1;

		entity_list.QueueClients(this, outapp);
		safe_delete(outapp);
	}
}

void Bot::SetTitle(std::string_view bot_title) {

	_title = bot_title.substr(0, 31);

	if (spawned) {

		auto outapp = new EQApplicationPacket(OP_SetTitleReply, sizeof(SetTitleReply_Struct));
		auto strs = (SetTitleReply_Struct*)outapp->pBuffer;

		strs->is_suffix = 0;
		strn0cpy(strs->title, _title.c_str(), sizeof(strs->title));
		strs->entity_id = GetID();

		entity_list.QueueClients(this, outapp, false);
		safe_delete(outapp);
	}
}

void  Bot::SetSuffix(std::string_view bot_suffix) {

	_suffix = bot_suffix.substr(0, 31);

	if (spawned) {

		auto outapp = new EQApplicationPacket(OP_SetTitleReply, sizeof(SetTitleReply_Struct));
		auto strs = (SetTitleReply_Struct*)outapp->pBuffer;

		strs->is_suffix = 1;
		strn0cpy(strs->title, _suffix.c_str(), sizeof(strs->title));
		strs->entity_id = GetID();

		entity_list.QueueClients(this, outapp, false);
		safe_delete(outapp);
	}
}

uint32 Bot::GetBotArcheryRange() {
	const EQ::ItemInstance *range_inst = GetBotItem(EQ::invslot::slotRange);
	const EQ::ItemInstance *ammo_inst = GetBotItem(EQ::invslot::slotAmmo);
	if (!range_inst || !ammo_inst)
		return 0;

	const EQ::ItemData *range_item = range_inst->GetItem();
	const EQ::ItemData *ammo_item = ammo_inst->GetItem();
	if (!range_item || !ammo_item || range_item->ItemType != EQ::item::ItemTypeBow || ammo_item->ItemType != EQ::item::ItemTypeArrow)
		return 0;

	// everything is good!
	return (range_item->Range + ammo_item->Range);
}

void Bot::ChangeBotArcherWeapons(bool isArcher) {
	if ((GetClass()==Class::Warrior) || (GetClass()==Class::Paladin) || (GetClass()==Class::Ranger) || (GetClass()==Class::ShadowKnight) || (GetClass()==Class::Rogue)) {
		if (!isArcher) {
			BotAddEquipItem(EQ::invslot::slotPrimary, GetBotItemBySlot(EQ::invslot::slotPrimary));
			BotAddEquipItem(EQ::invslot::slotSecondary, GetBotItemBySlot(EQ::invslot::slotSecondary));
			SetAttackTimer();
			BotGroupSay(this, "My blade is ready");
		} else {
			BotRemoveEquipItem(EQ::invslot::slotPrimary);
			BotRemoveEquipItem(EQ::invslot::slotSecondary);
			BotAddEquipItem(EQ::invslot::slotAmmo, GetBotItemBySlot(EQ::invslot::slotAmmo));
			BotAddEquipItem(EQ::invslot::slotSecondary, GetBotItemBySlot(EQ::invslot::slotRange));
			SetAttackTimer();
			BotGroupSay(this, "My bow is true and ready");
		}
	}
	else
		BotGroupSay(this, "I don't know how to use a bow");
}

void Bot::Sit() {
	// Stood up a moment ago -- to walk, to cast, to step -- so not straight
	// back down. IsSitting() is false while moving, so the meditate check
	// sat a walking bot, which stopped the walk, which stood it again: 6-7
	// sit/stand pairs a bot a second at the end of a Veeshan's Peak fight
	// (2026-10-24, 234 appearance packets in one second), after both Kael
	// fixes. Whatever stands us, this caps it at one pair per kSitAfterStandMs.
	constexpr uint32 kSitAfterStandMs = 2000;
	const uint32     now              = Timer::GetCurrentTime();

	// Never in the middle of a cast: Divine Intervention on the main tank was
	// begun ten times in Kael (2026-10-24) and landed once -- the cleric sat
	// down 2-6 s into its 6 s cast.
	if (IsCasting() && GetClass() != Class::Bard) {
		return;
	}
	if (m_stood_ms && now - m_stood_ms < kSitAfterStandMs) {
		++m_sits_held;
		if (now - m_sits_held_logged_ms > 10000) {
			LogInfo("[BotAI] [{}] sit held [{}] times: stood up again within [{}] ms", GetCleanName(), m_sits_held, kSitAfterStandMs);
			m_sits_held_logged_ms = now;
			m_sits_held           = 0;
		}
		return;
	}

	if (IsMoving()) {
		moved = false;
		StopNavigation();
	}

	SetAppearance(eaSitting);
}

void Bot::Stand() {
	SetAppearance(eaStanding); // Mob::SetAppearance notes the stand for Sit()
}

bool Bot::IsSitting() const {
	bool result = false;
	if (GetAppearance() == eaSitting && !IsMoving())
		result = true;

	return result;
}

bool Bot::IsStanding() {
	bool result = false;
	if (GetAppearance() == eaStanding)
		result = true;

	return result;
}

NPCType *Bot::FillNPCTypeStruct(
	uint32 botSpellsID,
	const std::string& botName,
	const std::string& botLastName,
	uint8 botLevel,
	uint16 botRace,
	uint8 botClass,
	uint8 gender,
	float size,
	uint32 face,
	uint32 hairStyle,
	uint32 hairColor,
	uint32 eyeColor,
	uint32 eyeColor2,
	uint32 beard,
	uint32 beardColor,
	uint32 drakkinHeritage,
	uint32 drakkinTattoo,
	uint32 drakkinDetails,
	int32 hp,
	int32 mana,
	int32 mr,
	int32 cr,
	int32 dr,
	int32 fr,
	int32 pr,
	int32 corrup,
	int32 ac,
	uint32 str,
	uint32 sta,
	uint32 dex,
	uint32 agi,
	uint32 _int,
	uint32 wis,
	uint32 cha,
	uint32 attack
) {
	auto n = new NPCType{ 0 };

	strn0cpy(n->name, botName.c_str(), sizeof(n->name));
	strn0cpy(n->lastname, botLastName.c_str(), sizeof(n->lastname));

	n->current_hp = hp;
	n->max_hp = hp;
	n->size = size;
	n->runspeed = 1.25f;
	n->gender = gender;
	n->race = botRace;
	n->class_ = botClass;
	n->bodytype = 1;
	n->deity = Deity::Agnostic1;
	n->level = botLevel;
	n->npc_spells_id = botSpellsID;
	n->AC = ac;
	n->Mana = mana;
	n->ATK = attack;
	n->STR = str;
	n->STA = sta;
	n->DEX = dex;
	n->AGI = agi;
	n->INT = _int;
	n->WIS = wis;
	n->CHA = cha;
	n->MR = mr;
	n->FR = fr;
	n->CR = cr;
	n->PR = pr;
	n->DR = dr;
	n->Corrup = corrup;
	n->haircolor = hairColor;
	n->beardcolor = beardColor;
	n->eyecolor1 = eyeColor;
	n->eyecolor2 = eyeColor2;
	n->hairstyle = hairStyle;
	n->luclinface = face;
	n->beard = beard;
	n->drakkin_heritage = drakkinHeritage;
	n->drakkin_tattoo = drakkinTattoo;
	n->drakkin_details = drakkinDetails;
	n->hp_regen = 1;
	n->mana_regen = 1;
	n->trackable = true;
	n->maxlevel = botLevel;
	n->show_name = true;
	n->skip_global_loot = true;
	n->stuck_behavior = Ground;
	n->skip_auto_scale = true;

	return n;
}

NPCType *Bot::CreateDefaultNPCTypeStructForBot(
	const std::string& botName,
	const std::string& botLastName,
	uint8 botLevel,
	uint16 botRace,
	uint8 botClass,
	uint8 gender
) {
	auto n = new NPCType{ 0 };

	strn0cpy(n->name, botName.c_str(), sizeof(n->name));
	strn0cpy(n->lastname, botLastName.c_str(), sizeof(n->lastname));

	n->size = GetRaceGenderDefaultHeight(botRace, gender);
	n->runspeed = 0.7f;
	n->gender = gender;
	n->race = botRace;
	n->class_ = botClass;
	n->bodytype = 1;
	n->deity = Deity::Agnostic1;
	n->level = botLevel;
	n->AC = 12;
	n->ATK = 75;
	n->STR = 75;
	n->STA = 75;
	n->DEX = 75;
	n->AGI = 75;
	n->INT = 75;
	n->WIS = 75;
	n->CHA = 75;
	n->MR = 25;
	n->FR = 25;
	n->CR = 25;
	n->PR = 15;
	n->DR = 15;
	n->Corrup = 15;
	n->hp_regen = 1;
	n->mana_regen = 1;
	n->trackable = true;
	n->maxlevel = botLevel;
	n->show_name = true;
	n->skip_global_loot = true;
	n->stuck_behavior = Ground;

	return n;
}

void Bot::GenerateBaseStats()
{
	int BotSpellID = 0;

	// base stats
	uint32 Strength = _baseSTR;
	uint32 Stamina = _baseSTA;
	uint32 Dexterity = _baseDEX;
	uint32 Agility = _baseAGI;
	uint32 Wisdom = _baseWIS;
	uint32 Intelligence = _baseINT;
	uint32 Charisma = _baseCHA;
	uint32 Attack = _baseATK;
	int32 CorruptionResist = _baseCorrup;

	// Racial base resists: the values of Client::CalcMR/FR/CR/DR/PR
	// (client_mods.cpp), which match the v29c client. 25/25/25/15/15, except
	// Barbarian CR 35, Erudite MR 30 DR 10, Dwarf MR 30 PR 20, Troll FR 5,
	// Halfling DR 20 PR 20, Iksar FR 30 CR 15. Keyed on the base race, as the
	// client is, so an illusion does not change them. The class and level
	// parts are added in Bot::Calc*R, also as the client does.
	int32 MagicResist   = 25;
	int32 FireResist    = 25;
	int32 ColdResist    = 25;
	int32 DiseaseResist = 15;
	int32 PoisonResist  = 15;
	switch (GetBaseRace()) {
		case HUMAN:
		case WOOD_ELF:
		case HIGH_ELF:
		case DARK_ELF:
		case HALF_ELF:
		case OGRE:
		case GNOME:
		case VAHSHIR:
			break;
		case BARBARIAN:
			ColdResist = 35;
			break;
		case ERUDITE:
			MagicResist   = 30;
			DiseaseResist = 10;
			break;
		case DWARF:
			MagicResist  = 30;
			PoisonResist = 20;
			break;
		case TROLL:
			FireResist = 5;
			break;
		case HALFLING:
			DiseaseResist = 20;
			PoisonResist  = 20;
			break;
		case IKSAR:
			FireResist = 30;
			ColdResist = 15;
			break;
		case FROGLOK:
			MagicResist  = 30;
			PoisonResist = 30;
			break;
		case DRAKKIN:
			switch (GetDrakkinHeritage()) {
				case 0: FireResist    += 10; break;
				case 1: DiseaseResist += 10; break;
				case 2: MagicResist   += 10; break;
				case 3: PoisonResist  += 10; break;
				case 4: ColdResist    += 10; break;
				case 5:
					MagicResist   += 2;
					FireResist    += 2;
					ColdResist    += 2;
					DiseaseResist += 2;
					PoisonResist  += 2;
					break;
				default:
					break;
			}
			break;
		default:
			MagicResist = 20;
			FireResist  = 20;
			break;
	}

	// pulling fixed values from an auto-increment field is dangerous...
	switch (GetClass()) {
		case Class::Warrior:
			BotSpellID = 3001;
			Strength += 10;
			Stamina += 20;
			Agility += 10;
			Dexterity += 10;
			Attack += 12;
			break;
		case Class::Cleric:
			BotSpellID = 3002;
			Strength += 5;
			Stamina += 5;
			Agility += 10;
			Wisdom += 30;
			Attack += 8;
			break;
		case Class::Paladin:
			BotSpellID = 3003;
			Strength += 15;
			Stamina += 5;
			Wisdom += 15;
			Charisma += 10;
			Dexterity += 5;
			Attack += 17;
			break;
		case Class::Ranger:
			BotSpellID = 3004;
			Strength += 15;
			Stamina += 10;
			Agility += 10;
			Wisdom += 15;
			Attack += 17;
			break;
		case Class::ShadowKnight:
			BotSpellID = 3005;
			Strength += 10;
			Stamina += 15;
			Intelligence += 20;
			Charisma += 5;
			Attack += 17;
			break;
		case Class::Druid:
			BotSpellID = 3006;
			Stamina += 15;
			Wisdom += 35;
			Attack += 5;
			break;
		case Class::Monk:
			BotSpellID = 3007;
			Strength += 5;
			Stamina += 15;
			Agility += 15;
			Dexterity += 15;
			Attack += 17;
			break;
		case Class::Bard:
			BotSpellID = 3008;
			Strength += 15;
			Dexterity += 10;
			Charisma += 15;
			Intelligence += 10;
			Attack += 17;
			break;
		case Class::Rogue:
			BotSpellID = 3009;
			Strength += 10;
			Stamina += 20;
			Agility += 10;
			Dexterity += 10;
			Attack += 12;
			break;
		case Class::Shaman:
			BotSpellID = 3010;
			Stamina += 10;
			Wisdom += 30;
			Charisma += 10;
			Attack += 28;
			break;
		case Class::Necromancer:
			BotSpellID = 3011;
			Dexterity += 10;
			Agility += 10;
			Intelligence += 30;
			Attack += 5;
			break;
		case Class::Wizard:
			BotSpellID = 3012;
			Stamina += 20;
			Intelligence += 30;
			Attack += 5;
			break;
		case Class::Magician:
			BotSpellID = 3013;
			Stamina += 20;
			Intelligence += 30;
			Attack += 5;
			break;
		case Class::Enchanter:
			BotSpellID = 3014;
			Intelligence += 25;
			Charisma += 25;
			Attack += 5;
			break;
		case Class::Beastlord:
			BotSpellID = 3015;
			Stamina += 10;
			Agility += 10;
			Dexterity += 5;
			Wisdom += 20;
			Charisma += 5;
			Attack += 31;
			break;
		case Class::Berserker:
			BotSpellID = 3016;
			Strength += 10;
			Stamina += 15;
			Dexterity += 15;
			Agility += 10;
			Attack += 25;
			break;
		default:
			break;
	}

	float BotSize = GetSize();

	switch(GetRace()) {
		case HUMAN: // Humans have no race bonus
			break;
		case BARBARIAN:
			Strength += 28;
			Stamina += 20;
			Agility += 7;
			Dexterity -= 5;
			Wisdom -= 5;
			Intelligence -= 10;
			Charisma -= 20;
			BotSize = 7.0;
			break;
		case ERUDITE:
			Strength -= 15;
			Stamina -= 5;
			Agility -= 5;
			Dexterity -= 5;
			Wisdom += 8;
			Intelligence += 32;
			Charisma -= 5;
			break;
		case WOOD_ELF:
			Strength -= 10;
			Stamina -= 10;
			Agility += 20;
			Dexterity += 5;
			Wisdom += 5;
			BotSize = 5.0;
			break;
		case HIGH_ELF:
			Strength -= 20;
			Stamina -= 10;
			Agility += 10;
			Dexterity -= 5;
			Wisdom += 20;
			Intelligence += 12;
			Charisma += 5;
			break;
		case DARK_ELF:
			Strength -= 15;
			Stamina -= 10;
			Agility += 15;
			Wisdom += 8;
			Intelligence += 24;
			Charisma -= 15;
			BotSize = 5.0;
			break;
		case HALF_ELF:
			Strength -= 5;
			Stamina -= 5;
			Agility += 15;
			Dexterity += 10;
			Wisdom -= 15;
			BotSize = 5.5;
			break;
		case DWARF:
			Strength += 15;
			Stamina += 15;
			Agility -= 5;
			Dexterity += 15;
			Wisdom += 8;
			Intelligence -= 15;
			Charisma -= 30;
			BotSize = 4.0;
			break;
		case TROLL:
			Strength += 33;
			Stamina += 34;
			Agility += 8;
			Wisdom -= 15;
			Intelligence -= 23;
			Charisma -= 35;
			BotSize = 8.0;
			break;
		case OGRE:
			Strength += 55;
			Stamina += 77;
			Agility -= 5;
			Dexterity -= 5;
			Wisdom -= 8;
			Intelligence -= 15;
			Charisma -= 38;
			BotSize = 9.0;
			break;
		case HALFLING:
			Strength -= 5;
			Agility += 20;
			Dexterity += 15;
			Wisdom += 5;
			Intelligence -= 8;
			Charisma -= 25;
			BotSize = 3.5;
			break;
		case GNOME:
			Strength -= 15;
			Stamina -= 5;
			Agility += 10;
			Dexterity += 10;
			Wisdom -= 8;
			Intelligence += 23;
			Charisma -= 15;
			BotSize = 3.0;
			break;
		case IKSAR:
			Strength -= 5;
			Stamina -= 5;
			Agility += 15;
			Dexterity += 10;
			Wisdom += 5;
			Charisma -= 20;
			break;
		case VAHSHIR:
			Strength += 15;
			Agility += 15;
			Dexterity -= 5;
			Wisdom -= 5;
			Intelligence -= 10;
			Charisma -= 10;
			BotSize = 7.0;
			break;
		case FROGLOK:
			Strength -= 5;
			Stamina += 5;
			Agility += 25;
			Dexterity += 25;
			Charisma -= 25;
			BotSize = 5.0;
			break;
		case DRAKKIN:
			Strength -= 5;
			Stamina += 5;
			Agility += 10;
			Intelligence += 10;
			Wisdom += 5;
			BotSize = 5.0;
			break;
		default:
			break;
	}

	STR = Strength;
	STA = Stamina;
	DEX = Dexterity;
	AGI = Agility;
	WIS = Wisdom;
	INT = Intelligence;
	CHA = Charisma;
	ATK = Attack;
	MR = MagicResist;
	FR = FireResist;
	DR = DiseaseResist;
	PR = PoisonResist;
	CR = ColdResist;
	PhR = 0;
	Corrup = CorruptionResist;
	SetBotSpellID(BotSpellID);
	size = BotSize;
	pAggroRange = 0;
	pAssistRange = 0;
	raid_target = false;
	deity = 396;
}

void Bot::GenerateAppearance() {
	// Randomize facial appearance
	int iFace = 0;
	if (GetRace() == BARBARIAN) // Barbarian w/Tatoo
	{
		iFace = zone->random.Int(0, 79);
	}
	else
	{
		iFace = zone->random.Int(0, 7);
	}

	int iHair = 0;
	int iBeard = 0;
	int iBeardColor = 1;
	if (GetRace() == DRAKKIN) {
		iHair = zone->random.Int(0, 8);
		iBeard = zone->random.Int(0, 11);
		iBeardColor = zone->random.Int(0, 3);
	} else if (GetGender()) {
		iHair = zone->random.Int(0, 2);
		if (GetRace() == DWARF && zone->random.Int(1, 100) < 50) {
			iFace += 10;
		}
	} else {
		iHair = zone->random.Int(0, 3);
		iBeard = zone->random.Int(0, 5);
		iBeardColor = zone->random.Int(0, 19);
	}

	int iHairColor = 0;
	if (GetRace() == DRAKKIN) {
		iHairColor = zone->random.Int(0, 3);
	} else {
		iHairColor = zone->random.Int(0, 19);
	}

	auto iEyeColor1 = (uint8)zone->random.Int(0, 9);
	uint8 iEyeColor2 = 0;
	if (GetRace() == DRAKKIN) {
		iEyeColor1 = iEyeColor2 = (uint8)zone->random.Int(0, 11);
	} else if (zone->random.Int(1, 100) > 96) {
		iEyeColor2 = zone->random.Int(0, 9);
	} else {
		iEyeColor2 = iEyeColor1;
	}

	int iHeritage = 0;
	int iTattoo = 0;
	int iDetails = 0;
	if (GetRace() == DRAKKIN) {
		iHeritage = zone->random.Int(0, 6);
		iTattoo = zone->random.Int(0, 7);
		iDetails = zone->random.Int(0, 7);
	}
	luclinface = iFace;
	hairstyle = iHair;
	beard = iBeard;
	beardcolor = iBeardColor;
	haircolor = iHairColor;
	eyecolor1 = iEyeColor1;
	eyecolor2 = iEyeColor2;
	drakkin_heritage = iHeritage;
	drakkin_tattoo = iTattoo;
	drakkin_details = iDetails;
}

uint16 Bot::GetPrimarySkillValue() {
	EQ::skills::SkillType skill = EQ::skills::HIGHEST_SKILL; //because nullptr == 0, which is 1H Slashing, & we want it to return 0 from GetSkill
	if (bool equipped = m_inv.GetItem(EQ::invslot::slotPrimary); !equipped) {
		skill = EQ::skills::SkillHandtoHand;
	} else {
		uint8 type = m_inv.GetItem(EQ::invslot::slotPrimary)->GetItem()->ItemType; //is this the best way to do this?
		switch (type) {
			case EQ::item::ItemType1HSlash:
				skill = EQ::skills::Skill1HSlashing;
				break;
			case EQ::item::ItemType2HSlash:
				skill = EQ::skills::Skill2HSlashing;
				break;
			case EQ::item::ItemType1HPiercing:
				skill = EQ::skills::Skill1HPiercing;
				break;
			case EQ::item::ItemType1HBlunt:
				skill = EQ::skills::Skill1HBlunt;
				break;
			case EQ::item::ItemType2HBlunt:
				skill = EQ::skills::Skill2HBlunt;
				break;
			case EQ::item::ItemType2HPiercing:
				skill = EQ::skills::Skill2HPiercing;
				break;
			case EQ::item::ItemTypeMartial:
				skill = EQ::skills::SkillHandtoHand;
				break;
			default:
				skill = EQ::skills::SkillHandtoHand;
				break;
		}
	}

	return GetSkill(skill);
}

uint16 Bot::MaxSkill(EQ::skills::SkillType skillid, uint16 class_, uint16 level) const {
	return skill_caps.GetSkillCap(class_, skillid, level).cap;
}

uint32 Bot::GetTotalATK() {
	uint32 AttackRating = 0;
	uint32 WornCap = itembonuses.ATK;
	if (IsBot()) {
		AttackRating = ((WornCap * 1.342) + (GetSkill(EQ::skills::SkillOffense) * 1.345) + ((GetSTR() - 66) * 0.9) + (GetPrimarySkillValue() * 2.69));
		AttackRating += aabonuses.ATK + GroupLeadershipAAOffenseEnhancement();
		if (AttackRating < 10)
			AttackRating = 10;
	}
	else
		AttackRating = GetATK();

	AttackRating += spellbonuses.ATK;
	return AttackRating;
}

uint32 Bot::GetATKRating() {
	uint32 AttackRating = 0;
	if (IsBot()) {
		AttackRating = (GetSkill(EQ::skills::SkillOffense) * 1.345) + ((GetSTR() - 66) * 0.9) + (GetPrimarySkillValue() * 2.69);
		if (AttackRating < 10)
			AttackRating = 10;
	}
	return AttackRating;
}

int32 Bot::GenerateBaseHitPoints() {
	// Calc Base Hit Points
	int new_base_hp = 0;
	uint32 lm = GetClassLevelFactor();
	int32 Post255;
	int32 NormalSTA = GetSTA();
	if (GetOwner() && GetOwner()->CastToClient() && GetOwner()->CastToClient()->ClientVersion() >= EQ::versions::ClientVersion::SoD && RuleB(Character, SoDClientUseSoDHPManaEnd)) {
		float SoDPost255;
		if (((NormalSTA - 255) / 2) > 0)
			SoDPost255 = ((static_cast<float>(NormalSTA) - 255.0f) / 2.0f);
		else
			SoDPost255 = 0.0f;

		int hp_factor = GetClassHPFactor();

		if (level < 41)
			new_base_hp = (5 + (GetLevel() * hp_factor / 12) + ((NormalSTA - SoDPost255) * GetLevel() * hp_factor / 3600));
		else if (level < 81)
			new_base_hp = (5 + (40 * hp_factor / 12) + ((GetLevel() - 40) * hp_factor / 6) + ((NormalSTA - SoDPost255) * hp_factor / 90) + ((NormalSTA - SoDPost255) * (GetLevel() - 40) * hp_factor / 1800));
		else
			new_base_hp = (5 + (80 * hp_factor / 8) + ((GetLevel() - 80) * hp_factor / 10) + ((NormalSTA - SoDPost255) * hp_factor / 90) + ((NormalSTA - SoDPost255) * hp_factor / 45));
	} else {
		if (((NormalSTA - 255) / 2) > 0)
			Post255 = ((NormalSTA - 255) / 2);
		else
			Post255 = 0;

		new_base_hp = 5 + (GetLevel() * lm / 10) + ((NormalSTA - Post255) * GetLevel() * lm / 3000) + ((Post255 * 1) * lm / 6000);
	}
	base_hp = new_base_hp;
	return new_base_hp;
}

void Bot::LoadAAs() {

	aa_ranks.clear();

	int id = 0;
	int points = 0;
	auto iter = zone->aa_abilities.begin();
	while(iter != zone->aa_abilities.end()) {
		AA::Ability *ability = (*iter).second.get();

		//skip expendables
		if (!ability->first || ability->charges > 0) {
			++iter;
			continue;
		}

		id = ability->first->id;
		points = 0;

		AA::Rank *current = ability->first;

		if (current->level_req > GetLevel()) {
			++iter;
			continue;
		}

		while(current) {
			if (!CanUseAlternateAdvancementRank(current)) {
				current = nullptr;
			} else {
				current = current->next;
				points++;
			}
		}

		if (points > 0) {
			SetAA(id, points);
		}

		++iter;
	}
}

bool Bot::IsValidRaceClassCombo()
{
	return Bot::IsValidRaceClassCombo(GetRace(), GetClass());
}

bool Bot::IsValidRaceClassCombo(uint16 bot_race, uint8 bot_class)
{
	bool is_valid = false;
	auto classes = database.botdb.GetRaceClassBitmask(bot_race);
	if (auto bot_class_bitmask = GetPlayerClassBit(bot_class); classes & bot_class_bitmask) {
		is_valid = true;
	}
	return is_valid;
}

bool Bot::IsValidName()
{
	std::string name = GetCleanName();
	return Bot::IsValidName(name);
}

bool Bot::IsValidName(std::string& name)
{
	if (name.length() < 4)
		return false;
	if (!isupper(name[0]))
		return false;

	for (char c : name.substr(1)) {
		if (!RuleB(Bots, AllowCamelCaseNames) && !islower(c)) {
			return false;
		}
		if (isdigit(c) || ispunct(c)) {
			return false;
		}
	}

	return true;
}

bool Bot::Save()
{
	auto bot_owner = GetBotOwner();
	if (!bot_owner)
		return false;

	if (!GetBotID()) { // New bot record
		uint32 bot_id = 0;
		if (!database.botdb.SaveNewBot(this, bot_id) || !bot_id) {
			return false;
		}
		SetBotID(bot_id);
	}
	else { // Update existing bot record
		if (!database.botdb.SaveBot(this)) {
			return false;
		}
	}

	// All of these continue to process if any fail
	database.botdb.SaveBuffs(this);
	database.botdb.SaveTimers(this);
	database.botdb.SaveStance(this);
	BotDataRepository::SetTaunting(database, GetBotID(), IsTaunting());
	BotDataRepository::SetChatEnabled(database, GetBotID(), GetChatEnabled());

	if (!SavePet())
		bot_owner->Message(Chat::White, "Failed to save pet for '%s'", GetCleanName());

	return true;
}

// Called by PlayerBotChatEngine for every chat-enabled Bot that is in scope for
// a heard message, before the engine rolls a response for it.  Bots are a C++
// subsystem -- global_bot.pl is a seven-line commented-out stub -- so this, not
// a quest event, is their extension point.  The stock body only logs; after the
// opt-in gate the engine treats Bots and PlayerBots identically.
void Bot::OnChatHeard(Mob* speaker, uint8 channel, const std::string& msg)
{
	if (!RuleB(PlayerBotChat, LogDispatch)) {
		return;
	}

	LogInfo(
		"[pbchat] bot [{}] heard chan [{}] from [{}]: {}",
		GetCleanName(),
		channel,
		speaker ? speaker->GetCleanName() : "?",
		msg
	);
}

// ============================================================
// [19.5 / 19.20] combat callouts
//
// One shared shape, three events.  The channel choice is the whole of 19.20's
// combat half: a grouped bot calls the fight in GROUP chat, where the people
// who need to hear it are, rather than muttering it at the room.  Ungrouped
// falls back to /say exactly as Player_Bot.lua does.
//
// Routed through PlayerBotChatEngine::ScriptSayNamed rather than Say(): Say()
// delivers straight to real clients and never enters Overhear, so the line
// would be inert -- no other bot could hear "Incoming!" or answer it.  By name,
// not id, because category ids are AUTO_INCREMENT and differ per database.
// ============================================================

// True when this bot should put a combat line in group chat rather than /say.
static uint8 BotChatCombatChannel(Bot *b)
{
	return PlayerBotChatEngine::IsGroupedForChat(b) ? ChatChannel_Group : ChatChannel_Say;
}

void Bot::OnChatCombatEngaged(Mob* attacker)
{
	if (!GetChatEnabled() || !RuleB(PlayerBotChat, ChatEnabled)) {
		return;
	}

	// The chorus guard.  Category cooldowns are PER LISTENER, so six bots
	// engaging one pull are six independent timers and every one of them calls
	// the incoming -- the cooldown cannot solve this and a roll can.
	if (!zone || !zone->random.Roll(std::max(0, RuleI(PlayerBotChat, CombatCalloutChance)))) {
		// Logged, because "my bots never call incoming" and "my bots rolled a 4
		// in 5 and stayed quiet" look identical from the game and are fixed by
		// completely different things.
		if (RuleB(PlayerBotChat, LogDispatch)) {
			LogInfo("[pbchat] callout declined by roll: bot [{}] cat [aggro]", GetCleanName());
		}
		return;
	}

	// The mob that actually pulled aggro, as {target}.  Never a name from a
	// content pool -- that is §0.0's first violation wearing a new hat.
	const std::string target_name = attacker ? attacker->GetCleanName() : "";

	playerbot_chat.ScriptSayNamed(this, "aggro", BotChatCombatChannel(this), target_name);
}

void Bot::OnChatSlay(Mob* victim)
{
	if (!GetChatEnabled() || !RuleB(PlayerBotChat, ChatEnabled)) {
		return;
	}

	if (!zone || !zone->random.Roll(std::max(0, RuleI(PlayerBotChat, CombatCalloutChance)))) {
		if (RuleB(PlayerBotChat, LogDispatch)) {
			LogInfo("[pbchat] callout declined by roll: bot [{}] cat [victory]", GetCleanName());
		}
		return;
	}

	const std::string victim_name = victim ? victim->GetCleanName() : "";

	playerbot_chat.ScriptSayNamed(this, "victory", BotChatCombatChannel(this), victim_name);
}

void Bot::OnChatDeath(Mob* killer)
{
	if (!GetChatEnabled() || !RuleB(PlayerBotChat, ChatEnabled)) {
		return;
	}

	// Deliberately NOT behind CombatCalloutChance.  A death is one bot, once,
	// and the line is how the group finds out somebody needs a rez -- rolling
	// it away is the one case where silence costs the player something real.
	// The category cooldown in ScriptSay still bounds a repeated wipe.
	//
	// The killer is passed as {target} even though no shipped 'death' row uses
	// it: the engine genuinely witnessed what landed the blow, so a row that
	// names it would be honest, and handing it over now means the content pack
	// that wants it needs no code change.
	const std::string killer_name = killer ? killer->GetCleanName() : "";

	playerbot_chat.ScriptSayNamed(this, "death", BotChatCombatChannel(this), killer_name);
}

bool Bot::DeleteBot()
{
	auto bot_owner = GetBotOwner();
	if (!bot_owner) {
		return false;
	}

	if (!database.botdb.DeleteHealRotation(GetBotID())) {
		return false;
	}

	std::string query = StringFormat("DELETE FROM `bot_heal_rotation_members` WHERE `bot_id` = '%u'", GetBotID());
	auto results = database.QueryDatabase(query);
	if (!results.Success()) {
		bot_owner->Message(Chat::White, "Failed to delete heal rotation member '%s'", GetCleanName());
		return false;
	}

	query = StringFormat("DELETE FROM `bot_heal_rotation_targets` WHERE `target_name` LIKE '%s'", GetCleanName());
	results = database.QueryDatabase(query);
	if (!results.Success()) {
		bot_owner->Message(Chat::White, "Failed to delete heal rotation target '%s'", GetCleanName());
		return false;
	}

	if (!DeletePet()) {
		bot_owner->Message(Chat::White, "Failed to delete pet for '%s'", GetCleanName());
		return false;
	}

	if (GetGroup()) {
		RemoveBotFromGroup(this, GetGroup());
	}

	if (GetRaid()) {
		RemoveBotFromRaid(this);
	}

	if (!database.botdb.DeleteItems(GetBotID())) {
		return false;
	}

	if (!database.botdb.DeleteVault(GetBotID())) {
		return false;
	}

	if (!database.botdb.DeleteTimers(GetBotID())) {
		return false;
	}

	if (!database.botdb.DeleteBuffs(GetBotID())) {
		return false;
	}

	if (!database.botdb.DeleteStance(GetBotID())) {
		return false;
	}

	if (!database.botdb.DeleteBot(GetBotID())) {
		return false;
	}

	bot_epics.OnBotDeleted(GetBotID());
	bot_events.OnBotDeleted(GetBotID());

	if (!database.botdb.DeleteBotGuild(GetBotID())) {
		return false;
	}

	return true;
}

// Returns the current total play time for the bot
uint32 Bot::GetTotalPlayTime() {
	uint32 Result = 0;
	double TempTotalPlayTime = 0;
	time_t currentTime = time(&currentTime);
	TempTotalPlayTime = difftime(currentTime, _startTotalPlayTime);
	TempTotalPlayTime += _lastTotalPlayTime;
	Result = (uint32)TempTotalPlayTime;
	return Result;
}

bool Bot::LoadPet()
{
	if (GetPet())
		return true;

	auto bot_owner = GetBotOwner();
	if (!bot_owner)
		return false;

	if (GetClass() == Class::Wizard) {
		auto buffs_max = GetMaxBuffSlots();
		auto my_buffs = GetBuffs();
		if (buffs_max && my_buffs) {
			for (int index = 0; index < buffs_max; ++index) {
				if (IsEffectInSpell(my_buffs[index].spellid, SE_Familiar)) {
					MakePet(my_buffs[index].spellid, spells[my_buffs[index].spellid].teleport_zone);
					return true;
				}
			}
		}
	}

	uint32 pet_index = 0;
	if (!database.botdb.LoadPetIndex(GetBotID(), pet_index)) {
		return false;
	}
	if (!pet_index)
		return true;

	uint32 saved_pet_spell_id = 0;
	database.botdb.LoadPetSpellID(GetBotID(), saved_pet_spell_id);

	if (!IsValidSpell(saved_pet_spell_id)) {
		bot_owner->Message(Chat::White, "Invalid spell id for %s's pet", GetCleanName());
		DeletePet();
		return false;
	}

	std::string pet_name;
	uint32 pet_mana = 0;
	uint32 pet_hp = 0;
	uint32 pet_spell_id = 0;

	if (!database.botdb.LoadPetStats(GetBotID(), pet_name, pet_mana, pet_hp, pet_spell_id)) {
		return false;
	}

	// MakePet makes nothing when the spell's pet key is not in the pets table
	// ("Unable to find data for pet ...") -- and GetPet() was dereferenced
	// regardless, which crashed the zone on ^spawn / ^createraid for every bot
	// with a saved pet of that spell (Kael 2026-10-25, the skeleton keys).
	// The saved pet is dropped; the bot summons a new one when it can.
	MakePet(pet_spell_id, spells[pet_spell_id].teleport_zone, pet_name.c_str());
	if (!GetPet()) {
		LogInfo("[BotSpawn] [{}] saved pet [{}] ({}) could not be made: no pets row [{}]",
			GetCleanName(), spells[pet_spell_id].name, pet_spell_id, spells[pet_spell_id].teleport_zone);
		DeletePet();
		return false;
	}
	if (!GetPet()->IsNPC()) {
		DeletePet();
		return false;
	}

	NPC *pet_inst = GetPet()->CastToNPC();

	SpellBuff_Struct pet_buffs[PET_BUFF_COUNT];
	memset(pet_buffs, 0, (sizeof(SpellBuff_Struct) * PET_BUFF_COUNT));
	database.botdb.LoadPetBuffs(GetBotID(), pet_buffs);

	uint32 pet_items[EQ::invslot::EQUIPMENT_COUNT];
	memset(pet_items, 0, (sizeof(uint32) * EQ::invslot::EQUIPMENT_COUNT));
	database.botdb.LoadPetItems(GetBotID(), pet_items);

	pet_inst->SetPetState(pet_buffs, pet_items);
	pet_inst->CalcBonuses();
	pet_inst->SetHP(pet_hp);
	pet_inst->SetMana(pet_mana);

	return true;
}

bool Bot::SavePet()
{
	if (!GetPet() || GetPet()->IsFamiliar()) { // dead?
		return true;
	}

	NPC *pet_inst = GetPet()->CastToNPC();
	if (!pet_inst->GetPetSpellID() || !IsValidSpell(pet_inst->GetPetSpellID())) {
		return false;
	}

	auto bot_owner = GetBotOwner();
	if (!bot_owner) {
		return false;
	}

	auto pet_name = new char[64];
	SpellBuff_Struct pet_buffs[PET_BUFF_COUNT];
	uint32 pet_items[EQ::invslot::EQUIPMENT_COUNT];

	memset(pet_name, 0, 64);
	memset(pet_buffs, 0, (sizeof(SpellBuff_Struct) * PET_BUFF_COUNT));
	memset(pet_items, 0, (sizeof(uint32) * EQ::invslot::EQUIPMENT_COUNT));

	pet_inst->GetPetState(pet_buffs, pet_items, pet_name);

	std::string pet_name_str = pet_name;
	safe_delete_array(pet_name)

	if (!database.botdb.SavePetStats(GetBotID(), pet_name_str, pet_inst->GetMana(), pet_inst->GetHP(), pet_inst->GetPetSpellID())) {
		return false;
	}

	database.botdb.SavePetBuffs(GetBotID(), pet_buffs);
	database.botdb.SavePetItems(GetBotID(), pet_items);

	return true;
}

bool Bot::DeletePet()
{
	auto bot_owner = GetBotOwner();
	if (!bot_owner)
		return false;

	if (!database.botdb.DeletePetItems(GetBotID())) {
		return false;
	}
	if (!database.botdb.DeletePetBuffs(GetBotID())) {
		return false;
	}
	if (!database.botdb.DeletePetStats(GetBotID())) {
		return false;
	}

	if (!GetPet() || !GetPet()->IsNPC())
		return true;

	NPC* pet_inst = GetPet()->CastToNPC();
	pet_inst->SetOwnerID(0);

	SetPet(nullptr);

	return true;
}

bool Bot::Process()
{
	if (IsStunned() && stunned_timer.Check()) {
		Mob::UnStun();
	}

	if (!GetBotOwner()) {
		// No owner normally means leave. Holding camp for a dead owner it
		// means wait: take the owner back the moment it is here again, leave
		// when the time is up (bot_tactics.cpp).
		if (!IsHoldingForOwner()) {
			return false;
		}

		if (Timer::GetCurrentTime() >= m_owner_hold_until_ms) {
			EndOwnerHold();
			return false;
		}

		// ^recall from another zone: the owner wants this bot there now. Leave
		// the camp, so it can be spawned without a second copy standing here.
		if (Timer::GetCurrentTime() >= m_owner_hold_check_ms) {
			m_owner_hold_check_ms = Timer::GetCurrentTime() + 1000;
			if (DataBucket::GetData(OwnerHoldBucketKey(GetBotID())) == OWNER_HOLD_RECALLED) {
				LogInfo("[BotTactics] [{}] recalled by its owner: leaving camp", GetCleanName());
				EndOwnerHold();
				return false;
			}
		}

		if (Client* owner = entity_list.GetClientByCharID(GetBotOwnerCharacterID()); owner && !owner->IsDead()) {
			ResumeFromOwnerHold(owner);
		}
	}

	if (GetDepop()) {

		_botOwner = nullptr;
		_botOwnerCharacterID = 0;

		return false;
	}

	if (mob_close_scan_timer.Check()) {
		LogAIScanCloseDetail(
			"is_moving [{}] bot [{}] timer [{}]",
			moving ? "true" : "false",
			GetCleanName(),
			mob_close_scan_timer.GetDuration()
		);

		entity_list.ScanCloseMobs(close_mobs, this, IsMoving());
	}

	SpellProcess();

	// Bolts and arrows in the air. A client does this in Client::Process and
	// an NPC in Mob::AI_Process, which a bot never runs: its bolts were stored
	// (TrySpellProjectile) and never landed, and once all ten slots were taken
	// every further one failed. 1,412 Seeking Flames of Seukor in seven raid
	// logs, not one hit or resist (Kael, Temple of Veeshan, 2026-12).
	ProjectileAttack();

	// Era regen: note when the current sit began, for the "seated more than
	// 60 s" HP bonus (Mob::CalcEraHPRegen).  A player's client stamps this on
	// the sit transition itself; a bot has no packet for it, so sample here.
	{
		const bool sitting_now = IsSitting();
		if (sitting_now && !m_era_was_sitting) {
			m_era_sit_start_ms = Timer::GetCurrentTime();
		}
		m_era_was_sitting = sitting_now;
	}

	if (tic_timer.Check()) {

		// 6 seconds, or whatever the rule is set to has passed, send this position to everyone to avoid ghosting
		if (!IsEngaged() && !rest_timer.Enabled()) {
			rest_timer.Start(RuleI(Character, RestRegenTimeToActivate) * 1000);
		}

		BuffProcess();
		CalcRestState();

		if (currently_fleeing) {
			ProcessFlee();
		}

		// Era regen has no rest/fast regen: 2001 had none (see CalcHPRegen).
		const bool era_regen = RuleB(Character, TrilogyEraRegen);

		if (GetHP() < GetMaxHP()) {
			SetHP(GetHP() + CalcHPRegen() + (era_regen ? 0 : RestRegenHP));
		}

		if (GetMana() < GetMaxMana()) {
			SetMana(GetMana() + CalcManaRegen() + (era_regen ? 0 : RestRegenMana));
		}

		// How fast our mana really moves, tick to tick: regen less whatever
		// went out (^ready's estimate, BotTactics::Readiness).
		NoteManaTrend();

		CalcATK();

		if (GetEndurance() < GetMaxEndurance()) {
			SetEndurance(GetEndurance() + CalcEnduranceRegen() + RestRegenEndurance);
		}
	}

	if (send_hp_update_timer.Check(false)) {

		SendHPUpdate();
		if (HasPet()) {
			GetPet()->SendHPUpdate();
		}

		// hack fix until percentage changes can be implemented
		auto g = GetGroup();
		if (g) {

			g->SendManaPacketFrom(this);
			g->SendEndurancePacketFrom(this);
		}
	}

	if (GetAppearance() == eaDead && GetHP() > 0) {
		SetAppearance(eaStanding);
	}

	if (IsMoving()) {
		ping_timer.Disable();
	}
	else {

		if (!ping_timer.Enabled()) {
			ping_timer.Start(BOT_KEEP_ALIVE_INTERVAL);
		}

		if (ping_timer.Check()) {
			SentPositionPacket(0.0f, 0.0f, 0.0f, 0.0f, 0);
		}
	}

	if (auto_save_timer.Check()) {
		clock_t t = std::clock(); /* Function timer start */
		Save();
		LogDebug(
			"ZoneDatabase::SaveBotData [{}], done Took [{}] seconds",
			GetBotID(),
			((float)(std::clock() - t)) / CLOCKS_PER_SEC
		);
		auto_save_timer.Start(RuleI(Bots, AutosaveIntervalSeconds) * 1000);
	}

	if (IsStunned() || IsMezzed()) {
		return true;
	}

	AI_Process();

	return true;
}

void Bot::AI_Bot_Start(uint32 iMoveDelay) {
	Mob::AI_Start(iMoveDelay);
	if (!pAIControlled) {
		return;
	}

	if (AIBot_spells.empty()) {
		AIautocastspell_timer = std::make_unique<Timer>(1000);
		AIautocastspell_timer->Disable();
	} else {
		AIautocastspell_timer = std::make_unique<Timer>(500);
		AIautocastspell_timer->Start(RandomTimer(0, 300), false);
	}

	if (NPCTypedata) {
		ProcessSpecialAbilities(NPCTypedata->special_abilities);
		AI_AddNPCSpellsEffects(NPCTypedata->npc_spells_effects_id);
	}

	SendTo(GetX(), GetY(), GetZ());
	SaveGuardSpot(GetPosition());
}

void Bot::AI_Bot_Init()
{
	AIautocastspell_timer.reset(nullptr);
	casting_spell_AIindex = static_cast<uint8>(AIBot_spells.size());

	m_roambox.max_x		 = 0;
	m_roambox.max_y		 = 0;
	m_roambox.min_x		 = 0;
	m_roambox.min_y		 = 0;
	m_roambox.distance  = 0;
	m_roambox.dest_x		= 0;
	m_roambox.dest_y		= 0;
	m_roambox.dest_z		= 0;
	m_roambox.delay		 = 2500;
	m_roambox.min_delay = 2500;
}

void Bot::SpellProcess() {
	if (spellend_timer.Check(false))	{
		NPC::SpellProcess();
		if (GetClass() == Class::Bard && casting_spell_id != 0) casting_spell_id = 0;
	}
}

void Bot::BotMeditate(bool isSitting) {
	// Mid-walk (a step around or away from a mob): Sit() would stop the walk
	// and the step would stand us again to finish it, several times a second
	// (Kael 2026-10-23: 31 sit/stand packets a second from twelve healers
	// walking out of Derakor's reach). Sit once we are there.
	if (isSitting && m_step.until_ms && Timer::GetCurrentTime() < m_step.until_ms) {
		return;
	}

	if (isSitting) {
		float mana_sit_threshold = IsEngaged() ? 50.0f : 99.0f;

		// Mid-fight with a plan: med between heals whenever nothing can reach
		// us, as a real healer does; never with a mob on us (sitting takes crits).
		if (IsEngaged() && GetTacticsPlan()) {
			mana_sit_threshold = TacticsSafeToSit() ? 98.0f : 0.0f;
		}
		const bool hp_sit_condition   = !IsEngaged() && GetHPRatio() < 99.0f;
		if (GetManaRatio() < mana_sit_threshold || hp_sit_condition) {
			if (!IsSitting()) {
				Sit();
			}
		} else {
			if (IsSitting()) {
				Stand();
			}
		}
	} else {
		if (IsSitting()) {
			Stand();
		}
	}
}

void Bot::BotRangedAttack(Mob* other) {
	//make sure the attack and ranged timers are up
	//if the ranged timer is disabled, then they have no ranged weapon and shouldent be attacking anyhow
	if ((attack_timer.Enabled() && !attack_timer.Check(false)) || (ranged_timer.Enabled() && !ranged_timer.Check())) {
		LogCombatDetail("Bot Archery attack canceled. Timer not up. Attack [{}] ranged [{}]", attack_timer.GetRemainingTime(), ranged_timer.GetRemainingTime());
		Message(0, "Error: Timer not up. Attack %d, ranged %d", attack_timer.GetRemainingTime(), ranged_timer.GetRemainingTime());
		other->Say("Debug: timers aren't up!");
		return;
	}

	const auto rangedItem = GetBotItem(EQ::invslot::slotRange);
	const EQ::ItemData* RangeWeapon = nullptr;
	if (rangedItem)
		RangeWeapon = rangedItem->GetItem();
		
	
	if (!RangeWeapon)
	{
		other->Say("I need some kind of ranged weaponry!");
		return;
	}

	const auto ammoItem = GetBotItem(EQ::invslot::slotAmmo);
	const EQ::ItemData* Ammo = nullptr;
	if (ammoItem)
		Ammo = ammoItem->GetItem();

	// Proxeeus: there used to be an "|| !Ammo" in the below check but I removed it to
	// restore ^rpull functionality
	if (!RangeWeapon)
		return;

	if (RangeWeapon->ItemType == 7) // Throwing
	{
		if (!IsAttackAllowed(other) || IsCasting() || DivineAura() || IsStunned() || IsMezzed() || (GetAppearance() == eaDead))
			return;
		SendItemAnimation(other, RangeWeapon, EQ::skills::SkillThrowing);
		//DoArcheryAttackDmg(GetTarget(), rangedItem, ammoItem);
		DoArcheryAttackDmg(other, rangedItem, rangedItem); // watch

		LogCombatDetail("Shooting [{}] with bow [{}] ([{}]) and arrow [{}] ([{}])", other->GetCleanName(), RangeWeapon->Name, RangeWeapon->ID, Ammo->Name, Ammo->ID);
		if (!IsAttackAllowed(other) || IsCasting() || DivineAura() || IsStunned() || IsMezzed() || (GetAppearance() == eaDead))
			return;
		//break invis when you attack
		if (invisible) {
			Log(Logs::Detail, Logs::Combat, "Removing invisibility due to melee attack.");
			BuffFadeByEffect(SE_Invisibility);
			BuffFadeByEffect(SE_Invisibility2);
			invisible = false;
		}
		if (invisible_undead) {
			Log(Logs::Detail, Logs::Combat, "Removing invisibility vs. undead due to melee attack.");
			BuffFadeByEffect(SE_InvisVsUndead);
			BuffFadeByEffect(SE_InvisVsUndead2);
			invisible_undead = false;
		}

		if (invisible_animals) {
			Log(Logs::Detail, Logs::Combat, "Removing invisibility vs. animals due to melee attack.");
			BuffFadeByEffect(SE_InvisVsAnimals);
			invisible_animals = false;
		}

		//break invis when you attack
		if (invisible) {
			LogCombat("Removing invisibility due to melee attack");
			BuffFadeByEffect(SE_Invisibility);
			BuffFadeByEffect(SE_Invisibility2);
			invisible = false;
		}
		if (spellbonuses.NegateIfCombat)
			BuffFadeByEffect(SE_NegateIfCombat);

		if (invisible_undead) {
			LogCombat("Removing invisibility vs. undead due to melee attack");
			BuffFadeByEffect(SE_InvisVsUndead);
			BuffFadeByEffect(SE_InvisVsUndead2);
			invisible_undead = false;
			if (hidden || improved_hidden) {
				hidden = false;
				improved_hidden = false;
				EQApplicationPacket* outapp = new EQApplicationPacket(OP_SpawnAppearance, sizeof(SpawnAppearance_Struct));
				SpawnAppearance_Struct* sa_out = (SpawnAppearance_Struct*)outapp->pBuffer;
				sa_out->spawn_id = GetID();
				sa_out->type = 0x03;
				sa_out->parameter = 0;
				entity_list.QueueClients(this, outapp, true);
				safe_delete(outapp);
			}
		}
		else
		{
			EQ::ItemInstance* ammoItem = GetBotItem(EQ::invslot::slotAmmo);
			const EQ::ItemData* Ammo = nullptr;
			if (ammoItem)
				Ammo = ammoItem->GetItem();

			if (invisible_animals) {
				LogCombat("Removing invisibility vs. animals due to melee attack");
				BuffFadeByEffect(SE_InvisVsAnimals);
				invisible_animals = false;
			}

			if (!RangeWeapon || !Ammo) {
				return;
			}

			LogCombat("Shooting %s with bow %s (%d) and arrow %s (%d)", other->GetCleanName(), RangeWeapon->Name, RangeWeapon->ID, Ammo->Name, Ammo->ID);
			if (!IsAttackAllowed(other) || IsCasting() || DivineAura() || IsStunned() || IsMezzed() || (GetAppearance() == eaDead))
				return;

			SendItemAnimation(other, Ammo, EQ::skills::SkillArchery);
			//DoArcheryAttackDmg(GetTarget(), rangedItem, ammoItem);
			DoArcheryAttackDmg(other, rangedItem, ammoItem); // watch

			//break invis when you attack
			if (invisible) {
				LogCombat("Removing invisibility due to melee attack.");
				BuffFadeByEffect(SE_Invisibility);
				BuffFadeByEffect(SE_Invisibility2);
				invisible = false;
			}

			if (invisible_undead) {
				LogCombat("Removing invisibility vs. undead due to melee attack.");
				BuffFadeByEffect(SE_InvisVsUndead);
				BuffFadeByEffect(SE_InvisVsUndead2);
				invisible_undead = false;
			}

			if (invisible_animals) {
				LogCombat("Removing invisibility vs. animals due to melee attack.");
				BuffFadeByEffect(SE_InvisVsAnimals);
				invisible_animals = false;
			}

			if (spellbonuses.NegateIfCombat)
				BuffFadeByEffect(SE_NegateIfCombat);

			if (hidden || improved_hidden) {
				hidden = false;
				improved_hidden = false;
				EQApplicationPacket* outapp = new EQApplicationPacket(OP_SpawnAppearance, sizeof(SpawnAppearance_Struct));
				SpawnAppearance_Struct* sa_out = (SpawnAppearance_Struct*)outapp->pBuffer;
				sa_out->spawn_id = GetID();
				sa_out->type = 0x03;
				sa_out->parameter = 0;
				entity_list.QueueClients(this, outapp, true);
				safe_delete(outapp);
			}
		}
	}
}

bool Bot::CheckBotDoubleAttack(bool tripleAttack) {
	//Check for bonuses that give you a double attack chance regardless of skill (ie Bestial Frenzy/Harmonious Attack AA)
	uint32 bonusGiveDA = (aabonuses.GiveDoubleAttack + spellbonuses.GiveDoubleAttack + itembonuses.GiveDoubleAttack);
	// If you don't have the double attack skill, return
	if (!GetSkill(EQ::skills::SkillDoubleAttack) && !(GetClass() == Class::Bard || GetClass() == Class::Beastlord))
		return false;

	// You start with no chance of double attacking
	float chance = 0.0f;
	uint16 skill = GetSkill(EQ::skills::SkillDoubleAttack);
	int32 bonusDA = (aabonuses.DoubleAttackChance + spellbonuses.DoubleAttackChance + itembonuses.DoubleAttackChance);
	//Use skill calculations otherwise, if you only have AA applied GiveDoubleAttack chance then use that value as the base.
	if (skill)
		chance = ((float(skill + GetLevel()) * (float(100.0f + bonusDA + bonusGiveDA) / 100.0f)) / 500.0f);
	else
		chance = ((float(bonusGiveDA) * (float(100.0f + bonusDA) / 100.0f)) / 100.0f);

	//Live now uses a static Triple Attack skill (lv 46 = 2% lv 60 = 20%) - We do not have this skill on EMU ATM.
	//A reasonable forumla would then be TA = 20% * chance
	//AA's can also give triple attack skill over cap. (ie Burst of Power) NOTE: Skill ID in spell data is 76 (Triple Attack)
	//Kayen: Need to decide if we can implement triple attack skill before working in over the cap effect.
	if (tripleAttack) {
		// Only some Double Attack classes get Triple Attack [This is already checked in client_processes.cpp]
		int32 triple_bonus = (spellbonuses.TripleAttackChance + itembonuses.TripleAttackChance);
		chance *= 0.2f; //Baseline chance is 20% of your double attack chance.
		chance *= (float(100.0f + triple_bonus) / 100.0f); //Apply modifiers.
	}

	if (zone->random.Real(0, 1) < chance)
		return true;

	return false;
}

void Bot::SetTarget(Mob *mob)
{
	if (mob != this) {
		NPC::SetTarget(mob);
	}
}

void Bot::SetStopMeleeLevel(uint8 level) {
	if (IsCasterClass(GetClass()) || IsHybridClass(GetClass()))
		_stopMeleeLevel = level;
	else
		_stopMeleeLevel = 255;
}

void Bot::SetGuardMode() {

	StopMoving();
	m_GuardPoint = GetPosition();
	SetGuardFlag();

	if (HasPet() && (GetClass() != Class::Enchanter || GetPet()->GetPetType() != petAnimation || GetAA(aaAnimationEmpathy) >= 2)) {
		GetPet()->StopMoving();
	}
}

void Bot::SetHoldMode() {

	SetHoldFlag();
}

// AI Processing for the Bot object

constexpr float MAX_CASTER_DISTANCE[Class::PLAYER_CLASS_COUNT] = {
	0,
	(34 * 34),
	(24 * 24),
	(28 * 28),
	(26 * 26),
	(42 * 42),
	0,
	(30 * 30),
	0,
	(38 * 38),
	(54 * 54),
	(48 * 48),
	(52 * 52),
	(50 * 50),
	(32 * 32),
	0
};

Mob* Bot::GetNPCCharmer() const
{
	return m_npc_charmer_id ? entity_list.GetMob(m_npc_charmer_id) : nullptr;
}

// SE_Charm (spell_effects.cpp) has already interrupted us and wiped every
// hate list we were on.
void Bot::StartNPCCharm(Mob* charmer)
{
	m_npc_charmer_id = charmer->GetID();
	SetTarget(nullptr);
	StopMoving();
	LogInfo("[BotCharm] [{}] charmed by [{}]", GetCleanName(), charmer->GetCleanName());
}

void Bot::EndNPCCharm()
{
	if (!m_npc_charmer_id) {
		return;
	}

	Mob* charmer = GetNPCCharmer();
	LogInfo("[BotCharm] [{}] free of [{}]", GetCleanName(), charmer ? charmer->GetCleanName() : "its charmer");
	m_npc_charmer_id = 0;

	// Whatever we hit while charmed is a friend again.
	WipeHateList();
	SetTarget(nullptr);
	StopMoving();
}

// The charmed player's loop (Client::AI_Process): the master's target, else
// the top of its hate; in reach, swing; out of reach, run to it; nothing to
// fight, keep at the master's side.
void Bot::NPCCharmAI()
{
	Mob* charmer = GetNPCCharmer();
	if (!charmer || charmer->IsCorpse() || charmer->GetHP() <= 0) {
		BuffFadeByEffect(SE_Charm);
		EndNPCCharm(); // no charm buff left to fade (dispelled in the same tick)
		return;
	}

	if (CheckIfIncapacitated()) {
		return;
	}

	auto can_fight = [this](Mob* t) {
		return t && t != this && !t->IsCorpse() && t->GetHP() > 0 && IsAttackAllowed(t);
	};

	Mob* tar = GetTarget();
	if (!can_fight(tar)) {
		tar = charmer->GetTarget();
		if (!can_fight(tar)) {
			tar = charmer->GetHateTop();
		}
		if (!can_fight(tar)) {
			tar = nullptr;
		}
		SetTarget(tar);
	}

	if (!tar) {
		if (DistanceSquared(m_Position, charmer->GetPosition()) > 20.0f * 20.0f) {
			if (AI_movement_timer->Check()) {
				RunTo(charmer->GetX(), charmer->GetY(), charmer->GetZ());
			}
		}
		else if (IsMoving()) {
			StopMoving();
		}
		return;
	}

	if (!CombatRange(tar)) {
		if (AI_movement_timer->Check()) {
			RunTo(tar->GetX(), tar->GetY(), tar->GetZ());
		}
		return;
	}

	if (IsMoving()) {
		StopMoving();
	}
	FaceTarget(tar);

	if (!TryClassAttacks(tar)) {
		return;
	}
	if (!TryPrimaryWeaponAttacks(tar, GetBotItem(EQ::invslot::slotPrimary))) {
		return;
	}
	TrySecondaryWeaponAttacks(tar, GetBotItem(EQ::invslot::slotSecondary));
}

void Bot::AI_Process()
{

#define PULLING_BOT (GetPullingFlag() || GetReturningFlag())
#define NOT_PULLING_BOT (!GetPullingFlag() && !GetReturningFlag())
#define GUARDING (GetGuardFlag())
#define NOT_GUARDING (!GetGuardFlag())
#define HOLDING (GetHoldFlag())
#define NOT_HOLDING (!GetHoldFlag())
#define PASSIVE (GetBotStance() == Stance::Passive)
#define NOT_PASSIVE (GetBotStance() != Stance::Passive)

	Client* bot_owner = (GetBotOwner() && GetBotOwner()->IsClient() ? GetBotOwner()->CastToClient() : nullptr);

	if (!bot_owner) {
		if (IsHoldingForOwner()) {
			OwnerHoldAI(); // the owner died: hold camp without it
		}
		return;
	}

	auto raid = entity_list.GetRaidByBotName(GetName());
	uint32 r_group = RAID_GROUPLESS;
	if (raid) {
		raid->VerifyRaid();
		r_group = raid->GetGroup(GetName());

		if (mana_timer.Check(false)) {
			raid->SendHPManaEndPacketsFrom(this);
		}

		if (send_hp_update_timer.Check(false)) {
			raid->SendHPManaEndPacketsFrom(this);
		}
	}

	auto bot_group = GetGroup();

	// Charmed: the charmer's fight is ours, and nothing else of ours runs
	if (IsCharmedByNPC()) {
		if (IsAIControlled()) {
			NPCCharmAI();
		}
		return;
	}

	// Primary reasons for not processing AI
	if (!IsAIProcessValid(bot_owner, bot_group, raid)) {
		return;
	}

	// The shared plan of our raid or group (bot_tactics.cpp)
	RefreshTactics(raid, bot_group);
	TacticsPetChecks();
	TacticsGestureCheck(); // a wave / cheer / bow that is due, when we are free for it

	// Feigned to lose a mob that was on us: lie still, then get up
	if (TacticsFeignHold()) {
		return;
	}

	auto leash_owner = SetLeashOwner(bot_owner, bot_group, raid, r_group);

	if (!leash_owner) {
		return;
	}

	SetFollowID(leash_owner->GetID());

	auto follow_mob = SetFollowMob(leash_owner);

	SetBerserkState();

	// Secondary reasons for not processing AI
	if (CheckIfIncapacitated()) {
		return;
	}

	// Wipe: if we were picked to evacuate, that is all we do (bot_tactics.cpp)
	if (TacticsEvacCheck()) {
		return;
	}

	float fm_distance = DistanceSquared(m_Position, follow_mob->GetPosition());
	float lo_distance = DistanceSquared(m_Position, leash_owner->GetPosition());
	float leash_distance = RuleR(Bots, LeashDistance);

	// With a camp, our place on it is our follow point: idle casting,
	// meditating and the out-of-combat cast interrupt all measure from it.
	// Without one, our place in the formation behind the player is.
	// On a ferry with the player we stand where we were put.
	glm::vec3 camp_slot;
	if (IsOnDeck()) {
		fm_distance = 0.0f;
	}
	else if (TacticsCampSlot(camp_slot)) {
		fm_distance = DistanceSquared(glm::vec3(m_Position), camp_slot);
	}
	else if (NOT_GUARDING && TacticsFormationSlot(follow_mob, camp_slot)) {
		fm_distance = DistanceSquared(glm::vec3(m_Position), camp_slot);
	}

// CURRENTLY CASTING CHECKS

	if (CheckIfCasting(fm_distance)) {
		return;
	}

// HEAL ROTATION CASTING CHECKS

	HealRotationChecks();

// TACTICS: OUR TURN IN THE CH CHAIN

	if (TacticsChainCheck()) {
		return;
	}

	// ...and, well clear of our turn, a quick heal on a groupmate going down
	if (TacticsChainEmergency()) {
		return;
	}

	// ...or, with several of our group hurt by an area spell, a group heal
	if (TacticsGroupHeal()) {
		return;
	}

// MOVE-TO-CAST (a cast was skipped for range last cycle: go get in range)

	if (TryMoveToCast(leash_owner, leash_distance)) {
		return;
	}

// SITUATIONAL BUFFS (water breathing, the zone's raid resist)

	const bool in_place = IsHoldingCastPosition() ||
		(NOT_GUARDING && fm_distance <= GetFollowDistance()) ||
		(GUARDING && DistanceSquared(GetPosition(), GetGuardPoint()) <= GetFollowDistance());
	if (TacticsSituationalBuffs(in_place)) {
		return;
	}

	if (IsFDPulling()) {
		FDPullerProcess(bot_owner, raid);
		if (IsFDPulling()) { // still in FD state — skip normal AI this tick
			return;
		}
		// The pull is over (the mob is at camp, or it was called off): fall
		// through to the normal fight this tick
	}

	// ^attack: the mob that was targeted when it was given. The tank goes at
	// once, the rest when it has its lead (TacticsHoldForTank).
	// Held and acted-on orders go to the log: in the Temple of Veeshan
	// (2026-12-22) 65 bots still held 25 s after the order, past the 15 s
	// kOrderedLeadMaxMs, and nothing said why.
	if (m_attack_order_id) {
		Mob* ordered = entity_list.GetMob(m_attack_order_id);
		const uint32 held_ms = Timer::GetCurrentTime() - m_attack_order_ms;
		if (!ordered || ordered->IsCorpse() || ordered->GetHP() <= 0) {
			LogInfo("[BotTactics] [{}] ^attack order ends: its mob is gone after [{}] ms", GetCleanName(), held_ms);
			ClearAttackOrder();
		}
		else if (m_attack_order_now || !TacticsHoldForTank(ordered, true)) {
			LogInfo("[BotTactics] [{}] acts on ^attack: [{}] after [{}] ms", GetCleanName(), ordered->GetCleanName(), held_ms);
			ClearAttackOrder();
			SetOwnerTarget(bot_owner, ordered);
		}
		else if (m_attack_order_why != m_lead_why) {
			m_attack_order_why = m_lead_why;
			LogInfo("[BotTactics] [{}] holds ^attack on [{}] at [{}] ms: {}", GetCleanName(), ordered->GetCleanName(), held_ms, m_lead_why);
		}
	}
	else if (GetAttackFlag()) { // Push owner's target onto our hate list
		SetOwnerTarget(bot_owner);
	}
	else if (GetPullFlag()) { // Push owner's target onto our hate list and set flags so other bots do not aggro
		BotPullerProcess(bot_owner, raid);
	}

//ALT COMBAT (ACQUIRE HATE)

	glm::vec3 Goal(0, 0, 0);

	// We have aggro to choose from
	if (IsEngaged()) {

		if (rest_timer.Enabled()) {
			rest_timer.Disable();
		}

// PULLING FLAG (TARGET VALIDATION)

		if (GetPullingFlag()) {
			if (!PullingFlagChecks(bot_owner)) {
				return;
			}
		}

// RETURNING FLAG

		else if (GetReturningFlag()) {
			if (!ReturningFlagChecks(bot_owner, fm_distance)) {
				return;
			}
		}

// DEFAULT (ACQUIRE TARGET)

// VERIFY TARGET AND STANCE

		auto tar = GetBotTarget(bot_owner);
		if (!tar) {
			return;
		}

		// Off-tanks hold their add; the rest leave held adds for the main target
		tar = TacticsRetarget(tar);

		// Not a tank, a mob on us and hurting: feign it off (monk, necro, SK)
		if (TacticsShedAggro()) {
			return;
		}

// ATTACKING FLAG (HATE VALIDATION)

		if (GetAttackingFlag() && tar->CheckAggro(this)) {
			SetAttackingFlag(false);
		}

		float tar_distance = DistanceSquared(m_Position, tar->GetPosition());

// TARGET VALIDATION

		if (!IsValidTarget(bot_owner, leash_owner, lo_distance, leash_distance, tar, tar_distance)) {
			return;
		}

		// This causes conflicts with default pet handler (bounces between targets)
		if (NOT_PULLING_BOT && HasPet() && (GetClass() != Class::Enchanter || GetPet()->GetPetType() != petAnimation || GetAA(aaAnimationEmpathy) >= 2)) {

			// We don't add to hate list here because it's assumed to already be on the list
			GetPet()->SetTarget(tar);
		}

		if (DivineAura()) {
			return;
		}

		if (!(m_PlayerState & static_cast<uint32>(PlayerState::Aggressive))) {
			SendAddPlayerState(PlayerState::Aggressive);
		}

// PULLING FLAG (ACTIONABLE RANGE)

		if (GetPullingFlag()) {

			constexpr size_t PULL_AGGRO = 5225; // spells[5225]: 'Throw Stone' - 0 cast time

			if (tar_distance <= (spells[PULL_AGGRO].range * spells[PULL_AGGRO].range)) {

				StopMoving();
				CastSpell(PULL_AGGRO, tar->GetID());
				return;
			}
		}

// COMBAT RANGE CALCS

		bool atCombatRange;
		const EQ::ItemInstance* p_item;
		const EQ::ItemInstance* s_item;
		CheckCombatRange(tar, tar_distance, atCombatRange, p_item, s_item);

		// Walking round the mob (to its back, turning it, out of its front):
		// keep at it, no swings on the way (bot_tactics.cpp, TacticsStepping)
		if (TacticsStepping(tar)) {
			return;
		}

// ENGAGED AT COMBAT RANGE

		// We can fight
		if (atCombatRange) {

			// Not while it only turns to face the mob: a turn counts as moving,
			// and stopping it left the bot half turned, to start over next tick.
			if (IsMoving() && !turning) {
				StopMoving(CalculateHeadingToTarget(tar->GetX(), tar->GetY()));
				return;
			}

			if (AI_movement_timer->Check() && (!spellend_timer.Enabled() || GetClass() == Class::Bard)) {

				if (TryEvade(tar)) {
					return;
				}

				if (TryFacingTarget(tar)) {
					return;
				}
			}

			// Tanks: a mob on a healer or the player comes back to us now
			if (TacticsRescue()) {
				return;
			}

			// Tanks: taunt only what we hold; defensive discipline when it counts
			TacticsTankChecks(tar);

			// Main tank at camp: turn the mob's back to the group
			if (TacticsTankPositioning(tar, p_item, s_item)) {
				return;
			}

			// The main target is low or running: one of us snares it -- before
			// any repositioning, which would take the turn of a caster in reach
			if (TacticsSnareRunner(tar)) {
				return;
			}

			// Raid encounter: casters out of its reach, everyone out of its front
			if (TacticsEncounterPositioning(tar)) {
				return;
			}

			// A mob casting something that matters (a gate, a heal, an AE):
			// one of us bashes, kicks or stuns it
			if (TacticsInterrupt(tar)) {
				return;
			}

			// A named / raid fight: a death save on the main tank (clerics),
			// offensive disciplines once it is under 60% (melee)
			if (TacticsDeathSave()) {
				return;
			}
			TacticsBurn(tar);

			// In range but behind a pillar: walk until we can see it (the
			// cast paths only test LOS and give up) -- TryMoveToCast moves us
			TacticsCheckLineOfSight(tar);

			// Proxeeus: Warriors can't do much, but they're the masters of ROAST in my world.
			if (GetClass() == Class::Warrior && taunt_timer.Check() && tar && tar->IsNPC() && IsTaunting())
			{
				Taunt(tar->CastToNPC(), true, 100, false, 50000);
				taunt_timer.Start(TauntReuseTime * 1000);
				Shout("Come on, hit me your spineless goblin !");
			}

			//
			// Proxeeus: experimental code to try & get non-tanking bots to go automatically at the back of the current
			// target (to prevent ripostes and stuff).
			// Requirements:
			// - not being behind the target
			// - be a melee
			// - not be the first on the hate-list (ie: not tanking)
			//

			// Perma-rooted mobs use GetClosestEntOnHateList instead of highest hate for targeting.
			// Keep the tank ultra-close (2 units) so it always wins the "closest" race and the
			// mob never spins away from it toward a DPS bot.
			if (tar->IsPermaRooted() && this == tar->GetHateTop()) {
				if (DistanceNoZ(m_Position, tar->GetPosition()) > 5.0f) {
					const auto dest = TryMoveAlong(tar->GetPosition(), 2.0f, 0.0f);
					const float expected_z = tar->GetPosition().z - tar->GetZOffset() + GetZOffset();
					const float dz = dest.z - expected_z;
					if (dz > -15.0f && dz < 15.0f && Timer::GetCurrentTime() >= m_step.rest_ms) {
						StepBegin(this, m_step, tar, glm::vec3(dest)); // walked in, not teleported
						return;
					}
				}
			}

			if (!BehindMob(tar, GetX(), GetY()) && (GetClass() == Class::Rogue || GetClass() == Class::Ranger || GetClass() == Class::Monk ||
				GetClass() == Class::Bard || GetClass() == Class::Paladin || GetClass() == Class::ShadowKnight || GetClass() == Class::Warrior) && ( this != tar->GetHateTop()))
			{
				// Perma-rooted mobs target the closest entity on the hate list (not highest hate).
				// DPS bots must stay at max melee range so the tank (ultra-close) remains the
				// closest entity and the mob stays facing it.
				float reposition_dist = 10.0f;
				if (tar->IsPermaRooted()) {
					float melee_dist_max = 0.0f, melee_dist = 0.0f;
					CalcMeleeDistances(tar, p_item, s_item, false, false, melee_dist_max, melee_dist);
					reposition_dist = sqrtf(melee_dist_max) - 2.0f;
					if (reposition_dist < 5.0f)
						reposition_dist = 5.0f;
				}

				// Walk round its flank to the nearest spot of its back half, after a
				// moment to notice; no swings on the way (bot_tactics.cpp). Waiting
				// to react, or a ledge either way: fight from here.
				if (TacticsStepBehind(tar, reposition_dist)) {
					return;
				}
			}

			TacticsEpicMelee(); // a monk's epic: instant

			if (!IsBotNonSpellFighter() && AI_EngagedCastCheck()) {
				return;
			}

			// Up to this point, GetTarget() has been safe to dereference since the initial
			// if (!GetTarget() || GetAppearance() == eaDead) { return false; } call. Due to the chance of the target dying and our pointer
			// being nullified, we need to test it before dereferencing to avoid crashes

			// Close to the tank's hate: hold the swings until it builds a lead
			if (TacticsAggroBackoff(tar)) {
				return;
			}

			if (IsBotArcher() && TryRangedAttack(tar)) {
				return;
			}

			if (!IsBotArcher() && GetLevel() < GetStopMeleeLevel()) {
				if (!TryClassAttacks(tar)) {
					return;
				}

				if (!TryPrimaryWeaponAttacks(tar, p_item)) {
					return;
				}

				if (!TrySecondaryWeaponAttacks(tar, s_item)) {
					return;
				}
			}

			if (GetAppearance() == eaDead) {
				return;
			}
		}

// ENGAGED NOT AT COMBAT RANGE

		else if (!TryPursueTarget(leash_distance, Goal)) {
			return;
		}

// End not in combat range

		if (TryMeditate()) {
			return;
		}
	}
	else { // Out-of-combat behavior

		// A walk round a mob ends with the fight
		m_step     = BotStep{};
		m_pet_step = BotStep{};

		SetAttackFlag(false);
		SetAttackingFlag(false);
		if (!bot_owner->GetBotPulling()) {

			SetPullingFlag(false);
			SetReturningFlag(false);
		}

// TACTICS: RESURRECT A FALLEN BOT (after the fight, if we were picked)

		if (TryTacticsResurrect()) {
			return;
		}

// TACTICS: THE OWNER IS BACK BUT ITS CORPSE IS HERE (summon it, raise it)

		if (TryOwnerCorpseCare(bot_owner)) {
			return;
		}

// TACTICS: BARD -- travel song on the road, mana song while the group meds

		if (TacticsBardSongs(leash_owner)) {
			return;
		}

// TACTICS: ASSIST (join the tank's fight, or hold our add, without ^attack)

		if (TryTacticsAssist(leash_owner, leash_distance)) {
			return;
		}

// AUTO DEFEND (not while the player pulls: the camp waits for the mob)

		if (!TacticsPullActive() && TryAutoDefend(bot_owner, leash_distance) ) {
			return;
		}

		SetTarget(nullptr);

		if (HasPet() && (GetClass() != Class::Enchanter || GetPet()->GetPetType() != petAnimation || GetAA(aaAnimationEmpathy) >= 1)) {

			GetPet()->WipeHateList();
			GetPet()->SetTarget(nullptr);
		}

		if (m_PlayerState & static_cast<uint32>(PlayerState::Aggressive)) {
			SendRemovePlayerState(PlayerState::Aggressive);
		}

// OK TO IDLE

		// Ok to idle
		if (TryNonCombatMovementChecks(bot_owner, follow_mob, Goal)) {
			return;
		}
		if (!IsOnDeck()) {
			TacticsIdleFidget(leash_owner); // now and then: glance at the player, look around
		}
		if (TacticsCannibalize()) { // standing still between fights: health for mana
			return;
		}
		if (TryIdleChecks(fm_distance)) {
			return;
		}
		if (TryBardMovementCasts()) {
			return;
		}
	}
}

bool Bot::TryBardMovementCasts() {// Basically, bard bots get a chance to cast idle spells while moving

	if (GetClass() == Class::Bard && IsMoving() && NOT_PASSIVE && !spellend_timer.Enabled() && AI_think_timer->Check()) {

		AI_IdleCastCheck();
		return true;
	}
	return false;
}

bool Bot::TryMoveToCast(Client* leash_owner, float leash_distance)
{
	if (!m_cast_range_target_id) {
		return false;
	}

	if (IsOnDeck()) {
		ClearCastRangeIntent();
		return false;
	}

	const uint32 now = Timer::GetCurrentTime();

	// Pullers, guards and rooted bots keep their place; a cast in progress
	// means the intent is already served or superseded.
	if (
		now > m_cast_range_expire_ms ||
		IsCasting() ||
		PULLING_BOT ||
		IsFDPulling() ||
		GUARDING ||
		IsRooted()
	) {
		ClearCastRangeIntent();
		return false;
	}

	Mob* tar = entity_list.GetMob(m_cast_range_target_id);
	if (!tar || tar->IsCorpse() || tar->GetHP() <= 0) {
		ClearCastRangeIntent();
		return false;
	}

	// Never chase past the leash: a target that far off is not ours to serve.
	if (leash_owner && DistanceSquared(tar->GetPosition(), leash_owner->GetPosition()) > leash_distance) {
		ClearCastRangeIntent();
		return false;
	}

	// No spell: walking for line of sight only (TacticsCheckLineOfSight) --
	// see the target from no further than this.
	constexpr float kLosWalkRange = 60.0f;
	const bool      los_only      = !IsValidSpell(m_cast_range_spell_id);
	const char*     what          = los_only ? "line of sight" : spells[m_cast_range_spell_id].name;
	const float     range         = los_only ? kLosWalkRange : GetActSpellRange(m_cast_range_spell_id, spells[m_cast_range_spell_id].range);
	const float want  = range * 0.85f; // a margin, so a step from the target does not put us out again
	const float dist2 = DistanceSquared(m_Position, tar->GetPosition());

	if (dist2 <= want * want && CheckLosFN(tar)) {
		if (IsMoving()) {
			StopMoving(CalculateHeadingToTarget(tar->GetX(), tar->GetY()));
		}

		if (m_cast_range_moving) {
			LogInfo(
				"[BotAI] [{}] in range to cast [{}] on [{}] (dist [{:.0f}] range [{:.0f}])",
				GetCleanName(), what, tar->GetCleanName(), sqrtf(dist2), range
			);
		}

		// Stay here long enough for the cast check to fire, rather than being
		// pulled straight back to the follow point. AIDoSpellCast extends it
		// over the cast time.
		m_cast_position_hold_ms = now + 3000;
		ClearCastRangeIntent();
		return false;
	}

	// On top of the target and still no line of sight: nothing more walking can fix.
	if (dist2 <= 10.0f * 10.0f) {
		LogInfo(
			"[BotAI] [{}] gave up moving to cast [{}] on [{}]: no line of sight at [{:.0f}]",
			GetCleanName(), what, tar->GetCleanName(), sqrtf(dist2)
		);
		GiveUpCastWalk(tar->GetID());
		return false;
	}

	// Not getting any closer (wall, ledge, water): drop it rather than run
	// into the scenery; the next cast check finds something else to do.
	if (m_cast_range_moving && m_cast_progress.Stalled(glm::vec3(m_Position), now, 4000)) {
		LogInfo(
			"[BotAI] [{}] gave up moving to cast [{}] on [{}]: no way through",
			GetCleanName(), what, tar->GetCleanName()
		);
		m_cast_progress.Reset();
		GiveUpCastWalk(tar->GetID());
		return false;
	}

	if (!m_cast_range_moving) {
		m_cast_progress.Reset();
		m_cast_range_moving = true;
		LogInfo(
			"[BotAI] [{}] moving to cast [{}] on [{}] (dist [{:.0f}] range [{:.0f}] priority [{}])",
			GetCleanName(), what, tar->GetCleanName(), sqrtf(dist2), range, m_cast_range_priority
		);
	}

	if (AI_movement_timer->Check()) {
		if (IsSitting()) {
			Stand();
		}

		if (rest_timer.Enabled()) {
			rest_timer.Disable();
		}

		RunTo(tar->GetX(), tar->GetY(), tar->GetZ());
	}

	return true;
}

bool Bot::TryNonCombatMovementChecks(Client* bot_owner, const Mob* follow_mob, glm::vec3& Goal) {// Non-engaged movement checks

	if (IsOnDeck()) {
		return false;
	}

	// Walked away to make a cast: don't get pulled back before it lands.
	if (IsHoldingCastPosition()) {
		return false;
	}

	if (AI_movement_timer->Check() && (!IsCasting() || GetClass() == Class::Bard)) {
		// At camp each bot has its own place on a ring around it; it stands
		// there rather than trailing the player around (bot_tactics.cpp).
		glm::vec3 camp_slot;
		const bool at_camp = !GUARDING && TacticsCampSlot(camp_slot);
		// Away from camp, a loose formation behind the player instead of a
		// clump on top of them (bot_tactics.cpp).
		const bool in_formation = !GUARDING && !at_camp && TacticsFormationSlot(follow_mob, camp_slot);

		if (GUARDING) {
			Goal = GetGuardPoint();
		}
		else if (at_camp || in_formation) {
			Goal = camp_slot;
		}
		else {
			Goal = follow_mob->GetPosition();
		}

		// Off the corpse the unit just killed, so the player can click it.
		const bool on_loot_spot = !GUARDING && TacticsKeepOffLootSpot(Goal);

		float destination_distance = DistanceSquared(GetPosition(), Goal);
		// a place is 3 units (a formation slot 4), not follow range -- but a
		// bot sitting to med near it does not get up to shuffle the rest of
		// the way: Sit() stops the walk and RunTo() stands it, and with the
		// idle checks sitting it anywhere within follow range that bobbed
		// bots up and down several times a second (FoB/Kurn logs, 2026-10-22)
		const bool  settled         = IsSitting() && (at_camp || in_formation);
		// A slot behind a leader on the move is not reached: stopping 4 units
		// short of it and setting off again as it moved on made a following
		// bot stop and start several times a second.
		const bool  slot_moving     = in_formation && follow_mob->IsMoving();
		const float arrive_distance = on_loot_spot ? 1.0f : settled ? static_cast<float>(GetFollowDistance()) :
			at_camp ? 9.0f : slot_moving ? 1.0f : in_formation ? 16.0f : static_cast<float>(GetFollowDistance());

		// Near its slot, a bot keeps its leader's pace instead of running at
		// full speed into it, stopping and running again: a player walking
		// backwards (~17 u/s) against bots running at ~27 had every follower
		// switching between run and stand several times a second. The pace is
		// the leader's speed plus a pull toward the slot; 0.58 u/s per speed
		// unit (MoveToCommand::Process).
		//
		// The pace is held until it is two steps (4 units, ~2.3 u/s) off,
		// not re-set to the nearest step every tick (2026-12-22): the gap
		// moves a little each tick, and every new speed is a new movement
		// packet to every player in range (MoveToCommand::Process, "When speed
		// changes") -- with 72 bots behind a running player, part of the ~25
		// rows a second each bot was sent.
		//
		// 2026-12-27: in the steps a v29c client can show (4.27 u/s, see
		// TrilogyMotion::ClientSpeed): the leader's own step, one more when well
		// behind the slot (two when far), one less when past it.  No more than
		// that: the client moves the legs with the speed (0x490082, 1 + v/2).  The slot jumps
		// ~7 units with every position the leader's client reports, so the
		// margins are wide.  And it walks toward a spot in front of the slot:
		// going for the slot itself it got there between two reports, stopped,
		// and set off again.
		const float leader_ups = slot_moving ? TacticsLeaderSpeed(follow_mob) : 0.0f;
		bool        keep_going = false;
		glm::vec3   walk_to    = Goal;
		const bool  in_step    = leader_ups > 0.0f && !on_loot_spot && !settled;
		if (in_step) {
			const float facing = m_formation_facing * 3.14159265f / 256.0f;
			const float behind = (Goal.x - GetX()) * std::sin(facing) + (Goal.y - GetY()) * std::cos(facing);
			if (behind > 30.0f) {
				m_follow_step = 2;
			}
			else if (behind > 9.0f) {
				m_follow_step = behind > 20.0f ? std::max(m_follow_step, 1) : 1;
			}
			else if (behind < -4.0f) {
				m_follow_step = -1;
			}
			else if ((m_follow_step > 0 && behind < 2.0f) || (m_follow_step < 0 && behind > 0.0f)) {
				m_follow_step = 0;
			}
			m_follow_pace    = TrilogyMotion::SpeedForUps(leader_ups, m_follow_step);
			m_follow_pace_ms = Timer::GetCurrentTime();

			keep_going = behind > -8.0f; // far past it: wait there
			walk_to    = m_formation_ahead;
		}

		const bool arrived = in_step ? !keep_going : destination_distance <= arrive_distance;
		if ((!bot_owner->GetBotPulling() || PULLING_BOT) && !arrived) {

			if (!IsRooted()) {
				if (rest_timer.Enabled()) {
					rest_timer.Disable();
				}

				// Getting nowhere (a door, a ramp): rejoin (bot_tactics.cpp)
				if (TacticsUnstick(Goal, sqrtf(destination_distance))) {
					return true;
				}

				RunTo(walk_to.x, walk_to.y, walk_to.z);

				return true;
			}
		}
		else {
			m_follow_progress.Reset();

			if (IsMoving()) {

				StopMoving();
				return true;
			}
		}
	}
	return false;
}

bool Bot::TryIdleChecks(float fm_distance) {

	if (
		(
			(NOT_GUARDING && fm_distance <= GetFollowDistance()) ||
			(GUARDING && DistanceSquared(GetPosition(), GetGuardPoint()) <= GetFollowDistance()) ||
			IsHoldingCastPosition()) && // walked away on purpose to make a cast
			!IsMoving() &&
			AI_think_timer->Check() &&
			!spellend_timer.Enabled()
	) {

		if (NOT_PASSIVE) {

			if (!AI_IdleCastCheck() && !IsCasting() && GetClass() != Class::Bard) {
				BotMeditate(true);
			}

		} else {
			if (GetClass() != Class::Bard) {
				BotMeditate(true);
			}

		}
		return true;
	}
	return false;
}

// This is as close as I could get without modifying the aggro mechanics and making it an expensive process...
// 'class Client' doesn't make use of hate_list
bool Bot::TryAutoDefend(Client* bot_owner, float leash_distance) {

	if (RuleB(Bots, AllowOwnerOptionAutoDefend) && bot_owner->GetBotOption(Client::booAutoDefend)) {

		if (!m_auto_defend_timer.Enabled()) {

			m_auto_defend_timer.Start(zone->random.Int(250, 1250)); // random timer to simulate 'awareness' (cuts down on scanning overhead)
			return true;
		}

		if (
			m_auto_defend_timer.Check() &&
			bot_owner->GetAggroCount() &&
			NOT_HOLDING &&
			NOT_PASSIVE
		) {
			auto xhaters = bot_owner->GetXTargetAutoMgr();

			if (xhaters && !xhaters->empty()) {
				for (auto hater_iter : xhaters->get_list()) {
					if (!hater_iter.spawn_id) {
						continue;
					}

					if (bot_owner->GetBotPulling() && bot_owner->GetTarget() && hater_iter.spawn_id == bot_owner->GetTarget()->GetID()) {
						continue;
					}

					auto hater = entity_list.GetMob(hater_iter.spawn_id);

					// A mob one of ours is pulling has us on its list from the
					// tag on (Bot::TacticsIsIncoming): it is not attacking anyone,
					// it is being brought in. Leave it until it is at camp.
					// ...and with a camp, anything out of camp: the raid fights at
					// camp only. A pack member a monk had just feigned off took a
					// bot on its way home, the player went on its list with it,
					// and every bot went for it out there (Kael 2026-10-24).
					const bool pulled = hater && TacticsIsIncoming(hater);
					if (hater && (pulled || TacticsOutOfCamp(hater))) {
						static std::unordered_map<uint32, uint32> held_said; // (bot, mob) -> when, so two mobs do not alternate 11000 lines
						const uint32 key  = (static_cast<uint32>(GetID()) << 16) | hater->GetID();
						const uint32 when = Timer::GetCurrentTime();
						if (when - held_said[key] >= 10000) {
							held_said[key] = when;
							LogInfo("[BotAI] [{}] auto-defend holds: [{}] is {}", GetCleanName(), hater->GetCleanName(),
								pulled ? "being pulled" : "out of camp");
						}
						continue;
					}

					// The tank's own first hit puts its player on the mob's list
					// (Mob::AddToHateList, "if other is a bot"), and this sent every
					// bot in within a second: the lead TryTacticsAssist waits for
					// never happened (Derakor, 2026-12-21: on a bard one second
					// after the order). A mob hitting a player is still
					// everybody's at once (TacticsHoldForTank).
					if (hater && TacticsHoldForTank(hater)) {
						continue;
					}

					if (hater && hater->CastToNPC()->IsOnHatelist(bot_owner) && !hater->IsMezzed() && DistanceSquared(hater->GetPosition(), bot_owner->GetPosition()) <= leash_distance) {
						// This is roughly equivilent to npc attacking a client pet owner
						AddToHateList(hater, 1);
						SetTarget(hater);
						SetAttackingFlag();

						if (HasPet() && (GetClass() != Class::Enchanter || GetPet()->GetPetType() != petAnimation || GetAA(aaAnimationEmpathy) >= 2)) {
							GetPet()->AddToHateList(hater, 1);
							GetPet()->SetTarget(hater);
						}

						m_auto_defend_timer.Disable();

						return true;
					}
				}
			}
		}
	}
	return false;
}

bool Bot::TryMeditate() {

	if (!IsMoving() && !spellend_timer.Enabled()) {
		if (GetTarget() && AI_EngagedCastCheck()) {
			// Stand only for a cast that started. The check also answers true
			// for a decision to hold ("holds X: dies in ~Ns"), and standing
			// then, to sit again next tick, was up to ten sit/stand packets a
			// bot a second -- 54% of all reliable traffic to the v29c client
			// in Kael 2026-10-23.
			if (IsCasting()) {
				BotMeditate(false);
			}
		} else if (TacticsCannibalize()) {
			// health for mana while nothing needs us
		} else if (GetArchetype() == Archetype::Caster) {
			BotMeditate(true);
		}

		if (!(GetPlayerState() & static_cast<uint32>(PlayerState::Aggressive))) {
			SendAddPlayerState(PlayerState::Aggressive);
		}
		return true;
	}
	return false;
}

// This code actually gets processed when we are too far away from target and have not engaged yet
bool Bot::TryPursueTarget(float leash_distance, glm::vec3& Goal) {

	// With a camp, a mob that ran out of it is not chased into the next room
	// (bot_tactics.cpp); a snare or the next pull deals with it.
	if (TacticsTooFarFromCamp(GetTarget())) {
		if (IsMoving()) {
			StopMoving();
		}
		return false;
	}

	if (AI_movement_timer->Check() && (!spellend_timer.Enabled() || GetClass() == Class::Bard)) {
		if (GetTarget() && !IsRooted()) {
			LogAIDetail("Pursuing [{}] while engaged", GetTarget()->GetCleanName());
			Goal = GetTarget()->GetPosition();
			if (DistanceSquared(m_Position, Goal) <= leash_distance) {
				RunTo(Goal.x, Goal.y, Goal.z);

			} else {
				WipeHateList();
				SetTarget(nullptr);

				if (HasPet() && (GetClass() != Class::Enchanter || GetPet()->GetPetType() != petAnimation || GetAA(aaAnimationEmpathy) >= 2)) {
					GetPet()->WipeHateList();
					GetPet()->SetTarget(nullptr);
				}
			}
			return true;

		} else {
			if (IsMoving()) {
				StopMoving();
			}

			return false;
		}
	}

	if (GetTarget() && GetTarget()->IsFeared() && !spellend_timer.Enabled() && AI_think_timer->Check()) {
		if (!IsFacingMob(GetTarget())) {
			FaceTarget(GetTarget());
		}

		// This is a mob that is fleeing either because it has been feared or is low on hitpoints
		AI_PursueCastCheck();

		return true;
	}
	return false;
}

bool Bot::TrySecondaryWeaponAttacks(Mob* tar, const EQ::ItemInstance* s_item) {

	if (!GetTarget() || GetAppearance() == eaDead) { return false; }
	if (attack_dw_timer.Check() && CanThisClassDualWield()) {
		const EQ::ItemData* s_itemdata = nullptr;

		// Can only dual wield without a weapon if you're a monk
		if (s_item || (GetClass() == Class::Monk)) {

			if (s_item) {
				s_itemdata = s_item->GetItem();
			}

			// A monk with nothing in the off hand strikes with the bare fist
			if (!s_itemdata || !s_itemdata->IsType2HWeapon()) {

				// v29c 0x41d55b: rand(1, 375) <= Dual Wield + level, the same
				// as Client::CheckDualWield (attack.cpp). Bots rolled /400.
				int dw_chance = GetSkill(EQ::skills::SkillDualWield) + GetLevel();
				dw_chance += aabonuses.Ambidexterity + spellbonuses.Ambidexterity + itembonuses.Ambidexterity;
				int dw_per_inc = spellbonuses.DualWieldChance + aabonuses.DualWieldChance + itembonuses.DualWieldChance;
				if (dw_per_inc) {
					dw_chance += dw_chance * dw_per_inc / 100;
				}

				if (zone->random.Int(1, 375) <= dw_chance) {
					Attack(tar, EQ::invslot::slotSecondary);	// Single attack with offhand

					if (GetAppearance() == eaDead) { return false; }
					TryCombatProcs(s_item, tar, EQ::invslot::slotSecondary);

					// v29c 0x4b3625: no offhand double attack unless Double
					// Attack > 149 (cmp byte, 0x95; jbe skips). Client::DoAttackRounds
					// has the same gate, or any GiveDoubleAttack bonus.
					const bool offhand_can_double =
						GetSkill(EQ::skills::SkillDoubleAttack) > 149 ||
						(aabonuses.GiveDoubleAttack + spellbonuses.GiveDoubleAttack + itembonuses.GiveDoubleAttack) > 0;

					if (GetAppearance() == eaDead) { return false; }
					if (CanThisClassDoubleAttack() && offhand_can_double && CheckBotDoubleAttack() && tar->GetHP() > -10) {
						Attack(tar, EQ::invslot::slotSecondary);	// Single attack with offhand
					}
				}
			}
		}
	}
	return true;
}

bool Bot::TryPrimaryWeaponAttacks(Mob* tar, const EQ::ItemInstance* p_item) {

	if (!GetTarget() || GetAppearance() == eaDead) { return false; }
	if (attack_timer.Check()) { // Process primary weapon attacks

		Attack(tar, EQ::invslot::slotPrimary);

		if (GetAppearance() == eaDead) { return false; }
		TriggerDefensiveProcs(tar, EQ::invslot::slotPrimary, false);

		if (GetAppearance() == eaDead) { return false; }
		TryCombatProcs(p_item, tar, EQ::invslot::slotPrimary);

		if (GetAppearance() == eaDead) { return false; }
		if (CanThisClassDoubleAttack()) {

			if (CheckBotDoubleAttack()) {
				Attack(tar, EQ::invslot::slotPrimary, true);
			}

			if (GetAppearance() == eaDead) { return false; }
			if (GetSpecialAbility(SpecialAbility::TripleAttack) && CheckBotDoubleAttack(true)) {

				Attack(tar, EQ::invslot::slotPrimary, true);
			}

			if (GetAppearance() == eaDead) { return false; }
			// quad attack, does this belong here??
			if (GetSpecialAbility(SpecialAbility::QuadrupleAttack) && CheckBotDoubleAttack(true)) {
				Attack(tar, EQ::invslot::slotPrimary, true);
			}
		}

		if (GetAppearance() == eaDead) { return false; }
		// Live AA - Flurry, Rapid Strikes ect (Flurry does not require Triple Attack).
		if (int32 flurrychance = (aabonuses.FlurryChance + spellbonuses.FlurryChance + itembonuses.FlurryChance)) {

			if (zone->random.Int(0, 100) < flurrychance) {

				MessageString(Chat::NPCFlurry, YOU_FLURRY);
				Attack(tar, EQ::invslot::slotPrimary, false);

				if (GetAppearance() == eaDead) { return false; }
				Attack(tar, EQ::invslot::slotPrimary, false);
			}
		}

		if (GetAppearance() == eaDead) { return false; }
		auto ExtraAttackChanceBonus =
			(spellbonuses.ExtraAttackChance[0] + itembonuses.ExtraAttackChance[0] +
			 aabonuses.ExtraAttackChance[0]);

		if (
			ExtraAttackChanceBonus &&
			p_item &&
			p_item->GetItem()->IsType2HWeapon() &&
			zone->random.Int(0, 100) < ExtraAttackChanceBonus
		) {
			Attack(tar, EQ::invslot::slotPrimary, false);
		}
	}
	return true;
}

// We can't fight if we don't have a target, are stun/mezzed or dead..
bool Bot::TryClassAttacks(Mob* tar) {

// Stop attacking if the target is enraged
	if (!GetTarget() || GetAppearance() == eaDead) { return false; }
	if (tar->IsEnraged() && !BehindMob(tar, GetX(), GetY())) {
		return false;
	}

	// First, special attack per class (kick, backstab etc..)
	DoClassAttacks(tar);
	return true;
}

bool Bot::TryRangedAttack(Mob* tar) {

	if (IsBotArcher() && ranged_timer.Check(false)) {

		if (!GetTarget() || GetAppearance() == eaDead) { return false; }
		if (GetTarget()->GetHPRatio() <= 99.0f) {
			BotRangedAttack(tar);
		}
		return true;
	}
	return false;
}

bool Bot::TryFacingTarget(Mob* tar) {

	if (!IsSitting() && !IsFacingMob(tar)) {
		FaceTarget(tar);
		return true;
	}
	return false;
}


bool Bot::TryEvade(Mob* tar) {

	if (
		!IsRooted() &&
		HasTargetReflection() &&
		!tar->IsFeared() &&
		!tar->IsStunned() &&
		GetClass() == Class::Rogue &&
		m_evade_timer.Check(false)
	) {
		int timer_duration = (HideReuseTime - GetSkillReuseTime(EQ::skills::SkillHide)) * 1000;

		if (timer_duration < 0) {
			timer_duration = 0;
		}

		m_evade_timer.Start(timer_duration);
		if (zone->random.Int(0, 260) < (int) GetSkill(EQ::skills::SkillHide)) {
			RogueEvade(tar);
		}
		return true;
	}

	return false;
}

void Bot::CheckCombatRange(Mob* tar, float tar_distance, bool& atCombatRange, const EQ::ItemInstance*& p_item, const EQ::ItemInstance*& s_item) {

	atCombatRange= false;
	p_item= GetBotItem(EQ::invslot::slotPrimary);
	s_item= GetBotItem(EQ::invslot::slotSecondary);
	bool behind_mob = false;
	bool backstab_weapon = false;
	if (GetClass() == Class::Rogue) {

		behind_mob = BehindMob(tar, GetX(), GetY()); // Can be separated for other future use
		backstab_weapon = p_item && p_item->GetItemBackstabDamage();
	}

	// Calculate melee distances
	float melee_distance_max = 0.0f;
	float melee_distance = 0.0f;

	CalcMeleeDistances(tar, p_item, s_item, behind_mob, backstab_weapon, melee_distance_max, melee_distance);

	// Once it stands and fights, a mob that shifts a little is still in reach
	// (squared distances: ~14% further, and never past real melee range).  With
	// one limit for both, it set off and stopped again with every such step.
	if (!IsMoving() || turning) {
		melee_distance = std::max(melee_distance, std::min(melee_distance * 1.3f, melee_distance_max));
	}

	float caster_distance_max = GetBotCasterMaxRange(melee_distance_max, tar);

	// The rampage and the spells of such a mob both reach along the ground. A
	// giant's middle is 15 above ours: 27 on the slope was 22 from Derakor,
	// inside his area rampage (bot_tactics.cpp, SafeSpellStrip).
	const float caster_distance = TacticsStripReach(tar) > 0.0f ?
		DistanceSquaredNoZ(m_Position, tar->GetPosition()) : tar_distance;

	bool atArcheryRange = IsArcheryRange(tar);

	SetRangerCombatWeapon(atArcheryRange);

	bool stop_melee_level = GetLevel() >= GetStopMeleeLevel();
	if (IsBotArcher() && atArcheryRange) {
		atCombatRange = true;
	}
	else if (caster_distance_max && caster_distance <= caster_distance_max && stop_melee_level) {
		atCombatRange = true;
	}
	else if (tar_distance <= melee_distance) {
		atCombatRange = true;
	}
}

void Bot::SetRangerCombatWeapon(bool atArcheryRange) {

	if (GetRangerAutoWeaponSelect()) {
		bool changeWeapons = false;

		if (atArcheryRange && !IsBotArcher()) {
			SetBotArcherySetting(true);
			changeWeapons = true;
		}

		else if (!atArcheryRange && IsBotArcher()) {
			SetBotArcherySetting(false);
			changeWeapons = true;
		}

		if (changeWeapons) {
			ChangeBotArcherWeapons(IsBotArcher());
		}
	}
}

void Bot::CalcMeleeDistances(const Mob* tar, const EQ::ItemInstance* const& p_item, const EQ::ItemInstance* const& s_item, bool behind_mob, bool backstab_weapon, float& melee_distance_max, float& melee_distance) const {

	float size_mod = GetSize();
	float other_size_mod = tar->GetSize();

	// For races with a fixed size
	if (GetRace() == Race::LavaDragon || GetRace() == Race::Wurm || GetRace() == Race::GhostDragon) {
		// size_mod = 60.0f;
	}

	else if (size_mod < 6.0f) {
		size_mod = 8.0f;
	}

	// For races with a fixed size
	if (tar->GetRace() == Race::LavaDragon || tar->GetRace() == Race::Wurm || tar->GetRace() == Race::GhostDragon) {
		other_size_mod = 60.0f;
	}

	else if (other_size_mod < 6.0f) {
		other_size_mod = 8.0f;
	}

	if (other_size_mod > size_mod) {
		size_mod = other_size_mod;
	}

	if (size_mod > 29.0f) {
		size_mod *= size_mod;
	}

	else if (size_mod > 19.0f) {
		size_mod *= (size_mod * 2.0f);
	}

	else {
		size_mod *= (size_mod * 4.0f);
	}

	// Prevention of ridiculously sized hit boxes
	if (size_mod > 10000.0f) {
		size_mod = (size_mod / 7.0f);
	}

	melee_distance_max = size_mod;

	switch (GetClass()) {
	case Class::Warrior:
	case Class::Paladin:
	case Class::ShadowKnight:
		if (p_item && p_item->GetItem()->IsType2HWeapon()) {
			melee_distance = melee_distance_max * 0.45f;
		}
		else if ((s_item && s_item->GetItem()->IsTypeShield()) || (!p_item && !s_item)) {
			melee_distance = melee_distance_max * 0.35f;
		}
		else {
			melee_distance = melee_distance_max * 0.40f;
		}
		break;
	case Class::Necromancer:
	case Class::Wizard:
	case Class::Magician:
	case Class::Enchanter:
		if (p_item && p_item->GetItem()->IsType2HWeapon()) {
			melee_distance = melee_distance_max * 0.95f;
		}
		else {
			melee_distance = melee_distance_max * 0.75f;
		}
		break;
	case Class::Rogue:
		if (behind_mob && backstab_weapon) {
			if (p_item->GetItem()->IsType2HWeapon()) {
				melee_distance = melee_distance_max * 0.30f;
			}
			else {
				melee_distance = melee_distance_max * 0.25f;
			}
			break;
		}
			// Fall-through
	default:
		if (p_item && p_item->GetItem()->IsType2HWeapon()) {
			melee_distance = melee_distance_max * 0.70f;
		}
		else {
			melee_distance = melee_distance_max * 0.50f;
		}

		break;
	}
}

bool Bot::IsValidTarget(
	Client* bot_owner,
	Client* leash_owner,
	float lo_distance,
	float leash_distance,
	Mob* tar,
	float tar_distance
)
{
	if (!tar || !bot_owner || !leash_owner) {
		return false;
	}

	bool invalid_target_state = false;
	if (HOLDING ||
		!tar->IsNPC() ||
		(tar->IsMezzed() && !TacticsWakeMezzed(tar)) || // only mezzed adds left: the main tank wakes one
		lo_distance > leash_distance ||
		tar_distance > leash_distance ||
		(!GetAttackingFlag() && !CheckLosFN(tar) && !leash_owner->CheckLosFN(tar)) ||
		!IsAttackAllowed(tar)
	) {
		invalid_target_state = true;
	}

	if (invalid_target_state) {
		// Normally, we wouldn't want to do this without class checks..but, too many issues can arise if we let enchanter animation pets run rampant
		if (HasPet()) {
			GetPet()->RemoveFromHateList(tar);
			GetPet()->RemoveFromRampageList(tar);
			GetPet()->SetTarget(nullptr);
		}

		RemoveFromHateList(tar);
		RemoveFromRampageList(tar);
		SetTarget(nullptr);

		SetAttackFlag(false);
		SetAttackingFlag(false);

		if (PULLING_BOT) {
			SetPullingFlag(false);
			SetReturningFlag(false);
			bot_owner->SetBotPulling(false);

			if (GetPet()) {
				GetPet()->SetPetOrder(m_previous_pet_order);
			}
		}

		if (IsMoving()) {
			StopMoving();
		}

		return false;
	}

	return true;
}

Mob* Bot::GetBotTarget(Client* bot_owner)
{
	Mob* t = GetTarget();

	if (!t || PASSIVE) {
		if (GetTarget()) {
			SetTarget(nullptr);
		}

		WipeHateList();
		SetAttackFlag(false);
		SetAttackingFlag(false);

		if (PULLING_BOT) {
			// 'Flags' should only be set on the bot that is pulling
			SetPullingFlag(false);
			SetReturningFlag(false);
			bot_owner->SetBotPulling(false);

			if (GetPet()) {
				GetPet()->SetPetOrder(m_previous_pet_order);
			}
		}

		if (GetArchetype() == Archetype::Caster) {
			BotMeditate(true);
		}
	}

	return t;
}

bool Bot::ReturningFlagChecks(Client* bot_owner, float fm_distance) {// Need to make it back to group before clearing return flag

	if (fm_distance <= GetFollowDistance()) {

		// Once we're back, clear blocking flags so everyone else can join in
		SetReturningFlag(false);
		bot_owner->SetBotPulling(false);

		if (GetPet()) {
			GetPet()->SetPetOrder(m_previous_pet_order);
		}
	}

	// Need to keep puller out of combat until they reach their 'return to' destination
	if (HasTargetReflection()) {

		SetTarget(nullptr);
		WipeHateList();
		return false;
	}
	return true;
}

bool Bot::PullingFlagChecks(Client* bot_owner) {

	if (!GetTarget()) {

		WipeHateList();
		SetTarget(nullptr);
		SetPullingFlag(false);
		SetReturningFlag(false);
		bot_owner->SetBotPulling(false);

		if (GetPet()) {
			GetPet()->SetPetOrder(m_previous_pet_order);
		}

		return false;
	}
	else if (GetTarget()->GetHateList().size()) {

		m_bringing_in_id = GetTarget()->GetID();
		WipeHateList();
		SetTarget(nullptr);
		SetPullingFlag(false);
		SetReturningFlag();

		if (HasPet() &&
			(GetClass() != Class::Enchanter || GetPet()->GetPetType() != petAnimation || GetAA(aaAnimationEmpathy) >= 1)) {

			GetPet()->WipeHateList();
			GetPet()->SetTarget(nullptr);
		}

		if (GetPlayerState() & static_cast<uint32>(PlayerState::Aggressive)) {
			SendRemovePlayerState(PlayerState::Aggressive);
		}
	}

	return true;
}

void Bot::HealRotationChecks() {

	if (IsMyHealRotationSet()) {
		if (AIHealRotation(HealRotationTarget(), UseHealRotationFastHeals())) {
			m_member_of_heal_rotation->SetMemberIsCasting(this);
			m_member_of_heal_rotation->UpdateTargetHealingStats(HealRotationTarget());
			AdvanceHealRotation();
		}
		else {
			m_member_of_heal_rotation->SetMemberIsCasting(this, false);
			AdvanceHealRotation(false);
		}
	}
}

bool Bot::IsAIProcessValid(const Client* bot_owner, const Group* bot_group, const Raid* raid) {

	if (!bot_owner || (!bot_group && !raid) || !IsAIControlled()) {
		return false;
	}

	if (bot_owner->IsDead()) {
		// With a shared plan, hold camp for the owner instead of leaving with
		// it: Process keeps us, AI_Process runs OwnerHoldAI (bot_tactics.cpp).
		if (m_tactics_key) {
			BeginOwnerHold();
			return false;
		}

		SetTarget(nullptr);
		SetBotOwner(nullptr);
		return false;
	}
	return true;
}

bool Bot::CheckIfCasting(float fm_distance) {

	if (IsCasting()) {
		if (IsHealRotationMember() &&
			m_member_of_heal_rotation->CastingOverride() &&
			m_member_of_heal_rotation->CastingTarget() != nullptr &&
			m_member_of_heal_rotation->CastingReady() &&
			m_member_of_heal_rotation->CastingMember() == this &&
			!m_member_of_heal_rotation->MemberIsCasting(this))
		{
			InterruptSpell();
		}
		else if (AmICastingForHealRotation() && m_member_of_heal_rotation->CastingMember() == this) {

			AdvanceHealRotation(false);
			return true;
		}
		else if (GetClass() != Class::Bard) {

			if (IsEngaged()) {
				TacticsDuckHeal(); // a heal nobody needs any more: cancel it, keep the mana
				return true;
			}

			if (
				!IsHoldingCastPosition() && ( // walked away on purpose to make this cast
				(NOT_GUARDING && fm_distance > GetFollowDistance()) || // Cancel out-of-combat casting if movement to follow mob is required
				(GUARDING && DistanceSquared(GetPosition(), GetGuardPoint()) > GetFollowDistance())) // Cancel out-of-combat casting if movement to guard point is required
			) {
				InterruptSpell();
			}

			return true;
		}
	}
	else if (IsHealRotationMember()) {
		m_member_of_heal_rotation->SetMemberIsCasting(this, false);
	}
	return false;
}

bool Bot::CheckIfIncapacitated() {

	if (GetPauseAI() || IsStunned() || IsMezzed() || (GetAppearance() == eaDead)) {

		if (IsCasting()) {
			InterruptSpell();
		}

		if (IsMyHealRotationSet() || (AmICastingForHealRotation() && m_member_of_heal_rotation->CastingMember() == this)) {
			AdvanceHealRotation(false);
			m_member_of_heal_rotation->SetMemberIsCasting(this, false);
		}
		return true;
	}

	if (IsRooted() && IsMoving()) {
		StopMoving();
		return true;
	}

	return false;
}

void Bot::SetBerserkState() {// Berserk updates should occur if primary AI criteria are met
	if (GetClass() == Class::Warrior || GetClass() == Class::Berserker) {

		if (!berserk && GetHP() > 0 && GetHPRatio() < 30.0f) {
			entity_list.MessageCloseString(this, false, 200, 0, BERSERK_START, GetName());
			berserk = true;
		}

		if (berserk && GetHPRatio() >= 30.0f) {
			entity_list.MessageCloseString(this, false, 200, 0, BERSERK_END, GetName());
			berserk = false;
		}
	}
}

Mob* Bot::SetFollowMob(Client* leash_owner) {
	Mob* follow_mob = entity_list.GetMob(GetFollowID());
	if (!follow_mob) {

		follow_mob = leash_owner;
		SetFollowID(leash_owner->GetID());
	}
	return follow_mob;
}

Client* Bot::SetLeashOwner(Client* bot_owner, Group* bot_group, Raid* raid, uint32 r_group) const {

	Client* leash_owner = nullptr;
	if (raid && r_group < MAX_RAID_GROUPS && raid->GetGroupLeader(r_group)) {
		leash_owner =
			raid->GetGroupLeader(r_group) &&
			raid->GetGroupLeader(r_group)->IsClient() ?
				raid->GetGroupLeader(r_group)->CastToClient() : bot_owner;

	} else if (bot_group) {
		leash_owner = (bot_group->GetLeader() && bot_group->GetLeader()->IsClient() ? bot_group->GetLeader()->CastToClient() : bot_owner);

	} else {
		leash_owner = bot_owner;
	}
	return leash_owner;
}

void Bot::SetOwnerTarget(Client* bot_owner, Mob* attack_target) {
	if (GetPet() && PULLING_BOT) {
		GetPet()->SetPetOrder(m_previous_pet_order);
	}

	SetAttackFlag(false);
	SetAttackingFlag(false);
	SetPullFlag(false);
	SetPullingFlag(false);
	SetReturningFlag(false);
	bot_owner->SetBotPulling(false);

	if (NOT_HOLDING && NOT_PASSIVE) {

		if (!attack_target) {
			attack_target = bot_owner->GetTarget();
		}
		if (attack_target) {

			InterruptSpell();
			WipeHateList();
			AddToHateList(attack_target, 1);
			SetTarget(attack_target);
			SetAttackingFlag();
			if (GetPet() && (GetClass() != Class::Enchanter || GetPet()->GetPetType() != petAnimation || GetAA(aaAnimationEmpathy) >= 2)) {
				GetPet()->WipeHateList();
				GetPet()->AddToHateList(attack_target, 1);
				GetPet()->SetTarget(attack_target);
			}
		}
	}
}

void Bot::BotPullerProcess(Client* bot_owner, Raid* raid) {
	SetAttackFlag(false);
	SetAttackingFlag(false);
	SetPullFlag(false);
	SetPullingFlag(false);
	SetReturningFlag(false);
	bot_owner->SetBotPulling(false);

	if (NOT_HOLDING && NOT_PASSIVE) {
		auto pull_target = bot_owner->GetTarget();
		if (pull_target) {
			if (raid) {
				const auto msg = fmt::format("Pulling {} to the group..", pull_target->GetCleanName());
				OwnerTell(msg); // not a raid say: every player of the raid heard it
			} else {
				BotGroupSay(
					this,
					fmt::format(
						"Pulling {}.",
						pull_target->GetCleanName()
					).c_str()
				);
			}

			InterruptSpell();
			WipeHateList();
			AddToHateList(pull_target, 1);
			SetTarget(pull_target);
			SetPullingFlag();
			bot_owner->SetBotPulling();
			if (HasPet() && (GetClass() != Class::Enchanter || GetPet()->GetPetType() != petAnimation || GetAA(aaAnimationEmpathy) >= 1)) {

				GetPet()->WipeHateList();
				GetPet()->SetTarget(nullptr);
				m_previous_pet_order = GetPet()->GetPetOrder();
				GetPet()->SetPetOrder(SPO_Guard);
			}
		}
	}
}

bool Bot::ExecuteFeignDeath() {
	// Not ready yet (FeignDeathReuseTime): no try at all. The callers wait it out
	// (FDCooldown).
	if (m_fd_reuse_timer.Enabled() && m_fd_reuse_timer.GetRemainingTime() > 0) {
		return false;
	}

	// Skill check — same formula as player Handle_OP_FeignDeath
	uint16 primfeign = GetSkill(EQ::skills::SkillFeignDeath);
	uint16 secfeign  = GetSkill(EQ::skills::SkillFeignDeath);
	if (primfeign > 100) {
		primfeign = 100;
		secfeign  = (secfeign - 100) / 2;
	} else {
		secfeign = 0;
	}
	uint16 totalfeign = primfeign + secfeign;

	// Start reuse timer regardless of outcome
	int reuse_sec = FeignDeathReuseTime;
	reuse_sec -= GetSkillReuseTime(EQ::skills::SkillFeignDeath);
	if (reuse_sec < 1)
		reuse_sec = 1;
	m_fd_reuse_timer.Start(static_cast<uint32>(reuse_sec) * 1000);

	if (zone->random.Real(0, 160) > totalfeign) {
		// Failure — mobs retain aggro, no animation
		entity_list.MessageCloseString(this, false, 200, 10, STRING_FEIGNFAILED, GetCleanName());
		return false;
	}

	// Success — note the pack, wipe hate, feign. The pack is every add our
	// feigns shook off this cycle: the free monk takes whichever of it is
	// closest (FDPullerProcess), and an add that went home is still one.
	std::list<NPC*> npc_list;
	entity_list.GetNPCList(npc_list);
	for (auto* npc : npc_list) {
		if (npc->IsOnHatelist(this)) {
			// A mob immune to feign death sees through it (The Sleeper): it
			// keeps us, as it keeps a player.
			if (npc->GetSpecialAbility(SpecialAbility::FeignDeathImmunity)) {
				continue;
			}
			const uint16 npc_id = static_cast<uint16>(npc->GetID());
			if (IsFDPulling() && npc_id != m_fd_pull_target_id && !npc->IsPet() &&
				std::find(m_fd_pull_add_ids.begin(), m_fd_pull_add_ids.end(), npc_id) == m_fd_pull_add_ids.end()) {
				m_fd_pull_add_ids.push_back(npc_id);
			}
			// Forget us, not everyone: wiping the whole list made a mob that
			// was on the group drop the tank too.
			npc->RemoveFromHateList(this);
			ForgetOwnerTaggedOnly(npc);
			// Who of ours it still has: where it goes now that we are down.
			if (IsFDPulling() && !npc->IsPet()) {
				std::string left;
				for (auto* e : npc->GetHateList()) {
					Mob* m = e ? e->entity_on_hatelist : nullptr;
					if (m && m->IsOfClientBotMerc()) {
						left += fmt::format("{}[{}] ({} hate, {} dmg)", left.empty() ? "" : ", ", m->GetCleanName(), e->stored_hate_amount, e->hatelist_damage);
					}
				}
				if (!left.empty()) {
					LogInfo("[FDPull] [{}] after the feign [{}] still has {} on its list", GetCleanName(), npc->GetCleanName(), left);
				}
			}
		}
	}
	WipeHateList();
	if (IsMoving()) {
		StopMoving();
	}
	DoAnim(16);
	// Lying (115), the feign-death pose: what a player's own feign sends
	// (Client::Handle_OP_SpawnAppearance). 114 is no posture the v29c client
	// knows (its posture setter 0x4b45cb, reached from the 0x20f5 type-14
	// handler 0x4939eb, animates 100 stand, 105, 110 sit, 111 duck and 115
	// lying, and checks 102 as the old state; anything else only stores the
	// byte): it kept drawing the monk running (Kael 2026-10-25).
	SendAppearancePacket(AppearanceType::Animation, Animation::Lying, true, false);
	SetFeigned(true, this);
	return true;
}

float Bot::GetFDTagRangeSq() {
	constexpr size_t PULL_AGGRO = 5225;
	const auto* range_inst = GetBotItem(EQ::invslot::slotRange);
	if (range_inst) {
		const auto* item = range_inst->GetItem();
		if (item && item->ItemType == 7 && item->Range > 0) {
			const float r = static_cast<float>(item->Range);
			return r * r;
		}
	}
	const float sr = spells[PULL_AGGRO].range;
	return sr * sr;
}

void Bot::ExecuteFDTag(Mob* target) {
	constexpr size_t PULL_AGGRO = 5225;
	StopMoving();
	SetTarget(target);

	const auto* range_inst = GetBotItem(EQ::invslot::slotRange);
	bool used_throwing = false;
	if (range_inst) {
		const auto* item = range_inst->GetItem();
		if (item && item->ItemType == 7) {
			BotRangedAttack(target);
			used_throwing = true;
		}
	}
	if (!used_throwing) {
		CastSpell(PULL_AGGRO, static_cast<uint16>(target->GetID()));
	}
	// Guarantee mutual hate regardless of attack outcome (miss, timer, etc.)
	AddToHateList(target, 1);
	target->AddToHateList(this, 1);
}

bool Bot::IsBeingChasedByAdds(const Mob* ignore_target) const {
	std::list<NPC*> npc_list;
	entity_list.GetNPCList(npc_list);
	for (auto* npc : npc_list) {
		if (npc == ignore_target) {
			continue;
		}
		if (npc->IsPet()) {
			continue;
		}
		if (npc->IsOnHatelist(const_cast<Bot*>(this))) {
			return true;
		}
	}
	return false;
}

// Our tag put our owner on the mob's list too, at no hate (Mob::AddToHateList:
// "if other is a bot, add the bots client to the hate list"), and the adds
// that joined it got the owner the same way. Feigning drops us but not them:
// with us gone the owner was all that was left, so nothing went home -- the
// target and every add walked to the raid together, and there was nothing to
// split (Kael 2026-10-24: Kallis Stormcaller with the first Protector of Zek,
// then three Protectors at once). Drop the owner as well, unless the owner
// really fought it.
void Bot::ForgetOwnerTaggedOnly(NPC* npc)
{
	Client* owner = GetBotOwner() && GetBotOwner()->IsClient() ? GetBotOwner()->CastToClient() : nullptr;
	if (!npc || !owner || !npc->IsOnHatelist(owner)) {
		return;
	}
	if (npc->GetHateAmount(owner) > 0 || npc->GetDamageAmount(owner) > 0) {
		return;
	}
	npc->RemoveFromHateList(owner);
	LogInfo("[FDPull] [{}] [{}] forgets [{}] too (only on its list through our tag)", GetCleanName(), npc->GetCleanName(), owner->GetCleanName());
}

void Bot::FDPullReset(Client* bot_owner) {
	// Clear hate on both sides before standing up so the bot doesn't re-engage
	// mobs that were aggroed during the pull, and those mobs return home cleanly.
	std::list<NPC*> npc_list;
	entity_list.GetNPCList(npc_list);
	for (auto* npc : npc_list) {
		if (npc->IsOnHatelist(this)) {
			npc->RemoveFromHateList(this); // us only (see ExecuteFeignDeath)
			ForgetOwnerTaggedOnly(npc);
		}
	}
	WipeHateList();
	SetFeigned(false, this);
	SetPullingFlag(false);
	SetReturningFlag(false);
	if (bot_owner) {
		bot_owner->SetBotPulling(false);
	}
	if (HasPet()) {
		GetPet()->SetPetOrder(m_previous_pet_order);
	}
	m_fd_pull_state     = FDPullState::None;
	m_fd_pull_target_id = 0;
	m_fd_manual          = false;
	m_fd_pull_started_ms = 0;
	m_fd_split_cycles    = 0;
	m_fd_bring_all       = false;
	m_fd_incoming_said   = false;
	m_fd_partner_id      = 0;
	m_fd_tag_id          = 0;
	m_fd_tagged          = false;
	m_fd_bring_id        = 0;
	m_fd_escape_set      = false;
	m_fd_catch_spot_set  = false;
	m_fd_escape_runs     = 0;
	m_fd_drain_ms        = 0;
	m_fd_drain_set       = false;
	m_fd_room_said       = false;
	m_rooted_reposition_target_id = 0;
	m_fd_pull_add_ids.clear();
	m_fd_tag_timer.Disable();
	m_fd_feign_check_timer.Disable();
	// Not the feign's reuse timer: it runs on through a new pull. Disabled
	// here, every ^fdpull re-order let the monk feign again at once
	// (Aanina, 4 s apart: Kael 2026-10-25).
}

// The pull is over and the mob is the camp's fight: at camp (FDPullerProcess),
// or the player said so (^attack). We keep its aggro -- the tank takes it from
// here -- and fight like anyone else. Lying feigned we have none to keep: just
// get up.
void Bot::FDPullHandOver(Client* bot_owner, Mob* pull_target)
{
	if (!pull_target || GetFeigned()) {
		FDPullReset(bot_owner);
		return;
	}
	if (bot_owner) {
		bot_owner->SetBotPulling(false);
	}
	if (HasPet()) {
		GetPet()->SetPetOrder(m_previous_pet_order);
	}
	AddToHateList(pull_target, 1);
	SetTarget(pull_target);
	m_fd_pull_state      = FDPullState::None;
	m_fd_pull_target_id  = 0;
	m_fd_manual          = false;
	m_fd_pull_started_ms = 0;
	m_fd_split_cycles    = 0;
	m_fd_bring_all       = false;
	m_fd_incoming_said   = false;
	m_fd_partner_id      = 0;
	m_fd_tag_id          = 0;
	m_fd_tagged          = false;
	m_fd_bring_id        = 0;
	m_fd_escape_set      = false;
	m_fd_escape_runs     = 0;
	m_fd_catch_spot_set  = false;
	m_fd_drain_ms        = 0;
	m_fd_drain_set       = false;
	m_fd_room_said       = false;
	m_fd_pull_add_ids.clear();
	m_fd_tag_timer.Disable();
	m_fd_feign_check_timer.Disable();
}

// ^fdpull: tag the target and bring whatever comes; the player feigns us on
// ^fd and re-orders us with ^fdpull. A monk down on a pull of ours gets up
// for the new one.
void Bot::StartManualFDPull(Mob* target)
{
	Client* owner = GetBotOwner() && GetBotOwner()->IsClient() ? GetBotOwner()->CastToClient() : nullptr;
	if (!target) {
		return;
	}
	if (IsFDPulling()) {
		FDPullReset(owner); // stands us up (SetFeigned false) and forgets the last pull
	}
	if (HasPet() && (GetClass() != Class::Enchanter || GetPet()->GetPetType() != petAnimation || GetAA(aaAnimationEmpathy) >= 1)) {
		GetPet()->WipeHateList();
		GetPet()->SetTarget(nullptr);
		m_previous_pet_order = GetPet()->GetPetOrder();
		GetPet()->SetPetOrder(SPO_Guard);
	}
	InterruptSpell();
	if (IsSitting()) {
		Stand();
	}
	m_fd_pull_target_id = static_cast<uint16>(target->GetID());
	m_fd_partner_id     = 0;
	m_fd_manual         = true;
	m_fd_pull_state     = FDPullState::Tagging;
}

// ^fdpull lines go to the player alone: a raid say carried to everyone in
// the zone (the user, 2026-10-25: "use tells").
void Bot::FDTell(const std::string& msg)
{
	LogInfo("[FDPull] [{}] {}", GetCleanName(), msg);
	OwnerTell(msg);
}

void Bot::OwnerTell(const std::string& message)
{
	Client* owner = GetBotOwner() && GetBotOwner()->IsClient() ? GetBotOwner()->CastToClient() : nullptr;
	if (owner) {
		owner->ChannelMessageSend(GetCleanName(), owner->GetName(), ChatChannel_Tell, Language::CommonTongue, Language::MaxValue, "%s", message.c_str());
	}
}

// ^fd: feign where we are; down until ^fdpull.
bool Bot::FDManualFeign()
{
	if (!IsFDManual()) {
		return false;
	}
	if (m_fd_pull_state == FDPullState::FeignWait || m_fd_pull_state == FDPullState::FDCooldown) {
		return true; // down already, or trying
	}

	size_t          n = 0;
	std::list<NPC*> npc_list;
	entity_list.GetNPCList(npc_list);
	for (auto* npc : npc_list) {
		if (npc && !npc->IsPet() && npc->GetHP() > 0 && npc->IsOnHatelist(this)) {
			++n;
		}
	}

	auto say = [&](const std::string& msg) { FDTell(msg); };

	m_fd_tagged = false;

	// Not ready again yet: hold here, and feign the moment it is (FDCooldown).
	if (m_fd_reuse_timer.Enabled() && m_fd_reuse_timer.GetRemainingTime() > 0) {
		if (IsMoving()) {
			StopMoving();
		}
		m_fd_pull_state = FDPullState::FDCooldown;
		say(fmt::format("Feign death not ready — feigning in {:.1f} s.", m_fd_reuse_timer.GetRemainingTime() / 1000.0f));
		return true;
	}

	if (ExecuteFeignDeath()) {
		m_fd_feigned_ms = Timer::GetCurrentTime();
		m_fd_pull_state = FDPullState::FeignWait;
		say(fmt::format("Feigning ({} on me). ^fdpull the one you want.", n));
	}
	else {
		// Hold here: running on to camp while it got ready again brought the
		// Vallon Zek clerics 56 from the raid (Kael 2026-10-25).
		if (IsMoving()) {
			StopMoving();
		}
		m_fd_pull_state = FDPullState::FDCooldown;
		say("FD failed — retrying.");
	}
	return true;
}

// The split as it is played on live (the user, 2026-10-25; the step-by-step
// diff against what this did before is forensics/fdpull_split_diff.md):
//
//  1. One monk tags the target; the other waits off the pack.
//  2. The one with adds on it DRAINS them: back toward the raid, and feigns
//     just out of the raid's reach -- far from their spawn points.
//  3. There each mob stands its own 5-30 s before it walks home. One goes,
//     one stays; once one is out of every friend's range, a monk (free, or
//     standing up from its feign) tags that one, and it comes alone.
//  4. Nobody alone and all of them home again: drain them again, from the
//     closest. With friends after it, a monk drains and feigns in turn.
//  5. One that came in alone, any of them, is a success: the raid kills it,
//     and the next cycle starts on what is left -- the target again.
//
// Never a give-up: a raid pull on live could take hours. A camp too near the
// pack for any drain to leave one alone is said once ("too close to split"),
// and the monks keep at it. A single monk (a group) runs the same loop.
void Bot::FDPullerProcess(Client* bot_owner, Raid* raid) {
	auto* pull_target = entity_list.GetMob(m_fd_pull_target_id);

	// Every step goes to the raid / group and to the zone log: the chat alone
	// left the Kael session of 2026-10-24 unreadable afterwards.
	// ^fdpull: to the player alone (FDTell).
	auto say = [&](const std::string& msg) {
		if (m_fd_manual) {
			FDTell(msg);
			return;
		}
		LogInfo("[FDPull] [{}] {}", GetCleanName(), msg);
		if (raid) {
			OwnerTell(msg); // not a raid say: every player of the raid heard it
		} else {
			BotGroupSay(this, msg.c_str());
		}
	};

	if (!pull_target || !pull_target->IsNPC() || pull_target->GetHP() <= 0) {
		// The free monk says nothing of its own: the other one speaks for the pull.
		const bool quiet = m_fd_pull_state == FDPullState::Catching;
		FDPullReset(bot_owner);
		if (!quiet) {
			say("FD pull target lost — aborting.");
		}
		return;
	}

	const uint32 now = Timer::GetCurrentTime();
	if (!m_fd_pull_started_ms) {
		m_fd_pull_started_ms = now;
	}

	// The other monk on this pull, while it still is on it.
	auto partner = [&]() -> Bot* {
		Mob* m = m_fd_partner_id ? entity_list.GetMob(m_fd_partner_id) : nullptr;
		if (!m || !m->IsBot() || m->GetHP() <= 0) {
			return nullptr;
		}
		Bot* b = m->CastToBot();
		return b->IsFDPulling() && b->GetFDPullTargetID() == m_fd_pull_target_id ? b : nullptr;
	};
	Bot* mate = partner();

	// The raid is fighting something at camp: nothing new comes in until it
	// is down (the user, 2026-10-25: no peeling while the raid fights the
	// single), or two arrive at once.
	auto camp_busy = [&]() {
		const BotTacticsPlan* p = GetTacticsPlan();
		Mob*                  a = p && p->assist_target_id ? entity_list.GetMob(p->assist_target_id) : nullptr;
		return a && a->GetHP() > 0;
	};

	const float     tag_range_sq = GetFDTagRangeSq();
	const glm::vec3 camp         = PullReturnPoint(bot_owner); // camp, not wherever the owner stands

	auto hold_still = [&](Mob* face) {
		if (IsMoving()) {
			StopMoving();
		}
		if (face) {
			FaceTarget(face);
		}
	};

	// The pack: the target and every add our feigns (and the other monk's)
	// shook off this cycle.
	auto pack = [&]() {
		std::vector<uint16> ids = m_fd_pull_add_ids;
		if (mate) {
			const auto& theirs = mate->GetFDPullAddIDs();
			ids.insert(ids.end(), theirs.begin(), theirs.end());
		}
		ids.push_back(static_cast<uint16>(pull_target->GetID()));
		std::sort(ids.begin(), ids.end());
		ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
		return ids;
	};

	// Who is after us: on its list, and we are the top of it. (Not a single
	// we brought that the tank has now: we are still on its list.)
	auto on_me = [&]() {
		std::vector<NPC*> v;
		std::list<NPC*>   npc_list;
		entity_list.GetNPCList(npc_list);
		for (auto* npc : npc_list) {
			if (npc && !npc->IsPet() && npc->GetHP() > 0 && npc->IsOnHatelist(this) && npc->GetHateTop() == this) {
				v.push_back(npc);
			}
		}
		return v;
	};

	// Ours, but not the other monk on the pull: it keeps off the pack by
	// itself. Counted, it kept the tagger from feigning anywhere near it, and
	// the tagger ran on with the pack for 24 s (Kael 2026-10-25).
	auto ours_list = [&]() {
		const BotTacticsPlan* p = GetTacticsPlan();
		std::vector<Mob*>     ours;
		if (p) {
			for (uint16 id : p->members) {
				Mob* m = entity_list.GetMob(id);
				if (m && m != this && m != mate && m->GetHP() > 0) {
					ours.push_back(m);
					if (m->GetPet()) {
						ours.push_back(m->GetPet());
					}
				}
			}
		}
		else if (bot_owner) {
			ours.push_back(bot_owner);
		}
		return ours;
	};

	// The pack's way home from `me` keeps clear of ours: each mob after us
	// walks straight back to its spawn point once we feign, and takes anyone
	// of ours within its aggro range on the way. The Vallon Zek pack, 104 from
	// the player, walked home past the raid and all three came in (Kael
	// 2026-10-24).
	auto walk_home_clear = [&](const glm::vec3& me) {
		const std::vector<Mob*> ours = ours_list();
		for (auto* npc : on_me()) {
			const glm::vec3 home(npc->GetSpawnPoint());
			const float     r  = npc->GetAggroRange() + 20.0f;
			const float     vx = home.x - me.x;
			const float     vy = home.y - me.y;
			const float     l2 = vx * vx + vy * vy;
			for (Mob* o : ours) {
				const float px = o->GetX() - me.x;
				const float py = o->GetY() - me.y;
				float       u  = l2 > 0.0f ? (px * vx + py * vy) / l2 : 0.0f;
				u              = std::clamp(u, 0.0f, 1.0f);
				const float dx = px - u * vx;
				const float dy = py - u * vy;
				// No closer than its home is already: a camp set 104 from the
				// Vallon Zek clerics failed every spot, the walk always ending
				// 89 from the raid (fdpull_sim.pl).
				const float rr = std::min(r, std::sqrt(DistanceSquaredNoZ(glm::vec3(o->GetPosition()), home)) - 5.0f);
				if (dx * dx + dy * dy <= rr * rr) {
					return false;
				}
			}
		}
		return true;
	};

	// A mob that would take us by proximity (Mob::CheckWillAggro): KOS to us
	// and not too low to bother.
	auto aggressive = [&](Mob* n) {
		const FACTION_VALUE fv = GetReverseFactionCon(n);
		if (fv != FACTION_SCOWLS && fv != FACTION_THREATENINGLY && !n->AlwaysAggro()) {
			return false;
		}
		return n->AlwaysAggro() || n->GetBodyType() == BodyType::Undead || n->GetLevel() >= RuleI(Aggro, MinAggroLevel) ||
			GetLevelCon(n->GetLevel()) != ConsiderColor::Gray;
	};
	// What the free monk keeps off: every idle mob that would take it, and the
	// pack after the other monk -- idle the moment that one feigns, where it
	// stands.
	auto threat = [&](Mob* n) {
		if (!n || !n->IsNPC() || n->IsPet() || n->GetOwner() || n->GetHP() <= 0 || !aggressive(n)) {
			return false;
		}
		return !n->IsEngaged() || (mate && n->GetHateTop() == mate);
	};
	// The one that would take us standing here now: within its aggro range
	// (+ margin) on x, y and z, in its sight.
	auto taken_here = [&](float margin) -> Mob* {
		const glm::vec3 me(GetPosition());
		for (auto& close : entity_list.GetCloseMobList(this)) {
			Mob* n = close.second;
			if (!threat(n)) {
				continue;
			}
			const float r = n->GetAggroRange() + margin;
			if (std::fabs(n->GetZ() - me.z) > r || DistanceSquared(glm::vec3(n->GetPosition()), me) > r * r || !n->CheckLosFN(this)) {
				continue;
			}
			return n;
		}
		return nullptr;
	};

	// Where the free monk waits: just outside every idle mob's aggro range,
	// and the pack's (and off their spawn points, where they walk back to),
	// as near to `anchor` as that gets, on our side of it. Sixteen ways out of
	// the anchor, each cut at the first wall; on each the first spot clear of
	// them all. No line of sight here: a wall between may be gone a step on.
	auto find_spot = [&](const glm::vec3& anchor, glm::vec3& out) {
		struct Ring {
			glm::vec3 at;
			float     r;
		};
		const std::vector<uint16> ids = pack();
		std::vector<Ring>         rings;
		for (auto& close : entity_list.GetCloseMobList(this)) {
			Mob* n = close.second;
			if (!threat(n)) {
				continue;
			}
			// One after the other monk is on the move: a wider berth (it closed
			// 30 a second on a spot worked out a moment before: fdpull_sim.pl).
			const float r = n->GetAggroRange() + FD_SPOT_MARGIN;
			rings.push_back({ glm::vec3(n->GetPosition()), n->IsEngaged() ? r + 30.0f : r });
			if (n->IsEngaged() || std::find(ids.begin(), ids.end(), static_cast<uint16>(n->GetID())) != ids.end()) {
				rings.push_back({ glm::vec3(n->CastToNPC()->GetSpawnPoint()), r });
			}
		}
		auto clear = [&](const glm::vec3& p) {
			for (const auto& g : rings) {
				if (std::fabs(g.at.z - p.z) <= g.r && DistanceSquaredNoZ(g.at, p) <= g.r * g.r) {
					return false;
				}
			}
			return true;
		};

		const glm::vec3 me(GetPosition());
		float           best = -1.0f;
		for (int k = 0; k < 16; ++k) {
			const float     a = k * (6.2831853f / 16.0f);
			const glm::vec3 dir(std::sin(a), std::cos(a), 0.0f);
			const glm::vec3 from = anchor + glm::vec3(0.0f, 0.0f, 5.0f);
			float           len  = FD_SPOT_SEARCH;
			glm::vec3       hit;
			if (zone->HasMap() && zone->zonemap->LineIntersectsZone(from, from + dir * FD_SPOT_SEARCH, 0.0f, &hit)) {
				len = std::max(0.0f, std::sqrt(DistanceSquaredNoZ(from, hit)) - 3.0f);
			}
			for (float d = 0.0f; d <= len; d += 10.0f) {
				const glm::vec3 p = anchor + dir * d;
				if (!clear(p)) {
					continue;
				}
				const float score = d + 0.5f * std::sqrt(DistanceSquaredNoZ(p, me));
				if (best < 0.0f || score < best) {
					best = score;
					out  = p;
				}
				break;
			}
		}
		if (best < 0.0f) {
			return false;
		}
		out.z = GetFixedZ(out);
		return true;
	};

	// Where a feign works, and how far short of it a spot falls (0 = it does):
	//  raid: the pack, losing us here, would not take the raid -- ours out of
	//        its reach, and off its way home. The user, 2026-10-25: otherwise
	//        the pack aggroes the raid and it wipes. A hard rule.
	//  home: once it is home again we can stand -- no spawn point of theirs
	//        within its aggro range (+ FD_STAND_MARGIN) of us. Without it the
	//        tagger lay at a Protector's spot, and every stand pulled all
	//        three where they live (fdpull_sim.pl on kael.map). Waived after
	//        FD_SOFT_RUNS moves: some rooms have no such spot (the Vallon Zek
	//        temple), and a stand there is still a pull.
	struct Shortfall {
		float raid = 0.0f;
		float home = 0.0f;
	};
	auto feign_shortfall = [&](const glm::vec3& at) {
		const std::vector<NPC*> chasers = on_me();
		Shortfall               s;
		float                   reach = 0.0f;
		for (auto* npc : chasers) {
			reach = std::max(reach, npc->GetAggroRange());
			const float r = npc->GetAggroRange() + FD_STAND_MARGIN;
			s.home        = std::max(s.home, r - std::sqrt(DistanceSquaredNoZ(glm::vec3(npc->GetSpawnPoint()), at)));
			// ...and out of the call of anything the raid fights: it fights out to
			// FD_CAMP_FIGHT_RADIUS from camp, and a mob it fights calls in friends
			// within their own assist range. A patrol walked into the raid 84 from
			// camp, called, and Kallis, waiting 75 from it at Sastiz's feign spot
			// (150 from camp), came in with it (Kael 2026-10-25).
			const float call = FD_CAMP_FIGHT_RADIUS + npc->GetAssistRange() + FD_SOLO_MARGIN;
			s.raid           = std::max(s.raid, call - std::sqrt(DistanceSquaredNoZ(camp, at)));
		}
		reach = (reach > 0.0f ? reach : 70.0f) + 30.0f;
		for (Mob* o : ours_list()) {
			s.raid = std::max(s.raid, reach - std::sqrt(DistanceSquared(glm::vec3(o->GetPosition()), at)));
		}
		if (!walk_home_clear(at)) {
			s.raid = std::max(s.raid, 20.0f);
		}
		s.raid = std::max(0.0f, s.raid);
		s.home = std::max(0.0f, s.home);
		return s;
	};
	// Where to go, then: spots on rings round us (40 to 160 out, sixteen
	// ways, each cut at the first wall) -- never into another mob (running
	// on, the monk once dragged Veteran Mjrlind into Kallis's pack: Kael
	// 2026-10-25) -- the one that falls least short, and of those the
	// nearest: the fewest steps from where we stand, and not through the
	// pack ("further from camp" alone ran the tagger through the Protectors
	// to the far side of their spots). One step of 80 at a time kept the
	// tagger going round inside the Vallon Zek temple for 12 runs, and it
	// feigned 50 from the raid (fdpull_sim.pl on kael.map).
	auto pick_feign_spot = [&]() {
		const glm::vec3           me(GetPosition());
		const bool                soft = m_fd_escape_runs >= FD_SOFT_RUNS;
		bool                      found = false;
		bool                      best_idle = true;
		float                     best_short = 0.0f;
		float                     best_d     = 0.0f;
		for (int k = 0; k < 16; ++k) {
			const float     a = k * (6.2831853f / 16.0f);
			const glm::vec3 dir(std::sin(a), std::cos(a), 0.0f);
			const glm::vec3 from = me + glm::vec3(0.0f, 0.0f, 3.0f);
			float           open = 160.0f;
			glm::vec3       hit;
			if (zone->HasMap() && zone->zonemap->LineIntersectsZone(from, from + dir * open, 0.0f, &hit)) {
				open = std::max(0.0f, std::sqrt(DistanceSquaredNoZ(from, hit)) - 2.0f);
			}
			for (float d : { 40.0f, 80.0f, 120.0f, 160.0f }) {
				const float step = std::min(d, open);
				if (step < 30.0f) {
					break;
				}
				glm::vec3 to = me + dir * step;
				to.z         = GetFixedZ(to);
				if (std::fabs(to.z - me.z) >= 20.0f) {
					break;
				}
				// Idle ones -- the pack's own too, standing where it lost the other
				// monk (both monks once lay in that lot: fdpull_sim.pl).
				bool idle_there = false;
				for (auto& close : entity_list.GetCloseMobList(this)) {
					Mob* n = close.second;
					if (!n || !n->IsNPC() || n->IsPet() || n->GetHP() <= 0 || n->IsEngaged()) {
						continue;
					}
					const float r = n->GetAggroRange() + 30.0f;
					if (DistanceSquaredNoZ(glm::vec3(n->GetPosition()), to) <= r * r) {
						idle_there = true;
						break;
					}
				}
				const Shortfall s        = feign_shortfall(to);
				const float     short_by = std::round(((s.raid > 0.0f ? 1000.0f + s.raid : 0.0f) + (soft ? 0.0f : s.home)) / 5.0f) * 5.0f;
				const bool      better   = !found || (best_idle && !idle_there) ||
					(best_idle == idle_there && (short_by < best_short || (short_by == best_short && step < best_d)));
				if (better) {
					found       = true;
					best_idle   = idle_there;
					best_short  = short_by;
					best_d      = step;
					m_fd_escape = to;
				}
				if (step < d) {
					break; // the wall
				}
			}
		}
		return found;
	};

	// Not there yet: go, with them after us. False once there is nowhere
	// better to go (or we have gone far enough): feign where we are.
	auto run_further = [&]() {
		if (m_fd_escape_runs >= FD_ESCAPE_MAX_RUNS) {
			return false;
		}
		const glm::vec3 me(GetPosition());
		const bool      there = m_fd_escape_set && DistanceSquaredNoZ(m_fd_escape, me) <= 8.0f * 8.0f;
		if (!m_fd_escape_set || there || now - m_fd_escape_ms > 7000) {
			++m_fd_escape_runs;
			m_fd_escape_set = pick_feign_spot();
			m_fd_escape_ms  = now;
			const Shortfall s = feign_shortfall(me);
			LogInfo("[FDPull] [{}] no feign here ({:.0f} short of the raid's safety, {:.0f} of standing up later): moving off first ({})",
				GetCleanName(), s.raid, s.home, m_fd_escape_runs);
		}
		if (!m_fd_escape_set) {
			m_fd_escape_runs = FD_ESCAPE_MAX_RUNS; // walls every way: here it is
			return false;
		}
		RunTo(m_fd_escape.x, m_fd_escape.y, m_fd_escape.z);
		return true;
	};
	auto feign = [&](const std::string& why) {
		const size_t n = on_me().size();
		m_fd_escape_set  = false;
		m_fd_escape_runs = 0;
		m_fd_tagged      = false;
		m_fd_tag_id      = 0;
		m_fd_bring_id    = 0;
		if (ExecuteFeignDeath()) {
			++m_fd_split_cycles;
			m_fd_feigned_ms = now;
			m_fd_feign_check_timer.Start(FD_FEIGN_INITIAL_WAIT_MS);
			m_fd_pull_state = FDPullState::FeignWait;
			say(fmt::format("{} — feigning ({} on me).", why, n));
		}
		else {
			m_fd_pull_state = FDPullState::FDCooldown;
			say("FD failed — holding position, will retry.");
		}
	};

	// ---- The drain (the user, 2026-10-25) ----
	// Bring them back toward the raid and feign just out of its reach: the
	// further they are from their spawn points, the longer the walk back.
	// There each stands its own 5-30 s (NPC:LastFightingDelayMoving) before
	// it walks home: one goes, one stays, and the distance between them grows
	// until one is out of every friend's range -- and a monk stands up and
	// tags that one, alone. fdpull_sim.pl: Kallis, Aaryonar 4/4, the
	// Protectors 3/4; Eashen + 4 0/4 from a camp 200 off, 3/3 from 400.

	// How far short a spot is of leaving one that stays there alone once the
	// rest are home: each of them, its assist range (+ margin) from its spawn.
	auto split_room = [&](const glm::vec3& at) {
		float short_by = 0.0f;
		for (auto* npc : on_me()) {
			const float need = npc->GetAssistRange() + FD_SOLO_MARGIN;
			short_by         = std::max(short_by, need - std::sqrt(DistanceSquaredNoZ(glm::vec3(npc->GetSpawnPoint()), at)));
		}
		return short_by;
	};

	// Where to feign: on the way back to camp, the first spot out of the
	// raid's reach. If that is too near their spawns to leave anyone alone,
	// the spot nearest camp within 240 of us (sixteen ways, cut at the first
	// wall) that is both; failing that, the first one after all.
	auto drain_to = [&](glm::vec3& out, bool& room) {
		const glm::vec3 me(GetPosition());
		glm::vec3       away = me - camp;
		away.z               = 0.0f;
		const float l        = std::sqrt(away.x * away.x + away.y * away.y);
		bool        line_set = false;
		glm::vec3   line(0.0f);
		for (float d = 0.0f; l > 1.0f && d <= l; d += 10.0f) {
			glm::vec3 p = camp + away / l * d;
			p.z         = me.z;
			if (feign_shortfall(p).raid <= 0.0f) {
				line     = p;
				line_set = true;
				break;
			}
		}
		if (!line_set) {
			room = false;
			return false;
		}
		room = split_room(line) <= 0.0f;
		out  = line;
		if (room) {
			out.z = GetFixedZ(out);
			return true;
		}

		float best = -1.0f;
		for (int k = 0; k < 16; ++k) {
			const float     a = k * (6.2831853f / 16.0f);
			const glm::vec3 dir(std::sin(a), std::cos(a), 0.0f);
			const glm::vec3 from = me + glm::vec3(0.0f, 0.0f, 3.0f);
			float           open = 240.0f;
			glm::vec3       hit;
			if (zone->HasMap() && zone->zonemap->LineIntersectsZone(from, from + dir * open, 0.0f, &hit)) {
				open = std::max(0.0f, std::sqrt(DistanceSquaredNoZ(from, hit)) - 2.0f);
			}
			for (float d = 40.0f; d <= open; d += 40.0f) {
				glm::vec3 p = me + dir * d;
				p.z         = GetFixedZ(p);
				if (std::fabs(p.z - me.z) >= 20.0f) {
					break;
				}
				if (feign_shortfall(p).raid > 0.0f || split_room(p) > 0.0f) {
					continue;
				}
				const float score = std::sqrt(DistanceSquaredNoZ(p, camp)) + 0.5f * d;
				if (best < 0.0f || score < best) {
					best = score;
					out  = p;
				}
			}
		}
		room = best >= 0.0f;
		if (!room) {
			out   = line;
		}
		out.z = GetFixedZ(out);
		return true;
	};

	// Adds on us: drain them, then feign. Each step: to the drain spot; out of
	// the raid's reach if we are not; let them come up to us; feign. Never at
	// any price, though: Fany ran 13 s with three Protectors on it, round
	// Kael's buildings for a spot it never reached, and died there (Kael
	// 2026-10-25). Out of the raid's reach we feign after FD_DRAIN_MAX_MS or
	// below FD_DRAIN_HURT_PCT; anywhere below FD_DRAIN_DYING_PCT.
	auto drain_feign = [&](const std::string& why, const std::vector<NPC*>& chasers) {
		const glm::vec3 me(GetPosition());
		if (!m_fd_drain_set && !m_fd_drain_ms) {
			m_fd_drain_ms = now;
			bool room = true;
			m_fd_drain_set = drain_to(m_fd_drain, room);
			if (m_fd_drain_set) {
				LogInfo("[FDPull] [{}] draining them to [{:.0f}, {:.0f}], {:.0f} from camp{}", GetCleanName(), m_fd_drain.x, m_fd_drain.y,
					std::sqrt(DistanceSquaredNoZ(m_fd_drain, camp)), room ? "" : " (no room to split them there)");
			}
			// The camp is too near them for a drain to leave one alone, out of
			// everything the raid may fight: say so, once a pull, and keep at it
			// (the user, 2026-10-25: option a).
			float reach     = 0.0f;
			float assist    = 0.0f;
			float near_home = 1e9f;
			for (auto* npc : chasers) {
				reach     = std::max(reach, npc->GetAggroRange());
				assist    = std::max(assist, npc->GetAssistRange());
				near_home = std::min(near_home, std::sqrt(DistanceSquaredNoZ(glm::vec3(npc->GetSpawnPoint()), camp)));
			}
			const float safe = std::max(FD_CAMP_FIGHT_RADIUS + assist + FD_SOLO_MARGIN, reach + 30.0f + 15.0f);
			const float need = safe + assist + FD_SOLO_MARGIN; // out of the raid's call, then out of their own range
			if (!m_fd_room_said && (!room || near_home < need)) {
				m_fd_room_said = true;
				const int more = static_cast<int>(std::ceil(std::max(50.0f, need - near_home) / 10.0f)) * 10;
				say(fmt::format("Too close to split {} from here — about {} further back gives room. Still trying.",
					pull_target->GetCleanName(), more));
			}
		}

		const bool safe_here = feign_shortfall(me).raid <= 0.0f;
		const bool dying     = GetHPRatio() < FD_DRAIN_DYING_PCT;
		const bool enough    = safe_here && (GetHPRatio() < FD_DRAIN_HURT_PCT || now - m_fd_drain_ms > FD_DRAIN_MAX_MS);
		if (dying || enough) {
			if (dying && !safe_here) {
				LogInfo("[FDPull] [{}] at {:.0f}% health: feigning short of a safe spot", GetCleanName(), GetHPRatio());
			}
			m_fd_drain_set = false;
			m_fd_drain_ms  = 0;
			feign(why);
			return;
		}

		if (m_fd_drain_set && DistanceSquaredNoZ(m_fd_drain, me) > 8.0f * 8.0f) {
			RunTo(m_fd_drain.x, m_fd_drain.y, m_fd_drain.z);
			return;
		}
		// The raid's safety only: a bot is never body-aggroed (only a client
		// scans, Client::Process), so it can stand up anywhere afterwards.
		if (!safe_here && run_further()) {
			return;
		}
		bool arrived = true;
		for (NPC* c : chasers) {
			if (DistanceSquared(glm::vec3(c->GetPosition()), me) > 25.0f * 25.0f) {
				arrived = false;
				break;
			}
		}
		if (!arrived && now - m_fd_tagged_ms < FD_PACK_ARRIVE_MS) {
			hold_still(nullptr);
			return;
		}
		m_fd_drain_set = false;
		m_fd_drain_ms  = 0;
		feign(why);
	};

	// Alone: not on anyone, and no idle friend within its own assist range
	// (+ margin) of it -- NPC::AIYellForHelp's own tests, the line of sight
	// left out (a wall may be gone a step on).
	auto is_solo = [&](Mob* n) {
		if (!n || !n->IsNPC() || n->GetHP() <= 0 || n->IsEngaged()) {
			return false;
		}
		for (auto& close : entity_list.GetCloseMobList(n)) {
			Mob* f = close.second;
			if (!f || f == n || !f->IsNPC() || f->GetHP() <= 0 || f->IsEngaged() || !f->GetPrimaryFaction()) {
				continue;
			}
			if (f->IsPet() && (!f->GetOwner() || f->GetOwner()->IsClient() || f->GetOwner()->IsBot())) {
				continue;
			}
			if (f->GetPrimaryFaction() != n->GetPrimaryFaction() && n->GetReverseFactionCon(f) > FACTION_AMIABLY) {
				continue;
			}
			const float r = f->GetAssistRange() + FD_SOLO_MARGIN;
			if (DistanceSquared(glm::vec3(f->GetPosition()), glm::vec3(n->GetPosition())) <= r * r) {
				return false;
			}
		}
		return true;
	};
	// Of the two of us, the one nearer it goes (the other monk, if it is free
	// or down too).
	auto best_for = [&](Mob* n) {
		if (!mate || (mate->GetFDPullState() != FDPullState::Catching && mate->GetFDPullState() != FDPullState::FeignWait)) {
			return true;
		}
		const float mine   = DistanceSquared(glm::vec3(GetPosition()), glm::vec3(n->GetPosition()));
		const float theirs = DistanceSquared(glm::vec3(mate->GetPosition()), glm::vec3(n->GetPosition()));
		return mine < theirs || (mine == theirs && GetID() < mate->GetID());
	};
	// One of the pack standing alone, ours to take: the nearest. One single at
	// a time -- none while the raid fights one, or the other monk is tagging
	// or bringing one (two Protectors came in together, fdpull_sim.pl).
	auto take_solo = [&]() -> Mob* {
		if (camp_busy() || (mate && (mate->GetFDPullState() == FDPullState::Bringing || mate->GetFDPullState() == FDPullState::Tagging))) {
			return nullptr;
		}
		std::vector<Mob*> cands;
		for (uint16 id : pack()) {
			Mob* m = entity_list.GetMob(id);
			if (m && is_solo(m)) {
				cands.push_back(m);
			}
		}
		std::sort(cands.begin(), cands.end(), [&](Mob* a, Mob* b) {
			return DistanceSquared(glm::vec3(a->GetPosition()), glm::vec3(GetPosition())) < DistanceSquared(glm::vec3(b->GetPosition()), glm::vec3(GetPosition()));
		});
		for (Mob* m : cands) {
			if (best_for(m)) {
				return m;
			}
		}
		return nullptr;
	};
	// All of them home, none standing about: time to drain them again.
	auto settled = [&]() {
		for (uint16 id : pack()) {
			Mob* m = entity_list.GetMob(id);
			if (m && m->IsNPC() && m->GetHP() > 0 &&
				(m->IsEngaged() || DistanceSquaredNoZ(glm::vec3(m->GetPosition()), glm::vec3(m->CastToNPC()->GetSpawnPoint())) > 10.0f * 10.0f)) {
				return false;
			}
		}
		return true;
	};

	// One came alone: ours to bring in.
	auto bring = [&](Mob* m) {
		m_fd_bring_id      = static_cast<uint16>(m->GetID());
		m_fd_tagged        = false;
		m_fd_tag_id        = 0;
		m_fd_escape_set    = false;
		m_fd_escape_runs   = 0;
		m_fd_incoming_said = false;
		m_fd_pull_state    = FDPullState::Bringing;
		say(fmt::format("{} came alone — bringing it in.", m->GetCleanName()));
	};

	// Free: the other monk has them, or nobody does yet.
	auto free_up = [&]() {
		m_fd_tagged         = false;
		m_fd_drain_set      = false;
		m_fd_drain_ms       = 0;
		m_fd_tag_id         = 0;
		m_fd_bring_id       = 0;
		m_fd_escape_set     = false;
		m_fd_escape_runs    = 0;
		m_fd_catch_spot_set = false;
		m_fd_pull_state     = FDPullState::Catching;
	};

	// One we brought came in alone and the raid has it: a success, a friend
	// fewer. The next cycle starts on what is left, from the target.
	auto new_cycle = [&](Mob* m, const char* why) {
		LogInfo("[FDPull] [{}] [{}] came in alone ({}), {} s into the pull: next cycle on [{}]",
			GetCleanName(), m ? m->GetCleanName() : "?", why, (now - m_fd_pull_started_ms) / 1000, pull_target->GetCleanName());
		FDPullNewCycle();
		if (mate) {
			mate->FDPullNewCycle();
		}
		m_fd_incoming_said = false;
		free_up();
	};

	// Already on someone else of ours at camp: it is in the fight, the pull is
	// done. Without this the monk feigned at a mob the raid had been beating
	// for a second, and lay there through the fight. Only at camp, though: out
	// on the way, a mob that aggroed on someone else is still ours to bring in
	// (Kael 2026-10-24, second session). On the other monk: that is the split
	// under way, not the raid's fight.
	auto in_the_fight = [&]() {
		if (m_fd_pull_state == FDPullState::FeignWait ||
			DistanceSquared(glm::vec3(pull_target->GetPosition()), camp) > FD_ALONE_RADIUS_SQ) {
			return false;
		}
		Mob* top = pull_target->GetHateTop();
		if (top && top != this && !(top->IsBot() && top->CastToBot()->IsFDPulling())) {
			return true;
		}
		// ...or the main tank on it already, whoever still has the most hate.
		// Our tag kept the top of the guardian wurm's list for 33 s while the
		// tank fought it 64 out (camp radius 50): the raid held all that time
		// and only the tank fought (Temple of Veeshan 2026-12-22).
		const BotTacticsPlan* p    = GetTacticsPlan();
		Mob*                  tank = p && p->main_tank_id ? entity_list.GetMob(p->main_tank_id) : nullptr;
		return tank && tank != this && tank->GetHP() > 0 && tank->GetTarget() == pull_target &&
			pull_target->CastToNPC()->IsOnHatelist(tank);
	};

	// At camp: the pull is over, the mob is the camp's fight. We keep its
	// aggro -- the tank takes it from here -- and fight like anyone else.
	//
	// This used to hand off to the plain pull 80 out, which drops the mob as
	// its target as soon as it chases (PullingFlagChecks): the plan lost sight
	// of it as incoming, saw it on a bot and called it arrived where it stood,
	// and the whole raid and every pet ran out of camp to it (Kael 2026-10-24,
	// Adjutant Darggon killed ~110 out, 4 s after "Incoming").
	auto at_camp = [&]() {
		LogInfo("[FDPull] [{}] [{}] is at camp: {} s, {} feigns", GetCleanName(), pull_target->GetCleanName(),
			(now - m_fd_pull_started_ms) / 1000, m_fd_split_cycles);
		FDPullHandOver(bot_owner, pull_target);
	};

	// ^fdpull: the player splits (the user, 2026-10-25, after the drain loop
	// went wrong in Kael). We tag it, bring whatever comes, feign on ^fd and
	// lie there until ^fdpull sends us at the next one. Nothing on our own.
	if (m_fd_manual) {
		switch (m_fd_pull_state) {
		case FDPullState::Tagging: {
			if (in_the_fight()) {
				FDPullReset(bot_owner);
				say(fmt::format("{} is in the fight already.", pull_target->GetCleanName()));
				return;
			}
			if (!m_fd_tagged && on_me().empty()) {
				if (pull_target->IsEngaged()) {
					FDPullReset(bot_owner);
					say(fmt::format("{} is engaged already.", pull_target->GetCleanName()));
					return;
				}
				if (DistanceSquared(GetPosition(), pull_target->GetPosition()) > tag_range_sq || !CheckLosFN(pull_target)) {
					RunTo(pull_target->GetX(), pull_target->GetY(), pull_target->GetZ());
					return;
				}
				InterruptSpell();
				ExecuteFDTag(pull_target);
			}
			// Tagged (or something took us on the way): back to camp with it all.
			m_fd_tagged        = false;
			m_fd_bring_all     = true;
			m_fd_bring_id      = static_cast<uint16>(pull_target->GetID());
			m_fd_incoming_said = false;
			m_fd_pull_state    = FDPullState::Bringing;
			say(fmt::format("Got {} — bringing what comes (^fd to feign).", pull_target->GetCleanName()));
			return;
		}
		case FDPullState::Bringing: {
			if (in_the_fight()) {
				FDPullReset(bot_owner);
				say(fmt::format("{} is in the fight already.", pull_target->GetCleanName()));
				return;
			}
			if (DistanceSquared(glm::vec3(pull_target->GetPosition()), camp) <= FD_ARRIVED_RADIUS_SQ) {
				at_camp();
				return;
			}
			const size_t n = on_me().size();
			// The one thing we do on our own: below FD_DRAIN_DYING_PCT, feign
			// (the user, 2026-10-25). Three monks died bringing packs in Kael;
			// a dead puller costs a res, a feign near death costs nothing.
			if (n && GetHPRatio() < FD_DRAIN_DYING_PCT) {
				say(fmt::format("{:.0f}% health — feigning.", GetHPRatio()));
				FDManualFeign();
				return;
			}
			if (!n && !pull_target->CastToNPC()->IsOnHatelist(this)) {
				FDPullReset(bot_owner);
				say(fmt::format("{} lost me.", pull_target->GetCleanName()));
				return;
			}
			const float home_dist_sq = DistanceSquared(glm::vec3(GetPosition()), camp);
			if (!m_fd_incoming_said && home_dist_sq <= FD_ALONE_RADIUS_SQ) {
				m_fd_incoming_said = true;
				say(n > 1 ? fmt::format("Incoming: {} and {} more!", pull_target->GetCleanName(), n - 1) :
					fmt::format("Incoming: {}, alone!", pull_target->GetCleanName()));
			}
			if (home_dist_sq > 5.0f * 5.0f) {
				RunTo(camp.x, camp.y, camp.z);
			}
			else {
				hold_still(pull_target);
			}
			return;
		}
		case FDPullState::FDCooldown: {
			// ^fd failed: again as soon as it is ready.
			hold_still(nullptr);
			if (m_fd_reuse_timer.Enabled() && m_fd_reuse_timer.GetRemainingTime() > 0) {
				return;
			}
			m_fd_reuse_timer.Disable();
			if (ExecuteFeignDeath()) {
				m_fd_feigned_ms = now;
				m_fd_pull_state = FDPullState::FeignWait;
				say("Feigning.");
			}
			else {
				say("FD failed again — retrying.");
			}
			return;
		}
		default:
			return; // FeignWait: down until ^fdpull
		}
	}

	switch (m_fd_pull_state) {

	case FDPullState::Tagging: {
		Mob* tm = m_fd_tag_id ? entity_list.GetMob(m_fd_tag_id) : pull_target;

		if (!m_fd_tagged) {
			if (!tm || !tm->IsNPC() || tm->GetHP() <= 0) {
				free_up(); // gone: pick again
				return;
			}
			if (in_the_fight()) {
				FDPullReset(bot_owner);
				say(fmt::format("{} is in the fight already.", pull_target->GetCleanName()));
				return;
			}
			// Taken on the way in -- its aggro range is longer than our throw,
			// or another of them saw us: that is our pull. Stop, and see who.
			if (!on_me().empty()) {
				hold_still(tm);
				m_fd_tagged = true;
				m_fd_tagged_ms = now;
				m_fd_tag_timer.Start(FD_TAG_WAIT_MS);
				m_fd_incoming_said = false;
				LogInfo("[FDPull] [{}] taken on the way in to [{}]", GetCleanName(), tm->GetCleanName());
				return;
			}
			// Someone else has it, or the raid is on a single: not now.
			if (tm->IsEngaged() || camp_busy()) {
				free_up();
				return;
			}
			if (DistanceSquared(GetPosition(), tm->GetPosition()) > tag_range_sq || !CheckLosFN(tm)) {
				RunTo(tm->GetX(), tm->GetY(), tm->GetZ());
				return;
			}
			InterruptSpell();
			ExecuteFDTag(tm);
			m_fd_tagged = true;
			m_fd_tagged_ms = now;
			m_fd_tag_timer.Start(FD_TAG_WAIT_MS);
			m_fd_incoming_said = false;
			m_fd_escape_set    = false;
			m_fd_escape_runs   = 0;
			say(tm == pull_target ?
				fmt::format("Tagging {} — watching for adds.", tm->GetCleanName()) :
				fmt::format("Tagging {}, the closest of them.", tm->GetCleanName()));
			return;
		}

		// Tagged: who comes with it is on our list as soon as it answers the
		// call (NPC::AIYellForHelp).
		const std::vector<NPC*> chasers = on_me();
		for (NPC* c : chasers) {
			if (!m_fd_bring_all && c->GetSpecialAbility(SpecialAbility::FeignDeathImmunity)) {
				// It sees through feign death: there is no splitting it.
				m_fd_bring_all = true;
				say(fmt::format("{} sees through feign death: I can't split it. Bringing what comes.", c->GetCleanName()));
			}
		}

		// Adds: drain them back toward the raid and feign there (drain_feign).
		if (chasers.size() > 1 && !m_fd_bring_all) {
			drain_feign(fmt::format("{} brought {} with it", tm ? tm->GetCleanName() : "It", chasers.size() - 1), chasers);
			return;
		}

		// One so far: a moment more for anyone else to answer.
		if (m_fd_tag_timer.Enabled() && m_fd_tag_timer.GetRemainingTime() > 0) {
			hold_still(tm);
			return;
		}
		if (chasers.empty()) {
			LogInfo("[FDPull] [{}] nothing came after the tag", GetCleanName());
			free_up();
			return;
		}
		{
			Mob* b = chasers.front();
			for (NPC* c : chasers) {
				if (c == pull_target) {
					b = c;
				}
			}
			bring(b);
			return;
		}
		break;
	}

	case FDPullState::FeignWait: {
		if (!m_fd_feign_check_timer.Check()) {
			return;
		}
		m_fd_feign_check_timer.Start(FD_FEIGN_CHECK_MS);

		// One of them stands alone now: up, and tag it.
		if (Mob* s = take_solo()) {
			SetFeigned(false, this);
			free_up();
			m_fd_tag_id     = s == pull_target ? 0 : static_cast<uint16>(s->GetID());
			m_fd_pull_state = FDPullState::Tagging;
			say(fmt::format("{} stands alone — up, tagging it.", s->GetCleanName()));
			return;
		}

		// Down until the free monk has pulled: then we try to get up.
		if (mate) {
			const auto ms = mate->GetFDPullState();
			if (ms == FDPullState::Catching || (ms == FDPullState::Tagging && !mate->HasFDTagged())) {
				return;
			}
		}
		// Up only with nothing idle that would take us here: else we wait.
		if (Mob* n = taken_here(FD_STAND_MARGIN)) {
			if (now - m_fd_said_ms >= 3000) {
				m_fd_said_ms = now;
				LogInfo("[FDPull] [{}] still down: [{}] is {:.0f} away", GetCleanName(), n->GetCleanName(),
					std::sqrt(DistanceSquared(glm::vec3(n->GetPosition()), glm::vec3(GetPosition()))));
			}
			// It is home beside us and will not go, and nobody else is free to
			// pull: up anyway, and whatever takes us is the next pull. (Lying
			// on, both monks waited out the run, fdpull_sim.pl on kael.map.)
			// With the other monk down too, the one with the lower id.
			// Settled: it and all the pack home, none still standing where it
			// lost one of us (standing up beside that lot took them all again).
			auto at_home = [](Mob* m) {
				return !m->IsEngaged() &&
					DistanceSquaredNoZ(glm::vec3(m->GetPosition()), glm::vec3(m->CastToNPC()->GetSpawnPoint())) <= 10.0f * 10.0f;
			};
			bool all_home = at_home(n);
			for (uint16 id : pack()) {
				Mob* m = entity_list.GetMob(id);
				all_home = all_home && (!m || !m->IsNPC() || m->GetHP() <= 0 || at_home(m));
			}
			const bool nobody_free = !mate || (mate->GetFDPullState() == FDPullState::FeignWait && GetID() < mate->GetID());
			if (!all_home || !nobody_free || now - m_fd_feigned_ms < FD_STAND_ANYWAY_MS) {
				return;
			}
			SetFeigned(false, this);
			free_up();
			m_fd_tag_id     = n == pull_target ? 0 : static_cast<uint16>(n->GetID());
			m_fd_tagged     = true;
			m_fd_tagged_ms  = now;
			m_fd_tag_timer.Start(FD_TAG_WAIT_MS);
			m_fd_pull_state = FDPullState::Tagging;
			say(fmt::format("{} won't move off me: standing up — whatever comes is the next pull.", n->GetCleanName()));
			return;
		}
		SetFeigned(false, this); // stands us up (Bot::SetFeigned)
		free_up();
		LogInfo("[FDPull] [{}] up{}", GetCleanName(), mate ? fmt::format(": [{}] has pulled, I'm free", mate->GetCleanName()) : std::string());
		break;
	}

	case FDPullState::Bringing: {
		Mob* b = m_fd_bring_id ? entity_list.GetMob(m_fd_bring_id) : nullptr;
		if (!b || b->GetHP() <= 0) {
			new_cycle(b, "it is down");
			return;
		}
		if (b == pull_target && in_the_fight()) {
			FDPullReset(bot_owner);
			say(fmt::format("{} is in the fight already.", pull_target->GetCleanName()));
			return;
		}

		// Done only once the mob itself is at camp, not the monk: until then
		// the plan holds everyone at camp (BotTactics::Rebuild, incoming).
		if (DistanceSquared(glm::vec3(b->GetPosition()), camp) <= FD_ARRIVED_RADIUS_SQ) {
			if (b == pull_target) {
				at_camp();
				return;
			}
			// One of its friends: once the raid has it off us, the next cycle.
			if (b->GetHateTop() != this) {
				new_cycle(b, "the raid has it");
				return;
			}
			hold_still(b);
			return;
		}

		// More after us (the one we bring called them, or something saw us
		// on the way): feign, and the free monk goes again.
		if (!m_fd_bring_all && IsBeingChasedByAdds(b)) {
			drain_feign(fmt::format("{} brought friends", b->GetCleanName()), on_me());
			return;
		}
		if (!b->CastToNPC()->IsOnHatelist(this)) {
			LogInfo("[FDPull] [{}] [{}] is not after me any more", GetCleanName(), b->GetCleanName());
			free_up();
			return;
		}

		const float home_dist_sq = DistanceSquared(glm::vec3(GetPosition()), camp);
		if (!m_fd_incoming_said && home_dist_sq <= FD_ALONE_RADIUS_SQ) {
			m_fd_incoming_said = true;
			say(fmt::format("Incoming: {}, alone!", b->GetCleanName()));
		}

		// At the camp spot: wait there for it, facing it.
		if (home_dist_sq > 5.0f * 5.0f) {
			RunTo(camp.x, camp.y, camp.z);
		}
		else {
			hold_still(b);
		}
		break;
	}

	case FDPullState::Catching: {
		// The target is the raid's fight (the other monk brought it in, or the
		// player went for it -- ^attack, then ^pull on Adjutant Jharll left
		// both monks waiting 15 s while the raid killed it, Kael 2026-10-25):
		// done.
		if (pull_target->IsEngaged()) {
			Mob*                  top  = pull_target->GetHateTop();
			const BotTacticsPlan* plan = GetTacticsPlan();
			const bool on_puller = top && top->IsBot() && top->CastToBot()->IsFDPulling();
			const bool on_ours   = top && (top == bot_owner || (plan && plan->IsMember(top->GetID())));
			if (!on_puller && (!mate || on_ours)) {
				LogInfo("[FDPull] [{}] stands down: {} is in the fight", GetCleanName(), pull_target->GetCleanName());
				FDPullReset(bot_owner);
				return;
			}
		}
		if (in_the_fight()) {
			FDPullReset(bot_owner);
			return;
		}
		if (!mate && m_fd_partner_id) {
			// It died or was called off: on our own from here.
			m_fd_partner_id = 0;
			say(fmt::format("Taking over {}.", pull_target->GetCleanName()));
		}

		// One of them took us, waiting: that is a pull too -- see who comes.
		if (const auto taken = on_me(); !taken.empty()) {
			free_up();
			m_fd_tag_id     = taken.front() == pull_target ? 0 : static_cast<uint16>(taken.front()->GetID());
			m_fd_tagged     = true;
			m_fd_tagged_ms  = now;
			m_fd_tag_timer.Start(FD_TAG_WAIT_MS);
			m_fd_pull_state = FDPullState::Tagging;
			LogInfo("[FDPull] [{}] taken while waiting, by [{}]", GetCleanName(), taken.front()->GetCleanName());
			return;
		}

		const auto ms = mate ? mate->GetFDPullState() : FDPullState::None;

		// One of them stands alone: ours to tag (take_solo says when).
		if (Mob* s = take_solo()) {
			free_up();
			m_fd_tag_id     = s == pull_target ? 0 : static_cast<uint16>(s->GetID());
			m_fd_pull_state = FDPullState::Tagging;
			say(fmt::format("{} stands alone — tagging it.", s->GetCleanName()));
			return;
		}

		// Else a new drain, once they are all home: when the other monk is
		// down -- or there is none, or both of us are free and we are the
		// nearer to the target.
		const char* wait_why = nullptr;
		bool        go       = false;
		if (camp_busy()) {
			wait_why = "the raid is on a single";
		}
		else if (ms == FDPullState::Bringing) {
			wait_why = "a single is coming in";
		}
		else if (!mate || ms == FDPullState::FeignWait) {
			go = true;
		}
		else if (ms == FDPullState::Catching) {
			const float mine   = DistanceSquared(GetPosition(), pull_target->GetPosition());
			const float theirs = DistanceSquared(mate->GetPosition(), pull_target->GetPosition());
			go = mine < theirs || (mine == theirs && GetID() < mate->GetID());
			if (!go) {
				wait_why = "the other monk goes";
			}
		}
		else {
			wait_why = "the other monk has them";
		}

		// Not while any of them still stands about or walks home: one of them
		// may yet stand alone (take_solo, above).
		if (go && !settled()) {
			go       = false;
			wait_why = "waiting for one to stand alone";
		}

		// The drain starts on the closest of them, any of them, that nobody has.
		if (go) {
			Mob*  pick   = nullptr;
			float pick_d = 0.0f;
			for (uint16 id : pack()) {
				Mob* m = entity_list.GetMob(id);
				if (!m || !m->IsNPC() || m->GetHP() <= 0 || m->IsEngaged()) {
					continue;
				}
				const float d = DistanceSquared(glm::vec3(m->GetPosition()), glm::vec3(GetPosition()));
				if (!pick || d < pick_d) {
					pick   = m;
					pick_d = d;
				}
			}
			if (pick) {
				free_up();
				m_fd_tag_id     = pick == pull_target ? 0 : static_cast<uint16>(pick->GetID());
				m_fd_pull_state = FDPullState::Tagging;
				LogInfo("[FDPull] [{}] free: going for [{}], the closest of the pack ({:.0f} away)",
					GetCleanName(), pick->GetCleanName(), std::sqrt(pick_d));
				return;
			}
			wait_why = "none of them is free";
		}

		// Wait off the pack, near the other monk -- or, with nobody out there,
		// near the target -- outside every idle mob's aggro.
		const bool      mate_out = mate && (ms == FDPullState::Tagging || ms == FDPullState::FeignWait || ms == FDPullState::FDCooldown);
		const glm::vec3 anchor   = mate_out ? glm::vec3(mate->GetPosition()) : glm::vec3(pull_target->GetPosition());
		const bool safe_here = !taken_here(FD_SPOT_MARGIN - 5.0f);
		if (!m_fd_catch_spot_set || !safe_here || now - m_fd_catch_spot_ms >= 500) {
			m_fd_catch_spot_set = find_spot(anchor, m_fd_catch_spot);
			m_fd_catch_spot_ms  = now;
		}

		const glm::vec3 me(GetPosition());
		if (now - m_fd_said_ms >= 3000) {
			m_fd_said_ms = now;
			LogInfo("[FDPull] [{}] free, waiting ({}): [{}] is [{}], {:.0f} from {}, spot {}",
				GetCleanName(), wait_why ? wait_why : "-", mate ? mate->GetCleanName() : "nobody", static_cast<int>(ms),
				std::sqrt(DistanceSquaredNoZ(me, anchor)), mate_out ? "it" : "the target",
				m_fd_catch_spot_set ? fmt::format("{:.0f} away", std::sqrt(DistanceSquaredNoZ(me, m_fd_catch_spot))) : std::string("none"));
		}

		if (!m_fd_catch_spot_set) {
			// Nowhere near it clear of them all: back toward camp.
			if (DistanceSquared(camp, me) > 10.0f * 10.0f) {
				RunTo(camp.x, camp.y, camp.z);
			}
			else {
				hold_still(pull_target);
			}
			return;
		}
		// Off them all already, and about as near: stay put, no shuffling.
		if (safe_here && std::sqrt(DistanceSquaredNoZ(me, anchor)) <= std::sqrt(DistanceSquaredNoZ(m_fd_catch_spot, anchor)) + 20.0f) {
			hold_still(pull_target);
		}
		else if (DistanceSquaredNoZ(m_fd_catch_spot, me) > 5.0f * 5.0f) {
			RunTo(m_fd_catch_spot.x, m_fd_catch_spot.y, m_fd_catch_spot.z);
		}
		else {
			hold_still(pull_target);
		}
		break;
	}

	case FDPullState::FDCooldown: {
		// FD failed — stay put (running back would drag mobs), retry when reuse timer expires
		if (m_fd_reuse_timer.Enabled() && m_fd_reuse_timer.GetRemainingTime() > 0) {
			return;
		}
		m_fd_reuse_timer.Disable();
		if (ExecuteFeignDeath()) {
			++m_fd_split_cycles;
			m_fd_feigned_ms = now;
			m_fd_feign_check_timer.Start(FD_FEIGN_INITIAL_WAIT_MS);
			m_fd_pull_state = FDPullState::FeignWait;
			say("FD retry succeeded — feigning.");
		} else {
			// Still failed — ExecuteFeignDeath restarted the reuse timer; stay in FDCooldown
			say("FD failed again — waiting.");
		}
		break;
	}

	default:
		break;
	}
}

void Bot::Depop() {
	WipeHateList();
	entity_list.RemoveFromHateLists(this);

	if (HasPet())
		GetPet()->Depop();

	_botOwner = nullptr;
	_botOwnerCharacterID = 0;

	NPC::Depop(false);
}

bool Bot::Spawn(Client* botCharacterOwner) {
	if (
		GetBotID() &&
		_botOwnerCharacterID &&
		botCharacterOwner &&
		botCharacterOwner->CharacterID() == _botOwnerCharacterID
	) {
		// Rename the bot name to make sure that Mob::GetName() matches Mob::GetCleanName() so we dont have a bot named "Jesuschrist001"
		strcpy(name, GetCleanName());

		// Get the zone id this bot spawned in
		_lastZoneId = GetZoneID();

		// this change propagates to Bot::FillSpawnStruct()
		helmtexture = 0; //0xFF;
		texture = 0; //0xFF;

		if (Save()) {
			GetBotOwner()->CastToClient()->Message(
				Chat::White,
				fmt::format(
					"{} saved.",
					GetCleanName()
				).c_str()
			);
		} else {
			GetBotOwner()->CastToClient()->Message(
				Chat::White,
				fmt::format(
					"{} save failed!",
					GetCleanName()
				).c_str()
			);
		}

		// Spawn the bot at the bot owner's loc
		m_Position.x = botCharacterOwner->GetX();
		m_Position.y = botCharacterOwner->GetY();
		m_Position.z = botCharacterOwner->GetZ();

		// Make the bot look at the bot owner
		FaceTarget(botCharacterOwner);
		UpdateEquipmentLight();
		UpdateActiveLight();

		m_targetable = true;
		entity_list.AddBot(this, true, true);

		DataBucket::GetDataBuckets(this);
		LoadBotSpellSettings();
		if (!AI_AddBotSpells(GetBotSpellID())) {
			GetBotOwner()->CastToClient()->Message(
				Chat::White,
				fmt::format(
					"Failed to load spells for '{}' (ID {}).",
					GetCleanName(),
					GetBotID()
				).c_str()
			);
		}

		// Load pet
		LoadPet();
		SentPositionPacket(0.0f, 0.0f, 0.0f, 0.0f, 0);
		ping_timer.Start(8000);
		auto_save_timer.Start(RuleI(Bots, AutosaveIntervalSeconds) * 1000);
		// there is something askew with spawn struct appearance fields...
		// I re-enabled this until I can sort it out
		const auto& m = GetBotItemSlots();
		uint8 material_from_slot = 0xFF;
		for (int slot_id = EQ::invslot::EQUIPMENT_BEGIN; slot_id <= EQ::invslot::EQUIPMENT_END; ++slot_id) {
			if (m.find(slot_id) != m.end()) {
				material_from_slot = EQ::InventoryProfile::CalcMaterialFromSlot(slot_id);
				if (material_from_slot != 0xFF) {
					SendWearChange(material_from_slot);
				}
			}
		}

		if (auto raid = entity_list.GetRaidByBotName(GetName())) {
			// Safety Check to confirm we have a valid raid
			auto owner = GetBotOwner();
			if (owner && !raid->IsRaidMember(owner->GetCleanName())) {
				Bot::RemoveBotFromRaid(this);
			} else {
				SetRaidGrouped(true);
				raid->LearnMembers();
				raid->VerifyRaid();
			}
		}
		else if (auto group = entity_list.GetGroupByMobName(GetName())) {
			// Safety Check to confirm we have a valid group
			auto owner = GetBotOwner();
			if (owner && !group->IsGroupMember(owner->GetCleanName())) {
				Bot::RemoveBotFromGroup(this, group);
			} else {
				SetGrouped(true);
				group->LearnMembers();
				group->VerifyGroup();
			}
		}

		// Its free time was spent on its contracts (^epic, ^shawl)
		bot_epics.OnBotSpawn(this);
		bot_events.OnBotSpawn(this);

		return true;
	}

	return false;
}

// Deletes the inventory record for the specified item from the database for this bot.
void Bot::RemoveBotItemBySlot(uint16 slot_id)
{
	if (!GetBotID()) {
		return;
	}

	database.botdb.DeleteItemBySlot(GetBotID(), slot_id);

	m_inv.DeleteItem(slot_id);
	UpdateEquipmentLight();
}

// Retrieves all the inventory records from the database for this bot.
void Bot::GetBotItems(EQ::InventoryProfile &inv)
{
	if (!GetBotID()) {
		return;
	}

	if (!database.botdb.LoadItems(GetBotID(), inv)) {
		return;
	}

	UpdateEquipmentLight();
}

std::map<uint16, uint32> Bot::GetBotItemSlots()
{
	std::map<uint16, uint32> m;
	if (!GetBotID()) {
		return m;
	}

	if (!database.botdb.LoadItemSlots(GetBotID(), m)) {
		GetBotOwner()->CastToClient()->Message(
			Chat::White,
			fmt::format(
				"Failed to load inventory slots for {}.",
				GetCleanName()
			).c_str()
		);
	}

	return m;
}

// Returns the inventory record for this bot from the database for the specified equipment slot.
uint32 Bot::GetBotItemBySlot(uint16 slot_id)
{
	uint32 item_id = 0;
	if (!GetBotID()) {
		return item_id;
	}

	if (!database.botdb.LoadItemBySlot(GetBotID(), slot_id, item_id) && GetBotOwner() && GetBotOwner()->IsClient()) {
		GetBotOwner()->CastToClient()->Message(
			Chat::White,
			fmt::format(
				"Failed to load slot ID {} for {}.",
				slot_id,
				GetCleanName()
			).c_str()
		);
	}

	return item_id;
}

void Bot::SetLevel(uint8 in_level, bool command) {
	if (in_level > 0)
		Mob::SetLevel(in_level, command);
}

void Bot::FillSpawnStruct(NewSpawn_Struct* ns, Mob* ForWho) {
	if (ns) {
		Mob::FillSpawnStruct(ns, ForWho);
		ns->spawn.afk = 0;
		ns->spawn.lfg = 0;
		ns->spawn.anon = 0;
		ns->spawn.gm = 0;
		if (IsInAGuild())
			ns->spawn.guildID = GuildID();
		else
			ns->spawn.guildID = 0xFFFFFFFF;		// 0xFFFFFFFF = NO GUILD, 0 = Unknown Guild
		ns->spawn.is_npc = 0;				// 0=no, 1=yes
		ns->spawn.is_pet = 0;
		ns->spawn.guildrank = 0;
		ns->spawn.showhelm = GetShowHelm() ? 1 : 0;
		ns->spawn.flymode = 0;
		ns->spawn.size = 0;
		ns->spawn.NPC = 0;					// 0=player,1=npc,2=pc corpse,3=npc corpse
		UpdateActiveLight();
		ns->spawn.light = m_Light.Type[EQ::lightsource::LightActive];
		ns->spawn.helm = helmtexture; //(GetShowHelm() ? helmtexture : 0); //0xFF;
		ns->spawn.equip_chest2 = texture; //0xFF;
		ns->spawn.show_name = true;
		strcpy(ns->spawn.lastName, GetSurname().c_str());
		strcpy(ns->spawn.title, GetTitle().c_str());
		strcpy(ns->spawn.suffix, GetSuffix().c_str());
		const EQ::ItemData* item = nullptr;
		const EQ::ItemInstance* inst = nullptr;
		for (int i = EQ::textures::textureBegin; i < EQ::textures::weaponPrimary; i++) {
			inst = GetBotItem(i);
			if (inst) {
				item = inst->GetItem();
				if (item != nullptr) {
					ns->spawn.equipment.Slot[i].Material = item->Material;
					ns->spawn.equipment.Slot[i].EliteModel = item->EliteMaterial;
					ns->spawn.equipment.Slot[i].HerosForgeModel = item->HerosForgeModel;
					if (armor_tint.Slot[i].Color)
						ns->spawn.equipment_tint.Slot[i].Color = armor_tint.Slot[i].Color;
					else
						ns->spawn.equipment_tint.Slot[i].Color = item->Color;
				} else {
					if (armor_tint.Slot[i].Color)
						ns->spawn.equipment_tint.Slot[i].Color = armor_tint.Slot[i].Color;
				}
			}
		}

		inst = GetBotItem(EQ::invslot::slotPrimary);
		if (inst) {
			item = inst->GetItem();

			if(item) {
				if(strlen(item->IDFile) > 2)
					ns->spawn.equipment.Primary.Material = Strings::ToUnsignedInt(&item->IDFile[2]);


				ns->spawn.equipment_tint.Primary.Color = GetEquipmentColor(EQ::textures::weaponPrimary);
			}
		}

		inst = GetBotItem(EQ::invslot::slotSecondary);
		if (inst) {
			item = inst->GetItem();

			if(item) {
				if(strlen(item->IDFile) > 2)
					ns->spawn.equipment.Secondary.Material = Strings::ToUnsignedInt(&item->IDFile[2]);

				ns->spawn.equipment_tint.Secondary.Color = GetEquipmentColor(EQ::textures::weaponSecondary);
			}
		}
	}
}

Bot* Bot::LoadBot(uint32 botID)
{
	Bot* loaded_bot = nullptr;
	if (!botID)
		return loaded_bot;

	if (!database.botdb.LoadBot(botID, loaded_bot)) // TODO: Consider update to message handler
		return loaded_bot;

	return loaded_bot;
}

// Load and spawn all zoned bots by bot owner character
void Bot::LoadAndSpawnAllZonedBots(Client* bot_owner) {
	if (bot_owner && bot_owner->HasGroup()) {
		std::vector<int> bot_class_spawn_limits;
		std::vector<int> bot_class_spawned_count = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };

		for (uint8 class_id = Class::Warrior; class_id <= Class::Berserker; class_id++) {
			auto bot_class_limit = bot_owner->GetBotSpawnLimit(class_id);
			bot_class_spawn_limits.push_back(bot_class_limit);
		}

		auto* g = bot_owner->GetGroup();
		if (g) {
			uint32 group_id = g->GetID();
			std::list<uint32> active_bots;

			auto spawned_bots_count = 0;
			auto bot_spawn_limit = bot_owner->GetBotSpawnLimit();

			if (!database.botdb.LoadGroupedBotsByGroupID(bot_owner->CharacterID(), group_id, active_bots)) {
				bot_owner->Message(Chat::White, "Failed to load grouped bots by group ID.");
				return;
			}

			if (!active_bots.empty()) {
				for (const auto& bot_id : active_bots) {
					// Still here, holding camp since its owner died: take it
					// back rather than spawn a second one.
					if (Mob* held = entity_list.GetMobByBotID(bot_id); held && held->IsBot()) {
						held->CastToBot()->ResumeFromOwnerHold(bot_owner);
						spawned_bots_count++;
						bot_class_spawned_count[held->GetClass() - 1]++;
						g->UpdatePlayer(held);
						continue;
					}

					// Holding camp in another zone: it stays there.
					if (!DataBucket::GetData(Bot::OwnerHoldBucketKey(bot_id)).empty()) {
						continue;
					}

					auto* b = Bot::LoadBot(bot_id);
					if (!b) {
						continue;
					}

					if (bot_spawn_limit >= 0 && spawned_bots_count >= bot_spawn_limit) {
						Group::RemoveFromGroup(b);
						g->UpdatePlayer(bot_owner);
						continue;
					}

					auto spawned_bot_count_class = bot_class_spawned_count[b->GetClass() - 1];

					if (
						auto bot_spawn_limit_class = bot_class_spawn_limits[b->GetClass() - 1];
						bot_spawn_limit_class >= 0 &&
						spawned_bot_count_class >= bot_spawn_limit_class
					) {
						Group::RemoveFromGroup(b);
						g->UpdatePlayer(bot_owner);
						continue;
					}

					if (!b->Spawn(bot_owner)) {
						safe_delete(b);
						continue;
					}

					spawned_bots_count++;
					bot_class_spawned_count[b->GetClass() - 1]++;

					g->UpdatePlayer(b);

					if (g->IsGroupMember(bot_owner) && g->IsGroupMember(b)) {
						b->SetFollowID(bot_owner->GetID());
					}

					if (!bot_owner->HasGroup()) {
						Group::RemoveFromGroup(b);
					}
				}
			}
		}
	}
}

// Returns TRUE if there is atleast 1 bot in the specified group
bool Bot::GroupHasBot(Group* group) {
	bool Result = false;
	if (group) {
		for (int Counter = 0; Counter < MAX_GROUP_MEMBERS; Counter++) {
			if (group->members[Counter] == nullptr)
				continue;

			if (group->members[Counter]->IsBot()) {
				Result = true;
				break;
			}
		}
	}
	return Result;
}

uint32 Bot::SpawnedBotCount(const uint32 owner_id, uint8 class_id) {
	uint32 spawned_bot_count = 0;

	if (owner_id) {
		const auto& sbl = entity_list.GetBotListByCharacterID(owner_id, class_id);
		spawned_bot_count = sbl.size();
	}

	return spawned_bot_count;
}

void Bot::LevelBotWithClient(Client* c, uint8 new_level, bool send_appearance) {
	// This essentially performs a '#bot update,' with appearance packets, based on the current methods.
	// This should not be called outside of Client::SetEXP() due to its lack of rule checks.

	if (c) {
		const auto &l = entity_list.GetBotsByBotOwnerCharacterID(c->CharacterID());

		for (const auto &e : l) {
			if (e && (e->GetLevel() != c->GetLevel())) {
				int levels_change = (new_level - e->GetLevel());

				if (levels_change < 0) {
					parse->EventBot(EVENT_LEVEL_DOWN, e, nullptr, std::to_string(std::abs(levels_change)), 0);
				} else {
					parse->EventBot(EVENT_LEVEL_UP, e, nullptr, std::to_string(levels_change), 0);
				}

				e->SetPetChooser(false); // not sure what this does, but was in bot 'update' code
				e->CalcBotStats(c->GetBotOption(Client::booStatsUpdate));

				if (send_appearance) {
					e->SendLevelAppearance();
				}

				if (!RuleB(Bots, BotHealOnLevel)) {
					const int64 max_hp = e->CalcMaxHP();
					if (e->GetHP() > max_hp) {
						e->SetHP(max_hp);
					}
				} else {
					e->SetHP(e->CalcMaxHP());
					e->SetMana(e->CalcMaxMana());
				}

				e->SendHPUpdate();
				e->SendAppearancePacket(AppearanceType::WhoLevel, new_level, true, true); // who level change
				e->AI_AddBotSpells(e->GetBotSpellID());
			}
		}
	}
}

// Returns the item id that is in the bot inventory collection for the specified slot.
EQ::ItemInstance* Bot::GetBotItem(uint16 slot_id) {
	EQ::ItemInstance* item = m_inv.GetItem(slot_id);
	if (item) {
		return item;
	}

	return nullptr;
}

// The Celestial Fists glow: weapon model IT159 in every free hand, also next to
// a weapon or a two handed staff. The client adds it by itself for its own
// character only (eqgame.exe 0x40b6f6).
uint32 Bot::GetEquipmentMaterial(uint8 material_slot) const
{
	const uint32 material = NPC::GetEquipmentMaterial(material_slot);
	if (
		!material &&
		GetClass() == Class::Monk &&
		EQ::ValueWithin(material_slot, EQ::textures::weaponPrimary, EQ::textures::weaponSecondary) &&
		GetEquippedItemFromTextureSlot(EQ::textures::armorHands) == 10652 &&
		!GetEquippedItemFromTextureSlot(material_slot)
	) {
		return 159;
	}

	return material;
}

// The gloves changed: show or hide the glow in both hands.
void Bot::SendFistsGlow()
{
	if (GetClass() == Class::Monk) {
		SendWearChange(EQ::textures::weaponPrimary);
		SendWearChange(EQ::textures::weaponSecondary);
	}
}

// Adds the specified item it bot to the NPC equipment array and to the bot inventory collection.
void Bot::BotAddEquipItem(uint16 slot_id, uint32 item_id) {
	// this is being called before bot is assigned an entity id..
	// ..causing packets to be sent out to zone with an id of '0'
	if (item_id) {

		if (uint8 material_from_slot = EQ::InventoryProfile::CalcMaterialFromSlot(slot_id); material_from_slot != EQ::textures::materialInvalid) {
			equipment[slot_id] = item_id; // npc has more than just material slots. Valid material should mean valid inventory index
			if (GetID()) { // temp hack fix
				SendWearChange(material_from_slot);
				if (material_from_slot == EQ::textures::armorHands) {
					SendFistsGlow();
				}
			}
		}

		UpdateEquipmentLight();
		if (UpdateActiveLight() && GetID()) { // temp hack fix
			SendAppearancePacket(AppearanceType::Light, GetActiveLightType());
		}
	}
}

// Erases the specified item from bot the NPC equipment array and from the bot inventory collection.
void Bot::BotRemoveEquipItem(uint16 slot_id)
{
	uint8 material_slot = EQ::InventoryProfile::CalcMaterialFromSlot(slot_id);

	if (material_slot != EQ::textures::materialInvalid) {
		equipment[slot_id] = 0; // npc has more than just material slots. Valid material should mean valid inventory index
		SendWearChange(material_slot);
		if (material_slot == EQ::textures::armorChest) {
			SendWearChange(EQ::textures::armorArms);
		}
		if (material_slot == EQ::textures::armorHands) {
			SendFistsGlow();
		}
	}

	UpdateEquipmentLight();
	if (UpdateActiveLight()) {
		SendAppearancePacket(AppearanceType::Light, GetActiveLightType());
	}
}

void Bot::BotTradeAddItem(const EQ::ItemInstance* inst, uint16 slot_id, bool save_to_database)
{
	if (!inst) {
		return;
	}

	if (save_to_database) {
		if (!database.botdb.SaveItemBySlot(this, slot_id, inst)) {
			return;
		}

		m_inv.PutItem(slot_id, *inst);
	}

	auto item_id = inst ? inst->GetID() : 0;

	BotAddEquipItem(slot_id, item_id);
}

bool Bot::IsOwnerGift(const EQ::ItemInstance* inst) const
{
	if (!inst || !GetBotOwnerCharacterID()) {
		return false;
	}

	return const_cast<EQ::ItemInstance*>(inst)->GetCustomData(OWNER_GIFT_KEY) == std::to_string(GetBotOwnerCharacterID());
}

void Bot::MarkOwnerGift(EQ::ItemInstance* inst) const
{
	if (inst && GetBotOwnerCharacterID()) {
		inst->SetCustomData(OWNER_GIFT_KEY, std::to_string(GetBotOwnerCharacterID()));
	}
}

void Bot::ClearOwnerGift(EQ::ItemInstance* inst)
{
	if (inst) {
		inst->DeleteCustomData(OWNER_GIFT_KEY);
	}
}

bool Bot::HasOwnerGiftEquipped()
{
	for (uint16 slot_id = EQ::invslot::EQUIPMENT_BEGIN; slot_id <= EQ::invslot::EQUIPMENT_END; ++slot_id) {
		if (IsOwnerGift(GetBotItem(slot_id))) {
			return true;
		}
	}

	return false;
}

// ^vaultequip: move one bot-bound item from this bot's vault into an
// equipment slot.  Whatever the slot (and, for weapons, the other hand) held
// leaves by the usual rule: owner gifts to the owner's cursor, bot-bound gear
// into the vault.  Every database write that can fail runs before anything
// leaves the bot, and is undone if a later one fails.
bool Bot::EquipFromVault(Client* c, uint32 vault_id, int16 forced_slot)
{
	using namespace EQ;

	if (!c || GetOwner() != c) {
		return false;
	}

	if (c->GetTradeskillObject() || c->trade->state == Trading) {
		c->Message(Chat::Yellow, "You are busy; finish your trade first.");
		return false;
	}

	if (c->IsEngaged() || IsEngaged()) {
		c->Message(Chat::Yellow, "Bots can't change gear while engaged.");
		return false;
	}

	BotVaultItem row;
	if (!database.botdb.LoadVaultItem(GetBotID(), vault_id, row)) {
		OwnerMessage(fmt::format("I have no item #{} in my vault.", vault_id));
		return false;
	}

	std::unique_ptr<ItemInstance> inst(database.botdb.CreateVaultItemInstance(row));
	if (!inst || !inst->GetItem()) {
		LogError("[BotVault] bot_id [{}] vault_id [{}] holds invalid item_id [{}]", GetBotID(), vault_id, row.item_id);
		OwnerMessage(fmt::format("Item #{} in my vault is not a valid item.", vault_id));
		return false;
	}

	const auto* item = inst->GetItem();

	if (!inst->IsType(EQ::item::ItemClassCommon) || item->ItemType == EQ::item::ItemTypeAugmentation) {
		OwnerMessage(fmt::format("I can't equip {}.", item->Name));
		return false;
	}

	if (!inst->IsClassEquipable(GetClass())) {
		OwnerMessage(fmt::format("I can't equip {}: my class can't use it.", item->Name));
		return false;
	}

	if (GetLevel() < item->ReqLevel) {
		OwnerMessage(fmt::format("I can't equip {}: I need to be level {} (I'm {}).", item->Name, item->ReqLevel, GetLevel()));
		return false;
	}

	if (!inst->IsRaceEquipable(GetBaseRace()) && !RuleB(Bots, AllowBotEquipAnyRaceGear)) {
		OwnerMessage(fmt::format("I can't equip {}: my race can't use it.", item->Name));
		return false;
	}

	const bool can_dual_wield = (GetSkill(skills::SkillDualWield) > 0);
	auto hand_ok = [&](int16 slot_id) {
		if (slot_id != invslot::slotSecondary) {
			return true;
		}

		return (can_dual_wield && item->IsType1HWeapon()) || item->IsTypeShield() || !inst->IsWeapon();
	};

	int16 slot_id = invslot::SLOT_INVALID;
	if (forced_slot >= 0) {
		if (!(item->Slots & (1 << forced_slot))) {
			OwnerMessage(
				fmt::format(
					"{} doesn't fit my {} (slot {}).",
					item->Name,
					invslot::GetInvPossessionsSlotName(forced_slot),
					forced_slot
				)
			);
			return false;
		}

		if (!hand_ok(forced_slot)) {
			OwnerMessage(
				fmt::format(
					"I can't hold {} in my secondary: that needs Dual Wield for a one-handed weapon, or a shield or non-weapon.",
					item->Name
				)
			);
			return false;
		}

		slot_id = forced_slot;
	} else {
		// An empty slot first, then one we can swap out.
		for (int pass = 0; pass < 2 && slot_id == invslot::SLOT_INVALID; ++pass) {
			for (int16 s = invslot::EQUIPMENT_BEGIN; s <= invslot::EQUIPMENT_END; ++s) {
				if (!(item->Slots & (1 << s)) || !hand_ok(s) || (pass == 0 && m_inv[s])) {
					continue;
				}

				slot_id = s;
				break;
			}
		}

		if (slot_id == invslot::SLOT_INVALID) {
			OwnerMessage(fmt::format("I have no equipment slot that fits {}.", item->Name));
			return false;
		}
	}

	std::vector<int16> release;
	if (m_inv[slot_id]) {
		release.push_back(slot_id);
	}

	if (slot_id == invslot::slotPrimary && item->IsType2HWeapon() && m_inv[invslot::slotSecondary]) {
		release.push_back(invslot::slotSecondary);
	}

	if (slot_id == invslot::slotSecondary) {
		auto primary = GetBotItem(invslot::slotPrimary);
		if (primary && primary->GetItem() && primary->GetItem()->IsType2HWeapon()) {
			release.push_back(invslot::slotPrimary);
		}
	}

	auto is_released = [&](int16 s) {
		return std::find(release.begin(), release.end(), s) != release.end();
	};

	// Lore against what the bot keeps wearing (the released items are leaving).
	if (item->LoreFlag) {
		for (int16 s = invslot::EQUIPMENT_BEGIN; s <= invslot::EQUIPMENT_END; ++s) {
			auto worn = GetBotItem(s);
			if (is_released(s) || !worn || !worn->GetItem()) {
				continue;
			}

			const auto* w = worn->GetItem();
			if (w->ID == item->ID || (item->LoreGroup > 0 && w->LoreGroup == item->LoreGroup)) {
				OwnerMessage(fmt::format("I already have {}, which is lore.", w->Name));
				return false;
			}
		}
	}

	for (auto s : release) {
		auto out = GetBotItem(s);
		if (IsOwnerGift(out) && c->CheckLoreConflict(out->GetItem())) {
			c->MessageString(Chat::White, PICK_LORE);
			return false;
		}
	}

	std::vector<uint32> vaulted;
	auto undo_vaulted = [&]() {
		for (auto id : vaulted) {
			database.botdb.DeleteVaultItem(GetBotID(), id);
		}
	};

	for (auto s : release) {
		auto out = GetBotItem(s);
		if (IsOwnerGift(out)) {
			continue;
		}

		uint32 new_vault_id = 0;
		if (!database.botdb.SaveVaultItem(GetBotID(), out, new_vault_id)) {
			undo_vaulted();
			OwnerMessage("I couldn't reach my vault, so I changed nothing.");
			return false;
		}

		vaulted.push_back(new_vault_id);
	}

	if (!database.botdb.DeleteVaultItem(GetBotID(), vault_id)) {
		undo_vaulted();
		OwnerMessage("I couldn't reach my vault, so I changed nothing.");
		return false;
	}

	for (auto s : release) {
		std::unique_ptr<ItemInstance> out(GetBotItem(s)->Clone());
		const bool gift = IsOwnerGift(out.get());

		if (s == invslot::slotRange || s == invslot::slotAmmo) {
			SetBotArcherySetting(false, true);
		}

		RemoveBotItemBySlot(s);
		BotRemoveEquipItem(s);

		if (gift) {
			ClearOwnerGift(out.get());
			c->PushItemOnCursor(*out, true);
			OwnerMessage(fmt::format("I have returned {}.", out->GetItem()->Name));
		} else {
			OwnerMessage(fmt::format("I have put {} in my vault.", out->GetItem()->Name));
		}

		if (parse->BotHasQuestSub(EVENT_UNEQUIP_ITEM_BOT)) {
			const auto& export_string = fmt::format("{} {}", out->IsStackable() ? out->GetCharges() : 1, s);
			std::vector<std::any> args = { out.get() };
			parse->EventBot(EVENT_UNEQUIP_ITEM_BOT, this, nullptr, export_string, out->GetID(), &args);
		}
	}

	if (!database.botdb.SaveItemBySlot(this, slot_id, inst.get())) {
		// Back into the vault rather than lost.
		uint32 new_vault_id = 0;
		if (!database.botdb.SaveVaultItem(GetBotID(), inst.get(), new_vault_id)) {
			LogError(
				"[BotVault] LOST item_id [{}] charges [{}] of bot_id [{}]: could not equip it nor re-vault it",
				inst->GetID(),
				inst->GetCharges(),
				GetBotID()
			);
		}

		OwnerMessage(fmt::format("I couldn't equip {}; it is back in my vault.", item->Name));
		CalcBotStats(c->GetBotOption(Client::booStatsUpdate));
		return false;
	}

	m_inv.PutItem(slot_id, *inst);
	BotAddEquipItem(slot_id, inst->GetID());

	OwnerMessage(
		fmt::format(
			"I have equipped {} from my vault in my {} (slot {}).",
			item->Name,
			invslot::GetInvPossessionsSlotName(slot_id),
			slot_id
		)
	);

	if (parse->BotHasQuestSub(EVENT_EQUIP_ITEM_BOT)) {
		const auto& export_string = fmt::format("{} {}", inst->IsStackable() ? inst->GetCharges() : 1, slot_id);
		std::vector<std::any> args = { inst.get() };
		parse->EventBot(EVENT_EQUIP_ITEM_BOT, this, nullptr, export_string, inst->GetID(), &args);
	}

	CalcBotStats(c->GetBotOption(Client::booStatsUpdate));

	return true;
}

void Bot::AddBotItem(
	uint16 slot_id,
	uint32 item_id,
	int16 charges,
	bool attuned,
	uint32 augment_one,
	uint32 augment_two,
	uint32 augment_three,
	uint32 augment_four,
	uint32 augment_five,
	uint32 augment_six
) {
	auto inst = database.CreateItem(
		item_id,
		charges,
		augment_one,
		augment_two,
		augment_three,
		augment_four,
		augment_five,
		augment_six,
		attuned
	);

	if (!inst) {
		LogError(
			"Bot:AddItem Invalid Item data: ID [{}] Charges [{}] Aug1 [{}] Aug2 [{}] Aug3 [{}] Aug4 [{}] Aug5 [{}] Aug6 [{}] Attuned [{}]",
			item_id,
			charges,
			augment_one,
			augment_two,
			augment_three,
			augment_four,
			augment_five,
			augment_six,
			attuned
		);
		return;
	}

	if (!database.botdb.SaveItemBySlot(this, slot_id, inst)) {
		LogError("Failed to save item by slot to slot [{}] for [{}].", slot_id, GetCleanName());
		safe_delete(inst);
		return;
	}

	m_inv.PutItem(slot_id, *inst);
	safe_delete(inst);

	BotAddEquipItem(slot_id, item_id);
}

uint32 Bot::CountBotItem(uint32 item_id) {
	uint32 item_count = 0;
	EQ::ItemInstance *inst = nullptr;

	for (uint16 slot_id = EQ::invslot::EQUIPMENT_BEGIN; slot_id <= EQ::invslot::EQUIPMENT_END; ++slot_id) {
		inst = GetBotItem(slot_id);
		if (!inst || !inst->GetItem()) {
			continue;
		}

		if (inst->GetID() == item_id) {
			item_count++;
		}
	}

	return item_count;
}

int16 Bot::HasBotItem(uint32 item_id) {
	EQ::ItemInstance const *inst = nullptr;

	for (uint16 slot_id = EQ::invslot::EQUIPMENT_BEGIN; slot_id <= EQ::invslot::EQUIPMENT_END; ++slot_id) {
		inst = GetBotItem(slot_id);
		if (!inst || !inst->GetItem()) {
			continue;
		}
		if (inst->GetID() == item_id) {
			return slot_id;
		}
	}
	return INVALID_INDEX;
}

void Bot::RemoveBotItem(uint32 item_id) {
	EQ::ItemInstance *inst = nullptr;

	for (uint16 slot_id = EQ::invslot::EQUIPMENT_BEGIN; slot_id <= EQ::invslot::EQUIPMENT_END; ++slot_id) {
		inst = GetBotItem(slot_id);
		if (!inst || !inst->GetItem()) {
			continue;
		}


		if (inst->GetID() == item_id) {
			RemoveBotItemBySlot(slot_id);
			BotRemoveEquipItem(slot_id);
			CalcBotStats(GetOwner()->CastToClient()->GetBotOption(Client::booStatsUpdate));
			return;
		}
	}
}

bool Bot::RemoveBotFromGroup(Bot* bot, Group* group) {
	bool Result = false;
	if (bot && group && bot->HasGroup())  {
		if (!group->IsLeader(bot)) {
			bot->SetFollowID(0);
			if (group->DelMember(bot)) {
				group->DelMemberOOZ(bot->GetName());
				Group::RemoveFromGroup(bot);
				if (group->GroupCount() < 2) {
					group->DisbandGroup();
				}
			}
		} else {
			for (int i = 0; i < MAX_GROUP_MEMBERS; i++) {
				if (!group->members[i]) {
					continue;
				}

				group->members[i]->SetFollowID(0);
			}
			group->DisbandGroup();
			Group::RemoveFromGroup(bot);
		}
		Result = true;
	}
	return Result;
}

bool Bot::AddBotToGroup(Bot* bot, Group* group) {
	bool result = false;
	if (!group || group->GroupCount() >= MAX_GROUP_MEMBERS) {
		return result;
	}

	if (bot && group->AddMember(bot)) {
		if (group->GetLeader()) {
			bot->SetFollowID(group->GetLeader()->GetID());
			// Need to send this only once when a group is formed with a bot so the client knows it is also the group leader
			if (group->GroupCount() == 2 && group->GetLeader()->IsClient()) {
				group->UpdateGroupAAs();
				Mob *TempLeader = group->GetLeader();
				group->SendUpdate(groupActUpdate, TempLeader);
			}
		}
		group->VerifyGroup();
		group->SendGroupJoinOOZ(bot);
		result = true;
	}
	return result;
}

// Completes a trade with a client bot owner
void Bot::FinishTrade(Client* client, BotTradeType trade_type, int16 forced_slot)
{
	if (
		!client ||
		GetOwner() != client ||
		client->GetTradeskillObject() ||
		client->trade->state == Trading
	) {
		if (client) {
			client->ResetTrade();
		}

		return;
	}

	// these notes are not correct or obselete
	if (trade_type == BotTradeClientNormal) {
		// Items being traded are found in the normal trade window used to trade between a Client and a Client or NPC
		// Items in this mode are found in slot ids 3000 thru 3003 - thought bots used the full 8-slot window..?
		PerformTradeWithClient(EQ::invslot::TRADE_BEGIN, EQ::invslot::TRADE_END, client, forced_slot); // {3000..3007}
	}
	else if (trade_type == BotTradeClientNoDropNoTrade) {
		// Items being traded are found on the Client's cursor slot, slot id 30. This item can be either a single item or it can be a bag.
		// If it is a bag, then we have to search for items in slots 331 thru 340
		PerformTradeWithClient(EQ::invslot::slotCursor, EQ::invslot::slotCursor, client, forced_slot);

		// TODO: Add logic here to test if the item in SLOT_CURSOR is a container type, if it is then we need to call the following:
		// PerformTradeWithClient(331, 340, client);
	}
}

// Perfoms the actual trade action with a client bot owner.
//
// forced_slot:  if >= 0, skip the bot_equip_order auto-routing and place the
//   single traded item directly into that bot equipment slot.  The forced slot
//   still has to pass the standard pre-checks (item->Slots bit set, dual-wield
//   gate for 1H weapons in slotSecondary, 2H weapon clears slotSecondary,
//   shield/non-weapon clears slotPrimary if it was 2H, lore).  Currently only
//   used by `^invgive <slot_id>` (cursor → slot path) — the multi-item trade
//   window path with forced_slot would need additional logic and is unused.
void Bot::PerformTradeWithClient(int16 begin_slot_id, int16 end_slot_id, Client* client, int16 forced_slot)
{
	using namespace EQ;

	struct ClientTrade {
		ItemInstance* trade_item_instance;
		int16 from_client_slot;
		int16 to_bot_slot = invslot::SLOT_INVALID;

		ClientTrade(ItemInstance* item, int16 from) : trade_item_instance(item), from_client_slot(from) { }
	};

	struct ClientReturn {
		ItemInstance* return_item_instance;
		int16 from_bot_slot;
		int16 to_client_slot = invslot::SLOT_INVALID;
		bool to_vault = false; // bot-bound gear leaving a bot slot: never to the client
		uint32 vault_id = 0;

		ClientReturn(ItemInstance* item, int16 from) : return_item_instance(item), from_bot_slot(from) { }
	};

	static const int16 bot_equip_order[invslot::EQUIPMENT_COUNT] = {
		invslot::slotCharm,			invslot::slotEar1,			invslot::slotHead,			invslot::slotFace,
		invslot::slotEar2,			invslot::slotNeck,			invslot::slotShoulders,		invslot::slotArms,
		invslot::slotBack,			invslot::slotWrist1,		invslot::slotWrist2,		invslot::slotRange,
		invslot::slotHands,			invslot::slotPrimary,		invslot::slotSecondary,		invslot::slotFinger1,
		invslot::slotFinger2,		invslot::slotChest,			invslot::slotLegs,			invslot::slotFeet,
		invslot::slotWaist,			invslot::slotPowerSource,	invslot::slotAmmo
	};

	enum { stageStackable = 0, stageEmpty, stageReplaceable };

	if (!client) {
		Emote("NO CLIENT");
		return;
	}

	if (client != GetOwner()) {
		client->Message(Chat::White, "You are not the owner of this bot, the trade has been cancelled.");
		client->ResetTrade();
		return;
	}

	if (begin_slot_id != invslot::TRADE_BEGIN && begin_slot_id != invslot::slotCursor) {
		client->Message(Chat::White, "Trade request processing from illegal 'begin' slot, the trade has been cancelled.");
		client->ResetTrade();
		return;
	}

	if (end_slot_id != invslot::TRADE_END && end_slot_id != invslot::slotCursor) {
		client->Message(Chat::White, "Trade request processing from illegal 'end' slot, the trade has been cancelled.");
		client->ResetTrade();
		return;
	}

	if ((begin_slot_id == invslot::slotCursor && end_slot_id != invslot::slotCursor) || (begin_slot_id != invslot::slotCursor && end_slot_id == invslot::slotCursor)) {
		client->Message(Chat::White, "Trade request processing illegal slot range, the trade has been cancelled.");
		client->ResetTrade();
		return;
	}

	if (end_slot_id < begin_slot_id) {
		client->Message(Chat::White, "Trade request processing in reverse slot order, the trade has been cancelled.");
		client->ResetTrade();
		return;
	}

	if (client->IsEngaged() || IsEngaged()) {
		client->Message(Chat::Yellow, "You may not perform a trade while engaged, the trade has been cancelled!");
		client->ResetTrade();
		return;
	}

	std::list<ClientTrade> client_trade;
	std::list<ClientTrade> event_trade;
	std::list<ClientReturn> client_return;

	bool trade_event_exists = false;
	if (parse->BotHasQuestSub(EVENT_TRADE)) {
		// There is a EVENT_TRADE, we will let the Event handle returning of items.
		trade_event_exists = true;
	}

	// pre-checks for incoming illegal transfers
	EQ::InventoryProfile& user_inv = client->GetInv();
	for (int16 trade_index = begin_slot_id; trade_index <= end_slot_id; ++trade_index) {
		auto trade_instance = user_inv.GetItem(trade_index);
		if (!trade_instance) {
			continue;
		}

		if (!trade_instance->GetItem()) {
			LogError("could not find item from instance in trade for [{}] with [{}] in slot [{}].", client->GetCleanName(), GetCleanName(), trade_index);
			client->Message(
				Chat::White,
				fmt::format(
					"A server error was encountered while processing client slot {}, the trade has been cancelled.",
					trade_index
				).c_str()
			);
			client->ResetTrade();
			return;
		}

		EQ::SayLinkEngine linker;
		linker.SetLinkType(EQ::saylink::SayLinkItemInst);
		linker.SetItemInst(trade_instance);

		auto item_link = linker.GenerateLink();

		if (trade_index != invslot::slotCursor && !trade_instance->IsDroppable()) {
			LogError("trade hack detected by [{}] with [{}].", client->GetCleanName(), GetCleanName());
			client->Message(Chat::White, "Trade hack detected, the trade has been cancelled.");
			client->ResetTrade();
			return;
		}

		if (trade_instance->IsStackable() && trade_instance->GetCharges() < trade_instance->GetItem()->StackSize) { // temp until partial stacks are implemented
			if (trade_event_exists) {
				event_trade.push_back(ClientTrade(trade_instance, trade_index));
				continue;
			}
			else {
				client->Message(
					Chat::Yellow,
					fmt::format(
						"{} is only a partially stacked item, the trade has been cancelled!",
						item_link
					).c_str()
				);
				client->ResetTrade();
				return;
			}
		}

		for (int m = EQ::invaug::SOCKET_BEGIN; m <= EQ::invaug::SOCKET_END; ++m) {
			const auto augment = trade_instance->GetAugment(m);
			if (!augment) {
				continue;
			}

			if (!CheckLoreConflict(augment->GetItem())) {
				continue;
			}

			linker.SetLinkType(EQ::saylink::SayLinkItemInst);
			linker.SetItemInst(augment);

			item_link = linker.GenerateLink();

			client->Message(
					Chat::Yellow,
					fmt::format(
							"{} already has {}, the trade has been cancelled!",
							GetCleanName(),
							item_link
					).c_str()
			);
			client->ResetTrade();
			return;
		}

		if (CheckLoreConflict(trade_instance->GetItem())) {
			if (trade_event_exists) {
				event_trade.push_back(ClientTrade(trade_instance, trade_index));
				continue;
			}
			else {
				client->Message(
					Chat::Yellow,
					fmt::format(
						"This bot already has {}, the trade has been cancelled!",
						item_link
					).c_str()
				);
				client->ResetTrade();
				return;
			}
		}

		// Trilogy v29c can't parse SayLink tags; show the plain item name there.
		const std::string item_display = client->IsTrilogyClient()
			? trade_instance->GetItem()->Name
			: item_link;

		if (!trade_instance->IsType(item::ItemClassCommon)) {
			if (trade_event_exists) {
				event_trade.push_back(ClientTrade(trade_instance, trade_index));
				continue;
			}
			else {
				client->Message(
					Chat::Yellow,
					fmt::format(
						"I can't equip {} — it isn't a regular item (containers, augments and spell scrolls aren't equippable).",
						item_display
					).c_str()
				);
				client->ResetTrade();
				return;
			}
		}

		if (
			!trade_instance->IsClassEquipable(GetClass()) ||
			GetLevel() < trade_instance->GetItem()->ReqLevel ||
			(!trade_instance->IsRaceEquipable(GetBaseRace()) && !RuleB(Bots, AllowBotEquipAnyRaceGear))
		) {
			if (trade_event_exists) {
				event_trade.push_back(ClientTrade(trade_instance, trade_index));
				continue;
			}
			else {
				const auto* it = trade_instance->GetItem();
				std::string reason;
				if (!trade_instance->IsClassEquipable(GetClass())) {
					reason = "my class can't equip it";
				} else if (GetLevel() < it->ReqLevel) {
					reason = fmt::format("I need to be level {} (I'm {})", it->ReqLevel, GetLevel());
				} else {
					reason = "my race can't equip it";
				}
				client->Message(
					Chat::Yellow,
					fmt::format(
						"I can't equip {} — {}, the trade has been cancelled.",
						item_display,
						reason
					).c_str()
				);
				client->ResetTrade();
				return;
			}
		}

		client_trade.push_back(ClientTrade(trade_instance, trade_index));
	}

	// check for incoming lore hacks
	for (auto& trade_iterator : client_trade) {
		auto trade_instance = trade_iterator.trade_item_instance;
		auto trade_index = trade_iterator.from_client_slot;
		if (!trade_instance->GetItem()->LoreFlag) {
			continue;
		}

		for (const auto& check_iterator : client_trade) {
			if (check_iterator.from_client_slot == trade_iterator.from_client_slot) {
				continue;
			}

			if (!check_iterator.trade_item_instance->GetItem()->LoreFlag) {
				continue;
			}

			if (trade_instance->GetItem()->LoreGroup == -1 && check_iterator.trade_item_instance->GetItem()->ID == trade_instance->GetItem()->ID) {
				LogError("trade hack detected by [{}] with [{}].", client->GetCleanName(), GetCleanName());
				client->Message(Chat::White, "Trade hack detected, the trade has been cancelled.");
				client->ResetTrade();
				return;
			}

			if ((trade_instance->GetItem()->LoreGroup > 0) && (check_iterator.trade_item_instance->GetItem()->LoreGroup == trade_instance->GetItem()->LoreGroup)) {
				LogError("trade hack detected by [{}] with [{}].", client->GetCleanName(), GetCleanName());
				client->Message(Chat::White, "Trade hack detected, the trade has been cancelled.");
				client->ResetTrade();
				return;
			}
		}
	}

	// find equipment slots
	const bool can_dual_wield = (GetSkill(EQ::skills::SkillDualWield) > 0);
	bool melee_2h_weapon = false;
	bool melee_secondary = false;

	if (forced_slot >= 0) {
		// ---- Forced-slot path (`^invgive <slot_id>`) ----
		// Skip the bot_equip_order auto-routing and place the single traded
		// item into the caller-specified slot, with the same per-slot validity
		// gates the auto-router uses (slot bit, dual-wield for 1H secondary,
		// 2H clears secondary, 1H/shield clears 2H primary).  Single-item
		// only — the forced_slot helper is exposed via ^invgive (cursor),
		// not the full 8-slot trade window.
		for (auto& trade_iterator : client_trade) {
			if (trade_iterator.to_bot_slot != invslot::SLOT_INVALID) {
				continue;
			}

			auto trade_instance = trade_iterator.trade_item_instance;
			const int16 index = forced_slot;

			EQ::SayLinkEngine linker;
			linker.SetLinkType(EQ::saylink::SayLinkItemInst);
			linker.SetItemInst(trade_instance);
			auto item_link = linker.GenerateLink();

			if (trade_instance->GetItem()->ItemType == EQ::item::ItemTypeAugmentation) {
				client->Message(
					Chat::Yellow,
					fmt::format("{} is an augmentation and cannot be equipped directly.", item_link).c_str()
				);
				client->ResetTrade();
				return;
			}

			if (!(trade_instance->GetItem()->Slots & (1 << index))) {
				client->Message(
					Chat::Yellow,
					fmt::format(
						"{} cannot be equipped in slot {} ({}) — the item does not support that slot.",
						item_link,
						index,
						EQ::invslot::GetInvPossessionsSlotName(index)
					).c_str()
				);
				client->ResetTrade();
				return;
			}

			if (index == invslot::slotPrimary) {
				if (trade_instance->GetItem()->IsType2HWeapon()) {
					melee_2h_weapon = true;
					auto equipped_secondary_weapon = GetBotItem(invslot::slotSecondary);
					if (equipped_secondary_weapon) {
						client_return.push_back(ClientReturn(equipped_secondary_weapon, invslot::slotSecondary));
					}
				}
			} else if (index == invslot::slotSecondary) {
				const bool ok = (can_dual_wield && trade_instance->GetItem()->IsType1HWeapon()) ||
				                trade_instance->GetItem()->IsTypeShield() ||
				                !trade_instance->IsWeapon();
				if (!ok) {
					client->Message(
						Chat::Yellow,
						fmt::format(
							"I cannot equip {} in my secondary — I need the Dual Wield skill for a 1H weapon, or the item must be a shield / non-weapon.",
							item_link
						).c_str()
					);
					client->ResetTrade();
					return;
				}
				melee_secondary = true;
				auto equipped_primary_weapon = GetBotItem(invslot::slotPrimary);
				if (equipped_primary_weapon && equipped_primary_weapon->GetItem()->IsType2HWeapon()) {
					client_return.push_back(ClientReturn(equipped_primary_weapon, invslot::slotPrimary));
				}
			}

			trade_iterator.to_bot_slot = index;

			if (m_inv[index]) {
				client_return.push_back(ClientReturn(GetBotItem(index), index));
			}
		}
	} else {
		//for (unsigned stage_loop = stageStackable; stage_loop <= stageReplaceable; ++stage_loop) { // awaiting implementation
		for (unsigned stage_loop = stageEmpty; stage_loop <= stageReplaceable; ++stage_loop) {
			for (auto& trade_iterator : client_trade) {
				if (trade_iterator.to_bot_slot != invslot::SLOT_INVALID) {
					continue;
				}

				auto trade_instance = trade_iterator.trade_item_instance;
				//if ((stage_loop == stageStackable) && !trade_instance->IsStackable())
				//	continue;

				for (auto index : bot_equip_order) {
					if (!(trade_instance->GetItem()->Slots & (1 << index))) {
						continue;
					}

					if (trade_instance->GetItem()->ItemType == EQ::item::ItemTypeAugmentation) {
						continue;
					}

					//if (stage_loop == stageStackable) {
					//	// TODO: implement
					//	continue;
					//}

					if (stage_loop != stageReplaceable) {
						if (m_inv[index]) {
							continue;
						}
					}

					bool slot_taken = false;
					for (const auto& check_iterator : client_trade) {
						if (check_iterator.from_client_slot == trade_iterator.from_client_slot) {
							continue;
						}

						if (check_iterator.to_bot_slot == index) {
							slot_taken = true;
							break;
						}
					}

					if (slot_taken) {
						continue;
					}

					if (index == invslot::slotPrimary) {
						if (trade_instance->GetItem()->IsType2HWeapon()) {
							if (!melee_secondary) {
								melee_2h_weapon = true;
								auto equipped_secondary_weapon = GetBotItem(invslot::slotSecondary);
								if (equipped_secondary_weapon) {
									client_return.push_back(ClientReturn(equipped_secondary_weapon, invslot::slotSecondary));
								}
							} else {
								continue;
							}
						}
					} else if (index == invslot::slotSecondary) {
						if (!melee_2h_weapon) {
							if (
								(can_dual_wield && trade_instance->GetItem()->IsType1HWeapon()) ||
								trade_instance->GetItem()->IsTypeShield() ||
								!trade_instance->IsWeapon()
							) {
								melee_secondary = true;
								auto equipped_primary_weapon = GetBotItem(invslot::slotPrimary);
								if (equipped_primary_weapon && equipped_primary_weapon->GetItem()->IsType2HWeapon()) {
									client_return.push_back(ClientReturn(equipped_primary_weapon, invslot::slotPrimary));
								}
							} else {
								continue;
							}
						} else {
							continue;
						}
					}

					trade_iterator.to_bot_slot = index;

					if (m_inv[index]) {
						client_return.push_back(ClientReturn(GetBotItem(index), index));
					}

					break;
				}
			}
		}
	}

	// move unassignable items from trade list to event list
	for (std::list<ClientTrade>::iterator trade_iterator = client_trade.begin(); trade_iterator != client_trade.end();) {
		if (trade_iterator->to_bot_slot == invslot::SLOT_INVALID) {
			if (trade_event_exists) {
				event_trade.push_back(ClientTrade(trade_iterator->trade_item_instance, trade_iterator->from_client_slot));
				trade_iterator = client_trade.erase(trade_iterator);
				continue;
			}
			else {
				std::string unfit_display;
				if (client->IsTrilogyClient()) {
					unfit_display = trade_iterator->trade_item_instance->GetItem()->Name;
				} else {
					EQ::SayLinkEngine unfit_linker;
					unfit_linker.SetLinkType(EQ::saylink::SayLinkItemInst);
					unfit_linker.SetItemInst(trade_iterator->trade_item_instance);
					unfit_display = unfit_linker.GenerateLink();
				}
				client->Message(
					Chat::Yellow,
					fmt::format(
						"I have no equipment slot that fits {} — it stays on your cursor.",
						unfit_display
					).c_str()
				);
				client_return.push_back(ClientReturn(trade_iterator->trade_item_instance, trade_iterator->from_client_slot));
				trade_iterator = client_trade.erase(trade_iterator);
				continue;
			}
		}
		++trade_iterator;
	}

	// out-going return checks for client
	for (auto& return_iterator : client_return) {
		auto return_instance = return_iterator.return_item_instance;
		if (!return_instance) {
			continue;
		}

		if (!return_instance->GetItem()) {
			LogError("error processing bot slot [{}] for [{}] in trade with [{}].", return_iterator.from_bot_slot, GetCleanName(), client->GetCleanName());
			client->Message(
				Chat::White,
				fmt::format(
					"A server error was encountered while processing bot slot {}, the trade has been cancelled.",
					return_iterator.from_bot_slot
				).c_str()
			);
			client->ResetTrade();
			return;
		}

		if (
			EQ::ValueWithin(return_iterator.from_bot_slot, invslot::EQUIPMENT_BEGIN, invslot::EQUIPMENT_END) &&
			!IsOwnerGift(return_instance)
		) {
			return_iterator.to_vault = true;
			continue;
		}

		EQ::SayLinkEngine linker;
		linker.SetLinkType(EQ::saylink::SayLinkItemInst);
		linker.SetItemInst(return_instance);

		auto item_link = linker.GenerateLink();

		// non-failing checks above are causing this to trigger (i.e., !ItemClassCommon and !IsEquipable{race, class, min_level})
		// this process is hindered by not having bots use the inventory trade method (TODO: implement bot inventory use)
		if (client->CheckLoreConflict(return_instance->GetItem())) {
			client->Message(
				Chat::Yellow,
				fmt::format(
					"You already have {}, the trade has been cancelled!",
					item_link
				).c_str()
			);
			client->ResetTrade();
			return;
		}

		if (return_iterator.from_bot_slot == invslot::slotCursor) {
			return_iterator.to_client_slot = invslot::slotCursor;
		} else {
			int16 client_search_general = invslot::GENERAL_BEGIN;
			uint8 client_search_bag = invbag::SLOT_BEGIN;
			bool run_search = true;
			while (run_search) {
				int16 client_test_slot = client->GetInv().FindFreeSlotForTradeItem(return_instance, client_search_general, client_search_bag);
				if (client_test_slot == invslot::SLOT_INVALID) {
					run_search = false;
					continue;
				}

				bool slot_taken = false;
				for (const auto& check_iterator : client_return) {
					if (check_iterator.from_bot_slot == return_iterator.from_bot_slot) {
						continue;
					}

					if (check_iterator.to_client_slot == client_test_slot && client_test_slot != invslot::slotCursor) {
						slot_taken = true;
						break;
					}
				}

				if (slot_taken) {
					if (client_test_slot >= invslot::GENERAL_BEGIN && client_test_slot <= invslot::GENERAL_END) {
						++client_search_general;
						client_search_bag = invbag::SLOT_BEGIN;
					} else {
						client_search_general = InventoryProfile::CalcSlotId(client_test_slot);
						client_search_bag = InventoryProfile::CalcBagIdx(client_test_slot);
						++client_search_bag;
						if (client_search_bag >= invbag::SLOT_COUNT) {
							// incrementing this past legacy::GENERAL_END triggers the (client_test_slot == legacy::SLOT_INVALID) at the beginning of the search loop
							// ideally, this will never occur because we always start fresh with each loop iteration and should receive SLOT_CURSOR as a return value
							++client_search_general;
							client_search_bag = invbag::SLOT_BEGIN;
						}
					}

					continue;
				}

				return_iterator.to_client_slot = client_test_slot;
				run_search = false;
			}
		}

		if (return_iterator.to_client_slot == invslot::SLOT_INVALID) {
			client->Message(Chat::Yellow, "You do not have room to complete this trade, the trade has been cancelled!");
			client->ResetTrade();
			return;
		}
	}

	// Vault the outgoing bot-bound gear before anything moves, so a database
	// failure can still cancel the trade cleanly.  A slot can be listed twice
	// (2H swaps); it is vaulted once.
	{
		std::vector<int16> vaulted_slots;
		for (auto& return_iterator : client_return) {
			if (!return_iterator.to_vault) {
				continue;
			}

			if (std::find(vaulted_slots.begin(), vaulted_slots.end(), return_iterator.from_bot_slot) != vaulted_slots.end()) {
				return_iterator.to_vault = false;
				continue;
			}

			if (!database.botdb.SaveVaultItem(GetBotID(), return_iterator.return_item_instance, return_iterator.vault_id)) {
				for (const auto& undo : client_return) {
					if (undo.vault_id) {
						database.botdb.DeleteVaultItem(GetBotID(), undo.vault_id);
					}
				}

				client->Message(Chat::Yellow, "The bot's vault could not be reached, the trade has been cancelled.");
				client->ResetTrade();
				return;
			}

			vaulted_slots.push_back(return_iterator.from_bot_slot);
		}
	}

	// perform actual trades
	// returns first since clients have trade slots and bots do not
	for (auto& return_iterator : client_return) {
		// TODO: code for stackables

		if (return_iterator.from_bot_slot == invslot::slotCursor) { // failed trade return
			// no movement action required
		} else if (return_iterator.from_bot_slot >= invslot::TRADE_BEGIN && return_iterator.from_bot_slot <= invslot::TRADE_END) { // failed trade returns
			client->PutItemInInventory(return_iterator.to_client_slot, *return_iterator.return_item_instance);
			client->SendItemPacket(return_iterator.to_client_slot, return_iterator.return_item_instance, ItemPacketTrade);
			client->DeleteItemInInventory(return_iterator.from_bot_slot);
		} else { // successful trade returns
			auto return_instance = m_inv.PopItem(return_iterator.from_bot_slot);

			//	// TODO: add logging

			if (!database.botdb.DeleteItemBySlot(GetBotID(), return_iterator.from_bot_slot)) {
				OwnerMessage(
					fmt::format(
						"Failed to delete item by slot from slot {}.",
						return_iterator.from_bot_slot
					).c_str()
				);
			}

			BotRemoveEquipItem(return_iterator.from_bot_slot);

			if (parse->BotHasQuestSub(EVENT_UNEQUIP_ITEM_BOT)) {
				const auto& export_string = fmt::format(
					"{} {}",
					return_iterator.return_item_instance->IsStackable() ? return_iterator.return_item_instance->GetCharges() : 1,
					return_iterator.from_bot_slot
				);

				std::vector<std::any> args = { return_iterator.return_item_instance };

				parse->EventBot(
					EVENT_UNEQUIP_ITEM_BOT,
					this,
					nullptr,
					export_string,
					return_iterator.return_item_instance->GetID(),
					&args
				);
			}

			if (return_instance && return_iterator.to_vault) {
				OwnerMessage(
					fmt::format(
						"I have put {} in my vault.",
						return_instance->GetItem()->Name
					)
				);
			} else if (return_instance) {
				EQ::SayLinkEngine linker;
				linker.SetLinkType(EQ::saylink::SayLinkItemInst);
				linker.SetItemInst(return_instance);
				auto item_link = linker.GenerateLink();

				OwnerMessage(
					fmt::format(
						"I have returned {}.",
						item_link
					)
				);

				ClearOwnerGift(return_instance);
				client->PutItemInInventory(return_iterator.to_client_slot, *return_instance, true);
			}

			InventoryProfile::MarkDirty(return_instance);
		}
		return_iterator.return_item_instance = nullptr;
	}

	// trades can now go in as empty slot inserts
	for (auto& trade_iterator : client_trade) {
		// TODO: code for stackables

		if (!trade_iterator.trade_item_instance) {
			continue;
		}

		MarkOwnerGift(trade_iterator.trade_item_instance);

		if (!database.botdb.SaveItemBySlot(this, trade_iterator.to_bot_slot, trade_iterator.trade_item_instance)) {
			OwnerMessage(
				fmt::format(
					"Failed to save item by slot to slot {}.",
					trade_iterator.to_bot_slot
				).c_str()
			);
		}

		EQ::SayLinkEngine linker;
		linker.SetLinkType(EQ::saylink::SayLinkItemInst);
		linker.SetItemInst(trade_iterator.trade_item_instance);
		auto item_link = linker.GenerateLink();

		OwnerMessage(
			fmt::format(
				"I have accepted {}.",
				item_link
			)
		);

		m_inv.PutItem(trade_iterator.to_bot_slot, *trade_iterator.trade_item_instance);
		BotAddEquipItem(trade_iterator.to_bot_slot, (trade_iterator.trade_item_instance ? trade_iterator.trade_item_instance->GetID() : 0));

		if (parse->BotHasQuestSub(EVENT_EQUIP_ITEM_BOT)) {
			const auto& export_string = fmt::format(
				"{} {}",
				trade_iterator.trade_item_instance->IsStackable() ? trade_iterator.trade_item_instance->GetCharges() : 1,
				trade_iterator.to_bot_slot
			);

			std::vector<std::any> args = { trade_iterator.trade_item_instance };

			parse->EventBot(
				EVENT_EQUIP_ITEM_BOT,
				this,
				nullptr,
				export_string,
				trade_iterator.trade_item_instance->GetID(),
				&args
			);
		}

		trade_iterator.trade_item_instance = nullptr; // actual deletion occurs in client delete below

		client->DeleteItemInInventory(trade_iterator.from_client_slot, 0, (trade_iterator.from_client_slot == EQ::invslot::slotCursor));

		// database currently has unattuned item saved in inventory..it will be attuned on next bot load
		// this prevents unattuned item returns in the mean time (TODO: re-work process)
		if (trade_iterator.to_bot_slot >= invslot::EQUIPMENT_BEGIN && trade_iterator.to_bot_slot <= invslot::EQUIPMENT_END) {
			auto attune_item = m_inv.GetItem(trade_iterator.to_bot_slot);
			if (attune_item && attune_item->GetItem()->Attuneable) {
				attune_item->SetAttuned(true);
			}
		}
	}

	size_t accepted_count = client_trade.size();
	size_t returned_count = client_return.size();

	if (accepted_count) {
		CalcBotStats(client->GetBotOption(Client::booStatsUpdate));
		TacticsQueueGesture(70, 500, client->GetID()); // a bow of thanks (v29c /bow, eqgame.exe 0x4ccc1b)
	}

	if (event_trade.size()) {
		// Get Traded Items

		// Accept Items from Cursor to support bot command ^inventorygive
		if (begin_slot_id == invslot::slotCursor && end_slot_id == invslot::slotCursor) {
			EQ::ItemInstance* insts[1] = { 0 };
			user_inv = client->GetInv();
			insts[0] = user_inv.GetItem(invslot::slotCursor);
			client->DeleteItemInInventory(invslot::slotCursor);

			// copy to be filtered by task updates, null trade slots preserved for quest event arg
			std::vector<EQ::ItemInstance*> items(insts, insts + std::size(insts));

			// Check if EVENT_TRADE accepts any items
			if (parse->BotHasQuestSub(EVENT_TRADE)) {
				std::vector<std::any> item_list(items.begin(), items.end());
				parse->EventBot(EVENT_TRADE, this, client, "", 0, &item_list);
			}

			CalcBotStats(false);

		} else {
			EQ::ItemInstance* insts[8] = { 0 };
			user_inv = client->GetInv();
			for (int i = EQ::invslot::TRADE_BEGIN; i <= EQ::invslot::TRADE_END; ++i) {
				insts[i - EQ::invslot::TRADE_BEGIN] = user_inv.GetItem(i);
				client->DeleteItemInInventory(i);
			}

			// copy to be filtered by task updates, null trade slots preserved for quest event arg
			std::vector<EQ::ItemInstance*> items(insts, insts + std::size(insts));

			// Check if EVENT_TRADE accepts any items
			if (parse->BotHasQuestSub(EVENT_TRADE)) {
				std::vector<std::any> item_list(items.begin(), items.end());
				parse->EventBot(EVENT_TRADE, this, client, "", 0, &item_list);
			}

			CalcBotStats(false);
		}
	}
}

bool Bot::Death(Mob *killer_mob, int64 damage, uint16 spell_id, EQ::skills::SkillType attack_skill, KilledByTypes killed_by, bool is_buff_tic)
{
	// A puller dying out there: the pack after it had our owner on its list
	// too, at no hate, from the tag (Mob::AddToHateList). With us gone that
	// was all that was left, and the three Protectors that killed Fany walked
	// into the raid for Ralban and killed two more (Kael 2026-10-25). Drop it
	// first -- NPC::Death takes us off every list, and after that nothing
	// tells which lists were ours.
	if (IsFDPulling()) {
		std::list<NPC*> npc_list;
		entity_list.GetNPCList(npc_list);
		for (auto* npc : npc_list) {
			if (npc && npc->IsOnHatelist(this)) {
				ForgetOwnerTaggedOnly(npc);
			}
		}
	}

	// While the mob it fell to still has it on its hate list
	bot_epics.OnBotDeath(this);
	bot_events.OnBotDeath(this);

	if (!NPC::Death(killer_mob, damage, spell_id, attack_skill)) {
		return false;
	}

	Mob *my_owner = GetBotOwner();

	if (my_owner && my_owner->IsClient() && my_owner->CastToClient()->GetBotOption(Client::booDeathMarquee)) {
		if (killer_mob) {
			my_owner->CastToClient()->SendMarqueeMessage(Chat::White, 510, 0, 1000, 3000, StringFormat("%s has been slain by %s", GetCleanName(), killer_mob->GetCleanName()));
		} else {
			my_owner->CastToClient()->SendMarqueeMessage(Chat::White, 510, 0, 1000, 3000, StringFormat("%s has been slain", GetCleanName()));
		}
	}

	const auto c = entity_list.GetCorpseByID(GetID());

	if (c) {
		c->Depop();
	}

	LeaveHealRotationMemberPool();

	if (IsFDPulling() && my_owner && my_owner->IsClient()) {
		FDPullReset(my_owner->CastToClient());
	}

	if ((GetPullingFlag() || GetReturningFlag()) && my_owner && my_owner->IsClient()) {
		my_owner->CastToClient()->SetBotPulling(false);
	}

	if (parse->BotHasQuestSub(EVENT_DEATH_COMPLETE)) {
		const auto& export_string = fmt::format(
			"{} {} {} {}",
			killer_mob ? killer_mob->GetID() : 0,
			damage,
			spell_id,
			static_cast<int>(attack_skill)
		);

		parse->EventBot(EVENT_DEATH_COMPLETE, this, killer_mob, export_string, 0);
	}

	// [19.5] Death callout -- BEFORE Zone()/RemoveBot below, not after. The
	// engine emits through entity_list, and a bot already pulled out of it
	// reaches nobody: the line would be built, counted, and delivered to an
	// empty room.
	OnChatDeath(killer_mob);

	// [19.13] And one groupmate who saw it answers. Same placement constraint as
	// OnChatDeath: the group has to still hold this bot for the scope to form.
	playerbot_chat.NotifyGroupDeath(this);

	// Remembered so a groupmate can resurrect us after the fight (bot_tactics.cpp).
	bot_tactics.NoteFallen(m_tactics_key, this);

	Zone();
	entity_list.RemoveBot(GetID());

	return true;
}

void Bot::Damage(Mob *from, int64 damage, uint16 spell_id, EQ::skills::SkillType attack_skill, bool avoidable, int8 buffslot, bool iBuffTic, eSpecialAttacks special) {
	if (!from) {
		return;
	}

	if (spell_id == 0) {
		spell_id = SPELL_UNKNOWN;
	}

	// A raid target's spell on us: learn what it does (bot_tactics.cpp)
	if (IsValidSpell(spell_id) && from->IsNPC()) {
		bot_tactics.ObserveHostileSpell(m_tactics_key, from, spell_id);
	}

	//handle EVENT_ATTACK. Resets after we have not been attacked for 12 seconds
	if (attacked_timer.Check()) {
		if (parse->BotHasQuestSub(EVENT_ATTACK)) {
			LogCombat("Triggering EVENT_ATTACK due to attack by [{}]", from->GetName());

			parse->EventBot(EVENT_ATTACK, this, from, "", 0);
		}
	}

	attacked_timer.Start(CombatEventTimer_expire);
	// if spell is lifetap add hp to the caster
	if (IsValidSpell(spell_id) && IsLifetapSpell(spell_id)) {
		int64 healed = GetActSpellHealing(spell_id, damage);
		LogCombatDetail("Applying lifetap heal of [{}] to [{}]", healed, GetCleanName());
		HealDamage(healed);
		if (from) {
			entity_list.FilteredMessageClose(this, true, RuleI(Range, SpellMessages), Chat::Emote, FilterSocials, "%s beams a smile at %s", GetCleanName(), from->GetCleanName());
		}
	}

	CommonDamage(from, damage, spell_id, attack_skill, avoidable, buffslot, iBuffTic, special);
	if (GetHP() < 0) {
		if (IsCasting())
			InterruptSpell();
		SetAppearance(eaDead);
	}

	SendHPUpdate();
	if (this == from)
		return;

	// Aggro the bot's group members
	if (IsGrouped()) {
		Group *g = GetGroup();
		if (g) {
			for (int i = 0; i < MAX_GROUP_MEMBERS; i++) {
				if (g->members[i] && g->members[i]->IsBot() && from && !g->members[i]->CheckAggro(from) && g->members[i]->IsAttackAllowed(from))
					g->members[i]->AddToHateList(from, 1);
			}
		}
	}
}

//proc chance includes proc bonus
float Bot::GetProcChances(float ProcBonus, uint16 hand) {
	int mydex = GetDEX();
	float ProcChance = 0.0f;
	uint32 weapon_speed = 0;
	switch (hand) {
	case EQ::invslot::slotPrimary:
		weapon_speed = attack_timer.GetDuration();
		break;
	case EQ::invslot::slotSecondary:
		weapon_speed = attack_dw_timer.GetDuration();
		break;
	case EQ::invslot::slotRange:
		weapon_speed = ranged_timer.GetDuration();
		break;
	}

	if (weapon_speed < RuleI(Combat, MinHastedDelay))
		weapon_speed = RuleI(Combat, MinHastedDelay);

	if (RuleB(Combat, AdjustProcPerMinute)) {
		ProcChance = (static_cast<float>(weapon_speed) * RuleR(Combat, AvgProcsPerMinute) / 60000.0f);
		ProcBonus += static_cast<float>(mydex) * RuleR(Combat, ProcPerMinDexContrib);
		ProcChance += (ProcChance * ProcBonus / 100.0f);
	} else {
		ProcChance = (RuleR(Combat, BaseProcChance) + static_cast<float>(mydex) / RuleR(Combat, ProcDexDivideBy));
		ProcChance += (ProcChance * ProcBonus / 100.0f);
	}

	LogCombat("Proc chance [{}] ([{}] from bonuses)", ProcChance, ProcBonus);
	return ProcChance;
}

int Bot::GetHandToHandDamage(void) {
	if (RuleB(Combat, UseRevampHandToHand)) {
		// everyone uses this in the revamp!
		int skill = GetSkill(EQ::skills::SkillHandtoHand);
		int epic = 0;
		if (CastToNPC()->GetEquippedItemFromTextureSlot(EQ::textures::armorHands) == 10652 && GetLevel() > 46)
			epic = 280;
		if (epic > skill)
			skill = epic;
		return skill / 15 + 3;
	}

	static uint8 mnk_dmg[] = {99,
				4, 4, 4, 4, 5, 5, 5, 5, 5, 6,		   // 1-10
				6, 6, 6, 6, 7, 7, 7, 7, 7, 8,		   // 11-20
				8, 8, 8, 8, 9, 9, 9, 9, 9, 10,		  // 21-30
				10, 10, 10, 10, 11, 11, 11, 11, 11, 12, // 31-40
				12, 12, 12, 12, 13, 13, 13, 13, 13, 14, // 41-50
				14, 14, 14, 14, 14, 14, 14, 14, 14, 14, // 51-60
				14, 14};								// 61-62
	static uint8 bst_dmg[] = {99,
				4, 4, 4, 4, 4, 5, 5, 5, 5, 5,		// 1-10
				5, 6, 6, 6, 6, 6, 6, 7, 7, 7,		// 11-20
				7, 7, 7, 8, 8, 8, 8, 8, 8, 9,		// 21-30
				9, 9, 9, 9, 9, 10, 10, 10, 10, 10,   // 31-40
				10, 11, 11, 11, 11, 11, 11, 12, 12}; // 41-49
	if (GetClass() == Class::Monk) {
		if (CastToNPC()->GetEquippedItemFromTextureSlot(EQ::textures::armorHands) == 10652 && GetLevel() > 50)
			return 9;
		if (level > 62)
			return 15;
		return mnk_dmg[level];
	} else if (GetClass() == Class::Beastlord) {
		if (level > 49)
			return 13;
		return bst_dmg[level];
	}
	return 2;
}

bool Bot::TryFinishingBlow(Mob *defender, int64 &damage)
{
	if (!defender)
		return false;

	if (aabonuses.FinishingBlow[1] && !defender->IsClient() && defender->GetHPRatio() < 10) {
		int chance = aabonuses.FinishingBlow[0];
		int fb_damage = aabonuses.FinishingBlow[1];
		int levelreq = aabonuses.FinishingBlowLvl[0];
		if (defender->GetLevel() <= levelreq && (chance >= zone->random.Int(1, 1000))) {
			LogCombat("Landed a finishing blow: levelreq at [{}] other level [{}]",
				levelreq, defender->GetLevel());
			entity_list.MessageCloseString(this, false, 200, Chat::MeleeCrit, FINISHING_BLOW, GetName());
			damage = fb_damage;
			return true;
		} else {
			LogCombat("failed a finishing blow: levelreq at [{}] other level [{}]",
				levelreq, defender->GetLevel());
			return false;
		}
	}
	return false;
}

void Bot::DoRiposte(Mob* defender) {
	LogCombatDetail("Preforming a riposte");
	if (!defender)
		return;

	defender->Attack(this, EQ::invslot::slotPrimary, true);
	int32 DoubleRipChance = (defender->GetAABonuses().GiveDoubleRiposte[0] + defender->GetSpellBonuses().GiveDoubleRiposte[0] + defender->GetItemBonuses().GiveDoubleRiposte[0]);
	if (DoubleRipChance && (DoubleRipChance >= zone->random.Int(0, 100))) {
		LogCombatDetail("Preforming a double riposte ([{}] percent chance)", DoubleRipChance);
		defender->Attack(this, EQ::invslot::slotPrimary, true);
	}

	DoubleRipChance = defender->GetAABonuses().GiveDoubleRiposte[1];
	if (DoubleRipChance && (DoubleRipChance >= zone->random.Int(0, 100))) {
		if (defender->GetClass() == Class::Monk)
			defender->MonkSpecialAttack(this, defender->GetAABonuses().GiveDoubleRiposte[2]);
		else if (defender->IsBot())
			defender->CastToClient()->DoClassAttacks(this,defender->GetAABonuses().GiveDoubleRiposte[2], true);
	}
}

int Bot::GetBaseSkillDamage(EQ::skills::SkillType skill, Mob *target)
{
	int base = EQ::skills::GetBaseDamage(skill);
	auto skill_level = GetSkill(skill);
	switch (skill) {
	case EQ::skills::SkillFrenzy:
		if (GetBotItem(EQ::invslot::slotPrimary)) {
			if (GetLevel() > 15)
				base += GetLevel() - 15;
			if (base > 23)
				base = 23;
			if (GetLevel() > 50)
				base += 2;
			if (GetLevel() > 54)
				base++;
			if (GetLevel() > 59)
				base++;
		}
		return base;
	case EQ::skills::SkillBackstab: {
		float skill_bonus = static_cast<float>(skill_level) * 0.02f;
		auto inst = GetBotItem(EQ::invslot::slotPrimary);
		if (inst && inst->GetItem() && inst->GetItem()->ItemType == EQ::item::ItemType1HPiercing) {
			base = inst->GetItemBackstabDamage(true);
			if (!inst->GetItemBackstabDamage())
				base += inst->GetItemWeaponDamage(true);
			if (target) {
				if (inst->GetItemElementalFlag(true) && inst->GetItemElementalDamage(true))
					base += target->ResistElementalWeaponDmg(inst);
				if (inst->GetItemBaneDamageBody(true) || inst->GetItemBaneDamageRace(true))
					base += target->CheckBaneDamage(inst);
			}
		}
		return static_cast<int>(static_cast<float>(base) * (skill_bonus + 2.0f));
	}
	default:
		// Kicks, bash and monk strikes: the same values as a player
		return Mob::GetBaseSkillDamage(skill, target);
	}
}

void Bot::DoSpecialAttackDamage(Mob *who, EQ::skills::SkillType skill, int32 max_damage, int32 min_damage, int32 hate_override, int ReuseTime, bool HitChance) {
	int32 hate = max_damage;
	if (hate_override > -1)
		hate = hate_override;

	if (skill == EQ::skills::SkillBash) {
		const EQ::ItemInstance* inst = GetBotItem(EQ::invslot::slotSecondary);
		const EQ::ItemData* botweapon = nullptr;
		if (inst)
			botweapon = inst->GetItem();

		if (botweapon) {
			if (botweapon->ItemType == EQ::item::ItemTypeShield)
				hate += botweapon->AC;

			hate = (hate * (100 + GetSpellFuriousBash(botweapon->Focus.Effect)) / 100);
		}
	}

	DamageHitInfo my_hit;
	my_hit.base_damage = max_damage;
	my_hit.min_damage = min_damage;
	my_hit.damage_done = 1;

	my_hit.skill = skill;
	my_hit.offense = offense(my_hit.skill);
	my_hit.tohit = GetTotalToHit(my_hit.skill, 0);
	my_hit.hand = EQ::invslot::slotPrimary;

	if (skill == EQ::skills::SkillThrowing || skill == EQ::skills::SkillArchery)
		my_hit.hand = EQ::invslot::slotRange;

	DoAttack(who, my_hit);

	who->AddToHateList(this, hate);

	who->Damage(this, my_hit.damage_done, SPELL_UNKNOWN, skill, false);

	if (!GetTarget() || HasDied())
		return;

	if (my_hit.damage_done > 0)
		CheckNumHitsRemaining(NumHit::OutgoingHitSuccess);

	if (HasSkillProcs())
		TrySkillProc(who, skill, (ReuseTime * 1000));

	if (my_hit.damage_done > 0 && HasSkillProcSuccess())
		TrySkillProc(who, skill, (ReuseTime * 1000), true);
}

void Bot::TryBackstab(Mob *other, int ReuseTime) {
	if (!other)
		return;

	bool bIsBehind = false;
	bool bCanFrontalBS = false;
	const EQ::ItemInstance* inst = GetBotItem(EQ::invslot::slotPrimary);
	const EQ::ItemData* botpiercer = nullptr;
	if (inst)
		botpiercer = inst->GetItem();

	if (!botpiercer || (botpiercer->ItemType != EQ::item::ItemType1HPiercing)) {
		BotGroupSay(this, "I can't backstab with this weapon!");
		return;
	}

	int tripleChance = (itembonuses.TripleBackstab + spellbonuses.TripleBackstab + aabonuses.TripleBackstab);
	if (BehindMob(other, GetX(), GetY()))
		bIsBehind = true;
	else {
		int FrontalBSChance = (itembonuses.FrontalBackstabChance + spellbonuses.FrontalBackstabChance + aabonuses.FrontalBackstabChance);
		if (FrontalBSChance && (FrontalBSChance > zone->random.Int(0, 100)))
			bCanFrontalBS = true;
	}

	//
	// Always Frontbackstab for rogue bots
	// Remove this once bots are able to position themselves at the back of the mob
	// bCanFrontalBS = true;
	//
	//
	if (bIsBehind || bCanFrontalBS) {
		int chance = (10 + (GetDEX() / 10) + (itembonuses.HeroicDEX / 10));
		if (level >= 60 && other->GetLevel() <= 45 && !other->CastToNPC()->IsEngaged() && other->GetHP()<= 32000 && other->IsNPC() && zone->random.Real(0, 99) < chance) {
			entity_list.MessageCloseString(this, false, 200, Chat::MeleeCrit, ASSASSINATES, GetName());
			RogueAssassinate(other);
		} else {
			RogueBackstab(other);
			if (level > 54) {
				float DoubleAttackProbability = ((GetSkill(EQ::skills::SkillDoubleAttack) + GetLevel()) / 500.0f);
				if (zone->random.Real(0, 1) < DoubleAttackProbability) {
					if (other->GetHP() > 0)
						RogueBackstab(other,false,ReuseTime);
					if (RuleB(Bots, RoguesCanTripleBackstab))
					{
						if (tripleChance && other->GetHP() > 0 && tripleChance > zone->random.Int(0, 100))
							RogueBackstab(other, false, ReuseTime);
					}
				}
			}
		}
	} else if (aabonuses.FrontalBackstabMinDmg || itembonuses.FrontalBackstabMinDmg || spellbonuses.FrontalBackstabMinDmg) {
		m_specialattacks = eSpecialAttacks::ChaoticStab;
		RogueBackstab(other, true);
		m_specialattacks = eSpecialAttacks::None;
	}
	else
		Attack(other, EQ::invslot::slotPrimary);
}

void Bot::RogueBackstab(Mob *other, bool min_damage, int ReuseTime)
{
	if (!other)
		return;

	EQ::ItemInstance *botweaponInst = GetBotItem(EQ::invslot::slotPrimary);
	if (botweaponInst) {
		if (!GetWeaponDamage(other, botweaponInst))
			return;
	} else if (!GetWeaponDamage(other, (const EQ::ItemData *)nullptr)) {
		return;
	}

	int64 hate = 0;

	int base_damage = GetBaseSkillDamage(EQ::skills::SkillBackstab, other);
	hate = base_damage;

	DoSpecialAttackDamage(other, EQ::skills::SkillBackstab, base_damage, 0, hate, ReuseTime);
	DoAnim(anim1HPiercing);
}

void Bot::RogueAssassinate(Mob* other) {
	EQ::ItemInstance* botweaponInst = GetBotItem(EQ::invslot::slotPrimary);
	if (botweaponInst) {
		if (GetWeaponDamage(other, botweaponInst))
			other->Damage(this, 32000, SPELL_UNKNOWN, EQ::skills::SkillBackstab);
		else
			other->Damage(this, -5, SPELL_UNKNOWN, EQ::skills::SkillBackstab);
	}

	DoAnim(anim1HPiercing);
}

void Bot::DoClassAttacks(Mob *target, bool IsRiposte) {
	if (!target || spellend_timer.Enabled() || IsFeared() || IsStunned() || IsMezzed() || DivineAura() || GetHP() < 0 || !IsAttackAllowed(target))
		return;

	bool taunt_time = taunt_timer.Check();
	bool ca_time = classattack_timer.Check(false);
	bool ma_time = monkattack_timer.Check(false);
	bool ka_time = knightattack_timer.Check(false);

	if (taunt_time) {

		// Bots without this skill shouldn't be 'checking' on this timer..let's just disable it and avoid the extra IsAttackAllowed() checks
		// Note: this is done here instead of NPC::ctor() because taunt skill can be acquired during level ups (the timer is re-enabled in CalcBotStats())
		if (!GetSkill(EQ::skills::SkillTaunt)) {

			taunt_timer.Disable();
			return;
		}

		if (!IsAttackAllowed(target)) {
			return;
		}
	}

	if ((ca_time || ma_time || ka_time) && !IsAttackAllowed(target)) {
		return;
	}

	if (ka_time) {

		// Harm Touch and Lay on Hands are 72-minute abilities for a player
		// (pTimerHarmTouch / pTimerLayHands, persisted).  knightattack_timer is
		// an NPC Timer, armed 1 s after every spawn and never saved, so a bot had
		// a fresh one at every zone-in, camp or ^spawn.  The reuse now lives in a
		// per-bot data bucket that expires on the wall clock (bot_timers would
		// not do: they store Timer::GetCurrentTime(), which is each zone
		// process's own uptime).  While it runs, look again in a minute.
		static constexpr const char* kKnightReuseBucket = "era_knight_ability_reuse";

		switch (GetClass()) {
			case Class::ShadowKnight: {
				if (!GetBucket(kKnightReuseBucket).empty()) {
					knightattack_timer.Start(60000);
					break;
				}
				// Not wasted on a mob immune to magic, tanking it or not.
				if (target->GetSpecialAbility(SpecialAbility::MagicImmunity)) {
					knightattack_timer.Start(2000);
					break;
				}
				// The player's Harm Touch (88: magic, resist adjust -200), not the
				// NPC one (929, resist adjust -300), which no mob ever resisted.
				if (CastSpell(SPELL_HARM_TOUCH, target->GetID())) {
					SetBucket(kKnightReuseBucket, "1", std::to_string(HarmTouchReuseTime));
					knightattack_timer.Start(HarmTouchReuseTime * 1000);
				} else {
					knightattack_timer.Start(2000);
				}

				break;
			}
			case Class::Paladin: {
				if (GetHPRatio() >= 20) {
					knightattack_timer.Start(2000);
				}
				else if (!GetBucket(kKnightReuseBucket).empty()) {
					knightattack_timer.Start(60000);
				}
				else if (CastSpell(SPELL_LAY_ON_HANDS, GetID())) {
					SetBucket(kKnightReuseBucket, "1", std::to_string(LayOnHandsReuseTime));
					knightattack_timer.Start(LayOnHandsReuseTime * 1000);
				}
				else {
					knightattack_timer.Start(2000);
				}

				break;
			}
			default: {
				break;
			}
		}
	}

	if (taunting && target->IsNPC() && taunt_time) {
		if (GetTarget() && GetTarget()->GetHateTop() && GetTarget()->GetHateTop() != this) {
			if (GetTarget()->IsPlayerBotNPC()) {
				BotGroupSay(this, "Taunting %s", target->playerbot_temp_name);
			}
			else {
				BotGroupSay(this, "Taunting %s", target->GetCleanName());
			}
			// Test : Warrior Bots are Masters of Roast
			if(GetClass() == Class::Warrior && IsTaunting())
			{
				Taunt(target->CastToNPC(), true, 100, false, 50000);
				Shout("Come on, hit me your spineless goblin !");
			}
			else
				Taunt(target->CastToNPC(), false);

			// The warrior roast above keeps its 5 s timer; any other class's
			// taunt uses the v29c 6 s (Bots:EraAbilityReuse)
			const uint32 taunt_era_ms = (GetClass() == Class::Warrior) ? 0 : GetEraAbilityReuseMs(EQ::skills::SkillTaunt);
			taunt_timer.Start(taunt_era_ms ? taunt_era_ms : TauntReuseTime * 1000);
		}
	}

	if (ma_time) {
		if (GetLevel() >= 10 && GetLevel() <= 19) // Use this to keep Tiger Claw on its own separate level-range and not as another attack
		{
			switch (GetClass()) {
			case Class::Monk: {
				int reuse = (MonkSpecialAttack(target, EQ::skills::SkillTigerClaw) - 1);

				// Live AA - Technique of Master Wu
				int wuchance = itembonuses.DoubleSpecialAttack + spellbonuses.DoubleSpecialAttack + aabonuses.DoubleSpecialAttack;

				if (wuchance) {
					const int MonkSPA[5] = {
						EQ::skills::SkillFlyingKick,
						EQ::skills::SkillDragonPunch,
						EQ::skills::SkillEagleStrike,
						EQ::skills::SkillTigerClaw,
						EQ::skills::SkillRoundKick
					};
					int extra = 0;
					// always 1/4 of the double attack chance, 25% at rank 5 (100/4)
					while (wuchance > 0) {
						if (zone->random.Roll(wuchance)) {
							++extra;
						}
						else {
							break;
						}
						wuchance /= 4;
					}

					Mob* bo = GetBotOwner();
					if (bo && bo->IsClient() && bo->CastToClient()->GetBotOption(Client::booMonkWuMessage)) {

						bo->Message(
							GENERIC_EMOTE,
							"The spirit of Master Wu fills %s!  %s gains %d additional attack(s).",
							GetCleanName(),
							GetCleanName(),
							extra
						);
					}

					auto classic = RuleB(Combat, ClassicMasterWu);
					while (extra) {
						MonkSpecialAttack(GetTarget(), (classic ? MonkSPA[zone->random.Int(0, 4)] : EQ::skills::SkillTigerClaw));
						--extra;
					}
				}

				if (const uint32 era_ms = GetEraAbilityReuseMs(EQ::skills::SkillTigerClaw)) {
					monkattack_timer.Start(era_ms);
				} else {
					float HasteModifier = (GetHaste() * 0.01f);
					monkattack_timer.Start((reuse * 1000) / HasteModifier);
				}

				break;
			}
			default:
				break;;
			}
		}
	}

	if (!ca_time) {
		return;
	}

	float HasteModifier = (GetHaste() * 0.01f);
	uint16 skill_to_use = -1;
	int bot_level = GetLevel();
	int reuse = (TauntReuseTime * 1000); // Same as Bash and Kick
	bool did_attack = false;
	switch (GetClass()) {
		case Class::Warrior:
			// Used to fall through to the ranger case below, which overwrote
			// the choice: warrior bots never bashed.
			skill_to_use = EQ::skills::SkillKick;
			if (bot_level >= RuleI(Combat, NPCBashKickLevel)) {
				bool canBash = false;
				if ((GetRace() == OGRE || GetRace() == TROLL || GetRace() == BARBARIAN) || (m_inv.GetItem(EQ::invslot::slotSecondary) && m_inv.GetItem(EQ::invslot::slotSecondary)->GetItem()->ItemType == EQ::item::ItemTypeShield) || (m_inv.GetItem(EQ::invslot::slotPrimary) && m_inv.GetItem(EQ::invslot::slotPrimary)->GetItem()->IsType2HWeapon() && GetAA(aa2HandBash) >= 1))
					canBash = true;

				if (!canBash || zone->random.Int(0, 100) > 25)
					skill_to_use = EQ::skills::SkillKick;
				else
					skill_to_use = EQ::skills::SkillBash;
			}
			break;
		case Class::Ranger:
		case Class::Beastlord:
			skill_to_use = EQ::skills::SkillKick;
			break;
		case Class::Berserker:
			skill_to_use = EQ::skills::SkillFrenzy;
			break;
		case Class::Cleric:
		case Class::ShadowKnight:
		case Class::Paladin:
			if (bot_level >= RuleI(Combat, NPCBashKickLevel)) {
				if ((GetRace() == OGRE || GetRace() == TROLL || GetRace() == BARBARIAN) || (m_inv.GetItem(EQ::invslot::slotSecondary) && m_inv.GetItem(EQ::invslot::slotSecondary)->GetItem()->ItemType == EQ::item::ItemTypeShield) || (m_inv.GetItem(EQ::invslot::slotPrimary) && m_inv.GetItem(EQ::invslot::slotPrimary)->GetItem()->IsType2HWeapon() && GetAA(aa2HandBash) >= 1))
					skill_to_use = EQ::skills::SkillBash;
			}
			break;
		case Class::Monk:
			if (GetLevel() >= 30) {
				skill_to_use = EQ::skills::SkillFlyingKick;
			}
			else if (GetLevel() >= 25) {
				skill_to_use = EQ::skills::SkillDragonPunch;
			}
			else if (GetLevel() >= 20) {
				skill_to_use = EQ::skills::SkillEagleStrike;
			}
			else if (GetLevel() >= 10)
			{
				skill_to_use = EQ::skills::SkillTigerClaw;
			}
			else if (GetLevel() >= 5) {
				skill_to_use = EQ::skills::SkillRoundKick;
			}
			else {
				skill_to_use = EQ::skills::SkillKick;
			}

			break;
		case Class::Rogue:
			skill_to_use = EQ::skills::SkillBackstab;
			break;
	}

	int64 dmg = GetBaseSkillDamage(static_cast<EQ::skills::SkillType>(skill_to_use), GetTarget());

	if (skill_to_use == EQ::skills::SkillBash) {
		if (target != this) {
			DoAnim(animTailRake);
			if (GetWeaponDamage(target, GetBotItem(EQ::invslot::slotSecondary)) <= 0 && GetWeaponDamage(target, GetBotItem(EQ::invslot::slotShoulders)) <= 0)
				dmg = DMG_INVULNERABLE;

			DoSpecialAttackDamage(target, EQ::skills::SkillBash, dmg, 0, -1, reuse);
			did_attack = true;
		}
	}

	if (skill_to_use == EQ::skills::SkillFrenzy) {
		int AtkRounds = 3;
		DoAnim(anim2HSlashing);

		reuse = (FrenzyReuseTime * 1000);
		did_attack = true;
		while(AtkRounds > 0) {
			if (GetTarget() && (AtkRounds == 1 || zone->random.Int(0, 100) < 75)) {
				DoSpecialAttackDamage(GetTarget(), EQ::skills::SkillFrenzy, dmg, 0, dmg, reuse, true);
			}

			AtkRounds--;
		}
	}

	if (skill_to_use == EQ::skills::SkillKick) {
		if (target != this) {
			DoAnim(animKick);
			if (GetWeaponDamage(target, GetBotItem(EQ::invslot::slotFeet)) <= 0)
				dmg = DMG_INVULNERABLE;

			DoSpecialAttackDamage(target, EQ::skills::SkillKick, dmg, 0, -1, reuse);
			did_attack = true;
		}
	}

	if (
		skill_to_use == EQ::skills::SkillFlyingKick ||
		skill_to_use == EQ::skills::SkillDragonPunch ||
		skill_to_use == EQ::skills::SkillEagleStrike ||
		skill_to_use == EQ::skills::SkillRoundKick
	) {
		reuse = (MonkSpecialAttack(target, skill_to_use) - 1);

		// Live AA - Technique of Master Wu
		int wuchance = itembonuses.DoubleSpecialAttack + spellbonuses.DoubleSpecialAttack + aabonuses.DoubleSpecialAttack;

		if (wuchance) {
			const int MonkSPA[5] = {
				EQ::skills::SkillFlyingKick,
				EQ::skills::SkillDragonPunch,
				EQ::skills::SkillEagleStrike,
				EQ::skills::SkillTigerClaw,
				EQ::skills::SkillRoundKick
			};
			int extra = 0;
			// always 1/4 of the double attack chance, 25% at rank 5 (100/4)
			while (wuchance > 0) {
				if (zone->random.Roll(wuchance)) {
					++extra;
				}
				else {
					break;
				}
				wuchance /= 4;
			}

			Mob* bo = GetBotOwner();
			if (bo && bo->IsClient() && bo->CastToClient()->GetBotOption(Client::booMonkWuMessage)) {

				bo->Message(
					GENERIC_EMOTE,
					"The spirit of Master Wu fills %s!  %s gains %d additional attack(s).",
					GetCleanName(),
					GetCleanName(),
					extra
				);
			}

			auto classic = RuleB(Combat, ClassicMasterWu);
			while (extra) {
				MonkSpecialAttack(GetTarget(), (classic ? MonkSPA[zone->random.Int(0, 4)] : skill_to_use));
				--extra;
			}
		}
		reuse *= 1000;
		did_attack = true;
	}

	if (skill_to_use == EQ::skills::SkillBackstab) {
		reuse = (BackstabReuseTime * 1000);
		did_attack = true;
		if (IsRiposte)
			reuse = 0;

		TryBackstab(target,reuse);
	}

	// The v29c reuse of the ability that fired (Bots:EraAbilityReuse), hasted
	// the way the client hastes a player's: its shared ability gate (eqgame.exe
	// 0x4b30f3) passes the reuse through 0x4b2b65, which divides it by the summed
	// attack-speed effect (SE 11) x 0.01 when there is one — GetHaste() here,
	// 100 + haste, below 100 when slowed.  A pass that fired nothing, Frenzy (no
	// v29c value) and the riposte backstab (reuse 0) keep the legacy timer.
	uint32 era_ms = 0;
	if (did_attack && !(IsRiposte && skill_to_use == EQ::skills::SkillBackstab)) {
		era_ms = GetEraAbilityReuseMs(static_cast<EQ::skills::SkillType>(skill_to_use));
		const int haste = GetHaste();
		if (era_ms && haste > 0) {
			era_ms = static_cast<uint32>(static_cast<uint64>(era_ms) * 100 / haste);
		}
	}

	if (era_ms) {
		classattack_timer.Start(era_ms);
	} else {
		classattack_timer.Start(reuse / HasteModifier);
	}
}

// eqgame.exe 0x4825b5 builds the skill records; field +0x20 is each skill's
// reuse in ms, which the client runs itself for a player and shortens by
// haste (0x4b2b65; the caller applies that). Bots run server-side, so they
// get the same numbers here. Slam is not a v29c skill: an ogre, troll or barbarian slam is a
// bash. Frenzy (a Berserker skill, past v29c) has no entry.
uint32 Bot::GetEraAbilityReuseMs(EQ::skills::SkillType skill)
{
	if (!RuleB(Bots, EraAbilityReuse)) {
		return 0;
	}

	switch (skill) {
		case EQ::skills::SkillKick:
		case EQ::skills::SkillBash:
			return 8000;
		case EQ::skills::SkillRoundKick:
		case EQ::skills::SkillFlyingKick:
			return 8500;
		case EQ::skills::SkillTigerClaw:
			return 5500;
		case EQ::skills::SkillEagleStrike:
			return 6000;
		case EQ::skills::SkillDragonPunch:
			return 6200;
		case EQ::skills::SkillBackstab:
		case EQ::skills::SkillDisarm:
		case EQ::skills::SkillIntimidation:
			return 10000;
		case EQ::skills::SkillBerserking:
			return 7500;
		case EQ::skills::SkillTaunt:
			return 6000;
		default:
			return 0;
	}
}

void Bot::MakePet(uint16 spell_id, const char* pettype, const char *petname) {
	Mob::MakePet(spell_id, pettype, petname);
}

void Bot::AI_Stop() {
	NPC::AI_Stop();
	Mob::AI_Stop();
}

FACTION_VALUE Bot::GetReverseFactionCon(Mob* iOther) {
	if (iOther->IsBot())
		return FACTION_ALLY;

	return NPC::GetReverseFactionCon(iOther);
}

Mob* Bot::GetOwnerOrSelf() {
	Mob* Result = nullptr;
	if (GetBotOwner())
		Result = GetBotOwner();
	else
		Result = this;

	return Result;
}

Mob* Bot::GetOwner() {
	Mob* Result = nullptr;
	Result = GetBotOwner();
	if (!Result)
		SetBotOwner(0);

	return Result;
}

bool Bot::IsBotAttackAllowed(Mob* attacker, Mob* target, bool& hasRuleDefined) {
	bool Result = false;
	if (attacker && target) {
		if (attacker == target) {
			hasRuleDefined = true;
			Result = false;
		} else if (attacker->IsClient() && target->IsBot() && attacker->CastToClient()->GetPVP() && target->CastToBot()->GetBotOwner() && target->CastToBot()->GetBotOwner()->CastToClient()->GetPVP()) {
			hasRuleDefined = true;
			Result = true;
		} else if (attacker->IsClient() && target->IsBot()) {
			hasRuleDefined = true;
			Result = false;
		} else if (attacker->IsBot() && target->IsNPC()) {
			hasRuleDefined = true;
			Result = true;
		} else if (attacker->IsBot() && !target->IsNPC()) {
			hasRuleDefined = true;
			Result = false;
		} else if (attacker->IsPet() && attacker->IsFamiliar()) {
			hasRuleDefined = true;
			Result = false;
		} else if (attacker->IsBot() && attacker->CastToBot()->GetBotOwner() && attacker->CastToBot()->GetBotOwner()->CastToClient()->GetPVP()) {
			if (target->IsBot() && target->GetOwner() && target->GetOwner()->CastToClient()->GetPVP()) {
				hasRuleDefined = true;
				if (target->GetOwner() == attacker->GetOwner())
					Result = false;
				else
					Result = true;
			} else if (target->IsClient() && target->CastToClient()->GetPVP()) {
				hasRuleDefined = true;
				if (target == attacker->GetOwner())
					Result = false;
				else
					Result = true;
			} else if (target->IsNPC()) {
				hasRuleDefined = true;
				Result = true;
			} else if (!target->IsNPC()) {
				hasRuleDefined = true;
				Result = false;
			}
		}
	}
	return Result;
}

void Bot::EquipBot() {
	GetBotItems(m_inv);
	const EQ::ItemInstance* inst = nullptr;
	const EQ::ItemData* item = nullptr;
	for (int slot_id = EQ::invslot::EQUIPMENT_BEGIN; slot_id <= EQ::invslot::EQUIPMENT_END; ++slot_id) {
		inst = GetBotItem(slot_id);
		if (inst) {
			item = inst->GetItem();
			BotTradeAddItem(inst, slot_id, false);
		}
	}
	UpdateEquipmentLight();
}

void Bot::BotOrderCampAll(Client* c, uint8 class_id) {
	if (c) {
		const auto& l = entity_list.GetBotsByBotOwnerCharacterID(c->CharacterID());
		for (const auto& b : l) {
			if (!class_id || b->GetClass() == class_id) {
				b->Camp(true);
			}
		}
	}
}

void Bot::ProcessBotOwnerRefDelete(Mob* botOwner) {
	if (botOwner && botOwner->IsClient()) {
		std::list<Bot*> BotList = entity_list.GetBotsByBotOwnerCharacterID(botOwner->CastToClient()->CharacterID());
		if (!BotList.empty()) {
			for (std::list<Bot*>::iterator botListItr = BotList.begin(); botListItr != BotList.end(); ++botListItr) {
				Bot* tempBot = *botListItr;
				// Holding camp for this (dead) owner: already detached, stays.
				if (tempBot && tempBot->IsHoldingForOwner()) {
					continue;
				}
				if (tempBot) {
					tempBot->SetTarget(nullptr);
					tempBot->SetBotOwner(nullptr);
					tempBot->Zone();
				}
			}
		}
	}
}

int64 Bot::CalcMaxMana()
{
	if (IsIntelligenceCasterClass() || IsWisdomCasterClass()) {
		max_mana = GetEraMaxMana(
			GenerateBaseManaPoints(),
			itembonuses.Mana + spellbonuses.Mana + aabonuses.Mana
		) + GroupLeadershipAAManaEnhancement();
		max_mana += itembonuses.heroic_max_mana;
	} else {
		max_mana = 0;
	}

	if (current_mana > max_mana) {
		current_mana = max_mana;
	} else if (max_mana < 0) {
		max_mana = 0;
	}

	return max_mana;
}

void Bot::SetAttackTimer() {
	float haste_mod = (GetHaste() * 0.01f);
	attack_timer.SetAtTrigger(4000, true);
	Timer* TimerToUse = nullptr;
	const EQ::ItemData* PrimaryWeapon = nullptr;
	for (int i = EQ::invslot::slotRange; i <= EQ::invslot::slotSecondary; i++) {
		if (i == EQ::invslot::slotPrimary)
			TimerToUse = &attack_timer;
		else if (i == EQ::invslot::slotRange)
			TimerToUse = &ranged_timer;
		else if (i == EQ::invslot::slotSecondary)
			TimerToUse = &attack_dw_timer;
		else
			continue;

		const EQ::ItemData* ItemToUse = nullptr;
		EQ::ItemInstance* ci = GetBotItem(i);
		if (ci)
			ItemToUse = ci->GetItem();

		if (i == EQ::invslot::slotSecondary) {
			if (PrimaryWeapon != nullptr) {
				if (PrimaryWeapon->IsClassCommon() && PrimaryWeapon->IsType2HWeapon()) {
					attack_dw_timer.Disable();
					continue;
				}
			}

			if (!GetSkill(EQ::skills::SkillDualWield)) {
				attack_dw_timer.Disable();
				continue;
			}
		}

		if (ItemToUse != nullptr) {
			if (!ItemToUse->IsClassCommon() || ItemToUse->Damage == 0 || ItemToUse->Delay == 0 || ((ItemToUse->ItemType > EQ::item::ItemTypeLargeThrowing) && (ItemToUse->ItemType != EQ::item::ItemTypeMartial) && (ItemToUse->ItemType != EQ::item::ItemType2HPiercing)))
				ItemToUse = nullptr;
		}

		int hhe = (itembonuses.HundredHands + spellbonuses.HundredHands);
		int speed = 0;
		int delay = 36;
		if (ItemToUse == nullptr) {
			delay = GetHandToHandDelay();
		} else {
			delay = ItemToUse->Delay;
		}

		speed = (RuleB(Spells, Jun182014HundredHandsRevamp) ? static_cast<int>(((delay / haste_mod) + ((hhe / 1000.0f) * (delay / haste_mod))) * 100) : static_cast<int>(((delay / haste_mod) + ((hhe / 100.0f) * delay)) * 100));
		TimerToUse->SetAtTrigger(std::max(RuleI(Combat, MinHastedDelay), speed), true, true);

		if (i == EQ::invslot::slotPrimary)
			PrimaryWeapon = ItemToUse;
	}
}

int32 Bot::GetActSpellDuration(uint16 spell_id, int32 duration) {
	int increase = 100;
	increase += GetFocusEffect(focusSpellDuration, spell_id);
	int64 tic_inc = 0;
	tic_inc = GetFocusEffect(focusSpellDurByTic, spell_id);

	if (IsBeneficialSpell(spell_id)) {
		switch (GetAA(aaSpellCastingReinforcement)) {
			case 1:
				increase += 5;
				break;
			case 2:
				increase += 15;
				break;
			case 3:
				increase += 30;
				if (GetAA(aaSpellCastingReinforcementMastery) == 1)
					increase += 20;

				break;
		}

		if (GetAA(aaSpellCastingReinforcementMastery))
			increase += 20;
	}

	if (IsMesmerizeSpell(spell_id))
		tic_inc += GetAA(aaMesmerizationMastery);

	return (((duration * increase) / 100) + tic_inc);
}

float Bot::GetAOERange(uint16 spell_id) {
	float range;
	range = spells[spell_id].aoe_range;
	if (range == 0)
		range = spells[spell_id].range;

	if (range == 0)
		range = 10;

	if (IsBardSong(spell_id) && IsBeneficialSpell(spell_id)) {
		float song_bonus = (aabonuses.SongRange + spellbonuses.SongRange + itembonuses.SongRange);
		range += (range * song_bonus / 100.0f);
	}
	range = GetActSpellRange(spell_id, range);
	return range;
}

bool Bot::SpellEffect(Mob* caster, uint16 spell_id, float partial) {
	bool Result = false;
	Result = Mob::SpellEffect(caster, spell_id, partial);
	if (IsGrouped()) {
		Group *g = GetGroup();
		if (g) {
			EQApplicationPacket hp_app;
			CreateHPPacket(&hp_app);
			for (int i = 0; i < MAX_GROUP_MEMBERS; i++) {
				if (g->members[i] && g->members[i]->IsClient())
					g->members[i]->CastToClient()->QueuePacket(&hp_app);
			}
		}
	}
	return Result;
}

void Bot::DoBuffTic(const Buffs_Struct &buff, int slot, Mob* caster) {
	Mob::DoBuffTic(buff, slot, caster);
}

bool Bot::CastSpell(
	uint16 spell_id,
	uint16 target_id,
	EQ::spells::CastingSlot slot,
	int32 cast_time,
	int32 mana_cost,
	uint32* oSpellWillFinish,
	uint32 item_slot,
	int16 *resist_adjust,
	uint32 aa_id
) {
	bool Result = false;
	if (zone && !zone->IsSpellBlocked(spell_id, glm::vec3(GetPosition()))) {
		// LogSpells("CastSpell called for spell [{}] ([{}]) on entity [{}], slot [{}], time [{}], mana [{}], from item slot [{}]", spells[spell_id].name, spell_id, target_id, slot, cast_time, mana_cost, (item_slot==0xFFFFFFFF)?999:item_slot);

		if (casting_spell_id == spell_id) {
			ZeroCastingVars();
		}

		// The spell bar is still recovering from the last cast (see
		// StartEraSpellRecovery).  Only gem casts wait: a discipline, an item
		// click or an ability is not on the bar.
		if (slot < EQ::spells::CastingSlot::MaxGems && InEraSpellRecovery()) {
			LogSpellsDetail("Spell casting canceled: spell bar recovering for [{}] ms more",
				m_era_spell_ready_ms - Timer::GetCurrentTime());
			return false;
		}

		if (GetClass() != Class::Bard) {
			if (
				!IsValidSpell(spell_id) ||
				casting_spell_id ||
				delaytimer ||
				spellend_timer.Enabled() ||
				IsStunned() ||
				IsFeared() ||
				IsMezzed() ||
				(IsSilenced() && !IsDiscipline(spell_id)) ||
				(IsAmnesiad() && IsDiscipline(spell_id))
			) {
				LogSpellsDetail("Spell casting canceled: not able to cast now. Valid? [{}] casting [{}] waiting? [{}] spellend? [{}] stunned? [{}] feared? [{}] mezed? [{}] silenced? [{}]",
					IsValidSpell(spell_id), casting_spell_id, delaytimer, spellend_timer.Enabled(), IsStunned(), IsFeared(), IsMezzed(), IsSilenced()
				);
				if (IsSilenced() && !IsDiscipline(spell_id)) {
					MessageString(Chat::White, SILENCED_STRING);
				}

				if (IsAmnesiad() && IsDiscipline(spell_id)) {
					MessageString(Chat::White, MELEE_SILENCE);
				}

				if (casting_spell_id) {
					AI_Bot_Event_SpellCastFinished(false, static_cast<uint16>(casting_spell_slot));
				}

				return false;
			}
		}

		if (IsDetrimentalSpell(spell_id) && !zone->CanDoCombat()) {
			MessageString(Chat::White, SPELL_WOULDNT_HOLD);
			if (casting_spell_id) {
				AI_Bot_Event_SpellCastFinished(false, static_cast<uint16>(casting_spell_slot));
			}

			return false;
		}

		if (DivineAura()) {
			LogSpellsDetail("Spell casting canceled: cannot cast while Divine Aura is in effect");
			InterruptSpell(173, 0x121, false);
			return false;
		}

		// Under Spells:EraFizzle the roll (and its era mana cost) happens once,
		// in Mob::DoCastSpell, which every bot cast reaches through
		// Mob::CastSpell.  Rolling here as well would fizzle bots twice.
		if (!RuleB(Spells, EraFizzle) && slot < EQ::spells::CastingSlot::MaxGems && !CheckFizzle(spell_id)) {
			int fizzle_msg = IsBardSong(spell_id) ? MISS_NOTE : SPELL_FIZZLE;
			InterruptSpell(fizzle_msg, 0x121, spell_id);

			uint32 use_mana = ((spells[spell_id].mana) / 4);
			LogSpellsDetail("Spell casting canceled: fizzled. [{}] mana has been consumed", use_mana);
			SetMana(GetMana() - use_mana);
			return false;
		}

		if (HasActiveSong()) {
			LogSpellsDetail("Casting a new spell/song while singing a song. Killing old song [{}]", bardsong);
			bardsong = 0;
			bardsong_target_id = 0;
			bardsong_slot = EQ::spells::CastingSlot::Gem1;
			bardsong_timer.Disable();
		}

		Result = Mob::CastSpell(spell_id, target_id, slot, cast_time, mana_cost, oSpellWillFinish, item_slot, 0xFFFFFFFF, 0, resist_adjust, aa_id);

	}
	return Result;
}

bool Bot::SpellOnTarget(
		uint16 spell_id,
		Mob *spelltar,
		int reflect_effectiveness,
		bool use_resist_adjust,
		int16 resist_adjust,
		bool isproc,
		int level_override,
		int duration_override,
		bool disable_buff_overwrite
) {
	if (!IsValidSpell(spell_id)) {
		return false;
	}

	if (spelltar) {
		if (
			IsDetrimentalSpell(spell_id) &&
			(spelltar->IsBot() || spelltar->IsClient()) &&
			!IsResurrectionEffects(spell_id)
		) {
			return false;
		}

		if (spelltar->IsPet()) {
			for (int i = 0; i < EFFECT_COUNT; ++i) {
				if (spells[spell_id].effect_id[i] == SE_Illusion) {
					return false;
				}
			}
		}

		return Mob::SpellOnTarget(spell_id, spelltar);
	}

	return false;
}

bool Bot::IsImmuneToSpell(uint16 spell_id, Mob *caster) {
	bool Result = false;
	if (!caster)
		return false;

	if (!IsSacrificeSpell(spell_id) && zone->GetZoneID() != Zones::POKNOWLEDGE && this != caster) {
		Result = Mob::IsImmuneToSpell(spell_id, caster);
		if (!Result) {
			if (caster->IsBot()) {
				if (spells[spell_id].target_type == ST_Undead) {
					if ((GetBodyType() != BodyType::SummonedUndead) && (GetBodyType() != BodyType::Undead) && (GetBodyType() != BodyType::Vampire)) {
						LogSpellsDetail("Bot's target is not an undead");
						return true;
					}
				}
				if (spells[spell_id].target_type == ST_Summoned) {
					if ((GetBodyType() != BodyType::SummonedUndead) && (GetBodyType() != BodyType::Summoned) && (GetBodyType() != BodyType::Summoned2) && (GetBodyType() != BodyType::Summoned3)) {
						LogSpellsDetail("Bot's target is not a summoned creature");
						return true;
					}
				}
			}

			LogSpellsDetail("No bot immunities to spell [{}] found", spell_id);
		}
	}

	return Result;
}

bool Bot::DetermineSpellTargets(uint16 spell_id, Mob *&spell_target, Mob *&ae_center, CastAction_type &CastAction, EQ::spells::CastingSlot slot) {
	bool Result = false;
	SpellTargetType targetType = spells[spell_id].target_type;
	if (targetType == ST_GroupClientAndPet) {
		if ((spell_id == 1768 && zone->GetZoneID() == 202) || (!IsDetrimentalSpell(spell_id))) {
			CastAction = SingleTarget;
			return true;
		}
	}
	Result = Mob::DetermineSpellTargets(spell_id, spell_target, ae_center, CastAction, slot);
	return Result;
}

bool Bot::DoCastSpell(uint16 spell_id, uint16 target_id, EQ::spells::CastingSlot slot, int32 cast_time, int32 mana_cost, uint32* oSpellWillFinish, uint32 item_slot, uint32 aa_id) {
	bool Result = false;
	if (GetClass() == Class::Bard)
		cast_time = 0;

	Result = Mob::DoCastSpell(spell_id, target_id, slot, cast_time, mana_cost, oSpellWillFinish, item_slot, aa_id);

	if (oSpellWillFinish) {
		const SPDat_Spell_Struct &spell = spells[spell_id];
		*oSpellWillFinish = Timer::GetCurrentTime() + ((spell.recast_time > 20000) ? 10000 : spell.recast_time);
	}
	return Result;
}

int32 Bot::GenerateBaseManaPoints()
{
	// As for a Trilogy player (Client::CalcBaseMana)
	return GetEraBaseMana(GetClass(), GetLevel(), IsIntelligenceCasterClass() ? INT : WIS);
}

void Bot::GenerateSpecialAttacks() {
	bool can_triple = false;
	if (RuleB(Bots, BotsUseOldTripleAttack))
	{
		// Monks and warriors only, from their level, as Mob::CanThisClassTripleAttack
		// does for players. The test used || inside each half, so every bot
		// reaching level 60 got triple attack.
		can_triple =
			(GetClass() == Class::Monk && GetLevel() >= RuleI(Combat, MonkOldTripleAttackLevel)) ||
			(GetClass() == Class::Warrior && GetLevel() >= RuleI(Combat, WarriorOldTripleAttackLevel));
	}
	else
	{
		can_triple = ((GetClass() == Class::Monk) || (GetClass() == Class::Warrior) || (GetClass() == Class::Ranger) || (GetClass() == Class::Berserker)) && (GetLevel() >= 60);
	}

	// Set or clear: this runs on every CalcBotStats, so a bot that no longer
	// qualifies (de-levelled, or flagged by the old test) loses it.
	SetSpecialAbility(SpecialAbility::TripleAttack, can_triple ? 1 : 0);
}

bool Bot::DoFinishedSpellSingleTarget(uint16 spell_id, Mob* spellTarget, EQ::spells::CastingSlot slot, bool& stopLogic) {

	if (
		spellTarget &&
		IsGrouped() &&
		(
			spellTarget->IsBot() ||
			spellTarget->IsClient()
		) &&
		RuleB(Bots, GroupBuffing)
	) {
		bool noGroupSpell = false;
		uint16 thespell = spell_id;
		for (int i = 0; i < AIBot_spells.size(); i++) {
			int j = BotGetSpells(i);
			int spelltype = BotGetSpellType(i);
			bool spellequal = (j == thespell);
			bool spelltypeequal = ((spelltype == 2) || (spelltype == 16) || (spelltype == 32));
			bool spelltypetargetequal = ((spelltype == 8) && (spells[thespell].target_type == ST_Self));
			bool spelltypeclassequal = ((spelltype == 1024) && (GetClass() == Class::Shaman));
			bool slotequal = (slot == EQ::spells::CastingSlot::Item);
			if (spellequal || slotequal) {
				if ((spelltypeequal || spelltypetargetequal) || spelltypeclassequal || slotequal) {
					if (((spells[thespell].effect_id[0] == 0) && (spells[thespell].base_value[0] < 0)) &&
						(spellTarget->GetHP() < ((spells[thespell].base_value[0] * (-1)) + 100))) {
						LogSpells("GroupBuffing failure");
						return false;
					}

					SpellOnTarget(thespell, spellTarget);
					noGroupSpell = true;
					stopLogic = true;
				}
			}
		}

		if (!noGroupSpell) {
			Group *g = GetGroup();
			if (g) {
				for (int i = 0; i < MAX_GROUP_MEMBERS; i++) {
					if (g->members[i]) {
						if ((g->members[i]->GetClass() == Class::Necromancer) && (IsEffectInSpell(thespell, SE_AbsorbMagicAtt) || IsEffectInSpell(thespell, SE_Rune))) {
						}
						else
							SpellOnTarget(thespell, g->members[i]);

						if (g->members[i] && g->members[i]->GetPetID())
							SpellOnTarget(thespell, g->members[i]->GetPet());
					}
				}
				SetMana(GetMana() - (GetActSpellCost(thespell, spells[thespell].mana) * (g->GroupCount() - 1)));
			}
		}
		stopLogic = true;
	}
	return true;
}

bool Bot::DoFinishedSpellGroupTarget(uint16 spell_id, Mob* spellTarget, EQ::spells::CastingSlot slot, bool& stopLogic) {
	bool isMainGroupMGB = false;
	Raid* raid = entity_list.GetRaidByBotName(GetName());

	if (isMainGroupMGB && (GetClass() != Class::Bard)) {
		BotGroupSay(
			this,
			fmt::format(
				"Casting {} as a Mass Group Buff.",
				spells[spell_id].name
			).c_str()
		);
		SpellOnTarget(spell_id, this);
		entity_list.AESpell(this, this, spell_id, true);
	}
	else if (raid)
	{
		std::vector<RaidMember> raid_group_members = raid->GetRaidGroupMembers(raid->GetGroup(GetName()));
		for (auto iter = raid_group_members.begin(); iter != raid_group_members.end(); ++iter) {
			if (iter->member) {
				SpellOnTarget(spell_id, iter->member);
				if (iter->member && iter->member->GetPetID())
					SpellOnTarget(spell_id, iter->member ->GetPet());
			}
		}
	}
	else
	{
		Group *g = GetGroup();
		if (g) {
			for (int i = 0; i < MAX_GROUP_MEMBERS; ++i) {
				if (g->members[i]) {
					SpellOnTarget(spell_id, g->members[i]);
					if (g->members[i] && g->members[i]->GetPetID())
						SpellOnTarget(spell_id, g->members[i]->GetPet());
				}
			}
		}
	}
	stopLogic = true;
	return true;
}

void Bot::CalcBonuses() {
	memset(&itembonuses, 0, sizeof(StatBonuses));
	GenerateBaseStats();
	CalcItemBonuses(&itembonuses);
	CalcHeroicBonuses(&itembonuses);
	CalcSpellBonuses(&spellbonuses);
	CalcAABonuses(&aabonuses);
	SetAttackTimer();
	CalcSeeInvisibleLevel();
	CalcInvisibleLevel();
	ProcessItemCaps();
	CalcATK();
	CalcSTR();
	CalcSTA();
	CalcDEX();
	CalcAGI();
	CalcINT();
	CalcWIS();
	CalcCHA();
	CalcMR();
	CalcFR();
	CalcDR();
	CalcPR();
	CalcCR();
	CalcCorrup();
	CalcAC();
	CalcMaxHP();
	CalcMaxMana();
	CalcMaxEndurance();
	hp_regen = CalcHPRegen();
	mana_regen = CalcManaRegen();
	end_regen = CalcEnduranceRegen();
}

int64 Bot::CalcHPRegenCap() {
	int64 hpregen_cap = 0;
	hpregen_cap = (RuleI(Character, ItemHealthRegenCap) + itembonuses.HeroicSTA / 25);
	hpregen_cap += (aabonuses.ItemHPRegenCap + spellbonuses.ItemHPRegenCap + itembonuses.ItemHPRegenCap);
	return (hpregen_cap * RuleI(Character, HPRegenMultiplier) / 100);
}

int64 Bot::CalcManaRegenCap() {
	int64 cap = RuleI(Character, ItemManaRegenCap) + aabonuses.ItemManaRegenCap + itembonuses.heroic_mana_regen;
	return (cap * RuleI(Character, ManaRegenMultiplier) / 100);
}

int32 Bot::GetMaxStat() {
	int level = GetLevel();
	int32 base = 0;
	if (level < 61)
		base = 255;
	else if (GetOwner() && GetOwner()->CastToClient() && GetOwner()->CastToClient()->ClientVersion() >= EQ::versions::ClientVersion::SoF)
		base = (255 + 5 * (level - 60));
	else if (level < 71)
		base = (255 + 5 * (level - 60));
	else
		base = 330;

	return base;
}

int32 Bot::GetMaxResist() {
	int level = GetLevel();
	int32 base = 500;
	if (level > 60)
		base += ((level - 60) * 5);

	return base;
}

int32 Bot::GetMaxSTR() {
	return (GetMaxStat() + itembonuses.STRCapMod + spellbonuses.STRCapMod + aabonuses.STRCapMod);
}

int32 Bot::GetMaxSTA() {
	return (GetMaxStat() + itembonuses.STACapMod + spellbonuses.STACapMod + aabonuses.STACapMod);
}

int32 Bot::GetMaxDEX() {
	return (GetMaxStat() + itembonuses.DEXCapMod + spellbonuses.DEXCapMod + aabonuses.DEXCapMod);
}

int32 Bot::GetMaxAGI() {
	return (GetMaxStat() + itembonuses.AGICapMod + spellbonuses.AGICapMod + aabonuses.AGICapMod);
}

int32 Bot::GetMaxINT() {
	return (GetMaxStat() + itembonuses.INTCapMod + spellbonuses.INTCapMod + aabonuses.INTCapMod);
}

int32 Bot::GetMaxWIS() {
	return (GetMaxStat() + itembonuses.WISCapMod + spellbonuses.WISCapMod + aabonuses.WISCapMod);
}
int32 Bot::GetMaxCHA() {
	return (GetMaxStat() + itembonuses.CHACapMod + spellbonuses.CHACapMod + aabonuses.CHACapMod);
}

int32 Bot::GetMaxMR() {
	return (GetMaxResist() + itembonuses.MRCapMod + spellbonuses.MRCapMod + aabonuses.MRCapMod);
}

int32 Bot::GetMaxPR() {
	return (GetMaxResist() + itembonuses.PRCapMod + spellbonuses.PRCapMod + aabonuses.PRCapMod);
}

int32 Bot::GetMaxDR() {
	return (GetMaxResist() + itembonuses.DRCapMod + spellbonuses.DRCapMod + aabonuses.DRCapMod);
}

int32 Bot::GetMaxCR() {
	return (GetMaxResist() + itembonuses.CRCapMod + spellbonuses.CRCapMod + aabonuses.CRCapMod);
}

int32 Bot::GetMaxFR() {
	return (GetMaxResist() + itembonuses.FRCapMod + spellbonuses.FRCapMod + aabonuses.FRCapMod);
}

int32 Bot::GetMaxCorrup() {
	return (GetMaxResist() + itembonuses.CorrupCapMod + spellbonuses.CorrupCapMod + aabonuses.CorrupCapMod);
}

int32 Bot::CalcSTR() {
	int32 val = (STR + itembonuses.STR + spellbonuses.STR);
	int32 mod = aabonuses.STR;
	if (val > 255 && GetLevel() <= 60)
		val = 255;

	STR = (val + mod);
	if (STR < 1)
		STR = 1;

	int m = GetMaxSTR();
	if (STR > m)
		STR = m;

	return STR;
}

int32 Bot::CalcSTA() {
	int32 val = (STA + itembonuses.STA + spellbonuses.STA);
	int32 mod = aabonuses.STA;
	if (val > 255 && GetLevel() <= 60)
		val = 255;

	STA = (val + mod);
	if (STA < 1)
		STA = 1;

	int m = GetMaxSTA();
	if (STA > m)
		STA = m;

	return STA;
}

int32 Bot::CalcAGI() {
	int32 val = (AGI + itembonuses.AGI + spellbonuses.AGI);
	int32 mod = aabonuses.AGI;
	if (val > 255 && GetLevel() <= 60)
		val = 255;

	AGI = (val + mod);
	if (AGI < 1)
		AGI = 1;

	int m = GetMaxAGI();
	if (AGI > m)
		AGI = m;

	return AGI;
}

int32 Bot::CalcDEX() {
	int32 val = (DEX + itembonuses.DEX + spellbonuses.DEX);
	int32 mod = aabonuses.DEX;
	if (val > 255 && GetLevel() <= 60)
		val = 255;

	DEX = (val + mod);
	if (DEX < 1)
		DEX = 1;

	int m = GetMaxDEX();
	if (DEX > m)
		DEX = m;

	return DEX;
}

int32 Bot::CalcINT() {
	int32 val = (INT + itembonuses.INT + spellbonuses.INT);
	int32 mod = aabonuses.INT;
	if (val > 255 && GetLevel() <= 60)
		val = 255;

	INT = (val + mod);

	if (INT < 1)
		INT = 1;

	int m = GetMaxINT();
	if (INT > m)
		INT = m;

	return INT;
}

int32 Bot::CalcWIS() {
	int32 val = (WIS + itembonuses.WIS + spellbonuses.WIS);
	int32 mod = aabonuses.WIS;
	if (val > 255 && GetLevel() <= 60)
		val = 255;

	WIS = (val + mod);

	if (WIS < 1)
		WIS = 1;

	int m = GetMaxWIS();
	if (WIS > m)
		WIS = m;

	return WIS;
}

int32 Bot::CalcCHA() {
	int32 val = (CHA + itembonuses.CHA + spellbonuses.CHA);
	int32 mod = aabonuses.CHA;
	if (val > 255 && GetLevel() <= 60)
		val = 255;

	CHA = (val + mod);

	if (CHA < 1)
		CHA = 1;

	int m = GetMaxCHA();
	if (CHA > m)
		CHA = m;

	return CHA;
}

int32 Bot::CalcMR() {
	MR += (itembonuses.MR + spellbonuses.MR + aabonuses.MR);
	// Class parts as Client::CalcMR (and v29c): warrior +level/2 (the
	// client code gives berserkers the same)
	if (GetClass() == Class::Warrior || GetClass() == Class::Berserker)
		MR += (GetLevel() / 2);

	if (MR < 1)
		MR = 1;

	if (MR > GetMaxMR())
		MR = GetMaxMR();

	return MR;
}

int32 Bot::CalcFR() {
	// Class parts as Client::CalcFR (and v29c): ranger +4, monk +8, each
	// +(level - 49) above 49
	int c = GetClass();
	if (c == Class::Ranger) {
		FR += 4;
		int l = GetLevel();
		if (l > 49)
			FR += (l - 49);
	}
	if (c == Class::Monk) {
		FR += 8;
		int l = GetLevel();
		if (l > 49)
			FR += (l - 49);
	}

	FR += (itembonuses.FR + spellbonuses.FR + aabonuses.FR);

	if (FR < 1)
		FR = 1;

	if (FR > GetMaxFR())
		FR = GetMaxFR();

	return FR;
}

int32 Bot::CalcDR() {
	// Class parts as Client::CalcDR (and v29c): monk +(level - 50) above 50;
	// paladin +8, shadow knight and beastlord +4, each +(level - 49) above 49
	int c = GetClass();
	if (c == Class::Monk) {
		int l = GetLevel();
		if (l > 50)
			DR += (l - 50);
	}
	if (c == Class::Paladin) {
		DR += 8;
		int l = GetLevel();
		if (l > 49)
			DR += (l - 49);
	} else if (c == Class::ShadowKnight || c == Class::Beastlord) {
		DR += 4;
		int l = GetLevel();
		if (l > 49)
			DR += (l - 49);
	}

	DR += (itembonuses.DR + spellbonuses.DR + aabonuses.DR);
	if (DR < 1)
		DR = 1;

	if (DR > GetMaxDR())
		DR = GetMaxDR();

	return DR;
}

int32 Bot::CalcPR() {
	// Class parts as Client::CalcPR (and v29c): monk +(level - 50) above 50;
	// rogue +8, shadow knight +4, each +(level - 49) above 49
	int c = GetClass();
	if (c == Class::Monk) {
		int l = GetLevel();
		if (l > 50)
			PR += (l - 50);
	}
	if (c == Class::Rogue) {
		PR += 8;
		int l = GetLevel();
		if (l > 49)
			PR += (l - 49);
	} else if (c == Class::ShadowKnight) {
		PR += 4;
		int l = GetLevel();
		if (l > 49)
			PR += (l - 49);
	}

	PR += (itembonuses.PR + spellbonuses.PR + aabonuses.PR);

	if (PR < 1)
		PR = 1;

	if (PR > GetMaxPR())
		PR = GetMaxPR();

	return PR;
}

int32 Bot::CalcCR() {
	// Class parts as Client::CalcCR (and v29c): ranger and beastlord +4,
	// +(level - 49) above 49
	int c = GetClass();
	if (c == Class::Ranger || c == Class::Beastlord) {
		CR += 4;
		int l = GetLevel();
		if (l > 49)
			CR += (l - 49);
	}

	CR += (itembonuses.CR + spellbonuses.CR + aabonuses.CR);

	if (CR < 1)
		CR = 1;

	if (CR > GetMaxCR())
		CR = GetMaxCR();

	return CR;
}

int32 Bot::CalcCorrup() {
	Corrup = (Corrup + itembonuses.Corrup + spellbonuses.Corrup + aabonuses.Corrup);
	if (Corrup > GetMaxCorrup())
		Corrup = GetMaxCorrup();

	return Corrup;
}

int32 Bot::CalcATK() {
	ATK = (itembonuses.ATK + spellbonuses.ATK + aabonuses.ATK + GroupLeadershipAAOffenseEnhancement());
	return ATK;
}

void Bot::CalcRestState() {
	if (!RuleB(Character, RestRegenEnabled))
		return;

	RestRegenHP = RestRegenMana = RestRegenEndurance = 0;
	if (IsEngaged() || !IsSitting() || !rest_timer.Check(false))
		return;

	uint32 buff_count = GetMaxTotalSlots();
	for (unsigned int j = 0; j < buff_count; j++) {
		if (IsValidSpell(buffs[j].spellid)) {
			if (IsDetrimentalSpell(buffs[j].spellid) && (buffs[j].ticsremaining > 0))
				if (!IsRestAllowedSpell(buffs[j].spellid))
					return;
		}
	}

	RestRegenHP = 6 * (GetMaxHP() / zone->newzone_data.fast_regen_hp);
	RestRegenMana = 6 * (GetMaxMana() / zone->newzone_data.fast_regen_mana);
	RestRegenEndurance = 6 * (GetMaxEndurance() / zone->newzone_data.fast_regen_endurance);
}

int32 Bot::LevelRegen() {
	int level = GetLevel();
	bool bonus = GetPlayerRaceBit(_baseRace) & RuleI(Character, BaseHPRegenBonusRaces);
	uint8 multiplier1 = bonus ? 2 : 1;
	int64 hp = 0;
	if (level < 51) {
		if (IsSitting()) {
			if (level < 20)
				hp += (2 * multiplier1);
			else if (level < 50)
				hp += (3 * multiplier1);
			else
				hp += (4 * multiplier1);
		} else
			hp += (1 * multiplier1);
	} else {
		int32 tmp = 0;
		float multiplier2 = 1;
		if (level < 56) {
			tmp = 2;
			if (bonus)
				multiplier2 = 3;
		} else if (level < 60) {
			tmp = 3;
			if (bonus)
				multiplier2 = 3.34;
		}
		else if (level < 61) {
			tmp = 4;
			if (bonus)
				multiplier2 = 3;
		} else if (level < 63) {
			tmp = 5;
			if (bonus)
				multiplier2 = 2.8;
		} else if (level < 65) {
			tmp = 6;
			if (bonus)
				multiplier2 = 2.67;
		} else {
			tmp = 7;
			if (bonus)
				multiplier2 = 2.58;
		}
		hp += (int32(float(tmp) * multiplier2));
	}
	return hp;
}

int64 Bot::CalcHPRegen() {
	// Era regen (Character:TrilogyEraRegen): the same 2001 numbers a v29c
	// player gets (Mob::CalcEraHPRegen, client_mods.cpp).  Bots carry no food
	// or water, so they count as fed; the sit clock is Bot::Process's.
	if (RuleB(Character, TrilogyEraRegen)) {
		const bool   sitting = IsSitting();
		const uint32 sat_ms  = sitting ? Timer::GetCurrentTime() - m_era_sit_start_ms : 0;
		return CalcEraHPRegen(sitting, sat_ms, true);
	}

	int32 regen = (LevelRegen() + itembonuses.HPRegen + spellbonuses.HPRegen);
	regen += itembonuses.heroic_hp_regen;
	regen += (aabonuses.HPRegen + GroupLeadershipAAHealthRegeneration());

	regen = ((regen * RuleI(Character, HPRegenMultiplier)) / 100);
	return regen;
}

void Bot::NoteManaTrend()
{
	// Smoothed over about half a minute (5 ticks): steady enough to read, quick
	// enough that a raid rest's buffing shows while it goes on.
	constexpr float kTrendAlpha = 0.2f;
	const int64     mana        = GetMana();
	if (m_mana_trend_ticks > 0) {
		const float delta = static_cast<float>(mana - m_mana_trend_last);
		m_mana_trend = m_mana_trend_ticks == 1 ? delta : m_mana_trend + (delta - m_mana_trend) * kTrendAlpha;
	}
	if (m_mana_trend_ticks < 255) {
		++m_mana_trend_ticks;
	}
	m_mana_trend_last = mana;
}

int64 Bot::CalcManaRegen() {
	// Era regen (Character:TrilogyEraRegen): the v29c player's mana tick
	// (Mob::CalcEraManaRegen) with no ManaRegenMultiplier or Bots:ManaRegen.
	// A seated bot is treated as a player sitting to meditate — spell book
	// open — so casters below 35 med the way a player would; fed as above.
	if (RuleB(Character, TrilogyEraRegen)) {
		const bool sitting = IsSitting();
		if (sitting) {
			BuffFadeBySitModifier();   // kept from the stock path below
		}
		return CalcEraManaRegen(sitting, sitting, GetSkill(EQ::skills::SkillMeditate), true);
	}

	uint8 level = GetLevel();
	uint8 botclass = GetClass();
	int32 regen = 0;
	if (IsSitting()) {
		BuffFadeBySitModifier();
		if (botclass != Class::Warrior && botclass != Class::Monk && botclass != Class::Rogue && botclass != Class::Berserker) {
			regen = ((((GetSkill(EQ::skills::SkillMeditate) / 10) + (level - (level / 4))) / 4) + 4);
			regen += (spellbonuses.ManaRegen + itembonuses.ManaRegen);
		} else
			regen = (2 + spellbonuses.ManaRegen + itembonuses.ManaRegen);
	} else
		regen = (2 + spellbonuses.ManaRegen + itembonuses.ManaRegen);

	regen += aabonuses.ManaRegen + itembonuses.heroic_mana_regen;

	regen = ((regen * RuleI(Character, ManaRegenMultiplier)) / 100);
	float mana_regen_rate = RuleR(Bots, ManaRegen);
	if (mana_regen_rate < 0.0f)
		mana_regen_rate = 0.0f;

	regen = (regen * mana_regen_rate);
	return regen;
}

uint64 Bot::GetClassHPFactor() {
	uint32 factor;
	switch (GetClass()) {
		case Class::Beastlord:
		case Class::Berserker:
		case Class::Monk:
		case Class::Rogue:
		case Class::Shaman:
			factor = 255;
			break;
		case Class::Bard:
		case Class::Cleric:
			factor = 264;
			break;
		case Class::ShadowKnight:
		case Class::Paladin:
			factor = 288;
			break;
		case Class::Ranger:
			factor = 276;
			break;
		case Class::Warrior:
			factor = 300;
			break;
		default:
			factor = 240;
			break;
	}
	return factor;
}

int64 Bot::CalcMaxHP() {
	int32 bot_hp = 0;
	uint32 nd = 10000;
	bot_hp += (GenerateBaseHitPoints() + itembonuses.HP);
	bot_hp += itembonuses.heroic_max_hp;
	nd += aabonuses.PercentMaxHPChange + spellbonuses.PercentMaxHPChange + itembonuses.PercentMaxHPChange;
	bot_hp = ((float)bot_hp * (float)nd / (float)10000);
	bot_hp += (spellbonuses.FlatMaxHPChange + aabonuses.FlatMaxHPChange + itembonuses.FlatMaxHPChange);
	bot_hp += GroupLeadershipAAHealthEnhancement();
	max_hp = bot_hp;
	if (current_hp > max_hp)
		current_hp = max_hp;

	int hp_perc_cap = spellbonuses.HPPercCap[0];
	if (hp_perc_cap) {
		int curHP_cap = ((max_hp * hp_perc_cap) / 100);
		if (current_hp > curHP_cap || (spellbonuses.HPPercCap[1] && current_hp > spellbonuses.HPPercCap[1]))
			current_hp = curHP_cap;
	}
	return max_hp;
}

int64 Bot::CalcMaxEndurance() {
	max_end = (CalcBaseEndurance() + spellbonuses.Endurance + itembonuses.Endurance);
	if (max_end < 0)
		max_end = 0;

	if (cur_end > max_end)
		cur_end = max_end;

	int end_perc_cap = spellbonuses.EndPercCap[0];
	if (end_perc_cap) {
		int curEnd_cap = ((max_end * end_perc_cap) / 100);
		if (cur_end > curEnd_cap || (spellbonuses.EndPercCap[1] && cur_end > spellbonuses.EndPercCap[1]))
			cur_end = curEnd_cap;
	}

	return max_end;
}

int64 Bot::CalcBaseEndurance() {
	int32 base_end = 0;
	int32 base_endurance = 0;
	int32 converted_stats = 0;
	int32 sta_end = 0;
	int stats = 0;
	if (GetOwner() && GetOwner()->CastToClient() && GetOwner()->CastToClient()->ClientVersion() >= EQ::versions::ClientVersion::SoD && RuleB(Character, SoDClientUseSoDHPManaEnd)) {
		stats = ((GetSTR() + GetSTA() + GetDEX() + GetAGI()) / 4);

		if (stats > 100) {
			converted_stats = (((stats - 100) * 5 / 2) + 100);
			if (stats > 201) {
				converted_stats -= ((stats - 201) * 5 / 4);
			}
		} else {
			converted_stats = stats;
		}

		if (GetLevel() < 41) {
			sta_end = (GetLevel() * 75 * converted_stats / 1000);
			base_endurance = (GetLevel() * 15);
		} else if (GetLevel() < 81) {
			sta_end = ((3 * converted_stats) + ((GetLevel() - 40) * 15 * converted_stats / 100));
			base_endurance = (600 + ((GetLevel() - 40) * 30));
		} else {
			sta_end = (9 * converted_stats);
			base_endurance = (1800 + ((GetLevel() - 80) * 18));
		}
		base_end = base_endurance + sta_end + itembonuses.heroic_max_end;
	} else {

		stats = (GetSTR() + GetSTA() + GetDEX() + GetAGI());
		int level_base = (GetLevel() * 15);
		int at_most_800 = stats;
		if(at_most_800 > 800)
			at_most_800 = 800;

		int Bonus400to800 = 0;
		int HalfBonus400to800 = 0;
		int Bonus800plus = 0;
		int HalfBonus800plus = 0;

		auto BonusUpto800 = int(at_most_800 / 4) ;

		if(stats > 400) {
			Bonus400to800 = int((at_most_800 - 400) / 4);
			HalfBonus400to800 = int(std::max((at_most_800 - 400), 0) / 8);
			if(stats > 800) {
				Bonus800plus = (int((stats - 800) / 8) * 2);
				HalfBonus800plus = int((stats - 800) / 16);
			}
		}
		int bonus_sum = (BonusUpto800 + Bonus400to800 + HalfBonus400to800 + Bonus800plus + HalfBonus800plus);
		base_end = level_base;
		base_end += ((bonus_sum * 3 * GetLevel()) / 40);
	}
	return base_end;
}

int64 Bot::CalcEnduranceRegen() {
	int32 regen = (int32(GetLevel() * 4 / 10) + 2);
	regen += (spellbonuses.EnduranceRegen + itembonuses.EnduranceRegen);
	return (regen * RuleI(Character, EnduranceRegenMultiplier) / 100);
}

int64 Bot::CalcEnduranceRegenCap() {
	int cap = (RuleI(Character, ItemEnduranceRegenCap) + itembonuses.HeroicSTR / 25 + itembonuses.HeroicDEX / 25 + itembonuses.HeroicAGI / 25 + itembonuses.HeroicSTA / 25);
	return (cap * RuleI(Character, EnduranceRegenMultiplier) / 100);
}

void Bot::SetEndurance(int32 newEnd) {
	if (newEnd < 0)
		newEnd = 0;
	else if (newEnd > GetMaxEndurance())
		newEnd = GetMaxEndurance();

	cur_end = newEnd;
}

void Bot::DoEnduranceUpkeep() {
	int upkeep_sum = 0;
	int cost_redux = (spellbonuses.EnduranceReduction + itembonuses.EnduranceReduction);
	uint32 buffs_i;
	uint32 buff_count = GetMaxTotalSlots();
	for (buffs_i = 0; buffs_i < buff_count; buffs_i++) {
		if (IsValidSpell(buffs[buffs_i].spellid)) {
			int upkeep = spells[buffs[buffs_i].spellid].endurance_upkeep;
			if (upkeep > 0) {
				if (cost_redux > 0) {
					if (upkeep <= cost_redux)
						continue;

					upkeep -= cost_redux;
				}

				if ((upkeep+upkeep_sum) > GetEndurance())
					BuffFadeBySlot(buffs_i);
				else
					upkeep_sum += upkeep;
			}
		}
	}

	if (upkeep_sum != 0)
		SetEndurance(GetEndurance() - upkeep_sum);
}

void Bot::Camp(bool save_to_database) {

	if (IsEngaged() || GetBotOwner()->IsEngaged()) {
		GetBotOwner()->Message(
			Chat::White,
			fmt::format(
				"You cannot camp your bots while in combat"
			).c_str()
		);
		return;
	}

	Sit();

	LeaveHealRotationMemberPool();

	if (save_to_database) {
		Save();
	}

	if (HasGroup() || HasRaid()) {
		Zone();
	} else {
		Depop();
	}
}

void Bot::Zone() {
	if (auto raid = entity_list.GetRaidByBotName(GetName())) {
		raid->MemberZoned(CastToClient());
	}
	else if (HasGroup()) {
		GetGroup()->MemberZoned(this);
	}

	Save();
	Depop();
}

bool Bot::IsArcheryRange(Mob *target) {
	bool result = false;
	if (target) {
		float range = (GetBotArcheryRange() + 5.0);
		range *= range;
		float targetDistance = DistanceSquaredNoZ(m_Position, target->GetPosition());
		float minRuleDistance = (RuleI(Combat, MinRangedAttackDist) * RuleI(Combat, MinRangedAttackDist));
		if ((targetDistance > range) || (targetDistance < minRuleDistance))
			result = false;
		else
			result = true;
	}
	return result;
}

void Bot::UpdateGroupCastingRoles(const Group* group, bool disband)
{
	if (!group)
		return;

	for (auto iter : group->members) {
		if (!iter)
			continue;

		if (iter->IsBot()) {
			iter->CastToBot()->SetGroupHealer(false);
			iter->CastToBot()->SetGroupSlower(false);
			iter->CastToBot()->SetGroupNuker(false);
			iter->CastToBot()->SetGroupDoter(false);
		}
	}

	if (disband)
		return;

	Mob* healer = nullptr;
	Mob* slower = nullptr;

	for (auto iter : group->members) {
		if (!iter)
			continue;

		// GroupHealer
		switch (iter->GetClass()) {
		case Class::Cleric:
			if (!healer)
				healer = iter;
			else
				switch (healer->GetClass()) {
				case Class::Cleric:
					break;
				default:
					healer = iter;
				}

			break;
		case Class::Druid:
			if (!healer)
				healer = iter;
			else
				switch (healer->GetClass()) {
				case Class::Cleric:
				case Class::Druid:
					break;
				default:
					healer = iter;
				}
			break;
		case Class::Shaman:
			if (!healer)
				healer = iter;
			else
				switch (healer->GetClass()) {
				case Class::Cleric:
				case Class::Druid:
				case Class::Shaman:
					break;
				default:
					healer = iter;
				}
			break;
		case Class::Paladin:
		case Class::Ranger:
		case Class::Beastlord:
			if (!healer)
				healer = iter;
			break;
		default:
			break;
		}

		// GroupSlower
		switch (iter->GetClass()) {
		case Class::Shaman:
			if (!slower)
				slower = iter;
			else
				switch (slower->GetClass()) {
				case Class::Shaman:
					break;
				default:
					slower = iter;
				}
			break;
		case Class::Enchanter:
			if (!slower)
				slower = iter;
			else
				switch (slower->GetClass()) {
				case Class::Shaman:
				case Class::Enchanter:
					break;
				default:
					slower = iter;
				}
			break;
		case Class::Beastlord:
			if (!slower)
				slower = iter;
			break;
		default:
			break;
		}

		// GroupNuker
		switch (iter->GetClass()) {
			// wizard
			// magician
			// necromancer
			// enchanter
			// druid
			// cleric
			// shaman
			// shadowknight
			// paladin
			// ranger
			// beastlord
		default:
			break;
		}

		// GroupDoter
		switch (iter->GetClass()) {
		default:
			break;
		}
	}

	if (healer && healer->IsBot())
		healer->CastToBot()->SetGroupHealer();
	if (slower && slower->IsBot())
		slower->CastToBot()->SetGroupSlower();
}

Bot* Bot::GetBotByBotClientOwnerAndBotName(Client* c, const std::string& botName) {
	Bot* Result = nullptr;
	if (c) {
		std::list<Bot*> BotList = entity_list.GetBotsByBotOwnerCharacterID(c->CharacterID());
		if (!BotList.empty()) {
			for (auto botListItr = BotList.begin(); botListItr != BotList.end(); ++botListItr) {
				if (std::string((*botListItr)->GetCleanName()) == botName) {
					Result = (*botListItr);
					break;
				}
			}
		}
	}
	return Result;
}

void Bot::ProcessBotGroupInvite(Client* c, std::string const& botName) {
	if (c && !c->HasRaid()) {
		Bot* invitedBot = GetBotByBotClientOwnerAndBotName(c, botName);
		if (!invitedBot) {
			return;
		}

		if (!invitedBot->HasGroup() && !invitedBot->HasRaid()) {
			if (!c->IsGrouped()) {
				auto g = new Group(c);
				if (AddBotToGroup(invitedBot, g)) {
					entity_list.AddGroup(g);
					database.SetGroupLeaderName(g->GetID(), c->GetName());
					g->SaveGroupLeaderAA();
					g->AddToGroup(c);
					g->AddToGroup(invitedBot);
					// [19.13] Here, not in AddBotToGroup: this is the explicit
					// invite. AddBotToGroup is also how bot_raid reshuffles a
					// group, which is not somebody joining.
					playerbot_chat.NotifyGroupJoin(invitedBot, c);
				} else {
					delete g;
				}
			} else {
				if (AddBotToGroup(invitedBot, c->GetGroup())) {
					c->GetGroup()->AddToGroup(invitedBot);
					playerbot_chat.NotifyGroupJoin(invitedBot, c);
				}
			}
		} else if (invitedBot->HasGroup()) {
			c->MessageString(Chat::LightGray, TARGET_ALREADY_IN_GROUP, invitedBot->GetCleanName());
		}
	}
}

// Processes a group disband request from a Client for a Bot.
void Bot::ProcessBotGroupDisband(Client* c, const std::string& botName) {
	if (c) {
		Bot* tempBot = nullptr;

		if (botName.empty())
			tempBot = GetFirstBotInGroup(c->GetGroup());
		else
			tempBot = GetBotByBotClientOwnerAndBotName(c, botName);

		RemoveBotFromGroup(tempBot, c->GetGroup());
	}
}

// Processes a raid disband request from a Client for a Bot.
void Bot::RemoveBotFromRaid(Bot* bot) {

	Raid* bot_raid = entity_list.GetRaidByBotName(bot->GetName());
	if (bot_raid) {
		uint32 gid = bot_raid->GetGroup(bot->GetName());
		bot_raid->SendRaidGroupRemove(bot->GetName(), gid);
		bot_raid->RemoveMember(bot->GetName());
		bot_raid->GroupUpdate(gid);
		if (!bot_raid->RaidCount()) {
			bot_raid->DisbandRaid();
		}
	}
}

// Handles all client zone change event
void Bot::ProcessClientZoneChange(Client* botOwner) {
	if (botOwner) {
		std::list<Bot*> BotList = entity_list.GetBotsByBotOwnerCharacterID(botOwner->CharacterID());

		for (std::list<Bot*>::iterator itr = BotList.begin(); itr != BotList.end(); ++itr) {
			Bot* tempBot = *itr;

			// The owner died and is off to its bind point: hold camp here
			// instead of following (bot_tactics.cpp).
			if (tempBot && !tempBot->IsHoldingForOwner() && botOwner->IsDead() && tempBot->GetTacticsPlan()) {
				tempBot->BeginOwnerHold();
			}
			if (tempBot && tempBot->IsHoldingForOwner()) {
				continue;
			}

			if (tempBot) {
				Raid* raid = entity_list.GetRaidByBotName(tempBot->GetName());
				if (raid) {
					tempBot->Zone();
				}
				else if (tempBot->HasGroup()) {
					Group* g = tempBot->GetGroup();
					if (g && g->IsGroupMember(botOwner)) {
						if (botOwner->IsClient()) {
							// Modified to not only zone bots if you're the leader.
							// Also zone bots of the non-leader when they change zone.
							if (tempBot->GetBotOwnerCharacterID() == botOwner->CharacterID() && g->IsGroupMember(botOwner))
								tempBot->Zone();
							else
								tempBot->Camp();
						}
					}
					else
						tempBot->Camp();
				}
				else
					tempBot->Camp();
			}
		}
	}
}

// Finds and returns the first Bot object found in specified group
Bot* Bot::GetFirstBotInGroup(Group* group) {
	Bot* Result = nullptr;

	if (group) {
		for (int Counter = 0; Counter < MAX_GROUP_MEMBERS; Counter++) {
			if (group->members[Counter] == nullptr) {
				continue;
			}

			if (group->members[Counter]->IsBot()) {
				Result = group->members[Counter]->CastToBot();
				break;
			}
		}
	}

	return Result;
}

// Processes a client request to inspect a bot's equipment.
void Bot::ProcessBotInspectionRequest(Bot* inspectedBot, Client* client) {
	if (inspectedBot && client) {
		EQApplicationPacket* outapp = new EQApplicationPacket(OP_InspectAnswer, sizeof(InspectResponse_Struct));
		InspectResponse_Struct* insr = (InspectResponse_Struct*) outapp->pBuffer;
		insr->TargetID = inspectedBot->GetNPCTypeID();
		insr->playerid = inspectedBot->GetID();

		const EQ::ItemData* item = nullptr;
		const EQ::ItemInstance* inst = nullptr;

		for (int16 L = EQ::invslot::EQUIPMENT_BEGIN; L <= EQ::invslot::EQUIPMENT_END; L++) {
			inst = inspectedBot->GetBotItem(L);

			if (inst) {
				item = inst->GetItem();
				if (item) {
					strcpy(insr->itemnames[L], item->Name);
					insr->itemicons[L] = item->Icon;
				}
				else {
					insr->itemnames[L][0] = '\0';
					insr->itemicons[L] = 0xFFFFFFFF;
				}
			}
			else {
				insr->itemnames[L][0] = '\0';
				insr->itemicons[L] = 0xFFFFFFFF;
			}
		}

		strcpy(insr->text, inspectedBot->GetInspectMessage().text);

		client->QueuePacket(outapp); // Send answer to requester
		safe_delete(outapp);
	}
}

// This method is intended to call all necessary methods to do all bot stat calculations, including spell buffs, equipment, AA bonsues, etc.
void Bot::CalcBotStats(bool showtext) {
	if (!GetBotOwner())
		return;

	if (showtext) {
		GetBotOwner()->Message(Chat::Yellow, "Updating %s...", GetCleanName());
	}

	// this code is annoying since many classes change their name and illusions change the race id
	/*if (!IsValidRaceClassCombo()) {
		GetBotOwner()->Message(Chat::Yellow, "A %s - %s bot was detected. Is this Race/Class combination allowed?.", GetRaceIDName(GetRace()), GetClassIDName(GetClass(), GetLevel()));
		GetBotOwner()->Message(Chat::Yellow, "Previous Bots Code releases did not check Race/Class combinations during create.");
		GetBotOwner()->Message(Chat::Yellow, "Unless you are experiencing heavy lag, you should delete and remake this bot.");
	}*/

	if (GetBotOwner()->GetLevel() != GetLevel())
		SetLevel(GetBotOwner()->GetLevel());

	for (int sindex = 0; sindex <= EQ::skills::HIGHEST_SKILL; ++sindex) {
		skills[sindex] = skill_caps.GetSkillCap(GetClass(), (EQ::skills::SkillType)sindex, GetLevel()).cap;
	}

	// One specialization, as for a player: Client::GetMaxSkillAfterSpecializationRules
	// holds every school but the highest to 50.  With all five at the cap (200) a
	// bot cast every school 11% cheaper (effects.cpp, the specialization mana
	// reduction) with the full specialization fizzle bonus.  The school is the
	// one a player of the class would raise: Alteration holds the heals, DoTs,
	// lifetaps and mez; Evocation the wizard and magician nukes.
	if (RuleB(Bots, EraSpecialization)) {
		int primary = -1;
		switch (GetClass()) {
			case Class::Cleric:
			case Class::Druid:
			case Class::Shaman:
			case Class::Necromancer:
			case Class::Enchanter:
				primary = EQ::skills::SkillSpecializeAlteration;
				break;
			case Class::Wizard:
			case Class::Magician:
				primary = EQ::skills::SkillSpecializeEvocation;
				break;
			default:
				break;
		}
		if (primary >= 0) {
			for (int s = EQ::skills::SkillSpecializeAbjure; s <= EQ::skills::SkillSpecializeEvocation; ++s) {
				if (s != primary && skills[s] > 50) {
					skills[s] = 50;
				}
			}
		}
	}

	taunt_timer.Start(1000);

	if (GetClass() == Class::Monk && GetLevel() >= 10) {
		monkattack_timer.Start(1000);
	}

	//LoadAAs();
	GenerateSpecialAttacks();

	if (showtext) {
		GetBotOwner()->Message(Chat::Yellow, "Base stats:");
		GetBotOwner()->Message(Chat::Yellow, "Level: %i HP: %i AC: %i Mana: %i STR: %i STA: %i DEX: %i AGI: %i INT: %i WIS: %i CHA: %i", GetLevel(), base_hp, AC, max_mana, STR, STA, DEX, AGI, INT, WIS, CHA);
		GetBotOwner()->Message(Chat::Yellow, "Resists-- Magic: %i, Poison: %i, Fire: %i, Cold: %i, Disease: %i, Corruption: %i.",MR,PR,FR,CR,DR,Corrup);
		// Test Code
		if (GetClass() == Class::Bard)
			GetBotOwner()->Message(Chat::Yellow, "Bard Skills-- Brass: %i, Percussion: %i, Singing: %i, Stringed: %i, Wind: %i",
			GetSkill(EQ::skills::SkillBrassInstruments), GetSkill(EQ::skills::SkillPercussionInstruments), GetSkill(EQ::skills::SkillSinging), GetSkill(EQ::skills::SkillStringedInstruments), GetSkill(EQ::skills::SkillWindInstruments));
	}

	//if (Save())
	//	GetBotOwner()->CastToClient()->Message(Chat::White, "%s saved.", GetCleanName());
	//else
	//	GetBotOwner()->CastToClient()->Message(Chat::White, "%s save failed!", GetCleanName());

	CalcBonuses();

	if (showtext) {
		GetBotOwner()->Message(Chat::Yellow, "%s has been updated.", GetCleanName());
		GetBotOwner()->Message(Chat::Yellow, "Level: %i HP: %i AC: %i Mana: %i STR: %i STA: %i DEX: %i AGI: %i INT: %i WIS: %i CHA: %i", GetLevel(), max_hp, GetAC(), max_mana, GetSTR(), GetSTA(), GetDEX(), GetAGI(), GetINT(), GetWIS(), GetCHA());
		GetBotOwner()->Message(Chat::Yellow, "Resists-- Magic: %i, Poison: %i, Fire: %i, Cold: %i, Disease: %i, Corruption: %i.",GetMR(),GetPR(),GetFR(),GetCR(),GetDR(),GetCorrup());
		// Test Code
		if (GetClass() == Class::Bard) {
			GetBotOwner()->Message(Chat::Yellow, "Bard Skills-- Brass: %i, Percussion: %i, Singing: %i, Stringed: %i, Wind: %i",
				GetSkill(EQ::skills::SkillBrassInstruments) + GetBrassMod(),
				GetSkill(EQ::skills::SkillPercussionInstruments) + GetPercMod(),
				GetSkill(EQ::skills::SkillSinging) + GetSingMod(),
				GetSkill(EQ::skills::SkillStringedInstruments) + GetStringMod(),
				GetSkill(EQ::skills::SkillWindInstruments) + GetWindMod());
			GetBotOwner()->Message(Chat::Yellow, "Bard Skill Mods-- Brass: %i, Percussion: %i, Singing: %i, Stringed: %i, Wind: %i", GetBrassMod(), GetPercMod(), GetSingMod(), GetStringMod(), GetWindMod());
		}
	}
}

bool Bot::CheckLoreConflict(const EQ::ItemData* item) {
	if (!item || !(item->LoreFlag))
		return false;

	if (item->LoreGroup == -1)	// Standard lore items; look everywhere except the shared bank, return the result
		return (m_inv.HasItem(item->ID, 0, invWhereWorn) != INVALID_INDEX);

	//If the item has a lore group, we check for other items with the same group and return the result
	return (m_inv.HasItemByLoreGroup(item->LoreGroup, invWhereWorn) != INVALID_INDEX);
}

bool EntityList::Bot_AICheckCloseBeneficialSpells(Bot* caster, uint8 iChance, float iRange, uint32 iSpellTypes) {

	if ((iSpellTypes & SPELL_TYPES_DETRIMENTAL) != 0) {
		LogError("[EntityList::Bot_AICheckCloseBeneficialSpells] detrimental spells requested");
		return false;
	}

	if (!caster || !caster->AI_HasSpells()) {
		return false;
	}

	if (iChance < 100) {
		uint8 tmp = zone->random.Int(1, 100);
		if (tmp > iChance)
			return false;
	}

	uint8 botCasterClass = caster->GetClass();

	if (iSpellTypes == SpellType_Heal)	{
		if (botCasterClass == Class::Cleric || botCasterClass == Class::Druid || botCasterClass == Class::Shaman) {
			// With a shared plan, score the whole unit (tanks from every raid
			// group included) instead of healing the first slot of our own
			// group under a threshold. bot_tactics.cpp.
			if (caster->GetTacticsPlan()) {
				return caster->TacticsHeal();
			}

			if (caster->IsRaidGrouped()) {
				Raid* raid = entity_list.GetRaidByBotName(caster->GetName());
				uint32 gid = raid ? raid->GetGroup(caster->GetName()) : RAID_GROUPLESS; // raid can be gone (removed from another zone)
				if (gid < MAX_RAID_GROUPS) {
					std::vector<RaidMember> raid_group_members = raid->GetRaidGroupMembers(gid);
					for (std::vector<RaidMember>::iterator iter = raid_group_members.begin(); iter != raid_group_members.end(); ++iter) {
						if (iter->member && !iter->member->qglobal) {
							if (iter->member->IsClient() && iter->member->GetHPRatio() < 90) {
								if (caster->AICastSpell(iter->member, 100, SpellType_Heal))
									return true;
							}
							else if ((iter->member->GetClass() == Class::Warrior || iter->member->GetClass() == Class::Paladin || iter->member->GetClass() == Class::ShadowKnight) && iter->member->GetHPRatio() < 95) {
								if (caster->AICastSpell(iter->member, 100, SpellType_Heal))
									return true;
							}
							else if (iter->member->GetClass() == Class::Enchanter && iter->member->GetHPRatio() < 80) {
								if (caster->AICastSpell(iter->member, 100, SpellType_Heal))
									return true;
							}
							else if (iter->member->GetHPRatio() < 70) {
								if (caster->AICastSpell(iter->member, 100, SpellType_Heal))
									return true;
							}

						}

						if (iter->member && !iter->member->qglobal && iter->member->HasPet() && iter->member->GetPet()->GetHPRatio() < 50) {
							if (iter->member->GetPet()->GetOwner() != caster && caster->IsEngaged() && iter->member->IsCasting() && iter->member->GetClass() != Class::Enchanter)
								continue;

							if (caster->AICastSpell(iter->member->GetPet(), 100, SpellType_Heal))
								return true;
						}
					}
				}
			}

			else if (caster->HasGroup()) {
				Group *g = caster->GetGroup();
				if (g) {
					for (int i = 0; i < MAX_GROUP_MEMBERS; i++) {
						if (g->members[i] && !g->members[i]->qglobal) {
							if (g->members[i]->IsClient() && g->members[i]->GetHPRatio() < 90) {
								if (caster->AICastSpell(g->members[i], 100, SpellType_Heal))
									return true;
							} else if ((g->members[i]->GetClass() == Class::Warrior || g->members[i]->GetClass() == Class::Paladin || g->members[i]->GetClass() == Class::ShadowKnight) && g->members[i]->GetHPRatio() < 95) {
								if (caster->AICastSpell(g->members[i], 100, SpellType_Heal))
									return true;
							} else if (g->members[i]->GetClass() == Class::Enchanter && g->members[i]->GetHPRatio() < 80) {
								if (caster->AICastSpell(g->members[i], 100, SpellType_Heal))
									return true;
							} else if (g->members[i]->GetHPRatio() < 70) {
								if (caster->AICastSpell(g->members[i], 100, SpellType_Heal))
									return true;
							}
						}

						if (g->members[i] && !g->members[i]->qglobal && g->members[i]->HasPet() && g->members[i]->GetPet()->GetHPRatio() < 50) {
							if (g->members[i]->GetPet()->GetOwner() != caster && caster->IsEngaged() && g->members[i]->IsCasting() && g->members[i]->GetClass() != Class::Enchanter )
								continue;

							if (caster->AICastSpell(g->members[i]->GetPet(), 100, SpellType_Heal))
								return true;
						}
					}
				}
			}
		}

		if ((botCasterClass == Class::Paladin || botCasterClass == Class::Beastlord || botCasterClass == Class::Ranger) && (caster->HasGroup() || caster->IsRaidGrouped())) {
			float hpRatioToHeal = 25.0f;
			switch(caster->GetBotStance()) {
			case Stance::Reactive:
			case Stance::Balanced:
				hpRatioToHeal = 50.0f;
				break;
			case Stance::Burn:
			case Stance::AEBurn:
				hpRatioToHeal = 20.0f;
				break;
			case Stance::Aggressive:
			case Stance::Efficient:
			default:
				hpRatioToHeal = 25.0f;
				break;
			}
			if (caster->IsRaidGrouped()) {
				if (auto raid = entity_list.GetRaidByBotName(caster->GetName())) {
					uint32 gid = raid->GetGroup(caster->GetName());
					if (gid < MAX_RAID_GROUPS) {
						std::vector<RaidMember> raid_group_members = raid->GetRaidGroupMembers(gid);
						for (std::vector<RaidMember>::iterator iter = raid_group_members.begin();
							 iter != raid_group_members.end(); ++iter) {
							if (iter->member && !iter->member->qglobal) {
								if (iter->member->IsClient() && iter->member->GetHPRatio() < hpRatioToHeal) {
									if (caster->AICastSpell(iter->member, 100, SpellType_Heal))
										return true;
								} else if (
									(iter->member->GetClass() == Class::Warrior || iter->member->GetClass() == Class::Paladin ||
									 iter->member->GetClass() == Class::ShadowKnight) &&
									iter->member->GetHPRatio() < hpRatioToHeal) {
									if (caster->AICastSpell(iter->member, 100, SpellType_Heal))
										return true;
								} else if (iter->member->GetClass() == Class::Enchanter &&
										   iter->member->GetHPRatio() < hpRatioToHeal) {
									if (caster->AICastSpell(iter->member, 100, SpellType_Heal))
										return true;
								} else if (iter->member->GetHPRatio() < hpRatioToHeal / 2) {
									if (caster->AICastSpell(iter->member, 100, SpellType_Heal))
										return true;
								}
							}

							if (iter->member && !iter->member->qglobal && iter->member->HasPet() &&
								iter->member->GetPet()->GetHPRatio() < 25) {
								if (iter->member->GetPet()->GetOwner() != caster && caster->IsEngaged() &&
									iter->member->IsCasting() && iter->member->GetClass() != Class::Enchanter)
									continue;

								if (caster->AICastSpell(iter->member->GetPet(), 100, SpellType_Heal))
									return true;
							}
						}
					}
				}
			}
			else if (caster->HasGroup()) {
				if (auto g = caster->GetGroup()) {
					for (int i = 0; i < MAX_GROUP_MEMBERS; i++) {
						if (g->members[i] && !g->members[i]->qglobal) {
							if (g->members[i]->IsClient() && g->members[i]->GetHPRatio() < hpRatioToHeal) {
								if (caster->AICastSpell(g->members[i], 100, SpellType_Heal))
									return true;
							} else if ((g->members[i]->GetClass() == Class::Warrior || g->members[i]->GetClass() == Class::Paladin ||
										g->members[i]->GetClass() == Class::ShadowKnight) &&
									   g->members[i]->GetHPRatio() < hpRatioToHeal) {
								if (caster->AICastSpell(g->members[i], 100, SpellType_Heal))
									return true;
							} else if (g->members[i]->GetClass() == Class::Enchanter &&
									   g->members[i]->GetHPRatio() < hpRatioToHeal) {
								if (caster->AICastSpell(g->members[i], 100, SpellType_Heal))
									return true;
							} else if (g->members[i]->GetHPRatio() < hpRatioToHeal / 2) {
								if (caster->AICastSpell(g->members[i], 100, SpellType_Heal))
									return true;
							}
						}

						if (g->members[i] && !g->members[i]->qglobal && g->members[i]->HasPet() &&
							g->members[i]->GetPet()->GetHPRatio() < 25) {
							if (g->members[i]->GetPet()->GetOwner() != caster && caster->IsEngaged() &&
								g->members[i]->IsCasting() && g->members[i]->GetClass() != Class::Enchanter)
								continue;

							if (caster->AICastSpell(g->members[i]->GetPet(), 100, SpellType_Heal))
								return true;
						}
					}
				}
			}
		}
	}

	if (iSpellTypes == SpellType_Buff) {
		uint8 chanceToCast = caster->IsEngaged() ? caster->GetChanceToCastBySpellType(SpellType_Buff) : 100;
		if (botCasterClass == Class::Bard) {
			if (caster->AICastSpell(caster, chanceToCast, SpellType_Buff)) {
				return true;
			} else
				return false;
		}

		// With a shared plan: our group, then the rest of the raid (bot_tactics.cpp).
		if (caster->GetTacticsPlan()) {
			return caster->TacticsBeneficial(SpellType_Buff, chanceToCast);
		}

		if (caster->IsRaidGrouped()) {
			Raid* raid = entity_list.GetRaidByBotName(caster->GetName());
			uint32 g = raid ? raid->GetGroup(caster->GetName()) : RAID_GROUPLESS; // raid can be gone (removed from another zone)
			if (g < MAX_RAID_GROUPS) {
				std::vector<RaidMember> raid_group_members = raid->GetRaidGroupMembers(g);
				for (std::vector<RaidMember>::iterator iter = raid_group_members.begin(); iter != raid_group_members.end(); ++iter) {
					if (iter->member) {
						if (caster->AICastSpell(iter->member, chanceToCast, SpellType_Buff) || caster->AICastSpell(iter->member->GetPet(), chanceToCast, SpellType_Buff))
							return true;
					}
				}
			}
		}
		if (caster->HasGroup()) {
			Group *g = caster->GetGroup();
			if (g) {
				for (int i = 0; i < MAX_GROUP_MEMBERS; i++) {
					if (g->members[i]) {
						if (caster->AICastSpell(g->members[i], chanceToCast, SpellType_Buff) || caster->AICastSpell(g->members[i]->GetPet(), chanceToCast, SpellType_Buff))
							return true;
					}
				}
			}
		}
	}

	if (iSpellTypes == SpellType_Cure) {
		// With a shared plan: our group, then anyone in the raid who needs it.
		if (caster->GetTacticsPlan()) {
			return caster->TacticsBeneficial(SpellType_Cure, caster->GetChanceToCastBySpellType(SpellType_Cure));
		}

		if (caster->IsRaidGrouped()) {
			Raid* raid = entity_list.GetRaidByBotName(caster->GetName());
			uint32 gid = raid ? raid->GetGroup(caster->GetName()) : RAID_GROUPLESS; // raid can be gone (removed from another zone)
			if (gid < MAX_RAID_GROUPS) {
				std::vector<RaidMember> raid_group_members = raid->GetRaidGroupMembers(gid);
				for (std::vector<RaidMember>::iterator iter = raid_group_members.begin(); iter != raid_group_members.end(); ++iter) {
					if (iter->member && caster->GetNeedsCured(iter->member)) {
						if (caster->AICastSpell(iter->member, caster->GetChanceToCastBySpellType(SpellType_Cure), SpellType_Cure))
							return true;
						else if (botCasterClass == Class::Bard) {
							return false;
						}
					}

					if (iter->member && iter->member->GetPet() && caster->GetNeedsCured(iter->member->GetPet())) {
						if (caster->AICastSpell(iter->member->GetPet(), (int)caster->GetChanceToCastBySpellType(SpellType_Cure) / 4, SpellType_Cure))
							return true;
					}
				}
			}
		}
		else if (caster->HasGroup()) {
			Group *g = caster->GetGroup();
			if (g) {
				for (int i = 0; i < MAX_GROUP_MEMBERS; i++) {
					if (g->members[i] && caster->GetNeedsCured(g->members[i])) {
						if (caster->AICastSpell(g->members[i], caster->GetChanceToCastBySpellType(SpellType_Cure), SpellType_Cure))
							return true;
						else if (botCasterClass == Class::Bard)
							return false;
					}

					if (g->members[i] && g->members[i]->GetPet() && caster->GetNeedsCured(g->members[i]->GetPet())) {
						if (caster->AICastSpell(g->members[i]->GetPet(), (int)caster->GetChanceToCastBySpellType(SpellType_Cure)/4, SpellType_Cure))
							return true;
					}
				}
			}
		}
	}

	if (iSpellTypes == SpellType_HateRedux) {
		if (!caster->IsEngaged())
			return false;

		if (caster->IsRaidGrouped()) {
			Raid* raid = entity_list.GetRaidByBotName(caster->GetName());
			uint32 gid = raid ? raid->GetGroup(caster->GetName()) : RAID_GROUPLESS; // raid can be gone (removed from another zone)
			if (gid < MAX_RAID_GROUPS) {
				std::vector<RaidMember> raid_group_members = raid->GetRaidGroupMembers(gid);
				for (std::vector<RaidMember>::iterator iter = raid_group_members.begin(); iter != raid_group_members.end(); ++iter) {
					if (iter->member && caster->GetNeedsHateRedux(iter->member)) {
						if (caster->AICastSpell(iter->member, caster->GetChanceToCastBySpellType(SpellType_HateRedux), SpellType_HateRedux))
							return true;
					}
				}
			}
		}
		else if (caster->HasGroup()) {
			Group *g = caster->GetGroup();
			if (g) {
				for (int i = 0; i < MAX_GROUP_MEMBERS; i++) {
					if (g->members[i] && caster->GetNeedsHateRedux(g->members[i])) {
						if (caster->AICastSpell(g->members[i], caster->GetChanceToCastBySpellType(SpellType_HateRedux), SpellType_HateRedux))
							return true;
					}
				}
			}
		}
	}

	if (iSpellTypes == SpellType_PreCombatBuff) {
		if (botCasterClass == Class::Bard || caster->IsEngaged())
			return false;

		//added raid check
		if (caster->IsRaidGrouped()) {
			Raid* raid = entity_list.GetRaidByBotName(caster->GetName());
			uint32 g = raid ? raid->GetGroup(caster->GetName()) : RAID_GROUPLESS; // raid can be gone (removed from another zone)
			if (g < MAX_RAID_GROUPS) {
				std::vector<RaidMember> raid_group_members = raid->GetRaidGroupMembers(g);
				for (std::vector<RaidMember>::iterator iter = raid_group_members.begin(); iter != raid_group_members.end(); ++iter) {
					if (iter->member &&
						(caster->AICastSpell(iter->member, iChance, SpellType_PreCombatBuff) ||
						caster->AICastSpell(iter->member->GetPet(), iChance, SpellType_PreCombatBuff))
					) {
						return true;
					}
				}
			}
		} else if (caster->HasGroup()) {
			const auto g = caster->GetGroup();
			if (g) {
				for (int i = 0; i < MAX_GROUP_MEMBERS; i++) {
					if (g->members[i]) {
						if (caster->AICastSpell(g->members[i], iChance, SpellType_PreCombatBuff) || caster->AICastSpell(g->members[i]->GetPet(), iChance, SpellType_PreCombatBuff))
							return true;
					}
				}
			}
		}
	}

	if (iSpellTypes == SpellType_InCombatBuff) {
		if (botCasterClass == Class::Bard) {
			if (caster->AICastSpell(caster, iChance, SpellType_InCombatBuff)) {
				return true;
			}
			else {
				return false;
			}
		}

		if (caster->HasGroup()) {
			Group* g = caster->GetGroup();
			if (g) {
				for (int i = 0; i < MAX_GROUP_MEMBERS; i++) {
					if (g->members[i]) {
						if (caster->AICastSpell(g->members[i], iChance, SpellType_InCombatBuff) || caster->AICastSpell(g->members[i]->GetPet(), iChance, SpellType_InCombatBuff)) {
							return true;
						}
					}
				}
			}
		}
	}

	return false;
}

Mob* EntityList::GetMobByBotID(uint32 botID) {
	Mob* Result = nullptr;
	if (botID > 0) {
		for (const auto& m: mob_list) {
			if (!m.second)
				continue;

			if (m.second->IsBot() && m.second->CastToBot()->GetBotID() == botID) {
				Result = m.second;
				break;
			}
		}
	}
	return Result;
}

Bot* EntityList::GetBotByBotID(uint32 botID) {
	Bot* Result = nullptr;
	if (botID > 0) {
		for (std::list<Bot*>::iterator botListItr = bot_list.begin(); botListItr != bot_list.end(); ++botListItr) {
			Bot* tempBot = *botListItr;
			if (tempBot && tempBot->GetBotID() == botID) {
				Result = tempBot;
				break;
			}
		}
	}
	return Result;
}

Bot* EntityList::GetBotByBotName(std::string_view botName) {
	Bot* Result = nullptr;
	if (!botName.empty()) {
		for (const auto b : bot_list) {
			if (b && std::string_view(b->GetName()) == botName) {
				Result = b;
				break;
			}
		}
	}
	return Result;
}

Client* EntityList::GetBotOwnerByBotEntityID(uint32 entity_id) {
	Client* c = nullptr;

	if (entity_id) {
		for (const auto& b : bot_list) {
			if (b && b->GetID() == entity_id) {
				c = b->GetBotOwner()->CastToClient();
				break;
			}
		}
	}

	return c;
}

Client* EntityList::GetBotOwnerByBotID(const uint32 bot_id)  {
	Client* c = nullptr;

	if (bot_id) {
		const auto owner_id = database.botdb.GetOwnerID(bot_id);
		if (owner_id) {
			c = GetClientByCharID(owner_id);
		}
	}

	return c;
}

void EntityList::AddBot(Bot *new_bot, bool send_spawn_packet, bool dont_queue) {
	if (new_bot) {
		new_bot->SetID(GetFreeID());
		bot_list.push_back(new_bot);
		mob_list.insert(std::pair<uint16, Mob*>(new_bot->GetID(), new_bot));

		if (parse->BotHasQuestSub(EVENT_SPAWN)) {
			parse->EventBot(EVENT_SPAWN, new_bot, nullptr, "", 0);
		}

		new_bot->SetSpawned();
		if (send_spawn_packet) {
			if (dont_queue) {
				EQApplicationPacket* outapp = new EQApplicationPacket();
				new_bot->CreateSpawnPacket(outapp);
				outapp->priority = 6;
				QueueClients(new_bot, outapp, true);
				safe_delete(outapp);
			} else {
				NewSpawn_Struct* ns = new NewSpawn_Struct;
				memset(ns, 0, sizeof(NewSpawn_Struct));
				new_bot->FillSpawnStruct(ns, new_bot);
				AddToSpawnQueue(new_bot->GetID(), &ns);
				safe_delete(ns);
			}
		}

		if (parse->HasQuestSub(ZONE_CONTROLLER_NPC_ID, EVENT_SPAWN_ZONE)) {
			new_bot->DispatchZoneControllerEvent(EVENT_SPAWN_ZONE, new_bot, "", 0, nullptr);
		}
	}
}

std::list<Bot*> EntityList::GetBotsByBotOwnerCharacterID(uint32 botOwnerCharacterID) {
	std::list<Bot*> Result;
	if (botOwnerCharacterID > 0) {
		for (std::list<Bot*>::iterator botListItr = bot_list.begin(); botListItr != bot_list.end(); ++botListItr) {
			Bot* tempBot = *botListItr;
			if (tempBot && tempBot->GetBotOwnerCharacterID() == botOwnerCharacterID)
				Result.push_back(tempBot);
		}
	}
	return Result;
}

bool EntityList::RemoveBot(uint16 entityID) {
	bool Result = false;
	if (entityID > 0) {
		for (std::list<Bot*>::iterator botListItr = bot_list.begin(); botListItr != bot_list.end(); ++botListItr) {
			Bot* tempBot = *botListItr;
			if (tempBot && tempBot->GetID() == entityID) {
				bot_list.erase(botListItr);
				Result = true;
				break;
			}
		}
	}
	return Result;
}

void EntityList::ShowSpawnWindow(Client* client, int Distance, bool NamedOnly) {
	const char *WindowTitle = "Bot Tracking Window";
	std::string WindowText;
	int LastCon = -1;
	int CurrentCon = 0;
	Mob* curMob = nullptr;
	uint32 array_counter = 0;

	for (const auto& m : mob_list) {
	curMob = m.second;
		if (curMob && DistanceNoZ(curMob->GetPosition(), client->GetPosition()) <= Distance) {
			if (curMob->IsTrackable()) {
				Mob* cur_entity = curMob;
				int Extras = (cur_entity->IsBot() || cur_entity->IsPet() || cur_entity->IsFamiliar() || cur_entity->IsClient());
				const char *const MyArray[] = {
					"a_","an_","Innkeep_","Barkeep_",
					"Guard_","Merchant_","Lieutenant_",
					"Banker_","Centaur_","Aviak_","Baker_",
					"Sir_","Armorer_","Deathfist_","Deputy_",
					"Sentry_","Sentinel_","Leatherfoot_",
					"Corporal_","goblin_","Bouncer_","Captain_",
					"orc_","fire_","inferno_","young_","cinder_",
					"flame_","gnomish_","CWG_","sonic_","greater_",
					"ice_","dry_","Priest_","dark-boned_",
					"Tentacle_","Basher_","Dar_","Greenblood_",
					"clockwork_","guide_","rogue_","minotaur_",
					"brownie_","Teir'","dark_","tormented_",
					"mortuary_","lesser_","giant_","infected_",
					"wharf_","Apprentice_","Scout_","Recruit_",
					"Spiritist_","Pit_","Royal_","scalebone_",
					"carrion_","Crusader_","Trooper_","hunter_",
					"decaying_","iksar_","klok_","templar_","lord_",
					"froglok_","war_","large_","charbone_","icebone_",
					"Vicar_","Cavalier_","Heretic_","Reaver_","venomous_",
					"Sheildbearer_","pond_","mountain_","plaguebone_","Brother_",
					"great_","strathbone_","briarweb_","strathbone_","skeletal_",
					"minion_","spectral_","myconid_","spurbone_","sabretooth_",
					"Tin_","Iron_","Erollisi_","Petrifier_","Burynai_",
					"undead_","decayed_","You_","smoldering_","gyrating_",
					"lumpy_","Marshal_","Sheriff_","Chief_","Risen_",
					"lascar_","tribal_","fungi_","Xi_","Legionnaire_",
					"Centurion_","Zun_","Diabo_","Scribe_","Defender_","Capt_",
					"blazing_","Solusek_","imp_","hexbone_","elementalbone_",
					"stone_","lava_","_",""
				};
				unsigned int MyArraySize;
				for ( MyArraySize = 0; true; MyArraySize++) {
					if (!(*(MyArray[MyArraySize])))
						break;
				}
				if (NamedOnly) {
					bool ContinueFlag = false;
					const char *CurEntityName = cur_entity->GetName();
					for (int Index = 0; Index < MyArraySize; Index++) {
						if (!strncasecmp(CurEntityName, MyArray[Index], strlen(MyArray[Index])) || (Extras)) {
							ContinueFlag = true;
							break;
						}
					}
					if (ContinueFlag)
						continue;
				}

				CurrentCon = client->GetLevelCon(cur_entity->GetLevel());
				if (CurrentCon != LastCon) {
					if (LastCon != -1)
						WindowText += "</c>";

					LastCon = CurrentCon;
					switch(CurrentCon) {
						case ConsiderColor::Green: {
							WindowText += "<c \"#00FF00\">";
							break;
						}
						case ConsiderColor::LightBlue: {
							WindowText += "<c \"#8080FF\">";
							break;
						}
						case ConsiderColor::DarkBlue: {
							WindowText += "<c \"#2020FF\">";
							break;
						}
						case ConsiderColor::Yellow: {
							WindowText += "<c \"#FFFF00\">";
							break;
						}
						case ConsiderColor::Red: {
							WindowText += "<c \"#FF0000\">";
							break;
						}
						default: {
							WindowText += "<c \"#FFFFFF\">";
							break;
						}
					}
				}
				WindowText += cur_entity->GetCleanName();
				WindowText += "<br>";
				if (strlen(WindowText.c_str()) > 4000) {
					WindowText += "</c><br><br>List truncated... too many mobs to display";
					break;
				}
			}
		}
	}
	WindowText += "</c>";
	client->SendPopupToClient(WindowTitle, WindowText.c_str());
	return;
}

/**
 * @param close_mobs
 * @param scanning_mob
 */
void EntityList::ScanCloseClientMobs(std::unordered_map<uint16, Mob*>& close_mobs, Mob* scanning_mob)
{
	float scan_range = RuleI(Range, MobCloseScanDistance) * RuleI(Range, MobCloseScanDistance);

	close_mobs.clear();

	for (auto& e : mob_list) {
		auto mob = e.second;

		if (!mob->IsClient()) {
			continue;
		}

		if (mob->GetID() <= 0) {
			continue;
		}

		float distance = DistanceSquared(scanning_mob->GetPosition(), mob->GetPosition());
		if (distance <= scan_range) {
			close_mobs.insert(std::pair<uint16, Mob*>(mob->GetID(), mob));
		}
		else if (mob->GetAggroRange() >= scan_range) {
			close_mobs.insert(std::pair<uint16, Mob*>(mob->GetID(), mob));
		}
	}

	LogAIScanCloseDetail("Close Client Mob List Size [{}] for mob [{}]", close_mobs.size(), scanning_mob->GetCleanName());
}

uint8 Bot::GetNumberNeedingHealedInGroup(uint8 hpr, bool includePets, Raid* raid) {

	uint8 need_healed = 0;
	if (HasGroup()) {

		auto group_members = GetGroup();
		if (group_members) {

			for (auto member : group_members->members) {
				if (member && !member->qglobal) {

					if (member->GetHPRatio() <= hpr) {
						need_healed++;
					}

					if (includePets && member->GetPet() && member->GetPet()->GetHPRatio() <= hpr) {
						need_healed++;
					}
				}
			}
		}
	}
	return GetNumberNeedingHealedInRaidGroup(need_healed, hpr, includePets, raid);
}

int Bot::GetRawACNoShield(int &shield_ac) {
	int ac = itembonuses.AC + spellbonuses.AC;
	shield_ac = 0;
	EQ::ItemInstance* inst = GetBotItem(EQ::invslot::slotSecondary);
	if (inst) {
		if (inst->GetItem()->ItemType == EQ::item::ItemTypeShield) {
			ac -= inst->GetItem()->AC;
			shield_ac = inst->GetItem()->AC;
			for (uint8 i = EQ::invaug::SOCKET_BEGIN; i <= EQ::invaug::SOCKET_END; i++) {
				if (inst->GetAugment(i)) {
					ac -= inst->GetAugment(i)->GetItem()->AC;
					shield_ac += inst->GetAugment(i)->GetItem()->AC;
				}
			}
		}
	}
	return ac;
}

uint32 Bot::CalcCurrentWeight() {
	const EQ::ItemData* TempItem = nullptr;
	EQ::ItemInstance* inst = nullptr;
	uint32 Total = 0;
	for (int i = EQ::invslot::EQUIPMENT_BEGIN; i <= EQ::invslot::EQUIPMENT_END; ++i) {
		inst = GetBotItem(i);
		if (inst) {
			TempItem = inst->GetItem();
			if (TempItem)
				Total += TempItem->Weight;
		}
	}

	float Packrat = ((float)spellbonuses.Packrat + (float)aabonuses.Packrat);
	if (Packrat > 0)
		Total = (uint32)((float)Total * (1.0f - ((Packrat * 1.0f) / 100.0f)));

	return Total;
}

int Bot::GroupLeadershipAAHealthEnhancement() {
	Group *g = GetGroup();

	if (!g || (g->GroupCount() < 3))
		return 0;

	switch(g->GetLeadershipAA(groupAAHealthEnhancement)) {
		case 0:
			return 0;
		case 1:
			return 30;
		case 2:
			return 60;
		case 3:
			return 100;
	}
	return 0;
}

int Bot::GroupLeadershipAAManaEnhancement() {
	Group *g = GetGroup();
	if (!g || (g->GroupCount() < 3))
		return 0;

	switch(g->GetLeadershipAA(groupAAManaEnhancement)) {
		case 0:
			return 0;
		case 1:
			return 30;
		case 2:
			return 60;
		case 3:
			return 100;
	}
	return 0;
}

int Bot::GroupLeadershipAAHealthRegeneration() {
	Group *g = GetGroup();
	if (!g || (g->GroupCount() < 3))
		return 0;

	switch(g->GetLeadershipAA(groupAAHealthRegeneration)) {
		case 0:
			return 0;
		case 1:
			return 4;
		case 2:
			return 6;
		case 3:
			return 8;
	}

	return 0;
}

int Bot::GroupLeadershipAAOffenseEnhancement() {
	Group *g = GetGroup();

	if (!g || (g->GroupCount() < 3))
		return 0;

	switch(g->GetLeadershipAA(groupAAOffenseEnhancement)) {
		case 0:
			return 0;
		case 1:
			return 10;
		case 2:
			return 19;
		case 3:
			return 28;
		case 4:
			return 34;
		case 5:
			return 40;
	}
	return 0;
}

bool Bot::GetNeedsTwitched(Mob* tar)
{
	bool needTwitched = false;
	if (!tar || tar == this) { // Exclude self
		return false;
	}
	if (tar)
	{
		if (tar->GetManaRatio() < RuleR(Bot, ManaTwitchThreshold))
		{
			needTwitched = true;
		}
	}

	return needTwitched;
}

bool Bot::GetNeedsCured(Mob *tar) {
	bool needCured = false;
	if (tar) {
		if (tar->FindType(SE_PoisonCounter) || tar->FindType(SE_DiseaseCounter) || tar->FindType(SE_CurseCounter) || tar->FindType(SE_CorruptionCounter)) {
			uint32 buff_count = tar->GetMaxTotalSlots();
			int buffsWithCounters = 0;
			needCured = true;
			for (unsigned int j = 0; j < buff_count; j++) {
				if (IsValidSpell(tar->GetBuffs()[j].spellid)) {
					if (CalculateCounters(tar->GetBuffs()[j].spellid) > 0) {
						buffsWithCounters++;
						if (buffsWithCounters == 1 && (tar->GetBuffs()[j].ticsremaining < 2 || (int32)((tar->GetBuffs()[j].ticsremaining * 6) / tar->GetBuffs()[j].counters) < 2)) {
							needCured = false;
							break;
						}
					}
				}
			}
		}
	}
	return needCured;
}

bool Bot::GetNeedsHateRedux(Mob *tar) {
	// This really should be a scalar function based in class Mob that returns 'this' state..but, is inline with current Bot coding...
	// TODO: Good starting point..but, can be refined..
	// TODO: Still awaiting bot spell rework..
	if (!tar || !tar->IsEngaged() || !tar->HasTargetReflection() || !tar->GetTarget()->IsNPC())
		return false;

	if (tar->IsBot()) {
		switch (tar->GetClass()) {
		case Class::Rogue:
			if (tar->CanFacestab() || tar->CastToBot()->m_evade_timer.Check(false))
				return false;
		case Class::Cleric:
		case Class::Druid:
		case Class::Shaman:
		case Class::Necromancer:
		case Class::Wizard:
		case Class::Magician:
		case Class::Enchanter:
			return true;
		default:
			return false;
		}
	}

	return false;
}

bool Bot::HasOrMayGetAggro() {
	bool mayGetAggro = false;
	if (GetTarget() && GetTarget()->GetHateTop()) {
		Mob *topHate = GetTarget()->GetHateTop();
		if (topHate == this)
			mayGetAggro = true;
		else {
			const int64 myHateAmt  = GetTarget()->GetHateAmount(this);
			const int64 topHateAmt = GetTarget()->GetHateAmount(topHate);

			// Over 90% of the top. (This was integer division: my / top was 0
			// until we matched the top, so it only fired once we had aggro.)
			if (myHateAmt > 0 && topHateAmt > 0 && myHateAmt * 100 > topHateAmt * 90)
				mayGetAggro = true;
		}
	}
	return mayGetAggro;
}

void Bot::SetDefaultBotStance() {
	_botStance = GetClass() == Class::Warrior ? Stance::Aggressive : Stance::Balanced;
}

void Bot::BotGroupSay(Mob* speaker, const char* msg, ...) {
	char buf[1000];
	va_list ap;
	va_start(ap, msg);
	vsnprintf(buf, 1000, msg, ap);
	va_end(ap);

	if (speaker->IsRaidGrouped()) {
		// In a raid, to the bot's player alone, as a tell: every player of the
		// raid heard it, wherever they were in the zone (the user, 2026-10-25).
		if (speaker->IsBot() && speaker->CastToBot()->GetBotOwner() && speaker->CastToBot()->GetBotOwner()->IsClient()) {
			speaker->CastToBot()->OwnerTell(buf);
			return;
		}
		Raid* r = entity_list.GetRaidByBotName(speaker->GetName());
		if (r) {
			for (const auto& m : r->members) {
				if (m.member && !m.is_bot) {
					m.member->FilteredMessageString(
						speaker,
						Chat::PetResponse,
						FilterSocials,
						GENERIC_SAY,
						speaker->GetCleanName(),
						buf
					);
				}
			}
		}
	}
	else if (speaker->HasGroup()) {
		Group* g = speaker->GetGroup();
		if (g) {
			for (auto& m : g->members) {
				if (m && !m->IsBot()) {
					m->FilteredMessageString(
						speaker,
						Chat::PetResponse,
						FilterSocials,
						GENERIC_SAY,
						speaker->GetCleanName(),
						buf
					);
				}
			}
		}
	}
	else {
		//speaker->Say("%s", buf);
		speaker->GetOwner()->FilteredMessageString(
			speaker,
			Chat::PetResponse,
			FilterSocials,
			GENERIC_SAY,
			speaker->GetCleanName(),
			buf
		);
	}
}

bool Bot::UseDiscipline(uint32 spell_id, uint32 target) {
	if (!IsValidSpell(spell_id)) {
		BotGroupSay(this, "Not a valid spell.");
		return false;
	}

	const SPDat_Spell_Struct &spell = spells[spell_id];
	uint8 level_to_use = spell.classes[GetClass() - 1];
	if (level_to_use == 255 || level_to_use > GetLevel()) {
		return false;
	}

	if (GetEndurance() > spell.endurance_cost)
		SetEndurance(GetEndurance() - spell.endurance_cost);
	else
		return false;

	if (spell.recast_time > 0) {
		if (CheckDisciplineReuseTimer(spell_id)) {
			if (spells[spell_id].timer_id > 0) {
				// One minute less per level above the one it is learned at, as for a player
				SetDisciplineReuseTimer(
					spell_id,
					GetDisciplineReuseTime(CalcSpellRecastTimer(spell_id) / 1000, GetLevel(), level_to_use) * 1000
				);
			}
		} else {
			uint32 remaining_time = (GetDisciplineReuseRemainingTime(spell_id) / 1000);
			OwnerMessage(
				fmt::format(
					"I can use this discipline in {}.",
					Strings::SecondsToTime(remaining_time)
				)
			);
			return false;
		}
	}

	if (IsCasting())
		InterruptSpell();

	CastSpell(spell_id, target, EQ::spells::CastingSlot::Discipline);
	return true;
}

// new healrotation code
bool Bot::CreateHealRotation(uint32 interval_ms, bool fast_heals, bool adaptive_targeting, bool casting_override)
{
	if (IsHealRotationMember())
		return false;
	if (!IsHealRotationMemberClass(GetClass()))
		return false;

	m_member_of_heal_rotation = std::make_shared<HealRotation>(this, interval_ms, fast_heals, adaptive_targeting, casting_override);

	return IsHealRotationMember();
}

bool Bot::DestroyHealRotation()
{
	if (!IsHealRotationMember())
		return true;

	m_member_of_heal_rotation->ClearTargetPool();
	m_member_of_heal_rotation->ClearMemberPool();

	return !IsHealRotationMember();
}

bool Bot::JoinHealRotationMemberPool(std::shared_ptr<HealRotation>* heal_rotation)
{
	if (IsHealRotationMember())
		return false;
	if (!heal_rotation->use_count())
		return false;
	if (!(*heal_rotation))
		return false;
	if (!IsHealRotationMemberClass(GetClass()))
		return false;

	if (!(*heal_rotation)->AddMemberToPool(this))
		return false;

	m_member_of_heal_rotation = *heal_rotation;

	return true;
}

bool Bot::LeaveHealRotationMemberPool()
{
	if (!IsHealRotationMember()) {
		m_member_of_heal_rotation.reset();
		return true;
	}

	m_member_of_heal_rotation->RemoveMemberFromPool(this);
	m_member_of_heal_rotation.reset();

	return !IsHealRotationMember();
}

bool Bot::UseHealRotationFastHeals()
{
	if (!IsHealRotationMember())
		return false;

	return m_member_of_heal_rotation->FastHeals();
}

bool Bot::UseHealRotationAdaptiveTargeting()
{
	if (!IsHealRotationMember())
		return false;

	return m_member_of_heal_rotation->AdaptiveTargeting();
}

bool Bot::IsHealRotationActive()
{
	if (!IsHealRotationMember())
		return false;

	return m_member_of_heal_rotation->IsActive();
}

bool Bot::IsHealRotationReady()
{
	if (!IsHealRotationMember())
		return false;

	return m_member_of_heal_rotation->CastingReady();
}

bool Bot::IsHealRotationCaster()
{
	if (!IsHealRotationMember())
		return false;

	return (m_member_of_heal_rotation->CastingMember() == this);
}

bool Bot::HealRotationPokeTarget()
{
	if (!IsHealRotationMember())
		return false;

	return m_member_of_heal_rotation->PokeCastingTarget();
}

Mob* Bot::HealRotationTarget()
{
	if (!IsHealRotationMember())
		return nullptr;

	return m_member_of_heal_rotation->CastingTarget();
}

bool Bot::AdvanceHealRotation(bool use_interval)
{
	if (!IsHealRotationMember())
		return false;

	return m_member_of_heal_rotation->AdvanceRotation(use_interval);
}

bool Bot::IsMyHealRotationSet()
{
	if (!IsHealRotationMember())
		return false;
	if (!m_member_of_heal_rotation->IsActive() && !m_member_of_heal_rotation->IsHOTActive())
		return false;
	if (!m_member_of_heal_rotation->CastingReady())
		return false;
	if (m_member_of_heal_rotation->CastingMember() != this)
		return false;
	if (m_member_of_heal_rotation->MemberIsCasting(this))
		return false;
	if (!m_member_of_heal_rotation->PokeCastingTarget())
		return false;

	return true;
}

bool Bot::AmICastingForHealRotation()
{
	if (!IsHealRotationMember())
		return false;

	return m_member_of_heal_rotation->MemberIsCasting(this);
}

void Bot::SetMyCastingForHealRotation(bool flag)
{
	if (!IsHealRotationMember())
		return;

	m_member_of_heal_rotation->SetMemberIsCasting(this, flag);
}

bool Bot::DyeArmor(int16 slot_id, uint32 rgb, bool all_flag, bool save_flag)
{
	if (all_flag) {
		if (slot_id != INVALID_INDEX)
			return false;

		for (uint8 i = EQ::textures::textureBegin; i < EQ::textures::weaponPrimary; ++i) {
			uint8 inv_slot = EQ::InventoryProfile::CalcSlotFromMaterial(i);
			EQ::ItemInstance* inst = m_inv.GetItem(inv_slot);
			if (!inst)
				continue;

			inst->SetColor(rgb);
			SendWearChange(i);
		}
	}
	else {
		uint8 mat_slot = EQ::InventoryProfile::CalcMaterialFromSlot(slot_id);
		if (mat_slot == EQ::textures::materialInvalid || mat_slot >= EQ::textures::weaponPrimary)
			return false;

		EQ::ItemInstance* inst = m_inv.GetItem(slot_id);
		if (!inst)
			return false;

		inst->SetColor(rgb);
		SendWearChange(mat_slot);
	}

	if (save_flag) {
		int16 save_slot = slot_id;
		if (all_flag)
			save_slot = -2;

		if (!database.botdb.SaveEquipmentColor(GetBotID(), save_slot, rgb)) {
			return false;
		}
	}

	return true;
}

void Bot::SetFeigned(bool in_feigned, Bot* b) {
	if (in_feigned)
	{
		entity_list.ClearFeignAggro(b);
		forget_timer.Start(FeignMemoryDuration);
	}
	else {
		forget_timer.Disable();
	}

	// Up again: the feign was only an appearance packet (Animation::Lying, see
	// ExecuteFeignDeath), so stand where the client can see it. Without this
	// the FD puller re-tagged and walked about lying down, and every later
	// feign was the same packet to the client: Kael 2026-10-24, two minutes
	// of a monk "sliding on the floor" that never seemed to feign.
	const bool was_feigned = feigned;
	feigned = in_feigned;
	if (was_feigned && !in_feigned && GetHP() > 0) {
		SetAppearance(eaStanding);
	}
}

void Bot::Signal(int signal_id)
{
	if (parse->BotHasQuestSub(EVENT_SIGNAL)) {
		parse->EventBot(EVENT_SIGNAL, this, nullptr, std::to_string(signal_id), 0);
	}
}

void Bot::SendPayload(int payload_id, std::string payload_value)
{
	if (parse->BotHasQuestSub(EVENT_PAYLOAD)) {
		const auto& export_string = fmt::format("{} {}", payload_id, payload_value);

		parse->EventBot(EVENT_PAYLOAD, this, nullptr, export_string, 0);
	}
}

void Bot::OwnerMessage(const std::string& message)
{
	if (!GetBotOwner() || !GetBotOwner()->IsClient()) {
		return;
	}

	GetBotOwner()->Message(
		Chat::Tell,
		fmt::format(
			"{} tells you, '{}'",
			GetCleanName(),
			message
		).c_str()
	);
}

bool Bot::CheckDataBucket(std::string bucket_name, const std::string& bucket_value, uint8 bucket_comparison)
{
	if (!bucket_name.empty() && !bucket_value.empty()) {
		// try to fetch from bot first
		DataBucketKey k = GetScopedBucketKeys();
		k.key = bucket_name;

		auto b = DataBucket::GetData(k);
		if (b.value.empty() && GetBotOwner()) {
			// fetch from owner
			k = GetBotOwner()->GetScopedBucketKeys();
			k.key = bucket_name;

			b = DataBucket::GetData(k);
			if (b.value.empty()) {
				return false;
			}
		}

		if (zone->CompareDataBucket(bucket_comparison, bucket_value, b.value)) {
			return true;
		}
	}

	return false;
}

int Bot::GetExpansionBitmask()
{
	if (m_expansion_bitmask >= 0) {
		return m_expansion_bitmask;
	}

	return RuleI(Bots, BotExpansionSettings);
}

void Bot::SetExpansionBitmask(int expansion_bitmask, bool save)
{
	m_expansion_bitmask = expansion_bitmask;

	if (save) {
		if (!database.botdb.SaveExpansionBitmask(GetBotID(), expansion_bitmask)) {
			if (GetBotOwner() && GetBotOwner()->IsClient()) {
				GetBotOwner()->CastToClient()->Message(
					Chat::White,
					fmt::format(
						"Failed to save expansion bitmask for {}.",
						GetCleanName()
					).c_str()
				);
			}
		}
	}

	//LoadAAs();
}

void Bot::SetBotEnforceSpellSetting(bool enforce_spell_settings, bool save)
{
	m_enforce_spell_settings = enforce_spell_settings;

	if (save) {
		if (!database.botdb.SaveEnforceSpellSetting(GetBotID(), enforce_spell_settings)) {
			if (GetBotOwner() && GetBotOwner()->IsClient()) {
				GetBotOwner()->CastToClient()->Message(
					Chat::White,
					fmt::format(
						"Failed to save enforce spell settings for {}.",
						GetCleanName()
					).c_str()
				);
			}
		}
	}
	LoadBotSpellSettings();
	AI_AddBotSpells(GetBotSpellID());
}

bool Bot::AddBotSpellSetting(uint16 spell_id, BotSpellSetting* bs)
{
	if (!IsValidSpell(spell_id) || !bs) {
		return false;
	}

	auto obs = GetBotSpellSetting(spell_id);
	if (obs) {
		return false;
	}

	auto s = BotSpellSettingsRepository::NewEntity();

	s.spell_id = spell_id;
	s.bot_id = GetBotID();

	s.priority = bs->priority;
	s.min_hp = bs->min_hp;
	s.max_hp = bs->max_hp;
	s.is_enabled = bs->is_enabled;

	const auto& nbs = BotSpellSettingsRepository::InsertOne(content_db, s);
	if (!nbs.id) {
		return false;
	}

	LoadBotSpellSettings();
	return true;
}

bool Bot::DeleteBotSpellSetting(uint16 spell_id)
{
	if (!IsValidSpell(spell_id)) {
		return false;
	}

	auto bs = GetBotSpellSetting(spell_id);
	if (!bs) {
		return false;
	}

	BotSpellSettingsRepository::DeleteWhere(
		content_db,
		fmt::format(
			"bot_id = {} AND spell_id = {}",
			GetBotID(),
			spell_id
		)
	);
	LoadBotSpellSettings();
	return true;
}

BotSpellSetting* Bot::GetBotSpellSetting(uint16 spell_id)
{
	if (!IsValidSpell(spell_id) || !bot_spell_settings.count(spell_id)) {
		return nullptr;
	}

	auto b = bot_spell_settings.find(spell_id);
	if (b != bot_spell_settings.end()) {
		return &b->second;
	}

	return nullptr;
}

void Bot::ListBotSpells(uint8 min_level)
{
	auto bot_owner = GetBotOwner();
	if (!bot_owner) {
		return;
	}

	if (AIBot_spells.empty() && AIBot_spells_enforced.empty()) {
		bot_owner->Message(
			Chat::White,
			fmt::format(
				"{} has no AI Spells.",
				GetCleanName()
			).c_str()
		);
		return;
	}

	auto spell_count = 0;
	auto spell_number = 1;

	for (const auto& s : (GetBotEnforceSpellSetting()) ? AIBot_spells_enforced : AIBot_spells) {
		auto b = bot_spell_settings.find(s.spellid);
		if (b == bot_spell_settings.end() && s.minlevel >= min_level) {
			bot_owner->Message(
				Chat::White,
				fmt::format(
					"Spell {} | Spell: {} | Add Spell: {}",
					spell_number,
					Saylink::Silent(
						fmt::format("^spellinfo {}", s.spellid),
						spells[s.spellid].name
					),
					Saylink::Silent(
						fmt::format("^spellsettingsadd {} {} {} {}", s.spellid, s.priority, s.min_hp, s.max_hp), "Add")
				).c_str()
			);

			spell_count++;
			spell_number++;
		}
	}

	bot_owner->Message(
		Chat::White,
		fmt::format(
			"{} has {} AI Spell{}.",
			GetCleanName(),
			spell_count,
			spell_count != 1 ? "s" :""
		).c_str()
	);
}

void Bot::ListBotSpellSettings()
{
	auto bot_owner = GetBotOwner();
	if (!bot_owner) {
		return;
	}

	if (!bot_spell_settings.size()) {
		bot_owner->Message(
			Chat::White,
			fmt::format(
				"{} does not have any spell settings.",
				GetCleanName()
			).c_str()
		);
		return;
	}

	auto setting_count = 0;
	auto setting_number = 1;

	for (const auto& bs : bot_spell_settings) {
		bot_owner->Message(
			Chat::White,
			fmt::format(
				"Setting {} | Spell: {} | State: {} | {}",
				setting_number,
				Saylink::Silent(fmt::format("^spellinfo {}", bs.first), spells[bs.first].name),
				Saylink::Silent(
					fmt::format("^spellsettingstoggle {} {}",
					bs.first, bs.second.is_enabled ? "False" : "True"),
					bs.second.is_enabled ? "Enabled" : "Disabled"
				),
				Saylink::Silent(fmt::format("^spellsettingsdelete {}", bs.first), "Remove")
			).c_str()
		);

		setting_count++;
		setting_number++;
	}

	bot_owner->Message(
		Chat::White,
		fmt::format(
			"{} has {} spell setting{}.",
			GetCleanName(),
			setting_count,
			setting_count != 1 ? "s" : ""
		).c_str()
	);
}

void Bot::LoadBotSpellSettings()
{
	bot_spell_settings.clear();

	auto s = BotSpellSettingsRepository::GetWhere(content_db, fmt::format("bot_id = {}", GetBotID()));
	if (s.empty()) {
		return;
	}

	for (const auto& e : s) {
		BotSpellSetting b;

		b.priority = e.priority;
		b.min_hp = e.min_hp;
		b.max_hp = e.max_hp;
		b.is_enabled = e.is_enabled;
		bot_spell_settings[e.spell_id] = b;
	}
}

bool Bot::UpdateBotSpellSetting(uint16 spell_id, BotSpellSetting* bs)
{
	if (!IsValidSpell(spell_id) || !bs) {
		return false;
	}

	auto s = BotSpellSettingsRepository::NewEntity();

	s.spell_id = spell_id;
	s.bot_id = GetBotID();
	s.priority = bs->priority;
	s.min_hp = bs->min_hp;
	s.max_hp = bs->max_hp;
	s.is_enabled = bs->is_enabled;

	auto obs = GetBotSpellSetting(spell_id);
	if (!obs) {
		return false;
	}

	if (!BotSpellSettingsRepository::UpdateSpellSetting(content_db, s)) {
		return false;
	}

	LoadBotSpellSettings();
	return true;
}

std::string Bot::GetHPString(int8 min_hp, int8 max_hp)
{
	std::string hp_string = "Any";
	if (min_hp && max_hp) {
		hp_string = fmt::format(
			"{}%% to {}%%",
			min_hp,
			max_hp
		);
	} else if (min_hp && !max_hp) {
		hp_string = fmt::format(
			"{}%% to 100%%",
			min_hp
		);
	} else if (!min_hp && max_hp) {
		hp_string = fmt::format(
			"1%% to {}%%",
			max_hp
		);
	}

	return hp_string;
}

void Bot::SetBotArcherySetting(bool bot_archer_setting, bool save)
{
	m_bot_archery_setting = bot_archer_setting;
	if (save) {
		if (!database.botdb.SaveBotArcherSetting(GetBotID(), bot_archer_setting)) {
			if (GetBotOwner() && GetBotOwner()->IsClient()) {
				GetBotOwner()->CastToClient()->Message(
					Chat::White,
					fmt::format(
						"Failed to save archery settings for {}.",
						GetCleanName()
					).c_str()
				);
			}
		}
	}
}

std::vector<Mob*> Bot::GetApplySpellList(
	ApplySpellType apply_type,
	bool allow_pets,
	bool is_raid_group_only
) {
	std::vector<Mob*> l;

	if (apply_type == ApplySpellType::Raid && IsRaidGrouped()) {
		auto* r = GetRaid();
		if (r) {
			auto group_id = r->GetGroup(GetCleanName());
			if (EQ::ValueWithin(group_id, 0, (MAX_RAID_GROUPS - 1))) {
				for (const auto& m: r->members) {
					if (m.is_bot) {
						continue;
					}
					if (m.member && m.member->IsClient() &&
						(!is_raid_group_only || r->GetGroup(m.member) == group_id)) {
						l.push_back(m.member);

						if (allow_pets && m.member->HasPet()) {
							l.push_back(m.member->GetPet());
						}

						const auto& sbl = entity_list.GetBotListByCharacterID(m.member->CharacterID());
						for (const auto& b: sbl) {
							l.push_back(b);
						}
					}
				}
			}
		}
	} else if (apply_type == ApplySpellType::Group && IsGrouped()) {
		auto* g = GetGroup();
		if (g) {
			for (auto i = 0; i < MAX_GROUP_MEMBERS; i++) {
				auto* m = g->members[i];
				if (m && m->IsClient()) {
					l.push_back(m->CastToClient());

					if (allow_pets && m->HasPet()) {
						l.push_back(m->GetPet());
					}
					const auto& sbl = entity_list.GetBotListByCharacterID(m->CastToClient()->CharacterID());
					for (const auto& b : sbl) {
						l.push_back(b);
					}
				}
			}
		}
	} else {
		l.push_back(this);

		if (allow_pets && HasPet()) {
			l.push_back(GetPet());
		}
		const auto& sbl = entity_list.GetBotListByCharacterID(CharacterID());
		for (const auto& b : sbl) {
			l.push_back(b);
		}
	}

	return l;
}

void Bot::ApplySpell(
	int spell_id,
	int duration,
	int level,
	ApplySpellType apply_type,
	bool allow_pets,
	bool is_raid_group_only
) {
	const auto& l = GetApplySpellList(apply_type, allow_pets, is_raid_group_only);

	for (const auto& m : l) {
		m->ApplySpellBuff(spell_id, duration, level);
	}
}

void Bot::SetSpellDuration(
	int spell_id,
	int duration,
	int level,
	ApplySpellType apply_type,
	bool allow_pets,
	bool is_raid_group_only
) {
	const auto& l = GetApplySpellList(apply_type, allow_pets, is_raid_group_only);

	for (const auto& m : l) {
		m->SetBuffDuration(spell_id, duration, level);
	}
}

void Bot::Escape()
{
	entity_list.RemoveFromTargets(this, true);
	SetInvisible(Invisibility::Invisible);
}

void Bot::Fling(float value, float target_x, float target_y, float target_z, bool ignore_los, bool clip_through_walls, bool calculate_speed) {
	BuffFadeByEffect(SE_Levitate);
	if (CheckLosFN(target_x, target_y, target_z, 6.0f) || ignore_los) {
		auto p = new EQApplicationPacket(OP_Fling, sizeof(fling_struct));
		auto* f = (fling_struct*) p->pBuffer;

		if (!calculate_speed) {
			f->speed_z = value;
		} else {
			auto speed = 1.0f;
			const auto distance = CalculateDistance(target_x, target_y, target_z);

			auto z_diff = target_z - GetZ();
			if (z_diff != 0.0f) {
				speed += std::abs(z_diff) / 12.0f;
			}

			speed += distance / 200.0f;

			speed++;

			speed = std::abs(speed);

			f->speed_z = speed;
		}

		f->collision = clip_through_walls ? 0 : -1;
		f->travel_time = -1;
		f->unk3 = 1;
		f->disable_fall_damage = 1;
		f->new_y = target_y;
		f->new_x = target_x;
		f->new_z = target_z;
		p->priority = 6;
		GetBotOwner()->CastToClient()->FastQueuePacket(&p);
	}
}

// This should return the combined AC of all the items the Bot is wearing.
int32 Bot::GetRawItemAC()
{
	int32 Total = 0;
	// this skips MainAmmo..add an '=' conditional if that slot is required (original behavior)
	for (int16 slot_id = EQ::invslot::BONUS_BEGIN; slot_id <= EQ::invslot::BONUS_STAT_END; slot_id++) {
		const EQ::ItemInstance* inst = m_inv[slot_id];
		if (inst && inst->IsClassCommon()) {
			Total += inst->GetItem()->AC;
		}
	}
	return Total;
}

void Bot::SendSpellAnim(uint16 target_id, uint16 spell_id)
{
	if (!target_id || !IsValidSpell(spell_id)) {
		return;
	}

	EQApplicationPacket app(OP_Action, sizeof(Action_Struct));
	auto* a = (Action_Struct*) app.pBuffer;

	a->target      = target_id;
	a->source      = GetID();
	a->type        = 231;
	a->spell       = spell_id;
	a->hit_heading = GetHeading();

	app.priority = 1;
	entity_list.QueueCloseClients(this, &app, false, RuleI(Range, SpellParticles));
}

float Bot::GetBotCasterMaxRange(float melee_distance_max, Mob* tar) {// Calculate caster distances
	float caster_distance_max = 0.0f;
	float caster_distance_min = 0.0f;
	float caster_distance = 0.0f;

	caster_distance_max = GetBotCasterRange() * GetBotCasterRange();
	if (!GetBotCasterRange() && GetLevel() >= GetStopMeleeLevel() && GetClass() >= Class::Warrior && GetClass() <= Class::Berserker) {
		caster_distance_max = MAX_CASTER_DISTANCE[GetClass() - 1];

		// A raid's healers stand well back (bot_tactics.cpp); ^casterrange wins.
		if (const float standoff = TacticsHealerStandoff(); standoff > 0.0f) {
			caster_distance_max = standoff * standoff;
		}
	}
	if (caster_distance_max) {
		caster_distance_min = melee_distance_max;
		if (caster_distance_max <= caster_distance_min) {
			caster_distance_max = caster_distance_min * 1.25f;
		}
	}

	// A mob that spells only reach from its melee range (bot_tactics.cpp): inside
	// it. The line above put every caster at 67 from a dragon whose range is 60.
	// Over ^casterrange too: from further out nothing lands.
	if (const float belly = caster_distance_max > 0.0f ? TacticsBellyReach(tar) : 0.0f; belly > 0.0f) {
		// One that area-rampages as well: right at the edge, never closer.
		caster_distance_max = TacticsStripReach(tar) > 0.0f ? belly * belly : std::min(caster_distance_max, belly * belly);
	}
	return caster_distance_max;
}


int32 Bot::CalcItemATKCap()
{
	return RuleI(Character, ItemATKCap) + itembonuses.ItemATKCap + spellbonuses.ItemATKCap + aabonuses.ItemATKCap;
}

bool Bot::CheckSpawnConditions(Client* c) {

	if (c->GetFeigned()) {
		c->Message(Chat::White, "You cannot spawn a bot-group while feigned.");
		return false;
	}

	Raid* raid = entity_list.GetRaidByClient(c);
	if (raid && raid->IsEngaged()) {
		//c->Message(Chat::White, "You cannot spawn bots while your raid is engaged.");
		//return false;
	}

	auto* owner_group = c->GetGroup();
	if (owner_group) {
		std::list<Client*> member_list;
		owner_group->GetClientList(member_list);
		member_list.remove(nullptr);

		for (auto member_iter : member_list) {
			if (member_iter->IsEngaged() || member_iter->GetAggroCount() > 0) {
				//c->Message(Chat::White, "You cannot spawn bots while your group is engaged,");
				//return false;
			}
		}
	} else {
		if (c->GetAggroCount() > 0) {
			//c->Message(Chat::White, "You cannot spawn bots while you are engaged,");
			//return false;
		}
	}

	return true;
}

void Bot::AddBotStartingItems(uint16 race_id, uint8 class_id)
{
	if (!IsPlayerRace(race_id) || !IsPlayerClass(class_id)) {
		return;
	}

	const uint16 race_bitmask  = GetPlayerRaceBit(race_id);
	const uint16 class_bitmask = GetPlayerClassBit(class_id);

	const auto& l = BotStartingItemsRepository::GetWhere(
		content_db,
		fmt::format(
			"(races & {} OR races = 0) AND "
			"(classes & {} OR classes = 0) {}",
			race_bitmask,
			class_bitmask,
			ContentFilterCriteria::apply()
		)
	);

	if (l.empty()) {
		return;
	}

	std::vector<BotInventoriesRepository::BotInventories> v;

	for (const auto& e : l) {
		if (
			CanClassEquipItem(e.item_id) &&
			(CanRaceEquipItem(e.item_id) || RuleB(Bots, AllowBotEquipAnyRaceGear))
		) {
			auto i = BotInventoriesRepository::NewEntity();

			i.bot_id       = GetBotID();
			i.slot_id      = e.slot_id;
			i.item_id      = e.item_id;
			i.inst_charges = e.item_charges;
			i.augment_1    = e.augment_one;
			i.augment_2    = e.augment_two;
			i.augment_3    = e.augment_three;
			i.augment_4    = e.augment_four;
			i.augment_5    = e.augment_five;
			i.augment_6    = e.augment_six;

			v.emplace_back(i);
		}
	}

	if (!v.empty()) {
		BotInventoriesRepository::InsertMany(content_db, v);
	}
}

void Bot::SetSpellRecastTimer(uint16 spell_id, int32 recast_delay) {
	if (!IsValidSpell(spell_id)) {
		OwnerMessage("Failed to set spell recast timer.");
		return;
	}

	if (!recast_delay) {
		recast_delay = CalcSpellRecastTimer(spell_id);
	}

	if (CheckSpellRecastTimer(spell_id)) {
		BotTimer_Struct t;

		t.timer_id    = spells[ spell_id ].timer_id;
		t.timer_value = (Timer::GetCurrentTime() + recast_delay);
		t.recast_time = recast_delay;
		t.is_spell    = true;
		t.is_disc     = false;
		t.spell_id    = spells[ spell_id ].id;
		t.is_item     = false;
		t.item_id     = 0;

		bot_timers.push_back(t);
	} else {
		if (!bot_timers.empty()) {
			for (int i = 0; i < bot_timers.size(); i++) {
				if (
					bot_timers[i].is_spell &&
					(
						(
							spells[spell_id].timer_id != 0 &&
							spells[spell_id].timer_id == bot_timers[ i ].timer_id
						) ||
						bot_timers[i].spell_id == spell_id
					)
				) {
					bot_timers[i].timer_value = (Timer::GetCurrentTime() + recast_delay);
					bot_timers[i].recast_time = recast_delay;
					break;
				}
			}
		}
	}
}

uint32 Bot::GetSpellRecastTimer(uint16 spell_id)
{
	uint32 result = 0;

	if (spell_id && !IsValidSpell(spell_id)) {
		OwnerMessage("Failed to get spell recast timer.");
		return result;
	}

	if (!bot_timers.empty()) {
		for (int i = 0; i < bot_timers.size(); i++) {
			if (
				bot_timers[i].is_spell &&
				(
					!spell_id ||
					(
						(
							spells[spell_id].timer_id != 0 &&
							spells[spell_id].timer_id == bot_timers[i].timer_id
						) ||
						bot_timers[i].spell_id == spell_id
					)
				)
			) {
				result = bot_timers[i].timer_value;
				break;
			}
		}
	}

	return result;
}

uint32 Bot::GetSpellRecastRemainingTime(uint16 spell_id)
{
	uint32 result = 0;

	if (GetSpellRecastTimer(spell_id) > Timer::GetCurrentTime()) {
		result = (GetSpellRecastTimer(spell_id) - Timer::GetCurrentTime());
	}

	return result;
}

bool Bot::CheckSpellRecastTimer(uint16 spell_id)
{
	ClearExpiredTimers();

	if (spell_id && !IsValidSpell(spell_id)) {
		OwnerMessage("Failed to check spell recast timer.");
		return false;
	}

	if (GetSpellRecastTimer(spell_id) < Timer::GetCurrentTime()) {
		return true;
	}

	return false;
}

void Bot::SetDisciplineReuseTimer(uint16 spell_id, int32 reuse_timer)
{
	if (!IsValidSpell(spell_id)) {
		OwnerMessage("Failed to set discipline reuse timer.");
		return;
	}

	if (!reuse_timer) {
		reuse_timer = CalcSpellRecastTimer(spell_id);
	}

	if (CheckDisciplineReuseTimer(spell_id)) {
		BotTimer_Struct t;

		t.timer_id    = spells[ spell_id ].timer_id;
		t.timer_value = (Timer::GetCurrentTime() + reuse_timer);
		t.recast_time = reuse_timer;
		t.is_spell    = false;
		t.is_disc     = true;
		t.spell_id    = spells[ spell_id ].id;
		t.is_item     = false;
		t.item_id     = 0;

		bot_timers.push_back(t);
	} else {
		if (!bot_timers.empty()) {
			for (int i = 0; i < bot_timers.size(); i++) {
				if (
					bot_timers[i].is_disc &&
					(
						(
							spells[spell_id].timer_id != 0 &&
							spells[spell_id].timer_id == bot_timers[i].timer_id
						) ||
						bot_timers[i].spell_id == spell_id
					)
				) {
					bot_timers[i].timer_value = (Timer::GetCurrentTime() + reuse_timer);
					bot_timers[i].recast_time = reuse_timer;
					break;
				}
			}
		}
	}
}

uint32 Bot::GetDisciplineReuseTimer(uint16 spell_id)
{
	uint32 result = 0;

	if (!bot_timers.empty()) {
		for (int i = 0; i < bot_timers.size(); i++) {
			if (
				bot_timers[i].is_disc &&
				(
					!spell_id ||
					(
						(
							spells[spell_id].timer_id != 0 &&
							spells[spell_id].timer_id == bot_timers[i].timer_id
						) ||
						bot_timers[i].spell_id == spell_id
					)
				)
			) {
				result = bot_timers[i].timer_value;
				break;
			}
		}
	}

	return result;
}

uint32 Bot::GetDisciplineReuseRemainingTime(uint16 spell_id) {
	uint32 result = 0;

	if (GetDisciplineReuseTimer(spell_id) > Timer::GetCurrentTime()) {
		result = (GetDisciplineReuseTimer(spell_id) - Timer::GetCurrentTime());
	}

	return result;
}

bool Bot::CheckDisciplineReuseTimer(uint16 spell_id)
{
	ClearExpiredTimers();

	if (GetDisciplineReuseTimer(spell_id) < Timer::GetCurrentTime()) { //checks for spells on the same timer
		return true; //can cast spell
	}

	return false;
}

void Bot::SetItemReuseTimer(uint32 item_id, uint32 reuse_timer)
{
	const auto *item = database.GetItem(item_id);

	if (!item) {
		OwnerMessage("Failed to set item reuse timer.");
		return;
	}

	if (item->RecastDelay <= 0) {
		return;
	}

	if (CheckItemReuseTimer(item_id)) {
		BotTimer_Struct t;

		t.timer_id    = (item->RecastType == NegativeItemReuse ? item->ID : item->RecastType);
		t.timer_value = (
			reuse_timer != 0 ?
			(Timer::GetCurrentTime() + reuse_timer) :
			(Timer::GetCurrentTime() + (item->RecastDelay * 1000))
		);
		t.recast_time = (reuse_timer != 0 ? reuse_timer : (item->RecastDelay * 1000));
		t.is_spell    = false;
		t.is_disc     = false;
		t.spell_id    = 0;
		t.is_item     = true;
		t.item_id     = item->ID;

		bot_timers.push_back(t);
	}
	else {
		if (!bot_timers.empty()) {
			for (int i = 0; i < bot_timers.size(); i++) {
				if (
					bot_timers[i].is_item &&
					(
						(
							item->RecastType != 0 &&
							item->RecastType == bot_timers[i].timer_id
						) ||
						bot_timers[i].item_id == item_id
					)
				) {
					bot_timers[i].timer_value = (
						reuse_timer != 0 ?
						(Timer::GetCurrentTime() + reuse_timer) :
						(Timer::GetCurrentTime() + (item->RecastDelay * 1000))
					);
					bot_timers[i].recast_time = (
						reuse_timer != 0 ?
						reuse_timer :
						(item->RecastDelay * 1000)
					);
					break;
				}
			}
		}
	}
}

uint32 Bot::GetItemReuseTimer(uint32 item_id)
{
	uint32 result = 0;
	const EQ::ItemData* item;

	if (item_id) {
		item = database.GetItem(item_id);

		if (!item) {
			OwnerMessage("Failed to get item reuse timer.");
			return result;
		}
	}

	if (!bot_timers.empty()) {
		for (int i = 0; i < bot_timers.size(); i++) {
			if (
				bot_timers[i].is_item &&
				(
					!item_id ||
					(
						(
							item->RecastType != 0 &&
							item->RecastType == bot_timers[i].timer_id
						) ||
						bot_timers[i].item_id == item_id
					)
				)
			) {
				result = bot_timers[i].timer_value;
				break;
			}
		}
	}

	ClearExpiredTimers();

	return result;
}

bool Bot::CheckItemReuseTimer(uint32 item_id)
{
	ClearExpiredTimers();

	if (GetItemReuseTimer(item_id) < Timer::GetCurrentTime()) {
		return true;
	}

	return false;
}

uint32 Bot::GetItemReuseRemainingTime(uint32 item_id)
{
	uint32 result = 0;

	if (GetItemReuseTimer(item_id) > Timer::GetCurrentTime()) {
		result = (GetItemReuseTimer(item_id) - Timer::GetCurrentTime());
	}

	return result;
}

// A v29c player casts a spell, and for its recovery time the whole spell bar is
// grey: the cast-end MemorizeSpell scribing=3 sets actor +0x15c = now + the
// spell's recovery (eqgame.exe 0x491f5c, spdat +0x1b4; ~2.25 s for most era
// spells), and the client sends no cast until it passes.  A bard is exempt
// (class 8 clears the lockout instead, 0x491f2b).  Bots never see a spell bar:
// recovery only gated a repeat of the same spell (CalcSpellRecastTimer), so the
// next spell went 150-300 ms after the last one landed and a bot healer or
// nuker got about 1.75 casts for every one a player could make.
void Bot::StartEraSpellRecovery(uint16 spell_id, EQ::spells::CastingSlot slot)
{
	if (!RuleB(Bots, EraSpellRecovery) || !IsValidSpell(spell_id) ||
		slot >= EQ::spells::CastingSlot::MaxGems || GetClass() == Class::Bard) {
		return;
	}

	const uint32 recovery = spells[spell_id].recovery_time;
	if (recovery == 0) {
		return;
	}

	m_era_spell_ready_ms = Timer::GetCurrentTime() + recovery;
}

bool Bot::InEraSpellRecovery() const
{
	return RuleB(Bots, EraSpellRecovery) && Timer::GetCurrentTime() < m_era_spell_ready_ms;
}

uint32 Bot::CalcSpellRecastTimer(uint16 spell_id)
{
	uint32 result = 0;

	if (spells[spell_id].recast_time == 0 && spells[spell_id].recovery_time == 0) {
		return result;
	} else {
		if (spells[spell_id].recovery_time > spells[spell_id].recast_time) {
			result = spells[spell_id].recovery_time;
		} else {
			result = spells[spell_id].recast_time;
		}
	}

	return result;
}

void Bot::ClearDisciplineReuseTimer(uint16 spell_id)
{
	if (spell_id && !IsValidSpell(spell_id)) {
		OwnerMessage(
			fmt::format(
				"{} is not a valid spell ID.'",
				spell_id
			)
		);
		return;
	}

	if (!bot_timers.empty()) {
		for (int i = 0; i < bot_timers.size(); i++) {
			if (
				bot_timers[i].is_disc &&
				bot_timers[i].timer_value >= Timer::GetCurrentTime()
			) {
				if (
					!spell_id ||
					(
						(
							spells[spell_id].timer_id != 0 &&
							spells[spell_id].timer_id == bot_timers[i].timer_id
						) ||
						bot_timers[i].spell_id == spell_id
					)
				) {
					bot_timers[i].timer_value = 0;
				}
			}
		}
	}

	ClearExpiredTimers();
}

void Bot::ClearItemReuseTimer(uint32 item_id)
{
	const EQ::ItemData* item;

	if (item_id) {
		item = database.GetItem(item_id);

		if (!item) {
			OwnerMessage(
				fmt::format(
					"{} is not a valid item ID.",
					item_id
				)
			);
			return;
		}
	}

	if (!bot_timers.empty()) {
		for (int i = 0; i < bot_timers.size(); i++) {
			if (bot_timers[i].is_item && bot_timers[i].timer_value >= Timer::GetCurrentTime()) {
				if (
					!item_id ||
					(
						(
							item->RecastType != 0 &&
							item->RecastType == bot_timers[i].timer_id
						) ||
						bot_timers[i].item_id == item_id
					)
				) {
					bot_timers[i].timer_value = 0;
				}
			}
		}
	}

	ClearExpiredTimers();
}

void Bot::ClearSpellRecastTimer(uint16 spell_id)
{
	if (spell_id && !IsValidSpell(spell_id)) {
		OwnerMessage(
			fmt::format(
				"{} is not a valid spell ID.",
				spell_id
			)
		);
		return;
	}

	if (!bot_timers.empty()) {
		for (int i = 0; i < bot_timers.size(); i++) {
			if (bot_timers[i].is_spell && bot_timers[i].timer_value >= Timer::GetCurrentTime()) {
				if (
					!spell_id ||
					(
						(
							spells[spell_id].timer_id != 0 &&
							spells[spell_id].timer_id == bot_timers[i].timer_id
						) ||
						bot_timers[i].spell_id == spell_id
					)
				) {
					bot_timers[i].timer_value = 0;
				}
			}
		}
	}

	ClearExpiredTimers();
}


void Bot::ClearExpiredTimers()
{
	if (!bot_timers.empty()) {
		int current = 0;
		int end = bot_timers.size();

		while (current < end) {
			if (bot_timers[current].timer_value < Timer::GetCurrentTime()) {
				bot_timers.erase(bot_timers.begin() + current);
			} else {
				current++;
			}

			end = bot_timers.size();
		}
	}
}

void Bot::TryItemClick(uint16 slot_id)
{
	if (!GetOwner()) {
		return;
	}

	const auto *inst = GetClickItem(slot_id);

	if (!inst) {
		return;
	}

	const auto *item = inst->GetItem();

	if (!item) {
		return;
	}

	if (!CheckItemReuseTimer(item->ID)) {
		uint32 remaining_time = (GetItemReuseRemainingTime(item->ID) / 1000);
		OwnerMessage(
			fmt::format(
				"I can use this item in {}.",
				Strings::SecondsToTime(remaining_time)
			)
		);
		return;
	}

	DoItemClick(item, slot_id);
}

EQ::ItemInstance *Bot::GetClickItem(uint16 slot_id)
{
	EQ::ItemInstance* inst = nullptr;
	const EQ::ItemData* item = nullptr;

	inst = GetBotItem(slot_id);

	if (!inst || !inst->GetItem()) {
		return nullptr;
	}

	item = inst->GetItem();

	if (item->ID == MAG_EPIC_1_0 && !RuleB(Bots, CanClickMageEpicV1)) {
		OwnerMessage(
			fmt::format(
				"{} is currently disabled for bots to click.",
				item->Name
			)
		);
		return nullptr;
	}

	if (item->Click.Effect <= 0) {
		OwnerMessage(
			fmt::format(
				"{} does not have a clickable effect.",
				item->Name
			)
		);
		return nullptr;
	}

	if (!IsValidSpell(item->Click.Effect)) {
		OwnerMessage(
			fmt::format(
				"{} does not have a valid clickable effect.",
				item->Name
			)
		);
		return nullptr;
	}

	if (item->ReqLevel > GetLevel()) {
		OwnerMessage(
			fmt::format(
				"I am below the level requirement of {} for {}.",
				item->ReqLevel,
				item->Name
			)
		);
		return nullptr;
	}

	if (item->Click.Level2 > GetLevel()) {
		OwnerMessage(
			fmt::format(
				"I must be level {} to use {}.",
				item->Click.Level2,
				item->Name
			)
		);
		return nullptr;
	}

	if (inst->GetCharges() == 0) {
		OwnerMessage(
			fmt::format(
				"{} is out of charges.",
				item->Name
			)
		);
		return nullptr;
	}

	return inst;
}

void Bot::DoItemClick(const EQ::ItemData *item, uint16 slot_id)
{
	bool is_casting_bard_song = false;
	Mob* tar = (GetOwner()->GetTarget() ? GetOwner()->GetTarget() : this);

	if (IsCasting()) {
		InterruptSpell();
	}

	SetIsUsingItemClick(true);

	BotGroupSay(
		this,
		fmt::format(
			"Attempting to cast [{}] on {}.",
			spells[item->Click.Effect].name,
			tar->GetCleanName()
		).c_str()
	);

	if (!IsCastWhileInvisibleSpell(item->Click.Effect)) {
		CommonBreakInvisible();
	}

	if (GetClass() == Class::Bard && IsCasting() && casting_spell_slot < EQ::spells::CastingSlot::MaxGems) {
		is_casting_bard_song = true;
	}

	if (GetClass() == Class::Bard) {
		DoBardCastingFromItemClick(is_casting_bard_song, item->CastTime, item->Click.Effect, tar->GetID(), EQ::spells::CastingSlot::Item, slot_id, item->RecastType, item->RecastDelay);
	} else {
		if (!CastSpell(item->Click.Effect, tar->GetID(), EQ::spells::CastingSlot::Item, item->CastTime, 0, 0, slot_id)) {
			OwnerMessage(
				fmt::format(
					"Casting failed for {}. This could be due to zone restrictions, target restrictions or other limiting factors.",
					item->Name
				)
			);
		}
	}

}

uint8 Bot::spell_casting_chances[SPELL_TYPE_COUNT][Class::PLAYER_CLASS_COUNT][Stance::AEBurn][cntHSND] = { 0 };
