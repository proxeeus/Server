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

#pragma once

#include "client.h"
#include "trilogy_appearance.h"
#include "trilogy_cursor.h"
#include "trilogy_loot.h"
#include "trilogy_swings.h"
#include "../common/eq_stream_intf.h"
#include "../common/patches/trilogy_structs.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <set>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class TrilogyZoneServer;

// ============================================================
// TrilogyStream — null EQStreamInterface adapter
//
// All outgoing packet sends are no-ops.  TrilogyClient overrides
// QueuePacket and FastQueuePacket so all actual data flows through
// TrilogyZoneServer::SendToSession (EQNetwork UDP path).
//
// GetRemoteIP / GetRemotePort return the UDP endpoint of the session
// so Client's constructor can store them as ip / port.
// ============================================================
class TrilogyStream final : public EQStreamInterface {
public:
	TrilogyStream(const std::string& addr, uint16 port);

	// Packet I/O — all no-ops; TrilogyClient intercepts before here.
	void                  QueuePacket(const EQApplicationPacket* p, bool ack_req = true) override {}
	void                  FastQueuePacket(EQApplicationPacket** p, bool ack_req = true) override;
	EQApplicationPacket*  PopPacket() override { return nullptr; }

	// Connection management — no-ops on a fake stream.
	void  Close()         override {}
	void  ReleaseFromUse()override {}
	void  RemoveData()    override {}

	// The client came back from a network drop under a new address.
	void SetRemote(const std::string& addr, uint16 port);

	// Endpoint info — returned from the actual UDP session address.
	std::string   GetRemoteAddr() const override { return m_addr; }
	uint32        GetRemoteIP()   const override { return m_ip;   }
	uint16        GetRemotePort() const override;

	// State — always report ESTABLISHED so Client doesn't think we're gone.
	bool          CheckState(EQStreamState s) override { return s == ESTABLISHED; }
	EQStreamState GetState()                  override { return ESTABLISHED; }
	std::string   Describe()    const override;

	// Opcode manager — not used; TrilogyClient does its own translation.
	void           SetOpcodeManager(OpcodeManager** opm)    override {}
	OpcodeManager* GetOpcodeManager()              const override { return nullptr; }

	// Stats — zeroed out.
	Stats GetStats() const override { Stats s{}; memset(&s, 0, sizeof(s)); return s; }
	void  ResetStats()     override {}

	EQStreamManagerInterface* GetManager() const override { return nullptr; }

	const EQ::versions::ClientVersion ClientVersion() const override {
		return EQ::versions::ClientVersion::Trilogy;
	}

private:
	std::string m_addr;
	uint32      m_ip;   // network byte order (from inet_aton / inet_addr)
	uint16      m_port; // host byte order
};

// ============================================================
// TrilogyWeaponGraphic — the weapon model byte to put on the v29c wire for
// `mob`'s primary or secondary hand (Spawn_Struct equipment[7..8],
// WearChange_Struct slot_graphic).  `material` is what the server would
// display, GetEquipmentMaterial(material_slot) when not given.  A model v29c
// has passes through unchanged; anything else goes through
// Trilogy::WeaponModels::Resolve (common/patches/trilogy_weapon_models.h),
// using the item in that hand when it is where the number came from.
// `mob` may be null.  Weapon slots only — armor materials are not models.
// ============================================================
uint8_t TrilogyWeaponGraphic(const Mob* mob, uint8_t material_slot);
uint8_t TrilogyWeaponGraphic(const Mob* mob, uint8_t material_slot, uint32_t material);

// ClassicItem_Struct.idfile for an item (see Trilogy::WeaponModels::ResolveIDFile).
std::string TrilogyItemIDFile(const char* idfile, uint32_t item_id, int item_type, uint32_t slots);

// ============================================================
// TrilogyClient — a proper Client subclass backed by an EQNetwork
// UDP session managed by TrilogyZoneServer.
//
// Inheriting from Client means:
//   - entity_list.AddClient() works without changes
//   - client_list membership → QueueClients broadcasts reach us
//   - hate lists, NPC aggro, group/raid all work normally
//   - CastToClient() returns a valid pointer (safe for all callers)
//   - Titanium clients see this player via FillSpawnStruct → OP_NewSpawn
//
// QueuePacket / FastQueuePacket are overridden to translate outgoing
// Titanium-format EQApplicationPackets into EQNetwork wire format and
// deliver them through TrilogyZoneServer::SendToSession.
//
// Packets whose opcodes have no translation are silently dropped
// (not crashing is the priority; completeness is incremental).
// ============================================================
class TrilogyClient final : public Client {
public:
	TrilogyClient(TrilogyZoneServer* tzs,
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
	              uint16_t           port);

	~TrilogyClient() override = default;

	bool IsTrilogyClient() const override { return true; }
	bool SendSensedTrap(float x, float y) override;

	// GM tools; see trilogy_gm.cpp
	void        SendGMRestrictions() override;
	bool        SetSnooper(Client* gm) override;
	std::string GetSnooper() const override { return m_snooper; }
	void        HandleSnoopedChat(const uint8_t* payload, uint32_t plen);
	void        SyncCarriedItems() override;
	void        SendEmptySlot(int16 slot_id) override;
	bool        SendSkillsOf(Client* other) override;
	void        PrintPopup(const EQApplicationPacket* app);
	void        SendBankItemsGone(const std::set<uint32>& refnums) override;

	void HandleSoulmarks(uint16_t opcode, const uint8_t* payload, uint32_t plen); // trilogy_soulmarks.cpp

	void HandleGuildWar(uint16_t opcode, const uint8_t* payload, uint32_t plen); // trilogy_guild_war.cpp

	// PvP offered by a quest: open the client's own "ARE YOU SURE" (0xcf21) and
	// go PvP only when it answers Yes with the same packet.
	void AskPVP() override;
	void HandlePVPAnswer();

	// The client reports its own death (0x4a20); `type` is what killed it.
	void DieFromClient(Mob* killer, int32_t damage, uint8_t type);
	// Lava, Drowning or Falling while such a death is being sent, else 0.
	uint8_t EnvDeathType() const { return m_env_death; }

	// Kick (override) — put the kick on the wire before flipping client_state.
	//
	// Client::Kick only sets CLIENT_KICKED.  That works for a Daybreak client
	// because the stream dies with it; TrilogyStream::Close() is a no-op and
	// CheckState always answers ESTABLISHED, so the v29c client was never told
	// anything and kept playing against a zone that had already deleted its
	// Client — the "nothing can end a Trilogy session" half of the gap.
	//
	// Every kick path in the server funnels through here: #kick, WorldKick (GM
	// /kick and ServerOP_KickPlayer from world), the auth/ban check at zone-in,
	// the inventory-desync and chat-flood guards, quest Kick(), and the
	// name/class/race change commands.
	void Kick(const std::string& reason) override;

	// Lore conflict check (override).
	//
	// The base Client::CheckLoreConflict queries m_inv only.  Trilogy direct-DB
	// ops (buy/sell/bank/HandleMoveItem) mutate the `inventory` table without
	// touching m_inv, so it goes stale during a session and the base check can
	// miss items the player actually owns.  Query DB authoritatively here so
	// every caller (loot, summon, forage, the buy path, …) sees the real state.
	bool CheckLoreConflict(const EQ::ItemData* item) override;

	// HP / mana regen (overrides).  With Character:TrilogyEraRegen on (default)
	// both return exactly what v29c predicts for its own bar every 6 s
	// (eqgame.exe 0x426ee4) — Mob::CalcEraHPRegen / CalcEraManaRegen in
	// client_mods.cpp — so the bar no longer snaps on every server update.
	// With the rule off: stock Client::CalcHPRegen, and for mana the classic
	// server-side formula (a server choice; see CalcManaRegen):
	//   standing → +2
	//   sitting + below 50% mana → +(MEDITATE/10) + (Level - Level/4) + 4
	//   sitting + at/above 50% mana → +(Level + 6)
	int64 CalcHPRegen(bool bCombat = false) override;
	int64 CalcManaRegen(bool bCombat = false) override;

	// Food AND water non-zero, as the client sees them: the ZN_OP_Stamina
	// refresh ships m_pp.hunger_level / thirst_level clamped to 0..6000, and the
	// regen tick zeroes the base HP and base mana ticks when either is
	// 0 (0x4270d0, 0x42723b) whatever Character:EnableHungerPenalties says —
	// which is why this is not IsStarved().
	bool IsEraFed() const { return m_pp.hunger_level > 0 && m_pp.thirst_level > 0; }

	// ==== Stamina bar, berserk strength, carried weight ====
	//
	// The client runs its own copy of the bar and takes ours every time
	// ZN_OP_Stamina arrives, so both sides follow the same rules:
	//   swing (0x4b3500)  fists or a weapon under 2.6 lb +1 one time in 3, up to
	//                     5.0 lb +1 one time in 2, up to 10.0 lb +1, heavier +2
	//   jump  (0x4d6ac5)  +10; the client refuses to jump at 90 or more
	//   6 s tick (0x480a94)  +1 hungry or thirsty, +1 running, +1 in water;
	//                     -10 when nothing changed it since the last tick
	//   stamina spells (effect 24)  by their value
	// Fatigue at or over the player's STA costs up to 10 STR, AGI and DEX
	// (0x41b9e0).
	static constexpr uint64_t kEraTickMs = 6000;

	void AddFatigue(int amount) override;
	int  GetFatigueStatPenalty() const override;
	void OnWeaponSwing(int16 slot_id) override;
	int  GetFatigue() const { return m_fatigue; }

