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
#include "trilogy_world.h"
#include "clientlist.h"
#include "cliententry.h"
#include "zonelist.h"
#include "zoneserver.h"
#include "worlddb.h"
#include "world_config.h"
#include "../common/crc32.h"
#include "../common/deity.h"
#include "../common/eqemu_logsys.h"
#include "../common/eq_packet_structs.h"
#include "../common/patches/trilogy_structs.h"
#include "../common/patches/trilogy_weapon_models.h"
#include "../common/strings.h"

#ifndef _WINDOWS
#  include <arpa/inet.h>
#  include <netinet/in.h>
#endif

#include "../common/rulesys.h"
#include "../common/skill_caps.h"
#include "../common/skills.h"
#include "../common/zone_store.h"
#include "../common/repositories/inventory_repository.h"
#include "../common/repositories/group_id_repository.h"
#include "client.h"
#include "wguild_mgr.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <cstdlib>
#include <cstdio>

// EQNetwork world opcodes (host byte order; the client's constant is the
// byte-swapped value).  Client evidence, eqgame.exe:
//   0x5818 sent by 0x4e013c (name\0key\0 in a 196-byte buffer); 0x0710 is read
//   there too (any 0x1007 reply = approved, payload unused; 0x1005 = bad login).
//   0x4720 -> 0x496743 jt[11] (0x4923c8); 0xd821 -> 0x496743 (reads bits 0-2 of
//   byte 0); 0x0480 -> 0x496743 (copies 0x82 bytes: IP string + port at +0x80).
//   0x0180 is sent by the client (0x4d2fb6 / 0x4da043).  CLIENT DISAGREES: the
//   client has no receive handler for 0x8001, so WS_SEND_ENTERWORLD_ACK is
//   dropped on arrival; we still send it.
static constexpr uint16_t WS_SEND_LOGIN_INFO     = 0x5818; // client -> world: session_id\0key\0
static constexpr uint16_t WS_SEND_LOGIN_APPROVED = 0x0710; // world -> client: 1-byte 0x00
static constexpr uint16_t WS_OP_WEAR_CHANGE      = 0x9220; // both: WearChange_Struct (16 bytes)
static constexpr int16_t  WS_SUB_CHANGE_CHAR     = 32767;  // sub_op value the client uses to signal a char-select change (informational; not a weapon request)
static constexpr uint16_t WS_SEND_ENTERWORLD_ACK = 0x0180; // world -> client: 1-byte 0x00
static constexpr uint16_t WS_SEND_EXPANSION_INFO = 0xd821; // world -> client: 4-byte expansion flags
static constexpr uint16_t WS_SEND_CHAR_INFO      = 0x4720; // world -> client: CharacterSelect_Struct
static constexpr uint16_t OP_ENTERWORLD          = 0x0180; // client -> world: char name (30 bytes)
static constexpr uint16_t TRI_OP_ZoneServerInfo  = 0x0480; // world -> client: ZoneServerInfo_Struct
static constexpr uint16_t OP_GUILDS_LIST         = 0x9221; // client -> world: request guilds (4 bytes)
static constexpr uint16_t OP_NAME_APPROVAL       = 0x8B20; // bidirectional: name approval
static constexpr uint16_t OP_CHAR_CREATE         = 0x4920; // client -> world: PlayerProfile (0x4d1166 sends 0x1fa4 = 8100 bytes)
static constexpr uint16_t OP_DELETE_CHARACTER    = 0x5a20; // client -> world: 30-byte char name (null-terminated)
static constexpr uint16_t OP_WORLD_LOGOUT        = 0x2320; // client -> world: user clicked "Quit" at char select (no payload)
// world -> client: "the zone you asked for is not available".  The v29c handler
// (eqgame.exe 0x49c732, reached from the 0x8004/0x8005 pair at 0x49c723) reads
// NOTHING out of the payload — it sets two globals and returns:
//   ds:0x6b61b4 = 1  → the char-select renderer at 0x430f8f draws
//                      "That zone is unavailable." (string at 0x545900), and
//                      the connect state machine at 0x4da6ea aborts its wait,
//                      logs "received ZoneUnavailable from world server",
//                      closes the session and drops back to char select.
//   ds:0x6b6490 = 0  → re-enables char-select slot clicks (the click handler at
//                      0x431135 refuses to run while this is non-zero, and
//                      0x431163 clears ds:0x6b61b4 again on the next click).
// Since the handler reads no payload, the payload is decorative.  We still
// send EQEmu's 24-byte ZoneUnavail_Struct with the zone name filled in so a
// packet log reads sensibly; that is a server-side choice.
static constexpr uint16_t TRI_OP_ZoneUnavail     = 0x0580;
// client -> world / client -> zone: MSG_LOGOUT_PLAYER.  v29c emits this from
// 0x4da92b once it has torn its player object down after a ZoneUnavailable, and
// the inbound handler at 0x496946 is the force-logout side (see
// TrilogyZoneServer::ForceLogout).  Arrives with a zero-length payload.
static constexpr uint16_t OP_FORCE_LOGOUT        = 0xd920;
static constexpr uint16_t WS_OP_TimeOfDay        = 0xf220; // world -> client: TimeOfDay_Struct (6 bytes, Trilogy wire)
static constexpr uint16_t WS_SEND_SERVER_MOTD    = 0xdd21; // world -> client: server MOTD, raw null-terminated text

// EQNetwork header flags
static constexpr uint8_t HDR0_ARQ      = 0x02;
static constexpr uint8_t HDR0_FRAGMENT = 0x08;
static constexpr uint8_t HDR0_ASQ      = 0x10;
static constexpr uint8_t HDR0_SEQSTART = 0x20;
static constexpr uint8_t HDR1_ARSP     = 0x04;

extern ClientList  client_list;
extern ZSList      zoneserver_list;
extern WorldDatabase database;

// Global pointer set by main.cpp so the world ZoneToZone handler can notify
// Trilogy sessions of their new zone without depending on include order.
TrilogyWorldServer* g_trilogy_world = nullptr;

// ============================================================

uint64_t TrilogyWorldServer::SessionKey(const std::string& addr, int port)
{
	// Simple hash: djb2 of addr + port
	uint64_t h = 5381;
	for (char c : addr) h = ((h << 5) + h) + (unsigned char)c;
	h = ((h << 5) + h) + static_cast<uint64_t>(port);
	return h;
}

void TrilogyWorldServer::SetSendFn(std::function<void(const std::string&, int, const void*, size_t)> fn)
{
	m_send_fn = fn;
}

void TrilogyWorldServer::OnRawPacket(const std::string& addr, int port,
                                      const char* data, size_t size)
{
	Session& s = m_sessions[SessionKey(addr, port)];
	s.source_addr = addr;
	OnDatagram(addr, port, s, reinterpret_cast<const uint8_t*>(data), static_cast<int>(size));
}

// ============================================================
// EQNetwork datagram parser (mirrors TrilogyLoginServer::OnDatagram)
// ============================================================

void TrilogyWorldServer::OnDatagram(const std::string& addr, int port, Session& s,
                                     const uint8_t* data, int size)
{
	// Log every raw datagram before any filtering so nothing is invisible
	{
		std::string hex;
		int dump_len = std::min(size, 24);
		for (int i = 0; i < dump_len; ++i) {
			char tmp[4];
			snprintf(tmp, sizeof(tmp), "%02X ", data[i]);
			hex += tmp;
		}
		LogNetcode("[TrilogyWorld] raw rx {} bytes hdr0={:02X}: {}", size, (unsigned)data[0], hex);
	}

	if (size < 8)
		return;

	// Verify CRC32 (covers bytes [0 .. size-5])
	{
		uint32_t stored = ntohl(*reinterpret_cast<const uint32_t*>(data + size - 4));
		uint32_t calc   = CRC32::Generate(data, static_cast<uint32_t>(size - 4));
		if (stored != calc) {
			LogNetcode("[TrilogyWorld] raw rx CRC MISMATCH size={} stored={:08X} calc={:08X}", size, stored, calc);
			return;
		}
	}

	uint8_t hdr0 = data[0];
	uint8_t hdr1 = data[1];
	int o = 2;

	if (o + 2 > size - 4) return;
	o += 2; // SEQ

	// HDR1 ack fields.  Client parser 0x4f2990 (from 0x4f1a40): if 0x04 or 0x08
	// is set, a 2-byte ack follows, then (hdr1 >> 4) ack-mask bytes — the same
	// total as the 1/2/4/8 per-bit skips below.  CLIENT DISAGREES: 0x08 also
	// carries the 2-byte ack (the client's ack writer 0x4f60a0 emits 0x08 + ack
	// when its ack window is 9+ behind); this code skips nothing for 0x08.
	if (hdr1 & HDR1_ARSP) { if (o + 2 > size - 4) return; o += 2; }
	if (hdr1 & 0x10)       { if (o + 1 > size - 4) return; o += 1; }
	if (hdr1 & 0x20)       { if (o + 2 > size - 4) return; o += 2; }
	if (hdr1 & 0x40)       { if (o + 4 > size - 4) return; o += 4; }
	if (hdr1 & 0x80)       { if (o + 8 > size - 4) return; o += 8; }

	uint16_t cli_arq = 0;
	bool     has_arq = (hdr0 & HDR0_ARQ) != 0;
	if (has_arq) {
		if (o + 2 > size - 4) return;
		cli_arq = ntohs(*reinterpret_cast<const uint16_t*>(data + o));
		o += 2;
	}

	if (hdr0 & HDR0_FRAGMENT) {
		if (o + 6 > size - 4) return;
		uint16_t fseq   = ntohs(*reinterpret_cast<const uint16_t*>(data + o)); o += 2;
		uint16_t fcurr  = ntohs(*reinterpret_cast<const uint16_t*>(data + o)); o += 2;
		uint16_t ftotal = ntohs(*reinterpret_cast<const uint16_t*>(data + o)); o += 2;

		// Wire order (client parser 0x4f1a40): ARQ → fraginfo → ASQ → opcode.
		// ASQ is only present in the first fragment (client sender 0x4f3570 sets
		// the ASQ flag only on fragment 0).
		// Must consume these bytes before reading the opcode or the opcode is misread.
		if (fcurr == 0 && (hdr0 & HDR0_ASQ)) {
			if (o + 1 > size - 4) return;
			o += 1; // dbASQ_high always present when a4_ASQ is set
			if (has_arq) {
				if (o + 1 > size - 4) return;
				o += 1; // dbASQ_low present only when a1_ARQ is also set
			}
		}

		uint16_t fopcode = 0;
		if (fcurr == 0) {
			if (o + 2 > size - 4) return;
			fopcode = ntohs(*reinterpret_cast<const uint16_t*>(data + o));
			o += 2;
		}

		int fdata_len = static_cast<int>(size - 4) - o;
		if (fdata_len < 0) fdata_len = 0;

		LogNetcode("[TrilogyWorld] rx FRAGMENT fseq={} fcurr={}/{} has_arq={} cli_arq={:04X} opcode={:04X} dlen={} size={}",
		           fseq, fcurr, ftotal, has_arq, cli_arq, fopcode, fdata_len, size);

		// Fragment reassembly — EQNetwork fraginfo: dwSeq/dwCurr/dwTotal (client 0x4f1a40 reads 3 shorts)
		// 's' is the session for this addr/port (passed in from OnRawPacket via m_sessions[key])
		auto& fg = s.frag_groups[fseq];
		if (fcurr == 0) fg.opcode = fopcode;
		fg.total = ftotal;
		if (static_cast<uint16_t>(fg.frags.size()) < ftotal)
			fg.frags.resize(ftotal);
		if (!fg.frags[fcurr].received) {
			fg.frags[fcurr].data.assign(data + o, data + o + fdata_len);
			fg.frags[fcurr].received = true;
			++fg.count;
		}

		if (has_arq) {
			s.cli_arq = cli_arq;
			s.ack_due = true;
		}
		s.last_pkt    = std::time(nullptr);
		s.source_port = port;
		if (s.ack_due) SendAck(addr, port, s);

		if (fg.count == fg.total) {
			std::vector<uint8_t> full;
			full.reserve(fg.count * 512);
			for (auto& fe : fg.frags)
				full.insert(full.end(), fe.data.begin(), fe.data.end());
			uint16_t ropcode = fg.opcode;
			s.frag_groups.erase(fseq);
			LogNetcode("[TrilogyWorld] rx FRAGMENT COMPLETE opcode={:04X} plen={}", ropcode, full.size());
			// hdr1=0: reassembled-fragment dispatch path doesn't carry the
			// original first-fragment hdr1.  Currently only HandleWearChange
			// inspects hdr1 (to filter ARSP-bundled echoes), and WearChange
			// never arrives fragmented, so leaving it 0 is safe.
			OnOpcode(addr, port, s, ropcode, full.data(), static_cast<uint32_t>(full.size()), 0);
		}
		return;
	}

	if (hdr0 & HDR0_ASQ) {
		if (o + 1 > size - 4) return;
		o += 1;
		if (has_arq) {
			if (o + 1 > size - 4) return;
			o += 1;
		}
	}

	// a2_Closing + a6_Closing: EQNetwork graceful-close signal.  The client's own
	// close (0x4f21d0 -> 0x4f3260) is FIN 0x40 | ARQ 0x02 with 0x04 added by 0x4f4280
	// while closing; we answer with the same shape, a2_Closing|a6_Closing|server_ARQ,
	// no ARSP.  On 0x04 the client's 0x4f3d40 marks the peer closed and flushes its
	// queues.  That the client waits for this before proceeding (e.g. sending
	// OP_CHAR_CREATE) is not yet confirmed in the client.
	bool is_close = (hdr0 & 0x04) && (hdr0 & 0x40);
	if (is_close) {
		uint64_t key = SessionKey(addr, port);
		auto it = m_sessions.find(key);
		if (it != m_sessions.end()) {
			LogInfo("[TrilogyWorld] CLIENT sent CLOSE from {}:{} (client-initiated disconnect)", addr, port);
			SendClose(addr, port, it->second);
		}
		return;
	}

	bool seqstart = (hdr0 & HDR0_SEQSTART) != 0;
	uint64_t key = SessionKey(addr, port);
	bool is_new  = (m_sessions.find(key) == m_sessions.end());

	if (is_new && !seqstart)
		return;
	if (is_new) {
		m_sessions[key] = Session{};
	} else if (seqstart) {
		Session& existing = m_sessions[key];

		// A new session, or the client resending its opener?  v29c resends the
		// SEQSTART packet until it has processed our answer.  Treating each resend
		// as a reconnect wiped sack_init/gsq/arq, so every ACK went out as SEQ=1
		// with a fresh server ARQ and only the first could ever be accepted —
		// the zone-side bug fixed in #73, which world shared.  It also set
		// returning_from_zone on a first login, because HandleLoginInfo had
		// already filled account_id by the time the resend arrived.
		//
		// The tell is the #54 one: the same client ARQ arriving twice.  A genuine
		// reconnect carries a new random ARQ.  World sessions, unlike zone ones,
		// outlive the trip into a zone and the client comes back on the same
		// address and port, so the resend must also be recent — resends come
		// seconds apart, a return from a zone never does.
		const bool opener_retransmit =
			has_arq &&
			existing.have_last_rx_arq &&
			existing.last_rx_arq == cli_arq &&
			std::time(nullptr) - existing.last_pkt <= 10;

		if (opener_retransmit) {
			// Leave everything alone.  The dedup below sees the repeated ARQ,
			// skips the handler and ACKs off the still-advancing gsq.
			LogInfo("[TrilogyWorld] SEQSTART retransmit arq={:04X} from {}:{} — same opener, "
			        "keeping session (no reset)", cli_arq, addr, port);
		} else {
			// Client reconnected with SEQSTART on an existing session (e.g. after the close handshake).
			// Reset transport state but preserve auth fields so CharCreate can still identify the account.
			LogInfo("[TrilogyWorld] Session restarted from {}:{} has_arq={} cli_arq={:04X} "
			        "prev_arq={:04X} had_prev={} account_id=[{}]",
			        addr, port, has_arq ? 1 : 0, cli_arq, existing.last_rx_arq,
			        existing.have_last_rx_arq ? 1 : 0, existing.account_id);
			if (existing.account_id != 0)
				existing.returning_from_zone = true;
			existing.sack_init = false;
			existing.seq_sent  = false;
			existing.gsq       = 0;
			existing.arq       = 0;
			existing.asq_hi    = 1;
			existing.asq_lo    = 0;
			existing.ack_due   = false;
			existing.last_rx_arq      = 0;
			existing.have_last_rx_arq = false;
			existing.frag_groups.clear();
		}
	}

	Session& session      = m_sessions[key];
	session.last_pkt      = std::time(nullptr);
	session.source_port   = port;

	if (has_arq) {
		session.cli_arq = cli_arq;
		session.ack_due = true;
	}

	int remaining = size - o - 4;
	if (remaining <= 0) {
		LogNetcode("[TrilogyWorld] rx keep-alive/ack-only hdr0={:02X} has_arq={} cli_arq={:04X} size={} o={} pending={}",
		           hdr0, has_arq, cli_arq, size, o, session.pending_zone_entry);
		if (session.ack_due)
			SendAck(addr, port, session);
		if (session.pending_zone_entry) {
			LogInfo("[TrilogyWorld] Keepalive with pending zone [{}] — checking boot status", session.pending_zone_id);
		}
		CheckPendingZoneEntry(addr, port, session);
		return;
	}

	if (o + 2 > size - 4) return;
	uint16_t opcode = ntohs(*reinterpret_cast<const uint16_t*>(data + o));
	o += 2;

	const uint8_t* payload = data + o;
	uint32_t       plen    = static_cast<uint32_t>(size - o - 4);

	LogNetcode("[TrilogyWorld] hdr0={:02X} hdr1={:02X} has_arq={} cli_arq={:04X} opcode={:04X} size={}",
	           hdr0, hdr1, has_arq, cli_arq, opcode, size);

	// ARQ retransmit: a resend carries the same arq and must not run the handler
	// again (a second EnterWorld, CharCreate or DeleteCharacter).  It still needs
	// its ACK — the missing ACK is why the client resent.  Equality only, so the
	// 16-bit wrap needs no special case; unreliable packets are never deduped.
	// Same logic as the zone (#54).
	if (has_arq) {
		if (session.have_last_rx_arq && session.last_rx_arq == cli_arq) {
			if (session.ack_due) SendAck(addr, port, session);
			LogInfo("[TrilogyWorld] rx DUPLICATE arq={:04X} opcode={:04X} plen={} from {}:{} — "
			        "retransmit of a packet already dispatched; skipping handler",
			        cli_arq, opcode, plen, addr, port);
			return;
		}
		session.last_rx_arq      = cli_arq;
		session.have_last_rx_arq = true;
	}

	OnOpcode(addr, port, session, opcode, payload, plen, hdr1);
	CheckPendingZoneEntry(addr, port, session);
}

