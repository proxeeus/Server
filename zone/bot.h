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

#ifndef BOT_H
#define BOT_H

#include "bot_structs.h"
#include "mob.h"
#include "client.h"
#include "pets.h"
#include "heal_rotation.h"
#include "groups.h"
#include "corpse.h"
#include "zonedb.h"
#include "../common/zone_store.h"
#include "string_ids.h"
#include "../common/misc_functions.h"
#include "../common/global_define.h"
#include "guild_mgr.h"
#include "worldserver.h"
#include "raids.h"

#include <sstream>

struct BotTacticsPlan; // bot_tactics.h

// Is a bot that is trying to move actually moving? (bot_tactics.cpp) Measured
// on its own position, not the distance to its goal: following a running
// player, that distance does not shrink however well the bot runs.
struct BotProgress {
	uint32    since_ms = 0;               // 0 = not tracking
	uint32    last_ms  = 0;               // last time anyone asked
	glm::vec3 anchor   = glm::vec3(0.0f); // where it was then

	// True once the bot has not got `step` away from where it was for
	// `window_ms` of continuous trying. A gap in the asking (a cast, a rest)
	// starts the count over.
	bool Stalled(const glm::vec3& pos, uint32 now, uint32 window_ms, float step = 3.0f)
	{
		const glm::vec3 d     = pos - anchor;
		const bool      fresh = !since_ms || now - last_ms > 1500;
		last_ms = now;
		if (fresh || d.x * d.x + d.y * d.y + d.z * d.z >= step * step) {
			since_ms = now;
			anchor   = pos;
			return false;
		}
		return now - since_ms >= window_ms;
	}
	void Reset() { since_ms = 0; }
};

constexpr uint32 BOT_FOLLOW_DISTANCE_DEFAULT = 184; // as DSq value (~13.565 units)
constexpr uint32 BOT_FOLLOW_DISTANCE_DEFAULT_MAX = 2500; // as DSq value (50 units)

constexpr uint32 BOT_KEEP_ALIVE_INTERVAL = 5000; // 5 seconds

constexpr uint32 MAG_EPIC_1_0 = 28034;

extern WorldServer worldserver;

constexpr int BotAISpellRange = 100; // TODO: Write a method that calcs what the bot's spell range is based on spell, equipment, AA, whatever and replace this
constexpr int NegativeItemReuse = -1; // Unlinked timer for items

// FD Pull tuning constants
constexpr int   FD_TAG_WAIT_MS           = 2000;            // ms after a tag, standing, before seeing who came with it
constexpr int   FD_FEIGN_INITIAL_WAIT_MS = 2000;            // ms lying feigned before the first "can I stand?" check
constexpr int   FD_FEIGN_CHECK_MS        = 1000;            // ms between subsequent "can I stand?" checks
constexpr float FD_ALONE_RADIUS_SQ       = 80.0f * 80.0f;   // distance² — camp proximity: "Incoming" is called
constexpr float FD_ARRIVED_RADIUS_SQ     = 50.0f * 50.0f;   // distance² — the mob this close to camp: the pull is done
constexpr float  FD_ESCAPE_DIST          = 80.0f;           // too close to camp to feign: the monk runs this far further from it first
constexpr uint8  FD_ESCAPE_MAX_RUNS      = 12;              // ...at most this often, then it feigns where it is
constexpr uint8  FD_SOFT_RUNS            = 3;               // ...after this many, a spot clear of the raid will do even if we could not stand there later
constexpr float  FD_SPOT_MARGIN          = 15.0f;           // the free monk waits this far outside every idle mob's aggro range
constexpr float  FD_SPOT_SEARCH          = 250.0f;          // ...within this of the other monk (or the target)
constexpr float  FD_STAND_MARGIN         = 10.0f;           // a feigned monk stands once no idle mob is within its aggro range + this
constexpr float  FD_SOLO_MARGIN          = 15.0f;           // alone: no idle friend within its assist range + this (a monk then tags it)
constexpr float  FD_CAMP_FIGHT_RADIUS    = 100.0f;          // the raid fights out to this from camp (= kCampHoldRadius, bot_tactics.cpp)
constexpr uint32 FD_DRAIN_MAX_MS         = 8000;            // draining with them on us: feign after this, once out of the raid's reach...
constexpr float  FD_DRAIN_HURT_PCT       = 60.0f;           // ...or below this much health there...
constexpr float  FD_DRAIN_DYING_PCT      = 35.0f;           // ...or below this anywhere: a dead puller sends the pack to the raid (^fdpull: the self-feign)
constexpr uint32 FD_PACK_ARRIVE_MS       = 5000;            // adds on the tagger: it lets them come to it this long at most, then feigns
constexpr uint32 FD_STAND_ANYWAY_MS      = 20000;           // lying beside a mob at home this long, nobody else free: stand anyway, whatever comes is the pull

// nHSND	negative Healer/Slower/Nuker/Doter
// pH		positive Healer
// pS		positive Slower
// pHS		positive Healer/Slower
// pN		positive Nuker
// pHN		positive Healer/Nuker
// pSN		positive Slower/Nuker
// pHSN		positive Healer/Slower/Nuker
// pD		positive Doter
// pHD		positive Healer/Doter
// pSD		positive Slower/Doter
// pHSD		positive Healer/Slower/Doter
// pND		positive Nuker/Doter
// pHND		positive Healer/Nuker/Doter
// pSND		positive Slower/Nuker/Doter
// pHSND	positive Healer/Slower/Nuker/Doter
// cntHSND	count Healer/Slower/Nuker/Doter
enum BotCastingChanceConditional : uint8
{
	nHSND = 0,
	pH,
	pS,
	pHS,
	pN,
	pHN,
	pSN,
	pHSN,
	pD,
	pHD,
	pSD,
	pHSD,
	pND,
	pHND,
	pSND,
	pHSND,
	cntHSND = 16
};

// A short walk around a mob -- to its back, turning it, out of its front --
// walked rather than teleported (bot_tactics.cpp, BOT_AI_SENTIENT.md E2).
// One for the bot, one for its pet.
struct BotStep {
	uint16    target_id = 0;
	glm::vec3 via       = glm::vec3(0.0f); // round its flank first...
	glm::vec3 goal      = glm::vec3(0.0f); // ...then here
	bool      has_via   = false;
	glm::vec3 anchor    = glm::vec3(0.0f); // where the mob stood when we set off
	float     arrive    = 0.0f;            // this close to the goal is there (StepBegin sets it)
	uint32    until_ms  = 0;               // walking, until then at most (0 = not walking)
	uint32    react_ms  = 0;               // seen in its front: move at this time
	uint32    rest_ms   = 0;               // no new walk before this
};

class Bot : public NPC {
	friend class Mob;
	friend class BotEpics;
public:
	// Class enums
	enum BotTradeType {	// types of trades a bot can do
		BotTradeClientNormal,
		BotTradeClientNoDropNoTrade
	};

	enum SpellTypeIndex : uint32 {
		spellTypeIndexNuke,
		spellTypeIndexHeal,
		spellTypeIndexRoot,
		spellTypeIndexBuff,
		spellTypeIndexEscape,
		spellTypeIndexPet,
		spellTypeIndexLifetap,
		spellTypeIndexSnare,
		spellTypeIndexDot,
		spellTypeIndexDispel,
		spellTypeIndexInCombatBuff,
		spellTypeIndexMez,
		spellTypeIndexCharm,
		spellTypeIndexSlow,
		spellTypeIndexDebuff,
		spellTypeIndexCure,
		spellTypeIndexResurrect,
		spellTypeIndexHateRedux,
		spellTypeIndexInCombatBuffSong,
		spellTypeIndexOutOfCombatBuffSong,
		spellTypeIndexPreCombatBuff,
		spellTypeIndexPreCombatBuffSong,
		spellTypeIndexTwitch
	};

	static const uint32 SPELL_TYPE_FIRST = spellTypeIndexNuke;
	static const uint32 SPELL_TYPE_LAST = spellTypeIndexTwitch;
	static const uint32 SPELL_TYPE_COUNT = SPELL_TYPE_LAST + 1;

	// The split as it is played (forensics/fdpull_split_diff.md): the monk with
	// adds on it drains them back toward the raid and feigns just out of its
	// reach; each mob waits there its own time, and the one left alone is
	// tagged and comes in single.
	enum class FDPullState : uint8_t {
		None         = 0,
		Tagging      = 1,  // going in to tag one of the pack, then watching who comes with it
		FeignWait    = 2,  // feigned at the drain spot; up to tag one that stands alone, or once the free monk has pulled
		Bringing     = 3,  // one came alone: bringing it to camp; feign if more join
		FDCooldown   = 4,  // FD failed — staying put until reuse timer expires, then retry
		Catching     = 5,  // free: waits off the pack; tags one that stands alone, or drains them again once all are home
	};

	// Class Constructors
	Bot(NPCType *npcTypeData, Client* botOwner);
	Bot(uint32 botID, uint32 botOwnerCharacterID, uint32 botSpellsID, double totalPlayTime, uint32 lastZoneId, NPCType *npcTypeData, int32 expansion_bitmask);

	//abstract virtual override function implementations requird by base abstract class
	bool Death(Mob* killer_mob, int64 damage, uint16 spell_id, EQ::skills::SkillType attack_skill, KilledByTypes killed_by = KilledByTypes::Killed_NPC, bool is_buff_tic = false) override;
	void Damage(Mob* from, int64 damage, uint16 spell_id, EQ::skills::SkillType attack_skill, bool avoidable = true, int8 buffslot = -1,
		bool iBuffTic = false, eSpecialAttacks special = eSpecialAttacks::None) override;

	bool HasRaid() final { return GetRaid() != nullptr; }
	bool HasGroup() final { return GetGroup() != nullptr; }
	Raid* GetRaid() final { return entity_list.GetRaidByBot(this); }
	Group* GetGroup() final { return entity_list.GetGroupByMob(this); }
	Group* GetGroupByLeaderName() { return entity_list.GetGroupByLeaderName(GetName()); }

	// Common, but informal "interfaces" with Client object
	uint32 CharacterID() const { return GetBotID(); }
	inline bool IsInAGuild() const { return (_guildId != GUILD_NONE && _guildId != 0); }
	inline bool IsInGuild(uint32 in_gid) const { return (in_gid == _guildId && IsInAGuild()); }
	inline uint32 GuildID() const { return _guildId; }
	inline uint8	GuildRank()	const { return _guildRank; }