	// Runs every kEraTickMs from TrilogyZoneServer::Tick: the fatigue tick, and
	// stats and AC again when the carried weight has changed.
	void ProcessEraTick();

	// Tells the client too: 0xa921 / 0xaa21 switch its own berserk strength and
	// to-hit bonus (client packet cases 0x21a9 / 0x21aa).
	void SetBerserk(bool is_berserk) override;

	// The base version adds up m_inv, where bags and general slots are stale for
	// Trilogy (HandleMoveItem writes the database only), so a monk kept a weight
	// penalty, or lost none, until zoning.  This one reads the database, at most
	// once per tick.  Same sum as the client (0x41bc98): a stack counts once, a
	// bag lightens its contents, 40 coins weigh a pound, less in a coin purse.
	uint32 CalcCurrentWeight() override;

	// Meditation gate (override) — pre-Luclin, meditating IS having the spell
	// book open, and the book only stops being required at level 35.  Below that
	// a seated caster who has not opened the book gets the plain seated tick, not
	// the Meditate return, and earns no Meditate skill-ups.  The open/closed state
	// arrives as OP_Medding 0x5821 and lives in Client::medding.
	bool CanMeditate() override;

	// Level at which Meditate stops requiring an open spell book.  Classic EQ
	// announced this in the level-35 skill message; from 35 on, a seated caster
	// meditates whether or not the book is up.
	static constexpr uint8 kMeditateNoBookLevel = 35;

	// XP-for-level (override) — use the exact v29c race×class formula.  The
	// v29c eqgame.exe computes the XP-bar fill internally using this same
	// hardcoded table (0x4807fc / 0x480391; class 900 for a warrior), so the
	// server-side threshold MUST match or the bar visually fills before the
	// server-side ding fires (Human Warrior level 2 = 900 in v29c, but EQEmu's
	// default formula yields 1000 — that 100-exp window is what made the user
	// report "bar full, no ding").  This override is unconditional so users
	// don't need to flip Character:UseOld{Class,Race}ExpPenalties for Trilogy.
	uint32 GetEXPForLevel(uint16 check_level) override;

	// Override both queue paths to intercept all outgoing packets.
	void QueuePacket(const EQApplicationPacket* app,
	                 bool               ack_req       = true,
	                 CLIENT_CONN_STATUS filter_status  = CLIENT_CONNECTED,
	                 eqFilterType       filter         = FilterNone) override;

	void FastQueuePacket(EQApplicationPacket** app,
	                     bool               ack_req       = true,
	                     CLIENT_CONN_STATUS filter_status  = CLIENT_CONNECTED) override;

	// Called from TrilogyZoneServer::HandleClientUpdate to track the
	// player's position in the entity system (for NPC aggro, proximity, etc.)
	// and broadcast movement to nearby Titanium clients.
	void TrilogyPositionUpdate(float x, float y, float z, float heading);

	// Server-side zone-line detection (a server-side design).
	//
	// Iterates zone->trilogy_zone_line_list (populated from trilogy_zone_points,
	// direct EQClassic import) with these semantics:
	//
	//   UseNewZoning=0  -> old-mode box test |dx|<=Zrange && |dy|<=Zrange with
	//                      Z tolerance (maxZDiff, 50000 if 0) and eye-level
	//                      GetZ()+10 >= zp->z guard, plus LOS.
	//   UseNewZoning=1  -> X-based plane crossing (playerX >= triggerX or <=,
	//                      per sign of triggerX) with MinVert/MaxVert Z-wall.
	//   UseNewZoning=2  -> Y-based plane crossing, same idea.
	//
	// On fire, computes the destination via the keepX/Y/Z + preloaded
	// dest_CenterPoint/dest_MinVert/dest_MaxVert (see zone.h TrilogyZoneLineNode)
	// remap, stores it in m_ZoneSummonLocation, sets m_trilogy_use_eqclassic_dest
	// so Handle_OP_ZoneChange takes it verbatim, and dispatches
	// OP_RequestClientZoneChange. Downstream flow is unchanged from other zoning
	// paths (client replies OP_ZoneChange, HandleZoneChange -> DoZoneSuccess).
	//
	// Called from TrilogyPositionUpdate every position tick; O(N) over the
	// zone's trilogy_zone_line_list (typically 1-10 entries).
	void CheckTrilogyZoneLines();

	// Zoning state machine — called by TrilogyZoneServer on the client's first
	// ZN_OP_ClientUpdate to signal that the 3D world is instantiated and buffered
	// spawn/ground packets can be released.
	bool IsZoning() const { return m_is_zoning; }
	void OnClientReady();

	uint16_t GetPlayerSpawnId() const { return m_player_spawn_id; }

	// Build and send every door in the current zone as a v29c OP_SpawnDoor
	// (0x9520) packet — one packet per door.  Called from TrilogyZoneServer at
	// zone-in completion.  While m_is_zoning is true the packets are buffered in
	// m_deferred_spawns and released by OnClientReady() once the 3D world is up.
	void SendDoorSpawns();

	// Send a fully-built wire packet, or buffer it in m_deferred_spawns when
	// the client is still zoning (the 3D world is not instantiated yet, so
	// anything positional sent now is dropped on the floor).  Same contract
	// SendDoorSpawns and HandleGroundSpawn use internally; exposed because the
	// dropped-coin piles (0x0720) are tracked in TrilogyZoneServer rather than
	// in entity_list, so they cannot ride the OP_GroundSpawn path.
	void QueueRawOrDefer(uint16_t opcode, const uint8_t* data, uint32_t size);

	// Translate an EQEmu entity ID to the Trilogy wire ID for this client.
	// EQEmu assigns GetID() via entity_list; Trilogy knows this client as
	// m_player_spawn_id.  All other IDs pass through unchanged.
	uint32_t TranslateId(uint32_t id) const {
		return (id == static_cast<uint32_t>(GetID()))
		       ? static_cast<uint32_t>(m_player_spawn_id) : id;
	}

	// Refresh the client's coin display by a signed per-denomination delta.
	// Called by TrilogyZoneServer::Tick()'s money reconciliation; sends one
	// OP_TradeMoneyUpdate (0x3d21) per non-zero amount.
	void SendTrilogyMoneyDelta(int32 copper, int32 silver, int32 gold, int32 platinum);

	// Play the client's own purchase sound (BuyItem.WAV) at this player.
	void SendTrilogyCoinSound();

	// True while the v29c client is holding its input-block counter
	// (player object +0xe5c): casting, a loot window, or a trade window.  Any
	// 0x7f21 that is not a bard-song pulse releases that hold (eqgame.exe
	// 0x4279b4 → 0x41f0c0 fails → both counters decremented), so regen-only
	// mana updates wait until it is false.
	bool InputHoldActive() const;
	// Send the regen mana update held back by HandleManaChange, once no hold
	// is active.  Called from TrilogyZoneServer::Tick() each iteration.
	void FlushDeferredMana();

	// Tell the client which discipline is running (0xf221), and 0 when it ends.
	// Called from TrilogyZoneServer::Tick() each iteration; sends on change.
	void SyncDiscipline();

	// Bring the client's rain or snow in line with the last OP_Weather.  Called
	// from TrilogyZoneServer::Tick() each iteration as well.
	void SyncWeather();
	// What the zone-in weather packet showed: 0 clear, 1 rain, 2 snow.
	void SetZoneInWeather(uint8_t kind) { m_weather_want = m_weather_shown = kind; }

	// The player cancelled a cast or song: stop it and tell those nearby.
	void StopCastForClient();

	// Drain at most one queued OP_SpecialMesg per call, no faster than
	// kTextDrainIntervalMs.  Called from TrilogyZoneServer::Tick() each
	// iteration.  See m_pending_text_q comment in the header for why.
	void DrainPendingText();

	// Send the swings whose turn has come (see trilogy_swings.h). Every Tick.
	void SendDueSwings();

	// " combat rel=.. unrel=.. superseded=.. stale=.. capped=.. cast rel=.. unrel=.."
	// for the BW diag line; resets the counters.
	std::string TakeCombatStats();

	// True when this combat/cast packet involves neither this client as source
	// nor as target: a bot, pet or mob event it only watches. Those go out
	// without ARQ (Zone:TrilogyBystanderCombatUnreliable) -- cosmetic, and the
	// reliable channel is what a 70-bot raid saturates.
	bool IsBystanderEvent(uint32_t source_id, uint32_t target_id) const;

	// Depth of the paced text/combat queue.  Read by
	// PlayerBotChatEngine::ZoneTextPressureHigh() so bot chat is not GENERATED
	// into a session that is already backed up -- skipping generation preserves
	// the queue for combat text, faction messages and tells, which is what a
	// player actually needs.  Measure pressure, not Trilogy population: five
	// idle Trilogy clients are harmless and one mid-raid client is not.
	size_t PendingTextDepth() const { return m_pending_combat_q.size(); }

	// ---- Merchant / vendor window state ----
	// One open merchant window's contents, keyed by the window slot the client
	// echoes back on buy.  Populated as OP_ItemPacket(ItemPacketMerchant) packets
	// are translated; read by TrilogyZoneServer's buy/sell handlers.
	struct MerchantWindowEntry {
		uint32_t item_id        = 0;
		uint32_t price          = 0;   // full per-unit buy price (copper) — charged as-is
		int32_t  merchant_count = -1;  // -1 = infinite regular stock; >=0 = temp/unique stock
		uint32_t merchant_slot  = 0;   // EQEmu merchant slot (for SaveTempItem on temp stock)
		int16_t  charges        = 0;
	};
	const MerchantWindowEntry* GetMerchantWindowItem(int slot) const {
		auto it = m_merchant_window.find(slot);
		return (it == m_merchant_window.end()) ? nullptr : &it->second;
	}
	void SetMerchantWindowItem(int slot, const MerchantWindowEntry& e) { m_merchant_window[slot] = e; }
	void EraseMerchantWindowItem(int slot) { m_merchant_window.erase(slot); }
	void ClearMerchantWindow() { m_merchant_window.clear(); }
	float    GetMerchantRate()  const { return m_merchant_rate; }
	uint16_t GetMerchantNpcId() const { return m_merchant_npc_id; }
	void FlushPendingLootEcho();