// ============================================================
// Opcode dispatch
// ============================================================

void TrilogyWorldServer::OnOpcode(const std::string& addr, int port, Session& s,
                                   uint16_t opcode, const uint8_t* payload, uint32_t plen,
                                   uint8_t hdr1)
{
	LogNetcode("[TrilogyWorld] rx opcode 0x{:04X} plen={} from {}:{}", opcode, plen, addr, port);

	// Temporary diagnostic: log every inbound opcode at char-select as LogInfo
	// so we can see what the client actually sends during single-char auto-
	// select (currently missing weapon render). Remove once root cause is
	// understood. Skip GuildsList (huge, well-known) and CharCreate (huge).
	if (opcode != OP_GUILDS_LIST && opcode != OP_CHAR_CREATE) {
		LogInfo("[TrilogyWorld] RX opcode=0x{:04X} plen={} hdr1=0x{:02X} account_id=[{}] from {}:{}",
		        opcode, plen, hdr1, s.account_id, addr, port);
	}

	switch (opcode) {
	case WS_SEND_LOGIN_INFO:
		HandleLoginInfo(addr, port, s, payload, plen);
		break;
	case OP_ENTERWORLD:
		HandleEnterWorld(addr, port, s, payload, plen);
		break;
	case OP_GUILDS_LIST:
		// Client requests guilds on char-select load — without a reply the
		// uint16 GuildID in Spawn_Struct never resolves to a tag string and no
		// guild banner is rendered above the entity.  The client's 0x2192
		// handler (0x496743) skips a 4-byte head and reads (size-4)/60 entries,
		// capped at 512, so we reply with the full 30724-byte GuildsList_Struct
		// (4-byte head + 512 entries).  See SendGuildsList below.
		SendGuildsList(addr, port, s);
		break;
	case OP_NAME_APPROVAL:
		HandleNameApproval(addr, port, s, payload, plen);
		break;
	case OP_CHAR_CREATE:
		HandleCharCreate(addr, port, s, payload, plen);
		break;
	case OP_DELETE_CHARACTER:
		HandleDeleteCharacter(addr, port, s, payload, plen);
		break;
	case WS_OP_WEAR_CHANGE:
		HandleWearChange(addr, port, s, payload, plen, hdr1);
		break;
	case OP_WORLD_LOGOUT: // 0x2320 — client clicked "Quit" at char select
		HandleWorldLogout(addr, port, s);
		break;
	case OP_FORCE_LOGOUT:
		// 0xd920 MSG_LOGOUT_PLAYER, client -> world.  v29c emits this from
		// 0x4da92b at the tail of its ZoneUnavailable teardown, right after it
		// destroys the player object — i.e. it is the client telling us it has
		// given up on the zone it was promised.  Treat it exactly like a Quit at
		// char select: mark the CLE offline, close the transport, and clear the
		// session's auth so the retry burst v29c fires afterwards is treated as a
		// fresh connection rather than a returning_from_zone shortcut.
		LogInfo("[TrilogyWorld] OP_ForceLogOut (0xd920) from {}:{} char [{}] — client abandoned its zone entry",
		        addr, port, s.char_name);
		HandleWorldLogout(addr, port, s);
		break;
	case 0xa980: // CLIENT DISAGREES: eqgame.exe never sends 0x80a9/0xab00/0xac00/0xad00 (no such constant); still echoed back
	case 0x00ab:
	case 0x00ac:
	case 0x00ad:
		SendApp(addr, port, s, opcode, nullptr, 0);
		break;
	default:
		if (s.ack_due)
			SendAck(addr, port, s);
		break;
	}
}

// ============================================================
// WS_SEND_LOGIN_INFO (0x5818): parse session_id\0key\0
// ============================================================

void TrilogyWorldServer::HandleLoginInfo(const std::string& addr, int port, Session& s,
                                          const uint8_t* payload, uint32_t plen)
{
	if (plen < 4) {
		if (s.ack_due) SendAck(addr, port, s);
		return;
	}

	// Retransmit guard: if the client is already authenticated this session,
	// just ACK — re-running the full handler would send CharSelect again and
	// confuse the client's state machine.
	// Exception: if the client reconnected with SEQSTART after camping (returning_from_zone),
	// allow the full re-auth so it lands on the character select screen.
	if (s.account_id != 0 && !s.returning_from_zone) {
		if (s.ack_due) SendAck(addr, port, s);
		return;
	}
	s.returning_from_zone = false;

	// Payload: session_id\0key\0  (plaintext, NOT DES-encrypted)
	const char* sid = reinterpret_cast<const char*>(payload);
	// Find null terminator within plen bytes
	size_t sid_len = 0;
	while (sid_len < plen && sid[sid_len] != '\0') ++sid_len;
	if (sid_len >= plen) {
		LogInfo("[TrilogyWorld] LoginInfo: session_id missing null terminator");
		SendAck(addr, port, s);
		return;
	}

	const char* key_str = sid + sid_len + 1;
	// The key might not be null-terminated within plen; cap it.
	uint32_t remaining = plen - static_cast<uint32_t>(sid_len + 1);
	char key[16] = {};
	strncpy(key, key_str, std::min((uint32_t)15u, remaining));

	// Parse account_id from "ls#N" or "LS#N"
	uint32_t account_id = 0;
	if ((sid[0] == 'l' || sid[0] == 'L') &&
	    (sid[1] == 's' || sid[1] == 'S') &&
	    sid[2] == '#') {
		account_id = static_cast<uint32_t>(strtoul(sid + 3, nullptr, 10));
	}

	LogInfo("[TrilogyWorld] Login | session_id [{}] account_id [{}] from {}:{}",
	        sid, account_id, addr, port);

	// Post-Quit cooldown: v29c re-opens a fresh UDP socket and re-sends LoginInfo
	// within milliseconds of receiving our OP_WorldLogout close handshake, reusing
	// its cached LS session key.  Since ClientList::CheckAuth keys on (LSID, key)
	// and ignores online status, accepting the re-auth would re-push CharSelect
	// and produce the observed loop.  Refuse the re-auth ONLY when the incoming
	// key matches the OLD key we recorded at logout — a fresh key pushed by the
	// LS for a legitimate user-driven re-entry uses a different key string and is
	// allowed through immediately.
	constexpr std::time_t kLogoutCooldownSecs = 30;
	{
		const std::time_t now = std::time(nullptr);
		// Opportunistically reap stale entries so the map cannot grow unbounded.
		for (auto it = m_recent_logouts.begin(); it != m_recent_logouts.end(); ) {
			if (now - it->second.when > kLogoutCooldownSecs)
				it = m_recent_logouts.erase(it);
			else
				++it;
		}
		auto it = m_recent_logouts.find(account_id);
		if (it != m_recent_logouts.end() &&
		    now - it->second.when <= kLogoutCooldownSecs &&
		    !it->second.old_key.empty() &&
		    it->second.old_key == key) {
			LogInfo("[TrilogyWorld] LoginInfo with same cached key within {}s of OP_WorldLogout for ls_id [{}] from {}:{} — refusing re-auth (breaking Quit-at-CharSelect loop)",
			        kLogoutCooldownSecs, account_id, addr, port);
			SendClose(addr, port, s);
			return;
		}
	}

	ClientListEntry* cle = client_list.CheckAuth(account_id, key);
	if (!cle) {
		LogInfo("[TrilogyWorld] Auth failed for account_id [{}] from {}:{}", account_id, addr, port);
		SendAck(addr, port, s);
		return;
	}

	// Account gates the normal path applies and this one did not.  The Trilogy
	// login server hands world a key without ever running UsertoWorld
	// (login_server.cpp ProcessUsertoWorldReq: locked server, banned -2,
	// suspended -1), and world's own BannedIPs check lives in main.cpp's
	// stream-identify loop, which a raw Trilogy datagram never reaches.  So a
	// banned or suspended account, or a banned IP, could play through v29c.
	// GetAccountStatus also lifts an expired suspension, as it does elsewhere.
	{
		const uint32_t gate_account_id = (cle->AccountID() > 0) ? cle->AccountID() : account_id;
		const int16    status          = database.GetAccountStatus(gate_account_id);
		const char*    refused         = nullptr;

		if (RuleB(World, UseBannedIPsTable) && database.CheckBannedIPs(addr)) {
			refused = "banned IP";
		} else if (status < 0) {
			refused = "account banned or suspended";
		} else if (WorldConfig::get()->Locked &&
		           status < RuleI(GM, MinStatusToBypassLockedServer)) {
			refused = "server locked";
		}

		if (refused) {
			LogInfo("[TrilogyWorld] Login REFUSED | account_id [{}] status [{}] from {}:{} reason [{}]",
			        gate_account_id, status, addr, port, refused);
			SendClose(addr, port, s);
			return;
		}
	}

	uint32_t eqemu_account_id = cle->AccountID();
	s.account_id = (eqemu_account_id > 0) ? eqemu_account_id : account_id;
	strncpy(s.account_name, cle->AccountName(), sizeof(s.account_name) - 1);
	s.cle = cle;
	cle->SetOnline(CLE_Status::CharSelect);

	LogInfo("[TrilogyWorld] Auth success | account [{}] ls_id [{}] eqemu_id [{}] session_account_id [{}] from {}:{}",
	        s.account_name, account_id, eqemu_account_id, s.account_id, addr, port);

	// account_ip: record the address this account logged in from, as
	// world/client.cpp does at the same point (L513 / L599).  v29c also comes
	// through here on every zone line, so `count` grows faster than on a modern
	// client; `lastused` and the address list are what matter.
	database.LoginIP(s.account_id, addr);

	// Reply order (server-side choice):
	//   SendLoginApproved() -> SendEnterWorld() -> SendExpansionInfo() -> SendCharInfo()
	// The client only needs 0x1007 to leave its login wait (0x4e013c); the
	// EnterWorld ack is dropped (no 0x8001 handler), 0xd821 and 0x4720 are
	// handled by the dispatcher 0x496743.
	SendLoginApproved(addr, port, s);
	SendEnterWorldAck(addr, port, s);
	SendExpansionInfo(addr, port, s);
	SendCharSelect(addr, port, s);
}

// ============================================================
// WS_SEND_LOGIN_APPROVED (0x0710): 1-byte 0x00
// ============================================================

void TrilogyWorldServer::SendLoginApproved(const std::string& addr, int port, Session& s)
{
	uint8_t payload[1] = { 0 };
	SendApp(addr, port, s, WS_SEND_LOGIN_APPROVED, payload, 1);
}

// ============================================================
// WS_SEND_ENTERWORLD_ACK (0x0180): 1-byte 0x00
// ============================================================

void TrilogyWorldServer::SendEnterWorldAck(const std::string& addr, int port, Session& s)
{
	uint8_t payload[1] = { 0 };
	SendApp(addr, port, s, WS_SEND_ENTERWORLD_ACK, payload, 1);
}

// ============================================================
// WS_SEND_EXPANSION_INFO (0xd821): 4-byte expansion flags
// ============================================================

void TrilogyWorldServer::SendExpansionInfo(const std::string& addr, int port, Session& s)
{
	// Bit 0 = Kunark, Bit 1 = Velious. Send both enabled.
	uint8_t payload[4] = { 0x03, 0x00, 0x00, 0x00 };
	SendApp(addr, port, s, WS_SEND_EXPANSION_INFO, payload, 4);
}

// ============================================================
// OP_WearChange (0x9220): char-select weapon REPORT — never answer it
//
// These are not requests.  Selecting a character runs 0x4d3940, which reads
// CharacterSelect_Struct::primary_model/secondary_model, attaches "IT<n>" to
// the paperdoll through 0x40b6e0, and 0x40b6e0 tells the server about every
// weapon it puts on the player actor: wear_slot 7/8, slot_graphic = (int8)n.
// sub_op and flag are never written there (stack garbage).  sub_op 32767 is
// a separate "selection changed" notice.
//
// We used to answer them (an old server-side design, with 0x01010101 markers in
// the model fields so the report carried the char index).  Every answer was
// attached and reported again, and a model number in 1..roster was read as
// another char's index — the ~1 s weapon delay, other characters' weapons on
// the paperdoll, and the missing offhand (dropped by the old ARSP filter).
// ============================================================

