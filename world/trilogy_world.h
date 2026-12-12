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

// EQNetwork world handler for Trilogy (EQ v29c/v30) clients.
// Receives raw UDP datagrams from DaybreakConnectionManager::OnUnknownPacket
// and speaks the Verant EQNetwork protocol to handle char-select and zone
// redirect for Trilogy clients connecting to UDP port 9000.

#pragma once

#include <cstdint>
#include <ctime>
#include <functional>
#include <map>
#include <string>
#include <vector>

class ClientListEntry;
class ZoneServer;

class TrilogyWorldServer {
public:
	void SetSendFn(std::function<void(const std::string&, int, const void*, size_t)> fn);
	void OnRawPacket(const std::string& addr, int port, const char* data, size_t size);
	void Tick();

	// Called from the world server's ZoneToZone handler when a Trilogy client's
	// inter-zone request is approved.  Finds the session by character name and
	// sends TRI_OP_ZoneServerInfo (0x0480) with the new zone's IP:port.
	// If zs is null or still booting the send is deferred via pending_zone_entry.
	void SendZoneServerInfoForChar(const char* char_name, uint32_t zone_id, ZoneServer* zs);

	// Counterpart to the above for the denial arm.  Sends OP_ZoneUnavail (0x0580)
	// to the named character's world session, which returns the v29c client to
	// character select with "That zone is unavailable." instead of leaving it
	// parked on the connecting screen forever.  Returns false when no Trilogy
	// session owns that name (i.e. it is not a Trilogy client).
	bool TellClientZoneUnavailable(const char* char_name, const char* reason);

private:
	struct Session {
		uint16_t    gsq       = 0;
		uint16_t    arq       = 0;
		uint8_t     asq_hi    = 1;
		uint8_t     asq_lo    = 0;
		uint16_t    cli_arq   = 0;
		// Last client ARQ actually dispatched to OnOpcode, and whether one has
		// been seen yet.  A v29c resend carries the SAME arq, so this is what
		// tells a retransmit from a new packet — both for ordinary reliable
		// packets and for the SEQSTART opener.  Same rule as the zone (#54, #73).
		uint16_t    last_rx_arq      = 0;
		bool        have_last_rx_arq = false;
		bool        ack_due   = false;
		bool        sack_init = false;
		bool        seq_sent  = false;
		std::time_t last_pkt    = 0;
		std::string source_addr; // IP address, used for auth recovery on port-change reconnect
		int         source_port = 0;

		// auth / char-select state
		uint32_t        account_id   = 0;
		char            account_name[32] = {};
		ClientListEntry *cle         = nullptr;
		// When world itself last moved the CLE to Zoning / CharSelect.  A zone
		// change does that on a session the client may not have used for hours, so
		// last_pkt alone would make it look abandoned — see ExpireQuietCLE.
		std::time_t     cle_status_time = 0;

		// enter-world state
		char            char_name[30] = {};
		uint32_t        zone_id       = 0;
		uint32_t        char_id       = 0;
		uint16_t        frag_seq      = 0; // outgoing EQNetwork fragment-group sequence

		// deferred zone entry — set when zone is still booting at EnterWorld time
		bool            pending_zone_entry    = false;
		uint32_t        pending_zone_id       = 0;
		std::time_t     pending_zone_time     = 0;
		// Set on SEQSTART for an already-authed session; allows HandleLoginInfo to re-run
		// the full auth+char-select sequence so the client returns to character selection.
		bool            returning_from_zone   = false;
		// EQNetwork fragment reassembly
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

	void OnDatagram(const std::string& addr, int port, Session& s,
	                const uint8_t* buf, int len);

	void OnOpcode(const std::string& addr, int port, Session& s,
	              uint16_t opcode, const uint8_t* payload, uint32_t plen,
	              uint8_t hdr1 = 0);

	void HandleLoginInfo(const std::string& addr, int port, Session& s,
	                     const uint8_t* payload, uint32_t plen);

	void HandleEnterWorld(const std::string& addr, int port, Session& s,
	                      const uint8_t* payload, uint32_t plen);

	void SendTimeOfDay(const std::string& addr, int port, Session& s);
	void SendServerMOTD(const std::string& addr, int port, Session& s);
	void SendZoneServerInfo(const std::string& addr, int port, Session& s, ZoneServer* zs);
	void SendZoneUnavailable(const std::string& addr, int port, Session& s, const char* reason);
	void CheckPendingZoneEntry(const std::string& addr, int port, Session& s);

	void HandleNameApproval(const std::string& addr, int port, Session& s,
	                        const uint8_t* payload, uint32_t plen);

	void HandleCharCreate(const std::string& addr, int port, Session& s,
	                      const uint8_t* payload, uint32_t plen);

	void HandleDeleteCharacter(const std::string& addr, int port, Session& s,
	                           const uint8_t* payload, uint32_t plen);

	void HandleWearChange(const std::string& addr, int port, Session& s,
	                      const uint8_t* payload, uint32_t plen,
	                      uint8_t hdr1 = 0);

	void HandleWorldLogout(const std::string& addr, int port, Session& s);

	void SendGuildsList(const std::string& addr, int port, Session& s);

	void SendCharSelect(const std::string& addr, int port, Session& s);

	void SendLoginApproved(const std::string& addr, int port, Session& s);
	void SendEnterWorldAck(const std::string& addr, int port, Session& s);
	void SendExpansionInfo(const std::string& addr, int port, Session& s);

	void SendApp(const std::string& addr, int port, Session& s,
	             uint16_t opcode,
	             const uint8_t* payload = nullptr, uint32_t plen = 0);

	void SendAck(const std::string& addr, int port, Session& s);
	void SendClose(const std::string& addr, int port, Session& s);

	static uint64_t SessionKey(const std::string& addr, int port);

	// The session the client is using now for this character, or nullptr.
	Session* FindCurrentSession(const char* char_name);

	// Marks a CLE offline when its client vanished at char select or on the way
	// into a zone.
	void ExpireQuietCLE(Session& s, std::time_t now);
	static constexpr std::time_t kQuietCLESecs = 120;

	std::map<uint64_t, Session> m_sessions;

	// LS account_id → (logout time, OLD session key) for recent OP_WorldLogouts.
	// v29c immediately re-opens a UDP socket on a new port and re-sends
	// WS_SEND_LOGIN_INFO with its cached LS credentials after our close handshake;
	// since ClientList::CheckAuth keys on (pLSID, plskey) and ignores online status,
	// the CLE still matches and we would re-push CharSelect (the Quit-at-CharSelect
	// loop).  HandleLoginInfo refuses the re-auth ONLY when the incoming key matches
	// the recorded old key — a fresh key pushed by the LS (e.g. when the user
	// deliberately clicks back into the server) is allowed through immediately.
	struct LogoutRecord {
		std::time_t when = 0;
		std::string old_key;
	};
	std::map<uint32_t, LogoutRecord> m_recent_logouts;

	// Character name → time world approved a zone-to-zone for it
	// (SendZoneServerInfoForChar).  v29c crosses a zone line by reconnecting to
	// world on a NEW port and going Login → CharSelect → EnterWorld about two
	// seconds later, so HandleEnterWorld cannot tell a zone change from a fresh
	// login on its own — the Titanium login packet's `zoning` byte has no v29c
	// counterpart, and the new port means returning_from_zone is never set.
	// Consumed by the first EnterWorld inside the window.
	std::map<std::string, std::time_t> m_recent_zone_transfers;
	static constexpr std::time_t kZoneTransferWindowSecs = 60;

	std::function<void(const std::string&, int, const void*, size_t)> m_send_fn;
};