	// Class Methods
	bool IsValidRaceClassCombo();
	static bool IsValidRaceClassCombo(uint16 r, uint8 c);
	bool IsValidName();
	static bool IsValidName(std::string& name);
	uint32 GetEquipmentMaterial(uint8 material_slot) const override;
	bool Spawn(Client* botCharacterOwner);
	void SetLevel(uint8 in_level, bool command = false) override;
	void FillSpawnStruct(NewSpawn_Struct* ns, Mob* ForWho) override;
	bool Process() override;
	void FinishTrade(Client* client, BotTradeType trade_type, int16 forced_slot = -1);
	bool Save() override;
	void Depop();
	void CalcBotStats(bool showtext = true);
	uint16 BotGetSpells(int spellslot) { return AIBot_spells[spellslot].spellid; }
	uint32 BotGetSpellType(int spellslot) { return AIBot_spells[spellslot].type; }
	uint16 BotGetSpellPriority(int spellslot) { return AIBot_spells[spellslot].priority; }
	float GetProcChances(float ProcBonus, uint16 hand) override;
	int GetHandToHandDamage(void) override;
	bool TryFinishingBlow(Mob *defender, int64 &damage) override;
	void DoRiposte(Mob* defender) override;
	inline int32 GetATK() { return ATK + itembonuses.ATK + spellbonuses.ATK + ((GetSTR() + GetSkill(EQ::skills::SkillOffense)) * 9 / 10); }
	inline int32 GetATKBonus() const override { return itembonuses.ATK + spellbonuses.ATK; }
	uint32 GetTotalATK();
	uint32 GetATKRating();
	uint16 GetPrimarySkillValue();
	uint16	MaxSkill(EQ::skills::SkillType skillid, uint16 class_, uint16 level) const;
	inline	uint16	MaxSkill(EQ::skills::SkillType skillid) { return MaxSkill(skillid, GetClass(), GetLevel()); }
	int GetBaseSkillDamage(EQ::skills::SkillType skill, Mob *target = nullptr) override;
	void DoSpecialAttackDamage(Mob *who, EQ::skills::SkillType skill, int32 max_damage, int32 min_damage = 1, int32 hate_override = -1, int ReuseTime = 10, bool HitChance = false);
	void TryBackstab(Mob *other,int ReuseTime = 10) override;
	void RogueBackstab(Mob* other, bool min_damage = false, int ReuseTime = 10) override;
	void RogueAssassinate(Mob* other) override;
	void DoClassAttacks(Mob *target, bool IsRiposte=false);
	// The v29c client's reuse for a combat ability, in ms, when
	// Bots:EraAbilityReuse is on; 0 = use the legacy timer.
	static uint32 GetEraAbilityReuseMs(EQ::skills::SkillType skill);
	void CalcBonuses() override;

	void MakePet(uint16 spell_id, const char* pettype, const char *petname = nullptr) override;
	FACTION_VALUE GetReverseFactionCon(Mob* iOther) override;
	inline bool IsPet() override { return false; }
	bool IsNPC() const override { return false; }
	Mob* GetOwner() override;
	Mob* GetOwnerOrSelf() override;
	inline bool HasOwner() override { return GetBotOwner() != nullptr; }
	int64 CalcMaxMana() override;
	void SetAttackTimer() override;
	uint64 GetClassHPFactor();
	int64 CalcMaxHP() override;
	bool DoFinishedSpellSingleTarget(uint16 spell_id, Mob* spellTarget, EQ::spells::CastingSlot slot, bool &stopLogic);
	bool DoFinishedSpellGroupTarget(uint16 spell_id, Mob* spellTarget, EQ::spells::CastingSlot slot, bool &stopLogic);
	void Camp(bool save_to_database = true);
	void SetTarget(Mob* mob) override;
	void Zone();
	bool IsArcheryRange(Mob* target);
	void ChangeBotArcherWeapons(bool isArcher);
	void Sit();
	void Stand();
	void NoteStood() { m_stood_ms = Timer::GetCurrentTime(); } // Mob::SetAppearance, any path off sitting
	bool IsSitting() const override;
	bool IsStanding();
	int GetWalkspeed() { return (int)((float)_GetWalkSpeed() * 1.785714285f); } // 1.25 / 0.7 = 1.7857142857142857142857142857143
	int GetRunspeed() { return (int)((float)_GetRunSpeed() * 1.785714285f); }
	void WalkTo(float x, float y, float z) override;
	void RunTo(float x, float y, float z) override;

	bool GetGuardFlag() const { return m_guard_flag; }
	void SetGuardFlag(bool flag = true) { m_guard_flag = flag; }
	bool GetHoldFlag() const { return m_hold_flag; }
	void SetHoldFlag(bool flag = true) { m_hold_flag = flag; if (flag) { ClearAttackOrder(); } }
	bool GetAttackFlag() const { return m_attack_flag; }
	void SetAttackFlag(bool flag = true) { m_attack_flag = flag; }
	// ^attack: go for this mob, after the tank's lead unless `now`.
	void SetAttackOrder(uint16 mob_id, bool now) {
		if (m_attack_order_id != mob_id) { // a repeat of the same order keeps its clock
			m_attack_order_ms  = Timer::GetCurrentTime();
			m_attack_order_why = nullptr;
		}
		m_attack_order_id = mob_id; m_attack_order_now = now;
	}
	void ClearAttackOrder() { m_attack_order_id = 0; m_attack_order_now = false; m_attack_order_why = nullptr; }
	bool GetAttackingFlag() const { return m_attacking_flag; }
	bool GetPullFlag() const { return m_pull_flag; }
	void SetPullFlag(bool flag = true) { m_pull_flag = flag; }
	bool GetPullingFlag() const { return m_pulling_flag; }
	bool GetReturningFlag() const { return m_returning_flag; }
	// The mob a plain pull is walking home: PullingFlagChecks drops it as the
	// target once it is chasing us, so the plan cannot see it through
	// GetTarget() any more (BotTactics::Rebuild, the incoming filter).
	uint16 GetBringingInID() const { return m_returning_flag ? m_bringing_in_id : 0; }
	bool GetIsUsingItemClick() { return is_using_item_click; }
	void SetIsUsingItemClick(bool flag = true) { is_using_item_click = flag; }
	bool UseDiscipline(uint32 spell_id, uint32 target);
	uint8 GetNumberNeedingHealedInGroup(uint8 hpr, bool includePets, Raid* raid);
	uint8 GetNumberNeedingHealedInRaidGroup(uint8& need_healed, uint8 hpr, bool includePets, Raid* raid);
	bool GetNeedsCured(Mob *tar);
	bool GetNeedsHateRedux(Mob *tar);
	bool GetNeedsTwitched(Mob* tar);
	bool HasOrMayGetAggro();
	void SetDefaultBotStance();
	void SetSurname(std::string_view bot_surname);
	void SetTitle(std::string_view bot_title);
	void SetSuffix(std::string_view bot_suffix);
	std::string GetSurname() const { return _surname; }
	std::string GetTitle() const { return _title; }
	std::string GetSuffix() const { return _suffix; }
	inline virtual int32	GetMaxStat();
	inline virtual int32	GetMaxResist();
	inline virtual int32	GetMaxSTR();
	inline virtual int32	GetMaxSTA();
	inline virtual int32	GetMaxDEX();
	inline virtual int32	GetMaxAGI();
	inline virtual int32	GetMaxINT();
	inline virtual int32	GetMaxWIS();
	inline virtual int32	GetMaxCHA();
	inline virtual int32	GetMaxMR();
	inline virtual int32	GetMaxPR();
	inline virtual int32	GetMaxDR();
	inline virtual int32	GetMaxCR();
	inline virtual int32	GetMaxFR();
	inline virtual int32	GetMaxCorrup();
	int32	CalcATK();
	int32	CalcSTR();
	int32	CalcSTA();
	int32	CalcDEX();
	int32	CalcAGI();
	int32	CalcINT();
	int32	CalcWIS();
	int32	CalcCHA();
	int32	CalcMR();
	int32	CalcFR();
	int32	CalcDR();
	int32	CalcPR();
	int32	CalcCR();
	int32	CalcCorrup();
	int64	CalcHPRegenCap() final;
	int64	CalcManaRegenCap() final;
	int32	LevelRegen();
	int64	CalcHPRegen();
	int64	CalcManaRegen();
	// Net mana per 6 s tick, smoothed: regen less what went out (^ready)
	void	NoteManaTrend();
	bool	HasManaTrend() const { return m_mana_trend_ticks >= 3; }
	float	ManaTrendPerTick() const { return m_mana_trend; }
	uint32	CalcCurrentWeight();
	int		GroupLeadershipAAHealthEnhancement();
	int		GroupLeadershipAAManaEnhancement();
	int 	GroupLeadershipAAHealthRegeneration();
	int		GroupLeadershipAAOffenseEnhancement();
	void CalcRestState();

	int64 CalcMaxEndurance();
	int64 CalcBaseEndurance();
	int64 CalcEnduranceRegen();
	int64 GetEndurance()	const override {return cur_end;}
	int64 GetMaxEndurance() const override {return max_end;}
	int64 CalcEnduranceRegenCap();
	inline uint8 GetEndurancePercent() override { return (uint8)((float)cur_end / (float)max_end * 100.0f); }
	void SetEndurance(int32 newEnd) override;
	void DoEnduranceUpkeep();

	void TryItemClick(uint16 slot_id);
	EQ::ItemInstance* GetClickItem(uint16 slot_id);
	void DoItemClick(const EQ::ItemData* inst, uint16 slot_id);

	bool AI_AddBotSpells(uint32 bot_spell_id);
	void AddSpellToBotList(
		int16 iPriority,
		uint16 iSpellID,
		uint32 iType,
		int16 iManaCost,
		int32 iRecastDelay,
		int16 iResistAdjust,
		uint8 min_level,
		uint8 max_level,
		int8 min_hp,
		int8 max_hp,
		std::string bucket_name,
		std::string bucket_value,
		uint8 bucket_comparison
	);

	void AddSpellToBotEnforceList(
		int16 iPriority,
		uint16 iSpellID,
		uint32 iType,
		int16 iManaCost,
		int32 iRecastDelay,
		int16 iResistAdjust,
		uint8 min_level,
		uint8 max_level,
		int8 min_hp,
		int8 max_hp,
		std::string bucket_name,
		std::string bucket_value,
		uint8 bucket_comparison
	);

	void AI_Bot_Event_SpellCastFinished(bool iCastSucceeded, uint16 slot);

	// v29c spell-bar recovery (Bots:EraSpellRecovery): a gem cast that lands
	// locks the bar for the spell's recovery time, as the client does for a
	// player.  Started from Mob::SpellFinished, checked in Bot::CastSpell.
	void StartEraSpellRecovery(uint16 spell_id, EQ::spells::CastingSlot slot);
	bool InEraSpellRecovery() const;

	// AI Methods
	bool AICastSpell(Mob* tar, uint8 iChance, uint32 iSpellTypes);
	bool AI_EngagedCastCheck() override;
	bool AI_PursueCastCheck() override;
	bool AI_IdleCastCheck() override;
	bool AIHealRotation(Mob* tar, bool useFastHeals);
	bool GetPauseAI() const { return _pauseAI; }
	void SetPauseAI(bool pause_flag) { _pauseAI = pause_flag; }
	uint8 GetStopMeleeLevel() const { return _stopMeleeLevel; }
	void SetStopMeleeLevel(uint8 level);
	void SetGuardMode();
	void SetHoldMode();
	uint32 GetBotCasterRange() const { return m_bot_caster_range; }
	// note_out_of_range: record a move-to-cast intent when the target is too far
	// (see TryMoveToCast). Off for casts that must never pull the bot toward the
	// target, like escapes.
	bool IsValidSpellRange(uint16 spell_id, Mob const* tar, bool note_out_of_range = true);