void TrilogyWorldServer::HandleWearChange(const std::string& addr, int port, Session& s,
                                           const uint8_t* payload, uint32_t plen,
                                           uint8_t hdr1)
{
	using TrilWC = Trilogy::structs::WearChange_Struct;
	if (plen < sizeof(TrilWC)) {
		LogInfo("[TrilogyWorld] WearChange RX undersized plen={} from {}:{}", plen, addr, port);
		if (s.ack_due) SendAck(addr, port, s);
		return;
	}

	const auto* rpt = reinterpret_cast<const TrilWC*>(payload);

	// slot_graphic is the model the client just attached (the low byte of N
	// in "IT<n>"); it should match the primary/secondary model logged by
	// SendCharSelect for the selected character.
	LogInfo("[TrilogyWorld] WearChange report hdr1=0x{:02X} wear_slot={} slot_graphic={} sub_op={} "
	        "from {}:{} (no reply)",
	        hdr1, static_cast<int>(rpt->wear_slot_id), static_cast<int>(rpt->slot_graphic),
	        static_cast<int>(rpt->sub_op), addr, port);

	if (s.ack_due) SendAck(addr, port, s);
}

// ============================================================
// Send character select (opcode 0x4720)
// ============================================================

void TrilogyWorldServer::SendCharSelect(const std::string& addr, int port, Session& s)
{
	Trilogy::structs::CharacterSelect_Struct cs{};
	memset(&cs, 0, sizeof(cs));

	// Initialize all 10 slots to "<none>" before filling real characters.  The
	// Trilogy client strcmp's each name against "<none>" (string 0x5454f0; e.g. the
	// char-select code at 0x4307fc / 0x430831) to decide whether a slot shows a character
	// or a "Create new Character" button. An empty string ("") leaves the slot visually blank.
	for (int i = 0; i < 10; ++i) {
		strncpy(cs.name[i], "<none>", sizeof(cs.name[i]) - 1);
	}

	auto query = fmt::format(
		"SELECT cd.`id`, cd.`name`, cd.`level`, cd.`class`, cd.`race`, cd.`gender`, cd.`face`,"
		" COALESCE(z.`short_name`, '') "
		"FROM `character_data` cd "
		"LEFT JOIN `zone` z ON z.`zoneidnumber` = cd.`zone_id` "
		"WHERE cd.`account_id` = {} AND (cd.`deleted_at` IS NULL OR cd.`deleted_at` = '0000-00-00 00:00:00') "
		"ORDER BY cd.`name` LIMIT 10",
		s.account_id
	);

	auto results = database.QueryDatabase(query);

	LogInfo("[TrilogyWorld] SendCharSelect | account_id [{}] rows [{}]", s.account_id, results.RowCount());

	if (results.RowCount() == 0) {
		auto diag = database.QueryDatabase(fmt::format(
			"SELECT COUNT(*) AS total,"
			" COALESCE(SUM(deleted_at IS NOT NULL AND deleted_at != '0000-00-00 00:00:00'), 0) AS hard_deleted"
			" FROM `character_data` WHERE `account_id` = {}",
			s.account_id
		));
		if (diag.RowCount() > 0) {
			auto dr = diag.begin();
			LogInfo("[TrilogyWorld] SendCharSelect | account_id [{}] total_chars_in_db [{}] hard_deleted [{}]"
			        " — if total=0 the account_id does not match character_data (check lsaccount_id/ls_id linkage)",
			        s.account_id, dr[0], dr[1]);
		}
	}

	int slot = 0;
	for (auto row = results.begin(); row != results.end() && slot < 10; ++row, ++slot) {
		uint32_t char_id = static_cast<uint32_t>(Strings::ToInt(row[0]));
		strncpy(cs.name[slot],  row[1], sizeof(cs.name[slot]) - 1);
		cs.level[slot]  = static_cast<int8_t>(Strings::ToInt(row[2]));
		cs.class_[slot] = static_cast<int8_t>(Strings::ToInt(row[3]));
		cs.race[slot]   = static_cast<int16_t>(Strings::ToInt(row[4]));
		cs.gender[slot] = static_cast<int8_t>(Strings::ToInt(row[5]));
		cs.face[slot]   = static_cast<int8_t>(Strings::ToInt(row[6]));
		strncpy(cs.zone[slot],  row[7], sizeof(cs.zone[slot]) - 1);

		// Populate armor appearance and colors for the paperdoll.
		// Slot mapping (server inventory slotid → equip[] index).  The client applies
		// equip[s] as wear slot s on the paperdoll (0x4d2fb6: slot 0 via 0x407334,
		// 1..8 via 0x40798e); the slotid side is our DB layout:
		//   2=head→0, 17=chest→1, 7=arms→2, 10=wrist→3, 12=hands→4, 18=legs→5, 19=feet→6
		//   13=primary→7, 14=secondary→8
		// equip[0..6] = armor material (0=none,1=leather,2=chain,3=plate,4=monk straps).
		// equip[7..8] = weapon model number: the digits in items.idfile (e.g. "IT63" → 63),
		// same source the in-zone OP_WearChange path uses (Mob::GetEquipmentMaterial).
		// items.material is 0 for weapons so it can't be used there.
		// i.id / i.itemtype feed Trilogy::WeaponModels::Resolve (the weapon
		// model v29c can show, same as the in-zone spawn and WearChange paths).
		Trilogy::WeaponModels::EnsureLoaded(content_db);
		auto eq = database.QueryDatabase(fmt::format(
			"SELECT inv.`slotid`, i.`material`, i.`idfile`, i.`color`, i.`id`, i.`itemtype` "
			"FROM `inventory` inv "
			"JOIN `items` i ON i.`id` = inv.`itemid` "
			"WHERE inv.`charid` = {} AND inv.`slotid` IN (2,7,10,12,13,14,17,18,19)",
			char_id));

		// Per-material-slot dye color from character_material (the same table
		// Mob::GetEquipmentColor reads via PlayerProfile.item_tint). inventory.color
		// is the legacy dye column with no alpha; the v29c client only renders a tint
		// when the alpha byte (which we map from use_tint) is non-zero, so we have to
		// read from character_material to recover use_tint.
		uint32_t tint_color[7] = {0};
		auto cm = database.QueryDatabase(fmt::format(
			"SELECT `slot`, `red`, `green`, `blue`, `use_tint` "
			"FROM `character_material` WHERE `id` = {}", char_id));
		for (auto crow = cm.begin(); crow != cm.end(); ++crow) {
			int mslot = Strings::ToInt(crow[0]);
			if (mslot < 0 || mslot > 6) continue;
			uint32_t r  = static_cast<uint32_t>(Strings::ToInt(crow[1])) & 0xFFu;
			uint32_t g  = static_cast<uint32_t>(Strings::ToInt(crow[2])) & 0xFFu;
			uint32_t b  = static_cast<uint32_t>(Strings::ToInt(crow[3])) & 0xFFu;
			uint32_t ut = static_cast<uint32_t>(Strings::ToInt(crow[4])) & 0xFFu;
			if (ut) tint_color[mslot] = (ut << 24) | (r << 16) | (g << 8) | b;
		}

		for (auto erow = eq.begin(); erow != eq.end(); ++erow) {
			int         slotid    = Strings::ToInt(erow[0]);
			uint8_t     mat       = static_cast<uint8_t>(Strings::ToInt(erow[1]));
			const char* idfile    = erow[2] ? erow[2] : "";
			uint32_t    item_clr  = static_cast<uint32_t>(Strings::ToUnsignedInt(erow[3]));

			int eqidx = -1;
			switch (slotid) {
				case 2:  eqidx = 0; break; // head
				case 17: eqidx = 1; break; // chest
				case 7:  eqidx = 2; break; // arms
				case 10: eqidx = 3; break; // wrist
				case 12: eqidx = 4; break; // hands
				case 18: eqidx = 5; break; // legs
				case 19: eqidx = 6; break; // feet
				case 13: eqidx = 7; break; // primary weapon
				case 14: eqidx = 8; break; // secondary/offhand
			}
			if (eqidx < 0) continue;

			// Weapon model: parse the digits after "IT" in idfile.
			// The client draws the paperdoll's weapons from primary_model[] /
			// secondary_model[] (see the struct); equip[7..8] keeps the same
			// number for completeness.
			if (eqidx >= 7) {
				uint32_t model = 0;
				if (strlen(idfile) > 2 && Strings::IsNumber(idfile + 2)) {
					model = Strings::ToUnsignedInt(idfile + 2);
				}
				const uint32_t item_id   = erow[4] ? Strings::ToUnsignedInt(erow[4]) : 0;
				const int      item_type = erow[5] ? Strings::ToInt(erow[5]) : -1;
				const uint8_t  graphic   = Trilogy::WeaponModels::Resolve(model, item_id, item_type);
				cs.equip[slot][eqidx] = static_cast<int8_t>(graphic);
				if (eqidx == 7)
					cs.primary_model[slot]   = graphic;
				else
					cs.secondary_model[slot] = graphic;
			} else {
				cs.equip[slot][eqidx] = static_cast<int8_t>(mat);
			}

			// Color: prefer the character's saved dye (character_material); fall
			// back to the item's base color. NormalizeTintColor strips the
			// legacy 0xFF000000 sentinel that most leather/chain items carry —
			// modern EQEmu code ignores that via PP.item_tint.UseTint, but v29c
			// has no such flag and would render the piece pitch-black. Any real
			// RGB dye gets alpha=FF re-armed so the tint actually applies.
			uint32_t clr = (eqidx <= 6) ? tint_color[eqidx] : 0;
			if (clr == 0 && item_clr != 0) {
				clr = Trilogy::NormalizeTintColor(item_clr);
			}
			cs.cs_colors[slot][eqidx] = clr;
		}
	}

	// A 1-char roster never runs the client's select-character routine, so
	// its paperdoll got armor but no weapons.  An invisible phantom in slot 1
	// (name=<none>, level/class/race set) makes the roster count as 2+ and
	// the routine fires.  It runs for the phantom too, and the last run
	// paints the one paperdoll on screen, so the phantom carries slot 0's
	// weapons — otherwise it would empty the hands slot 0 just filled.
	if (slot == 1) {
		LogInfo("[TrilogyWorld] SendCharSelect | invisible phantom in slot 1 "
		        "(weapons mirrored from slot 0) to {}:{}", addr, port);
		cs.level[1]  = 1;
		cs.class_[1] = 1;
		cs.race[1]   = 1;
		cs.gender[1] = 0;
		cs.face[1]   = 0;
		cs.primary_model[1]   = cs.primary_model[0];
		cs.secondary_model[1] = cs.secondary_model[0];
	}

	for (int i = 0; i < slot; ++i) {
		LogInfo("[TrilogyWorld] SendCharSelect | slot [{}] [{}] primary_model [{}] secondary_model [{}]",
		        i, cs.name[i], cs.primary_model[i], cs.secondary_model[i]);
	}

	SendApp(addr, port, s, WS_SEND_CHAR_INFO,
	        reinterpret_cast<const uint8_t*>(&cs), sizeof(cs));
}

// ============================================================
// OP_ENTERWORLD (0x0180): route client to zone server
// ============================================================

void TrilogyWorldServer::HandleEnterWorld(const std::string& addr, int port, Session& s,
                                           const uint8_t* payload, uint32_t plen)
{
	if (plen < 1 || s.account_id == 0) {
		SendAck(addr, port, s);
		return;
	}

	// Retransmit guard: if a zone entry is already pending, the client is just
	// retransmitting OP_ENTERWORLD while waiting.  Re-running the handler would
	// reset pending_zone_time (restarting the 60 s timeout) and call
	// TriggerBootup a second time.
	if (s.pending_zone_entry) {
		if (s.ack_due) SendAck(addr, port, s);
		return;
	}

	// Parse character name (30-byte null-terminated string)
	char char_name[31] = {};
	strncpy(char_name, reinterpret_cast<const char*>(payload), std::min(30u, plen));
	char_name[30] = '\0';

	LogInfo("[TrilogyWorld] EnterWorld | account [{}] char [{}] from {}:{}",
	        s.account_name, char_name, addr, port);

	// Look up character's zone
	auto query = fmt::format(
		"SELECT `id`, `zone_id` FROM `character_data` "
		"WHERE `name` = '{}' AND `account_id` = {} AND (deleted_at IS NULL OR deleted_at = '0000-00-00 00:00:00') LIMIT 1",
		Strings::Escape(char_name), s.account_id
	);

	auto results = database.QueryDatabase(query);
	if (results.RowCount() == 0) {
		LogInfo("[TrilogyWorld] EnterWorld: character [{}] not found", char_name);
		if (s.ack_due) SendAck(addr, port, s);
		SendZoneUnavailable(addr, port, s, "character not found");
		return;
	}

	auto row    = results.begin();
	uint32_t char_id = static_cast<uint32_t>(Strings::ToInt(row[0]));
	uint32_t zone_id = static_cast<uint32_t>(Strings::ToInt(row[1]));

	// A character saved in a zone that no longer exists (a removed or renumbered
	// zone row) goes to the Arena, as in world/client.cpp ~L962.  Otherwise the
	// boot below fails and the character can never enter the world.  Unlike the
	// stock code, zone_id is updated too, so this login goes to the Arena rather
	// than to the zone that could not be found.
	if (!zone_id || !ZoneName(zone_id)) {
		const uint32_t arena = ZoneID("arena");
		LogInfo("[TrilogyWorld] EnterWorld | char [{}] zone [{}] not found — moving to Arena [{}]",
		        char_name, zone_id, arena);
		database.MoveCharacterToZone(char_id, arena);
		zone_id = arena;
	}

	// Same two gates world/client.cpp applies at EnterWorld (L829 and L1494):
	// an account banned or suspended since it logged in, and a GM-locked zone.
	{
		const int16 status = database.GetAccountStatus(s.account_id);
		if (status < 0) {
			LogInfo("[TrilogyWorld] EnterWorld REFUSED | account [{}] status [{}] — banned or suspended",
			        s.account_name, status);
			if (s.ack_due) SendAck(addr, port, s);
			SendZoneUnavailable(addr, port, s, "account banned or suspended");
			return;
		}
		if (status < 80 && zoneserver_list.IsZoneLocked(zone_id)) {
			LogInfo("[TrilogyWorld] EnterWorld REFUSED | char [{}] zone [{}] is locked", char_name, zone_id);
			if (s.ack_due) SendAck(addr, port, s);
			SendZoneUnavailable(addr, port, s, "zone locked");
			return;
		}
	}

	strncpy(s.char_name, char_name, sizeof(s.char_name) - 1);
	s.char_id = char_id;
	s.zone_id = zone_id;

	// account.charname = the character this account is playing (world/client.cpp
	// ~L1506).  Never written on this path, so it stayed on whatever a modern
	// client last logged in with.
	database.UpdateLiveChar(char_name, s.account_id);

	// Fresh login or zone change?  EnterWorld comes from BOTH: v29c crosses a
	// zone line by reconnecting to world on a new port and running
	// Login → CharSelect → EnterWorld again (see m_recent_zone_transfers).  A
	// zone-to-zone world approved for this character in the last minute means
	// this is the `is_player_zoning` arm of world/client.cpp ~L978; anything
	// else is a fresh login.
	bool is_zoning = false;
	{
		auto zt = m_recent_zone_transfers.find(char_name);
		if (zt != m_recent_zone_transfers.end()) {
			is_zoning = (std::time(nullptr) - zt->second <= kZoneTransferWindowSecs);
			m_recent_zone_transfers.erase(zt);
		}
	}

	if (!is_zoning) {
		// Fresh login only:
		//   - a group_id row that outlived a crash, timeout or kick is dropped,
		//     so HandleZoneInComplete does not restore a group the character left.
		//     Doing this on a zone change drops the player's group — bots
		//     included — at every zone line;
		//   - lfp/lfg are cleared and firstlogon is set to 1, which CompleteConnect
		//     reads to fire EVENT_CONNECT, the WENT_ONLINE event and the guild
		//     online flag.  The zone clears it again once CompleteConnect has run.
		GroupIdRepository::DeleteWhere(
			database,
			fmt::format(
				"`character_id` = {} AND `name` = '{}'",
				char_id,
				Strings::Escape(char_name)
			)
		);
		database.SetLoginFlags(char_id, false, false, 1);
	}
	LogInfo("[TrilogyWorld] EnterWorld | char [{}] is_zoning={}", char_name, is_zoning ? 1 : 0);

	// Server MOTD.  The client buffers this and only prints it once it has
	// finished entering the zone, so it has to go out before the redirect —
	// see SendServerMOTD for the client-side handler that requires this.
	SendServerMOTD(addr, port, s);

	// Find or boot the zone
	ZoneServer* zs = zoneserver_list.FindByZoneID(zone_id);
	if (!zs) {
		LogInfo("[TrilogyWorld] Zone [{}] not running, triggering bootup", zone_id);
		uint32_t boot_id = zoneserver_list.TriggerBootup(zone_id, 0);
		if (boot_id == 0) {
			LogInfo("[TrilogyWorld] No zone server available for zone [{}]", zone_id);
			// TriggerBootup returned nothing -> SendZoneUnavail.  Without it the
			// client sits on the connecting screen until the user kills the process
			// (0x8005 is what makes its connect state machine at 0x4da6ea give up).
			if (s.ack_due) SendAck(addr, port, s);
			SendZoneUnavailable(addr, port, s, "no zone server available");
			return;
		}
		// Zone boot was triggered — defer until it finishes registering.
		// FindByZoneID returns null immediately after TriggerBootup (race),
		// so always set pending here and let Tick() poll for readiness.
		LogInfo("[TrilogyWorld] Zone [{}] boot triggered — deferring ZoneServerInfo for {}:{}",
		        zone_id, addr, port);
		s.pending_zone_entry = true;
		s.pending_zone_id    = zone_id;
		s.pending_zone_time  = std::time(nullptr);
		if (s.ack_due) SendAck(addr, port, s);
		return;
	}

	if (zs->IsBootingUp()) {
		LogInfo("[TrilogyWorld] Zone [{}] is still booting — deferring ZoneServerInfo for {}:{}",
		        zone_id, addr, port);
		s.pending_zone_entry = true;
		s.pending_zone_id    = zone_id;
		s.pending_zone_time  = std::time(nullptr);
		if (s.ack_due) SendAck(addr, port, s);
		return;
	}

	SendZoneServerInfo(addr, port, s, zs);
}