	// ---- v29c cursor ----
	// The rules are in trilogy_cursor.h.  Every cursor delivery goes through
	// EnqueueOrSendSummonedItem, which sends one item at a time.  The
	// OnClientCursor* calls come from TrilogyZoneServer::OnMoveItem and from the
	// few places where the server empties the cursor itself.
	void EnqueueOrSendSummonedItem(uint16_t opcode, uint32_t item_id, int16_t charges,
	                               const uint8_t* wire, uint32_t size);
	// Sends a bag that was waiting for its contents.  Called every tick, and
	// after a loot so the bag goes out before the loot echo.
	void SettleCursorDeliveries();
	void OnClientCursorPulled();
	void OnClientCursorHolding(uint32_t item_id, int16_t charges);
	void OnClientCursorCleared();
	bool OnClientRefusedDuplicate();
	const TrilogyCursor::DeliveryQueue& GetCursorState() const { return m_cursor_queue; }

	// The `inventory` table is what counts for a Trilogy cursor: an item lifted
	// from a slot keeps its row there until it is put down.  So a new item gets a
	// row of its own instead of a SaveCursor, which would rewrite every cursor
	// row from an m_inv that can be out of date.
	bool StoreItemOnCursor(const EQ::ItemInstance& inst) override;
	void RebuildCursorFromDB();
	// Next free cursor row (33, then 8001-8999), or -1.
	static int AllocCursorDbSlot(uint32 char_id);

	// ---- v29c corpse loot slot renumbering + retransmit dedup ----
	// v29c's corpse UI is a fixed 30-entry list (0x496743 compare 0x2052; a slot
	// >= 30 is taken as bag content of slot (n-30)/10).  EQEmu's Corpse::MakeLootRequestPackets
	// walks loot_slot from CORPSE_BEGIN (23) using whichever bits are set in the
	// CORPSE_BITMASK, producing sparse, non-1-based slot IDs (e.g. 23-30, 33, 34-54, 56
	// under the `<<34` layout).  That gives wire slots 1-8, 11, 12-32, 34 — gaps at 9,
	// 10, 33 and a lone slot at 34 that overflows the v29c array.
	//
	// We keep EQEmu's iteration untouched and renumber at the wire boundary: for each
	// outbound ItemPacketLoot, assign the next sequential wire index (1..30) and store
	// the mapping wire_slot → emu_slot on TrilogyClient.  Inbound OP_LootItem uses the
	// reverse lookup to recover the correct emu slot for Handle_OP_LootItem dispatch.
	// Resets on every OP_LootRequest so each corpse open starts fresh at slot 0.
	//
	// Also tracks the last processed LootingItem to dedupe ARQ retransmits — v29c's
	// EQNetwork will re-send OP_LootItem if it thinks the server didn't ACK in time,
	// and the second delivery hits Corpse::LootCorpseItem's 10ms cooldown check
	// (corpse.cpp:1451) which calls ResetLooter() — corpse's m_being_looted_by_entity_id
	// gets cleared and every subsequent LootItem fails the IsBeingLootedBy check
	// (corpse.cpp:1476), echoing back to the client without delivering anything.  User
	// perceives this as "loot 1, then close/reopen to loot more."  Dropping duplicate
	// LootingItem packets at the Trilogy dispatch prevents the cooldown from tripping.

	// Assign the next wire slot for an outbound corpse-item packet.  Called by
	// HandleItemPacket for ItemPacketLoot.  Returns -1 (drops the item) if we've
	// already assigned 30 slots for the current loot session.
	int16_t AssignLootWireSlot(int16_t emu_slot);

	// Look up the emu slot for an inbound wire loot slot.  Called by TrilogyZoneServer::
	// OnOpcode for ZN_OP_LootItem.  Returns -1 if the wire slot was never assigned
	// (client bug / stale packet) so the dispatcher can drop it cleanly.
	int16_t LookupLootEmuSlot(int16_t wire_slot) const;

	// Reset the per-loot-session slot map and dedup state.  Called by TrilogyZoneServer::
	// OnOpcode when a fresh OP_LootRequest arrives.
	void ResetLootSession();

	// Retransmit dedup — returns true if this incoming LootingItem is a duplicate of
	// the most recent one (same lootee + wire slot within kLootDedupWindowMs).
	// Updates the tracked state as a side effect when returning false.
	bool IsDuplicateLootItem(uint32_t lootee, int16_t wire_slot);

	// Retransmit dedup for client-reported environmental damage (OP_Action 0x5820,
	// type 0xFA lava / 0xFB drowning / 0xFC falling / 0xFD trap).  Returns true if
	// this report is an ARQ resend of the previous one — same damage type and amount
	// inside kEnvDamageDedupWindowMs — and updates the tracked state otherwise.
	// Unlike loot, env damage MUTATES HP on arrival, so a duplicate is not merely a
	// no-op: it double-charges the player.  Real ticks arrive at 1 Hz (measured:
	// drowning at exactly one per second), and ARQ resends land within 75-250 ms, so
	// the window sits comfortably between the two.
	bool IsDuplicateEnvDamage(uint8_t dmgtype, int32_t damage);

	// Apply one client-reported environmental damage tick (OP_Action 0x5820).
	// Enforces the zone-in grace window and the retransmit dedup, then hands off
	// to the stock Client::Handle_OP_EnvDamage so Trilogy gets the same GM /
	// invulnerability / fall-into-water / EnvironmentDamageMulipliter /
	// EVENT_ENVIRONMENTAL_DAMAGE / Death() behaviour as every other client.
	void HandleEnvDamage(uint8_t dmgtype, int32_t damage, int16_t detail);

	// ---- Bot ^invgive cursor materialization ----
	// Bridge methods that delegate to TrilogyZoneServer.  See trilogy_zone.h
	// for behaviour.  Called from bot_commands/inventory.cpp around
	// Bot::FinishTrade(BotTradeClientNoDropNoTrade) so that the cursor item
	// (which on Trilogy lives at cursor_from_db / DB 33 / 8000-8010 rather
	// than m_inv.cursor) is visible to the shared trade code.
	int  MaterializeCursorForBotTrade();
	void FinalizeCursorAfterBotTrade(int src_db);

	// ---- GM #summonitem target-slot picker ----
	// v29c only renders one cursor item (slot 33); pushing to the queue at
	// DB 8000-8010 makes items invisible and then CheckLoreConflict refuses
	// future summons of the same lore item forever (server thinks the player
	// owns it — because they do — but the client can't see it).
	//
	// Returns a DB slot the base SummonItem can hand `to_slot`:
	//   • EQ::invslot::slotCursor (33) if the visible cursor is empty.
	//   • First free general slot (DB 23-30) if cursor is busy.
	//   • First free bag-content slot (DB 251-330 inside an equipped container)
	//     if general is also full.
	//   • -1 if the visible inventory is completely full; caller must refuse.
	// DB-authoritative (mirrors FindFreeTrilogyInvSlot in trilogy_zone.cpp).
	int PickSummonTargetSlot() const;

	// GM #summonitem escape hatch — purge any DB rows at cursor slots (33 /
	// 8000-8010) matching item_id, plus the m_inv cursor entry if it matches.
	// Trade cancel/close doesn't always fire on v29c (client sometimes closes
	// the trade window without sending OP_CancelTrade), leaving items staged
	// from cursor stranded in DB while the client cursor is visually empty.
	// The next `#si <same_id>` then hits the lore check on the orphan and
	// refuses forever.  A GM re-summoning the same item is asking for a fresh
	// copy — nuke any stale cursor rows so PickSummonTargetSlot + the base
	// SummonItem CheckLoreConflict see a clean state.  No-op if nothing
	// matches.  Returns number of DB rows deleted (for logging).
	int PurgeStaleCursorRowsForItem(uint32 item_id);

private:
	TrilogyZoneServer* m_tzs;
	uint64_t           m_session_key;
	uint16_t           m_player_spawn_id;

	// Dispatch incoming Titanium app packet to the appropriate translator.
	void TranslateAndSend(const EQApplicationPacket* app);