	// Bot AI Methods
	void AI_Bot_Init();
	void AI_Bot_Start(uint32 iMoveDelay = 0);

	// Mob AI Virtual Override Methods
	void AI_Process() final;
	void AI_Stop() final;

	// Mob Spell Virtual Override Methods
	void SpellProcess() override;
	int32 GetActSpellDuration(uint16 spell_id, int32 duration) override;
	float GetAOERange(uint16 spell_id) override;
	virtual bool SpellEffect(Mob* caster, uint16 spell_id, float partial = 100);
	void DoBuffTic(const Buffs_Struct &buff, int slot, Mob* caster = nullptr) override;
	virtual bool CastSpell(uint16 spell_id, uint16 target_id, EQ::spells::CastingSlot slot = EQ::spells::CastingSlot::Item, int32 casttime = -1, int32 mana_cost = -1, uint32* oSpellWillFinish = 0,
						uint32 item_slot = 0xFFFFFFFF, int16 *resist_adjust = nullptr, uint32 aa_id = 0);
	bool SpellOnTarget(
			uint16 spell_id,
			Mob* spelltar,
			int reflect_effectiveness = 0,
			bool use_resist_adjust = false,
			int16 resist_adjust = 0,
			bool isproc = false,
			int level_override = -1,
			int duration_override = 0,
			bool disable_buff_overwrite = false
	) final;
	bool IsImmuneToSpell(uint16 spell_id, Mob *caster) override;
	virtual bool DetermineSpellTargets(uint16 spell_id, Mob *&spell_target, Mob *&ae_center, CastAction_type &CastAction, EQ::spells::CastingSlot slot);
	virtual bool DoCastSpell(uint16 spell_id, uint16 target_id, EQ::spells::CastingSlot slot = EQ::spells::CastingSlot::Item, int32 casttime = -1, int32 mana_cost = -1,
						uint32* oSpellWillFinish = nullptr, uint32 item_slot = 0xFFFFFFFF, uint32 aa_id = 0);
	inline int64 GetFocusEffect(focusType type, uint16 spell_id, Mob *caster = nullptr, bool from_buff_tic = false) override
		{ return Mob::GetFocusEffect(type, spell_id, caster, from_buff_tic); }
	inline bool Attack(Mob* other, int Hand = EQ::invslot::slotPrimary, bool FromRiposte = false, bool IsStrikethrough = false,
		bool IsFromSpell = false, ExtraAttackOptions *opts = nullptr) override
			{ return Mob::Attack(other, Hand, FromRiposte, IsStrikethrough, IsFromSpell, opts); }

	[[nodiscard]] int GetMaxBuffSlots() const final { return 15; }
	[[nodiscard]] int GetMaxSongSlots() const final { return 15; }
	[[nodiscard]] int GetMaxDiscSlots() const final { return EQ::spells::DISC_BUFFS; }
	[[nodiscard]] int GetMaxTotalSlots() const final { return EQ::spells::TOTAL_BUFFS; }

	bool CheckDataBucket(std::string bucket_name, const std::string& bucket_value, uint8 bucket_comparison);

	// Bot Equipment & Inventory Class Methods
	void BotTradeAddItem(const EQ::ItemInstance* inst, uint16 slot_id, bool save_to_database = true);

	// Owner gift vs bot-bound gear (utils/sql/git/bots/optional/2026_10_20_bots_bot_vault.sql):
	// an item tagged OWNER_GIFT_KEY=<owner character id> goes back to the owner;
	// anything else is bot-bound and only ever moves to this bot's vault.
	static constexpr const char* OWNER_GIFT_KEY = "bot_gift";
	bool IsOwnerGift(const EQ::ItemInstance* inst) const;
	void MarkOwnerGift(EQ::ItemInstance* inst) const;
	static void ClearOwnerGift(EQ::ItemInstance* inst);
	bool HasOwnerGiftEquipped();
	bool EquipFromVault(Client* c, uint32 vault_id, int16 forced_slot);

	void EquipBot();
	bool CheckLoreConflict(const EQ::ItemData* item);
	void UpdateEquipmentLight() override
		{
			m_Light.Type[EQ::lightsource::LightEquipment] = m_inv.FindBrightestLightType();
			m_Light.Level[EQ::lightsource::LightEquipment] = EQ::lightsource::TypeToLevel(m_Light.Type[EQ::lightsource::LightEquipment]);
		}

	inline EQ::InventoryProfile& GetInv() override { return m_inv; }

	// Static Class Methods
	static Bot* LoadBot(uint32 botID);
	static uint32 SpawnedBotCount(const uint32 owner_id, uint8 class_id = Class::None);
	static void LevelBotWithClient(Client* client, uint8 level, bool sendlvlapp);

	static bool IsBotAttackAllowed(Mob* attacker, Mob* target, bool& hasRuleDefined);
	static Bot* GetBotByBotClientOwnerAndBotName(Client* c, const std::string& botName);
	static void ProcessBotGroupInvite(Client* c, std::string const& botName);
	static void ProcessBotGroupDisband(Client* c, const std::string& botName);
	static void BotOrderCampAll(Client* c, uint8 class_id = Class::None);
	static void ProcessBotInspectionRequest(Bot* inspectedBot, Client* client);
	static void LoadAndSpawnAllZonedBots(Client* bot_owner);
	static bool GroupHasBot(Group* group);
	static Bot* GetFirstBotInGroup(Group* group);
	static void ProcessClientZoneChange(Client* botOwner);
	static void ProcessBotOwnerRefDelete(Mob* botOwner); // Removes a Client* reference when the Client object is destroyed

	//Raid methods
	static void ProcessRaidInvite(Mob* invitee, Client* invitor, bool group_invite = false);
	static void RemoveBotFromRaid(Bot* bot);
	inline void SetDirtyAutoHaters() { m_dirtyautohaters = true; }
	static void CreateBotRaid(Mob* invitee, Client* invitor, bool group_invite, Raid* raid);
	static void
	ProcessBotGroupAdd(Group* group, Raid* raid, Client* client = nullptr, bool new_raid = false, bool initial = false);


	static std::list<BotSpell> GetBotSpellsForSpellEffect(Bot* botCaster, int spellEffect);
	static std::list<BotSpell> GetBotSpellsForSpellEffectAndTargetType(Bot* botCaster, int spellEffect, SpellTargetType targetType);
	static std::list<BotSpell> GetBotSpellsBySpellType(Bot* botCaster, uint32 spellType);
	static std::list<BotSpell_wPriority> GetPrioritizedBotSpellsBySpellType(Bot* botCaster, uint32 spellType);

	static BotSpell GetFirstBotSpellBySpellType(Bot* botCaster, uint32 spellType);
	static BotSpell GetBestBotSpellForFastHeal(Bot* botCaster);
	static BotSpell GetBestBotSpellForHealOverTime(Bot* botCaster);
	static BotSpell GetBestBotSpellForPercentageHeal(Bot* botCaster);
	static BotSpell GetBestBotSpellForRegularSingleTargetHeal(Bot* botCaster);
	static BotSpell GetFirstBotSpellForSingleTargetHeal(Bot* botCaster);
	static BotSpell GetBestBotSpellForGroupHealOverTime(Bot* botCaster);
	static BotSpell GetBestBotSpellForGroupCompleteHeal(Bot* botCaster);
	static BotSpell GetBestBotSpellForGroupHeal(Bot* botCaster);
	static BotSpell GetBestBotSpellForMagicBasedSlow(Bot* botCaster);
	static BotSpell GetBestBotSpellForDiseaseBasedSlow(Bot* botCaster);

	static Mob* GetFirstIncomingMobToMez(Bot* botCaster, BotSpell botSpell);
	static BotSpell GetBestBotSpellForMez(Bot* botCaster);
	static BotSpell GetBestBotMagicianPetSpell(Bot* botCaster);
	static std::string GetBotMagicianPetType(Bot* botCaster);
	static BotSpell GetBestBotSpellForNukeByTargetType(Bot* botCaster, SpellTargetType targetType, Mob* tar = nullptr);
	static BotSpell GetBestBotSpellForStunByTargetType(Bot* botCaster, SpellTargetType targetType);
	static BotSpell GetBestBotWizardNukeSpellByTargetResists(Bot* botCaster, Mob* target);
	static BotSpell GetDebuffBotSpell(Bot* botCaster, Mob* target);
	static BotSpell GetBestBotSpellForCure(Bot* botCaster, Mob* target);
	static BotSpell GetBestBotSpellForResistDebuff(Bot* botCaster, Mob* target);
	static BotSpell GetBestBotSpellForTwitch(Bot* botCaster, Mob* tar);

	static NPCType *CreateDefaultNPCTypeStructForBot(
		const std::string& botName,
		const std::string& botLastName,
		uint8 botLevel,
		uint16 botRace,
		uint8 botClass,
		uint8 gender
	);

	void AddBotStartingItems(uint16 race_id, uint8 class_id);

	// Static Bot Group Methods
	static bool AddBotToGroup(Bot* bot, Group* group);
	static bool RemoveBotFromGroup(Bot* bot, Group* group);
	static void BotGroupSay(Mob *speaker, const char *msg, ...);

	// "GET" Class Methods
	uint32 GetBotID() const { return _botID; }
	uint32 GetBotOwnerCharacterID() const { return _botOwnerCharacterID; }
	// Unix time of the last save in the world, as it was when the bot was
	// loaded; 0 for a bot that was never loaded (just created or invited).
	uint32 GetLastSeenInWorld() const { return m_last_seen_in_world; }
	void SetLastSeenInWorld(uint32 unix_time) { m_last_seen_in_world = unix_time; }
	uint32 GetBotSpellID() const { return npc_spells_id; }
	Mob* GetBotOwner() { return this->_botOwner; }
	uint32 GetBotArcheryRange();
	EQ::ItemInstance* GetBotItem(uint16 slot_id);
	bool GetSpawnStatus() { return _spawnStatus; }
	uint8 GetPetChooserID() { return _petChooserID; }
	bool IsPetChooser() { return _petChooser; }
	bool IsBotArcher() { return m_bot_archery_setting; }
	bool IsBotCharmer() { return _botCharmer; }
	bool IsBot() const override { return true; }
	bool IsOfClientBot() const override { return true; }
	bool IsOfClientBotMerc() const override { return true; }