// ============================================================
// OP_DeleteCharacter (0x5a20): delete a character from char-select.
//
// Wire payload: null-terminated character name, at most 30 bytes (client
// 0x4d2f41 sends strlen+1 bytes of the selected 30-byte char-select name, same
// as OP_ENTERWORLD). Mirrors the EQEmu world handler (Client::HandleDeleteCharacterPacket):
//   1. Verify the character belongs to this session's account.
//   2. Call database.DeleteCharacter(name) — honors RuleB(Character, SoftDeletes)
//      (sets deleted_at + renames to "<name>-deleted-<unix_ts>").
//   3. Re-send CharacterSelect so the slot updates to "<none>".
// ============================================================

void TrilogyWorldServer::HandleDeleteCharacter(const std::string& addr, int port, Session& s,
                                                const uint8_t* payload, uint32_t plen)
{
	if (plen < 1 || s.account_id == 0) {
		if (s.ack_due) SendAck(addr, port, s);
		return;
	}

	char char_name[31] = {};
	strncpy(char_name, reinterpret_cast<const char*>(payload), std::min(30u, plen));
	char_name[30] = '\0';

	if (char_name[0] == '\0') {
		if (s.ack_due) SendAck(addr, port, s);
		return;
	}

	// Ownership check: only allow deletion of characters on this account.
	const uint32_t owner_id = database.GetAccountIDByChar(char_name);
	if (owner_id != s.account_id) {
		LogInfo("[TrilogyWorld] DeleteCharacter REJECTED | account [{}] id [{}] tried to delete [{}] (owned by account_id [{}]) from {}:{}",
		        s.account_name, s.account_id, char_name, owner_id, addr, port);
		// The client locked its screen when it asked (0x4d2f41) and only a new
		// character list unlocks it (0x4923c8).
		SendCharSelect(addr, port, s);
		return;
	}

	LogInfo("[TrilogyWorld] DeleteCharacter | account [{}] id [{}] deleting [{}] from {}:{}",
	        s.account_name, s.account_id, char_name, addr, port);

	database.DeleteCharacter(char_name);

	// Refresh the character select screen so the deleted slot shows "<none>".
	SendCharSelect(addr, port, s);
}

// ============================================================
// Send OP_ServerMOTD (0xdd21) — the server Message Of The Day.
//
// Wire payload: the raw MOTD text plus its terminating null (size =
// strlen + 1).  An empty MOTD is sent as a single 0x00 byte.  This mirrors
// EQEmu's own world OP_MOTD send in world/client.cpp, so Trilogy clients get
// the same text — and the
// same rule-then-variable precedence — as every other client.
//
// v29c handling, from eqgame.exe (handler at 0x49fb3f):
//     buf[size - 1] = 0;
//     if (pending_motd[0] == '~')  strcpy(pending_motd, buf);
//     else                         pending_motd[0] = 0;
//     strcpy(last_motd, pending_motd);
// `pending_motd` is the 512-byte global at 0x6b7128, seeded with "~" at
// client startup (0x4c3250 / 0x4d3083).  The zone-entry routine at 0x4d5d0f
// — the one that prints "Welcome to EverQuest!" / "You have entered %s." —
// then prints "MESSAGE OF THE DAY: <text>" at chat colour 15 and zeroes the
// buffer (0x4d62b4).
//
// Two consequences drive where this is called from:
//   * it must reach the client BEFORE it enters a zone.  The print site has
//     already run by the time an in-zone send would land, so this goes out at
//     EnterWorld.
//   * the '~' sentinel means the client consumes a MOTD only once per
//     process, so it shows on the first zone-in and not on every zone change.
//     Re-sending on a later EnterWorld is harmless (it just clears the
//     already-empty pending buffer).
//
// Capped at 500 bytes to stay inside the client's 512-byte buffer (the
// handler strcpy's into 0x6b7128, and the next buffer, last_motd, is 0x6b7328).
// ============================================================

void TrilogyWorldServer::SendServerMOTD(const std::string& addr, int port, Session& s)
{
	static constexpr size_t TRI_SERVER_MOTD_MAX = 500;

	// Same precedence as world/client.cpp: the World:MOTD rule wins, and the
	// `MOTD` row in `variables` is the fallback.  #set motd writes the rule.
	std::string motd = RuleS(World, MOTD);
	if (motd.empty()) {
		database.GetVariable("MOTD", motd);
	}

	if (motd.length() > TRI_SERVER_MOTD_MAX) {
		motd.resize(TRI_SERVER_MOTD_MAX);
	}

	// Payload carries the terminating null; a null MOTD is a single 0 byte.
	std::vector<uint8_t> payload(motd.length() + 1, 0);
	if (!motd.empty()) {
		memcpy(payload.data(), motd.c_str(), motd.length());
	}

	LogInfo("[TrilogyWorld] SendServerMOTD | len [{}] text [{}] to {}:{}",
	        motd.length(), motd, addr, port);

	SendApp(addr, port, s, WS_SEND_SERVER_MOTD,
	        payload.data(), static_cast<uint32_t>(payload.size()));
}

// ============================================================
// Send OP_TimeOfDay (0xf220) — 6-byte Trilogy wire struct.
// Called just before ZoneServerInfo so the client's EQ clock is
// set before it opens a connection to the zone server.
// ============================================================

void TrilogyWorldServer::SendTimeOfDay(const std::string& addr, int port, Session& s)
{
	Trilogy::structs::TimeOfDay_Struct tod{};
	memset(&tod, 0, sizeof(tod));

	TimeOfDay_Struct zt{};
	zoneserver_list.worldclock.GetCurrentEQTimeOfDay(time(nullptr), &zt);
	tod.hour   = static_cast<int8_t>(zt.hour);
	tod.minute = static_cast<int8_t>(zt.minute);
	tod.day    = static_cast<int8_t>(zt.day);
	tod.month  = static_cast<int8_t>(zt.month);
	tod.year   = static_cast<int16_t>(zt.year);

	LogInfo("[TrilogyWorld] SendTimeOfDay | hour={} (daytime={}) minute={} day={} month={} year={}",
	        (int)tod.hour, (tod.hour >= 7 && tod.hour < 21) ? "YES" : "NO",
	        (int)tod.minute, (int)tod.day, (int)tod.month, (int)tod.year);

	SendApp(addr, port, s, WS_OP_TimeOfDay,
	        reinterpret_cast<const uint8_t*>(&tod), sizeof(tod));
}

// ============================================================
// Build and send TRI_OP_ZoneServerInfo (0x0480) to the client
// ============================================================

void TrilogyWorldServer::SendZoneServerInfo(const std::string& addr, int port, Session& s, ZoneServer* zs)
{
	Trilogy::structs::ZoneServerInfo_Struct zsi{};
	memset(&zsi, 0, sizeof(zsi));

	const char* caddr = zs->GetCAddress();
	if (caddr && caddr[0]) {
		strncpy(zsi.ip, caddr, sizeof(zsi.ip) - 1);
	} else {
		strncpy(zsi.ip, WorldConfig::get()->WorldAddress.c_str(), sizeof(zsi.ip) - 1);
	}

	{
		auto zq = fmt::format(
			"SELECT `short_name` FROM `zone` WHERE `zoneidnumber` = {} LIMIT 1", s.zone_id);
		auto zr = database.QueryDatabase(zq);
		if (zr.RowCount() > 0) {
			auto zrow = zr.begin();
			strncpy(zsi.zone_name, zrow[0], sizeof(zsi.zone_name) - 1);
		}
	}

	// Port in network byte order: the client's 0x8004 handler (0x496743) ntohs's the short at +0x80
	zsi.port = htons(zs->GetCPort());

	LogInfo("[TrilogyWorld] Sending ZoneServerInfo ip=[{}] port=[{}] zone_name=[{}] zone_id=[{}] to {}:{}",
	        zsi.ip, zs->GetCPort(), zsi.zone_name, s.zone_id, addr, port);

	if (s.cle) {
		s.cle->SetChar(s.char_id, s.char_name);
		s.cle->SetOnline(CLE_Status::Zoning);
		s.cle_status_time = std::time(nullptr);
	}

	// Authorise this character, from this IP, on the destination zone — before
	// the client learns the zone's address, so the TCP packet is always ahead of
	// the client's UDP handshake.  Every Trilogy zone entry comes through here:
	// char select (CheckPendingZoneEntry / EnterWorld) and zone-to-zone
	// (SendZoneServerInfoForChar).  Without it the zone took the character name
	// out of the ZoneEntry packet and logged in as that character, with that
	// account's status, for any peer that could reach the port.
	{
		auto pack = new ServerPacket(ServerOP_TrilogyZoneAuth, sizeof(ServerTrilogyZoneAuth_Struct));
		auto* za  = reinterpret_cast<ServerTrilogyZoneAuth_Struct*>(pack->pBuffer);
		za->char_id    = s.char_id;
		za->account_id = s.account_id;
		strn0cpy(za->char_name, s.char_name, sizeof(za->char_name));
		strn0cpy(za->ip, s.source_addr.c_str(), sizeof(za->ip));
		zs->SendPacket(pack);
		safe_delete(pack);
		LogInfo("[TrilogyWorld] ZoneAuth sent | char=[{}] char_id={} account_id={} ip=[{}] zone_id={}",
		        s.char_name, s.char_id, s.account_id, s.source_addr, s.zone_id);
	}

	// Send EQ time before redirecting to the zone so the client's sky/lighting
	// is initialised before it connects to the zone server.
	SendTimeOfDay(addr, port, s);

	SendApp(addr, port, s, TRI_OP_ZoneServerInfo,
	        reinterpret_cast<const uint8_t*>(&zsi), sizeof(zsi));
}

// ============================================================
// SendZoneUnavailable — TRI_OP_ZoneUnavail (0x0580)
//
// The counterpart to SendZoneServerInfo: every path that promises the client a
// zone and then cannot deliver one has to send this instead, or the client sits
// on its "connecting" screen forever with no message and no way back.  That was
// the state of every failure arm in HandleEnterWorld / CheckPendingZoneEntry
// before this — they only sent a transport ACK, which unblocks v29c's ARQ layer
// but tells the game layer nothing.
//
// This mirrors EQEmu's own Client::TellClientZoneUnavailable (world/client.cpp)
// for modern clients: zero the pending zone state on our side, then hand the
// client the opcode that sends it back to character select.  v29c reads no
// payload at all (handler 0x49c732), so the name here is purely for packet logs.
// ============================================================

void TrilogyWorldServer::SendZoneUnavailable(const std::string& addr, int port,
                                              Session& s, const char* reason)
{
	Trilogy::structs::ZoneUnavail_Struct ua{};
	memset(&ua, 0, sizeof(ua));

	if (s.pending_zone_id != 0 || s.zone_id != 0) {
		const uint32_t zid = s.pending_zone_id ? s.pending_zone_id : s.zone_id;
		auto zq = fmt::format(
			"SELECT `short_name` FROM `zone` WHERE `zoneidnumber` = {} LIMIT 1", zid);
		auto zr = database.QueryDatabase(zq);
		if (zr.RowCount() > 0) {
			auto zrow = zr.begin();
			strncpy(ua.zonename, zrow[0], sizeof(ua.zonename) - 1);
		}
	}

	LogInfo("[TrilogyWorld] ZoneUnavailable | char [{}] zone [{}] ([{}]) reason [{}] — "
	        "returning {}:{} to character select",
	        s.char_name, ua.zonename,
	        s.pending_zone_id ? s.pending_zone_id : s.zone_id,
	        reason ? reason : "unspecified", addr, port);

	// Drop the zone promise before the packet goes out: the client is about to
	// abandon its connect attempt, and a pending entry left armed here would
	// have CheckPendingZoneEntry fire a ZoneServerInfo at a client that is no
	// longer waiting for one.
	s.pending_zone_entry = false;
	s.pending_zone_id    = 0;
	s.pending_zone_time  = 0;

	if (s.cle) {
		s.cle->SetOnline(CLE_Status::CharSelect);
		s.cle_status_time = std::time(nullptr);
	}

	SendApp(addr, port, s, TRI_OP_ZoneUnavail,
	        reinterpret_cast<const uint8_t*>(&ua), sizeof(ua));
}

