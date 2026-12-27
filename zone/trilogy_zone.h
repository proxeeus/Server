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

// EQNetwork zone handler for Trilogy (EQ v29c/v30) clients.
// Receives raw UDP datagrams from DaybreakConnectionManager::OnUnknownPacket
// and speaks the Verant EQNetwork protocol to handle zone entry and gameplay
// for Trilogy clients connecting to the zone's UDP port.

#pragma once

#include <cstdint>
#include <ctime>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "trilogy_cursor.h"

class TrilogyClient;
class Client;
class Corpse;
class Mob;
class NPC;

// =====================================================================
// TrilogyWireName — the name to send to v29c on the wire for any entity.
//
// For player-race entities (race ≤ 12, Iksar, VahShir, Froglok2, Drakkin)
// returns the RAW MakeNameUnique-suffixed name (e.g.
// "a_Dervish_Cutthroat000", "a_Dervish_Cutthroat001"…) so v29c's by-name
// illusion lookup can distinguish duplicate-named NPCs at the wire level.
// v29c performs client-side name cleaning (strips digits and underscores,
// like the server's CleanMobName), so the displayed name stays clean —
// the player sees "a Dervish Cutthroat" while internally the client tracks
// the entity by its unique suffixed string.
//
// For non-player races, returns GetCleanName() unchanged (creature NPCs
// don't need per-instance illusion face randomization — they share model
// defaults).
//
// Either way the result is at most 28 characters: v29c shows "NameTooLong"
// for any spawn name of 29+ (eqgame.exe 0x4a3bb2). Longer names keep their
// corpse suffix and MakeNameUnique digits and lose the end of the base name
// ("Derakor the Vindicator`s corpse" -> "Derakor the Vindica`s corpse").
//
// KILL SWITCH (one-line revert): replace the body in trilogy_zone.cpp
// with `return m ? m->GetCleanName() : "";` and every call site falls
// back to the legacy cleaned-name behavior.
// =====================================================================
const char* TrilogyWireName(Mob* m);

// The face byte of every spawn and illusion packet, so that they always agree
// and a mob keeps its face when the player zones (TrilogyAppearance::WireFace).
uint8_t TrilogyWireFace(Mob* m);

// The helm of an illusion packet for a spawn that shows its worn armor.  Never
// send -1 ("keep") there: once a zone has loaded, the client dresses every spawn
// a second time (0x4d5d0f), and that pass sets its own note of the helm
// (actor +0xa4) to 0 (0x407334 -> 0x40b6f6) while the helm stays visible.  The
// next illusion rebuilds the model from that note: a bare head, or not,
// depending on which came first.
uint8_t TrilogyWireHelm(Mob* m);

// The level at which a class may use a discipline in v29c, or 255 when the
// class has no such discipline there.  The list is the client's own
// (kTrilogyDisciplines, recovered from its /discipline parser); the level is
// the one a player is held to (TrilogyDisciplineRequiredLevel).  Used to keep
// bots on the disciplines a v29c player of their class has.
uint8_t TrilogyEraDisciplineLevel(uint8_t class_id, uint16_t spell_id);

class TrilogyZoneServer {
public:
	void SetSendFn(std::function<void(const std::string&, int, const void*, size_t)> fn);
	void OnRawPacket(const std::string& addr, int port, const char* data, size_t size);
	void Tick();
	bool HasConnectedSession() const;

	// ServerOP_TrilogyZoneAuth from world: this character may enter this zone
	// from this IP for the next kZoneAuthTtlMs.  HandleZoneEntry refuses any
	// ZoneEntry without a matching record.
	void AddZoneAuth(uint32_t char_id, uint32_t account_id,
	                 const char* char_name, const char* ip);

	void SendToSession(uint64_t session_key, uint16_t opcode,
	                   const uint8_t* data, uint32_t size,
	                   bool ack_req = true);

	// True while the session has an NPC or PC trade window open.
	bool IsSessionTrading(uint64_t session_key) const;

	// 0x9221 — the client's guild-name table, the same 30 KB payload world
	// sends at char-select.  Needed from the zone too: a guild created
	// mid-session has no name on any client already in a zone, and the client
	// asks for the table with 0x2821 when it meets an id it cannot resolve.
	// Public because TrilogyClient drives it from the OP_GuildsList translation.
	void SendGuildsList(uint64_t session_key);

	// End a session from the server side: OP_ForceLogOut (0xd920) followed by the
	// EQNetwork CLOSE.  v29c's handler closes its socket and destroys its main
	// window, so this drops the player to the desktop — it is the kick/ban
	// primitive, not a way back to character select (CompleteCamp is that).
	// Safe to call from inside the Client being kicked: the session is only
	// flagged here and reaped by Tick a grace period later.
	void ForceLogout(uint64_t session_key, const std::string& reason);

	// Send a server-initiated EQNetwork CLOSE to the session.  Called immediately
	// after the 0xa320 zone-change approval so EQNetwork cleanly nulls out this
	// zone's connection-table entry (entry.connection = NULL) before the player
	// can zone back, preventing the 0xff000082 freed-pointer crash.
	void SendCloseToSession(uint64_t session_key);

	// Send a single player as a zone-permanent spawn (0x6121) so the Trilogy
	// client never applies a staleness timeout to the entity.
	void SendPlayerSpawnPermanent(uint64_t session_key, Client* c);

	// Send a Playerbot NPC as a zone-permanent spawn (0x6121) so the Trilogy
	// client never stales it out.  Playerbots use NPC=0 (blue nameplate) and
	// the player-race armor/appearance path.
	void SendPlayerbotSpawnPermanent(uint64_t session_key, NPC* npc);

	// Send a corpse as a zone-permanent spawn (0x6121) with NPC=2 (NPC corpse)
	// or NPC=3 (player corpse).
	void SendCorpseSpawnPermanent(uint64_t session_key, Corpse* corpse);

	// Mark / unmark a spawn_id as known-by-client for the given session.  Used
	// by the spawn-emit and delete-emit sites to feed the ghost-spawn
	// reconciliation in SendMobHeartbeat.  No-op if the session has been
	// torn down.
	void NoteKnownSpawn(uint64_t session_key, uint16_t spawn_id);
	void ForgetKnownSpawn(uint64_t session_key, uint16_t spawn_id);

	// Same as NoteKnownSpawn but also seeds last_broadcast with the spawn's
	// initial position, so the drift-refresh pass in SendMobHeartbeat can
	// detect out-of-cull mobs whose server position has drifted far from
	// what the client is rendering (the "never entered cull since zone-in"
	// case — e.g. wandering mobs on the far side of a large open zone).
	void NoteKnownSpawnAt(uint64_t session_key, uint16_t spawn_id,
	                      int16_t x_pos, int16_t y_pos, int16_t z_pos,
	                      int8_t heading);

	// Advance the per-session money-display baseline by the given deltas so the
	// next Tick() reconciliation does NOT re-push these amounts as an
	// OP_TradeMoneyUpdate.  Used by outbound packet translators that have
	// already credited the client locally via a per-skill response packet
	// (e.g. OP_Begging echo) — without this advance, the Tick reconciliation
	// detects the PP increment AND we'd double-credit the v29c display.
	void AdvanceMoneyBaseline(uint64_t session_key,
	                          int32_t copper_delta, int32_t silver_delta,
	                          int32_t gold_delta,   int32_t platinum_delta);

	// ── Server-side cursor consumption for non-MoveItem paths ────────────────
	// Used by bot ^invgive: Bot::FinishTrade(BotTradeClientNoDropNoTrade) reads
	// the player's cursor via m_inv.GetItem(slotCursor), but HandleMoveItem's
	// pickup path only stamps s.cursor_from_db — the item itself is still at
	// the source DB slot and m_inv.cursor is empty. Without these helpers the
	// trade silently no-ops with no feedback.
	//
	// MaterializeCursorForBotTrade: make the held item the front cursor item, in
	//   the DB and in m_inv.  Returns the slot its row was in, for
	//   FinalizeCursorAfterBotTrade, or -1 if the cursor is empty.
	//
	// FinalizeCursorAfterBotTrade: if the bot took the item, empty the client's
	//   cursor and finish the worn-slot side-effects; if not, put the item back
	//   where it was lifted from.  Safe to call with src_db < 0 (no-op).
	int  MaterializeCursorForBotTrade(TrilogyClient* tc);
	void FinalizeCursorAfterBotTrade(TrilogyClient* tc, int src_db);

	// The server told the client to empty its cursor (0x2c21 {0, -1}).
	void OnServerClearedCursor(TrilogyClient* tc);
	// DB slot of the item on this client's cursor, or -1.
	int  HeldCursorDbSlot(TrilogyClient* tc);