	bool GetRangerAutoWeaponSelect() { return _rangerAutoWeaponSelect; }
	uint8 GetBotStance() { return _botStance; }
	uint8 GetChanceToCastBySpellType(uint32 spellType);
	bool GetBotEnforceSpellSetting() { return m_enforce_spell_settings; }
	float GetBotCasterMaxRange(float melee_distance_max, Mob* tar = nullptr); // squared; `tar`: closer for a mob spells only reach up close
	bool IsGroupHealer() const { return m_CastingRoles.GroupHealer; }
	bool IsGroupSlower() const { return m_CastingRoles.GroupSlower; }
	bool IsGroupNuker() const { return m_CastingRoles.GroupNuker; }
	bool IsGroupDoter() const { return m_CastingRoles.GroupDoter; }
	static void UpdateGroupCastingRoles(const Group* group, bool disband = false);

	bool IsBotCaster() { return IsCasterClass(GetClass()); }
	bool IsBotHybrid() { return IsHybridClass(GetClass()); }
	bool IsBotINTCaster() { return IsINTCasterClass(GetClass()); }
	bool IsBotWISCaster() { return IsWISCasterClass(GetClass()); }
	bool IsBotSpellFighter() { return IsSpellFighterClass(GetClass()); }
	bool IsBotFighter() { return IsFighterClass(GetClass()); }
	bool IsBotNonSpellFighter() { return IsNonSpellFighterClass(GetClass()); }
	uint8 GetBotClass() { return GetClass(); }
	int GetRawACNoShield(int &shield_ac);

	// new heal rotation code
	bool CreateHealRotation(uint32 cycle_duration_ms = 5000, bool fast_heals = false, bool adaptive_targeting = false, bool casting_override = false);
	bool DestroyHealRotation();
	bool JoinHealRotationMemberPool(std::shared_ptr<HealRotation>* heal_rotation);
	bool LeaveHealRotationMemberPool();

	bool IsHealRotationMember() { return (m_member_of_heal_rotation.use_count() && m_member_of_heal_rotation.get()); }
	bool UseHealRotationFastHeals();
	bool UseHealRotationAdaptiveTargeting();

	bool IsHealRotationActive();
	bool IsHealRotationReady();
	bool IsHealRotationCaster();
	bool HealRotationPokeTarget();
	Mob* HealRotationTarget();
	bool AdvanceHealRotation(bool use_interval = true);

	bool IsMyHealRotationSet();
	bool AmICastingForHealRotation();
	void SetMyCastingForHealRotation(bool flag = true);

	std::shared_ptr<HealRotation>* MemberOfHealRotation() { return &m_member_of_heal_rotation; }

	bool GetAltOutOfCombatBehavior() const { return _altoutofcombatbehavior;}
	bool GetShowHelm() const { return _showhelm; }

	// PlayerBot chat engine opt-in (bot_data.chat_enabled).  Off by default:
	// existing owners do not expect their tank to heckle strangers.
	bool GetChatEnabled() const { return m_chat_enabled; }
	void SetChatEnabled(bool v) { m_chat_enabled = v; }
	// Thin trampoline from the chat engine.  After the opt-in gate the engine
	// treats Bots and PlayerBots identically, so there is nothing to override.
	void OnChatHeard(Mob* speaker, uint8 channel, const std::string& msg);

	// [19.5] Combat callouts.  The 'aggro' / 'victory' / 'death' categories have
	// existed since v1 but fired ONLY from Player_Bot.lua, which is the
	// PlayerBot NPC script -- so a Bot, the thing you actually group with, went
	// through an entire fight silent.  Bots are a C++ subsystem (global_bot.pl
	// is still the commented-out stub), so these are the extension point, in
	// the same spirit as OnChatHeard above.
	//
	// Each is safe to call unconditionally: the chat_enabled gate, the engine
	// killswitch and the chorus roll all live inside.  Call sites stay one line.
	void OnChatCombatEngaged(Mob* attacker);   // -> "aggro"
	void OnChatSlay(Mob* victim);              // -> "victory"
	void OnChatDeath(Mob* killer);             // -> "death"

	inline int32	GetSTR()	const override { return STR; }
	inline int32	GetSTA()	const override { return STA; }
	inline int32	GetDEX()	const override { return DEX; }
	inline int32	GetAGI()	const override { return AGI; }
	inline int32	GetINT()	const override { return INT; }
	inline int32	GetWIS()	const override { return WIS; }
	inline int32	GetCHA()	const override { return CHA; }
	inline int32	GetMR()	const override { return MR; }
	inline int32	GetFR()	const override { return FR; }
	inline int32	GetDR()	const override { return DR; }
	inline int32	GetPR()	const override { return PR; }
	inline int32	GetCR()	const override { return CR; }
	inline int32	GetCorrup()	const override { return Corrup; }
	//Heroic
	inline int32	GetHeroicSTR()	const override { return itembonuses.HeroicSTR; }
	inline int32	GetHeroicSTA()	const override { return itembonuses.HeroicSTA; }
	inline int32	GetHeroicDEX()	const override { return itembonuses.HeroicDEX; }
	inline int32	GetHeroicAGI()	const override { return itembonuses.HeroicAGI; }
	inline int32	GetHeroicINT()	const override { return itembonuses.HeroicINT; }
	inline int32	GetHeroicWIS()	const override { return itembonuses.HeroicWIS; }
	inline int32	GetHeroicCHA()	const override { return itembonuses.HeroicCHA; }
	inline int32	GetHeroicMR()	const override { return itembonuses.HeroicMR; }
	inline int32	GetHeroicFR()	const override { return itembonuses.HeroicFR; }
	inline int32	GetHeroicDR()	const override { return itembonuses.HeroicDR; }
	inline int32	GetHeroicPR()	const override { return itembonuses.HeroicPR; }
	inline int32	GetHeroicCR()	const override { return itembonuses.HeroicCR; }
	inline virtual int32	GetHeroicCorrup()	const { return itembonuses.HeroicCorrup; }
	// Mod2
	inline virtual int32	GetShielding()		const { return itembonuses.MeleeMitigation; }
	inline virtual int32	GetSpellShield()	const { return itembonuses.SpellShield; }
	inline virtual int32	GetDoTShield()		const { return itembonuses.DoTShielding; }
	inline virtual int32	GetStunResist()		const { return itembonuses.StunResist; }
	inline virtual int32	GetStrikeThrough()	const { return itembonuses.StrikeThrough; }
	inline virtual int32	GetAvoidance()		const { return itembonuses.AvoidMeleeChance; }
	inline virtual int32	GetAccuracy()		const { return itembonuses.HitChance; }
	inline virtual int32	GetCombatEffects()	const { return itembonuses.ProcChance; }
	inline virtual int32	GetDS()				const { return itembonuses.DamageShield; }
	// Mod3
	inline int32 GetHealAmt() const override { return itembonuses.HealAmt; }
	inline int32 GetSpellDmg() const override { return itembonuses.SpellDmg; }
	inline virtual int32	GetClair()			const { return itembonuses.Clairvoyance; }
	inline virtual int32	GetDSMit()			const { return itembonuses.DSMitigation; }

	inline virtual int32	GetSingMod()		const { return itembonuses.singingMod; }
	inline virtual int32	GetBrassMod()		const { return itembonuses.brassMod; }
	inline virtual int32	GetPercMod()		const { return itembonuses.percussionMod; }
	inline virtual int32	GetStringMod()		const { return itembonuses.stringedMod; }
	inline virtual int32	GetWindMod()		const { return itembonuses.windMod; }

	inline virtual int32	GetDelayDeath()		const { return aabonuses.DelayDeath + spellbonuses.DelayDeath + itembonuses.DelayDeath; }

	inline InspectMessage_Struct& GetInspectMessage() { return _botInspectMessage; }
	inline const InspectMessage_Struct& GetInspectMessage() const { return _botInspectMessage; }

	// "Quest API" Methods
	bool HasBotSpellEntry(uint16 spellid);
	void ApplySpell(int spell_id, int duration = 0, int level = -1, ApplySpellType apply_type = ApplySpellType::Solo, bool allow_pets = false, bool is_raid_group_only = true);
	void BreakInvis();
	void Escape();
	void Fling(float value, float target_x, float target_y, float target_z, bool ignore_los = false, bool clip_through_walls = false, bool calculate_speed = false);
	std::vector<Mob*> GetApplySpellList(ApplySpellType apply_type, bool allow_pets, bool is_raid_group_only);
	int32 GetItemIDAt(int16 slot_id);
	int32 GetAugmentIDAt(int16 slot_id, uint8 augslot);
	int32 GetRawItemAC();
	void SendSpellAnim(uint16 targetid, uint16 spell_id);
	void SetSpellDuration(int spell_id, int duration = 0, int level = -1, ApplySpellType apply_type = ApplySpellType::Solo, bool allow_pets = false, bool is_raid_group_only = true);

	// "SET" Class Methods
	void SetBotSpellID(uint32 newSpellID);
	void SetSpawnStatus(bool spawnStatus) { _spawnStatus = spawnStatus; }
	void SetPetChooserID(uint8 id) { _petChooserID = id; }
	void SetBotArcherySetting(bool bot_archer_setting, bool save = false);
	void SetBotCharmer(bool c) { _botCharmer = c; }
	void SetPetChooser(bool p) { _petChooser = p; }
	void SetBotOwner(Mob* botOwner) { this->_botOwner = botOwner; }
	void SetRangerAutoWeaponSelect(bool enable) { GetClass() == Class::Ranger ? _rangerAutoWeaponSelect = enable : _rangerAutoWeaponSelect = false; }
	void SetBotStance(uint8 stance_id) { _botStance = Stance::IsValid(stance_id) ? stance_id : Stance::Passive; }
	void SetBotCasterRange(uint32 bot_caster_range) { m_bot_caster_range = bot_caster_range; }
	uint32 GetSpellRecastTimer(uint16 spell_id = 0);
	bool CheckSpellRecastTimer(uint16 spell_id = 0);
	uint32 GetSpellRecastRemainingTime(uint16 spell_id = 0);
	void SetSpellRecastTimer(uint16 spell_id, int32 recast_delay = 0);
	uint32 CalcSpellRecastTimer(uint16 spell_id);
	uint32 GetDisciplineReuseTimer(uint16 spell_id = 0);
	bool CheckDisciplineReuseTimer(uint16 spell_id = 0);
	uint32 GetDisciplineReuseRemainingTime(uint16 spell_id = 0);
	void SetDisciplineReuseTimer(uint16 spell_id, int32 reuse_timer = 0);
	uint32 GetItemReuseTimer(uint32 item_id = 0);
	bool CheckItemReuseTimer(uint32 item_id = 0);
	void SetItemReuseTimer(uint32 item_id, uint32 reuse_timer = 0);
	void ClearDisciplineReuseTimer(uint16 spell_id = 0);
	void ClearItemReuseTimer(uint32 item_id = 0);
	void ClearSpellRecastTimer(uint16 spell_id = 0);
	uint32 GetItemReuseRemainingTime(uint32 item_id = 0);
	void ClearExpiredTimers();
	void SetAltOutOfCombatBehavior(bool behavior_flag) { _altoutofcombatbehavior = behavior_flag;}
	void SetShowHelm(bool showhelm) { _showhelm = showhelm; }
	void SetBeardColor(uint8 value) { beardcolor = value; }
	void SetBeard(uint8 value) { beard = value; }
	void SetEyeColor1(uint8 value) { eyecolor1 = value; }
	void SetEyeColor2(uint8 value) { eyecolor2 = value; }
	void SetLuclinFace(uint8 value) { luclinface = value; }
	void SetHairColor(uint8 value) { haircolor = value; }
	void SetHairStyle(uint8 value) { hairstyle = value; }
	void SetDrakkinDetails(uint32 value) { drakkin_details = value; }
	void SetDrakkinHeritage(uint32 value) { drakkin_heritage = value; }
	void SetDrakkinTattoo(uint32 value) { drakkin_tattoo = value; }
	bool DyeArmor(int16 slot_id, uint32 rgb, bool all_flag = false, bool save_flag = true);