// ============================================================
// TellClientZoneUnavailable — by character name, for callers outside this class
//
// world/zoneserver.cpp uses this on a denied ZoneToZone: by the time the denial
// comes back the Trilogy client has already been handed its 0xa320 approval and
// torn down its zone session (see TrilogyZoneServer::HandleZoneChange), so the
// zone's own ZoneNotReady reply has no entity left to reach — entity_list.
// GetClientByName returns null there and the packet is never built.  The world
// session, though, survives zoning and is the only link still open to the
// client, which makes it the one place that can still say anything at all.
// ============================================================

bool TrilogyWorldServer::TellClientZoneUnavailable(const char* char_name, const char* reason)
{
	if (!char_name || !char_name[0]) return false;

	Session* s = FindCurrentSession(char_name);
	if (!s) return false; // not a Trilogy client

	SendZoneUnavailable(s->source_addr, s->source_port, *s, reason);
	return true;
}

// ============================================================
// FindCurrentSession — the world session a character is using now
//
// World sessions are never removed, and v29c opens a new port for every login
// and every zone line, so one character usually matches several.  Only the one
// heard from last is the client's.  Taking the first match instead put an old
// login's CLE in Zoning at a zone line; the zone then attached the character to
// that CLE, and the current login's CLE stayed counted as a player after camp.
// It also sent ZoneAuth with the old session's IP.
// ============================================================

TrilogyWorldServer::Session* TrilogyWorldServer::FindCurrentSession(const char* char_name)
{
	Session* current = nullptr;
	for (auto& [key, s] : m_sessions) {
		if (s.account_id == 0 || strcmp(s.char_name, char_name) != 0) continue;
		if (!current || s.last_pkt > current->last_pkt) current = &s;
	}
	return current;
}

// ============================================================
// ExpireQuietCLE — stop counting a client that vanished while world owned it
//
// Quit at char select sends OP_WorldLogout and camping goes through the zone,
// but a client that is killed, crashes or loses its link at char select (or
// between world and zone) tells us nothing.  Tick's KeepAlive also keeps
// CLCheckStale from ever noticing, so each one stayed in numplayers, and on the
// server-select screen, until world restarted.
//
// InZone is left alone: the zone has its own linkdead and timeout handling.
//
// Only the status changes.  The CLE and the session stay, because silence does
// not prove the client is gone: if it was just idle, EnterWorld puts the CLE
// back online, and later zone lines can still re-auth against its LS key.
// ============================================================

void TrilogyWorldServer::ExpireQuietCLE(Session& s, std::time_t now)
{
	const CLE_Status status = s.cle->Online();
	if (status != CLE_Status::CharSelect && status != CLE_Status::Zoning) return;

	// Sessions from one login share its CLE (a zone line re-auths with the same
	// LS key on a new port), so it is only quiet when all of them are.
	for (const auto& [key, other] : m_sessions) {
		if (other.cle != s.cle) continue;
		if (other.pending_zone_entry) return; // zone still booting; has its own timeout
		if (now - std::max(other.last_pkt, other.cle_status_time) <= kQuietCLESecs) return;
	}

	LogInfo("[TrilogyWorld] Nothing from account [{}] for over {}s at [{}] — marking offline",
	        s.account_name, kQuietCLESecs, CLEStatusString[status]);
	s.cle->SetOnline(CLE_Status::Offline);
}

// ============================================================
// Tick — called from the world main loop (~32ms).
// Polls pending zone entries so the client receives ZoneServerInfo
// even when it sends no further world packets while waiting.
// ============================================================

void TrilogyWorldServer::Tick()
{
	const std::time_t now = std::time(nullptr);

	for (auto& kv : m_sessions) {
		Session& s = kv.second;

		// Prevent the CLE from going stale: the standard login server sends
		// ServerOP_KeepAlive for CLEs it owns, but Trilogy CLEs are added
		// directly and never get those keepalives.  Without a periodic reset,
		// CLCheckStale() removes the entry after ~3.5 min (stale > 20 at 10 s
		// intervals) which turns s.cle into a dangling pointer.
		if (s.cle) {
			s.cle->KeepAlive();
			ExpireQuietCLE(s, now);
		}

		if (!s.pending_zone_entry) continue;
		CheckPendingZoneEntry(s.source_addr, s.source_port, s);
	}
}

// ============================================================
// Check if a deferred zone entry is now ready to send
// Called on keepalives, after opcode dispatch, and from Tick()
// ============================================================

void TrilogyWorldServer::CheckPendingZoneEntry(const std::string& addr, int port, Session& s)
{
	if (!s.pending_zone_entry) return;

	// Same knob the modern path uses (Client::autobootup_timeout), so a server
	// that tunes zone boot patience gets it on both client families instead of
	// this arm sitting on a hardcoded 60 that merely happened to match.
	const long timeout_s = std::max(1L, static_cast<long>(RuleI(World, ZoneAutobootTimeoutMS) / 1000));

	auto age = static_cast<long>(std::time(nullptr) - s.pending_zone_time);
	if (age > timeout_s) {
		LogInfo("[TrilogyWorld] CheckPending: zone [{}] TIMED OUT age={}s for {}:{} — returning to character select",
		        s.pending_zone_id, age, addr, port);
		// ACK whatever the client last sent so its transport layer doesn't hang,
		// then tell the game layer the zone never came up.  The ACK alone (all
		// this arm used to do) leaves the client waiting on a zone redirect that
		// is never coming, so this arm sends ZoneUnavail as well (a server-side
		// boot timeout).
		if (s.ack_due) SendAck(addr, port, s);
		SendZoneUnavailable(addr, port, s, "zone bootup timed out");
		return;
	}

	ZoneServer* zs = zoneserver_list.FindByZoneID(s.pending_zone_id);
	LogNetcode("[TrilogyWorld] CheckPending: zone [{}] age={}s zs={} booting={} for {}:{}",
	           s.pending_zone_id, age,
	           zs ? "found" : "null",
	           (zs && zs->IsBootingUp()) ? "yes" : "no",
	           addr, port);
	if (!zs || zs->IsBootingUp()) return;

	s.pending_zone_entry = false;
	LogInfo("[TrilogyWorld] Zone [{}] boot complete — sending ZoneServerInfo to {}:{}",
	        s.pending_zone_id, addr, port);
	SendZoneServerInfo(addr, port, s, zs);
}

// ============================================================
// OP_NAME_APPROVAL (0x8B20): validate, reserve, and create character.
// Trilogy sends race/class in this packet (NameApproval_Struct, 40 bytes; client
// 0x4d1166 sends 0x28 bytes: name, then race and class as int32 at +32 / +36):
//   charname[30] + unknown[2] + race(uint8)[32] + unknown[3] + class_(uint8)[36] + unknown[3]
// Once approved, the same routine sends OP_CharacterCreate (0x4920, 8100 bytes).
// Response: same opcode, 1 byte (1=approved, 0=rejected), then CharInfo.
// ============================================================

// Racial base stats for character creation (indexed by EQ race ID 1-13).
static const struct { uint8_t str, sta, cha, dex, intel, agi, wis; } kRaceBaseStats[] = {
	{  0,   0,   0,   0,   0,   0,   0 }, // 0  (unused)
	{ 75,  75,  75,  75,  75,  75,  75 }, // 1  Human
	{103,  95,  55,  70,  60,  82,  70 }, // 2  Barbarian
	{ 60,  70,  70,  70, 107,  70,  83 }, // 3  Erudite
	{ 65,  65,  75,  80,  75,  95,  80 }, // 4  Wood Elf
	{ 55,  65,  80,  75,  92,  80,  95 }, // 5  High Elf
	{ 60,  65,  60,  75,  99,  90,  83 }, // 6  Dark Elf
	{ 70,  70,  75,  85,  75,  90,  70 }, // 7  Half Elf
	{ 90,  90,  45,  90,  60,  70,  83 }, // 8  Dwarf
	{108, 109,  40,  75,  52,  83,  60 }, // 9  Troll
	{130, 122,  40,  70,  60,  70,  67 }, // 10 Ogre
	{ 70,  75,  75,  90,  67,  95,  80 }, // 11 Halfling
	{ 60,  67,  60,  85,  98,  85,  67 }, // 12 Gnome
	{ 70,  70,  55,  85,  75,  90,  80 }, // 13 Iksar
};

void TrilogyWorldServer::HandleNameApproval(const std::string& addr, int port, Session& s,
                                             const uint8_t* payload, uint32_t plen)
{
	// Auth recovery: if this session has no auth (port changed between login and char-create),
	// look for a recent authenticated session from the same IP to inherit credentials from.
	if (s.account_id == 0) {
		const std::time_t now = std::time(nullptr);
		for (auto& [k, other] : m_sessions) {
			if (&other != &s && other.account_id != 0 &&
			    other.source_addr == addr &&
			    now - other.last_pkt < 300) {
				LogInfo("[TrilogyWorld] NameApproval: recovering auth for account [{}] id [{}] from stale session on {}",
				        other.account_name, other.account_id, addr);
				s.account_id = other.account_id;
				strncpy(s.account_name, other.account_name, sizeof(s.account_name) - 1);
				s.cle = other.cle;
				break;
			}
		}
	}

	if (s.account_id == 0) {
		LogInfo("[TrilogyWorld] NameApproval: account_id=0 (no auth, no recoverable session) from {}:{} — sending rejection", addr, port);
		uint8_t reject[1] = { 0u };
		SendApp(addr, port, s, OP_NAME_APPROVAL, reject, 1);
		return;
	}

	if (plen < 1) {
		LogInfo("[TrilogyWorld] NameApproval: plen=0 from {}:{} — sending rejection", addr, port);
		uint8_t reject[1] = { 0u };
		SendApp(addr, port, s, OP_NAME_APPROVAL, reject, 1);
		return;
	}

	char name[31] = {};
	strncpy(name, reinterpret_cast<const char*>(payload), std::min(30u, plen));
	name[30] = '\0';

	// Retransmit: name already reserved this session — re-send 1-byte approval.
	if (s.char_name[0] != '\0' && strcmp(s.char_name, name) == 0) {
		LogInfo("[TrilogyWorld] Name approval [{}]: retransmit for account [{}]",
		        name, s.account_name);
		uint8_t ok[1] = { 1u };
		SendApp(addr, port, s, OP_NAME_APPROVAL, ok, 1);
		return;
	}

	uint32_t length = static_cast<uint32_t>(strlen(name));
	bool valid = true;

	if (length < 4 || length > 15) {
		valid = false;
	} else if (!isupper(static_cast<unsigned char>(name[0]))) {
		valid = false;
	} else if (!database.CheckNameFilter(name)) {
		valid = false;
	} else {
		for (uint32_t i = 1; i < length; ++i) {
			if (!isalpha(static_cast<unsigned char>(name[i])) ||
			    isupper(static_cast<unsigned char>(name[i]))) {
				valid = false;
				break;
			}
		}
	}

	if (valid) {
		valid = database.ReserveName(s.account_id, name);
		if (valid) {
			strncpy(s.char_name, name, sizeof(s.char_name) - 1);
		}
	}

	LogInfo("[TrilogyWorld] Name approval [{}]: {} for account [{}] id [{}] from {}:{}",
	        name, valid ? "approved" : "rejected", s.account_name, s.account_id, addr, port);

	// 1 byte: non-zero=approved, 0x00=rejected (client 0x496743 jt[25] reads byte 0).
	// Client will then send OP_CHAR_CREATE (0x4920) with the full character data.
	uint8_t response[1] = { valid ? 1u : 0u };
	SendApp(addr, port, s, OP_NAME_APPROVAL, response, 1);
}

// ============================================================
// OP_CHAR_CREATE (0x4920): Trilogy PlayerProfile_Struct minus 4-byte checksum prefix.
// payload[N] == Trilogy::structs::PlayerProfile_Struct[N+4], total plen=8100 bytes.
// After creation, send updated CharSelect.
// ============================================================