	// Per-opcode translators — each builds an EQNetwork packet and calls
	// TrilogyZoneServer::SendToSession.
	void HandleNewSpawn(const EQApplicationPacket* app);
	void HandleDeleteSpawn(const EQApplicationPacket* app);
	// Refusal arm of the 0xa320 request/reply pair.  The client blocks for 180 s
	// inside eqgame.exe 0x4dbf94 waiting for a reply to every zone-change request
	// it sends, so a denied OP_ZoneChange has to be answered, not dropped.
	void SendZoneChangeDenied(const ::ZoneChange_Struct* emu);
	void HandleClientUpdate(const EQApplicationPacket* app);
	// Server-authoritative self-position push via 0xa120 (OP_MobUpdate).
	// Called from HandleClientUpdate's self-branch when IsAIControlled() —
	// restores fear/charm movement that would otherwise be dropped as a
	// rubber-band self-echo.  The gate is IsAIControlled() rather than
	// IsFeared() because what matters is who computes the position, and
	// Client::AI_Start is what transfers that; see the call site for the
	// full list of states it covers and the two it deliberately does not.
	// Uses A120 (not F320) because F320 to self is a hard XY position correction
	// that teleports past client-side collision (walls). A120 tells the client
	// "here's this mob + its animation" and the v29c client renders the run
	// cycle with local collision applied (A120 decode: 0x491075 → 0x4a3717;
	// the local-collision part not yet confirmed in the client).
	void SendForcedSelfPositionUpdate(
		const struct PlayerPositionUpdateServer_Struct* p);
	// Small helper: wrap a single SpawnPositionUpdate_Struct in the A120
	// payload frame ([int32 num_updates=1][SpawnPositionUpdate_Struct]).
	std::array<uint8_t, 4 + sizeof(Trilogy::structs::SpawnPositionUpdate_Struct)>
	BuildSingleA120Payload(
		const Trilogy::structs::SpawnPositionUpdate_Struct& upd);
	void HandleIllusion(const EQApplicationPacket* app);
	void HandleOutgoingChannelMessage(const EQApplicationPacket* app);
	void HandleOutgoingSpecialMesg(const EQApplicationPacket* app);
	void HandleOutgoingFormattedMessage(const EQApplicationPacket* app);
	void HandleOutgoingSimpleMessage(const EQApplicationPacket* app);
	// GM petition window.  0x0f20 is one queue row (116 B); 0x8e21 is the
	// petition detail sent when a GM checks one out.  Both modern structs are
	// wider than their v29c counterparts, so both are re-packed rather than
	// forwarded — see the implementations and Trilogy::structs::Petition_Struct.
	void HandleOutgoingPetitionUpdate(const EQApplicationPacket* app);
	void HandleOutgoingPetitionCheckout(const EQApplicationPacket* app);
	// /who all.  v29c has no /who-all window; the 1999 server answered in
	// plain chat lines and so does this, rendering EQEmu's packed
	// OP_WhoAllResponse back down to text.  See the implementation for the
	// wire layout and the visibility rules it preserves.
	void HandleOutgoingWhoAllResponse(const EQApplicationPacket* app);
	// One line of server text as OP_SpecialMesg (0x8021), rate-limited through
	// the shared chat token bucket.
	void SendSystemLine(uint32_t msg_type, const std::string& text);
	// Social-command responses.  Assist and yell relay a translated entity id;
	// /random has no v29c wire format (no result text in eqgame.exe) and is
	// rendered as chat, a server-side choice.
	void HandleOutgoingAssist(const EQApplicationPacket* app);
	void HandleOutgoingYellForHelp(const EQApplicationPacket* app);
	void HandleOutgoingRandomReply(const EQApplicationPacket* app);
	void HandleOutgoingConsentResponse(const EQApplicationPacket* app);
	// Duels — OP_RequestDuel (0xcf20) and OP_DuelDecline (0xd020); OP_DuelAccept
	// is accepted here and dropped, because v29c discards inbound 0x5d21.
	void HandleOutgoingDuel(const EQApplicationPacket* app);
	// Guild responses.  The invite popup has a real v29c opcode; the MOTD is
	// rendered as guild-channel chat (server-side choice; 0x0422 exists on the
	// client but only prints the text @36, see HandleOutgoingGuildMOTD).
	// The guilds list is re-sent as the same 0x9221 table world builds at
	// char-select, which is how a guild created mid-session reaches clients
	// already in a zone.
	void HandleOutgoingGuildInvite(const EQApplicationPacket* app);
	void HandleOutgoingGuildMOTD(const EQApplicationPacket* app);
	void HandleOutgoingGuildsList();
	void HandleOutgoingWearChange(const EQApplicationPacket* app);
	void HandleOutgoingSpawnAppearance(const EQApplicationPacket* app);
	// Spell / combat translators (server → Trilogy client)
	void HandleAnimation(const EQApplicationPacket* app);
	// OP_Emote -> 0x1520.  Strips EQEmu's 4-byte type header; the name is
	// already prepended by Client::Handle_OP_Emote.
	void HandleEmote(const EQApplicationPacket* app);
	// OP_LFGAppearance -> 0xf021.  Resolves the broadcast's entity id to the
	// name this client knows and restates the flag against it.
	void HandleLFGAppearance(const EQApplicationPacket* app);
	void HandleBeginCast(const EQApplicationPacket* app);
	void HandleAction(const EQApplicationPacket* app);
	void HandleDamage(const EQApplicationPacket* app);
	void HandleManaChange(const EQApplicationPacket* app);
	void HandleHPUpdate(const EQApplicationPacket* app);
	void HandleMobHealth(const EQApplicationPacket* app);
	void HandleMemorizeSpellOut(const EQApplicationPacket* app);
	void HandleBuff(const EQApplicationPacket* app);
	void HandleDeath(const EQApplicationPacket* app);
	void HandleBecomeCorpse(const EQApplicationPacket* app);
	// Consider / exp / leveling
	void HandleOutgoingConsider(const EQApplicationPacket* app);
	void HandleExpUpdate(const EQApplicationPacket* app);
	void HandleLevelUpdate(const EQApplicationPacket* app);
	// Loot / item delivery
	void HandleMoneyOnCorpse(const EQApplicationPacket* app);
	void HandleOutgoingLootItem(const EQApplicationPacket* app);
	void HandleItemPacket(const EQApplicationPacket* app);
	// Ground items
	void HandleGroundSpawn(const EQApplicationPacket* app);
	// Doors
	void HandleMoveDoor(const EQApplicationPacket* app);
	// Mid-session door respawn: modern 80-byte Door_Struct array (from
	// EntityList::RespawnAllDoors or #object stage) → one 46-byte 0x9520 each.
	void HandleOutgoingSpawnDoor(const EQApplicationPacket* app);
	// Mid-session despawn-all: OP_RemoveAllDoors → v29c OP_DespawnDoor (0x9b20).
	void HandleRemoveAllDoors();
	// Merchant window (server → Trilogy client): open/close + price multiplier.
	void HandleOutgoingShopRequest(const EQApplicationPacket* app);
	// Book / note text (server → Trilogy client): strips EQEmu's 10-byte
	// BookText_Struct header so just the raw text reaches the v29c GUI.
	void HandleOutgoingReadBook(const EQApplicationPacket* app);

	// Resurrection popup (server → Trilogy client): translates the 228-byte
	// modern Resurrect_Struct to v29c's 160-byte layout at opcode 0x2a21.
	// The client shows the popup and echoes the struct back at 0x9b21 with
	// action=1 (accept) or action=0 (decline).  Inbound side lives in
	// TrilogyZoneServer::HandleRezzAnswer.
	void HandleOutgoingRezzRequest(const EQApplicationPacket* app);

	// Translocate confirmation (server → Trilogy client): translates the 92-byte
	// modern Translocate_Struct to v29c's 88-byte layout at opcode 0x0622 with
	// confirmed=0, which is what makes the client raise the accept/decline box.
	// The client replies on the same opcode with confirmed=1 (accept) or
	// 0xFFFFFFFF (decline); inbound side lives in
	// TrilogyZoneServer::HandleTranslocateResponse.
	void HandleOutgoingTranslocate(const EQApplicationPacket* app);

	// ---- Group translators (server → Trilogy client) ----
	// EQEmu's GroupUpdate_Struct is 452B (4B action + 6×64B names) and the
	// invite/follow/cancel structs use 64B names; the v29c wire format uses
	// 32B names and a 228B GroupUpdate. Translate by truncating each name
	// safely (NUL-padded) and reordering fields where layouts differ.
	void HandleOutgoingGroupInvite(const EQApplicationPacket* app);
	void HandleOutgoingGroupFollow(const EQApplicationPacket* app);
	void HandleOutgoingGroupCancelInvite(const EQApplicationPacket* app);
	void HandleOutgoingGroupDisband(const EQApplicationPacket* app);
	void HandleOutgoingGroupUpdate(const EQApplicationPacket* app);

public:
	// ---- Group translators (client → server) ----
	// Inbound from the v29c wire: convert 32B-name Trilogy struct back to
	// the EQEmu internal 64B-name form, then dispatch to the existing
	// Client::Handle_OP_Group* implementations. Public so trilogy_zone's
	// inbound dispatch can call them directly.
	void HandleIncomingGroupInvite2(const uint8_t* data, uint32_t len);
	void HandleIncomingGroupFollow(const uint8_t* data, uint32_t len);
	void HandleIncomingGroupCancelInvite(const uint8_t* data, uint32_t len);
	void HandleIncomingGroupDisband(const uint8_t* data, uint32_t len);
	void HandleIncomingGroupDisbandAll(uint32_t len);

	// Flush the per-session A120 batch buffer; called once per Tick by
	// TrilogyZoneServer. No-op when nothing is pending. Bulk-packs up to
	// 25 SpawnPositionUpdate_Struct entries per A120 packet (matches
	// SendMobHeartbeat wire format), so moving-mob ARQ overhead is
	// O(in-view-moving-mobs / 25) per Tick instead of one ARQ per mob.
	void FlushPendingMobUpdates();

	// Per-Tick hook called from TrilogyZoneServer::Tick.  In the current
	// one-push-per-leg design this only resets the transition state
	// (m_last_forced_self_push_ms + m_last_forced_self_anim) when
	// IsAIControlled() flips false, so the next fear/charm re-logs its
	// first push.  No per-tick wire traffic — server-driven position
	// updates come entirely from MoveToCommand's start / speed-change /
	// 5s cadence through HandleClientUpdate's self-branch.  The server
	// sends one A120 per fear leg (server-side design) and the client
	// extrapolates heading × anim_type between packets (not yet confirmed
	// in the client); a tick heartbeat over-corrects
	// and causes visible jitter.
	void MaybeResetForcedSelfPushState();