	// Encode an EQEmu integer speed value (e.g. mob->GetWalkspeed() = 28,
	// mob->GetRunspeed() = 50, or the PlayerPositionUpdateServer_Struct::
	// animation field from MovementManager) into the Trilogy
	// SpawnPositionUpdate anim_type byte.  See implementation comment in
	// trilogy_zone.cpp for the formula (not yet confirmed in the client).  Shared with
	// TrilogyClient::HandleClientUpdate so both the heartbeat path and the
	// MovementManager-driven path produce matching bytes.
	static int8_t EncodeTrilogyAnim(class Mob* m, int eqemu_anim);

	// Pack a per-tick velocity vector into the v29c SpawnPositionUpdate
	// 10-bit signed delta bitfield (offset 11, layout dy/dz/dx).
	// Source values are EQEmu's MovementManager FloatToEQ13 encoding
	// (velocity * 64).  Clamps each axis to [-512, 511].  Exposed so
	// TrilogyClient::HandleClientUpdate can write the MovementManager-
	// authoritative deltas Titanium uses for client-side interpolation
	// — the missing field that made v29c NPC motion jaggy on the same
	// server where Titanium NPCs were smooth.  Wraps the file-static
	// WriteDeltaBitfield helper in trilogy_zone.cpp.
	static void EncodeTrilogyDelta(void* spawn_position_update,
	                               int32_t dx, int32_t dy, int32_t dz);

	// ── v29c dead reckoning (eqgame.exe 0x4a3717 + 0x4e12be) ─────────────
	// Every 0xa120 row SNAPS the spawn to whole-unit x/y (0x4a3717 converts
	// the int16 straight to float), after which the client moves it on its
	// own every frame along cos/sin(heading) at the speed it derives from
	// the anim byte (0x4e12be).  These helpers let the server encode rows
	// the way the client reads them and predict where the client is
	// drawing a spawn between rows.  See the implementation banner.
	static int16_t ToWireCoord(float v);          // nearest whole unit
	static int8_t  ToWireHeading(float heading);  // EQEmu 0..512 → byte, nearest
	// True when this mob goes out as spawn type 1 (a plain NPC).  The client
	// halves the friction of moving type-1 spawns only, so the byte→speed
	// factor differs from players, bots and Playerbots (type 0).
	static bool    IsNpcWireType(class Mob* m);
	// Server speed of an NPC on the move.
	static int     MovingSpeed(class Mob* m);
	// Units per second the client moves a spawn for a given anim byte.
	static float   ClientDeadReckonSpeed(int8_t anim_type, bool npc_wire_type);
	// Where the client is drawing a spawn `now_ms`, extrapolated from the
	// last row it was sent (x/y/heading/anim at sent_ms).
	static void    PredictClientPosition(int16_t x_pos, int16_t y_pos,
	                                     int8_t heading, int8_t anim_type,
	                                     bool npc_wire_type,
	                                     uint64_t sent_ms, uint64_t now_ms,
	                                     float& out_x, float& out_y);

	// Record a position row that went to this session from outside
	// SendMobHeartbeat (TrilogyClient's event-driven A120 flush), so the
	// heartbeat's dirty-flag and dead-reckoning gates compare against what
	// the client actually last received.
	void NoteMobUpdateSent(uint64_t session_key, const void* spawn_position_update);

	// Wire z for a row that puts this mob at whole-unit x/y (bots, walking NPCs: on the ground there).
	static int16_t GroundedWireZ(class Mob* m, int16_t x, int16_t y);

	// Gives a row (heading and anim byte set) the velocity the client walks that
	// spawn at.  Not boats: a hull at the tiller is moved by its pilot's client.
	static void    EncodeWalkDelta(void* spawn_position_update, class Mob* m);

private:
	enum ZoneState : uint8_t {
		CONNECTING1 = 1,  // waiting for OP_SetDataRate (0xe821)
		CONNECTING2,      // waiting for OP_ZoneEntry  (0x2a20) — sends PP + spawn
		CONNECTING3,      // waiting for 0x5d20        — sends inventory
		CONNECTING4,      // waiting for 0x0a20        — sends NewZone + spawns
		CONNECTING5,      // waiting for 0xd820        — finalises zone-in
		CONNECTED,        // fully in zone
	};

	struct Session {
		ZoneState   state     = CONNECTING1;
		uint16_t    gsq       = 0;
		uint16_t    arq       = 0;
		uint8_t     asq_hi    = 1;
		uint8_t     asq_lo    = 0;
		uint16_t    cli_arq   = 0;
		// Last client ARQ sequence actually dispatched to OnOpcode, and whether
		// one has been seen yet.  v29c resends a reliable packet when it has not
		// seen our ACK, and a resend carries the SAME arq — so without this the
		// retransmit runs the handler a second time.  Equality only, never a
		// range comparison, so the 16-bit wrap needs no special case.
		uint16_t    last_rx_arq      = 0;
		bool        have_last_rx_arq = false;
		// Outbound-pending throttle: client cumulatively acks our ARQs via the ARSP
		// header field (its ack writer 0x4f60a0 puts the highest in-order ARQ there,
		// hdr1 0x04, plus an optional ack-mask for later ones); we keep the highest seen value here so SendApp can
		// gate on (s.arq - s.acked_arq) and avoid the v29c gap-16 buffered-packet
		// orphan trap.  Initialized to s.arq at sack_init (nothing pending yet).
		uint16_t    acked_arq = 0;
		bool        ack_due   = false;
		bool        sack_init = false;
		bool        seq_sent  = false;
		std::time_t last_pkt  = 0;
		// For recognising the client after a network drop (trilogy_rebind.h):
		// the newest SEQ received, and when (steady ms) anything last was.
		uint16_t    last_rx_seq      = 0;
		bool        have_last_rx_seq = false;
		uint64_t    last_rx_ms       = 0;
		std::string source_addr;
		uint16_t    frag_seq  = 0;

		// Character / zone info (populated during CONNECTING2)
		char        char_name[31] = {};
		char        zone_short[16] = {};
		uint32_t    char_id       = 0;
		uint32_t    account_id    = 0;
		uint16_t    zone_id       = 0;

		// Player entity spawn_id: (char_id & 0x3FFF) | 0x4000, range 16384-32767.
		// Kept above NPC entity IDs (1-~500) to prevent entity confusion on zone-in.
		uint16_t    player_spawn_id = 0;

		// Source address / port (populated on first datagram)
		int         source_port       = 0;

		// Last-known position (updated from 0xF320 ClientUpdate packets)
		float       pos_x         = 0.0f;
		float       pos_y         = 0.0f;
		float       pos_z         = 0.0f;
		float       pos_heading   = 0.0f;
		std::time_t pos_save_time = 0;

		// One-and-done SpawnCorrect heading fix:
		//   cached_exit_heading  — player's heading at zone-trigger time, read from DB
		//                          in SendPlayerProfile (written there by DoZoneSuccess).
		//   pending_heading_sync — armed in SendPlayerProfile; cleared by SendApp the
		//                          instant it fires the first downstream 0x4d21 so that
		//                          only that single SpawnCorrect is patched.
		float       cached_exit_heading  = 0.0f;
		bool        pending_heading_sync = false;

		// Heartbeat rate limiting — A120 sent at most once per 100ms
		uint64_t    last_heartbeat_ms = 0;

		// Nearby-combat cache for adaptive heartbeat throttle.  GetAggroCount() only
		// fires when mobs hate THIS player; NPC-vs-NPC fights (faction wars, charmed
		// pets, summoned vs roaming) leave that at 0 even though the player visibly
		// sees combatants moving and needs 100ms updates to avoid ghost/warp.  Scan
		// is cached at ~2 Hz to keep the heartbeat path cheap.
		uint64_t    last_combat_scan_ms  = 0;
		bool        nearby_combat        = false;

		// Nearby-turning cache — same shape as nearby_combat but tracks any
		// mob with Mob::turning==true (RotateToCommand mid-rotation).  When
		// set, the global heartbeat throttle drops from 200-250 ms to 80 ms
		// so a /hail-driven FaceTarget gets 3-4 heading snaps mid-rotation
		// instead of 1, masking the v29c client's heading-snap behaviour
		// (delta_heading=0 means no client-side rotational interpolation).
		uint64_t    last_turning_scan_ms = 0;
		bool        nearby_turning       = false;

		// Nearby-moving cache — symmetric to nearby_turning but tracks any
		// NPC/Bot with IsMoving()==true.  When set, drops the heartbeat
		// throttle to kMovingThrottleMs so a walking/running mob gets ~20
		// position updates/sec instead of 1-4, shrinking per-snap drift
		// from ~3 units to ~0.6 units (below visible threshold).  Required
		// when NPC rows still came without a velocity.
		uint64_t    last_moving_scan_ms  = 0;
		bool        nearby_moving        = false;