void TrilogyWorldServer::HandleCharCreate(const std::string& addr, int port, Session& s,
                                           const uint8_t* payload, uint32_t plen)
{
	// Auth recovery: OP_CHAR_CREATE may arrive in a fresh session (new port after close handshake).
	if (s.account_id == 0) {
		const std::time_t now = std::time(nullptr);
		for (auto& [k, other] : m_sessions) {
			if (&other != &s && other.account_id != 0 &&
			    other.source_addr == addr &&
			    now - other.last_pkt < 300) {
				LogInfo("[TrilogyWorld] CharCreate: recovering auth for account [{}] id [{}] from stale session on {}",
				        other.account_name, other.account_id, addr);
				s.account_id = other.account_id;
				strncpy(s.account_name, other.account_name, sizeof(s.account_name) - 1);
				s.cle        = other.cle;
				break;
			}
		}
	}

	LogInfo("[TrilogyWorld] HandleCharCreate | account_id [{}] account_name [{}] from {}:{}",
	        s.account_id, s.account_name, addr, port);
	if (s.account_id == 0) {
		LogInfo("[TrilogyWorld] CharCreate: no auth (no recoverable session) from {}:{} — dropping", addr, port);
		SendAck(addr, port, s);
		return;
	}

	// Payload = Trilogy::structs::PlayerProfile_Struct minus 4-byte checksum prefix.
	// payload[N] == struct[N+4]. Need at least through WIS (struct[129] = payload[125]).
	if (plen < 126) {
		LogInfo("[TrilogyWorld] CharCreate: plen={} too small from {}:{}", plen, addr, port);
		uint8_t reject[1] = { 0 };
		SendApp(addr, port, s, OP_NAME_APPROVAL, reject, 1);
		return;
	}

	char name[31] = {};
	strncpy(name, reinterpret_cast<const char*>(payload), 30);
	name[30] = '\0';

	// Trilogy PlayerProfile_Struct field offsets (payload = struct - 4-byte checksum):
	//   payload[0..29]   name[30]        (struct[4..33])
	//   payload[50]      gender          (struct[54])
	//   payload[51]      deity_legacy    (struct[55])   — placeholder, client always sends 0
	//   payload[52..53]  race (int16 LE) (struct[56..57])
	//   payload[54]      class_          (struct[58])
	//   payload[68]      face            (struct[72])
	//   payload[119..125] STR STA CHA DEX INT AGI WIS (struct[123..129])
	//   payload[4152]    deity_wire      (struct[4156]) — real chosen deity (raw EQEmu ID
	//                                    140/201-216).  Confirmed by capturing the CharCreate
	//                                    packet for a Dark Elf Cleric of Innoruuk: byte 4152 = 0xCE (206).
	const uint8_t  gender    = payload[50];
	const uint8_t  wire_deity = payload[51]; // Placeholder; v29c client puts the real deity at payload[4152]
	const uint16_t race      = *reinterpret_cast<const uint16_t*>(payload + 52); // LE
	const uint8_t  class_    = payload[54];
	const uint8_t  face      = payload[68];
	const uint8_t  str_v     = payload[119];
	const uint8_t  sta_v     = payload[120];
	const uint8_t  cha_v     = payload[121];
	const uint8_t  dex_v     = payload[122];
	const uint8_t  int_v     = payload[123];
	const uint8_t  agi_v     = payload[124];
	const uint8_t  wis_v     = payload[125];

	// Real deity is at wire byte 4152 (= struct byte 4156 in our PP layout).  Values are
	// raw EQEmu IDs: 140 (Agnostic) or 201..216 (16 playable deities).
	uint32_t client_deity = 0;
	if (plen >= 4153) {
		client_deity = static_cast<uint32_t>(payload[4152]);
	}
	uint32_t eqemu_deity = 0;
	const bool client_deity_valid =
		(client_deity == Deity::Agnostic1) ||
		(client_deity >= Deity::Bertoxxulous && client_deity <= Deity::Veeshan);
	if (client_deity_valid) {
		eqemu_deity = client_deity;

		// Agnostic normalisation.  EQEmu carries TWO ids for Agnostic (deity.h):
		// Agnostic1 = 140, which the older clients — v29c included — put on the wire,
		// and Agnostic2 = 396, which is what every content table uses.  In stock data
		// there are 0 rows at 140 and 165 rows at 396 across start_zones,
		// char_create_combinations and starting_items.deity_list.
		//
		// Left un-normalised, an Agnostic character never matches the level-1
		// start_zones lookup below (`player_deity=140` returns nothing) and silently
		// drops to the level-2 "lowest deity in this city" fallback, and any
		// starting_items row whose deity_list names 396 can never fire for them.
		//
		// Normalising here rather than at each lookup keeps character_data.deity
		// consistent with characters made on modern clients.  It is safe to store:
		// SendPlayerProfile encodes anything outside 201..216 as 140 for the v29c
		// character sheet (trilogy_zone.cpp, pp.deity_wire), so the client still shows
		// "Agnostic", and Deity::GetName()/GetBitmask() already treat both ids as equal.
		//
		// Note the wire byte is a uint8, so 140 is the only Agnostic value the client
		// can physically send — the validity check above must keep accepting it.
		if (eqemu_deity == Deity::Agnostic1) {
			eqemu_deity = Deity::Agnostic2;
		}
	}

	// Dump payload bytes 46-60 (covers gender@50, deity@51, race@52-53, class@54)
	// so we can verify exactly what the Trilogy client sends in this region.
	if (plen >= 61) {
		LogInfo("[TrilogyWorld] CharCreate payload[46..60]: "
		        "{:02x} {:02x} {:02x} {:02x} {:02x}  {:02x} {:02x} {:02x} {:02x} {:02x}  {:02x} {:02x} {:02x} {:02x} {:02x}",
		        payload[46], payload[47], payload[48], payload[49], payload[50],
		        payload[51], payload[52], payload[53], payload[54], payload[55],
		        payload[56], payload[57], payload[58], payload[59], payload[60]);
	}
	if (plen >= 4153) {
		LogInfo("[TrilogyWorld] CharCreate payload[4148..4155]: "
		        "{:02x} {:02x} {:02x} {:02x}  [{:02x}] {:02x} {:02x} {:02x}  (deity at +4152)",
		        payload[4148], payload[4149], payload[4150], payload[4151],
		        payload[4152], payload[4153], payload[4154], payload[4155]);
	}
	LogInfo("[TrilogyWorld] CharCreate | account [{}] name [{}] race [{}] class [{}] gender [{}] wire_deity [{}] client_deity [{}] (valid={}) STR/STA/CHA/DEX/INT/AGI/WIS [{}/{}/{}/{}/{}/{}/{}] from {}:{}",
	        s.account_name, name, race, (int)class_, (int)gender, (int)wire_deity,
	        client_deity, client_deity_valid ? "yes" : "no",
	        (int)str_v, (int)sta_v, (int)cha_v, (int)dex_v, (int)int_v, (int)agi_v, (int)wis_v,
	        addr, port);

	// Validate race/class and the stat spend before anything is written, the way
	// stock world does for Titanium and earlier (Client::OPCharCreate).  Its
	// tables are the classic ones — base stats per race and class, and the
	// 20/25/30 bonus points — so they are v29c's too.  Nothing checked this, so a
	// crafted CharCreate could make any combination with any stats.  Checked
	// against the existing characters: every one made through a creation screen,
	// including the Trilogy-made ones, passes.  On failure, do what stock does:
	// drop the reserved name row and refuse the name.
	{
		CharCreate_Struct cc{};
		cc.class_ = class_;
		cc.race   = race;
		cc.STR    = str_v;
		cc.STA    = sta_v;
		cc.AGI    = agi_v;
		cc.DEX    = dex_v;
		cc.WIS    = wis_v;
		cc.INT    = int_v;
		cc.CHA    = cha_v;
		if (!CheckCharCreateInfoTitanium(&cc)) {
			LogInfo("[TrilogyWorld] CharCreate REJECTED | account [{}] name [{}] race [{}] class [{}] "
			        "— invalid race/class or stats (see the validation lines above)",
			        s.account_name, name, race, (int)class_);
			database.DeleteCharacter(name);
			uint8_t reject[1] = { 0 };
			SendApp(addr, port, s, OP_NAME_APPROVAL, reject, 1);
			return;
		}
	}

	// Get char_id from the row created by ReserveName
	uint32_t char_id = database.GetCharacterID(name);
	if (char_id == 0) {
		LogInfo("[TrilogyWorld] CharCreate: reserved character [{}] not found in DB", name);
		uint8_t reject[1] = { 0 };
		SendApp(addr, port, s, OP_NAME_APPROVAL, reject, 1);
		return;
	}

	// Build EQEmu PlayerProfile_Struct
	PlayerProfile_Struct pp;
	memset(&pp, 0, sizeof(pp));
	strncpy(pp.name, name, sizeof(pp.name) - 1);
	pp.race   = race;
	pp.class_ = class_;
	pp.gender = gender;
	pp.deity  = eqemu_deity;
	pp.face   = face;
	pp.STR    = str_v;
	pp.STA    = sta_v;
	pp.CHA    = cha_v;
	pp.DEX    = dex_v;
	pp.INT    = int_v;
	pp.AGI    = agi_v;
	pp.WIS    = wis_v;
	pp.level  = 1;
	pp.points = 5;
	pp.cur_hp = 1000;
	pp.hunger_level = 6000;
	pp.thirst_level = 6000;

	const time_t bday = std::time(nullptr);
	pp.birthday  = static_cast<uint32_t>(bday);
	pp.lastlogin = static_cast<uint32_t>(bday);

	// Mark all spell-book and mem-spell slots as empty
	memset(pp.spell_book, 0xFF, sizeof(pp.spell_book));
	memset(pp.mem_spells, 0xFF, sizeof(pp.mem_spells));

	// Determine starting zone and deity.
	//
	// Read cc.current_zone (struct[2424], payload[2420]) to get the starting city zone name,
	// then query start_zones by zone_id+class+race (server-side), with start_point_zone slots
	// (payload[2860+]) as a secondary fallback.  payload[2420] is the profile's zone-name field
	// in the client (profile+0x974: written at 0x40a340, read at 0x40dfb3); that char create
	// fills it with the chosen city is not yet confirmed in the client.
	//
	// Deity: the client transmits the chosen deity at wire byte 4152 (= our struct byte 4156);
	// we already extracted it into `eqemu_deity` earlier in this handler.  Pass it into the
	// start_zones lookup so e.g. Mithaniel-Marr Paladins land in Hall of Truth while
	// Erollisi-Marr Paladins land in Temple of Erollisi (both in freportn).  Falls back to
	// the legacy race+class lookup if no deity-specific row exists.
	{
		bool placed = false;

		// Read current_zone from payload (struct offset 2424, payload = struct - 4).
		char current_zone_name[16] = {};
		if (plen >= 2420 + 15) {
			strncpy(current_zone_name, reinterpret_cast<const char*>(payload + 2420), 15);
			current_zone_name[15] = '\0';
		}
		LogInfo("[TrilogyWorld] CharCreate | current_zone=[{}]", current_zone_name);

		// Read client's starting position from the CharCreate payload.
		// The Trilogy client pre-fills y/x/z based on the deity+class+race chosen in the UI.
		// PP struct offsets: y=2408, x=2412, z=2416 → payload offsets: 2404, 2408, 2412.
		float client_y = 0.0f, client_x = 0.0f, client_z = 0.0f;
		if (plen >= 2416) {
			memcpy(&client_y, payload + 2404, sizeof(float));
			memcpy(&client_x, payload + 2408, sizeof(float));
			memcpy(&client_z, payload + 2412, sizeof(float));
		}
		LogInfo("[TrilogyWorld] CharCreate | client_pos y={:.2f} x={:.2f} z={:.2f}", client_y, client_x, client_z);

		// Also log the start_point_zone slots for reference/debug.
		static constexpr size_t kSlotOffsets[4] = { 2860, 2880, 2900, 2920 };
		for (int si = 0; si < 4; ++si) {
			char slot_name[21] = {};
			if (plen >= kSlotOffsets[si] + 20) {
				strncpy(slot_name, reinterpret_cast<const char*>(payload + kSlotOffsets[si]), 20);
				slot_name[20] = '\0';
			}
			LogInfo("[TrilogyWorld] CharCreate | start_point_zone[{}]=[{}]", si, slot_name);
		}

		// Look up the zone_id for a short name.  Returns 0 if not found.
		auto resolve_zone_id = [&](const char* short_name) -> uint32_t {
			auto r = content_db.QueryDatabase(fmt::format(
				"SELECT `zoneidnumber` FROM `zone` WHERE `short_name`='{}' LIMIT 1",
				short_name));
			return (r.RowCount() > 0) ? static_cast<uint32_t>(Strings::ToInt(r.begin()[0])) : 0;
		};

		// Look up a starting position in `start_zones`, narrowing progressively:
		//   1. zone + class + race + deity   (most specific — Mithaniel-Marr vs Erollisi-Marr Paladins in freportn)
		//   2. zone + class + race           (deity unknown or no matching row)
		//   3. zone + class                  (some classes are deity-agnostic for some races)
		// On success: fills pp.x/y/z/heading/zone_id, returns the narrowing level used (1/2/3) for logging.
		// Returns 0 on no match.
		auto try_start_zone = [&](uint32_t zid) -> int {
			if (zid == 0) return 0;
			auto run = [&](const std::string& q) -> bool {
				auto zr = content_db.QueryDatabase(q);
				if (zr.RowCount() == 0) return false;
				auto row = zr.begin();
				pp.x       = Strings::ToFloat(row[0]);
				pp.y       = Strings::ToFloat(row[1]);
				pp.z       = Strings::ToFloat(row[2]);
				pp.heading = Strings::ToFloat(row[3]);
				pp.zone_id = static_cast<uint16_t>(Strings::ToInt(row[4]));
				return true;
			};
			if (eqemu_deity != 0 && run(fmt::format(
				"SELECT sz.`x`, sz.`y`, sz.`z`, sz.`heading`, sz.`start_zone`"
				" FROM `start_zones` sz"
				" WHERE sz.`start_zone`={} AND sz.`player_class`={} AND sz.`player_race`={}"
				"   AND sz.`player_deity`={}"
				" LIMIT 1",
				zid, class_, race, eqemu_deity))) return 1;
			if (run(fmt::format(
				"SELECT sz.`x`, sz.`y`, sz.`z`, sz.`heading`, sz.`start_zone`"
				" FROM `start_zones` sz"
				" WHERE sz.`start_zone`={} AND sz.`player_class`={} AND sz.`player_race`={}"
				" ORDER BY sz.`player_deity` ASC LIMIT 1",
				zid, class_, race))) return 2;
			if (run(fmt::format(
				"SELECT sz.`x`, sz.`y`, sz.`z`, sz.`heading`, sz.`start_zone`"
				" FROM `start_zones` sz"
				" WHERE sz.`start_zone`={} AND sz.`player_class`={}"
				" ORDER BY sz.`player_deity` ASC LIMIT 1",
				zid, class_))) return 3;
			return 0;
		};

		// 0. Single-zone deity remap.
		//
		// When the UNION of char_create_combinations (what the client's char-create
		// UI would offer) and start_zones (what coords the server has), filtered to
		// Trilogy-era (`zone.expansion <= 2`) zones only, has exactly ONE zone for
		// this (race, class, deity) combo — rewrite current_zone_name to that zone.
		//
		// This targets combos like Bertoxxulous Human Cleric where the v29c client
		// may send the race's default city (e.g. "qeynos") but the only legitimate
		// Trilogy start city is a sub-zone (qcat). Without the remap, priority 1's
		// level-2 fallback matches the wrong-deity row in qeynos (Karana's spot)
		// and pp.zone_id ends up as 1 — which then filters out deity-gated
		// starting_items rows keyed on zone_id 45.
		//
		// The two-source UNION guards against:
		//   - char_create_combinations being post-Trilogy revamped and missing
		//     classic zones (e.g. Bristlebane Human Bard has {qeynos} in
		//     char_create but {qeynos, freportn} in start_zones → union size 2
		//     → no remap, client's pick honored).
		//   - Bogus start_zones rows for combos the client cannot actually pick
		//     (e.g. Troll Shaman of Innoruuk has {grobb} in char_create but a
		//     stray {neriaka} in start_zones → union size 2 → no remap, client's
		//     grobb honored, priority 1 level-3 handles placement).
		//
		// Multi-city combos (Warriors, Bards, etc.) always land in the union-size
		// > 1 bucket by construction, so this remap never overrides the user's
		// picked city for combos with genuine choice.
		if (eqemu_deity != 0) {
			auto zr = content_db.QueryDatabase(fmt::format(
				"SELECT DISTINCT z.`short_name` FROM ("
				"   SELECT cc.`start_zone` AS zid FROM `char_create_combinations` cc"
				"     JOIN `zone` z ON z.`zoneidnumber`=cc.`start_zone` AND z.`version`=0"
				"     WHERE cc.`race`={} AND cc.`class`={} AND cc.`deity`={} AND z.`expansion` <= 2"
				"   UNION"
				"   SELECT sz.`start_zone` AS zid FROM `start_zones` sz"
				"     JOIN `zone` z ON z.`zoneidnumber`=sz.`start_zone` AND z.`version`=0"
				"     WHERE sz.`player_race`={} AND sz.`player_class`={} AND sz.`player_deity`={} AND z.`expansion` <= 2"
				" ) u"
				" JOIN `zone` z ON z.`zoneidnumber`=u.`zid` AND z.`version`=0",
				race, class_, eqemu_deity,
				race, class_, eqemu_deity));

			if (zr.RowCount() == 1) {
				std::string only_zone = zr.begin()[0];
				if (only_zone != current_zone_name) {
					LogInfo("[TrilogyWorld] CharCreate | single-zone remap: current_zone [{}] -> [{}] (race={} class={} deity={})",
					        current_zone_name, only_zone, race, class_, eqemu_deity);
					strncpy(current_zone_name, only_zone.c_str(), sizeof(current_zone_name) - 1);
					current_zone_name[sizeof(current_zone_name) - 1] = '\0';
				}
			}
		}

		// 1. Primary: current_zone (payload[2420], see above)
		if (!placed && current_zone_name[0] != '\0') {
			uint32_t zid = resolve_zone_id(current_zone_name);
			int level = try_start_zone(zid);
			if (level > 0) {
				LogInfo("[TrilogyWorld] CharCreate | current_zone [{}] placed={} (match-level={}, deity={})",
				        current_zone_name, pp.zone_id, level, eqemu_deity);
				placed = true;
			}
		}

		// 2. Fallback: start_point_zone slots (in case current_zone is empty or not a valid city)
		for (int si = 0; si < 4 && !placed; ++si) {
			char slot_name[21] = {};
			if (plen >= kSlotOffsets[si] + 20) {
				strncpy(slot_name, reinterpret_cast<const char*>(payload + kSlotOffsets[si]), 20);
				slot_name[20] = '\0';
			}
			if (slot_name[0] == '\0') continue;
			uint32_t slot_zid = resolve_zone_id(slot_name);
			int level = try_start_zone(slot_zid);
			if (level > 0) {
				LogInfo("[TrilogyWorld] CharCreate | slot[{}] [{}] placed={} (match-level={}, deity={})",
				        si, slot_name, pp.zone_id, level, eqemu_deity);
				placed = true;
			}
		}

		// 3. Final fallback: any-zone (class+race+deity) row, PREFER rows whose
		// zone shares a name prefix with the client's chosen zone.
		//
		// Rationale for prefix preference: start_zones and starting_items rows
		// are keyed together — if start_zones puts Human Bard Tribunal in
		// freportn (8), starting_items for that combo is also zone-gated on 8.
		// Using the start_zones row's zone_id ensures items fire correctly.
		//
		// The prefix preference then guarantees we pick a row in the same city
		// family as the user's pick (freportn matches freportw on "frep" prefix
		// vs qeynos which doesn't) — so Human Bard Tribunal who picked Freeport
		// lands in freportn instead of the arbitrary-first qeynos row.
		//
		// If no start_zones row exists at all for the combo, fall back to the
		// client-zone safe point (better to land somewhere in the picked city
		// with no items than in a completely different city).
		if (!placed) {
			auto run = [&](const std::string& q) -> bool {
				auto zr = content_db.QueryDatabase(q);
				if (zr.RowCount() == 0) return false;
				auto row = zr.begin();
				pp.x       = Strings::ToFloat(row[0]);
				pp.y       = Strings::ToFloat(row[1]);
				pp.z       = Strings::ToFloat(row[2]);
				pp.heading = Strings::ToFloat(row[3]);
				pp.zone_id = static_cast<uint16_t>(Strings::ToInt(row[4]));
				return true;
			};

			// First non-empty client-hinted zone name for prefix matching.
			std::string client_hint;
			if (current_zone_name[0] != '\0') {
				client_hint = current_zone_name;
			} else {
				for (int si = 0; si < 4; ++si) {
					if (plen >= kSlotOffsets[si] + 20) {
						const char* slot = reinterpret_cast<const char*>(payload + kSlotOffsets[si]);
						if (slot[0] != '\0') { client_hint = slot; break; }
					}
				}
			}
			std::string prefix = client_hint.substr(0, 4);

			// STRICT prefix filter: only accept a start_zones row whose zone shares
			// a 4-char prefix with the client's chosen zone. This prevents
			// cross-city teleports (e.g. Troll SK Innoruuk client=grobb — the
			// only start_zones row is a bogus neriaka; without the prefix filter
			// we'd send the player to Neriak. With the filter, priority 3 finds
			// nothing and falls through to the client-zone safe point below,
			// keeping pp.zone_id=grobb so grobb-gated starting_items still fire).
			bool ok = false;
			if (!prefix.empty() && eqemu_deity != 0) {
				ok = run(fmt::format(
					"SELECT sz.`x`, sz.`y`, sz.`z`, sz.`heading`, sz.`start_zone`"
					" FROM `start_zones` sz"
					" JOIN `zone` z ON z.`zoneidnumber`=sz.`start_zone` AND z.`version`=0"
					" WHERE sz.`player_class`={} AND sz.`player_race`={} AND sz.`player_deity`={}"
					"   AND SUBSTRING(z.`short_name`,1,4)='{}'"
					" LIMIT 1",
					class_, race, eqemu_deity, prefix));
			}
			if (!ok && !prefix.empty()) {
				ok = run(fmt::format(
					"SELECT sz.`x`, sz.`y`, sz.`z`, sz.`heading`, sz.`start_zone`"
					" FROM `start_zones` sz"
					" JOIN `zone` z ON z.`zoneidnumber`=sz.`start_zone` AND z.`version`=0"
					" WHERE sz.`player_class`={} AND sz.`player_race`={}"
					"   AND SUBSTRING(z.`short_name`,1,4)='{}'"
					" ORDER BY sz.`player_deity` ASC LIMIT 1",
					class_, race, prefix));
			}
			if (ok) {
				placed = true;
				LogInfo("[TrilogyWorld] CharCreate | fallback same-city row zone_id={} (deity={}, prefix=[{}])",
				        pp.zone_id, eqemu_deity, prefix);
			}

			// Last resort: no start_zones row at all → client-zone safe point.
			// Items may not fire (nothing was designed for this combo), but at
			// least the player lands in the city they actually picked.
			if (!placed && !client_hint.empty()) {
				uint32_t zid = resolve_zone_id(client_hint.c_str());
				if (zid != 0) {
					auto z = GetZone(zid);
					if (z) {
						pp.zone_id = static_cast<uint16_t>(zid);
						pp.x       = z->safe_x;
						pp.y       = z->safe_y;
						pp.z       = z->safe_z;
						pp.heading = z->safe_heading;
						placed = true;
						LogInfo("[TrilogyWorld] CharCreate | client-zone safe point (no start_zones row for combo): [{}] zone_id={}",
						        client_hint, pp.zone_id);
					}
				}
			}
		}

		if (!placed) {
			pp.zone_id = 1;
			auto z = GetZone(pp.zone_id);
			if (z) {
				pp.x       = z->safe_x;
				pp.y       = z->safe_y;
				pp.z       = z->safe_z;
				pp.heading = z->safe_heading;
			} else {
				pp.x = 0.0f; pp.y = 0.0f; pp.z = 0.0f; pp.heading = 0.0f;
			}
			LogInfo("[TrilogyWorld] CharCreate | no start_zones row, defaulting to zone_id=1 safe point ({:.2f},{:.2f},{:.2f})",
			        pp.x, pp.y, pp.z);
		}

		// Deity: prefer the value the v29c client sent at struct byte 4152 (payload[4148]).
		// If absent or invalid, fall back to two inference strategies:
		//
		// 1. Position-based: the client pre-fills y/x/z with the deity-specific spawn point
		//    (e.g. Hall of Truth vs Temple of Erollisi in freportn).  Match those coords
		//    against start_zones with a ±5-unit tolerance.
		// 2. Fallback: pick the lowest non-zero player_deity for race+class.
		if (eqemu_deity != 0) {
			pp.deity = eqemu_deity;
			LogInfo("[TrilogyWorld] CharCreate | deity from client packet: {}", eqemu_deity);
		} else {
			uint32_t inferred_deity = 0;

			// 1. Position-based deity inference.
			if ((client_x != 0.0f || client_y != 0.0f) && pp.zone_id != 0) {
				auto pq = content_db.QueryDatabase(fmt::format(
					"SELECT `player_deity` FROM `start_zones`"
					" WHERE `player_class`={} AND `player_race`={} AND `player_deity` > 0"
					"   AND `start_zone`={}"
					"   AND ABS(`x`-{:.4f}) <= 5 AND ABS(`y`-{:.4f}) <= 5"
					" ORDER BY ABS(`x`-{:.4f})+ABS(`y`-{:.4f}) ASC LIMIT 1",
					class_, race, pp.zone_id,
					client_x, client_y,
					client_x, client_y));
				if (pq.RowCount() > 0) {
					inferred_deity = static_cast<uint32_t>(Strings::ToInt(pq.begin()[0]));
					LogInfo("[TrilogyWorld] CharCreate | deity inferred from position: {}", inferred_deity);
				}
			}

			// 2. Fallback: lowest non-zero deity for race+class.
			if (inferred_deity == 0) {
				auto dq = content_db.QueryDatabase(fmt::format(
					"SELECT `player_deity` FROM `start_zones`"
					" WHERE `player_class`={} AND `player_race`={} AND `player_deity` > 0"
					" ORDER BY `player_deity` ASC LIMIT 1",
					class_, race));
				inferred_deity = (dq.RowCount() > 0)
					? static_cast<uint32_t>(Strings::ToInt(dq.begin()[0]))
					: Deity::Agnostic2; // Agnostic — content-table id, see normalisation above
				LogInfo("[TrilogyWorld] CharCreate | deity inferred from class/race: {}", inferred_deity);
			}

			pp.deity = inferred_deity;
		}
	}

	// Primary bind = start location; home bind = also start location.
	// Defense: if start coords ended up (0,0,0) (bad start_zones row, fallback
	// path, or partially-populated data), substitute the zone safe point.
	// Without this, a same-zone death later teleports the player to (0,0,0)
	// and the v29c client silently locks — see project_trilogy_same_zone_death.
	for (int i = 0; i < 5; ++i) {
		pp.binds[i].zone_id = pp.zone_id;
		pp.binds[i].x = pp.x; pp.binds[i].y = pp.y;
		pp.binds[i].z = pp.z; pp.binds[i].heading = pp.heading;

		if (pp.binds[i].x == 0.0f && pp.binds[i].y == 0.0f && pp.binds[i].z == 0.0f) {
			auto zb = GetZone(pp.binds[i].zone_id);
			if (zb) {
				pp.binds[i].x       = zb->safe_x;
				pp.binds[i].y       = zb->safe_y;
				pp.binds[i].z       = zb->safe_z;
				pp.binds[i].heading = zb->safe_heading;
			}
		}
	}

	// Starting skills, languages and practices: take the client's.  The payload
	// is the client's own PlayerProfile (minus the checksum), and the v29c
	// client fills these in itself at creation — class skills (eqgame.exe
	// 0x41cb8b), racial skills (0x41d17e), languages plus an INT bonus
	// (0x41a4fc), 5 practices (0x4d29a7); keeping those values as sent is a
	// server-side choice.  Class skills arrive at 0, never at their
	// cap; the stock SetClassStartingSkills raises every one to its level-1 cap
	// (a 2014 match-live change), which left a fresh Warrior at 1H Slashing 10
	// of 10 with nothing to train.  The stock helpers stay as the fallback for
	// a payload too short to carry these fields.
	using TrilogyPP = Trilogy::structs::PlayerProfile_Struct;
	constexpr uint32_t kChecksum      = sizeof(TrilogyPP::checksum);
	constexpr uint32_t kPractices     = offsetof(TrilogyPP, trainingpoints) - kChecksum;
	constexpr uint32_t kLanguages     = offsetof(TrilogyPP, languages) - kChecksum;
	constexpr uint32_t kLanguageCount = sizeof(TrilogyPP::languages);
	constexpr uint32_t kSkills        = offsetof(TrilogyPP, skills) - kChecksum;
	constexpr uint32_t kSkillCount    = sizeof(TrilogyPP::skills);
	// The client writes these at player-object 0x40 / 0x7e / 0x9c8.
	static_assert(kPractices == 0x40 && kLanguages == 0x7e && kSkills == 0x9c8,
	              "Trilogy PlayerProfile no longer matches the client's CharCreate layout");

	if (plen >= kSkills + kSkillCount) {
		// 0xFE = learnable at a later level, 0xFF = never.  EQEmu has no
		// untrained marker, so both are stored as 0.  The client's largest
		// starting value is 100 (Iksar Swimming).
		std::string trained;
		for (uint32_t i = 0; i < kSkillCount; ++i) {
			const uint8_t v = payload[kSkills + i];
			pp.skills[i] = (v >= 0xFE) ? 0 : std::min<uint8_t>(v, 100);
			if (pp.skills[i]) {
				trained += fmt::format(" {}={}", i, pp.skills[i]);
			}
		}

		for (uint32_t i = 0; i < kLanguageCount; ++i) {
			pp.languages[i] = std::min<uint8_t>(payload[kLanguages + i], Language::MaxValue);
		}

		const int16_t practices = *reinterpret_cast<const int16_t*>(payload + kPractices);
		pp.points = (practices >= 0 && practices <= 5) ? practices : 5;

		LogInfo("[TrilogyWorld] CharCreate | client starting skills [{} ] practices [{}]",
		        trained, pp.points);
	} else {
		pp.skills[EQ::skills::SkillSwimming]     = RuleI(Skills, SwimmingStartValue);
		pp.skills[EQ::skills::SkillSenseHeading] = RuleI(Skills, SenseHeadingStartValue);

		Client::SetRacialLanguages(&pp);
		Client::SetRaceStartingSkills(&pp);
		Client::SetClassStartingSkills(&pp, static_cast<uint8>(EQ::versions::ClientVersion::Trilogy));
		Client::SetClassLanguages(&pp);

		LogInfo("[TrilogyWorld] CharCreate | payload {} bytes carries no skills — stock starting skills used",
		        plen);
	}

	// Build and persist starting inventory
	EQ::InventoryProfile inv;
	inv.SetInventoryVersion(EQ::versions::ClientVersion::Trilogy);
	inv.SetGMInventory(false);
	bool has_starting_items = content_db.SetStartingItems(&pp, &inv, pp.race, pp.class_, pp.deity, pp.zone_id, pp.name, 0);
	LogInfo("[TrilogyWorld] CharCreate | effective deity [{}] zone [{}] starting_items result [{}]",
	        pp.deity, pp.zone_id, has_starting_items);

	database.SaveCharacterCreate(char_id, s.account_id, &pp);

	{
		std::vector<InventoryRepository::Inventory> v;
		auto e = InventoryRepository::NewEntity();
		e.charid = char_id;
		for (int16 slot_id = EQ::invslot::EQUIPMENT_BEGIN; slot_id <= EQ::invbag::BANK_BAGS_END;) {
			const auto* inst = inv.GetItem(slot_id);
			if (inst) {
				e.slotid   = slot_id;
				e.itemid   = inst->GetItem()->ID;
				e.charges  = inst->GetCharges();
				e.color    = inst->GetColor();
				e.augslot1 = inst->GetAugmentItemID(EQ::invaug::SOCKET_BEGIN);
				e.augslot2 = inst->GetAugmentItemID(EQ::invaug::SOCKET_BEGIN + 1);
				e.augslot3 = inst->GetAugmentItemID(EQ::invaug::SOCKET_BEGIN + 2);
				e.augslot4 = inst->GetAugmentItemID(EQ::invaug::SOCKET_BEGIN + 3);
				e.augslot5 = inst->GetAugmentItemID(EQ::invaug::SOCKET_BEGIN + 4);
				e.augslot6 = inst->GetAugmentItemID(EQ::invaug::SOCKET_END);
				v.emplace_back(e);
			}
			if (slot_id == EQ::invslot::slotCursor) {
				slot_id = EQ::invbag::GENERAL_BAGS_BEGIN;
				continue;
			} else if (slot_id == EQ::invbag::CURSOR_BAG_END) {
				slot_id = EQ::invslot::BANK_BEGIN;
				continue;
			} else if (slot_id == EQ::invslot::BANK_END) {
				slot_id = EQ::invbag::BANK_BAGS_BEGIN;
				continue;
			}
			slot_id++;
		}
		if (!v.empty()) {
			InventoryRepository::InsertMany(database, v);
		}
	}

	LogInfo("[TrilogyWorld] Character [{}] created in zone [{}] for account [{}]",
	        name, pp.zone_id, s.account_name);

	SendCharSelect(addr, port, s);
}