	int GetExpansionBitmask();
	void SetExpansionBitmask(int expansion_bitmask, bool save = true);

	void ListBotSpells(uint8 min_level);

	std::string GetHPString(int8 min_hp, int8 max_hp);

	bool AddBotSpellSetting(uint16 spell_id, BotSpellSetting* bs);
	bool DeleteBotSpellSetting(uint16 spell_id);
	BotSpellSetting* GetBotSpellSetting(uint16 spell_id);
	void ListBotSpellSettings();
	void LoadBotSpellSettings();
	bool UpdateBotSpellSetting(uint16 spell_id, BotSpellSetting* bs);
	void SetBotEnforceSpellSetting(bool enforcespellsettings, bool save = false);
	bool GetBotEnforceSpellSetting() const { return m_enforce_spell_settings; }

	const std::vector<BotSpells_Struct>& GetAIBotSpells() const { return AIBot_spells; }
	const std::vector<BotSpells_Struct>& GetAIBotSpellsEnforced() const { return AIBot_spells_enforced; }
	const std::map<uint16, BotSpellSetting>& GetBotSpellSettings() const { return bot_spell_settings; }

	void SetFeigned(bool in_feigned, Bot* b);

	// Class Destructors
	~Bot() override;

	// Publicized protected functions
	void BotRangedAttack(Mob* other);

	// Publicized private functions
	static NPCType *FillNPCTypeStruct(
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
	);
	void BotRemoveEquipItem(uint16 slot_id);
	void RemoveBotItemBySlot(uint16 slot_id
);
	void AddBotItem(
		uint16 slot_id,
		uint32 item_id,
		int16 charges = -1,
		bool attuned = false,
		uint32 augment_one = 0,
		uint32 augment_two = 0,
		uint32 augment_three = 0,
		uint32 augment_four = 0,
		uint32 augment_five = 0,
		uint32 augment_six = 0
	);
	uint32 CountBotItem(uint32 item_id);
	std::map<uint16, uint32> GetBotItemSlots();
	uint32 GetBotItemBySlot(uint16 slot_id);
	int16 HasBotItem(uint32 item_id);
	void RemoveBotItem(uint32 item_id);
	uint32 GetTotalPlayTime();

	// New accessors for BotDatabase access
	bool DeleteBot();
	std::vector<BotTimer_Struct> GetBotTimers() { return bot_timers; }
	void SetBotTimers(std::vector<BotTimer_Struct> timers) { bot_timers = timers; }
	uint32 GetLastZoneID() const { return _lastZoneId; }
	int32 GetBaseAC() const { return _baseAC; }
	int32 GetBaseATK() const { return _baseATK; }
	int32 GetBaseSTR() const { return _baseSTR; }
	int32 GetBaseSTA() const { return _baseSTA; }
	int32 GetBaseCHA() const { return _baseCHA; }
	int32 GetBaseDEX() const { return _baseDEX; }
	int32 GetBaseINT() const { return _baseINT; }
	int32 GetBaseAGI() const { return _baseAGI; }
	int32 GetBaseWIS() const { return _baseWIS; }
	int32 GetBaseFR() const { return _baseFR; }
	int32 GetBaseCR() const { return _baseCR; }
	int32 GetBaseMR() const { return _baseMR; }
	int32 GetBasePR() const { return _basePR; }
	int32 GetBaseDR() const { return _baseDR; }
	int32 GetBaseCorrup() const { return _baseCorrup; }

	void Signal(int signal_id);
	void SendPayload(int payload_id, std::string payload_value = std::string());
	void OwnerMessage(const std::string& message);
	void OwnerTell(const std::string& message); // a real tell to the player who owns us (raid chatter: a raid say reached every player in the zone)

	//Raid additions
	Raid* p_raid_instance;

	static uint8 spell_casting_chances[SPELL_TYPE_COUNT][Class::PLAYER_CLASS_COUNT][Stance::AEBurn][cntHSND];

	bool BotCastMez(Mob* tar, uint8 botLevel, bool checked_los, BotSpell& botSpell, Raid* raid);
	bool BotCastHeal(Mob* tar, uint8 botLevel, uint8 botClass, BotSpell& botSpell, Raid* raid);
	bool BotCastRoot(Mob* tar, uint8 botLevel, uint32 iSpellTypes, BotSpell& botSpell, const bool& checked_los);
	bool BotCastBuff(Mob* tar, uint8 botLevel, uint8 botClass);
	bool BotCastEscape(Mob*& tar, uint8 botClass, BotSpell& botSpell, uint32 iSpellTypes);
	bool BotCastNuke(Mob* tar, uint8 botLevel, uint8 botClass, BotSpell& botSpell, const bool& checked_los);
	bool BotCastDispel(Mob* tar, BotSpell& botSpell, uint32 iSpellTypes, const bool& checked_los);
	bool BotCastPet(Mob* tar, uint8 botClass, BotSpell& botSpell);
	bool BotCastCombatBuff(Mob* tar, uint8 botLevel, uint8 botClass);
	bool BotCastLifetap(Mob* tar, uint8 botLevel, BotSpell& botSpell, const bool& checked_los, uint32 iSpellTypes);
	bool BotCastSnare(Mob* tar, uint8 botLevel, BotSpell& botSpell, const bool& checked_los, uint32 iSpellTypes);
	bool BotCastDOT(Mob* tar, uint8 botLevel, const BotSpell& botSpell, const bool& checked_los);
	bool BotCastSlow(Mob* tar, uint8 botLevel, uint8 botClass, BotSpell& botSpell, const bool& checked_los, Raid* raid);
	bool BotCastDebuff(Mob* tar, uint8 botLevel, BotSpell& botSpell, bool checked_los);
	bool BotCastCure(Mob* tar, uint8 botClass, BotSpell& botSpell, Raid* raid);
	bool BotCastHateReduction(Mob* tar, uint8 botLevel, const BotSpell& botSpell);
	bool BotCastCombatSong(Mob* tar, uint8 botLevel);
	bool BotCastSong(Mob* tar, uint8 botLevel);
	bool BotCastTwitch(Mob* tar, uint8 botLevel, BotSpell& botSpell);

	bool CheckIfIncapacitated();
	bool IsAIProcessValid(const Client* bot_owner, const Group* bot_group, const Raid* raid);

	Client* SetLeashOwner(Client* bot_owner, Group* bot_group, Raid* raid, uint32 r_group) const;
	Mob* SetFollowMob(Client* leash_owner);

	Mob* GetBotTarget(Client* bot_owner);
	void SetOwnerTarget(Client* bot_owner, Mob* attack_target = nullptr);
	bool IsValidTarget(
		Client* bot_owner,
		Client* leash_owner,
		float lo_distance,
		float leash_distance,
		Mob* tar,
		float tar_distance
	);

	bool PullingFlagChecks(Client* bot_owner);
	bool ReturningFlagChecks(Client* bot_owner, float fm_distance);
	void BotPullerProcess(Client* bot_owner, Raid* raid);

	bool IsFDPulling() const { return m_fd_pull_state != FDPullState::None; }
	FDPullState GetFDPullState() const { return m_fd_pull_state; }
	void SetFDPullState(FDPullState s) { m_fd_pull_state = s; }
	uint16 GetFDPullTargetID() const { return m_fd_pull_target_id; }
	void SetFDPullTargetID(uint16 id) { m_fd_pull_target_id = id; }
	void FDPullerProcess(Client* bot_owner, Raid* raid);
	// The leader's answer to a boss: "bring them" (all of it), or "keep trying".
	void TacticsSplitAnswer(bool bring_all) { m_fd_bring_all = bring_all; }
	bool ExecuteFeignDeath();
	void ExecuteFDTag(Mob* target);
	float GetFDTagRangeSq();
	bool IsBeingChasedByAdds(const Mob* ignore_target) const;
	void ForgetOwnerTaggedOnly(NPC* npc); // feigned: the owner our tag put on its list goes too
	void FDPullReset(Client* bot_owner);
	void FDPullHandOver(Client* bot_owner, Mob* pull_target); // pull over, the camp's fight: keep its aggro
	// Two monks on one pull (DispatchPulls, raids): one tags, the other is
	// free -- it waits off the pack and, once the first lies feigned, tags
	// whichever of the pack is closest to it. Then they swap.
	uint16 GetFDPartnerID() const { return m_fd_partner_id; }
	void SetFDPartnerID(uint16 id) { m_fd_partner_id = id; }
	uint16 GetFDBringID() const { return m_fd_pull_state == FDPullState::Bringing ? m_fd_bring_id : 0; }
	bool HasFDTagged() const { return m_fd_pull_state == FDPullState::Tagging && m_fd_tagged; } // tagged, watching who comes
	// ^fdpull / ^fd: the player splits (the user, 2026-10-25). The monk tags
	// and brings whatever comes; ^fd feigns it where it is, and it stays down
	// until ^fdpull sends it at the next one.
	void StartManualFDPull(Mob* target); // a monk already on a pull gets up and goes for this one instead
	bool FDManualFeign();                // ^fd: false if it is not on a pull of ours
	void FDTell(const std::string& msg); // ^fdpull: a tell to the player (raid say carried zone-wide), and the log
	bool IsFDManual() const { return m_fd_manual && IsFDPulling(); }
	bool IsFDManualDown() const { return IsFDManual() && m_fd_pull_state == FDPullState::FeignWait; } // feigned (not a failed try: that one still has them on it)
	uint32 GetFDRetryMs() const { return m_fd_pull_state == FDPullState::FDCooldown ? m_fd_reuse_timer.GetRemainingTime() : 0; } // ^fd failed: next try in
	void FDPullNewCycle() { m_fd_pull_add_ids.clear(); } // one came in alone: the next cycle starts on the target again
	const std::vector<uint16>& GetFDPullAddIDs() const { return m_fd_pull_add_ids; } // the pack: every add our feigns shook off this cycle