		// Nearby-moving-PLAYER cache.  Split from nearby_moving because the
		// two want different rates: kMovingThrottleMs is pinned at the 2 s
		// baseline for NPCs (faster re-broadcast reintroduced the int16
		// truncation wobble), but a human-driven character changes speed and
		// direction constantly and cannot be dead-reckoned across 2 s.
		// The ideal is event-driven: re-broadcast PC position on every delta
		// change, i.e. at the mover's own update rate (a server-side choice;
		// this flag is the polling approximation of it).
		bool        nearby_moving_player = false;

		// Rate-limit timestamps for the velocity-delta calibration logs.
		// Fired at 1 Hz per session — one line for incoming player F320
		// and one for outbound NPC A120.
		uint64_t    last_delta_dbg_in_ms  = 0;
		uint64_t    last_delta_dbg_out_ms = 0;

		// Per-entity dirty-flag cache for SendMobHeartbeat.  Only mobs whose
		// state actually changed since the previous tick are broadcast (a
		// server-side bandwidth choice).  Kept
		// per-session: each spawn_id remembers the wire-encoded x/y/z/heading/
		// anim_type values from its last broadcast plus a timestamp.  A
		// candidate update is skipped iff (a) every field is unchanged AND
		// (b) the last broadcast was less than STALENESS_REFRESH_MS ago, where
		// STALENESS_REFRESH_MS is set well inside the v29c client's ~5-10 s
		// staleness timeout for non-permanent spawns.  This is a pure
		// bandwidth optimisation — it never changes the *worst-case* refresh
		// interval, so the staleness timer never fires.  In dense walkers
		// (qeynos2, freportw) this cuts A120 payload by 30-50 % in idle/
		// exploration mode at zero visual cost.
		struct LastBroadcast {
			int16_t  x_pos     = 0;
			int16_t  y_pos     = 0;
			int16_t  z_pos     = 0;
			int8_t   heading   = 0;
			int8_t   anim_type = 0;
			// Tracked so the END of a turn is a dirty state.  v29c treats
			// delta_heading as a sustained rate, and when a pivot stops both
			// the heading and the position go still -- so without this field
			// in the comparison the update carrying delta_heading=0 would be
			// suppressed as "nothing changed" and the observed character would
			// keep rotating until the staleness refresh.
			int8_t   delta_heading = 0;
			// Same argument for the velocity word.  v29c extrapolates from
			// the last delta it was given until it is given another, so the
			// update that carries "velocity back to zero" has to count as a
			// change even when the position has not moved since -- otherwise
			// a jumping player keeps climbing on the observer's screen until
			// the staleness refresh catches it.
			uint32_t delta_bits = 0;
			uint64_t sent_ms   = 0;
		};
		std::unordered_map<uint16_t, LastBroadcast> last_broadcast;

		// Spawn IDs we have told THIS v29c client about via any spawn-emit
		// opcode (single OP_NewSpawn 0x4921, bulk OP_ZoneSpawns 0x6121).
		// Populated at every spawn-emit site, cleared on every 2B20 we send,
		// fully reset when the session is torn down.
		//
		// Used by SendMobHeartbeat's reconcile pass to detect "ghost spawns"
		// — entries the v29c client still has but that the server has
		// removed from entity_list (e.g. because the engine's OP_DeleteSpawn
		// was lost in v29c's outbound buffer / gap-16 trap).  Strictly
		// broader than last_broadcast, which only covers mobs that came
		// within CULL_RADIUS_SQ of the player.
		std::unordered_set<uint16_t> known_spawns;
		uint64_t                     last_ghost_reconcile_ms = 0;

		// [Trilogy bot-move] trace: per nearby bot, what its rows did on
		// this client over the last few seconds (TraceBotRow).
		struct BotMoveTrace {
			uint32_t rows     = 0;  // rows sent
			uint32_t stands   = 0;  // rows that switched it to standing...
			uint32_t starts   = 0;  // ...and back to moving
			float    snap_sum = 0;  // how far each row moved it from where the client drew it
			float    snap_max = 0;
			float    side_sum = 0;  // ...of that, sideways to the way it was walking
			int      anim_max = 0;  // fastest speed byte; the client's legs run at 1 + 0.107 x this (0x490082)
		};
		std::unordered_map<uint16_t, BotMoveTrace> bot_move_trace;
		uint64_t                                   bot_move_trace_ms = 0;
		uint64_t                                   last_bot_moves_ms = 0; // SendBotMoves

		// Per-spawn rate limiter for the position-stale diagnostic
		// (see SendMobHeartbeat tail).  A mob that stays desynced for minutes
		// would otherwise emit a LogInfo every 2 s per ghost-reconcile pass;
		// this caps it to one line per spawn per kDesyncLogIntervalMs.
		std::unordered_map<uint16_t, uint64_t> last_desync_log_ms;

		// Per-spawn backstop for inbound OP_ZoneEntryResend (0x4121).  Answering
		// a resend is what stops the client retrying, so this never throttles the
		// normal case; it exists so a request we can never satisfy cannot turn
		// into a hot loop.  See HandleZoneEntryResend.
		std::unordered_map<uint16_t, uint64_t> last_resend_ms;

		// Rate limiter for [Trilogy attack-diag] TARGET log — click-spam
		// on nearby NPCs would otherwise flood on every mouseover.
		uint64_t last_target_log_ms = 0;

		// Corpse ids this session has already been told it may drag (0x1421).
		// A /corpse haul is one packet per 70 units, so without this the
		// "X has permission to drag corpse Y" line would repeat the whole way
		// out of the dungeon.  Session-scoped on purpose: zoning clears it, and
		// re-hearing it once after a zone is reasonable.
		std::unordered_set<uint16_t> corpse_drag_notified;

		// Entity id of the controllable boat this session is currently
		// steering, 0 when not steering one.  Set from the 0x2621 handler.
		// Two jobs: it suppresses our own A120 for that hull (the driving
		// client dead-reckons it locally, so echoing our copy back fights
		// the local simulation — the same self-echo rule fear/charm
		// movement had to learn), and it is the authority check on inbound
		// boat-owned position updates, so a modified client cannot drive a
		// hull it never took control of.
		uint16_t driving_boat_id = 0;

		// Rate limiter for [TrilogyBoat] steer — boat-owned position updates
		// arrive at the same ~4 Hz the player's own do.
		uint64_t last_boat_log_ms = 0;

		// Separate throttle for the 0x2621 control log.  These two events fire
		// in the same second by nature — the take is immediately followed by
		// steering updates — so sharing one timestamp with the steer log let
		// the control line swallow every steer line and made a working relay
		// read as a dead one.
		uint64_t last_boat_ctl_log_ms = 0;

		// Timestamp of the last position update the client sent for ITSELF.
		// While steering a boat, v29c may report only the hull; if it does,
		// the pilot's server-side body would stay at the jetty and nothing —
		// aggro, proximity, zone lines — would follow the boat.  The boat
		// branch in HandleClientUpdate carries the body along only after this
		// has gone quiet, so a client that keeps reporting both is never
		// second-guessed.
		uint64_t last_self_update_ms = 0;

		// Backstop for the 30 KB guilds table (0x9221).  Answering the client's
		// 0x2821 request is what stops it asking, so this never throttles the
		// normal case — it exists so a request we cannot satisfy (a guild id the
		// table genuinely has no entry for, or a reply shape the client rejects)
		// cannot turn into a 30 KB-per-spawn loop.  Same reasoning as
		// last_resend_ms above.
		uint64_t last_guilds_list_ms = 0;


		// (state << 16 | opcode) pairs already reported by the connect-handshake
		// unhandled logger, so a client that repeats an opcode during zone-in
		// prints one line rather than one per retry.
		std::unordered_set<uint32_t> connect_unhandled_seen;

		// ── Per-session outbound rate limiter ────────────────────────────────
		// v29c's UDP receive buffer is small and the client can't keep up with
		// bursts of hundreds of broadcast packets in one tick (#repop, mass
		// aggro, big AoE).  Without rate-limiting, the client silently drops
		// the session — the classic "cli_arq stuck for thousands of SEQ, then
		// disconnect" failure mode.  SendApp queues into outbound_queue when
		// the per-window budget is exceeded; Tick drains it at a sustainable
		// rate.  Heartbeats (A120), fragmented packets, and packets sent during
		// the CONNECTING* handshake bypass this entirely.
		struct QueuedAppPacket {
			uint16_t             opcode  = 0;
			std::vector<uint8_t> payload;
			bool                 ack_req = true;
		};
		std::deque<QueuedAppPacket> outbound_queue;
		uint32_t                    outbound_window_count    = 0;
		uint64_t                    outbound_window_start_ms = 0;
		// Set true by Tick's drain loop so the re-entrant SendApp call bypasses
		// the queue check (it would otherwise immediately re-queue).
		bool                        draining_outbound = false;