// ============================================================
// Packet builder
// ============================================================

void TrilogyWorldServer::SendApp(const std::string& addr, int port, Session& s,
                                  uint16_t opcode,
                                  const uint8_t* payload, uint32_t plen)
{
	if (!m_send_fn) return;

	if (!s.sack_init) {
		s.sack_init = true;
		s.gsq    = 1;
		s.arq    = static_cast<uint16_t>(rand() % 0x3FFF);
		s.asq_hi = 1;
		s.asq_lo = 0;
	}

	bool first = !s.seq_sent;
	s.seq_sent = true;

	// EQNetwork fragments large packets.  The client's own sender (0x4f3570) splits when
	// opcode+payload exceeds 512 bytes, into ceil((plen+2)/512) fragments of 512 with the
	// opcode in fragment 0.  CLIENT DISAGREES on the edge: this code splits on plen >= 512
	// (frags = plen >> 9), so a 511-byte payload goes out whole and plen % 512 == 511 leaves
	// a 513-byte last chunk. Sending large packets unfragmented causes clients to show
	// empty character select (CharSelect=1248 bytes) or miss opcodes entirely.
	int frags = static_cast<int>(plen >> 9); // number of extra fragments (total = frags+1)

	if (frags > 0) {
		// Fragmented send: wire order per fragment (client parser 0x4f1a40, sender 0x4f3570):
		//   hdr0|hdr1, SEQ, [ARSP], ARQ, fraginfo(seq/curr/total),
		//   [ASQ_hi+ASQ_lo on frag 0 only], [opcode on frag 0 only], payload, CRC
		uint16_t frag_group_seq = s.frag_seq++;
		const uint8_t* src = payload;
		uint32_t remaining  = plen;

		for (int i = 0; i <= frags; ++i) {
			uint8_t buf[600]; // max: ~40 header + 512 payload + 4 CRC
			int o = 0;

			bool seq_start = first && (i == 0);
			bool has_asq   = (i == 0);  // ASQ only in first fragment
			bool has_arsp  = (i == 0) && s.ack_due;

			uint8_t hdr0 = HDR0_ARQ | HDR0_FRAGMENT
			             | (seq_start ? HDR0_SEQSTART : 0u)
			             | (has_asq   ? HDR0_ASQ      : 0u);
			uint8_t hdr1 = has_arsp ? HDR1_ARSP : 0u;

			buf[o++] = hdr0;
			buf[o++] = hdr1;

			{ uint16_t seq = htons(s.gsq++); memcpy(buf + o, &seq, 2); o += 2; }

			if (has_arsp) {
				uint16_t arsp = htons(s.cli_arq);
				memcpy(buf + o, &arsp, 2); o += 2;
				s.ack_due = false;
			}

			{ uint16_t arq = htons(s.arq++); memcpy(buf + o, &arq, 2); o += 2; }

			// fraginfo: dwSeq, dwCurr, dwTotal
			{ uint16_t fs = htons(frag_group_seq);            memcpy(buf + o, &fs, 2); o += 2; }
			{ uint16_t fc = htons(static_cast<uint16_t>(i));  memcpy(buf + o, &fc, 2); o += 2; }
			{ uint16_t ft = htons(static_cast<uint16_t>(frags + 1)); memcpy(buf + o, &ft, 2); o += 2; }

			// ASQ: hi+lo only in first fragment (ARQ always set, so both bytes present)
			if (has_asq) {
				buf[o++] = s.asq_hi;
				buf[o++] = s.asq_lo++;
			}

			// opcode only in first fragment
			if (i == 0) {
				uint16_t op = htons(opcode); memcpy(buf + o, &op, 2); o += 2;
			}

			// payload chunk sizes as the client's sender 0x4f3570 cuts them: 510 for frag0
		// (512 with the opcode), 512 for middle, remainder for last
			uint32_t chunk;
			if (i == frags) {
				chunk = remaining;
			} else if (i == 0) {
				chunk = 510;
			} else {
				chunk = 512;
			}
			if (chunk > remaining) chunk = remaining;

			memcpy(buf + o, src, chunk);
			o       += static_cast<int>(chunk);
			src     += chunk;
			remaining -= chunk;

			{ uint32_t crc = htonl(CRC32::Generate(buf, static_cast<uint32_t>(o)));
			  memcpy(buf + o, &crc, 4); o += 4; }

			LogNetcode("[TrilogyWorld] tx FRAG {}/{} opcode={:04X} chunk={} SEQ={} arq={:04X}",
			           i, frags, (i == 0 ? opcode : 0u), chunk, s.gsq - 1, s.arq - 1);

			m_send_fn(addr, port, buf, static_cast<size_t>(o));
		}
		return;
	}

	// Non-fragmented single-datagram send (plen <= 512 bytes)
	uint8_t buf[600];
	int     o = 0;

	uint8_t hdr0 = HDR0_ARQ | HDR0_ASQ | (first ? HDR0_SEQSTART : 0u);
	uint8_t hdr1 = s.ack_due ? HDR1_ARSP : 0u;
	LogNetcode("[TrilogyWorld] tx opcode={:04X} SEQ={} ack_due={} cli_arq={:04X}",
	           opcode, s.gsq, s.ack_due, s.cli_arq);
	buf[o++] = hdr0;
	buf[o++] = hdr1;

	{ uint16_t seq = htons(s.gsq++); memcpy(buf + o, &seq, 2); o += 2; }

	if (s.ack_due) {
		uint16_t arsp = htons(s.cli_arq);
		memcpy(buf + o, &arsp, 2); o += 2;
		s.ack_due = false;
	}

	{ uint16_t arq = htons(s.arq++); memcpy(buf + o, &arq, 2); o += 2; }

	buf[o++] = s.asq_hi;
	buf[o++] = s.asq_lo++;

	{ uint16_t op = htons(opcode); memcpy(buf + o, &op, 2); o += 2; }

	if (plen > 0 && payload) {
		if (static_cast<size_t>(o) + plen > sizeof(buf) - 4)
			return;
		memcpy(buf + o, payload, plen);
		o += static_cast<int>(plen);
	}

	{ uint32_t crc = htonl(CRC32::Generate(buf, static_cast<uint32_t>(o)));
	  memcpy(buf + o, &crc, 4); o += 4; }

	{
		std::string hex;
		int dump_len = std::min(o, 20);
		for (int i = 0; i < dump_len; ++i) {
			char tmp[4];
			snprintf(tmp, sizeof(tmp), "%02X ", buf[i]);
			hex += tmp;
		}
		LogNetcode("[TrilogyWorld] tx [bytes0..{}:] {}", dump_len - 1, hex);
	}

	m_send_fn(addr, port, buf, static_cast<size_t>(o));
}