	// ---- /channel (C->S 0x7020 toggle, 0x7120 status) ----
	// v29c's /channel <social|tell|gsay|shout|auction|ooc> keeps no state of its
	// own: it sends the channel number and expects the server to stop (or
	// resume) delivering that channel.  Separate from the Options-panel filters
	// (0xff21), which the client applies locally and resets on every send.
	void ToggleTrilogyChannel(uint8_t chan);
	void ReportTrilogyChannels();

private:
	bool IsTrilogyChannelOff(uint8_t chan);
	// Bit (1 << chan) set = that channel is off.  Loaded from the
	// "trilogy_channels_off" data bucket on first use so it survives zoning.
	uint32_t m_channels_off        = 0;
	bool     m_channels_off_loaded = false;

	// Item delivery goes before the loot echo (server-side ordering); we defer the
	// echo until after the item packet so the client processes them in that order.
	bool m_pending_loot_echo = false;
	Trilogy::structs::LootingItem_Struct m_pending_echo_out{};

	// Loot window open on the client: set by a successful loot response
	// (0x5020, response 1 or 3), cleared when 0x4421 closes it.  Read by
	// InputHoldActive.
	bool m_loot_window_open = false;
	// Corpse being looted, from the 0x4e20 echo (0 until it has gone out).  Lets
	// InputHoldActive drop a loot window that closed without our 0x4421 — a
	// corpse that despawned, or a loot the engine ended — instead of holding
	// mana updates forever.
	uint16_t m_loot_corpse_id = 0;
	// A regen-only mana update was held back while an input hold was active;
	// FlushDeferredMana sends the current value once it clears.
	bool m_deferred_mana = false;

	// The discipline the client was last told about; it starts each zone at 0.
	uint32_t m_sent_discipline = 0;

	uint8_t  m_env_death    = 0;  // see EnvDeathType
	uint64_t m_pvp_asked_ms = 0;  // when AskPVP opened the question, 0 = not open
	int      m_sent_sky     = -1; // last sky type sent by OP_NewZone

	// Weather: 0 clear, 1 rain, 2 snow.
	uint8_t m_weather_want  = 0;
	uint8_t m_weather_shown = 0;
	uint8_t m_weather_level = 0;
	Timer   m_weather_wait{0};

	// The spawn whose bolt was just sent, and when; see HandleAnimation.
	uint32_t m_bolt_gesture_spawn = 0;
	uint64_t m_bolt_gesture_ms    = 0;

	// What is on the client's cursor and what is waiting for it.
	TrilogyCursor::DeliveryQueue m_cursor_queue;
	void SendCursorDelivery(const TrilogyCursor::Delivery* d);
	bool SendCursorBagContents(uint32_t bag_item_id, int key);
	int  m_cursor_bag_key = 0;

	// Corpse loot slot renumbering state — see AssignLootWireSlot / ResetLootSession.
	TrilogyLoot::SlotMap m_loot_slots;

	// LootItem retransmit dedup — see IsDuplicateLootItem.  ARQ retransmits from the
	// v29c client would otherwise trip Corpse::LootCorpseItem's cooldown check and
	// call ResetLooter, breaking subsequent loots until the corpse is reopened.
	static constexpr uint32_t kLootDedupWindowMs = 750;
	uint32_t m_last_loot_lootee    = 0;
	int16_t  m_last_loot_wire_slot = -1;
	uint64_t m_last_loot_ts_ms     = 0;

	// Environmental-damage retransmit dedup — see IsDuplicateEnvDamage.
	static constexpr uint32_t kEnvDamageDedupWindowMs = 500;
	uint8_t  m_last_env_dmgtype = 0;
	int32_t  m_last_env_damage  = 0;
	uint64_t m_last_env_ts_ms   = 0;

	// Zone-in timestamp (steady-clock ms), for the environmental-damage grace
	// window.  Modern EQEmu gates env damage on !ClientFinishedLoading(), which is
	// useless here: InitTrilogyFields sets conn_state = ClientConnectFinished
	// immediately, so a Trilogy client "finishes loading" before it has received
	// its PlayerProfile.  See HandleEnvDamage.
	static constexpr uint32_t kEnvDamageZoneInGraceMs = 3000;
	uint64_t m_zonein_ms = 0;

	// ---- Zoning state machine ----
	// true from construction until the client sends its first ZN_OP_ClientUpdate
	// (position packet), which signals that the 3D world is fully rendered.
	// Also set true again when an OP_ZoneChange approval is sent (zone-out teardown).
	//
	// While true:
	//   • OP_NewSpawn (NPC only) and OP_GroundSpawn are queued in m_deferred_spawns
	//     rather than sent immediately, preventing spawn-data before zone data.
	//   • ZN_OP_MobUpdate heartbeats are skipped at the SendMobHeartbeat layer so
	//     stale/mid-teardown position blasts cannot confuse the client state machine.
	//   • Player/playerbot OP_NewSpawn (multi-packet paths) are silently dropped;
	//     they will be visible via the next ZoneSpawns bulk or heartbeat.
	bool m_is_zoning = true;

	// Death position saved by HandleBecomeCorpse before ZonePC overwrites
	// m_Position with bind coords.  Used by HandleZonePlayerToBind to send
	// a TeleportPC with the death position (invisible) instead of bind coords.
	float m_death_x = 0.0f;
	float m_death_y = 0.0f;
	float m_death_z = 0.0f;
	float m_death_heading = 0.0f;
	bool  m_has_death_pos = false;

	// ---- Deferred OP_CastOn for correct resist behaviour ----
	// EQEmu sends OP_Action (→ OP_CastOn for Trilogy) BEFORE the resist check.
	// OP_CastOn must go AFTER, with unknown2[1]=0x04 for landed spells and 0x00
	// for resisted ones (0x4b3c9d runs the effect applier 0x420505, which adds
	// the buff icon, only when byte @35 has bit 0x04).
	// We defer the send until we know the outcome.
	bool m_pending_caston_active = false;
	Trilogy::structs::CastOn_Struct m_pending_caston_data{};
	bool m_last_caston_was_self_resist = false;
	void FlushPendingCastOn(bool spell_landed);

	// ---- Unrenderable-spell reporting ----
	// Every ClientLacksSpell gate suppresses a packet the v29c client could
	// not have rendered anyway (its spdat.eff holds ids 3..2010, minus 225
	// empty records in between).  That is
	// the correct thing to send, but it fails SILENTLY -- the symptom is a
	// spell that lands with no name, no message, no icon and no visual, which
	// is indistinguishable from a bug in our translation layer.  It cost a
	// round of debugging on spell 2130 "Horrific Force" before anyone thought
	// to check whether the client had the spell at all.
	//
	// A static DB audit can't answer this on its own: scoping npc_types by the
	// `zoneidnumber * 1000 + nnn` id convention to Velious-or-earlier zones
	// turns up ~307 distinct unknown spells across ~80 shared spell lists, but
	// it cannot tell which are actually reachable in play.  This reports what
	// genuinely gets hit, with no false positives.
	//
	// Deduped per spell id per session so a mob re-casting on every tick logs
	// once.  Grep `[TrilogyUnknownSpell]`.
	std::set<uint16_t> m_reported_unknown_spells;
	void NoteUnrenderableSpell(uint32 spell_id, const char* where);

	// ---- Merchant / vendor window state (see public accessors above) ----
	float                            m_merchant_rate   = 1.0f; // EQEmu `rate` = pricemultiplier
	uint16_t                         m_merchant_npc_id = 0;    // entity id of open merchant
	std::map<int, MerchantWindowEntry> m_merchant_window;

	// Holds deferred NPC spawns, doors, and ground/world objects during zone-in.
	// A busy city zone can have many doors + tradeskill objects + transient NPC
	// spawns, so this is generous to avoid silently dropping static world content.
	static constexpr size_t kMaxDeferredSpawns = 512;
	std::vector<std::pair<uint16_t, std::vector<uint8_t>>> m_deferred_spawns;

	// Holds deferred Client / Bot / Playerbot spawn IDs that arrived during
	// zone-in.  These need multi-packet permanent-spawn sequences (ZoneSpawns
	// bulk + illusion + WearChange) rather than a single buffered wire packet,
	// so they're held by entity ID and dispatched via SendPlayerSpawnPermanent
	// or SendPlayerbotSpawnPermanent from OnClientReady() once m_is_zoning
	// clears.  Without this, Bots loaded by Bot::LoadAndSpawnAllZonedBots during
	// the owner's zone-in restoration block evaporate at HandleNewSpawn (the
	// guarded m_is_zoning early-return) and the owner arrives in the dest zone
	// to an empty party.
	std::vector<uint16_t> m_deferred_player_spawns;

	// Per-spawn last-sent SpawnAppearance (type, parameter) cache.  v29c receives
	// OP_SpawnAppearance for every appearance change of every visible mob; in a
	// busy combat scene with bots + nearby NPCs the broadcast rate can hit ~6/s
	// and dominate the outbound stream.  Most of that traffic is redundant —
	// the same (type, parameter) re-broadcast for the same spawn — and the v29c
	// client appears to freeze under sustained pressure.  We suppress the dup
	// at the translation boundary so the wire stays clean.  Cleared per spawn
	// on OP_DeleteSpawn; whole map cleared at a soft cap to bound memory.
	static constexpr size_t kMaxAppearanceCache = 1024;
	std::map<uint16_t, std::pair<int16_t, int32_t>> m_last_appearance;