	// Movement Methods
	void CalcMeleeDistances(
		const Mob* tar,
		const EQ::ItemInstance* const& p_item,
		const EQ::ItemInstance* const& s_item,
		bool behind_mob,
		bool backstab_weapon,
		float& melee_distance_max,
		float& melee_distance
	) const;

	// Combat Checks
	void SetBerserkState();
	bool CheckIfCasting(float fm_distance);
	void HealRotationChecks();
	void CheckCombatRange(Mob* tar, float tar_distance, bool& atCombatRange, const EQ::ItemInstance*& p_item, const EQ::ItemInstance*& s_item);

	// Try Combat Methods
	bool TryEvade(Mob* tar);
	bool TryFacingTarget(Mob* tar);
	bool TryRangedAttack(Mob* tar);
	bool TryClassAttacks(Mob* tar);
	bool TryPrimaryWeaponAttacks(Mob* tar, const EQ::ItemInstance* p_item);
	bool TrySecondaryWeaponAttacks(Mob* tar, const EQ::ItemInstance* s_item);
	bool TryPursueTarget(float leash_distance, glm::vec3& Goal);
	bool TryMeditate();
	bool TryAutoDefend(Client* bot_owner, float leash_distance);
	bool TryIdleChecks(float fm_distance);
	bool TryNonCombatMovementChecks(Client* bot_owner, const Mob* follow_mob, glm::vec3& Goal);
	bool TryBardMovementCasts();
	void SetRangerCombatWeapon(bool atArcheryRange);

	// Move-to-cast (docs/BOT_AI_REWORK.md, phase 1). The spell AI records the
	// most important cast it wanted but could not make because the target was
	// out of range; AI_Process then walks the bot into range instead of
	// silently skipping the cast, and holds it there long enough to cast.
	bool TryMoveToCast(Client* leash_owner, float leash_distance);
	void NoteOutOfRangeCast(uint16 spell_id, const Mob* tar);
	void ClearCastRangeIntent();
	// Walking to cast on this target was given up a moment ago: don't start again
	bool CastWalkGivenUp(uint16 target_id) const
		{ return target_id == m_cast_giveup_target_id && Timer::GetCurrentTime() < m_cast_giveup_until_ms; }
	void GiveUpCastWalk(uint16 target_id);
	bool IsHoldingCastPosition() const { return m_cast_position_hold_ms > Timer::GetCurrentTime(); }

	// Tactics (bot_tactics.cpp, docs/BOT_AI_REWORK.md phase 2+): the shared
	// plan of this bot's raid or group -- main tank, off-tanks, assist
	// target, CH chain -- and what this bot does with it.
	const BotTacticsPlan* GetTacticsPlan() const;
	void RefreshTactics(Raid* raid, Group* group);
	bool TacticsReservesCasting() const;   // in a running CH chain: no other casts
	bool TacticsChainCheck();              // our turn in the chain: cast it
	float TacticsHealerStandoff() const;   // a raid healer's distance from the mob; 0 = the class's own
	float TacticsBellyReach(Mob* tar) const; // spells only land on `tar` from this close; 0 = from anywhere
	float TacticsStripReach(Mob* tar) const; // `tar` area-rampages as well: the outer edge of where a caster is safe; 0 = no such mob, or we stay back
	bool TacticsMagicImmune(uint16 spell_id, Mob* tar); // `tar` is immune to magic: this spell would do nothing to it
	bool TacticsSpellTooFar(uint16 spell_id, Mob* tar); // ...and we are further: it would be resisted
	bool TacticsNoPetNow();                // a raid's area rampager is up: no new pet until it is over
	bool TacticsRaidHealerBuffOk(uint16 spell_id, Mob* tar) const; // a raid healer's mana for this buff
	bool TacticsHeal();                    // healer triage over the whole unit
	bool TryTacticsAssist(Client* leash_owner, float leash_distance);
	// The tank builds its lead on this mob first: do not go in yet. Asked by
	// everything that sends us at a mob: assist, auto-defend, ^attack (ordered).
	bool TacticsHoldForTank(Mob* t, bool ordered = false);
	Mob* TacticsRetarget(Mob* tar);
	void TacticsTankChecks(Mob* tar);
	void TryDefensiveDiscipline();
	bool TacticsPullActive() const;        // the player is pulling: hold camp
	bool TryTacticsResurrect();            // raise a fallen bot after the fight
	bool TacticsEvacCheck();               // wipe: we were told to evacuate the group
	bool TacticsEncounterPositioning(Mob* tar); // a raid encounter's front / reach

	// Holding camp after the owner died (docs/BOT_AI_REWORK.md phase 9). The
	// bot detaches from its dead owner (keeping the character id), stays in
	// its group / raid slot, fights, heals, resurrects the owner's corpse,
	// and waits -- until the owner is back in the zone or the time runs out.
	bool IsHoldingForOwner() const { return m_owner_hold_until_ms != 0; }
	// The hold runs out on the next Bot::Process tick (raid gone from another zone)
	void ExpireOwnerHold() { if (m_owner_hold_until_ms != 0) { m_owner_hold_until_ms = 1; } }
	void BeginOwnerHold();
	void ResumeFromOwnerHold(Client* owner);
	void EndOwnerHold();                   // time's up: leave the zone
	void OwnerHoldAI();

	// Charmed by an NPC: the bot fights for it -- its owner, the other bots
	// and their pets included -- until the charm fades or the charmer dies.
	// Melee only, like a charmed player (Client::AI_Process). The bot cannot
	// be the caster's pet (GetOwner() is its player), so it keeps its own
	// record; IsAttackAllowed reads it to put the bot on the charmer's side.
	bool IsCharmedByNPC() const { return m_npc_charmer_id != 0; }
	Mob* GetNPCCharmer() const;
	void StartNPCCharm(Mob* charmer);
	void EndNPCCharm();
	void NPCCharmAI();
	bool TryRezOwnerCorpse();
	// Wipe recovery (phase 24): the owner alive, its corpse here: summon it
	// over (necro / SK), then resurrect it for the experience
	bool TryOwnerCorpseCare(Client* owner);
	void StartCorpseSummon(Corpse* corpse, uint16 spell_id, Client* to);
	// ^summoncorpse: a summoner of the player's (spawned bots in sbl) brings
	// to's corpse, the bot answering for itself
	static void CommandSummonCorpse(Client* owner, const std::list<Bot*>& sbl, Client* to);

	// Raid mana (phase 26): no nukes on a raid target for healers, nor for
	// casters under a reserve
	bool TacticsConserveMana(Mob* tar) const;

	// After the Icewell test (phase 28):
	// - a healer short of mana, or with someone in its care low, casts
	//   nothing optional (debuffs, DoTs, nukes, combat buffs)
	bool TacticsHealerHoldsOptional() const;
	bool TacticsCareUnderPressure() const; // someone in our care is going down
	// - a debuff resisted twice on a mob (a mez three times) is left alone
	//   for a while: Icewell mobs carry 150+ MR
	void TacticsNoteResist(uint16 spell_id, Mob* target);
	bool TacticsResistBackoff(uint16 spell_id, Mob* target) const;
	// Would a group spell of ours land on `tar`? (our raid group, our group,
	// ourselves; a pet counts as its owner)
	bool TacticsInMyGroup(Mob* tar);
	// A buff went out: the unit's "buffing" count for ^ready
	void TacticsNoteBuffCast();
	// - mez is the plan's call, not a cast-chance roll (the chances table has
	//   mez at 0 for every class)
	bool TacticsHasMezWork() const;
	// - a mezzed add whose mez is about to wear off is mezzed again before
	//   it wakes (BOT_AI_SENTIENT.md, 2)
	bool TacticsRemezDue(Mob* add) const;
	// - only mezzed adds left near camp: the fight is not over, and the main
	//   tank may wake the plan's pick (everyone else still leaves it alone)
	bool TacticsWakeMezzed(Mob* tar) const;
	// - fight economy: a spell that will not pay off on a mob this close to
	//   dying is not cast (BOT_AI_SENTIENT.md, 4)
	bool TacticsNotWorthIt(uint16 spell_id, Mob* tar);
	// - aggro (BOT_AI_SENTIENT.md, 5): a non-tank with a mob on it and
	//   hurting feigns (monk skill, necro / SK spell); a tank taunts a mob
	//   off a healer or the player at once; melee burns its offensive
	//   discipline on a named or raid mob; a cleric keeps a death save on
	//   the main tank of a raid fight (7)
	bool TacticsShedAggro();
	bool TacticsFeignHold();               // lying feigned: true = do nothing else
	void TacticsApplyFeign();
	bool TacticsRescue();
	void TacticsBurn(Mob* tar);
	bool TacticsDeathSave();
	// - a caster in range of its target without line of sight walks until it
	//   has it (Skyshrine: every detrimental cast path silently skipped)
	void TacticsCheckLineOfSight(Mob* tar);
	// - AE detrimental spells: no AE mez that would catch the tank's mob or a
	//   held add, no other AE that would wake a mezzed one
	bool TacticsAoeUnsafe(uint16 spell_id, Mob* tar) const;
	// - buffs: what matters for that target, situational ones only when the
	//   situation is on, a few slots kept free, mana kept for heals
	bool TacticsBuffWanted(uint16 spell_id, Mob* tar) const;

	// Bard songs by situation (phase 25): travel song on the road, mana song
	// while the group meds; combat songs stay with the bard AI
	bool TacticsBardSongs(Client* leader);
	static std::string OwnerHoldBucketKey(uint32 bot_id);
	// OwnerHoldBucketKey holds the camp zone; ^recall writes this instead, and
	// the holding zone then ends the hold (Bot::Process) so it can spawn elsewhere.
	static constexpr const char *OWNER_HOLD_RECALLED = "recalled";

	// Auto-pull (phase 10): start / call off a pull of a mob the plan chose.
	bool TacticsStartPull(Mob* target);
	bool TacticsStartQueuedPull(Mob* target, Bot* partner = nullptr, bool catcher = false); // ^pull queue: monks feign-pull in parallel, in pairs in raids
	void TacticsAbortPull();
	glm::vec3 PullReturnPoint(Client* bot_owner); // camp if there is one, else the owner
	bool TacticsIsIncoming(Mob* m);               // one of ours is bringing it in and it is not at camp yet: nobody goes for it
	bool TacticsOutOfCamp(Mob* m);                // with a camp: further out than the raid fights (kCampHoldRadius), and the player not swinging at it

	// Pets (phase 12): only a tanking pet taunts; pets leave mezzed / handled adds
	void TacticsPetChecks();

	// Aggro (phase 13): close to the tank's hate on this mob, hold the damage
	bool TacticsAggroBackoff(Mob* tar);
	// ...and a raid's debuffs until a tank has it with a lead
	bool TacticsDebuffTooSoon(uint16 spell_id, Mob* tar);
	// A raid's wizards do not nuke with a stun (Markar's Discord)
	bool TacticsNoStunNukes() const;
	// An enchanter's last mana is Clarity's, not a nuke's or a Cripple's.
	bool TacticsSavesForClarity(uint16 spell_id) const;
	// The player we follow has not stood still long enough to begin this buff.
	bool TacticsLeaderMoving(uint16 spell_id);