		// ── Server-side ARQ retransmit (per-packet exponential backoff) ─────
		// Each pending ARQ packet carries its own retry schedule so a stalled
		// HEAD doesn't cause an "avalanche drop" of tail packets that were
		// pushed during the stall.  Drop is age-based on the queue HEAD:
		// when the oldest unacked packet has been pending > 30 s, the session
		// is treated as linkdead and removed (matches Verant's classic
		// linkdead tolerance — sustained client unresponsiveness, not a
		// fast-retry count, is what indicates a truly dead connection).
		//
		// Schedule (per packet): first retry at first_sent_ms + 500 ms; each
		// subsequent retry doubles the interval (500 → 1s → 2s → 4s → 8s → 16s)
		// capped at kMaxBackoffMs.  Five retries fit inside the 30 s linkdead
		// window; under sustained loss this is far less retransmit bandwidth
		// than the prior queue-wide 1 s wave (which retried every entry every
		// second, regardless of how recently each was pushed).
		//
		// Wire bytes are saved fully formed (header through CRC).  Resend
		// patches the SEQ field at offset 2-3 to s.gsq++ and recomputes the
		// trailing CRC.  ARSP/ARQ payload is preserved as-sent.
		//
		// 2026-06-23 LATE rewrite — see [[project-trilogy-resend-explosion]]
		// "drop avalanche" finding.  Prior implementation used a session-wide
		// 1 s timer that retried every queued packet in lockstep — workable
		// only for a server that blocks its zone thread until fewer than 9
		// packets are pending so the queue stays shallow (a server-side
		// design; the client has no say), but pathological in our event-driven model
		// where the queue can grow under bursts and a single head stall would
		// retry the entire tail to count=15 and drop simultaneously.
		struct PendingArq {
			uint16_t              arq            = 0;
			uint16_t              opcode         = 0;   // diagnostics
			std::vector<uint8_t>  wire_bytes;            // full packet incl. CRC
			uint64_t              first_sent_ms  = 0;    // age-based drop check on HEAD
			uint64_t              next_retry_ms  = 0;    // per-packet retry timer
			uint64_t              last_send_ms   = 0;    // diagnostics
			uint64_t              backoff_ms     = 500;  // doubles each retry (cap kMaxBackoffMs)
			uint16_t              send_count     = 1;    // diagnostics (no longer drives drop)
		};
		std::deque<PendingArq> resend_queue;

		// Last 6 s tick — TrilogyClient::ProcessEraTick, then OP_Stamina (0x5721)
		uint64_t    last_stamina_ms   = 0;

		// Outbound bandwidth accounting (BWDiag).  SendApp accumulates every wire
		// byte + packet sent to this session; Tick emits a [BWDiag] line every
		// 5 s with the rolling totals and resets the window.  Lets us answer
		// "are we over budget for v29c's 56k-modem-era receive pipe?" with hard
		// numbers instead of heartbeat-period estimates.
		uint64_t    bw_window_start_ms = 0;
		uint64_t    bw_bytes_sent      = 0;
		uint32_t    bw_packets_sent    = 0;
		// The same window by opcode (NoteBwSent): bytes and datagrams, so the
		// BW line names what fills it.  Key 0 is the bare ack (SendAck) and
		// the close; resends count under their own opcode and in bw_resend_*.
		struct BwOp {
			uint64_t bytes   = 0;
			uint32_t packets = 0;
		};
		std::unordered_map<uint16_t, BwOp> bw_by_op;
		uint64_t    bw_resend_bytes    = 0;
		uint32_t    bw_resend_packets  = 0;

		// TimeOfDay re-sync — F220 sent every 180s (1 EQ hour) matching world server broadcast
		uint64_t    last_time_of_day_ms = 0;

		// True while this session has incremented the global numclients counter.
		bool        counted_in_zone = false;

		// Character appearance stats (populated during SendPlayerProfile).
		uint16_t    char_race    = 0;
		uint8_t     char_class_  = 0;
		uint8_t     char_gender  = 0;
		uint8_t     char_level   = 0;
		uint32_t    char_deity   = 0; // EQEmu deity ID (201-216) or 0 for agnostic

		// Non-null once the player has fully entered the zone (HandleZoneInComplete).
		// Owned by entity_list; do NOT delete directly — use entity_list.RemoveClient/Mob.
		TrilogyClient* trilogy_client = nullptr;

		// EQEmu-internal entity_id of trilogy_client, cached at assignment time.
		// Used by Tick's stale-pointer guard to validate s.trilogy_client without
		// dereferencing it.  NOTE: this is *not* the same as player_spawn_id, which
		// is a v29c wire ID derived from char_id.  EQEmu's entity_list keys by the
		// internal entity_id assigned at AddClient() time.
		uint16_t eqemu_entity_id = 0;

		// Camp-out tracking: set when client sends OP_Camp (0x0722); session removed after 29s.
		bool        camping    = false;
		std::time_t camp_start = 0;

		// Non-zero once ForceLogout has put 0xd920 on the wire.  Tick's teardown
		// sweep reaps the session a short grace period later.  The delay is not
		// cosmetic: ForceLogout is called from inside TrilogyClient::Kick, i.e.
		// from inside the Client object itself, and RemoveSession deletes that
		// Client via entity_list.RemoveMob — calling it inline would be delete-this.
		// The grace also lets EQEmu's own kicked-client path (Client::Process
		// CLIENT_KICKED -> Save -> OnDisconnect -> MobProcess -> RemoveMob) run
		// first, which is what actually persists the character.
		uint64_t    force_logout_ms = 0;

		// DB slot of the item on the client's cursor, -1 when it is empty.  An item
		// lifted from a slot keeps its row there until it is put down, so this is
		// often a normal inventory slot.  Read it through ResolveCursorDbSlot.
		int cursor_from_db = -1;
		// Cursor items m_inv held before a bot ^invgive (Materialize/Finalize).
		int bot_trade_cursor_size = 0;

		// Last 0xff21 Options-panel filter payload, so HandleServerFilter can
		// report only what CHANGED between two packets.  The client sends one
		// packet per toggle, so a delta log turns mapping the 15 unknown slots
		// into reading a single line per option instead of eyeballing 15 numbers.
		int32_t filters[15]   = {};
		bool    filters_seen  = false;

		// Bank-bag-content per-item packets, deferred from SendInventoryItems
		// (CONNECTING3 zone-in burst) to OnClientReady (first ClientUpdate after
		// zone-in completes).  Sending these inline with the inventory burst
		// causes the v29c client to synthesize a phantom container at the bag's
		// top-slot index + crash on bank-window close — proven by single-item
		// isolation test (lone empty bag in bank = clean; same bag with 5 contents
		// at zone-in = phantom bag + crash; same bag with contents delivered post
		// zone-in via this queue = correct render, no phantom, no crash).
		// Each entry is (opcode, raw ClassicItem_Struct bytes).
		std::vector<std::pair<uint16_t, std::vector<uint8_t>>> deferred_bank_content_packets;

		// ── NPC trade window state ───────────────────────────────────────────
		// trade_npc_id : entity id of the NPC the player is trading with (0 = none).
		// trade_items  : items staged into the 8 client trade slots (wire 3000-3007).
		//                Each row moves to a stage slot (DB 9100-9107) when staged, then is
		//                either consumed by the NPC's EVENT_TRADE handler (give) or
		//                returned to the player (give-to-non-quest / cancel).
		// trade_*p     : coins staged into the window (deducted from the player when
		//                placed; spent on a quest give, refunded otherwise).
		// original_source_db_slot: the inventory slot the item was lifted from, where
		// it goes back to if the trade ends without it changing hands and the slot
		// is still free.  -1 for part of a stack or an item that came by the cursor.
		struct TradeStageItem {
			uint32_t item_id                 = 0;
			int16_t  charges                 = 0;
			int      from_db_slot            = -1;
			int      original_source_db_slot = -1;
		};
		uint16_t       trade_npc_id  = 0;
		TradeStageItem trade_items[8] = {};
		uint32_t       trade_cp = 0, trade_sp = 0, trade_gp = 0, trade_pp = 0;

		// ── PC-to-PC trade window state ──────────────────────────────────────
		// Mutually exclusive with trade_npc_id.  Tracks the in-progress trade with
		// another Trilogy client in the same zone.  Staged rows stay the owner's, in
		// the stage slots, until both players clicked Give and the precheck passed.
		// An abandoned trade returns them, and SendInventoryItems recovers any that a
		// crash left there.
		bool             pc_trade_active     = false;
		uint16_t         pc_trade_partner_id = 0;   // entity id of the other Trilogy client
		uint32_t         pc_trade_partner_ch = 0;   // partner char_id (sanity / log)
		bool             pc_trade_gave       = false;
		TradeStageItem   pc_trade_main[8]    = {};  // wire slots 3000-3007
		uint32_t         pc_trade_offer_cp = 0, pc_trade_offer_sp = 0;
		uint32_t         pc_trade_offer_gp = 0, pc_trade_offer_pp = 0;
		// A PC-trade request this session made that has been relayed to the
		// recipient's client and not answered yet (see HandleTradeRequest): the
		// entity id asked, and when (steady-clock ms).  The answer is the
		// recipient's own 0xe620 (window opened) or 0xd620 (refused).
		uint16_t         pc_trade_pending_to = 0;
		uint64_t         pc_trade_pending_ms = 0;