	// True while this client is under a server-imposed control lock — i.e. the
	// last self-targeted Animation appearance we forwarded was Freeze (102),
	// sent by Client::AI_Start (charm/fear), Mob::Mesmerize, #set frozen and
	// the Lua/Perl Freeze() bindings.  v29c refuses every player command while
	// its local appearance byte is 102 and needs the 0xb020 release packet to
	// be told the lock is over; see HandleOutgoingSpawnAppearance.
	bool m_control_lost = false;

	std::string m_snooper; // the GM who listens to this player's chat

	uint32 m_soulmark_account = 0; // whose soulmarks this GM has open

	void AskGuildWar(bool war, const std::string& name, int days);
	void AnswerGuildWar(bool war, int32_t result);
	void SendGuildWar(uint16_t opcode, const char* sender, int32_t guild, int32_t days, int32_t result);

	// Last guild MOTD text delivered to this client.  Client::SendGuildMOTD is
	// called on zone-in and on every guild refresh world pushes, most of which
	// have nothing to do with the MOTD; without this the same line repeats in
	// the chat window on unrelated guild events.
	std::string m_last_guild_motd;

	// Per-mob position-broadcast throttle for the event-driven A120 path
	// (HandleClientUpdate).  Without this, EQEmu's
	// MovementManager can fire OP_ClientUpdate 100-500 times/sec across all
	// in-zone mobs during heavy traffic, flooding v29c's ARQ window.  Caps
	// each mob's per-session position broadcast rate at ~4 Hz (250 ms gap).
	std::unordered_map<uint16_t, uint64_t> m_mob_update_last;

	// Per-mob cache of the most recent MovementManager-driven anim byte (the
	// value HandleClientUpdate encoded from MobMovementManager::FillCommand-
	// Struct's `current_speed` — the authoritative walk-vs-run signal).
	// SendMobHeartbeat reads this so its own 4 Hz refresh doesn't override
	// the MovementManager's choice with the cruder "engaged ? run : walk"
	// heuristic.
	//
	// Concrete bug it fixes: Playerbots following the owner use Mob::RunTo
	// (MovementRunning → animation=runspeed), HandleClientUpdate encodes a
	// run byte (~8), but the next heartbeat 200 ms later sees IsEngaged()==
	// false on the bot and overwrites with a walk byte (~2-3). The client
	// kept whichever arrived last → walk animation while sprinting.
	//
	// Stored value is the wire byte already (sign-magnitude, [-127,127]).
	// Age-bounded; SendMobHeartbeat ignores entries older than ~1.5 s and
	// falls back to the engaged-based heuristic so a long-stationary mob
	// after a brief sprint doesn't keep its old run byte forever.
	struct MovementAnim {
		int8_t   anim;
		uint64_t set_ms;
		// Last relayed velocity for this spawn, raw wire units.  Held here
		// so HandleClientUpdate can treat a velocity change as a state
		// transition and bypass the send throttle, exactly as it does for
		// anim: the v29c client extrapolates from the last delta it was
		// given until it is given another, so a throttled "back to zero"
		// leaves an observed player drifting.
		int32_t  dx;
		int32_t  dy;
		int32_t  dz;
		// Last relayed heading byte, so a new path leg (new heading) also
		// bypasses the throttle; see HandleClientUpdate.
		int8_t   heading;
	};
	std::unordered_map<uint16_t, MovementAnim> m_movement_anim_cache;

public:
	// Returns the most recent MovementManager-driven anim byte for `spawn_id`
	// if it was set within `max_age_ms` of `now_ms`.  Otherwise returns 0
	// (sentinel "no recent update — fall back to heuristic").
	int8_t GetRecentMovementAnim(uint16_t spawn_id, uint64_t now_ms,
	                             uint64_t max_age_ms = 1500) const {
		auto it = m_movement_anim_cache.find(spawn_id);
		if (it == m_movement_anim_cache.end()) return 0;
		if (now_ms - it->second.set_ms > max_age_ms) return 0;
		return it->second.anim;
	}

	// Drop a single cached entry (call from HandleDeleteSpawn so we don't
	// accumulate entries for despawned mobs).
	void ClearMovementAnim(uint16_t spawn_id) {
		m_movement_anim_cache.erase(spawn_id);
	}

	// ── Self-reported movement state (from this client's own 0xF320) ─────
	// The v29c client reports its OWN signed anim_type in every position
	// update.  The sign is the only signal that distinguishes a player
	// backpedalling from one running forward: heading does not change when
	// a player walks backward, and every server-side speed accessor
	// (GetRunspeed/GetWalkspeed) is unsigned.  It cannot be re-derived.
	//
	// We store exactly this and relay it to observers untouched (server-side
	// design): capture on the way in, relay on the way out.  The observer's
	// A120 decode (0x4a3717) reads that byte as SIGNED for any spawn that is
	// not an NPC (spawn+0x98 != 1), so the backpedal sign survives.
	//
	// Stored raw — it is ALREADY a v29c wire byte and must NOT be passed
	// through EncodeTrilogyAnim, whose /40 and x10/x12 factors are tuned
	// for converting EQEmu NPC speed integers into that same wire space.
	void SetSelfReportedAnim(int8_t anim_type, uint64_t now_ms) {
		m_self_anim_type   = anim_type;
		m_self_anim_set_ms = now_ms;
		// Mob::animation is what Handle_OP_ClientUpdate stores from
		// ppu->animation, and two server-side readers treat it as "non-zero
		// means this player is moving": the NPC stun-from-behind roll
		// (attack.cpp ~L1518, `> 0`) and a blinded mob's chase odds
		// (fearpath.cpp ~L267).  It was never written for a Trilogy client, so
		// both always saw a standing player.  Magnitude only: anim_type is a
		// signed velocity and walking backwards is still moving.
		animation = (anim_type < 0) ? -static_cast<int>(anim_type) : static_cast<int>(anim_type);
	}

	// True when this client sent a position update within max_age_ms, with
	// the reported byte in out_anim.  A fresh report of 0 is meaningful
	// (stopped, or strafing -- a strafing client reports anim 0; not yet
	// confirmed in the client), so "have a report" is returned
	// separately from its value rather than overloading 0 as a sentinel.
	bool GetSelfReportedAnim(uint64_t now_ms, int8_t& out_anim,
	                         uint64_t max_age_ms = 1500) const {
		if (m_self_anim_set_ms == 0) return false;
		if (now_ms - m_self_anim_set_ms > max_age_ms) return false;
		out_anim = m_self_anim_type;
		return true;
	}

	// ── Turning-in-place tracking ────────────────────────────────────────
	// A player pivoting on the spot changes heading with no position delta, so
	// IsMoving() is false and nothing else marks the state: `turning` is set by
	// RotateToCommand for server-driven mobs, and a human turning their own
	// character never goes through MovementManager at all.  Stamped from
	// TrilogyPositionUpdate whenever the reported heading actually changes.
	//
	// Only exists so SendMobHeartbeat can tell a pivoting player apart from an
	// idle one and raise its refresh rate for the duration; without it a
	// rotation is sampled at the 2 s idle baseline and observers see the
	// character snap between a handful of facings.
	// ── Linkdead ─────────────────────────────────────────────────────────
	// Set when the client stops talking without camping out.  The Client
	// object deliberately stays alive and in entity_list for a grace period
	// (server-side choice: a linkdead player is still "in zone") so the body
	// can be aggroed and killed rather than
	// vanishing mid-fight.  Read by the spawn builders to stamp Spawn_Struct
	// .LD, so someone zoning in during the window sees the flag too.
	void SetLinkdead(bool v) { m_linkdead = v; }
	bool IsLinkdead() const  { return m_linkdead; }

	// TrilogyZoneServer::RebindSession moved this client's session to a new key.
	void OnSessionRebound(uint64_t session_key, const std::string& addr, uint16 port)
	{
		m_session_key = session_key;
		static_cast<TrilogyStream*>(Connection())->SetRemote(addr, port);
	}

	void NoteHeadingChanged(uint64_t now_ms) { m_last_heading_change_ms = now_ms; }

	bool IsRotating(uint64_t now_ms, uint64_t window_ms = 500) const {
		return m_last_heading_change_ms != 0 &&
		       now_ms - m_last_heading_change_ms <= window_ms;
	}

	// ── Self-reported turn rate ──────────────────────────────────────────
	// v29c fills delta_heading on its own position updates and we relay it
	// verbatim to observers for PCs (server-side design; the observer's
	// 0x4a3717 stores it as the spawn's turn rate).  Measured on the wire at ~3.2 updates/sec
	// during a sustained pivot, holding a steady -12 and returning to 0 when
	// the turn stops.  It is the only field that lets an observing v29c sweep
	// between two headings rather than snap, which is what 3.2 Hz of absolute
	// heading looks like without it.
	//
	// Deliberately short staleness window.  v29c reads a non-zero
	// delta_heading as a SUSTAINED rate, so a value left standing after the
	// client goes quiet spins the observed character indefinitely -- the
	// failure mode recorded against synthesised values in trilogy_zone.cpp.
	// 600 ms is about two report intervals: long enough to ride out a dropped
	// update, short enough that a silent client stops rather than spins.
	void SetSelfReportedDeltaHeading(int8_t dh, uint64_t now_ms) {
		m_self_delta_heading        = dh;
		m_self_delta_heading_set_ms = now_ms;
	}

	int8_t GetSelfReportedDeltaHeading(uint64_t now_ms, uint64_t max_age_ms = 600) const {
		if (m_self_delta_heading_set_ms == 0) return 0;
		if (now_ms - m_self_delta_heading_set_ms > max_age_ms) return 0;
		return m_self_delta_heading;
	}