void TrilogyWorldServer::SendAck(const std::string& addr, int port, Session& s)
{
	if (!m_send_fn) return;

	if (!s.sack_init) {
		s.sack_init = true;
		s.gsq    = 1;
		s.arq    = static_cast<uint16_t>(rand() % 0x3FFF);
		s.asq_hi = 1;
		s.asq_lo = 0;
	}

	uint8_t buf[16];
	int     o = 0;

	LogNetcode("[TrilogyWorld] tx ACK SEQ={} cli_arq={:04X}", s.gsq, s.cli_arq);

	buf[o++] = 0x00;
	buf[o++] = HDR1_ARSP;

	{ uint16_t seq = htons(s.gsq++); memcpy(buf + o, &seq, 2); o += 2; }
	{ uint16_t arsp = htons(s.cli_arq); memcpy(buf + o, &arsp, 2); o += 2; }
	s.ack_due = false;

	{ uint32_t crc = htonl(CRC32::Generate(buf, static_cast<uint32_t>(o)));
	  memcpy(buf + o, &crc, 4); o += 4; }

	m_send_fn(addr, port, buf, static_cast<size_t>(o));
}

// Close handshake response (same header as the client's own close, 0x4f3260 sent
// via 0x4f4280): a2_Closing(0x04)|a6_Closing(0x40)|a1_ARQ(0x02), server's own ARQ,
// no ARSP.  Client waits for this before sending OP_CHAR_CREATE (not yet confirmed
// in the client).
void TrilogyWorldServer::SendZoneServerInfoForChar(const char* char_name, uint32_t zone_id, ZoneServer* zs)
{
	// Only reached for an approved zone-to-zone (world/zoneserver.cpp, response
	// > 0).  Remember it so the EnterWorld the client sends after reconnecting
	// is recognised as a zone change — see m_recent_zone_transfers.
	if (char_name && char_name[0]) {
		const std::time_t now = std::time(nullptr);
		for (auto it = m_recent_zone_transfers.begin(); it != m_recent_zone_transfers.end();) {
			if (now - it->second > kZoneTransferWindowSecs) it = m_recent_zone_transfers.erase(it);
			else ++it;
		}
		m_recent_zone_transfers[char_name] = now;
	}

	if (Session* current = FindCurrentSession(char_name)) {
		Session& s = *current;
		if (!zs) {
			s.pending_zone_entry = true;
			s.pending_zone_id    = zone_id;
			s.pending_zone_time  = std::time(nullptr);
			LogInfo("[TrilogyWorld] ZoneToZone: char [{}] zone [{}] not yet registered, deferring ZoneServerInfo",
			        char_name, zone_id);
			return;
		}
		// Send immediately even if IsBootingUp() — the zone's UDP port is live
		// from startup.  Deferring until boot-complete would race with the 0xa320
		// the egress zone sends after its ZTZ reply, causing the Trilogy client to
		// dereference a stale freed pointer → crash at 0x004c7752 / 0xff000082.
		s.zone_id = zone_id;
		SendZoneServerInfo(s.source_addr, s.source_port, s, zs);
		return;
	}
	// No Trilogy session found — not a Trilogy client, ignore.
}

// ============================================================
// OP_WorldLogout (0x2320): user clicked "Quit" at char select.
//
// v29c sends this 0-byte opcode when the Quit button is clicked from CharSelect
// (eqgame.exe 0x4d2fb6 logs "Quitting normally." and sends client 0x2023 with no
// payload).  An earlier version silently echoed it back; that left our world session ESTABLISHED,
// the CLE in CharSelect state, and the client falling back through its server-select
// UI still attached to world.  Any subsequent SEQSTART on the same socket then hit
// the `returning_from_zone` branch in HandleLoginInfo and re-pushed CharSelect — the
// loop the user observed.
//
// Handling (server-side): close the session and mark the CLE offline.
// We send the Verant close handshake so the client tears down its UDP transport,
// mark the CLE offline so world bookkeeping reflects the departure, and clear the
// session's auth fields so any stale packet arriving on this 4-tuple is treated as
// a fresh, unauthenticated connection (no `returning_from_zone` shortcut).  The
// session map entry itself is left for natural timeout — matching the pre-existing
// close-handshake path at OnDatagram, and avoiding the dangling reference in
// OnDatagram::CheckPendingZoneEntry that runs immediately after this returns.
// ============================================================

// ============================================================
// SendGuildsList — reply to OP_GuildsList (0x9221) at char-select
//
// The Trilogy client uses this table to map the uint16 GuildID in Spawn_Struct
// to the guild tag rendered above an entity's name; without a reply, no guild
// banner ever displays for clients, Bots, or Playerbots even when the spawn
// struct's GuildID field is populated.
//
// Wire format (client 0x2192 handler in 0x496743: skips 4 bytes, copies
// (size-4)/0x3c entries, at most 0x200, into the table at 0x6e5490):
//   4-byte head + 512 × GuildsListEntry_Struct (60B each) = 30724 bytes.
// Empty slots use guild_id=0xFFFFFFFF, exists=0 (the client's lookup 0x4dfe8d
// skips entries whose exists field at +0x28 is 0); the rest of the 0xFF/0x00
// fill pattern is a server-side choice.
// SendApp's fragmentation handles the large payload (~60 frags).
// ============================================================

void TrilogyWorldServer::SendGuildsList(const std::string& addr, int port, Session& s)
{
	Trilogy::structs::GuildsList_Struct gl{};

	// Initialise every slot to the empty pattern.
	for (uint32_t i = 0; i < Trilogy::structs::MAX_GUILDS; ++i) {
		Trilogy::structs::FillGuildsListEntry(gl.Guilds[i], 0, nullptr);
	}

	// Fill from the world's loaded guild table.  guild_mgr is the world-side
	// BaseGuildManager populated at boot via world_boot.cpp::LoadGuilds().
	// Indexing by guild ID (a server-side choice): Guilds[id] holds the entry for
	// the guild with that ID, leaving gaps empty.  The client does not depend on it:
	// 0x4dfe8d searches the table for the entry whose guild_id matches.
	auto guilds_list = guild_mgr.MakeGuildList();
	uint32_t populated = 0;
	for (auto const& entry : guilds_list.guild_detail) {
		if (entry.guild_id >= Trilogy::structs::MAX_GUILDS) {
			// Trilogy's spawn struct GuildID is uint16 and the client's guild
			// table is bounded at 512; out-of-range guilds cannot be rendered.
			continue;
		}
		Trilogy::structs::FillGuildsListEntry(gl.Guilds[entry.guild_id],
		                                      entry.guild_id,
		                                      entry.guild_name.c_str());
		++populated;
	}

	LogInfo("[TrilogyWorld] OP_GuildsList -> {}:{} ({} guild(s) populated, {} byte payload)",
	        addr, port, populated, static_cast<uint32_t>(sizeof(gl)));

	SendApp(addr, port, s, 0x9221,
	        reinterpret_cast<const uint8_t*>(&gl),
	        static_cast<uint32_t>(sizeof(gl)));
}

void TrilogyWorldServer::HandleWorldLogout(const std::string& addr, int port, Session& s)
{
	LogInfo("[TrilogyWorld] OP_WorldLogout from {}:{} account [{}] id [{}] — disconnecting",
	        addr, port, s.account_name, s.account_id);

	// Record the LS account_id + the CLE's current key so HandleLoginInfo can
	// refuse the auto-reconnect v29c performs on a fresh UDP socket immediately
	// after we close.  Keying on the OLD key means a subsequent legitimate
	// re-auth that arrives with a FRESH key pushed by the LS is allowed through —
	// only the same-key retry burst is blocked.  Must read LSID()/GetLSKey()
	// before clearing s.cle below.
	if (s.cle) {
		const uint32_t ls_id = s.cle->LSID();
		if (ls_id > 0) {
			LogoutRecord rec;
			rec.when    = std::time(nullptr);
			rec.old_key = s.cle->GetLSKey() ? s.cle->GetLSKey() : "";
			m_recent_logouts[ls_id] = std::move(rec);
		}
		s.cle->SetOnline(CLE_Status::Offline);
	}

	SendClose(addr, port, s);

	// Clear auth so any retransmit or stray packet on this 4-tuple cannot fall
	// back into the returning_from_zone path and re-send CharSelect.
	s.account_id           = 0;
	s.account_name[0]      = '\0';
	s.cle                  = nullptr;
	s.returning_from_zone  = false;
	s.pending_zone_entry   = false;
}

void TrilogyWorldServer::SendClose(const std::string& addr, int port, Session& s)
{
	if (!m_send_fn) return;

	if (!s.sack_init) {
		s.sack_init = true;
		s.gsq    = 1;
		s.arq    = static_cast<uint16_t>(rand() % 0x3FFF);
		s.asq_hi = 1;
		s.asq_lo = 0;
	}

	uint8_t buf[16];
	int     o = 0;

	// hdr0: a1_ARQ(0x02) | a2_Closing(0x04) | a6_Closing(0x40) = 0x46
	buf[o++] = 0x46;
	buf[o++] = 0x00; // hdr1: no ARSP

	{ uint16_t seq = htons(s.gsq++); memcpy(buf + o, &seq, 2); o += 2; }
	{ uint16_t arq = htons(s.arq++); memcpy(buf + o, &arq, 2); o += 2; }

	{ uint32_t crc = htonl(CRC32::Generate(buf, static_cast<uint32_t>(o)));
	  memcpy(buf + o, &crc, 4); o += 4; }

	LogNetcode("[TrilogyWorld] tx CLOSE SEQ={} server_arq={:04X}", s.gsq - 1, s.arq - 1);
	m_send_fn(addr, port, buf, static_cast<size_t>(o));
}