		// Inspect state — see HandleInspectRequest / HandleInspectAnswer.
		//
		// inspect_captured: latched on after the first successful answer
		//   hex-dump.  v29c re-sends OP_InspectRequest ~2/sec while the
		//   window is open — dumping every 1036B answer floods the log
		//   (237 answers × 66 lines = 15,642 lines in 2 min was enough to
		//   make the zone unresponsive).  One dump per session is all we
		//   need to reverse-engineer the payload layout.
		//
		// pending_inspect_target_id: stashed on the REQUESTER's session at
		//   inspect-request time — the entity id THIS session's client sees
		//   for the target.  On Trilogy, a PC has TWO wire ids: its own
		//   client sees itself with `player_spawn_id` = (char_id & 0x3FFF)
		//   | 0x4000, but other clients receive spawn broadcasts using the
		//   EQEmu entity id.  When the target's client builds the inspect
		//   answer it fills PlayerID with its own-view id, which the
		//   requester's client does not recognize (unknown-entity → dropped
		//   silently, window never opens).  On relay we rewrite PlayerID
		//   in the answer to this stashed value so the requester's client
		//   sees an id it knows.  0 = no pending inspect.
		bool             inspect_captured        = false;
		uint16_t         pending_inspect_target_id = 0;

		// One-shot log latches for the two social packets.  Socials fire often
		// enough during normal play to be noisy, but the first of each carries
		// what we actually want on record: which payload layout 0x1520 arrived
		// in (both client senders, 0x4cc92f and 0x4d0952, put the text at offset 0) and
		// what animation id a given emote maps to.
		bool             social_text_logged      = false;
		bool             social_action_logged    = false;

		// Linkdead grace window.  Non-zero once the session has gone quiet
		// without camping; the session and its Client stay alive until the
		// window expires, then the normal teardown runs.  See the Tick
		// comment for why an unclean drop is detected by silence here rather
		// than by a socket state (UDP has none; a server-side choice).
		uint64_t         linkdead_since_ms       = 0;
		// last_pkt as it stood when the hold began.  The resume check compares
		// against THIS rather than against wall-clock silence: entry is usually
		// triggered by a CLOSE, and that CLOSE stamps last_pkt on its way in,
		// so a plain "has it been quiet for N seconds" test is satisfied
		// immediately and cancels the hold on the very next tick.  Only a
		// genuinely newer packet means the client came back.
		std::time_t      linkdead_entry_pkt      = 0;
		// The link went silent without a CLOSE, so the client may still be
		// running and come back.  Its reliable packets then wait in
		// outbound_queue instead of being dropped: known_spawns moves on during
		// the hold, and the client would never hear of a spawn it missed.
		bool             linkdead_may_return     = false;

		// Rotation probe — 1 Hz window over inbound 0xF320 while the wire
		// heading byte is changing.  Answers whether observed-rotation
		// smoothness is bounded by OUR broadcast cadence or by how often the
		// turning client reports, and whether v29c populates delta_heading
		// (the only field that would let an observer sweep rather than snap).
		uint64_t         rot_window_start_ms       = 0;
		uint32_t         rot_updates               = 0;
		uint32_t         rot_heading_changes       = 0;
		uint32_t         rot_nonzero_delta_heading = 0;
		uint8_t          rot_last_heading_wire     = 0;

		// ── Money-display reconciliation ─────────────────────────────────────
		// The client's coin counter only refreshes from the PlayerProfile at zone-in.
		// Tick() compares these last-pushed counts to the live PlayerProfile and relays
		// any change via OP_TradeMoneyUpdate so quest coin and charges (AddMoneyToPP /
		// TakeMoneyFromPP) show live without a relog.  money_synced is set on the
		// first tick (baseline = current PP) so the initial money isn't re-sent.
		bool    money_synced  = false;
		int32_t last_copper   = 0;
		int32_t last_silver   = 0;
		int32_t last_gold     = 0;
		int32_t last_platinum = 0;

		// Fragment reassembly
		struct FragEntry {
			std::vector<uint8_t> data;
			bool                 received = false;
		};
		struct FragGroup {
			uint16_t               opcode = 0;
			uint16_t               total  = 0;
			uint16_t               count  = 0;
			std::vector<FragEntry> frags;
		};
		std::map<uint16_t, FragGroup> frag_groups;
	};

	// Records a bot's row against the previous one sent to this session (the
	// last_broadcast entry, before it is overwritten); logs per 5 s.
	static void    TraceBotRow(Session& s, const void* spawn_position_update, uint64_t now_ms);
	// Traces a row and makes it the last_broadcast entry.
	static void    RecordRow(Session& s, const void* spawn_position_update, uint64_t now_ms);
	// BWDiag: one datagram of `bytes` sent to s, under `opcode` (0 = ack/close).
	static void    NoteBwSent(Session& s, uint16_t opcode, size_t bytes, bool resend = false);

	void OnDatagram(const std::string& addr, int port, Session& s,
	                const uint8_t* buf, int len);
	void OnOpcode(const std::string& addr, int port, Session& s,
	              uint16_t opcode, const uint8_t* payload, uint32_t plen);