	// The per-tick velocity the v29c client reports for itself, kept in RAW
	// WIRE UNITS (EQ-units-per-tick x 16) so the relay to other Trilogy
	// clients is a straight pass-through with no rescaling.
	//
	// This is the only source of velocity we have for a Trilogy PC: the
	// Trilogy position path calls SetPosition() and never populates
	// Mob::m_Delta, so the outbound relay's p->delta_* are permanently zero
	// and observed players arrive with no extrapolation hint at all.  The
	// visible cost is jumps: v29c reports a jump as ONE raised-Z sample
	// carrying an upward delta_z, so with the delta dropped the observer
	// gets a single teleport up and back instead of an arc.
	//
	// Age-bounded as a backstop only, NOT as the primary way a velocity is
	// cleared.  Every position report carries this field, and a stationary
	// client still reports about once a second, so the ordinary "stopped"
	// case arrives as a fresh report of zero — which lands the new velocity
	// and the new position in the SAME broadcast.
	//
	// That distinction matters more here than it does for delta heading. If
	// the timer expired first, the heartbeat would broadcast "velocity zero"
	// carrying whatever position the server still believed — and mid-jump
	// the server's Z is the stale apex, because the landing has not been
	// reported yet.  Re-asserting the apex would yank a falling model back
	// up.  1500 ms sits well clear of the ~1 s idle report interval so the
	// real report always wins; it only fires for a client that has actually
	// gone silent, where the staleness refresh corrects the position anyway.

	void SetSelfReportedDelta(int32_t dx, int32_t dy, int32_t dz, uint64_t now_ms) {
		m_self_delta_x      = dx;
		m_self_delta_y      = dy;
		m_self_delta_z      = dz;
		m_self_delta_set_ms = now_ms;
	}

	// Run or walk.  The client tells us only when the player switches
	// (0x425d5a), and a zone starts every player as walking.  So one who zoned
	// while running, or whose eqclient.ini has RunMode=TRUE, counted as walking
	// until they next switched.  Until then, going faster than a walk is proof.
	void InferRunMode(int8_t anim, int32_t dx, int32_t dy);
	void NoteRunModeAnnounced() { m_run_mode_announced = true; }

	// Our bots and pets on a ferry with us (trilogy_deck.cpp)
	void NoteBoardBoat(const std::string& wire_name);
	void NoteLeaveBoat();
	void NoteDeckPosition(int8_t anim); // after every position our client reports
	void ProcessDeck();                 // every Tick
	uint16 GetDeckBoatID() const { return m_deck_boat_id; }
	// Where our client has this place on our boat right now: under way its boat
	// is up to a second away from the server's, but we stand on it.
	BoatDeck::Point DeckPlaceNow(const BoatDeck::Ride& ride) const;

	bool GetSelfReportedDelta(uint64_t now_ms, int32_t& dx, int32_t& dy, int32_t& dz,
	                          uint64_t max_age_ms = 1500) const {
		dx = dy = dz = 0;
		if (m_self_delta_set_ms == 0) return false;
		if (now_ms - m_self_delta_set_ms > max_age_ms) return false;
		dx = m_self_delta_x;
		dy = m_self_delta_y;
		dz = m_self_delta_z;
		return true;
	}

private:
	bool     m_linkdead        = false;
	bool     m_run_mode_announced = false;

	// What our client told us since we came into this zone.  It says so when it
	// steps on or off a boat, but not again after a crossing.
	enum class DeckSays : uint8 { Nothing, Aboard, Ashore };
	DeckSays    m_deck_says       = DeckSays::Nothing;
	std::string m_deck_boat_name;                 // the boat it named
	uint16      m_deck_boat_id    = 0;            // the ferry we are on, 0 = none
	uint32      m_deck_since_ms   = 0;            // ...since
	uint32      m_deck_rest_ms    = 0;            // ...it lies still since, 0 = under way
	bool        m_deck_settled    = false;        // ...and this stop's places are given out
	uint32      m_deck_still_ms   = 0;            // we stand still since
	uint32      m_deck_level_ms   = 0;            // our height has not changed since
	uint32      m_deck_ground_ms  = 0;            // ground of the zone under our feet since, 0 = none
	glm::vec3   m_deck_last       = glm::vec3(0.0f); // our last reported position
	uint32      m_deck_tick_ms    = 0;
	uint32      m_deck_check_ms   = 0;
	BoatDeck::Spot              m_deck_at;        // our own place, taken while the boat lay still...
	bool                        m_deck_at_ok = false; // ...and we have not walked since
	std::vector<BoatDeck::Spot> m_deck_spots;     // where we have stood on it

	bool DeckBoatAtRest(uint32 now) const { return m_deck_rest_ms && now - m_deck_rest_ms >= 1500; }
	Mob* FindDeckBoat(Mob* current, uint32 now);
	std::vector<Mob*> DeckParty();
	bool MayRideDeck(Mob* m);
	void LeaveDeckAll(Mob* boat);
	int8_t   m_self_anim_type   = 0;
	uint64_t m_self_anim_set_ms = 0;
	uint64_t m_last_heading_change_ms = 0;
	int8_t   m_self_delta_heading        = 0;
	uint64_t m_self_delta_heading_set_ms = 0;
	int32_t  m_self_delta_x      = 0;
	int32_t  m_self_delta_y      = 0;
	int32_t  m_self_delta_z      = 0;
	uint64_t m_self_delta_set_ms = 0;


	// Authoritative model of the v29c client's current equipment-material
	// state, per (spawn_id, slot) — a record of truth for what the client
	// rendered, kept here because EQEmu's Mob doesn't know what specifically
	// a v29c client has been told vs. a Titanium/RoF client.  Drives a pure
	// "fire WearChange only on actual material change" relay in
	// HandleOutgoingWearChange: a one-packet-per-mutation pattern (server-side
	// design) instead of EQEmu's bulk re-broadcast philosophy.
	//
	// Initialized at every spawn-build site (SendZoneSpawns, HandleNewSpawn,
	// HandleSendZoneEntrySpawn, corpse spawn paths) to mirror the
	// `sp.equipment[slot]` value the client just received in the spawn
	// struct.  Updated on every WearChange we actually transmit.  Cleared
	// per spawn_id in HandleDeleteSpawn.
	//
	// A replay is suppressed only when material AND tint are the ones the
	// client already has, so a dye or a same-model item in another color still
	// goes out.  Bounded by kMaxAppearanceCache; soft-clears if it grows past
	// that.  Key encoding: (spawn_id << 8) | slot.
	struct KnownMaterial {
		uint8_t  material = 0;
		uint32_t color    = 0; // normalized tint; 0 for the weapon slots
	};
	std::unordered_map<uint32_t, KnownMaterial> m_client_known_material;

	// Spawns the client draws with one creature texture (actor +0xd4 is not
	// 0xFF).  It drops armor WearChanges for them without storing anything
	// (0x496743, 0x2092), so none is sent or recorded until they show their
	// worn armor again.
	std::unordered_set<uint16_t> m_client_creature_look;

public:
	// Called from trilogy_zone.cpp spawn-build sites immediately after
	// writing sp.equipment[slot] = material, to keep the proxy's model of
	// the client's rendered state synchronized with what we just put on the
	// wire.  Public so SendZoneSpawns / HandleSendZoneEntrySpawn / corpse
	// builders can reach it without needing friend declarations.
	void RecordKnownMaterial(uint16_t spawn_id, uint8_t slot, uint8_t material, uint32_t color = 0) {
		if (m_client_known_material.size() >= kMaxAppearanceCache) {
			m_client_known_material.clear();
		}
		const uint32_t key = (static_cast<uint32_t>(spawn_id) << 8) | static_cast<uint32_t>(slot);
		m_client_known_material[key] = KnownMaterial{material, color};
	}

	// Convenience for spawn-build sites: seed all 9 equipment slots in one
	// call.  Pass the spawn struct right after building it (and before any
	// in-place encryption) so the proxy's model mirrors the wire delivery.
	void SeedKnownMaterials(uint16_t spawn_id, const Trilogy::structs::Spawn_Struct& sp) {
		for (uint8_t slot = 0; slot < 9; ++slot) {
			RecordKnownMaterial(spawn_id, slot, static_cast<uint8_t>(sp.equipment[slot]),
			                    slot < 7 ? static_cast<uint32_t>(sp.equipcolors[slot]) : 0);
		}
		if (static_cast<uint8_t>(sp.npc_armor_graphic) == 0xFF) {
			m_client_creature_look.erase(spawn_id);
		} else {
			m_client_creature_look.insert(spawn_id);
		}
	}

	// An illusion packet puts the client's size for that spawn back to the
	// default of its race.  Call this after every 0x9120: it sends the real
	// size again when the default is not it.
	void SyncSizeAfterIllusion(Mob* mob);
	void SyncSizeAfterIllusion(uint32_t spawn_id, uint16_t race, float size);

private:

	// Pending A120 batch buffer for moving mobs. HandleClientUpdate pushes
	// one entry per accepted MovementManager update (post-throttle, post-cull),
	// deduped by spawn_id so bursts from the anim_changed throttle bypass
	// (e.g. 70-bot raid follow with frequent walk↔run flips) collapse to one
	// entry per mob with the freshest state.  FlushPendingMobUpdates drains
	// the buffer into bulk A120 packets (up to 25 entries each) once per Tick.
	// Cuts moving-mob A120 ARQ count by ~20× in dense zones — same shape as
	// SendMobHeartbeat for stationary mobs but driven by movement events
	// instead of staleness.
	std::vector<Trilogy::structs::SpawnPositionUpdate_Struct> m_pending_mob_updates;