	// Situational buffs (phase 14): water breathing for whoever is under
	// water, the zone's raid resist between fights
	// (in_place: at our camp or formation place, where a cast is not cancelled)
	bool TacticsSituationalBuffs(bool in_place);
	// Clarity for the unit's mana users, healers first (enchanters)
	bool TacticsManaBuffs();

	// The epics that have to be clicked (bot_epic_clicks.cpp): the bot uses the
	// one of its class by itself, if it wears it
	EQ::ItemInstance* WornEpicClick(uint16& slot_id);
	static bool HasEpicClick(uint8 class_id); // the epic of that class has to be clicked
	bool   GetEpicUse();                     // ^epic use: by itself (the default), or only when told
	void   SetEpicUse(bool on);
	uint16 EpicClickSpell();                 // its spell if it can be used now, else 0
	bool   UseEpicClick(Mob* tar);
	bool   TacticsEpicDot(Mob* tar);         // druid, shaman, necromancer
	void   TacticsEpicMelee();               // monk
	bool   TacticsEpicHaste();               // enchanter
	bool   TacticsEpicHasteInstead(uint16 spell_id, Mob* tar); // the staff gives it: no mana on this haste
	bool   EpicHasteFor(Mob* tar);
	bool   EpicHasteFits(Mob* tar, bool& has_it, bool& renew);
	bool   TacticsEpicPet();                 // magician
	bool   EpicOrbEmpty();
	bool   RenewEpicOrb();
	void   EpicItemSummoned(uint32 item_id); // Summon Orb landed
	bool   TacticsEpicUpkeep();              // between fights

	// Incoming damage (phase 19): taking almost none (no CH on a scratch)
	bool TacticsTargetQuiet(Mob* tar) const;

	// Stuck (phase 18): no progress toward the follow point / camp place for
	// a few seconds while far from it -> rejoin it. True = we moved.
	bool TacticsUnstick(const glm::vec3& goal, float dist);

	// Requests by tell (phase 17): "sow", "invis", "rez Tankbot"... from our
	// owner or a groupmate. False = not a request (small talk for the chat engine).
	bool TacticsTellRequest(Client* from, const std::string& message);

	// Runners (phase 11)
	bool TacticsSnareRunner(Mob* tar);       // the main target is going: snare it (one of us)
	bool TacticsTooFarFromCamp(Mob* tar);    // do not chase it out of camp
	bool TacticsBeneficial(uint32 spell_type, uint8 chance); // buffs / cures, own group then the raid
	bool TacticsClaimCast(Mob* tar, uint32 tag, uint16 spell_id); // false: someone else has it in the air
	bool TacticsPlayerSlowsFirst(Mob* tar) const;
	bool TacticsPlayerMezzesFirst(uint16 add_id) const;
	bool TacticsCampSlot(glm::vec3& out);  // our place at camp, false = no camp: follow
	// Pushes `goal` off the unit's fresh kill if it lies on it; true when we
	// stand on it ourselves (then move even if sitting).
	bool TacticsKeepOffLootSpot(glm::vec3& goal) const;
	bool TacticsTankPositioning(Mob* tar, const EQ::ItemInstance* p_item, const EQ::ItemInstance* s_item);

	// Sentient combat (docs/BOT_AI_SENTIENT.md):
	// - read the mob: a mob casting something that matters (a gate, a heal,
	//   an AE, a charm...) is bashed, kicked or stunned by one of us
	bool TacticsInterrupt(Mob* tar);
	bool TacticsInterruptStrike(Mob* caster); // bash / warrior kick, now
	// - healers: cancel a heal that would mostly overheal (mana is only
	//   spent when a cast lands), heal with what fits, sit between heals,
	//   chain clerics catch a dying groupmate, shamans cannibalize
	bool TacticsDuckHeal();
	bool TacticsPickHeal(Mob* tar, BotSpell& out);
	bool TacticsSafeToSit();
	bool TacticsChainEmergency();
	bool TacticsGroupHeal();
	bool TacticsCannibalize();
	void TacticsLichCheck();
	// - body language: a loose formation behind the player instead of a
	//   clump on top of them, glances and look-arounds when idle, facing
	//   whoever talks to us, a wave / cheer / bow when it fits
	bool TacticsFormationSlot(const Mob* leader, glm::vec3& out);
	float TacticsLeaderSpeed(const Mob* leader) const; // units a second, 0 = unknown
	// MoveToCommand: a following bot near its slot moves at its leader's pace.
	// Up to one client speed step (TrilogyMotion::ClientSpeed) over its own, or a
	// bot as fast as its leader never closes a gap.
	int FollowPace(int speed) const {
		return speed > 0 && m_follow_pace > 0 && Timer::GetCurrentTime() - m_follow_pace_ms < 500 ? std::min(speed + 7, m_follow_pace) : speed;
	}
	// The speed the movement commands move it at right now (BotMoveSpeed).
	void  NoteMoveSpeed(int speed) { m_move_speed = speed; }
	int   GetMoveSpeed() const { return m_move_speed; }
	// Its height with its feet on the ground at a whole-unit x/y, where a v29c
	// client puts it (TrilogyZoneServer::GroundedWireZ).
	float GroundedZ(int16 x, int16 y);
	static constexpr float kSameFloor = 3.0f; // ground further than this from it is another floor
	bool TacticsIdleFidget(Mob* leader);
	void TacticsSpokenTo(Client* who, const char* message);
	void TacticsQueueGesture(uint8 anim, uint32 delay_ms, uint16 face_id);
	void TacticsGestureCheck();
	// - repositioning around a mob is walked, not teleported: a fighter in
	//   its front half goes round its flank to the nearest spot behind, after
	//   a human moment; no swings on the way (also the tank turning the mob,
	//   raid front / reach moves, and bot pets via mob_ai.cpp)
	bool TacticsStepping(Mob* tar);                   // walking: true = nothing else this tick
	bool TacticsStepBehind(Mob* tar, float dist);     // true = set off
	bool TacticsPetStepping(Mob* pet, Mob* tar);
	bool TacticsPetStepBehind(Mob* pet, Mob* tar, float dist);
	static bool StepBegin(Mob* mover, BotStep& s, Mob* tar, const glm::vec3& goal, float arrive = 0.0f); // 0 = the usual tolerance
	static bool StepContinue(Mob* mover, BotStep& s, Mob* tar);
	static bool StepBehind(Mob* mover, BotStep& s, Mob* tar, float dist);

	// Public "Refactor" Methods
	static bool CheckSpawnConditions(Client* c);

protected:
	void BotMeditate(bool isSitting);
	bool CheckBotDoubleAttack(bool Triple = false);
	void PerformTradeWithClient(int16 begin_slot_id, int16 end_slot_id, Client* client, int16 forced_slot = -1);
	bool AIDoSpellCast(int32 i, Mob* tar, int32 mana_cost, uint32* oDontDoAgainBefore = nullptr) override;

	BotCastingRoles& GetCastingRoles() { return m_CastingRoles; }
	void SetGroupHealer(bool flag = true) { m_CastingRoles.GroupHealer = flag; }
	void SetGroupSlower(bool flag = true) { m_CastingRoles.GroupSlower = flag; }
	void SetGroupNuker(bool flag = true) { m_CastingRoles.GroupNuker = flag; }
	void SetGroupDoter(bool flag = true) { m_CastingRoles.GroupDoter = flag; }
	std::deque<int> bot_signal_q;

	std::vector<BotSpells_Struct> AIBot_spells;
	std::vector<BotSpells_Struct> AIBot_spells_enforced;
	std::vector<BotTimer_Struct> bot_timers;

private:
	// Class Members
	uint32 _botID;
	uint32 _botOwnerCharacterID;
	bool _spawnStatus;
	Mob* _botOwner;
	bool m_bot_archery_setting;
	bool _botCharmer;
	bool _petChooser;
	uint8 _petChooserID;
	bool berserk;
	EQ::InventoryProfile m_inv;
	double _lastTotalPlayTime;
	time_t _startTotalPlayTime;
	uint32 _guildId;
	uint8 _guildRank;
	std::string _guildName;
	std::string _surname;
	std::string _title;
	std::string _suffix;
	uint32 _lastZoneId;
	bool _rangerAutoWeaponSelect;
	uint8 _botStance;
	unsigned int RestRegenHP;
	unsigned int RestRegenMana;
	unsigned int RestRegenEndurance;
	Timer rest_timer;
	Timer ping_timer;
	int32	base_end;
	int32	cur_end;
	int32	max_end;
	int32	end_regen;
	bool feigned;
	Timer forget_timer; // our 2 min everybody forgets you timer
	
	Timer m_evade_timer; // can be moved to pTimers at some point
	Timer m_auto_defend_timer;
	uint16 m_auto_defend_held_id = 0; // TryAutoDefend: the pulled mob last left alone (logged once each)
	Timer auto_save_timer;
	bool m_dirtyautohaters;
	bool m_guard_flag;
	bool m_hold_flag;
	bool m_attack_flag;
	uint16 m_attack_order_id  = 0;     // ^attack: the mob ordered, until we are sent in
	bool   m_attack_order_now = false; // ...^attack now: no waiting for the tank
	uint32 m_attack_order_ms  = 0;     // ...given then (the log: how long it was held)
	const char* m_attack_order_why = nullptr; // ...the hold last logged (once per reason)
	uint16 m_lead_mob_id  = 0;         // TacticsHoldForTank: the mob we hold for...
	uint32 m_lead_from_ms = 0;         // ...since then...
	uint32 m_lead_seen_ms = 0;         // ...and last asked about
	const char* m_lead_why = "";       // ...why it held last (the ^attack log)
	bool m_attacking_flag;
	bool m_pull_flag;
	bool m_pulling_flag;
	bool m_returning_flag;
	FDPullState          m_fd_pull_state;
	uint16               m_fd_pull_target_id;
	uint32               m_fd_pull_started_ms = 0; // for the log: how long the split took
	uint8                m_fd_split_cycles    = 0; // feigns with adds on this pull (the log)
	bool                 m_fd_bring_all       = false; // it sees through feign death, or the leader said bring them: no splitting
	bool                 m_fd_manual          = false; // ^fdpull: the player splits; we tag, bring, and feign on ^fd only
	bool                 m_fd_incoming_said   = false; // "Incoming" called for this pull
	uint16               m_fd_partner_id      = 0;     // the other monk on this pull
	uint16               m_fd_tag_id          = 0;     // Tagging: the one of the pack we go for (0 = the target)
	bool                 m_fd_tagged          = false; // Tagging: tagged it, watching who comes (m_fd_tag_timer)
	uint32               m_fd_tagged_ms       = 0;     // ...since then
	uint32               m_fd_feigned_ms      = 0;     // FeignWait: since then (FD_STAND_ANYWAY_MS)
	uint16               m_fd_bring_id        = 0;     // Bringing: the one that came alone
	glm::vec3            m_fd_escape          = glm::vec3(0.0f); // too close to camp to feign: where we run first
	bool                 m_fd_escape_set      = false;
	uint32               m_fd_escape_ms       = 0;     // when it was picked (again after 7 s: stuck)
	uint8                m_fd_escape_runs     = 0;     // times we ran further from camp (FD_ESCAPE_MAX_RUNS)
	glm::vec3            m_fd_catch_spot      = glm::vec3(0.0f); // Catching: where we wait, off the pack
	bool                 m_fd_catch_spot_set  = false;
	uint32               m_fd_catch_spot_ms   = 0;     // when it was worked out (again every half second)
	uint32               m_fd_said_ms         = 0;     // the last "what I'm doing" log line while waiting
	glm::vec3            m_fd_drain           = glm::vec3(0.0f); // adds on us: where we drain them to before feigning
	bool                 m_fd_drain_set       = false;
	uint32               m_fd_drain_ms        = 0;     // since then (FD_DRAIN_MAX_MS)
	bool                 m_fd_room_said       = false; // "too close to split" said this pull
	uint16               m_bringing_in_id     = 0;     // a plain pull's mob, while we walk it home (GetBringingInID)
	uint16               m_rooted_reposition_target_id;
	std::vector<uint16>  m_fd_pull_add_ids;
	Timer                m_fd_tag_timer;
	Timer                m_fd_feign_check_timer;
	Timer                m_fd_reuse_timer;
	bool is_using_item_click;
	uint32 m_bot_caster_range;
	BotCastingRoles m_CastingRoles;