	// Zone-entry state handlers
	void HandleSetDataRate(const std::string& addr, int port, Session& s);
	void HandleZoneEntry(const std::string& addr, int port, Session& s,
	                     const uint8_t* payload, uint32_t plen);
	void HandlePostInventory(const std::string& addr, int port, Session& s);
	void HandleZoneDataRequest(const std::string& addr, int port, Session& s);
	void HandleZoneInComplete(const std::string& addr, int port, Session& s);
	void HandleClientUpdate(const std::string& addr, int port, Session& s,
	                        const uint8_t* payload, uint32_t plen);
	void HandleChannelMessage(const std::string& addr, int port, Session& s,
	                          const uint8_t* payload, uint32_t plen);
	void HandleMoveItem(const std::string& addr, int port, Session& s,
	                    const uint8_t* payload, uint32_t plen);
	// After a HandleMoveItem DB op that touched a worn slot (DB 1-20),
	// re-read those slots into the client's m_inv and fire equip/unequip
	// side-effects (CalcBonuses, ApplyWeaponsStance, SetAttackTimer,
	// EVENT_(UN)EQUIP_ITEM). See trilogy_zone.cpp comment block for why.
	void RefreshWornSlotsAfterMove(Session& s, int from_db, int to_db, bool destroy_path);
	// Whole-stack pickup FROM a worn slot (equip -> cursor) defers the DB row
	// movement to the drop step, but must still update m_inv + fire unequip
	// side-effects immediately.  Without this, mid-combat unequip leaves the
	// weapon in m_inv[Primary/Secondary] so Attack() keeps swinging it with the
	// weapon skill, CalcBonuses keeps two-hander/damage bonuses live, and the
	// attack timer stays calibrated to the weapon delay instead of H2H.
	// Companion of RefreshWornSlotsAfterMove for the deferred-DB pickup path.
	void ApplyWornSlotPickupSideEffects(Session& s, int from_db);
	// NPC + PC-to-PC trade window handlers.  HandleTradeRequest, HandleTradeCoins,
	// HandleTradeGive, HandleTradeCancel, and SyncTradeSlot each fork
	// internally on whether the session is in an NPC trade (trade_npc_id set) or
	// a PC trade (pc_trade_active set) — both states are mutually exclusive.
	// HandleTradeAccepted is the inbound 0xe620 from a recipient client accepting
	// a PC trade request, relayed to the originator.
	void HandleTradeRequest(const std::string& addr, int port, Session& s,
	                        const uint8_t* payload, uint32_t plen);
	void HandleTradeAccepted(const std::string& addr, int port, Session& s,
	                         const uint8_t* payload, uint32_t plen);
	// Inbound 0xd620: the recipient's client refused a relayed PC-trade request
	// (trading off, group only, or busy).  Relayed to the requester.
	void HandleTradeBusy(const std::string& addr, int port, Session& s,
	                     const uint8_t* payload, uint32_t plen);
	// Inbound 0x1620: the requester's client was busy when its trade window was
	// opened and tells the partner so, just before its 0xdb20 cancel.
	void HandleTradeBusyTell(Session& s, const uint8_t* payload, uint32_t plen);
	void HandleTradeCoins(const std::string& addr, int port, Session& s,
	                      const uint8_t* payload, uint32_t plen);
	void HandleTradeGive(const std::string& addr, int port, Session& s);
	void HandleTradeCancel(const std::string& addr, int port, Session& s);
	// Reload the given DB slots (cursor rows and bag contents included) into m_inv.
	void ResyncMInvForRefund(Session& s, const std::vector<int>& slots_to_sync);
	// PC-trade internals (split out of the above for readability).
	void PcTradeAbortBoth(Session& s, Session* partner,
	                      const char* my_msg, const char* partner_msg);
	// Abort an open PC trade because this session is leaving (camp, zone-out,
	// linkdead, teardown), refunding both sides.  No-op if none is open.
	void PcTradeAbortOnExit(Session& s, const char* why);
	// Refund a session's offered coins to its PP carried + fire OP_TradeMoneyUpdate
	// via AddMoneyToPP; clears the offer_* counters.
	static void PcTradeRefundOfferedCoins(Session& s);
	// Reset every PC-trade field on the session (does NOT refund coins).
	static void PcTradeClearState(Session& s);
	// Give a trade-window item back to its owner when the trade ends without it
	// changing hands — v29c destroys its own copy.  free_slots is consumed as
	// items are placed; every DB slot touched is appended to resync.
	void ReturnStagedTradeItem(Session& s, uint32_t item_id, int from_db_slot, int origin_db_slot,
	                           std::vector<int>& free_slots, std::vector<int>& resync,
	                           const char* why);
	void DeliverBagContents(Session& s, int dest_db);
	// Return every staged NPC-trade item and refund the offered coin.
	void ReturnNpcTradeToPlayer(Session& s, const char* why);
	// Return every item one side staged in a PC trade (coin: PcTradeRefundOfferedCoins).
	void ReturnPcTradeItemsToPlayer(Session& s, const char* why);
	// Put a session into an open PC trade with the given partner (fresh staging).
	static void PcTradeInit(Session& s, uint16_t partner_entity, uint32_t partner_char);
	// The session whose unanswered PC-trade request targets this entity, or
	// nullptr.  The most recent one wins if there are several.
	Session* FindPendingTradeRequester(uint16_t recipient_entity);
	// Wire → DB slot (inventory and bank positions only).
	static int  WireToDbSlot(uint32_t w);
	// DB slot of the item on the client's cursor, or -1.  Checked against the
	// item the client is known to hold, so a wrong row is never moved or deleted.
	int  ResolveCursorDbSlot(const Session& s);
	// Run one client move on the inventory rows (trilogy_cursor.h), then bring
	// m_inv and the worn slots in line.
	TrilogyCursor::MoveResult ExecuteDbMove(Session& s, int from_db, int to_db,
	                                        uint32_t client_count, bool from_cursor);
	// 0x2c21 entry point: HandleMoveItem plus the cursor bookkeeping around it.
	void OnMoveItem(const std::string& addr, int port, Session& s,
	                const uint8_t* payload, uint32_t plen);
	// Show an item (kind 0 item, 1 container, 2 book) or an empty slot (item_id 0)
	// on the partner's side of a PC trade window.
	void PcTradeShowItem(Session& partner, int slot, uint32_t item_id, int16_t charges);
	// Tell the partner about coin put in (amount > 0) or taken out (< 0).
	void PcTradeShowCoin(Session& partner, uint8_t denom, int32_t amount);
	// The offer changed: both sides have to accept again.
	void PcTradeOfferChanged(Session& s);
	// Trade slot idx changed.  emptied: its item was lifted (the row is still in
	// the stage slot).  added: units merged into the stack already there, or 0.
	void SyncTradeSlot(Session& s, int idx, bool emptied, int added, int origin_db);
	// Moves in and out of a tradeskill station (wire 4000-4009).
	void HandleStationMove(Session& s, uint32_t from_wire, uint32_t to_wire, uint32_t count);
	// Tell the delivery queue what cursor_from_db now stands for.
	void SyncCursorState(Session& s);
	// Make the held item the front cursor row (33), the one m_inv addresses as
	// slotCursor.  Returns the slot its row was in, or -1.
	int  HeldToCursorFront(Session& s);
	// Wire slot -> the slot m_inv holds the item in, or -1.
	int  WireToInvSlot(Session& s, uint32_t wire);
	// An engine handler just used up one unit of the item at this wire slot.
	void AfterCursorUnitUsed(Session& s, uint32_t wire, int charges_before);
	// Find the OTHER Trilogy session by entity id (partner's player_spawn_id).
	// Returns nullptr if no Trilogy session in this zone matches.
	Session* FindSessionByEntityId(uint16_t entity_id);

	// Translate a pet's owner entity id into the wire id a given observer knows
	// that owner by, for Spawn_Struct::pet_owner_id (offset 66).
	//
	// This needs a per-observer translation rather than a straight copy: a
	// Trilogy client knows ITSELF as the synthetic player_spawn_id assigned at
	// zone entry (0x4000 | char_id), and every other entity by its EQEmu entity
	// id.  A pet owned by the observer must therefore carry that observer's
	// player_spawn_id, or the client compares it against its own id, finds no
	// match, and refuses every pet command with "you have no pet to control".
	//
	// Returns 0 for a non-pet: the client's pet lookup (0x4a82e7) matches a spawn's
	// owner field (+0x84) against the player's own id (+0x80), which is never 0.
	static int16_t WireOwnerIdForSession(const Session& s, uint16_t owner_entity_id);
	// session_key overload for the spawn builders that do not carry a Session&.
	int16_t WireOwnerIdForSessionKey(uint64_t session_key, uint16_t owner_entity_id);

	// v29c has no pet opcode.  /pet <order> is a client-side shortcut that emits
	// a TELL addressed to the pet's name, so pet commands arrive as ordinary
	// chan-7 chat.  Called from HandleChannelMessage before the message is
	// routed onward; returns true when the tell was consumed as a pet order and
	// must NOT be forwarded to the chat system as a real tell.
	bool TryHandlePetCommand(Session& s, const char* targetname, const char* msg);

	// Inbound 0x3221 — the client asking to drop a buff (right-click on a buff
	// icon).  Translates the 20-byte Trilogy Buff_Struct into the modern
	// SpellBuffPacket_Struct and dispatches Client::Handle_OP_Buff, which owns
	// the "detrimental spells cannot be clicked off" rule.
	void HandleBuffCancel(const std::string& addr, int port, Session& s,
	                      const uint8_t* payload, uint32_t plen);

	// /assist, /random, /split, /yell, /lfg, /consent.  All six are thin
	// translate-and-dispatch paths into existing Client::Handle_OP_* handlers;
	// grouped into one function because they share that shape entirely.
	void HandleSocialCommand(const std::string& addr, int port, Session& s,
	                         uint16_t opcode, const uint8_t* payload, uint32_t plen);

	// Corpse recovery.  HandleGMSummon owns inbound 0xc520, which v29c uses for
	// BOTH the GM /summon command and the /corpse pull (the corpse's name
	// arrives in charname[30]); it splits on whether the name resolves to a
	// player corpse.  HandleGMSearchCorpse owns 0xa721, the GM's cross-zone
	// corpse locator, and gates on Admin() itself.  See the opcode block near
	// ZN_OP_GMSummon in trilogy_zone.cpp for the client-side disassembly both
	// layouts came from.
	void HandleGMSummon(const std::string& addr, int port, Session& s,
	                    const uint8_t* payload, uint32_t plen);
	void HandleGMSearchCorpse(const std::string& addr, int port, Session& s,
	                          const uint8_t* payload, uint32_t plen);

	// Duels: /duel (challenge and accept), /decline, the client's automatic
	// "I'm busy" responses, and its end-of-duel notification.  v29c drives most
	// of the duel UI from three client-side globals and only needs the server to
	// relay the challenge, mirror the accept back, and keep SetDueling /
	// SetDuelTarget in step so IsAttackAllowed lets the two fight.  See the
	// opcode block at the top of trilogy_zone.cpp for the full state machine.
	void HandleDuelCommand(const std::string& addr, int port, Session& s,
	                       uint16_t opcode, const uint8_t* payload, uint32_t plen);

	// Guild management: /guildinvite, the invite answer, /guildremove,
	// /guildmotd, /guildleader, /guilddelete and the two guild-war commands.
	// Same translate-and-dispatch shape as the social batch — guild_mgr and the
	// Client::Handle_OP_Guild* family already implement all of it.  Grouped
	// because they share the 68-byte name-pair struct and the same sender-
	// identification rule; see the implementation for both.
	void HandleGuildCommand(const std::string& addr, int port, Session& s,
	                        uint16_t opcode, const uint8_t* payload, uint32_t plen);