	// Log-transition state for the server-authoritative self-position push.
	// NOT a wire throttle despite the _ms name: PR#23 landed on an
	// event-driven cadence (one A120 per movement leg, client extrapolates
	// between them) and deleted the 100ms tick heartbeat that used to read
	// this, because over-correcting the client's extrapolation caused
	// visible jitter.  What is left reads the timestamp only as a
	// "have we pushed since authority was taken" flag, so that
	// SendForcedSelfPositionUpdate's anti-spam gate logs the first push of
	// each fear/charm plus every animation change, and nothing in between.
	// Cleared by MaybeResetForcedSelfPushState when IsAIControlled() flips
	// false — that gate must stay in step with HandleClientUpdate's.
	uint64_t m_last_forced_self_push_ms = 0;
	int8_t   m_last_forced_self_anim    = 0;

	// Per-door last-sent action cache with TTL.  Doors::HandleClick in EQEmu
	// has a bug where city-edge doors (HasDestinationZone() == true) never get
	// SetOpenState(true) called — so IsDoorOpen() stays false, every subsequent
	// click broadcasts another OPEN_DOOR, and Doors::Process never fires
	// CLOSE_DOOR for them.  Bots following the player through a zone-edge
	// door re-click it on every pass, producing 15+ OPEN broadcasts on the
	// same door in a single session (observed in qeynos2 logs).  Suppressing
	// a repeat (doorid, action) at the Trilogy boundary keeps the wire and
	// ARQ window clean.
	//
	// TTL: a *permanent* dedup would break normal door reuse because most door
	// types' auto-close (Doors::Process) only flips server state via
	// SetOpenState(false) without sending an OP_MoveDoor CLOSE to clients —
	// only m_open_type==40 / GetTriggerType()==1 doors broadcast the close.
	// So after the server auto-closes, the cache still says OPEN, the next
	// click also wants to send OPEN, and the dedup would kill it (player
	// sees "stuck" door needing multiple clicks until a CLOSE happens to
	// land and flip the cache).  A short time window dedups burst spam from
	// bot pass-throughs (sub-second clusters) while letting any legitimate
	// re-click after auto-close through.
	static constexpr uint32_t kDoorDedupWindowMs = 1500;
	std::map<uint8_t, std::pair<uint8_t, std::chrono::steady_clock::time_point>>
		m_last_door_action;

	// Combat-event token bucket — protects v29c from cumulative damage during
	// sustained combat-amplification load (bot-vs-NPC fights the player is just
	// observing).  Bucket applies to OP_SpecialMesg (0x8021 combat chat),
	// OP_Attack (0x9F20 swing anims), and OP_Action (0x5820 action / damage) —
	// the three highest-volume combat broadcasts.
	//
	// Rate: 60 tokens/sec sustained, 120 burst.  The asq_hi carry fix
	// (project_trilogy_resend_explosion) removed the count-based session wall,
	// and the 2h45m proof-run held steady at 17-18 pps of *reliable* traffic;
	// combat opcodes here are unreliable so they don't count against that
	// budget.  60/s ≈ 3.6 KB/s combat-opcode wire cost — well inside v29c's
	// tolerance and enough tokens to animate ~all 70 bots in a raid swinging
	// at once instead of a fraction per second.
	//
	// Under overload the queue stays bounded by two layers:
	//  1. Per-source dedup on animation opcodes at enqueue — a bot's newer
	//     swing replaces its older queued swing (see EnqueueCombatPacket).
	//     Damage packets (OP_Action with non-zero damage) are unique event
	//     data and are NOT deduped.
	//  2. Stale-drop at drain time — any packet older than
	//     kMaxCombatQueueAgeMs is discarded without sending, so wire traffic
	//     under overload carries the newest events instead of a stale
	//     backlog.  This is the primary fix for the "combat text keeps
	//     arriving after the target is dead" symptom on Trilogy raid clients.
	//
	// Also covers the earlier 8021-only `^spells` burst freeze case
	// (9 messages in <50ms): 120-capacity bucket absorbs it without queueing.
	//
	// 2026-12-21: 60/s was the whole raid's animation budget. A Kael fight
	// made ~100-110 combat packets a second: 58 went out, ~40 a second were
	// a bot's swing replaced by its next one before it was ever sent, and the
	// rest sat up to 1.5 s in the queue -- few swings, late, "slow motion".
	// The client sets no such limit: its pump (eqgame.exe 0x4c4ee7) hands
	// every queued packet to the dispatcher (0x496743) each frame, and a swing
	// (0x209f) restarts the spawn's animation at once (0x48ed3b -> 0x48ed8d).
	// Unreliable, so the reliable budget above is untouched.
	// 2026-12-22: no animation is dropped. A swing no longer replaces the one
	// queued before it (15 were lost that way in a Temple of Veeshan raid);
	// the budget is ~3x the busiest second measured (145/s) so the queue
	// drains, and the age and size guards are only a backstop -- any packet
	// they drop is counted as stale= / capped= on the [TrilogyDiag] BW line.
	static constexpr size_t   kMaxPendingCombat      = 2000;  // backstop: drop oldest
	static constexpr uint32_t kCombatBucketCapacity  = 800;
	static constexpr double   kCombatBucketRefill    = 450.0; // tokens / second
	static constexpr uint64_t kMaxCombatQueueAgeMs   = 3000;  // backstop: stale packets dropped at drain
	struct PendingCombatPacket {
		uint16_t              opcode;
		std::vector<uint8_t>  payload;
		uint64_t              enqueued_ms;  // wall time; used for stale-drop
		uint32_t              source_id;    // extracted from payload; 0 = unknown / not classified
		bool                  supersedes;   // true → eligible for per-source dedup replacement
		bool                  reliable;     // false → a bystander event, sent without ARQ
	};
	std::deque<PendingCombatPacket> m_pending_combat_q;

	// Swings waiting for the client to finish the one before (trilogy_swings.h).
	Trilogy::Swings m_swings{[this](uint32_t spawn_id, int anim) { SendSwing(spawn_id, anim); }};
	void SendSwing(uint32_t spawn_id, int anim);
	static uint32_t AnimLength(uint16_t spawn_id, int anim);

	int      m_fatigue              = 0;
	int      m_fatigue_at_last_tick = 0;
	uint32   m_applied_pounds       = 0;   // weight the current stats were made with
	uint32   m_carried_weight       = 0;   // tenths of a pound
	uint64_t m_carried_weight_ms    = 0;   // 0 = never read

	// Per-window combat send counters, printed with the BW diag line
	// (TakeCombatStats) so reliable/unreliable and the drops can be compared.
	uint32_t m_combat_sent_reliable   = 0;
	uint32_t m_combat_sent_unreliable = 0;
	uint32_t m_combat_superseded      = 0;
	uint32_t m_combat_stale           = 0;
	uint32_t m_combat_capped          = 0;
	uint32_t m_cast_sent_reliable     = 0;
	uint32_t m_cast_sent_unreliable   = 0;
	double                          m_combat_tokens          = static_cast<double>(kCombatBucketCapacity);
	uint64_t                        m_combat_tokens_last_ms  = 0;

	// Try to take a combat token; returns true if one was available and was
	// consumed.  Internally refills tokens based on elapsed wall time.
	bool TryAcquireCombatToken();

	// Enqueue a combat packet to be drained by DrainPendingText() when a
	// token becomes available.
	void EnqueueCombatPacket(uint16_t opcode, const uint8_t* data, uint32_t size);

	// False only for a bystander OP_Attack / OP_Action (IsBystanderEvent) while
	// Zone:TrilogyBystanderCombatUnreliable is on; chat text is always reliable.
	bool CombatPacketReliable(uint16_t opcode, const uint8_t* data, uint32_t size) const;

	// Public caller entry point for combat opcodes (0x8021, 0x9F20, 0x5820).
	// Fast path sends immediately when a token is free and the queue is
	// drained; slow path enqueues.  Existing 0x8021 callers in
	// HandleOutgoingSpecialMesg / FormattedMessage / SimpleMessage already
	// use this; 0x9F20 (HandleAttack) and 0x5820 (HandleAction / HandleDamage)
	// were routed through this in 2026-06-21 to subsume their direct
	// SendToSession calls under the same token bucket.
	void QueueTextPacket(uint16_t opcode, const uint8_t* data, uint32_t size);

	// Combat-event visibility filter for v29c.  EQEmu broadcasts attack/anim
	// at RuleI(Range, Anims)=135u and damage messages at 50u — fine for
	// Titanium+ but each event still counts toward v29c's cumulative-damage
	// budget (~1000-1500 packets per session before freeze).  A passive
	// observer "following" bot-vs-NPC combat at 100u behind sits inside
	// those ranges and accumulates 400+ combat events per minute they're
	// not actually in.  This check drops the event if NEITHER the source
	// NOR the target is within kCombatVisibilityRadiusSq of this client —
	// so anything you're in or standing next to stays full-fidelity, while
	// the broadcast amplification from following-along disappears.
	//
	// Either id may be 0 (no entity for that role); 0 always fails the
	// close check.  IDs are EQEmu-internal entity_ids (not Trilogy wire IDs).
	bool IsCombatEventCloseToObserver(uint16_t source_id, uint16_t target_id) const;

	// 2026-12-21: 300, was 100. Watching Wuoshi from 170 away, the player saw
	// Dragon Roar land on the 5 bots within 100 of them out of the whole raid,
	// and none of the melee around the dragon. 2026-12-22: 600, the radius
	// positions go out to (HandleClientUpdate's cull): every spawn the client
	// is shown moving, it is shown fighting.
	static constexpr float kCombatVisibilityRadiusSq = 600.0f * 600.0f;
};