	// Move-to-cast state (TryMoveToCast)
	uint16 m_cast_range_target_id  = 0;
	uint16 m_cast_range_spell_id   = 0;
	uint8  m_cast_range_priority   = 0;     // 3 heal, 2 other beneficial, 1 detrimental
	uint32 m_cast_range_expire_ms  = 0;
	bool   m_cast_range_moving     = false;
	uint16 m_cast_giveup_target_id = 0;     // walking to cast on it was given up...
	uint32 m_cast_giveup_until_ms  = 0;     // ...so no new walk to it before then
	uint32 m_cast_position_hold_ms = 0;     // stay put (no follow, no interrupt) until then
	uint32 m_era_spell_ready_ms    = 0;     // spell bar locked until then (StartEraSpellRecovery)

	uint32 m_tactics_key = 0;               // BotTactics plan key, refreshed every AI_Process

	// Camp place cache (TacticsCampSlot) and tank turning throttle
	glm::vec3 m_camp_slot            = glm::vec3(0.0f);
	glm::vec3 m_camp_slot_camp       = glm::vec3(0.0f);
	uint32    m_camp_slot_sig        = 0xFFFFFFFF;
	uint32    m_tank_reposition_ms   = 0;
	size_t    m_tactics_cursor       = 0;   // round-robin over the raid for buffs
	uint32    m_encounter_reposition_ms = 0;
	uint32    m_owner_hold_until_ms  = 0;   // holding camp for a dead owner until then; 0 = not
	uint16    m_npc_charmer_id       = 0;   // the NPC whose charm holds us; 0 = none
	uint32    m_stood_ms             = 0;   // last stood up from sitting (Sit waits a moment after)
	uint32    m_sits_held            = 0;
	uint32    m_sits_held_logged_ms  = 0;
	uint32    m_owner_hold_check_ms  = 0;   // next look at the hold bucket for a ^recall
	uint32    m_owner_rez_retry_ms   = 0;
	bool      m_aggro_backoff        = false; // holding damage until the tank's lead is back
	uint32    m_situational_check_ms = 0;
	uint16    m_no_pet_logged_id     = 0;     // TacticsNoPetNow said so for this mob
	uint16    m_magic_immune_logged_id = 0;  // TacticsMagicImmune said so for this mob
	uint16    m_too_far_logged_id    = 0;     // TacticsSpellTooFar said so for this mob
	uint32    m_group_heal_check_ms  = 0;
	uint32    m_last_seen_in_world   = 0;     // GetLastSeenInWorld
	bool      m_rest_buffs_done      = false; // raid healer: this rest's buff mana is spent (RefreshTactics)
	uint32    m_era_sit_start_ms     = 0;     // when the current sit began (era regen's 60 s bonus)
	bool      m_era_was_sitting      = false;
	BotProgress m_follow_progress;          // walking to the follow point / camp place
	BotProgress m_cast_progress;            // walking to cast (TryMoveToCast)
	uint32    m_catchup_said_ms      = 0;
	uint16    m_heal_urgent_id       = 0;   // set by TacticsHeal around one AICastSpell
	uint32    m_corpse_summon_done_ms = 0;  // summoning the owner's corpse: done then
	uint16    m_corpse_summon_id     = 0;
	glm::vec3 m_owner_still_at       = glm::vec3(0.0f); // TryOwnerCorpseCare: where the owner last stopped...
	uint32    m_owner_still_from_ms  = 0;                // ...since then
	int64     m_mana_trend_last      = 0;                // NoteManaTrend: mana at the last tick...
	float     m_mana_trend           = 0.0f;             // ...its smoothed change per tick...
	uint8     m_mana_trend_ticks     = 0;                // ...over this many ticks
	uint16    m_corpse_summon_to_id  = 0;  // ...to this client (0: the owner)
	uint16    m_owner_rez_corpse_id  = 0;   // the corpse the offers below are for
	uint8     m_owner_rez_tries      = 0;
	uint32    m_bard_song_ms         = 0;
	uint32    m_mez_log_ms           = 0;
	uint32    m_los_check_ms         = 0;
	uint32    m_interrupt_check_ms   = 0;
	uint32    m_canni_check_ms       = 0;
	BotStep   m_step;                       // our walk around a mob (TacticsStepping)
	BotStep   m_pet_step;                   // our pet's (TacticsPetStepping)
	glm::vec3 m_formation_slot       = glm::vec3(0.0f); // TacticsFormationSlot cache...
	glm::vec4 m_formation_anchor     = glm::vec4(0.0f); // ...the leader's spot it was made for
	uint32    m_formation_built_ms   = 0;   // ...and the plan build it was ranked in
	uint32    m_formation_rank       = 0;   // our place in the rows, and how many there are
	uint32    m_formation_count      = 0;
	bool      m_formation_ok         = false;
	glm::vec3 m_formation_track      = glm::vec3(0.0f); // where the leader was when the facing was last taken...
	float     m_formation_facing     = 0.0f;            // ...and the way the formation faces: its direction of travel
	uint32    m_formation_track_ms   = 0;               // ...when the leader was there...
	float     m_leader_ups           = 0.0f;            // ...and how fast it went since (units a second)
	int       m_follow_pace          = 0;               // a following bot's speed cap, to keep pace with its leader...
	uint32    m_follow_pace_ms       = 0;               // ...set this recently (it lapses on its own)
	int       m_follow_step          = 0;               // ...this many client speed steps over the leader's
	glm::vec3 m_formation_ahead      = glm::vec3(0.0f); // a spot in front of the slot, to walk toward while the leader moves
	int       m_move_speed           = 0;               // GetMoveSpeed
	int16     m_grounded_x           = 0;               // GroundedZ cache: asked for this spot...
	int16     m_grounded_y           = 0;
	float     m_grounded_from        = -1.0e6f;         // ...from this height...
	float     m_grounded_z           = 0.0f;            // ...the answer
	uint32    m_fidget_ms            = 0;   // next idle glance
	int8      m_epic_use             = -1;  // ^epic use; -1 = not read yet
	uint32    m_epic_click_ms        = 0;   // monk: next look at its epic
	uint32    m_worth_log_ms         = 0;   // TacticsNotWorthIt logs at most this often
	uint32    m_feign_spell_ms       = 0;   // a feign spell of ours lands then (necro / SK)...
	int64     m_feign_spell_mana     = 0;   // ...our mana when we started it (spent = it landed)
	uint32    m_feign_stand_ms       = 0;   // feigned to shed aggro: up again then (0 = not ours)
	uint32    m_rescue_check_ms      = 0;
	uint32    m_burn_check_ms        = 0;
	uint32    m_death_save_check_ms  = 0;
	uint8     m_gesture_anim         = 0;   // one pending gesture (0 = none)...
	uint32    m_gesture_at_ms        = 0;
	uint16    m_gesture_face_id      = 0;   // ...made toward this one

	// Resists seen on our own casts (TacticsNoteResist)
	struct ResistNote {
		uint16 target_id = 0;
		uint16 spell_id  = 0;
		uint8  count     = 0;
		uint32 first_ms  = 0;
		uint32 until_ms  = 0;   // backing off until then
	};
	std::vector<ResistNote> m_resists;

	std::map<uint16, BotSpellSetting> bot_spell_settings;

	std::shared_ptr<HealRotation> m_member_of_heal_rotation;

	InspectMessage_Struct _botInspectMessage;
	bool _altoutofcombatbehavior;
	bool _showhelm;
	bool m_chat_enabled = false;
	bool _pauseAI;
	uint8 _stopMeleeLevel;
	int m_expansion_bitmask;
	bool m_enforce_spell_settings;

	// Private "base stats" Members
	int32 _baseMR;
	int32 _baseCR;
	int32 _baseDR;
	int32 _baseFR;
	int32 _basePR;
	int32 _baseCorrup;
	int32 _baseAC;
	int32 _baseSTR;
	int32 _baseSTA;
	int32 _baseDEX;
	int32 _baseAGI;
	int32 _baseINT;
	int32 _baseWIS;
	int32 _baseCHA;
	int32 _baseATK;
	uint16 _baseRace;	// Necessary to preserve the race otherwise bots get their race updated in the db when they get an illusion.
	uint8 _baseGender;	// Bots gender. Necessary to preserve the original value otherwise it can be changed by illusions.

	// Class Methods
	void LoadAAs();
	void GenerateBaseStats();
	void GenerateAppearance();
	int32 GenerateBaseHitPoints();
	int32 GenerateBaseManaPoints();
	void GenerateSpecialAttacks();
	void SetBotID(uint32 botID);
	void SetAttackingFlag(bool flag = true) { m_attacking_flag = flag; }
	void SetPullingFlag(bool flag = true) { m_pulling_flag = flag; }
	void SetReturningFlag(bool flag = true) { m_returning_flag = flag; }

	// Private "Inventory" Methods
	void GetBotItems(EQ::InventoryProfile &inv);
	void BotAddEquipItem(uint16 slot_id, uint32 item_id);
	void SendFistsGlow();

	// Private "Pet" Methods
	bool LoadPet();	// Load and spawn bot pet if there is one
	bool SavePet();	// Save and depop bot pet if there is one
	bool DeletePet();

	public:

	int32 CalcItemATKCap() final;
};

bool IsSpellInBotList(DBbotspells_Struct* spell_list, uint16 iSpellID);

#endif // BOT_H