	// Inbound 0xff21 — Options-panel chat/combat filters.  Applies the 13 slots
	// v29c actually reports; the slot-to-filter mapping is undocumented and was
	// pinned empirically.  See the implementation for the map and the procedure.
	void HandleServerFilter(const std::string& addr, int port, Session& s,
	                        const uint8_t* payload, uint32_t plen);

	// Inbound 0xf420 — /who all.  Widens the 76 B Trilogy filter struct
	// into EQEmu's Who_All_Struct and dispatches Client::Handle_OP_WhoAllRequest;
	// the reply comes back as OP_WhoAllResponse and is rendered into chat lines
	// by TrilogyClient::HandleOutgoingWhoAllResponse.
	void HandleWhoAll(const std::string& addr, int port, Session& s,
	                  const uint8_t* payload, uint32_t plen);
	// The GM toolset: /find /servers /hideme /becomenpc /name /emotezone
	// /delcorpse /toggletell /lastname, plus swallowed /approval, /movelog and
	// the console's name-approval answer.
	void HandleGMToolPacket(const std::string& addr, int port, Session& s, uint16_t opcode,
	                        const uint8_t* payload, uint32_t plen);
	// 0xbd21 /report → Client::Handle_OP_Report (reports table).
	void HandleReport(Session& s, const uint8_t* payload, uint32_t plen);
	// 0xc521 /who all friends → Client::FriendsWho (world answers).
	void HandleFriendsWho(Session& s, const uint8_t* payload, uint32_t plen);

	// Message boards: 0x0821 list, 0x0921 read, 0x0c21 post, 0x0d21 erase,
	// backed by the trilogy_message_board table.  Every list request is
	// answered with 0x0e21 and every read with 0x0b21 even on error, because
	// the client locks every board until one of those arrives.  See the opcode
	// block at ZN_OP_MBRetrieveMessages in trilogy_zone.cpp.
	void HandleMessageBoard(const std::string& addr, int port, Session& s, uint16_t opcode,
	                        const uint8_t* payload, uint32_t plen);

	// Inbound 0x4121 OP_ZoneEntryResend — the client asking for a spawn again.
	// Resends it if the mob is still there, or answers with a DeleteSpawn if it
	// is gone.  This is v29c's own repair path for spawn desync; see the
	// implementation for the wire behaviour it responds to.
	void HandleZoneEntryResend(const std::string& addr, int port, Session& s,
	                           const uint8_t* payload, uint32_t plen);

	// Inbound 0x1f20 OP_SetRunMode — walk/run toggle.  Same four bytes as
	// EQEmu's SetRunMode_Struct; without it Client::runmode never leaves its
	// false default and the server models every v29c player as walking.
	void HandleSetRunMode(const std::string& addr, int port, Session& s,
	                      const uint8_t* payload, uint32_t plen);

	// Inbound 0x4721 OP_ClientError — the client reporting its own fault.
	// Logged rather than parsed; no reference tree declares a struct for it.
	void HandleClientError(const std::string& addr, int port, Session& s,
	                       const uint8_t* payload, uint32_t plen);

	// Petition / bug-report family — see the opcode block in trilogy_zone.cpp.
	// HandlePetition is /petition; HandleBugReport covers both /bug (0xb320)
	// and /feedback (0x3c21), which share one struct; HandlePetitionAdmin is
	// the GM petition window (checkout / check-in / un-checkout / delete) and
	// gates on Admin() itself.
	void HandlePetition(const std::string& addr, int port, Session& s,
	                    const uint8_t* payload, uint32_t plen);
	void HandleBugReport(const std::string& addr, int port, Session& s,
	                     uint16_t opcode, const uint8_t* payload, uint32_t plen);
	void HandlePetitionAdmin(const std::string& addr, int port, Session& s,
	                         uint16_t opcode, const uint8_t* payload, uint32_t plen);
	void HandleConnectedWearChange(const std::string& addr, int port, Session& s,
	                               const uint8_t* payload, uint32_t plen);
	void HandleConnectedSpawnAppearance(const std::string& addr, int port, Session& s,
	                                    const uint8_t* payload, uint32_t plen);
	// Spell book opened / closed (0x5821).  The meditate half of sitting —
	// see ZN_OP_Medding in trilogy_zone.cpp.
	void HandleMedding(const std::string& addr, int port, Session& s,
	                   const uint8_t* payload, uint32_t plen);
	void HandleCastSpell(const std::string& addr, int port, Session& s,
	                     const uint8_t* payload, uint32_t plen);
	void HandleMemorizeSpell(const std::string& addr, int port, Session& s,
	                         const uint8_t* payload, uint32_t plen);
	// Spell-book reordering (0xce21, bidirectional).  Self-contained rather
	// than routed through Client::Handle_OP_SwapSpell because the stock handler
	// has three early returns that send nothing, and a v29c client that gets no
	// reply to a swap request wedges its spell book until the player zones.
	void HandleSwapSpell(const std::string& addr, int port, Session& s,
	                     const uint8_t* payload, uint32_t plen);
	// `/discipline <name>` (0xe621).  Payload is a class-scoped index that only
	// v29c's own name table gives meaning to; resolved against
	// kTrilogyDisciplines and fired with SpellOnTarget rather than CastSpell —
	// see the banner on the implementation for why the modern pipeline is not
	// safe here.
	void HandleUseDiscipline(const std::string& addr, int port, Session& s,
	                         const uint8_t* payload, uint32_t plen);
	void HandleZoneChange(const std::string& addr, int port, Session& s,
	                      const uint8_t* payload, uint32_t plen);
	// Resurrection answer (client -> zone).  Translates v29c's 160B
	// Resurrect_Struct (0x9b21) to the modern 228B form and dispatches through
	// Client::Handle_OP_RezzAnswer, which runs the standard OPRezzAnswer flow
	// (XP restore, MovePC to corpse location, RezzComplete back to the
	// corpse's zone to mark it as rezzed).  On accept, follows up with
	// OP_RezzComplete at 0xec21 so the v29c client tears down the pending-rez
	// state cleanly (client handler 0x495d83, from 0x496743, acts when +0x9c == 1).
	void HandleRezzAnswer(const std::string& addr, int port, Session& s,
	                      const uint8_t* payload, uint32_t plen);
	// Translocate answer (client -> zone).  The v29c reply on 0x0622 is an
	// uninitialised 88-byte stack buffer with only `confirmed` written
	// (eqgame.exe 0x481e4f / 0x481fdb), so ONLY that field may be read; the
	// destination lives in Client::PendingTranslocateData server-side.
	// Normalises confirmed (1 = accept, 0xFFFFFFFF = decline) into the modern
	// Complete flag and dispatches through Client::Handle_OP_Translocate.
	void HandleTranslocateResponse(const std::string& addr, int port, Session& s,
	                               const uint8_t* payload, uint32_t plen);
	// Merchant / vendor (client -> zone) handlers.  Buy/sell mutate the player
	// inventory DB directly (m_inv goes stale after moves) while reusing EQEmu's
	// zone merchant tables + money funcs.
	void HandleShopPlayerBuy(const std::string& addr, int port, Session& s,
	                         const uint8_t* payload, uint32_t plen);
	void HandleShopPlayerSell(const std::string& addr, int port, Session& s,
	                          const uint8_t* payload, uint32_t plen);
	// Bank/cursor money move (OP_MoveCoin 0x2d21): deposit/withdraw between carried
	// and bank money; applied directly to m_pp + persisted.
	void HandleMoveCoin(const std::string& addr, int port, Session& s,
	                    const uint8_t* payload, uint32_t plen);

	// Class trainer (GM trainer right-click → skill training window).
	// HandleClassTraining: open the window — fill highesttrain[] / highesttrainLang[]
	//   from EQEmu MaxSkill() and reply 0x9c20 (ClassTrain_Struct, 148B).  No m_pp
	//   mutation; the client owns the local "skill points remaining" counter from
	//   the PP it received at zone-in.
	// HandleClassTrainSkill: train a single skill or language (ClassSkillChange_Struct,
	//   12B).  Range/class/affordability/cap checks; SetSkill / IncreaseLanguageSkill
	//   for persistence + automatic OP_SkillUpdate echo (translated to 0x8921 by
	//   TrilogyClient).  Decrements m_pp.points and charges the EQEmu cubic cost.
	// HandleClassEndTraining: parting message — no state change.
	void HandleClassTraining(const std::string& addr, int port, Session& s,
	                         const uint8_t* payload, uint32_t plen);
	void HandleClassTrainSkill(const std::string& addr, int port, Session& s,
	                           const uint8_t* payload, uint32_t plen);
	void HandleClassEndTraining(const std::string& addr, int port, Session& s,
	                            const uint8_t* payload, uint32_t plen);

	// Right-click inspect on another player.  Pure client-to-client relay
	// (server does not synthesize the answer payload — v29c builds it from its
	// own equipment/inspect-text state: 0x496743 jt[38] answers 0xb520 with a
	// 0x414-byte 0xb620).
	//
	// HandleInspectRequest: 8B inbound {int32 target_id, int32 player_id}.
	//   Look up target session by entity id; if it's another Trilogy client,
	//   forward the raw 8B to their session so their client builds + returns
	//   an OP_InspectAnswer.  Bots / modern clients: log-only in Phase 1.
	// HandleInspectAnswer: 1044B inbound {int32 target_id (=requester),
	//   int32 player_id (=responder), uint8 payload[1036]}.  Forward the
	//   raw packet to the requester's session.  When Zone:TrilogyInspectDebug
	//   is on, hex-dump the 1036B payload so we can reverse-engineer the
	//   item-slot / about-me-text layout for future bot inspect support.
	void HandleInspectRequest(const std::string& addr, int port, Session& s,
	                          const uint8_t* payload, uint32_t plen);
	void HandleInspectAnswer(const std::string& addr, int port, Session& s,
	                         const uint8_t* payload, uint32_t plen);
	// /surname (client -> zone).  Translates the 56 B Trilogy Surname_Struct
	// into the 100 B EQEmu Surname_Struct and hands it to
	// Client::Handle_OP_Surname so the existing level-20 / cooldown / name-
	// filter checks + persistence path run unchanged.
	void HandleSurname(const std::string& addr, int port, Session& s,
	                   const uint8_t* payload, uint32_t plen);

	// Socials (client -> zone).  A /bow can produce either or both of these,
	// independently: 0x1520 carries the chat line (predicate only — the server
	// prepends the actor's name), 0x9f20 carries the body animation.  Both are
	// re-emitted through the EQEmu broadcast path so non-Trilogy observers in
	// the zone see them too.

	// Linkdead grace window (server-side; the client has no part in it):
	// how long the body stays in the world under server AI after the link dies.
	static constexpr uint64_t kLinkdeadHoldMs = 30000;

	// Begin that window for a session whose client is gone.  Idempotent.
	void EnterLinkdead(Session& s, uint64_t now_ms);

	void HandleSocialText(const std::string& addr, int port, Session& s,
	                      const uint8_t* payload, uint32_t plen);
	void HandleSocialAction(const std::string& addr, int port, Session& s,
	                        const uint8_t* payload, uint32_t plen);

	// Player dropped the cursor item on the ground (0x3520 OP_DropItem,
	// client -> zone, 240-byte Object_Struct: 0x4a2a0f / 0x4cb7b8 send 0xf0 bytes).  Resolves the item
	// from the inventory DB (with any container contents), removes those rows
	// and spawns an EQEmu Object, which broadcasts back out as OP_GroundSpawn.
	void HandleDropItem(const std::string& addr, int port, Session& s,
	                    const uint8_t* payload, uint32_t plen);

	// ── Dropped coin piles (0x0720 OP_DropCoin / 0x0820 OP_PickupCoin) ──────
	//
	// v29c keeps coin piles in a list of its own (ds:0x6e4d60), separate from
	// the ground-object list (ds:0x6e4d5c) that OP_GroundSpawn feeds.  EQEmu
	// has no coin-object concept at all, so the piles are tracked here and
	// broadcast natively rather than being forced through Object/entity_list.
	//
	// The client destroys its own local pile immediately after sending the
	// drop (0x4cc6ba: destructor + free), so the server echo is what actually
	// puts the coin on the ground for the dropper as well as for everyone else.
	struct DroppedCoin {
		uint32_t id        = 0;   // wire id; the client echoes it back in 0x0820
		uint32_t platinum  = 0;
		uint32_t gold      = 0;
		uint32_t silver    = 0;
		uint32_t copper    = 0;
		float    x         = 0.0f;
		float    y         = 0.0f;
		float    z         = 0.0f;
		char     model[16] = {};  // PLAT_/GOLD_/SILVER_/COPPER_ACTORDEF
		uint64_t expire_ms = 0;   // steady_clock ms; kCoinDecayMs after the drop
	};

	// Server-side decay time, the same 300 s as EQEmu's own Object decay_timer.
	static constexpr uint64_t kCoinDecayMs = 300000;
	// v29c's own click-range gate: ds:0x534498 == 20.0f, compared against the
	// straight-line distance from the player to the pile at 0x4cc88d.  Mirrored
	// server-side with slack so a legitimate click is never refused.
	static constexpr float    kCoinPickupRangeSq = 40.0f * 40.0f;

	std::vector<DroppedCoin> m_dropped_coins;
	uint32_t                 m_next_coin_id = 1;

	void HandleDropCoin(const std::string& addr, int port, Session& s,
	                    const uint8_t* payload, uint32_t plen);
	void HandlePickupCoin(const std::string& addr, int port, Session& s,
	                      const uint8_t* payload, uint32_t plen);

	// Serialize one pile into the 112-byte DropCoins_Struct v29c expects.
	void BuildCoinSpawnPacket(const DroppedCoin& c, uint8_t out[112]) const;
	// 0x0720 to every CONNECTED Trilogy session in the zone (including the
	// dropper — see the DroppedCoin comment above).
	void BroadcastCoinSpawn(const DroppedCoin& c);
	// 0x0820 to every CONNECTED Trilogy session.  `picker_entity_id` is the
	// EQEmu entity id of the player who picked it up, or 0 for a decay/expire
	// despawn: each recipient is sent its own wire spawn id when it is the
	// picker (v29c then moves the coin onto its cursor and plays the pickup
	// sound) and 0 otherwise (silent removal).
	void BroadcastCoinDespawn(uint32_t coin_id, uint16_t picker_entity_id);
	// Replay every live pile to a client that just entered the zone.
	void SendGroundCoins(Session& s);
	// Decay sweep, driven from Tick().
	void ExpireGroundCoins();

	// Packet builders
	void SendPlayerProfile(const std::string& addr, int port, Session& s);
	void SendInventoryItems(const std::string& addr, int port, Session& s);
	void SendZoneEntrySpawn(const std::string& addr, int port, Session& s);
	void SendWeather(const std::string& addr, int port, Session& s);
	void SendNewZone(const std::string& addr, int port, Session& s);
	void SendZoneSpawns(const std::string& addr, int port, Session& s);
	void SendTimeOfDay(const std::string& addr, int port, Session& s);

	void SendApp(const std::string& addr, int port, Session& s,
	             uint16_t opcode,
	             const uint8_t* payload = nullptr, uint32_t plen = 0,
	             bool ack_req = true);
	void SendMobHeartbeat(const std::string& addr, int port, Session& s);
	void SendBotMoves(const std::string& addr, int port, Session& s);
	void SendAck(const std::string& addr, int port, Session& s);
	void SendClose(const std::string& addr, int port, Session& s);

	// Perform the full camp-out flow: leave raid/group, save merc, save
	// character, send SpawnAppearance(SAT_Camp) so the client shows the
	// graceful camp-out transition (not the "You have been disconnected"
	// screen), then SendClose.  Caller is responsible for RemoveSession
	// afterwards (which invalidates the `s` reference).
	void CompleteCamp(uint64_t session_key, Session& s);

	void RemoveSession(uint64_t key);

	// The session a datagram from an unknown address belongs to, moved to that
	// address, or null (logged) unless exactly one silent session fits.
	Session* RebindSession(const std::string& addr, int port,
	                       const uint8_t* data, int size, uint64_t now_ms);
	// Restart the retry and drop timers of everything unacknowledged.
	static void RestartResends(Session& s, uint64_t now_ms);

	uint64_t m_stray_log_ms = 0; // rate limit for RebindSession's "dropped" line
	uint32_t m_stray_count  = 0;

	// True if s.trilogy_client is still the Client entity_list holds; otherwise
	// forgets the pointer (the engine destroyed it) and returns false.
	uint16_t ClientEntityKey(const Session& s); // the id entity_list holds its Client under (0 after a death: not GetID)
	bool ClientStillLive(Session& s);

	static uint64_t SessionKey(const std::string& addr, int port);

	std::map<uint64_t, Session> m_sessions;
	std::function<void(const std::string&, int, const void*, size_t)> m_send_fn;

	// Pending world authorisations, keyed by char_id.  A record is not consumed
	// by HandleZoneEntry — a resent SEQSTART can replay the handshake (see #73) —
	// only by a completed zone-in, or by expiry.
	struct ZoneAuth {
		uint32_t    account_id = 0;
		std::string char_name;
		std::string ip;
		uint64_t    expires_ms = 0;
	};
	std::unordered_map<uint32_t, ZoneAuth> m_zone_auth;
	static constexpr uint64_t kZoneAuthTtlMs = 5 * 60 * 1000;
};

// Set by zone/main.cpp so the world-server packet handler can reach the
// zone's Trilogy server (world has g_trilogy_world for the same reason).
extern TrilogyZoneServer* g_trilogy_zone;
