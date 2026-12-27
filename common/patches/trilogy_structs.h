/*	EQEMu: Everquest Server Emulator

	Copyright (C) 2001-2016 EQEMu Development Team (http://eqemulator.net)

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

// Trilogy (EverQuest v29c/v30, build "8-09-2001 14:25") packet structures.
// Each structure's header comment cites the client code that reads or builds
// it: eqgame.exe (zone dispatcher 0x496743, send routine 0x4e1c45) for world
// and zone traffic, eqmain.dll for the login server.  Where a layout and the
// client disagree the comment says so with "CLIENT DISAGREES:".

#ifndef COMMON_TRILOGY_STRUCTS_H
#define COMMON_TRILOGY_STRUCTS_H

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace Trilogy
{
	namespace structs {

// Slot / array limits: the array sizes of the wire structs below, whose total
// sizes the client enforces (PlayerProfile_Struct: 0x496743 jt[7] requires 8104
// bytes; CharacterSelect_Struct: 10 slots per array, 0x4923c8).  The
// char-select screen itself only ever selects slots 0-7 (0x4310f2, 0x4c22ba).
static const uint32 BUFF_COUNT           = 15;   // visible buff slots in PlayerProfile
static const uint32 SPELL_BOOK_SIZE      = 256;  // scribed spell slots
static const uint32 SPELL_MEMORY_SIZE    = 8;    // memorised spell gems
static const uint32 INVENTORY_SLOTS      = 30;   // main worn + general inv item IDs
static const uint32 CONTAINER_SLOTS      = 80;   // bag item IDs (10 bags × 8 slots)
static const uint32 CURSOR_BAG_SLOTS     = 10;   // cursor-bag item IDs
static const uint32 BANK_SLOTS           = 8;    // bank inventory item IDs
static const uint32 BANK_CONTAINER_SLOTS = 80;   // bank bag item IDs
static const uint32 MAX_CHARACTERS       = 10;   // character-select sends 10 slots
static const uint32 LANGUAGE_COUNT       = 24;
static const uint32 SKILL_COUNT          = 74;
static const uint32 GROUP_MEMBERS        = 6;
static const uint32 BIND_LOCATIONS       = 5;
static const uint32 PC_MAX_NAME_LENGTH   = 30;
static const uint32 PC_SURNAME_LENGTH    = 20;
static const uint32 NPC_MAX_NAME_LENGTH  = 30;

// Size of the client's own spell table.  `spdat.eff` shipped with v29c is
// exactly 1,824,000 bytes of 608-byte records = 3000 entries, indexed directly
// by spell id (record N is spell N — verified against spells_new: record 381 is
// "Resistant Skin", 1539 is "Fortitude"), and eqgame.exe bounds-checks every
// lookup of both spell arrays with `cmp eax,0xbb8 / jge skip`
// (`ds:0x6e33a4` = spdat records, `ds:0x5fe9a0` = spell effects).
//
// So a spell id >= 3000 has NO name, icon, description or particle data in this
// client, and several `ds:0x6e33a4` reads are NOT bounds-checked.  Anything we
// put on the wire that the client will use as a spell-table index (OP_CastOn
// spell_id, OP_Buff spell_id, the PlayerProfile buff bar) must be filtered
// against this ceiling.  Disciplines (4498-4677) are the systematic case: the
// server knows them, this client does not.
//
// 3000 is the ARRAY bound, not the DATA bound, and the two are far apart.
// `spdat.eff` shipped with the client is 1,824,000 bytes = 3000 records of 608
// (eqgame.exe 0x48760d seeks id * 0x260 and reads 0x260 bytes; the name is at
// 0, printed straight from the record at 0x491e6e, and 0x420505 reads pushback
// at 424 and pushup at 428), but only ids 3..2010 are populated --
// 2010 is "Gathering of the Mind", and every record from 2011 to 2999 is all
// zeroes.  227 records below 2011 are all zeroes too (CLIENT_EMPTY_SPELL_IDS
// below).  Verified by reading the file directly, not inferred.  The patched
// file players install fills some of those slots (CLIENT_ADDED_SPELL_IDS).
//
// Indexing a blank record is safe (no crash, it is inside the array) but it is
// not harmless: the client renders a spell with no name, no message and no
// effect data, which is the "Cloth Choker on the buff bar" fallback documented
// in FlushPendingCastOn's neighbourhood, and it silently zeroes anything the
// client would otherwise read from its own table -- including the pushback /
// pushup that drive spell knockback (see the heading comment in HandleAction).
// Spell 2130 "Horrific Force" is exactly this case: the server has it with
// pushback 16, the client's record is blank, so no push can happen for it no
// matter what we put on the wire.
//
// So the useful ceiling is the data one.  Filtering at 2011 turns these into
// the melee/no-spell sentinel instead of a blank-record lookup.
static const uint32 CLIENT_SPELL_COUNT   = 2011;

// The records below CLIENT_SPELL_COUNT that are all zeroes in the spdat.eff
// players have (the 2001 file, minus what the patched file fills): 1 and 2, then the later spells Sony had already numbered but not
// shipped (523 Tail Lashings, 1023-1079 the Plane of Storms set, and so on).
// The client indexes them like any other id and gets the same blank record as
// for 2011+, so they need the same treatment.  Sorted ascending; generated from
// the file (eqemu-docker tools/spell_audit/client_spells.json lists the filled
// records, id -> name).  Every filled record has the same name as spells_new at
// that id, so the server never renumbered anything the client has.
static const uint16 CLIENT_EMPTY_SPELL_IDS[] = {
	1, 523, 637, 638, 639, 751, 770, 771, 772, 773, 774, 852, 864, 865, 866, 867, 868, 887, 888, 889,
	890, 891, 1023, 1024, 1025, 1026, 1027, 1028, 1029, 1030, 1031, 1032, 1033, 1034, 1035, 1036, 1037, 1038,
	1039, 1040, 1041, 1042, 1043, 1044, 1045, 1046, 1047, 1048, 1049, 1050, 1051, 1052, 1053, 1054, 1055, 1056,
	1057, 1058, 1059, 1060, 1061, 1062, 1063, 1064, 1065, 1066, 1067, 1068, 1069, 1070, 1071, 1072, 1073, 1074,
	1075, 1076, 1077, 1078, 1079, 1080, 1081, 1082, 1083, 1084, 1085, 1086, 1087, 1088, 1089, 1090, 1091, 1092,
	1093, 1094, 1095, 1096, 1097, 1098, 1099, 1100, 1107, 1108, 1109, 1110, 1111, 1112, 1113, 1114, 1115, 1116,
	1117, 1118, 1119, 1120, 1121, 1122, 1123, 1124, 1125, 1126, 1127, 1128, 1129, 1130, 1131, 1132, 1133, 1134,
	1135, 1136, 1137, 1138, 1139, 1140, 1141, 1142, 1143, 1144, 1145, 1146, 1147, 1148, 1149, 1150, 1151, 1152,
	1153, 1154, 1155, 1156, 1157, 1158, 1159, 1160, 1161, 1162, 1163, 1164, 1165, 1166, 1167, 1168, 1169, 1170,
	1171, 1172, 1173, 1174, 1175, 1176, 1177, 1178, 1179, 1180, 1181, 1182, 1183, 1184, 1185, 1186, 1187, 1188,
	1189, 1190, 1191, 1192, 1193, 1194, 1195, 1196, 1197, 1198, 1221, 1222, 1223, 1224, 1225, 1226, 1227, 1228,
	1229, 1230, 1231, 1232, 1233, 1234, 1235, 1236, 1237, 1238, 1239, 1248, 1249, 1250, 1384, 1387, 1390,
	1394, 1396
};

// Records the patched spdat.eff fills on top of the August 2001 file.  The
// client builds a spell only from its own file, so spells Verant added in the
// autumn 2001 patches (the Chardok revamp's 2018 Aegis of Bathezid and so on)
// need their record written into an empty slot, the way that patch did.
// eqemu-docker's `./eqctl patch-client` builds the file from the player's own
// copy and spells_new; this list must match PATCH_SPELLS in its
// tools/spdat/spdat.py.  The file it makes now (sha256 e296aeeb...88c1) fills
// 2 (Static Strike, copied there from 6839, the server has the same row), 769
// (Levitate Test, the boat dock zoners' area levitate),
// 1388, 1389, 1391, 1392, 1393 and 1395 (taken out of the list above) and the
// ids below past the 2001 file's last record: the late-2001 item clicks, then
// the era spell scrolls (the Velious ports and Translocates, Dead Men
// Floating, Conglaciation of Bone, Dementing Visions, Abduction of Strength),
// then the Velious dragons' Call of the Zero (2080) and Gift of A'err (2106),
// Firebomb (6043) copied into 2081, whose spells_new row now holds it, and
// era NPCs' and traps' spells (Nulling Void, Horrific Force, Desist, Annul
// Self, Breath of the Shissar), then two Velious weapon effects: Nature's Melody
// (2050, Tunare's dagger) and Enraging Blow (2675, the Blade of Carnage's proc).
// A player still on the 2001 file gets the blank-record rendering for these,
// which is safe (above).  Sorted ascending.
static const uint16 CLIENT_ADDED_SPELL_IDS[] = {
	2011, 2012, 2013, 2015, 2016, 2018, 2020, 2021, 2022, 2023, 2024, 2025, 2026, 2027,
	2028, 2029, 2030, 2031, 2050, 2080, 2081, 2098, 2106, 2130, 2575, 2582, 2675, 2830, 2881, 2903
};

// True when v29c has no record for this spell id, so it can only render it
// blank: no name, message, icon, visual or client-side push.  0 is not a spell
// and is left alone (callers already treat it as "none"); 0xFFFF and anything
// past CLIENT_SPELL_COUNT that the patched file does not add count as lacking.
// Use this, not a comparison with CLIENT_SPELL_COUNT, wherever a spell id is
// about to reach the client.
inline bool ClientLacksSpell(uint32 spell_id)
{
	if (spell_id == 0) return false;
	if (spell_id >= CLIENT_SPELL_COUNT) {
		if (spell_id > 0xFFFF) return true;
		const uint16* first = CLIENT_ADDED_SPELL_IDS;
		const uint16* last  = first + sizeof(CLIENT_ADDED_SPELL_IDS) / sizeof(CLIENT_ADDED_SPELL_IDS[0]);
		return !std::binary_search(first, last, static_cast<uint16>(spell_id));
	}
	const uint16* first = CLIENT_EMPTY_SPELL_IDS;
	const uint16* last  = first + sizeof(CLIENT_EMPTY_SPELL_IDS) / sizeof(CLIENT_EMPTY_SPELL_IDS[0]);
	return std::binary_search(first, last, static_cast<uint16>(spell_id));
}

// Translate an EQEmu class id (Server/common/classes.h) to the class id the
// Trilogy client expects.  Player classes 1-15 are identical; NPC/special
// classes differ.  Most importantly Merchant (EQEmu 41 → Trilogy 32): the
// client uses the spawn's class byte to decide an NPC is a shoppable merchant
// on right-click, so without this the merchant window never opens.  Banker
// (40 → 16) and the GM "trainer" classes (EQEmu 20-34 → Trilogy 17-31) are
// mapped too.  Client: the right-click handler eqgame.exe 0x415efb reads the
// class byte at spawn+0x99: 16 opens the bank, 17..31 is a guild master that
// must equal the player's class + 16 ("You are not a member of the %s"), 32
// sends the shop request 0x200b.
static inline uint8 TranslateClassToTrilogy(uint8 c)
{
	switch (c) {
		case 41: return 32; // Merchant
		case 40: return 16; // Banker
		case 16: return 1;  // Berserker → Warrior (no Berserker in Velious-era)
		default:
			if (c >= 20 && c <= 34) return static_cast<uint8>(c - 3); // WarriorGM..BeastlordGM → 17..31
			if (c == 35)            return 17; // BerserkerGM → WarriorGM
			if (c >= 59 && c <= 71) return 32; // Discord/AltCurrency/etc. merchants → Merchant
			return c; // player classes 1-15 (and anything unmapped) pass through
	}
}

// v29c guild ranks.  The SpawnAppearance guild-rank handler (eqgame.exe
// 0x4939eb, type 0x17) accepts only 0..2 and prints them as regular member /
// officer / leader; /guildinvite (0x4c9ef6) requires profile-object rank byte
// +0x104b non-zero to invite and == 2 to offer officer.
// The client only understands these three in-guild values; 0xFF is the
// "unknown / not in a guild" sentinel already proven on the wire by the
// no-guild spawn path.
static const int8 GUILDRANK_MEMBER  = 0;
static const int8 GUILDRANK_OFFICER = 1;
static const int8 GUILDRANK_LEADER  = 2;
static const int8 GUILDRANK_NONE    = static_cast<int8>(0xFF);

// Translate an EQEmu guild rank to the v29c GUILDRANK above.
//
// EQEmu numbers ranks on the RoF2 scale (common/guilds.h): 0 = none,
// 1 = Leader, 2 = Senior Officer, 3 = Officer, 4 = Senior Member,
// 5 = Member, 6 = Junior Member, 7 = Initiate, 8 = Recruit — descending
// authority, the opposite direction from Trilogy's ascending 0/1/2.  Handing
// the raw EQEmu number to v29c therefore renders a plain member as an officer
// and a recruit as a value off the end of the enum entirely.
//
// Everything at Officer or above collapses to Officer, and everything below
// collapses to Member, because those are the only ranks this client can show.
static inline int8 TranslateGuildRankToTrilogy(uint8 emu_rank, bool in_guild)
{
	if (!in_guild) {
		return GUILDRANK_NONE;
	}
	switch (emu_rank) {
		case 0:  return GUILDRANK_NONE;    // GUILD_RANK_NONE
		case 1:  return GUILDRANK_LEADER;  // GUILD_LEADER
		case 2:                            // GUILD_SENIOR_OFFICER
		case 3:  return GUILDRANK_OFFICER; // GUILD_OFFICER
		default: return GUILDRANK_MEMBER;  // Senior Member .. Recruit
	}
}

// There is deliberately no inverse of this.  Inbound guild ranks are left on
// the v29c scale and handed to Client::Handle_OP_GuildInvite unchanged, because
// that handler runs its own GUILD_MEMBER_TI / OFFICER_TI / LEADER_TI conversion
// for every client below RoF and those constants are exactly Trilogy's 0/1/2.
// Pre-converting here would feed an EQEmu rank into that switch, whose default
// arm maps anything it does not recognise to GUILD_RANK_NONE.

/*
** Compiler override to ensure byte-aligned structures.
** All Trilogy network structs must use #pragma pack(1).
*/
#pragma pack(1)

// -------------------------------------------------------------------------
// Login / world-handshake structs
// -------------------------------------------------------------------------

/*
** LoginInfo_Struct
** Opcode (world):  WS_SEND_LOGIN_INFO = 0x5818
** Direction:       client -> world server
** Source:          eqmain.dll 0x100217e0 (the login-server LoginInfo sender)
** Size:            40 bytes (+ variable tail)
**
** The 40-byte crypt[] block is DES-CBC encrypted with the Verant key (see
** trilogy_crypto.h; eqmain.dll 0x100312e0, key schedule and IV both the key).
** Decrypted it yields:
**   char username[20]  at offset 0
**   char password[20]  at offset 20  (the client copies at most 17 bytes)
** The tail is a NUL-terminated server string ("none" when there is none,
** eqmain.dll 0x100485c0) followed by two int32s (a caller value, then 1).
**
** CLIENT DISAGREES: this block goes to the LOGIN server (client opcode 0x0001
** = server LS_OP_LoginInfo 0x0100; 0x0051 in some client modes), not world.  The world's 0x5818 is sent by
** eqgame.exe 0x4e013c as 0xc4 (196) bytes of PLAINTEXT "session\0key\0..."
** (which TrilogyWorldServer::HandleLoginInfo parses).  This struct is used
** only by the EQStream path in world/client.cpp and as the stream-identifier
** signature size.
*/
struct LoginInfo_Struct
{
/*000*/	int8	crypt[40];
/*040*/	int8	unknown[0];	// variable-length: null-terminated server-name tail
/*040*/
};

/*
** EnterWorld_Struct
** Opcode:  OP_ENTERWORLD = 0x0180
** Direction: client -> world server
** Source:  eqgame.exe 0x4d2fb6 / 0x4da043 (client 0x8001): the selected
**          character's name.
** Size:    PC_MAX_NAME_LENGTH (30) bytes
**
** CLIENT DISAGREES: the client sends strlen(name) + 1 bytes, not a fixed 30;
** only the NUL-terminated name at offset 0 is on the wire.
*/
struct EnterWorld_Struct
{
/*000*/	char	name[30];
/*030*/
};

/*
** SessionId_Struct
** Opcode (LS):  LS_SEND_SESSION_ID = 0x0400
** Direction:   login server -> client
** Source:      eqmain.dll 0x10021c20 case 4 (client opcode 0x0004)
**
** Not used to build the packet: TrilogyNet::SessionId does (trilogy_net.h).
** The client does not read fixed offsets.  It reads a NUL-terminated session
** id, then a second NUL-terminated string (kept at 0x10104cec), then an int32
** (0x101258c8), each starting right after the previous one, so the layout
** below is only right for a session_id of exactly 9 characters.
*/
struct SessionId_Struct
{
/*000*/	char	session_id[10];
/*010*/	char	unused[7];
/*017*/	int32	unknown;
/*021*/
};

// -------------------------------------------------------------------------
// Server-list structs (login server -> client)
// Source: eqmain.dll 0x1001f140 (client opcode 0x0046, from 0x100220f0).
//
// CLIENT DISAGREES with the fixed layouts below.  The client reads the packet
// as a stream: int32 count (low 16 bits used; negative = a user-count-only
// update), then per server: name\0, address\0, int8 flag, int32 user count;
// then int32 (0x100f1d2c), string (0x100eca4c), three int32s that it adds
// together (0x100f1160), and a string (0x100ec9cc).  So showusercount (byte 3)
// sits in the ignored high half of the count; ServerListServerFlags'
// unknown[8] is read as the trailing int32 + string + the start of the
// three int32s; and ServerListEndFlags' kunark / velious bytes fall after the
// last field the client reads.
// -------------------------------------------------------------------------

/*
** ServerList_Struct
** Opcode (LS):  LS_SEND_SERVERLIST = 0x4600
** Direction:   login server -> client
*/
struct ServerList_Struct
{
/*000*/	int8	numservers;
/*001*/	int8	unknown1;
/*002*/	int8	unknown2;
/*003*/	int8	showusercount;	// 0xFF=show user count, 0x00=show "UP"
/*004*/	uint8	data[0];		// variable: server entries
/*004*/
};

/*
** ServerListServerFlags_Struct
** Embedded within ServerList server entries.
*/
struct ServerListServerFlags_Struct
{
/*000*/	int8	greenname;
/*001*/	int32	usercount;
/*005*/	int8	unknown[8];
/*013*/
};

/*
** ServerListEndFlags_Struct
** Trailing flags in the ServerList packet.
*/
struct ServerListEndFlags_Struct
{
/*000*/	int32	admin;
/*004*/	int8	zeroes_a[8];
/*012*/	int8	kunark;
/*013*/	int8	velious;
/*014*/	int8	zeroes_b[11];
/*025*/
};

// -------------------------------------------------------------------------
// Character-select structs
// -------------------------------------------------------------------------

/*
** CharacterSelect_Struct
** Opcode:  OP_SendCharInfo = 0x4720  (WS_SEND_CHAR_INFO)
** Direction: world server -> client
** Source:  eqgame.exe 0x496743 jt[11] -> 0x4923c8, which copies the packet to
**          game+0x22400 and reads name (stride 30), class at 310, race (int16)
**          at 320, gender at 540, face at 550, equip[10][9] at 560, cs_colors
**          at 652 and the weapon models at 1032 / 1072, all as declared.
** Size:    1248 bytes
**
** CLIENT DISAGREES: 0x4923c8 copies only 0x494 = 1172 bytes, so the last 76
** bytes of unknown3 are never read (sending 1248 is harmless).  Parts of the
** "unknown" ranges are read: an int16[10] at 1012 (unknown2) goes with race
** and class into 0x431509, and six byte[10] arrays at 1112, 1122, 1132, 1142,
** 1152 and 1162 are copied into the selected character's spawn.
*/
struct CharacterSelect_Struct
{
/*0000*/	char	name[10][30];		// character names (10 slots × 30 chars)
/*0300*/	int8	level[10];
/*0310*/	int8	class_[10];
/*0320*/	int16	race[10];
/*0340*/	char	zone[10][20];		// current zone short-names
/*0540*/	int8	gender[10];
/*0550*/	int8	face[10];
/*0560*/	int8	equip[10][9];		// helm/chest/arm/bracer/hand/leg/boot/wpn1/wpn2
/*0650*/	int8	unknown1[2];
/*0652*/	uint32	cs_colors[10][9];	// RRGGBBAA per slot
/*1012*/	int8	unknown2[20];
	// Weapon model numbers (the N of "ITN"), one per roster slot.  The client's
	// show-selected-character routine (0x4d3940) reads these as int32 from the
	// copy of this packet at game+0x22400 (+0x22808 / +0x22830), sprintf's
	// "IT%d" and attaches the model to the paperdoll; <= 0 empties the hand.
	// Filling them with 0x01010101-style "slot markers" (an older server-side
	// choice) is why the client used to report the char index back in
	// OP_WearChange.
/*1032*/	int32	primary_model[10];
/*1072*/	int32	secondary_model[10];
/*1112*/	int8	unknown3[136];
/*1248*/
};

/*
** CharWeapon_Struct
** Sent alongside SendCharInfo to show weapons on character select screen.
** (not yet confirmed in the client): no client code reading a separate
** weapons packet was found; the char-select paperdoll takes its weapon models
** from CharacterSelect_Struct (+1032 / +1072, 0x4d3940).  Nothing in the
** server uses this struct.
*/
struct CharWeapon_Struct
{
	int16	righthand[10];
	int16	lefthand[10];
};

/*
** NameApproval_Struct
** Opcode:  OP_NAMEAPPROVAL = 0x8b20
** Direction: client -> world (request) / world -> client (response)
** Source:  eqgame.exe 0x4d1166 (sends client 0x208b): name at 0, race at 32,
**          class at 36.
**
** CLIENT DISAGREES: the client sends 0x28 = 40 bytes with race and class as
** int32s at 32 and 36; this struct is 38 bytes with uint8 fields there.
** Reading the low byte would work (both values are small); HandleNameApproval
** does not use this struct and reads only the name at offset 0.
*/
struct NameApproval_Struct
{
/*000*/	char	charname[30];	// proposed character name
/*030*/	uint8	unknown1;
/*031*/	uint8	unknown2;
/*032*/	uint8	race;
/*033*/	uint8	unknown3;
/*034*/	uint8	unknown4;
/*035*/	uint8	unknown5;
/*036*/	uint8	class_;
/*037*/	uint8	unknown6;
/*038*/
};

// -------------------------------------------------------------------------
// Zone-entry structs
// -------------------------------------------------------------------------

/*
** ClientZoneEntry_Struct
** Opcode:  OP_ZoneEntry = 0x2a20
** Direction: client -> zone server
** Source:  eqgame.exe 0x4d4c19 (sends client 0x202a): a 32-byte copy of the
**          character name at offset 4, and at offset 0 the checksum
**          0x4e04a2 computes over those 32 bytes.
** Size:    34 bytes
**
** CLIENT DISAGREES: the client sends 0x24 = 36 bytes (checksum + name[32]),
** not 34.  The zone handles this packet in TrilogyZoneServer; this struct
** only feeds the stream-identifier signature size (see the static_assert).
*/
struct ClientZoneEntry_Struct
{
/*000*/	uint32	unknown00;	// 4-byte prefix before name
/*004*/	char	name[30];	// character name (null-terminated)
/*034*/
};

/*
** ZoneServerInfo_Struct
** Opcode:  OP_ZoneServerInfo = 0x0480
** Direction: world server -> client
** Source:  eqgame.exe 0x496743, client 0x8004: copies 0x82 bytes, connects to
**          the IP string at offset 0 on port ntohs(int16 at +0x80).
** Size:    130 bytes
**
** Layout:
**   buf+0    IP string, NUL-terminated
**   buf+75   zone short name: a server-side choice, the client never reads it
**   buf+128  port in NETWORK byte order (big-endian): the client passes it
**            through ntohs() (wsock32 ordinal 15), so write htons(host_port)
*/
struct ZoneServerInfo_Struct
{
/*000*/	char	ip[75];		// dotted-decimal ASCII e.g. "127.0.0.1\0"
/*075*/	char	zone_name[53];	// zone short name, null-terminated
/*128*/	uint16	port;		// NETWORK byte order (big-endian); use htons(host_port) when setting
/*130*/
};

/*
** ZoneUnavail_Struct
** Opcode:  OP_ZoneUnavail = 0x0580
** Direction: world server -> client
** Source:  EQEmu's own ZoneUnavail_Struct (eq_packet_structs.h), byte-identical;
**          the client reads none of it (below), so the layout is a server choice.
** Size:    24 bytes
**
** Decorative.  The v29c handler at eqgame.exe 0x49c732 reads nothing out of the
** payload — it sets ds:0x6b61b4=1 ("That zone is unavailable." on the char-select
** screen) and clears ds:0x6b6490 (re-enables char-select clicks), then returns.
** A zeroed payload would do just as well.  We fill the name in anyway so
** packet logs are readable.
*/
struct ZoneUnavail_Struct
{
/*000*/	char	zonename[16];
/*016*/	int16	unknown[4];
/*024*/
};

/*
** ServerZoneEntry_Struct
** Opcode:  OP_ZoneEntry = 0x2a20
** Direction: zone server -> client (and client -> zone server during zone-in)
** Source:  eqgame.exe 0x496743 jt[5]: rejects any length but 0x138 and checks
**          bytes [0..3] against the CRC (0x4e04a2) of the 0x134 bytes from
**          offset 4; 0x4b03eb then builds the player from offset 4.  Confirmed
**          there: name 5, zone 35, y/x/z/heading 56-68, guildeqid 148, class
**          157, race 158, gender 160, level 161, walk/runspeed 236/240,
**          Surname 280, deity 302.  The entity id is the int32 at 132: left 0
**          on purpose, HandleZoneInComplete's type 0x10 appearance finds the
**          player as spawn 0 and gives it its id.
** Size:    312 bytes
**
** Server fills this after loading PlayerProfile and sends it to spawn the
** entering character in the zone.  The client's own 0x2a20 on connect is a
** different, 36-byte payload: checksum[4] + name[32] at offset 4, CRC over the
** 32 name bytes (eqgame.exe 0x4d4c19; see ClientZoneEntry_Struct).
** SetEQChecksum() writes CRC of bytes [4..311] into bytes [0..3].
*/
struct ServerZoneEntry_Struct
{
/*000*/	int8	checksum[4];
/*004*/	int8	sze_unknown1;
/*005*/	char	name[30];
/*035*/	char	zone[15];
/*050*/	int8	sze_unknown2[6];
/*056*/	float	y;
/*060*/	float	x;
/*064*/	float	z;
/*068*/	float	heading;
/*072*/	int8	sze_unknown3[76];
/*148*/	int16	guildeqid;
/*150*/	int8	sze_unknown3_78[3];
/*153*/	int8	sze_unknown_add[4];	// [3]=0 normal, 1=name as dead, 2=death on zone-in
/*157*/	int8	class_;
/*158*/	int16	race;
/*160*/	int8	gender;
/*161*/	int8	level;
/*162*/	int8	sze_unknown5[2];
/*164*/	int8	pvp;
/*165*/	int8	sze_unknown5_2_1[2];
/*167*/	int8	face;
/*168*/	int8	helmet;			// helmet material type
/*169*/	int8	sze_unknown5_2_2[6];
/*175*/	int8	left_hand;		// left weapon material
/*176*/	int8	right_hand;		// right weapon material
/*177*/	int8	sze_unknown5_2_3[3];
/*180*/	uint32	helmcolor;		// RGBA
/*184*/	int8	sze_unknown5_2_4[32];
/*216*/	int8	npc_armor_graphic;	// 0xFF=Player, 0=none, 1=leather, 2=chain, 3=plate
/*217*/	int8	sze_unknown5_2_5[19];
/*236*/	float	walkspeed;
/*240*/	float	runspeed;
/*244*/	int8	sze_unknown6[12];
/*256*/	int8	anon;
/*257*/	int8	sze_unknown6_13[23];
/*280*/	char	Surname[20];		// PC_SURNAME_LENGTH = 20
/*300*/	int8	sze_unknown_add2[2];
/*302*/	int16	deity;
/*304*/	int8	sze_unknown_add2_1[8];
/*312*/
};

/*
** NewZone_Struct
** Opcode:  OP_NewZone = 0x5b20
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 jt[12] copies 0x174 bytes into its zone record
**          at 0x6b65dc and reads fog colours 231/235/239, fog clips 244/260,
**          sky 330 and minclip/maxclip 364/368 from there.
** Size:    372 bytes
**
** The safe point is Y first: 0x414e9b moves the player to it by copying 344
** into the player's Y and 348 into X (the slots /loc prints first and second,
** 0x4a93b9).  The client goes there by itself when the player drops below
** underworld (0x415083); 0x2420 only reports it.
*/
struct NewZone_Struct
{
/*000*/	char	char_name[30];
/*030*/	char	zone_short_name[15];
/*045*/	int8	unknown045[5];
/*050*/	char	zone_long_name[180];
/*230*/	int8	zonetype;
/*231*/	int8	fog_red[4];
/*235*/	int8	fog_green[4];
/*239*/	int8	fog_blue[4];
/*243*/	int8	unknown243;
/*244*/	float	fog_minclip[4];
/*260*/	float	fog_maxclip[4];
/*276*/	float	gravity;			// 0.4f = normal EQ gravity; 0 = zero-g / moon-jump
/*280*/	int8	unknown280[50];
/*330*/	int8	sky;
/*331*/	float	unknown331;
/*335*/	int8	unknown335[9];
/*344*/	float	safe_y;
/*348*/	float	safe_x;
/*352*/	float	safe_z;
/*356*/	int8	unknown356[4];
/*360*/	float	underworld;
/*364*/	float	minclip;
/*368*/	float	maxclip;
/*372*/
};

// -------------------------------------------------------------------------
// Spawn / entity structs
// -------------------------------------------------------------------------

/*
** Spawn_Struct
** Opcode:  OP_ZoneSpawns = 0x6121 (array), OP_NewSpawn = 0x4921 (single)
** Direction: zone server -> client
** Source:  eqgame.exe 0x4a39e3, which unpacks one spawn for both 0x4921
**          (0x49286e) and 0x6121 (0x492ada splits the inflated buffer into
**          168-byte NewSpawn_Struct entries); it reads this struct from 4
**          bytes in, past ns_unknown1.  Offsets below are confirmed there.
** Size:    164 bytes
**
** The client also reads nine int32 tints from 12 (equipcolors[7] plus the
** first 8 bytes of s_unknown1a), a signed speed byte at 48 (like anim_type in
** SpawnPositionUpdate_Struct), face at 90, cur_hp at 68 as a signed byte only,
** guildrank at 150 as an int16, and deity at 152 as an int16 (so
** unknown163[0] must stay 0).  Names longer than 28 chars show "NameTooLong".
**
** CLIENT DISAGREES on the delta bitfield: 0x4a3717 reads it as 11/11/10 bits
** with no spacers, exactly as in SpawnPositionUpdate_Struct below.  The server
** never writes these deltas (they go out as 0), so the wire is unaffected.
**
** NOTE on velocity bitfield: the deltaY/Z/X packed sint32 uses C bitfield
** packing.  Phase 4 encode/decode handlers MUST use explicit bit manipulation
** rather than relying on struct bitfield layout (compiler-dependent behaviour
** in packed structs).
*/
struct Spawn_Struct
{
/*000*/	float	size;
/*004*/	float	walkspeed;
/*008*/	float	runspeed;
/*012*/	int32	equipcolors[7];		// RGBA armour tints
/*040*/	int8	s_unknown1a[9];
/*049*/	int8	heading;
/*050*/	int8	deltaHeading;		// signed
/*051*/	int16	y_pos;				// signed fixed-point
/*053*/	int16	x_pos;				// signed fixed-point
/*055*/	int16	z_pos;				// signed fixed-point
/*057*/	int32	deltaY:10,			// velocity Y (signed 10-bit)
				spacer1:1,
				deltaZ:10,			// velocity Z (signed 10-bit)
				spacer2:1,
				deltaX:10;			// velocity X (signed 10-bit)
/*061*/	int8	s_unknown2[1];
/*062*/	int16	spawn_id;
/*064*/	int16	body_type;			// TBodyType
/*066*/	int16	pet_owner_id;
/*068*/	int16	cur_hp;				// signed
/*070*/	uint16	GuildID;
/*072*/	int8	race;
/*073*/	int8	NPC;				// 0=Player, 1=NPC, 2=PC Corpse, 3=NPC Corpse
/*074*/	int8	class_;
/*075*/	int8	gender;
/*076*/	int8	level;
/*077*/	int8	invis;
/*078*/	int8	unknown078;
/*079*/	int8	pvp;
/*080*/	int8	anim_type;
/*081*/	int8	light;
/*082*/	int8	anon;
/*083*/	int8	AFK;
/*084*/	int8	s_unknown5_2;
/*085*/	int8	LD;
/*086*/	int8	GM;
/*087*/	int8	s_unknown5_5;
/*088*/	int8	npc_armor_graphic;	// 0xFF=Player, 0=none, 1=leather, 2=chain, 3=plate
/*089*/	int8	npc_helm_graphic;
/*090*/	int8	face;				// 0-9; 0x4a39e3 copies it to actor +0xa3
/*091*/	int8	equipment[9];		// helm/chest/arm/bracer/hand/leg/boot/wpn1/wpn2
/*100*/	char	name[30];
/*130*/	char	Surname[20];
/*150*/	int8	guildrank;			// GUILDRANK: -1=Unknown, 0=Member, 1=Officer, 2=Leader
/*151*/	int8	unknown161;
/*152*/	int8	deity;
/*153*/	int8	unknown163[11];
/*164*/
};

/*
** NewSpawn_Struct
** Opcode:  OP_NewSpawn = 0x4921
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 case 0x2149 -> 0x49286e: 0x4a38d0 decodes 42
**          dwords (168 bytes) in place, then 0x4a39e3 reads the spawn from
**          offset 4.
** Size:    168 bytes (4 header + 164 Spawn_Struct)
*/
struct NewSpawn_Struct
{
/*000*/	int32		ns_unknown1;
/*004*/	Spawn_Struct	spawn;
/*168*/
};

/*
** DeleteSpawn_Struct
** Opcode:  OP_DeleteSpawn = 0x2b20
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 jt[6] looks the entity up by the int32 at
**          offset 0 (0x4b1416), so the first two bytes of ds_unknown1 must
**          stay 0.  The client's own 0x2b20 is that 4-byte id alone (0x4d5d0f).
** Size:    6 bytes (not yet confirmed in the client: the handler never
**          checks the length)
*/
struct DeleteSpawn_Struct
{
/*000*/	int16	spawn_id;
/*002*/	int32	ds_unknown1;
/*006*/
};

/*
** GuildsListEntry_Struct / GuildsList_Struct
** Opcode:  OP_GuildsList = 0x9221
** Direction: world server -> client (at char-select, in response to client request)
** Source:  eqgame.exe 0x496743 case 0x2192: (len - 4) / 60 entries, capped at
**          0x200, copied from offset 4.  0x4dfe8d matches guild_id at 0 and
**          reads exists as an int32 at 40; the name printed is at 4.
** Size:    GuildsListEntry_Struct = 60 bytes
**          GuildsList_Struct      = 4 + 60 * MAX_GUILDS = 30724 bytes
**
** The client uses this table to map the uint16 GuildID in Spawn_Struct to a guild
** tag string shown above the entity's name.  Without it the GuildID byte is
** unmapped and no tag is rendered.  Empty slots use guild_id=0xFFFFFFFF, exists=0
** and 0xFF/0x00 fill bytes; the fill is the server's own choice, since the client
** reads only guild_id, name and the exists dword (see FillGuildsListEntry).
*/
static constexpr uint32_t MAX_GUILDS = 512;

struct GuildsListEntry_Struct
{
/*00*/	int32	guild_id;        // 0xFFFFFFFF if slot empty
/*04*/	char	name[32];        // guild tag (null-padded)
/*36*/	uint8	unknown1[4];     // 0xFF fill
/*40*/	uint8	exists;          // 1 if entry valid, 0 if empty
/*41*/	uint8	unknown2[7];     // 0x00 fill
/*48*/	uint8	unknown3[4];     // 0xFF fill
/*52*/	uint8	unknown4[8];     // 0x00 fill
/*60*/
};

struct GuildsList_Struct
{
/*00000*/	uint8	head[4];
/*00004*/	GuildsListEntry_Struct Guilds[MAX_GUILDS];
/*30724*/
};

// Fill one guilds-table slot.  Both senders of the 0x9221 table — world at
// char-select, and the zone when the client asks for it again with 0x2821 —
// must lay a slot out identically, so the pattern lives here rather than being
// written out twice and drifting.
// Empty slots use guild_id = 0xFFFFFFFF and exists = 0.  The 0xFF/0x00 fill is
// a server-side choice the client never reads, except that exists is read as an
// int32 (eqgame.exe 0x4dfe8d), so unknown2's first three bytes must stay 0.
static inline void FillGuildsListEntry(GuildsListEntry_Struct& e,
                                       uint32 guild_id, const char* guild_name)
{
	const bool exists = (guild_name != nullptr && guild_name[0] != '\0');
	e.guild_id = exists ? static_cast<int32>(guild_id) : static_cast<int32>(0xFFFFFFFF);
	memset(e.name, 0, sizeof(e.name));
	if (exists) {
		strncpy(e.name, guild_name, sizeof(e.name) - 1);
	}
	memset(e.unknown1, 0xFF, sizeof(e.unknown1));
	e.exists = exists ? 1 : 0;
	memset(e.unknown2, 0x00, sizeof(e.unknown2));
	memset(e.unknown3, 0xFF, sizeof(e.unknown3));
	memset(e.unknown4, 0x00, sizeof(e.unknown4));
}

/*
** GuildCommand_Struct
** Opcode:  OP_GuildInvite = 0x1721 (bidirectional), OP_GuildRemove = 0x1921
**          (client -> zone)
** Size:    68 bytes
** Source:  eqgame.exe senders 0x4c9ef6 (/guildinvite) and 0x4ca148
**          (/guildremove), both 0x44 bytes; incoming invite handler
**          0x496743 jt[68] -> 0x491272.
**
** Field ORDER is the one thing here worth stating carefully.  The client
** settles it both ways: its senders fill othername (offset 0) with the TARGET
** and myname (offset 30) with the SENDER, and 0x491272 only acts on an invite
** whose offset 0 is the local player, printing offset 30 as the inviter.  That
** is also the modern EQEmu GuildCommand_Struct layout.  Both senders store the
** guild id as an int16 and never write 62-63, so unknown[] is stack garbage.
** On remove, rank is the remover's own rank; on invite, the rank offered.
** The inbound handlers do not rely on this: they identify the sender by
** matching either name field against the session's own character, so a
** swapped client would still be read correctly.
*/
struct GuildCommand_Struct
{
/*00*/	char	othername[PC_MAX_NAME_LENGTH];	// invite: invitee, remove: member being removed
/*30*/	char	myname[PC_MAX_NAME_LENGTH];	    // the player who typed the command
/*60*/	int16	guildeqid;
/*62*/	uint8	unknown[2];	                    // invite: 0x0000; remove: 0x02,0x56 observed
/*64*/	int32	rank;	                        // GUILDRANK: 0=Member, 1=Officer, 2=Leader
/*68*/
};

/*
** GuildMOTD_Struct
** Opcode:  OP_GuildMOTD = 0x0322  (client -> zone)
** Size:    548 bytes
** Source:  eqgame.exe 0x4a54c8, the client's own /guildmotd handler.  It builds
**          a 0x224-byte buffer, copies the sender's name to offset 0, stores
**          the guild id as an int32 at 0x20, and formats "%s - %s" (name, text)
**          into offset 0x24 before sending opcode 0x0322.  0x4d5d0f sends the
**          same 0x224 bytes with the text left empty.
**
** An empty motd is the request form: the client only appends text when its
** guild rank is above member, and sends the packet either way.
*/
struct GuildMOTD_Struct
{
/*000*/	char	name[32];	// the player who typed the command
/*032*/	int32	guildid;
/*036*/	char	motd[512];	// "<Name> - <text>", empty when only asking
/*548*/
};

/*
** GuildInviteAccept_Struct
** Opcode:  OP_GuildInviteAccept = 0x1821  (client -> zone)
** Size:    68 bytes — same length as GuildCommand_Struct, different layout
** Source:  eqgame.exe senders 0x4818cb (accept/decline buttons), 0x481474
**          (invite window timed out) and 0x491272 (automatic answers), all
**          0x44 bytes: inviter at 0, own name at 30, response int32 at 60,
**          guild id int16 at 64.
**
** response: 0/1/2 = accept at the GUILDRANK offered in the invite, 3 = already
** in another guild (0x491272), 4 = the invite window timed out (0x481474) or
** was already open (0x491272), 5 = declined, by click (0x4818cb) or
** automatically (0x491272), 10-12 = already at that rank (0x491272).
** Anything other than 0/1/2 is a refusal.
*/
struct GuildInviteAccept_Struct
{
/*00*/	char	inviter[PC_MAX_NAME_LENGTH];
/*30*/	char	new_member[PC_MAX_NAME_LENGTH];
/*60*/	int32	response;
/*64*/	int32	guildeqid;
/*68*/
};

/*
** SpawnAppearance_Struct
** Opcode:  OP_SpawnAppearance = 0xf520
** Direction: zone server -> client (and client -> server for self)
** Source:  eqgame.exe 0x496743 case 0x20f5 -> 0x4939eb copies 0xc bytes, finds
**          the spawn by the int32 at 0 (so unknown1 must stay 0) and switches
**          on the int16 type at 4 with parameter at 8.  The client sends the
**          same 12 bytes (e.g. 0x4a4f81).
** Size:    12 bytes
*/
struct SpawnAppearance_Struct
{
/*000*/	int16	spawn_id;
/*002*/	int8	unknown1[2];
/*004*/	int16	type;				// TSpawnAppearanceType
/*006*/	int8	unknown2;
/*007*/	int8	unknown4;
/*008*/	int32	parameter;
/*012*/
};

/*
** Illusion_Struct
** Opcode:  OP_Illusion = 0x9120
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 jt[28]: finds the entity by the name at 0
**          (0x4b1435), then reads race at 62, gender at 64, texture at 66,
**          helm at 68 and face at 70 (-1 keeps race/helm/face).  It has no
**          length check; 72 bytes covers the last field it reads.
** Size:    72 bytes
**
** The client identifies the target entity by NAME (not spawn_id), reading the
** name field as a null-terminated string from offset 0.  The handler reads
** nothing from 16 to 61, so names longer than 15 chars can run on into
** unknown016-028 — the client handles this gracefully.
** Do NOT use strncpy to fill name; use the raw-buffer helper to write the full
** null-terminated name so long-named NPCs (e.g. "Priest of Discord") match.
** jackbauer at offset 48 must always be 24 or the client ignores the packet.
** CLIENT DISAGREES: the jt[28] handler never reads offset 48 at all; the
** server writes 24 there anyway.
** race/gender/texture/helm/face are int16.
*/
struct Illusion_Struct
{
/*000*/	char	name[16];		// name of entity to re-skin
/*016*/	int8	unknown016[4];
/*020*/	int8	unknown020[4];
/*024*/	int8	unknown024[4];
/*028*/	int8	unknown028[2];
/*030*/	char	target[16];		// same as name (self-cast illusion design)
/*046*/	int8	unknown046[2];
/*048*/	int16	jackbauer;		// always 24
/*050*/	int16	unknown050;
/*052*/	int16	unknown052;
/*054*/	int16	unknown054;
/*056*/	int8	unknown056[4];
/*060*/	int8	unknown060[2];
/*062*/	int16	race;
/*064*/	int16	gender;
/*066*/	int16	texture;
/*068*/	int16	helm;
/*070*/	int16	face;
/*072*/
};

/*
** SpawnPositionUpdate_Struct
** Used as element of SpawnPositionUpdates_Struct (OP_MobUpdate = 0xa120)
** and as the payload for OP_ClientUpdate = 0xf320.
** Source:  eqgame.exe 0x496743 case 0x20f3 (= 0xf320): spawn id int16 at 0,
**          then 0x4a3717 reads offsets 2-14.  The client sends its own 0xf320
**          as 15 bytes (0x4d5d0f).
** Size:    15 bytes
**
** NOTE: same velocity bitfield caveat as Spawn_Struct — use explicit bit ops.
**
** The delta bitfield below is declared with 10-bit fields and spacer bits,
** and that is WRONG.  There are no spacer bits: the client reads three
** signed fields of 11 / 11 / 10 bits, which is what makes them add to 32.
** Confirmed in eqgame.exe — encoder at 0x4a36b4 masks with 0x7ff and shifts
** by 11 twice; decoder at 0x4a3807 sign-extends bits 0-10 and 11-21 from
** 0x400 and bits 22-31 from 0x200.  Units are EQ-units-per-tick x 16.
**
** Never read or write these members directly.  Use ReadDeltaBitfield /
** WriteDeltaBitfield in trilogy_zone.cpp, which encode the real widths;
** the declaration is kept only so the struct's size and field order stay
** self-documenting.  Writing 10-bit values into the 11-bit slots leaves the
** sign bit clear and turns every negative delta into a large positive one.
*/
struct SpawnPositionUpdate_Struct
{
/*000*/	int16	spawn_id;
/*002*/	int8	anim_type;			// signed
/*003*/	int8	heading;
/*004*/	int8	delta_heading;		// signed
/*005*/	int16	y_pos;				// signed
/*007*/	int16	x_pos;				// signed
/*009*/	int16	z_pos;				// signed
/*011*/	int32	delta_y:10,			// REALLY 11 bits — see note above
				spacer1:1,			// REALLY the sign bit of delta_y
				delta_z:10,			// REALLY 11 bits
				spacer2:1,			// REALLY the sign bit of delta_z
				delta_x:10;
/*015*/
};

/*
** SpawnPositionUpdates_Struct
** Opcode:  OP_MobUpdate = 0xa120
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 case 0x20a1 (= 0xa120): int32 count at 0
**          (clamped to (len - 4) / 15), then count 15-byte updates from
**          offset 4, each applied by 0x491075.
*/
struct SpawnPositionUpdates_Struct
{
/*000*/	int32				num_updates;
/*004*/	SpawnPositionUpdate_Struct	spawn_update[0];
/*004*/
};

/*
** TimeOfDay_Struct
** Opcode:  OP_TimeOfDay = 0xf220
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 jt[53] copies 6 bytes: hour, minute, day,
**          month bytes at 0-3, year int16 at 4.
** Size:    6 bytes
*/
struct TimeOfDay_Struct
{
/*000*/	int8	hour;
/*001*/	int8	minute;
/*002*/	int8	day;
/*003*/	int8	month;
/*004*/	int16	year;
/*006*/
};

/*
** Stamina_Struct
** Opcode:  OP_Stamina = 0x5721
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 case 0x2157 (= 0x5721): food int16 at 0 and
**          water int16 at 2 (each clamped to 0..32000); fatigue is read as
**          a signed byte at 4 and passed to 0x480dfb.
** Size:    8 bytes (3 fields + 2 padding; not yet confirmed in the client:
**          the handler never checks the length and reads nothing past 4)
*/
struct Stamina_Struct
{
/*000*/	int16	food;		// 6000=full, 0=starving
/*002*/	int16	water;		// 6000=full, 0=parched
/*004*/	int16	fatigue;	// 0=rested, 100=exhausted
/*006*/	int16	unknown006;
/*008*/
};

// -------------------------------------------------------------------------
// Player Profile (8104 bytes)
// -------------------------------------------------------------------------

/*
** SpellBuff_Struct  (10 bytes)
** Embedded in PlayerProfile_Struct::buffs[BUFF_COUNT].
** Source:  eqgame.exe 0x4251b9 (copies the 10-byte entry at profile-object
**          +0x284 + slot*10, i.e. PP 648) and 0x496743 case 0x2132 (matches
**          byte 0 and spellid at +4): size and spellid offset confirmed.
*/
struct SpellBuff_Struct
{
/*000*/	int8	visable;		// 0=not visible, 1=visible+permanent, 2=visible+timed
/*001*/	int8	level;			// caster level
/*002*/	int8	bard_modifier;
/*003*/	int8	b_unknown3;
/*004*/	int16	spellid;
/*006*/	int32	duration;		// in ticks
/*010*/
};

/*
** ItemProperties_Struct  (10 bytes)
** Embedded in PlayerProfile_Struct inventory property arrays.
** Source:  eqgame.exe 0x4ce8c0 (0x2e20 upload builder): 10-byte stride at PP
**          348; it zeroes bytes 0 and 2 of empty slots and copies 10 bytes
**          from the item for filled ones.  Byte 2 as charges is not yet
**          confirmed in the client.
*/
struct ItemProperties_Struct
{
/*000*/	int8	unknown01[2];
/*002*/	int8	charges;		// signed: -1=unlimited
/*003*/	int8	unknown02[7];
/*010*/
};

/*
** PlayerProfile_Struct
** Opcode:  OP_PlayerProfile = 0x2d20
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 jt[7] (client 0x202d): inflates the packet,
**          requires exactly 0x1fa8 = 8104 bytes, checks the checksum of bytes
**          4..8103 (0x4e04a2) against the first dword, then copies those 8100
**          bytes into the client's profile object, so profile-object offsets
**          run 4 behind the PP offsets below.  The client uploads the same
**          8104-byte layout as 0x2e20 (0x4ce8c0).
** Size:    8104 bytes
**
** Buffer-over-read guard: when encoding, iterate ONLY up to the Trilogy
** constants (SPELL_BOOK_SIZE=256, BUFF_COUNT=15, etc.), never the larger
** EQEmu server-side maximums.
*/
struct PlayerProfile_Struct
{
/*0000*/	int8	checksum[4];
/*0004*/	char	name[30];
/*0034*/	char	Surname[20];
/*0054*/	int8	gender;
/*0055*/	int8	deity;
/*0056*/	int16	race;
/*0058*/	int8	class_;
/*0059*/	int8	pp_unknown3;
/*0060*/	int8	level;
/*0061*/	int8	pp_unknown4[3];
/*0064*/	int32	exp;
/*0068*/	int16	trainingpoints;
/*0070*/	int16	mana;
/*0072*/	int8	face;
/*0073*/	int8	unknown0073[47];
/*0120*/	int16	cur_hp;
/*0122*/	int8	pp_unknown7;
/*0123*/	int8	STR;
/*0124*/	int8	STA;
/*0125*/	int8	CHA;
/*0126*/	int8	DEX;
/*0127*/	int8	INT;
/*0128*/	int8	AGI;
/*0129*/	int8	WIS;
/*0130*/	int8	languages[24];
/*0154*/	int8	pp_unknown8_2[14];
/*0168*/	uint16	inventory[30];
/*0228*/	uint32	inventoryitemPointers[30];	// zero-fill: client-side pointers
/*0348*/	ItemProperties_Struct	invItemProprieties[30];
/*0648*/	SpellBuff_Struct	buffs[15];		// BUFF_COUNT=15, 150 bytes
/*0798*/	uint16	containerinv[80];
/*0958*/	uint16	cursorbaginventory[10];
/*0978*/	ItemProperties_Struct	bagItemProprieties[80];
/*1778*/	ItemProperties_Struct	cursorItemProprieties[10];
/*1878*/	int16	spell_book[256];			// SPELL_BOOK_SIZE=256
/*2390*/	int16	spell_memory[8];			// SPELL_MEMORY_SIZE=8
/*2406*/	int8	pp_unknown10[2];
/*2408*/	float	y;
/*2412*/	float	x;
/*2416*/	float	z;
/*2420*/	float	heading;
/*2424*/	char	current_zone[15];
/*2439*/	int8	pp_unknown13[21];
/*2460*/	int32	platinum;
/*2464*/	int32	gold;
/*2468*/	int32	silver;
/*2472*/	int32	copper;
/*2476*/	int32	platinum_bank;
/*2480*/	int32	gold_bank;
/*2484*/	int32	silver_bank;
/*2488*/	int32	copper_bank;
/*2492*/	int32	platinum_cursor;
/*2496*/	int32	gold_cursor;
/*2500*/	int32	silver_cursor;
/*2504*/	int32	copper_cursor;
/*2508*/	int8	skills[74];
/*2582*/	int8	unknown2582[34];
/*2616*/	int8	test_unknown;
/*2617*/	int8	unknown2617[16];			// Keep the bytes up to 2652 zero.  PP 2652 (profile-object +0xa58) is the boat / vehicle name: when it is non-empty, eqgame.exe 0x4d5968 sends 0x0e40 ("SENDING OUT A MSG LOCATE VEHICLE", the name as payload) during zone-in, and the 0xa220 handler (0x496743 jt[34]) compares its 64-byte name against the same field ("You don't have a ticket", vehicle transfer).  That the zone-in then stalls until answered (with a ~60 s timeout) is not yet confirmed in the client. Byte 2632 is the 0xFF terminator the client writes at the end of its innate/skill block (seen in client 0x2e20 uploads; the code that writes it is not yet confirmed in the client).
/*2633*/	uint16	air_supply;					// Breath meter, in the client's own units.  Drowning is client-authoritative on v29c: the client counts this down while submerged and reports the damage back as OP_Action (0x5820) type 0xFB; nothing server-side tracks it.  The client re-fills the value on its own once your head is above water, but at zone-in it seeds from THIS field — so shipping 0 here makes anyone who arrives underwater drown instantly (qeynos -> qcat aqueduct: 185 dmg/tick, 10 ticks, then a client-reported OP_Death).  Same role as air_remaining in the Titanium PP (@14900).  In eqgame.exe it is a signed BYTE at profile-object +0xa45 (= PP 2633; the high byte is unused): ProcessAirSupply (0x425867) refills it to the maximum from 0x41ba4e when 0x425817 returns 1, otherwise counts it down and, at < 1, sends the 0xFB OP_Action through 0x4247f0; 0x4158dc rescales it when the maximum changes and draws the breath bar from it.  Offset pinned 2026-08-27 from a client PP upload (0x2e20): the ONLY byte the client writes anywhere in 2582..2743, sitting immediately after the 0xFF at 2632.  Observed at-rest (on land) value: 45.
/*2635*/	int8	unknown2635[109];			// 2635..2743.  PP 2652 holds the boat / vehicle name: eqgame.exe 0x4c71a3 reads the string at profile-object +0xa58 and looks the boat up ("No ticket found for the %s").  The rest (texture / height / width / length / view_height / pad, by analogy with another client's layout) is not yet confirmed in the client, and byte 2648 in particular must stay 0 (see above).
/*2744*/	int8	autosplit;
/*2745*/	int8	unknown2745[3];
/*2748*/	int8	pk_acknowledge;				// NOT the PVP flag, and not a PK-dialog answer.  eqgame.exe keeps a DWORD at profile-object +0xab8 (= PP 2748..2751, so 2749-2751 must stay zero): the 0x8c21 (/becomenpc) handler (0x496743 case 0x218c, "You are now able to kill anyone...") sets it to 1, and it is read by CastSpell 0x41f381 (== 1 skips the "Insufficient Mana" check), the spell-effect applier 0x420505, and the attack/target checks 0x4b2303 / 0x4b2561.  Answering the "ARE YOU SURE you wish to be player kill (Pkill)..." dialog (0x4818cb) only sends 0x21cf with no payload and does not touch it.  CLIENT DISAGREES: the field keeps the name pk_acknowledge (client-written PK answer, gates nothing); the server never sets it and ships 0.  The live PVP flag is `pvp` at 4171.
/*2749*/	int8	unknown2749[3];
/*2752*/	uint32	mend_timer_ms;				// Milliseconds left on the Mend reuse timer.  At zone-in eqgame.exe 0x4b0b2b reads profile-object +0xabc (= PP 2752; object offsets run 4 behind) and sets the Mend ready time ds:0x6e106c = now + this — the same global the Mend button sets on use (0x41d87a, skill 32) and compares with the clock to light the button up again (0x4266ea).  Zero means ready, which is why Mend always came back ready after a zone.
/*2756*/	int8	unknown2756[8];
/*2764*/	int8	gm;
/*2765*/	int8	unknown2765[23];
/*2788*/	int8	discplineAvailable;			// Discipline / expansion-feature BITFIELD, not a boolean: it is more than the "must be non-zero or the client won't send 0xe621" gate; eqgame.exe has three separate accessors over this byte and they gate different classes.  Bit 0 (`0x4197a7`, `& 1`): base tier — the /discipline handler's very first test is `cmp DWORD PTR [player+0xae0],0` (0x4a5993, i.e. struct 2788 read as a dword, so the three pad bytes must stay zero) and it returns silently when clear, which is why warrior/monk/rogue disciplines were inert.  Bit 1 (`0x4197b2`, `& 2`): hybrid tier — Paladin/Ranger/Shadowknight/Bard route through `0x4a31a5`, which needs `[player+0xae0] >= 2` (or one of two client expansion globals set).  Bit 2 (`0x4197bf`, `& 4`): Beastlord tier, checked at 0x4a59ca.  Side effect worth knowing: any non-zero value also raises the client's own level cap from 50 to 60 (`0x4a22c0`: `push 0x32` default, `push 0x3c` when this field is set) and feeds a 51/56/60 counter at 0x4270e4.  We ship 7 (all three tiers) — see SendPlayerProfile.
/*2789*/	int8	unknown2789[23];			// The first THREE of these must stay zero: 2788 is read as a DWORD by the /discipline gate above, so a stray byte in 2789-2791 would turn the bitfield into garbage (still non-zero, so bit 0 keeps working, but `>= 2` and `& 4` would answer for the wrong tiers).
/*2812*/	int32	hungerlevel;
/*2816*/	int32	thirstlevel;
/*2820*/	int8	unknown2820[24];
/*2844*/	char	bind_point_zone[20];
/*2864*/	char	start_point_zone[4][20];
/*2944*/	ItemProperties_Struct	bankinvitemproperties[8];
/*3024*/	ItemProperties_Struct	bankbagitemproperties[80];
/*3824*/	int8	unknown3824[8];
/*3832*/	float	bind_location[3][5];		// [coord][slot], coord y=0,x=1,z=2 (20-byte rows); slot 0 goes with bind_point_zone, 1-4 with start_point_zone.  Char-create 0x47f019 fills all 15 floats from profile-object +0xef4 (= PP 3832).  The client goes to slot 0 when it gates (0x420505), dies (0x48048e) or takes a translocate to bind (0x495996).
/*3892*/	int8	unknown3892[20];
/*3912*/	int32	bankinvitemPointers[8];		// zero-fill: client-side pointers
/*3944*/	int8	unknown3944[12];
/*3956*/	int32	time1;						// Purpose unknown; eqgame.exe 0x47eb8e (builds a fresh profile object) stores time(NULL) (0x5213e9) at profile-object +0xf70 = PP 3956, and no client read of it was found.  NOT birthday — 2026-08-15 sigil probe wrote 946684800 (2000-01-01) here and /played displayed "Character created: Jan 1, 2005" (from time2), confirming this slot is not read by /played.
/*3960*/	int8	unknown3960[20];
/*3980*/	int16	bank_inv[8];
/*3996*/	int16	bank_cont_inv[80];
/*4156*/	int8	deity_wire;					// Deity displayed by the char sheet (raw EQEmu ID 140 or 201-216). Confirmed by capturing the CharCreate payload: client picks Innoruuk -> payload byte 4152 (= struct byte 4156) = 0xCE (206).
/*4157*/	int8	unknown4157;				// Padding byte adjacent to deity_wire.
/*4158*/	int16	guildid;
/*4160*/	int32	birthday_time;				// Unix timestamp of character creation, drives the "Character created:" line in `/played`.  Confirmed 2026-08-15 by sigil probe: wrote 1104537600 here, client displayed "Character created: Jan 1, 2005".
/*4164*/	int32	time_played_min;			// Total minutes played across all sessions, drives the "You have played this character for:" line in `/played`.  Confirmed 2026-08-15 by sigil probe (int32 sigil = 4164 planted here, client displayed "2 days, 21 hours and 24 minutes" = 4164 min).  Occupies the first 4 bytes of the former `unknown4164[6]` block, leaving 2 padding bytes before fatigue at 4170.
/*4168*/	int8	unknown4168[2];				// Padding bytes between time_played_min and fatigue (formerly the tail of unknown4164[6]).
/*4170*/	int8	fatigue;
/*4171*/	int8	pvp;						// The client's own copy of the PVP flag, and the only PP byte it associates with PVP.  Pinned 2026-09-06 from eqgame.exe: the OP_SpawnAppearance type 4 (AppearanceType::PVP) handler at 0x493a64 writes the parameter byte to the mob object AND, when the mob is the local player, mirrors it to profile-object +0x1047 — which is PP byte 4171 (player-object offsets run 4 behind PP struct offsets; see the deity/guildid confirmations above).  Sits between `fatigue` and `anon`, exactly where the Titanium profile puts `pvp`.
/*4172*/	int8	unknown4172;
/*4173*/	int8	anon;
/*4174*/	int8	gm_flag;					// The byte that unlocks the in-client GM console.  NOT the `gm` field at 2764 — that one is what we have always called gm, and nothing in the client reads it: the only client access is the 0x2e20 upload builder 0x4ce8c0, which writes profile-object +0xac8 (= PP 2764) as 1 when this byte or entity+0xf1 is set, else 0.  Pinned 2026-09-06 from eqgame.exe: at 0x4b0a2d the local player's entity copies profile-object byte 0x104a into entity+0xf1, and entity+0xf1 is the gate every GM entry point tests — the GM console toggle at 0x4c2928 and the /praise, /warn, /edit and /private handlers at 0x4a91b3..0x4a86f6.  Profile-object offsets run 4 behind PP struct offsets (see deity/guildid above), so 0x104a is PP byte 4174.  Corroborated by position: Titanium's profile has pvp, anon, gm, guildrank in that order, and this byte sits directly before guildrank at 4175.
/*4175*/	int8	guildrank;		// GUILDRANK: 0=Member, 1=Officer, 2=Leader
/*4176*/	int8	drunkeness;
/*4177*/	int8	eqbackground;
/*4178*/	int8	unknown4178;
/*4179*/	int8	unknown4179;
/*4180*/	uint32	spellSlotRefresh[8];
/*4212*/	int8	unknown4212[4];
/*4216*/	uint32	abilityCooldown;
/*4220*/	char	GroupMembers[6][48];
/*4508*/	int8	unknown4508[3592];
/*8100*/	int32	logtime;
/*8104*/
};

// -------------------------------------------------------------------------
// Combat / action structs
// -------------------------------------------------------------------------

/*
** Death_Struct
** Opcode:  OP_Death = 0x4a20
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 case 0x204a (memcpy 0x14) -> 0x4c555f, which
**          reads spawn_id, killer_id, unknown12 (+12), attack_skill (+14) and
**          damage (+16); corpseid (+8) is not read.  The client also sends
**          this 20-byte struct itself (0x422a48, len 0x14).
** Size:    20 bytes
*/
struct Death_Struct
{
/*000*/	int32	spawn_id;
/*004*/	int32	killer_id;
/*008*/	int32	corpseid;
/*012*/	int16	unknown12;
/*014*/	int8	attack_skill;
/*015*/	int8	unknown15;
/*016*/	int16	damage;
/*018*/	int16	unknown18;
/*020*/
};

/*
** SpawnHPUpdate_Struct
** Opcode:  OP_HPUpdate = 0xb220
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 case 0x20b2: reads spawn_id, cur_hp and max_hp
**          as three dwords (percent = cur*100/max for other spawns; for the
**          local player cur_hp also goes to PP 120).
** Size:    12 bytes
*/
struct SpawnHPUpdate_Struct
{
/*000*/	int32	spawn_id;
/*004*/	int32	cur_hp;		// signed
/*008*/	int32	max_hp;		// signed
/*012*/
};

/*
** ManaChange_Struct
** Opcode:  OP_ManaChange = 0x7f21
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 case 0x217f: new_mana -> PP 70 (mana); when
**          the packet is exactly 4 bytes, spell_id (+2) goes to 0x4279b4.
** Size:    4 bytes
*/
struct ManaChange_Struct
{
/*000*/	uint16	new_mana;
/*002*/	uint16	spell_id;
/*004*/
};

/*
** Action_Struct
** Opcode:  OP_Action = 0x5820
** Direction: zone server -> client (combat actions and damage notifications)
** Source:  eqgame.exe 0x4247f0 (sender, len 0x1c: target, source, type byte
**          +8, spell int16 +10, damage +12) and 0x496743 case 0x2058 ->
**          0x4949f1 (reads target, source, type, damage).
** Size:    28 bytes
**
** NOTE: EQEmu OP_Damage also encodes via this struct at the same Trilogy opcode.
*/
struct Action_Struct
{
/*000*/	int32	target;
/*004*/	int32	source;
/*008*/	int8	type;
/*009*/	int8	unknown005;
/*010*/	int16	spell;
/*012*/	int32	damage;		// signed
/*016*/	int8	unknown4[12];
/*028*/
};

/*
** Attack_Struct
** Opcode:  OP_Attack = 0x9f20
** Direction: client -> zone server (auto-attack initiation)
** Source:  eqgame.exe: an ANIMATION packet {spawn_id, anim id dword +4, float
**          speed +8}, 12 bytes, both ways.  The client sends it when its own
**          player animates (skill use 0x41ec4f, fishing cast 0x41d790, emotes
**          0x4cc92f) and plays it on the named spawn when received (0x496743
**          case 0x209f, memcpy 0xc -> 0x48ed3b).  CLIENT DISAGREES with the
**          name and the Direction line above: the struct is still called
**          Attack_Struct with a byte `type`; the server already uses it as the
**          animation packet both ways (HandleAnimation, ZN_OP_SocialAction).
** Size:    12 bytes
*/
struct Attack_Struct
{
/*000*/	int32	spawn_id;
/*004*/	int8	type;
/*005*/	int8	a_unknown2[7];
/*012*/
};

// -------------------------------------------------------------------------
// Spell structs
// -------------------------------------------------------------------------

/*
** CastSpell_Struct
** Opcode:  OP_CastSpell = 0x7e21
** Direction: client -> zone server
** Source:  eqgame.exe 0x41f381 (sender, len 0x10): slot +0, spell_id +2,
**          inventoryslot +4, target_id +8; cs_unknown2 (+12) is a checksum of
**          the 600-byte spell record (0x4e04a2, then 0x4a0792).
** Size:    16 bytes
*/
struct CastSpell_Struct
{
/*000*/	uint16	slot;
/*002*/	uint16	spell_id;
/*004*/	int16	inventoryslot;	// 0xFFFF = normal cast, otherwise clicky item slot
/*006*/	int8	cs_unknown1[2];
/*008*/	uint32	target_id;
/*012*/	int32	cs_unknown2;
/*016*/
};

/*
** UseDiscipline_Struct
** Opcode:  OP_UseDiscipline = 0xe621
** Direction: client -> zone server
** Source:  eqgame.exe 0x4a5984 (the /discipline command handler).
** Size:    4 bytes
**
** Sent when the player types `/discipline <name>`.  The whole payload is a
** single int32 holding a CLASS-SCOPED discipline index, not a spell id — the
** client resolves the typed name against its own per-class name table and
** puts the matching index here (eqgame.exe 0x4a5aa7 pushes opcode 0x21e6 with
** size 4 and `&[ebp-4]`).
**
** Index 0 means "bare `/discipline`, no argument".  The client prints its own
** per-class usage line and then falls THROUGH to the same send with the value
** still zero (eqgame.exe 0x4a5a17: `strlen(arg) < 1` -> print -> 0x4a5a9f),
** so this arrives on the wire like any other index, with 0 meaning "no
** argument".  Confirmed on the wire 2026-09-08:
** `rx opcode=E621 plen=4 payload=[00 00 00 00]` from a bare /discipline.
**
** Index 10 is `/resetdiscipline`, a GM-only test-server command
** (eqgame.exe 0x4a5951).  See kTrilogyDisciplines in trilogy_zone.cpp for the
** full (class, index) -> spell mapping recovered from the binary.
**
** The client refuses to send this at all unless PlayerProfile byte 2788
** (discplineAvailable) is non-zero — see that field's comment below.
*/
struct UseDiscipline_Struct
{
/*000*/	int32	discipline;		// class-scoped discipline index (see kTrilogyDisciplines)
/*004*/
};

/*
** BeginCast_Struct
** Opcode:  OP_BeginCast = 0xa920
** Direction: zone server -> client (show cast bar), client -> server (cast started)
** Source:  eqgame.exe 0x496743 jt[35] (memcpy 0xc) -> 0x4c86f8: caster_id +0,
**          spell_id read as int16 at +4 (-1 = fishing cast), cast_time +8.
**          CLIENT DISAGREES with the Direction line above: the client has no
**          sender for 0xa920, it only receives it.
** Size:    12 bytes
*/
struct BeginCast_Struct
{
/*000*/	int32	caster_id;
/*004*/	int32	spell_id;
/*008*/	int32	cast_time;	// in milliseconds
/*012*/
};

/*
** CastOn_Struct
** Opcode:  OP_CastOn = 0x4620
** Direction: zone server -> client (spell landed notification)
** Source:  eqgame.exe 0x496743 case 0x2046 (memcpy 0x24) -> 0x4b3c9d: when
**          action (+28) is 0xE7, 0x4b3b47 reads target +0, source +4,
**          instrument_mod +12 and spell_id int16 +32; otherwise +16 is a push
**          distance (float) applied along heading +20 and angle +24.
** Size:    36 bytes
*/
struct CastOn_Struct
{
/*000*/	int32	target_id;
/*004*/	int32	source_id;
/*008*/	int8	source_level;
/*009*/	int8	unknown1[3];
/*012*/	int32	instrument_mod;	// Bard instrument modifier, tenths (10 = 1.0x).  eqgame.exe 0x4220e9 (in the spell-effect applier 0x420505, reached from 0x4b3ccd with this struct): when the caster's class is Bard (spawn +0x99 == 8) and the value is 1..30, each effect value the client applies itself (effect 58, illusion, excepted) is multiplied by value * 0.1f (ds:0x5351c4) and truncated; 0 or 31+ leaves it unmodified.
/*016*/	int8	unknown_zero1[4];
/*020*/	float	heading;
/*024*/	int8	unknown_zero2[4];
/*028*/	int32	action;
/*032*/	int16	spell_id;
/*034*/	int8	unknown2[2];
/*036*/
};

/*
** Buff_Struct
** Opcode:  OP_Buff = 0x3221
** Direction: zone server -> client
** Source:  eqgame.exe 0x4251b9 (sender, len 0x14: entity id +0, the 10-byte
**          SpellBuff_Struct at +4, buff slot +16) and 0x496743 case 0x2132
**          (matches byte +4 and spell_id +8 against the profile's buffs).
** Size:    20 bytes
*/
struct Buff_Struct
{
/*000*/	uint32	target_id;
/*004*/	uint32	b_unknown1;
/*008*/	uint16	spell_id;
/*010*/	uint32	b_unknown2;
/*014*/	uint16	b_unknown3;
/*016*/	uint32	buff_slot;
/*020*/
};

/*
** MemorizeSpell_Struct
** Opcode:  OP_MemorizeSpell = 0x8221
** Direction: both (client memorize request, server confirmation)
** Source:  eqgame.exe 0x457617 (sender, len 0xc) and 0x496743 case 0x2182 ->
**          0x491e6e(scribing, slot, spell_id): 0 writes spell_book[slot]
**          (PP 1878), 1 writes spell_memory[slot] (PP 2390).
** Size:    12 bytes
**
** scribing: 0=scribe to book, 1=memorize to gem, 3=gray-out gem (forget)
*/
struct MemorizeSpell_Struct
{
/*000*/	int32	slot;
/*004*/	int32	spell_id;
/*008*/	int32	scribing;
/*012*/
};

/*
** SwapSpell_Struct
** Opcode:  OP_SwapSpell = 0xce21
** Direction: both (client requests the swap, server echoes it to apply it)
** Source:  eqgame.exe (send site 0x462019 pushes size 8; inbound handler
**          0x49bd86 reads two dwords and swaps PP 1878 spell_book entries).
** Size:    8 bytes
**
** Reordering a spell book in v29c is a two-click gesture: right-click a scribe
** slot to pick it up (the client prints "Right click on another Scribe Slot in
** your Spell Book to swap this Spell position with the new one." and remembers
** the slot), then right-click a second slot.  On the second click the client
** sends this struct and parks itself in a "swap pending" state — it does NOT
** touch its own spell_book[] array.
**
** The server MUST echo the packet back.  Only the echo makes the client apply
** the swap (spell_book[from] <-> spell_book[to]) and clear the pending state.
** Echoing with either slot negative is the client's own reject path: it clears
** the pending state without swapping.  Sending nothing at all leaves the book
** stuck — every later pick-up is silently discarded until the player zones.
**
** Slot numbering is the flat spell-book index the client computes as
** page * 10 + (widget_id - 43), i.e. the same index used by spell_book[].
*/
struct SwapSpell_Struct
{
/*000*/	int32	from_slot;
/*004*/	int32	to_slot;
/*008*/
};

// -------------------------------------------------------------------------
// Chat
// -------------------------------------------------------------------------

/*
** ChannelMessage_Struct
** Opcode:  OP_ChannelMessage = 0x0721
** Direction: both
** Source:  eqgame.exe 0x496743 jt[59]: targetname +0, sender +0x20, chan_num
**          +0x42, message +0x46.  The fixed part is therefore 70 bytes, as the
**          struct below has it (the "68" on the next line is off by two).
** Size:    68 bytes fixed + variable message tail
*/
struct ChannelMessage_Struct
{
/*000*/	char	targetname[32];
/*032*/	char	sender[23];
/*055*/	int8	cm_unknown2[9];
/*064*/	int16	language;
/*066*/	int16	chan_num;
/*068*/	int8	cm_unknown4[2];
/*070*/	char	message[0];		// variable-length null-terminated
/*070*/
};

// -------------------------------------------------------------------------
// Appearance / equipment
// -------------------------------------------------------------------------

/*
** WearChange_Struct
** Opcode:  OP_WearChange = 0x9220
** Direction: both
** Source:  eqgame.exe 0x40b6f6 (sender, len 0x10) and 0x496743 case 0x2092:
**          spawn_id +0, wear_slot_id +4, slot_graphic +5, color +8, and byte
**          +12 (wc_unknown3) stored to entity+300.
** Size:    16 bytes
*/
struct WearChange_Struct
{
/*000*/	int32	spawn_id;
/*004*/	int8	wear_slot_id;
/*005*/	int8	slot_graphic;
/*006*/	int16	sub_op;
/*008*/	int32	color;
/*012*/	int8	wc_unknown3;
/*013*/	int8	flag;
/*014*/	int8	wc_unknown4[2];
/*016*/
};

// -------------------------------------------------------------------------
// Inventory
// -------------------------------------------------------------------------

/*
** ClassicItem_Struct  (292 bytes)
** Opcode:  OP_CharInventory = 0xf621 (bulk, deflated), OP_SummonedItem = 0x7821 (single)
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 case 0x2178 (new 0x124 + memcpy 0x124 = 292;
**          rejects id(+130) < 1000 or itemtype(+194) == 13 as "bogus item")
** Size:    292 bytes
**
** OP_CharInventory (0xf621) as the client parses it (0x496743 case 0x21f6
** -> 0x495456):
**   int16  item_count          [pBuffer+0]
**   uint8  deflated_items[]    [pBuffer+2..] — zlib-deflated entries of 294
**                              bytes: { int16 opcode (0x2164 item / 0x2166
**                              container / 0x2165 book); ClassicItem_Struct }
** The server does not send 0xf621 (see SendInventoryItems in trilogy_zone.cpp).
*/
struct ClassicItem_Struct
{
/*0000*/	char	name[35];
/*0035*/	char	lore[60];
/*0095*/	char	idfile[6];
/*0101*/	uint16	flag;
/*0103*/	int8	unknown0103[22];
/*0125*/	uint8	weight;
/*0126*/	int8	norent;         // 1=normal, 0=no-rent
/*0127*/	int8	nodrop;         // 1=normal, 0=no-drop
/*0128*/	uint8	size;
/*0129*/	int8	itemclass;      // 0=common, 1=container, 2=book
/*0130*/	uint16	id;
/*0132*/	uint16	icon;
/*0134*/	int16	equipslot;      // EQ slot ID (0-21 worn, 22-29 general, 251-330 bag contents)
/*0136*/	uint32	slots;          // bitmask of equippable slots
/*0140*/	int32	price;
/*0144*/	float	cur_x;
/*0148*/	float	cur_y;
/*0152*/	float	cur_z;
/*0156*/	float	heading;
/*0160*/	uint32	inv_refnum;
/*0164*/	int16	log_;
/*0166*/	int16	loot_log;
/*0168*/	uint16	avatar_level;
/*0170*/	uint16	bottom_feed;
// Union at 0172: book_data (120 bytes) OR common (120 bytes) — total 120 bytes → struct ends at 292
union {
	struct {
/*0172*/	int8	book;
/*0173*/	int8	booktype;
// The client garbles book text itself by the reader's skill in this language
// (eqgame.exe 0x419160: item+0xae, used only when 0 <= language < 32).
/*0174*/	int8	language;
/*0175*/	char	filename[15];
/*0190*/	uint8	buffer1[102];   // pad to 120 bytes
	} book_data;
	struct {
/*0172*/	int8	astr;
/*0173*/	int8	asta;
/*0174*/	int8	acha;
/*0175*/	int8	adex;
/*0176*/	int8	aint_;
/*0177*/	int8	aagi;
/*0178*/	int8	awis;
/*0179*/	int8	mr;
/*0180*/	int8	fr;
/*0181*/	int8	cr;
/*0182*/	int8	dr;
/*0183*/	int8	pr;
/*0184*/	int8	hp;
/*0185*/	int8	mana;
/*0186*/	int8	ac;
/*0187*/	uint8	stackable;      // 1=stackable, 0=not stackable
/*0188*/	int8	gmflag;         // 0=normal, -1=GM item
/*0189*/	uint8	light;
/*0190*/	uint8	delay;
/*0191*/	uint8	damage;
/*0192*/	int8	effecttype1;    // 0=combat proc, 1=click no-class, 2=latent/worn, 3=expendable, 4=click worn, 5=click w/class, -1=none
/*0193*/	uint8	range_;
/*0194*/	uint8	itemtype;       // weapon skill type
/*0195*/	int8	magic;
/*0196*/	int8	effectlevel1;
/*0197*/	uint8	material;
/*0198*/	uint8	unknown3f[2];
/*0200*/	uint32	color;
/*0204*/	uint16	faction;
/*0206*/	uint16	effect1;
/*0208*/	uint16	classes;
/*0210*/	uint8	unknown23[2];
		union {
			struct {
/*0212*/		uint16	races;
/*0214*/		uint16	unknown0214;
/*0216*/		int8	click_effect_type;
			} normal;
			struct {
/*0212*/		uint8	bagtype;
/*0213*/		uint8	bagslots;
/*0214*/		int8	isbagopen;
/*0215*/		int8	bagsize;
/*0216*/		uint8	bagwr;
			} container;
		};
/*0217*/	uint8	effectlevel2;
/*0218*/	int8	charges;
/*0219*/	int8	effecttype2;
/*0220*/	uint16	effect2;
/*0222*/	int8	unknown0282;    // must be 0xFF
/*0223*/	int8	unknown0283;    // must be 0xFF
/*0224*/	uint8	unknown0284[4];
/*0228*/	float	sellrate;
/*0232*/	uint32	casttime;
/*0236*/	uint8	unknown0296[16];
/*0252*/	uint16	skillmodtype;
/*0254*/	int16	skillmodvalue;
/*0256*/	int16	banedmgrace;
/*0258*/	int16	banedmgbody;
/*0260*/	uint8	banedmgamt;
/*0261*/	uint8	unknown0321[3];
/*0264*/	uint8	reclevel;
/*0265*/	uint8	recskill;
/*0266*/	uint16	procrate;
/*0268*/	uint8	elemdmgtype;
/*0269*/	uint8	elemdmgamt;
/*0270*/	uint16	factionmod1;
/*0272*/	uint16	factionmod2;
/*0274*/	uint16	factionmod3;
/*0276*/	uint16	factionmod4;
/*0278*/	uint16	factionamt1;
/*0280*/	uint16	factionamt2;
/*0282*/	uint16	factionamt3;
/*0284*/	uint16	factionamt4;
/*0286*/	uint16	void346;
/*0288*/	uint16	deity;
/*0290*/	uint16	unknown290;
/*0292*/
	} common;
};
};

static_assert(sizeof(ClassicItem_Struct) == 292,
	"Trilogy ClassicItem_Struct must be 292 bytes");

/*
** MoveItem_Struct
** Opcode:  OP_MoveItem = 0x2c21
** Direction: client -> zone server
** Source:  eqgame.exe sends 0x212c with len 0xc (e.g. 0x4dd0c2); handler
**          0x496743 case 0x212c passes dwords +0/+4/+8 to 0x492102
** Size:    12 bytes
*/
struct MoveItem_Struct
{
/*000*/	uint32	from_slot;
/*004*/	uint32	to_slot;
/*008*/	uint32	number_in_stack;
/*012*/
};

// -------------------------------------------------------------------------
// Merchant / vendor structs
//   Client: request sent from 0x415efb; buy/sell sent from 0x463a0e /
//           0x463b5d; replies handled in 0x496743 cases 0x200b..0x2038, 0x2145
//   Opcodes: OP_ShopRequest 0x0b20, OP_ShopItem 0x0c20,
//            OP_ShopPlayerBuy 0x2720, OP_ShopPlayerSell 0x2820,
//            OP_ShopDelItem 0x3820, OP_ShopEnd 0x3720, OP_ShopEndConfirm 0x4521
// -------------------------------------------------------------------------

/*
** Merchant_Click_Struct
** Opcode:  OP_ShopRequest = 0x0b20
** Direction: bidirectional (client requests open; server replies open/close)
** Size:    16 bytes
**
** Client sends 16 bytes from 0x415efb (+0 merchant id, +4 own id); the reply
** handler (0x496743 case 0x200b) reads +0 id, byte +8 and float +12.
** unknown[0] = action: 1 = open window, 0 = close (faction/busy/invis refusal)
** unknown[1] = 0x03, a server-side constant; the client never reads it
** pricemultiplier = global buy markup; client shows buy = item.price * mult,
**                   sell = item.price / mult.  We send EQEmu's merchant `rate`.
*/
struct Merchant_Click_Struct
{
/*000*/	int32	entityid;        // merchant NPC entity (spawn) id
/*004*/	int32	playerid;        // requesting player's entity id
/*008*/	int8	unknown[4];
/*012*/	float	pricemultiplier;
/*016*/
};

/*
** Merchant_Purchase_Struct
** Opcode:  OP_ShopPlayerBuy = 0x2720 / OP_ShopPlayerSell = 0x2820
** Direction: bidirectional (request from client, confirm echoed back)
** Size:    20 bytes
**
** itemslot: on BUY  = merchant window slot (index assigned in Item_Shop_Struct.equipslot)
**           on SELL = player inventory wire slot
** itemcost: total transaction cost in copper (server fills on confirm)
*/
struct Merchant_Purchase_Struct
{
/*000*/	int32	npcid;           // merchant NPC entity id
/*004*/	int32	playerid;        // player's entity id
/*008*/	int16	itemslot;
/*010*/	int8	unknown001;
/*011*/	int8	unknown002;
/*012*/	int8	quantity;
/*013*/	int8	unknown003;
/*014*/	int8	unknown004;
/*015*/	int8	unknown005;
/*016*/	int32	itemcost;        // signed: < 0 fails the buy-reply debit (0x4a406d)
/*020*/
};

/*
** Merchant_DelItem_Struct
** Opcode:  OP_ShopDelItem = 0x3820
** Direction: server -> client (remove a depleted item from the open window)
** Size:    12 bytes
*/
struct Merchant_DelItem_Struct
{
/*000*/	int32	npcid;
/*004*/	int32	playerid;
/*008*/	int8	itemslot;
/*009*/	int8	unknown[3];
/*012*/
};

/*
** Item_Shop_Struct
** Opcode:  OP_ShopItem = 0x0c20
** Direction: server -> client (one item displayed in the merchant window)
** Size:    301 bytes (4 + 1 + 292 + 4)
**
** item.equipslot = the window slot the client echoes back on buy/sell
** item.price     = display cost (already divided by pricemultiplier so that
**                  client buy display = cost * pricemultiplier = real price)
*/
struct Item_Shop_Struct
{
/*000*/	uint32				merchantid;  // merchant LIST id (NPC MerchantType)
/*004*/	int8				itemtype;    // item->itemclass (0 common / 1 container / 2 book)
/*005*/	ClassicItem_Struct	item;
/*297*/	int8				iss_unknown001[4];
/*301*/
};

static_assert(sizeof(Merchant_Click_Struct)    == 16,  "Trilogy Merchant_Click_Struct must be 16 bytes");
static_assert(sizeof(Merchant_Purchase_Struct) == 20,  "Trilogy Merchant_Purchase_Struct must be 20 bytes");
static_assert(sizeof(Merchant_DelItem_Struct)  == 12,  "Trilogy Merchant_DelItem_Struct must be 12 bytes");
static_assert(sizeof(Item_Shop_Struct)         == 301, "Trilogy Item_Shop_Struct must be 301 bytes");

/*
** Consume_Struct
** Opcode:  OP_ConsumeFoodDrink = 0x5621
** Direction: client -> zone server
** Source:  eqgame.exe 0x428193 (auto) and 0x46ab71 (right-click) send 0x2156
**          with len 0x10: +0 slot, +4 auto_consumed, +8 = -1, +12 Type
** Size:    16 bytes
**
** auto_consumed: 0xffffffff=auto, 999=right-clicked (0x46ab71)
** Type: 0x01=food, 0x02=drink
*/
struct Consume_Struct
{
/*000*/	int32	slot;
/*004*/	int32	auto_consumed;
/*008*/	int8	c_unknown1[4];
/*012*/	int8	Type;
/*013*/	int8	unknown13[3];
/*016*/
};

// -------------------------------------------------------------------------
// Miscellaneous gameplay structs
// -------------------------------------------------------------------------

/*
** Consider_Struct
** Opcode:  OP_Consider = 0x3721
** Direction: client -> server (request), server -> client (response)
** Source:  eqgame.exe sends 0x2137 with len 0x1c from 0x4a6a08 (+0 own id,
**          +4 target id); reply 0x496743 case 0x2137 -> 0x4c8aba reads
**          faction at +8 and unworthy at +24
** Size:    28 bytes
*/
struct Consider_Struct
{
/*000*/	int32	playerid;
/*004*/	int32	targetid;
/*008*/	int32	faction;
/*012*/	int32	unknown_c[3];
/*024*/	int32	unworthy;
/*028*/
};

/*
** GroupUpdate_Struct
** Opcode:  OP_GroupUpdate = 0x2640 (client constant 0x4026)
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 (compare 0x4026) -> 0x491632 -> 0x4a3050:
**          action dword at +224, names at +32 / +64 (228 bytes)
** Size:    228 bytes
**
** action, as 0x4a3050 applies it to the client's roster:
**   0 = add othername, 1 = remove othername, 2 = no roster change,
**   3 = replace othername with membername[0] (an empty one clears the slot),
**   4 = load the roster from the six names at +32 (othername, membername[]),
**   5 = "You cannot join that group, it is full" (roster cleared).
** Names are 32-byte NUL-terminated fields.  yourname (+0) is never read.
** There is no new-leader action: HandleOutgoingGroupUpdate (trilogy_client.cpp)
**   sends no roster packet on a leader change, only a text line.
*/
struct GroupUpdate_Struct
{
/*000*/	char	yourname[32];
/*032*/	char	othername[32];		// in join/leave events, the member acted on
/*064*/	char	membername[5][32];
/*224*/	uint32	action;
/*228*/
};

/*
** GroupInvite_Struct
** Opcode:  OP_GroupInvite = 0x3e20 (see below) AND OP_GroupInvite2 = 0x4020
** Direction: BOTH (client sends to start; server pushes popup to invitee)
** Source:  eqgame.exe 0x4caf5e sends 0x4020 with len 0x5b: +0 target name,
**          +30 own name, +60 char[30] (always empty when sent), +90 one
**          byte from the inviter's spawn (+0xa0).  0x496743 case 0x2040
**          -> 0x4cb248 shows the popup from +30 and, if set, the name at +60.
**          Also matches a packet capture from a live invite attempt.
** CLIENT DISAGREES: 0x3e20 is not a group opcode in the client.  It sends
**          0x3e20 from 0x4cf46a to hand its cursor item to a player (name[32],
**          name[32], type, item) and case 0x203e prints "You received a %s
**          from %s".  trilogy_zone.cpp still routes inbound 0x3e20 to
**          HandleIncomingGroupInvite.
** Size:    91 bytes (30 + 30 + 31)
*/
struct GroupInvite_Struct
{
/*00*/	char	invitee_name[30];
/*30*/	char	inviter_name[30];
/*60*/	uint8	unknown[31];
/*91*/
};

/*
** GroupFollow_Struct
** Opcode:  OP_GroupFollow = 0x4220 (NOT 0x3d20; the client sends 0x4220
**          from 0x4cb362 with len 0x3c: +0 inviter, +30 own name)
** Direction: client -> server (the invitee accepts)
** Source:  eqgame.exe 0x4cb362; also packet capture 2026-06-18: 60-byte
**          payload with "Landar" at offset 0 and "Danalan" at offset 30.
** Size:    60 bytes
*/
struct GroupFollow_Struct
{
/*00*/	char	leader[30];		// inviter
/*30*/	char	invited[30];	// the one accepting
/*60*/
};

/*
** GroupInviteDecline_Struct
** Opcode:  OP_GroupCancelInvite = 0x4120
** Direction: BOTH (client declines; server echoes to inviter)
** Source:  eqgame.exe 0x4cb248 / 0x4cb4fa send 0x4120 with len 0x3d: +0
**          inviter, +30 own name (30-byte names, NOT 32), +60 action;
**          0x496743 case 0x2041 -> 0x4caefb reads +30 and +60
** Size:    61 bytes — confirmed by live capture 2026-06-20 (matches v29c wire)
**
** Same name-width trap as GroupInvite_Struct (91B) and GroupFollow_Struct (60B):
** the name fields are [30], NOT [32].  Sending/expecting 65B drops the packet.
**
** action: 1=busy/considering another invite, 2=already grouped, 3=rejected
*/
struct GroupInviteDecline_Struct
{
/*00*/	char	leader[30];		// who invited
/*30*/	char	leaver[30];		// who's declining
/*60*/	uint8	action;
/*61*/
};

/*
** GroupDisband_Struct
** Opcode:  OP_GroupDisband = 0x4420
** Direction: client -> server (member leaves, kicks, or leader disbands)
** Source:  eqgame.exe 0x4cb4fa sends 0x4420 with len 0x3c: two 30-byte names,
**          both the kicked member (leader kick) or both your own (leave).
**          A leader with no kick target sends 0x9721 with no payload instead.
** CLIENT DISAGREES: the struct reads only member[15]; +15..+59 are the rest of
**          the first name and the second name field, and framecounter (+56)
**          is uninitialised stack bytes in the second name's tail.
** Size:    60 bytes
*/
struct GroupDisband_Struct
{
/*00*/	char	member[15];		// name (NUL-terminated, short — v29c only sends first 14 chars)
/*15*/	uint8	unknown1[41];
/*56*/	uint8	framecounter;	// increments by 32 each successive send by same client
/*57*/	uint8	unknown2[3];
/*60*/
};

/*
** ZoneChange_Struct
** Opcode:  OP_ZoneChange = 0xa320
** Direction: client -> zone server (zone-out request)
** Source:  eqgame.exe 0x4dbf94 sends 0x20a3 with len 0x44: own name copied
**          into a 32-byte buffer at +0, zone short name into a 36-byte
**          buffer at +32 (bytes after its NUL are not initialised)
** Size:    68 bytes
*/
struct ZoneChange_Struct
{
/*000*/	char	char_name[32];		// 32-byte buffer in the client (0x4dbf94)
/*032*/	char	zone_name[16];		// ZONE_SHORTNAME_LENGTH
/*048*/	int8	zc_unknown1[20];
/*068*/
};

/*
** ExpUpdate_Struct
** Opcode:  OP_ExpUpdate = 0x9921
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 case 0x2199 copies the dword at +0 into the
**          profile's exp (PP offset 64)
** Size:    4 bytes
*/
struct ExpUpdate_Struct
{
/*000*/	uint32	exp;
/*004*/
};

/*
** LevelUpdate_Struct
** Opcode:  OP_LevelUpdate = 0x9821
** Direction: zone server -> client
** Source:  eqgame.exe 0x49494e (the 0x9821 handler, 0x496743 case 0x2198).
**          It reads three dwords, not a 2-byte { level; can_delevel }.
** Size:    12 bytes
**
** The handler reads three dwords (all three only when the level rises):
**   +0 level      applied only if it is greater than the current level
**                 (signed dword compare against the PP level byte); the low
**                 byte becomes the level, and it also raises the PP byte at
**                 4172 (highest level reached) when greater.
**   +4 level_old  +5 training points when level > level_old.
**   +8 exp        cumulative experience, written to PP exp (offset 64).
*/
struct LevelUpdate_Struct
{
/*000*/	uint32	level;
/*004*/	uint32	level_old;
/*008*/	uint32	exp;
/*012*/
};

/*
** SkillUpdate_Struct
** Opcode:  OP_SkillUpdate = 0x8921
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 case 0x2189 -> 0x49553f: reads skillId as a
**          dword at +0 (0..99) and value as a dword at +4, storing its low
**          byte into the PP skill table ("You have become better at %s!").
** Size:    8 bytes
*/
struct SkillUpdate_Struct
{
/*000*/	uint8	skillId;
/*001*/	int8	unknown1[3];
/*004*/	uint8	value;
/*005*/	int8	unknown2[3];
/*008*/
};

/*
** ClassTrain_Struct
** Opcode:  OP_ClassTraining = 0x9c20 (bidirectional — client right-clicks GM trainer,
**          server replies with the same opcode/size to open the training window).
** Source:  eqgame.exe 0x415efb (client request, len 0x94, npcid +0, playerid +4)
**          and 0x496743 case 0x209c -> 0x493581 (reply: offsets below)
** Size:    148 bytes
**
** highesttrain[i]    = max value to which the trainer can raise skill i (0..73).
**                      Value 0 hides the skill from the window.
** unknown[31]        = only byte 112 (unknown[30]) is read: it MUST be non-zero
**                      or the trainer dialog never opens (0x493581 checks it
**                      before drawing the UI).
** highesttrainLang[] = max value for each language (24 slots; v29c clients render the language list
**                      when populated — not yet confirmed in the client).
*/
struct ClassTrain_Struct
{
/*000*/	int32	npcid;
/*004*/	int32	playerid;
// 74 entries, one per skill 0..73 (0x493581 loops 0x4a bytes from +8; the
// last, Taunt, is skill 73).  The client lists a skill when its entry is
// 1..252 and skips index 72 (eqgame.exe 0x493701).
/*008*/	int8	highesttrain[74];
// Only byte 112 (unknown[30]) is read: zero and the client closes the window
// instead of opening it (0x4935be).  The greed float sits at 108..111.
/*082*/	int8	unknown[31];
/*113*/	int8	highesttrainLang[24];
/*137*/	int8	unknown2[11];
/*148*/
};

/*
** ClassSkillChange_Struct
** Opcode:  OP_ClassTrainSkill = 0x4021 (client -> zone)
** Source:  eqgame.exe 0x464468 (send len 0xc: trainer id +0, 0/1 skill or
**          language +4, skill/language id +8)
** Size:    12 bytes
*/
struct ClassSkillChange_Struct
{
/*000*/	int32	npcid;
/*004*/	int32	skill_type;	// 0 = regular skill, 1 = language
/*008*/	int32	skill_id;
/*012*/
};

/*
** ClassTrainEnd_Struct
** Opcode:  OP_ClassEndTraining = 0x9d20 (client -> zone, when window is closed)
** Source:  eqgame.exe 0x40c30a / 0x47d796 / 0x4c555f (send len 8: trainer
**          entity id dword +0, own entity id dword +4)
** Size:    4 bytes
** CLIENT DISAGREES: the client sends 8 bytes, two dwords.  The struct reads only
** the low word of the trainer id as npcid (fine while ids < 65536) and ignores
** the player id at +4.
*/
struct ClassTrainEnd_Struct
{
/*000*/	int16	npcid;
/*002*/	int16	unknown;
/*004*/
};

/*
** SetServerFilter_Struct
** Opcode:  OP_SetServerFilter = 0xff21
** Direction: client -> zone server
** Source:  eqgame.exe 0x4cf829 (send len 0x3c)
** Size:    60 bytes
*/
struct SetServerFilter_Struct
{
/*000*/	int8	unknown[60];
/*060*/
};

/*
** WhoAll_Struct
** Opcode:  OP_WhoAll = 0xf420
** Direction: client -> zone server
** Source:  eqgame.exe 0x4ca5c7 (send len 0x4c; race +32, class +34, levels
**          +36/+38, gm +40, guild +42 all set there)
** Size:    76 bytes
*/
struct WhoAll_Struct
{
/*000*/	char	whom[32];
/*032*/	int16	wrace;		// 0xFFFF = no race filter
/*034*/	int16	wclass;		// 0xFFFF = no class filter
/*036*/	int16	firstlvl;	// 0xFFFF = no level filter
/*038*/	int16	secondlvl;
/*040*/	int16	gmlookup;	// 0xFFFF = not /who all gm
/*042*/	int16	wguild;		// guild ID, 0xFFFF = no guild filter.  0x4ca5c7
					// initialises SIX 0xFFFF words at 32..43 and puts
					// the guild number it resolves itself here (0xFFFE
					// "friends", 0xFFFD "lfg").  Confirmed a guild ID:
					// /who all "Fire" against a server whose guild 1 is
					// "Fire and Fury" arrives as whom="Fire" wguild=1.
/*044*/	int8	unknown[32];
/*076*/
};

/*
** TradeSkillCombine_Struct
** Opcode:  OP_TradeSkillCombine = 0x0521
** Direction: client -> zone server
** Source:  eqgame.exe 0x41800a (send len 0x20; byte 0 = the container's type
**          byte, +4 slot or 1000, +6 ten item ids, +30 container item id)
** Size:    32 bytes
*/
struct TradeSkillCombine_Struct
{
/*000*/	int8	worldobjecttype;	// non-zero = world tradeskill container
/*001*/	int8	unknown001;
/*002*/	int8	unknown002;
/*003*/	int8	unknown003;
/*004*/	int16	containerslot;		// slot of combine container (1000=world object)
/*006*/	int16	iteminslot[10];		// item IDs in container slots
/*026*/	int16	unknown005;
/*028*/	int16	unknown006;
/*030*/	int16	containerID;		// container item ID
/*032*/
};

/*
** ClickObjectAck_Struct
** Opcode:  OP_CraftingStation = 0xd720
** Direction: zone server -> client (open container UI) AND client -> zone (close)
** Source:  eqgame.exe 0x496743 jt[51] (reads +0, +4, +8 word, +10, +12, +16
**          word) and 0x4176a0 (close: send len 0x14, open dword = 0 at +8)
** Size:    20 bytes
**
** Sent both directions on the same wire opcode:
**   server -> client : sets player_id, open=1, type (forge/oven/etc), slot=0x0a,
**                      icon_nr; client opens tradeskill UI on receipt.
**   client -> server : same struct echoed back when player closes UI; server
**                      saves stationItems[10] back onto the Object.
*/
struct ClickObjectAck_Struct
{
/*000*/	uint32	player_id;		// entity id of clicking player
/*004*/	uint32	drop_id;		// zone-local object id (echo back of the click)
/*008*/	uint8	open;			// 0=close 1=open
/*009*/	uint8	unknown009;
/*010*/	uint8	type;			// container type (forge/oven/etc.)
/*011*/	uint8	unknown011;
/*012*/	uint8	slot;			// always 0x0a — number of station item slots
/*013*/	uint8	unknown013[3];
/*016*/	uint16	icon_nr;		// container icon
/*018*/	uint8	unknown018[4];	// CLIENT DISAGREES: the client's close packet is 20 bytes
/*022*/						// (0x4176a0) and it reads nothing past 17; we send 22
};

/*
** MissingReagents_Struct
** Opcode:  0x2f21 (client 0x212f)
** Direction: both.  The client checks a spell's components itself and, when
**          some are missing, never sends the cast: it sends this list of item
**          ids (0x423edb) and waits for the names.
** Source:  eqgame.exe 0x423edb (send, 0xd0 bytes, unused ids are -1) and
**          0x49231b (prints every name that isn't empty, "Missing spell
**          components: a, b.")
** Size:    208 bytes
*/
struct MissingReagents_Struct
{
/*000*/	int16	item_id[6];
/*012*/	char	name[6][32];
/*204*/	int32	kind;			// 1 = spell components, 2 = instrument
/*208*/
};

/*
** TeleportPC_Struct
** Opcode:  OP_TeleportPC = 0x4d21
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 case 0x214d: needs "<zone>.s3d" to exist, then
**          0x414ced(zone, +32 y, +36 x, +40 z, +44 heading)
** Size:    48 bytes
**
** The Trilogy client automatically decides whether to zone or intra-zone teleport
** based on whether zone[] matches the current zone short name.
** heading is sent *2 by the server; the client divides by 2.
** If zPos == 0, the server sends 0.1f instead.  CLIENT DISAGREES that this is
** needed: 0x414ced has no zero-z case (it skips coords >= 999999.0 only).
*/
struct TeleportPC_Struct
{
/*0000*/ char  zone[16];   // destination zone short name
/*0016*/ int8  unknown[16];
/*0032*/ float yPos;
/*0036*/ float xPos;
/*0040*/ float zPos;
/*0044*/ float heading;    // send heading*2; client divides by 2
/*0048*/
};

/*
** ClientTarget_Struct
** Opcode:  OP_ClientTarget = 0x6221
** Direction: client -> zone server
** Source:  eqgame.exe 0x425d5a (send len 4: target's entity id dword, 0 = none)
** Size:    4 bytes
*/
struct ClientTarget_Struct
{
/*000*/	int16	new_target;		// entity ID of targeted mob/player
/*002*/	int16	ct_unknown1;
/*004*/
};

/*
** MoneyOnCorpse_Struct
** Opcode:  OP_MoneyOnCorpse = 0x5020
** Direction: zone server -> client
** Source:  eqgame.exe 0x496743 case 0x2050 -> 0x464e5b(byte +0, dwords +4..+16)
** Size:    20 bytes
**
** Identical layout to EQEmu moneyOnCorpseStruct — pass-through.
*/
struct MoneyOnCorpse_Struct
{
/*000*/	uint8	response;		// 0=deny, 1=ok, 2=corpse empty, 3=too far
/*001*/	uint8	unknown1;
/*002*/	uint8	unknown2;
/*003*/	uint8	unknown3;
/*004*/	uint32	platinum;
/*008*/	uint32	gold;
/*012*/	uint32	silver;
/*016*/	uint32	copper;
/*020*/
};

/*
** LootingItem_Struct
** Opcode:  OP_LootItem = 0xa020
** Direction: client -> server (request), server -> client (echo)
** Source:  eqgame.exe 0x457cd6 (send len 0x10: corpse id +0, own id +4, slot
**          word +8, auto-loot +12) and 0x496743 jt[33] -> 0x4960f2 (slot +8)
** Size:    16 bytes
**
** Compatible with EQEmu LootingItem_Struct (same field order/sizes).
** slot_id is the corpse loot slot (starting at CORPSE_BEGIN=23).
*/
struct LootingItem_Struct
{
/*000*/	int32	lootee;			// entity ID of corpse
/*004*/	int32	looter;			// entity ID of looter (player)
/*008*/	int16	slot_id;		// corpse loot slot index
/*010*/	int8	unknown3[2];
/*012*/	int32	auto_loot;		// 0=manual, non-zero=auto
/*016*/
};

// v29c OP_Surname (0xc421) — client sends when confirming /surname.  Server
// echoes back with s_unknown1 filled with 1s to mark acceptance.
// Source: eqgame.exe 0x4818cb (send len 0x38: name +0, dword 0 at +32, surname
// +36); 0x496743 case 0x21c4 accepts when the dword at +32 is non-zero.
struct Surname_Struct
{
/*000*/	char	name[16];			// requesting player's first name
/*016*/	int8	s_unknown1[20];		// filled with 1 by server to accept
/*036*/	char	Surname[PC_SURNAME_LENGTH];		// new surname (up to 19 + NUL)
/*056*/
};

// v29c OP_GMSurname (0x6e21) — broadcast to nearby clients after any surname
// change so their nameplates refresh.  unknown[0]=1 tells the client to
// display the new surname.
// Source: eqgame.exe 0x4a4c6d (/lastname send len 0x5e: name +0, gmname +30,
// surname +60) and 0x496743 case 0x216e (applies +60 when the word at +92 != 0).
struct GMSurname_Struct
{
/*000*/	char	name[PC_MAX_NAME_LENGTH];		// character being renamed
/*030*/	char	gmname[PC_MAX_NAME_LENGTH];		// source ("SurnameOP" or GM)
/*060*/	char	Surname[32];					// new surname
/*092*/	int8	unknown[2];						// {1, 0} triggers client update
/*094*/
};

// v29c OP_InspectRequest (0xb520) — client <-> server.
//
// eqgame.exe 0x4d9cac sends it on a right-click on a spawn of type 0 less than
// 20 units away.  Sent on to a client (0x496743 jt[38]), it makes that client
// answer with 0xb620, and print "%s is looking at your equipment..." when it
// knows a spawn player_id other than itself (ShowInspectMessage in eqclient.ini
// turns the line off).
struct InspectRequest_Struct
{
/*000*/	uint32	target_id;			// who is inspected; the receiving client ignores it
/*004*/	uint32	player_id;			// who inspects; echoed in the answer
/*008*/
};

// v29c OP_InspectAnswer (0xb620) — client <-> server.
//
// Built by 0x496743 jt[38].  jt[39] copies 0x414 bytes and opens the window on
// the spawn target_id, and on nothing when it does not know that id.  When
// target_id is the client's own id the window shows, and edits, its own text.
struct InspectAnswer_Struct
{
/*0000*/	uint32	requester_id;		// the request's player_id; never read on receipt
/*0004*/	uint32	target_id;			// who is shown
/*0008*/	char	item_names[22][32];	// client slots: 0 cursor (never drawn), 1-20 worn, 21 ammo
/*0712*/	int16	item_icons[22];		// -1 = empty.  Any other number from 500 up is used
										// UNCHECKED as an image index (0x441191, 0x44ca19)
/*0756*/	char	text[256];			// the inspect text (0x46a491)
/*1012*/	char	title[32];			// a line above the guild name, only set by the staff
										// opcode 0xd420, which the server never sends
/*1044*/
};

// v29c Resurrect_Struct — used bidirectionally.
//   OP_RezzRequest  (0x2a21, server -> client): pops the resurrection window;
//                   client responds with OP_RezzAnswer (accept/decline).
//   OP_RezzAnswer   (0x9b21, client -> server): action=1 accept, action=0 decline.
//   OP_RezzComplete (0xec21, server -> client): terminates the pending-rez state.
//
// Length: 160 bytes.  0x496743 case 0x212a -> 0x495c57 memcpy's 0xa0 bytes and
// shows the popup only if targetName (+52) matches the player's name; it reads
// casterName (+88) and spellID (+120).  The answer goes back verbatim with
// action (+156) set (0x4818cb, len 0xa0).  0x21ec -> 0x495d83 checks action == 1,
// then moves the player to zoneName/y/x/z (+4, +36..+44) of the stored request.
// The corpse entity ID drives lookup on the caster side.
// restorePercent: 0x495d83 applies resurrection sickness when the dword at +48
// is < 100 and restores full HP/mana with none when >= 100.
struct Resurrect_Struct
{
/*000*/	uint32	corpseEntityID;                        // corpse spawn id in caster's zone
/*004*/	char	zoneName[16];                          // ZONE_SHORTNAME_LENGTH; corpse's zone
/*020*/	uint8	unknown020[16];
/*036*/	float	y;                                     // corpse position
/*040*/	float	x;
/*044*/	float	z;
/*048*/	uint32	restorePercent;                        // 100 = full restore, no sickness
/*052*/	char	targetName[PC_MAX_NAME_LENGTH];        // corpse owner's char name (drives popup)
/*082*/	uint8	unknown082[6];
/*088*/	char	casterName[PC_MAX_NAME_LENGTH];        // caster's char name (shown in popup)
/*118*/	uint16	unknown118;
/*120*/	uint16	spellID;                               // resurrection spell id
/*122*/	char	corpseName[28];                        // corpse spawn name (e.g. "Foo's corpse")
/*150*/	uint8	unknown150[6];
/*156*/	uint32	action;                                // reply: 1 = accept, 0 = decline
/*160*/
};

// v29c Translocate_Struct -- OP_Translocate (0x0622), used bidirectionally and
// in three steps (handler pinned at eqgame.exe 0x495996):
//
//   1. zone -> client, confirmed = 0
//        0x4959a0  `cmp DWORD PTR [esi+0x54],1` misses, so the client builds a
//        confirmation box: spellID (+0x20) 1422 / 1334 selects "Are you sure you
//        wish to be translocated to your bind point?", anything else formats
//        "Are you sure you wish to be translocated by %s to %s?" from caster
//        (+0x28) and the LONG name the client resolves from zone (+0x00).
//        0x495a4e stamps the dialog kind byte 0x19 -- that is what routes the
//        answer back to this opcode.
//
//   2. client -> zone, 88 bytes at 0x0622 (dialog handler at 0x4818cb)
//        Accept  (0x481e4f): confirmed = 1
//        Decline (0x481fdb): confirmed = 0xFFFFFFFF, and the client prints
//                            "You declined the request to be translocated."
//        NOTE: the reply buffer is an uninitialised 88-byte stack local -- only
//        offset 84 is written.  Every other field is garbage and must be
//        ignored; the server owns the pending translocate state.
//
//   3. zone -> client, confirmed = 1 (the translocate itself) would make the
//        client move itself.  We do NOT use step 3 -- Client::Handle_OP_Translocate
//        drives MovePC/GoToBind instead, which reaches v29c through the existing
//        OP_TeleportPC / OP_RequestClientZoneChange translators.  Recorded here
//        because the client still implements it: with confirmed = 1 and a spellID
//        that is not 1422/1334 it reads y/x/z from the packet (0x495aad), and with
//        1422/1334 it ignores them and uses its own PlayerProfile bind coords
//        (0x495aee) -- the X/Y-reversed move the modern GoToBind path exists to
//        avoid.
//
// Length: 88 bytes.  Offsets 0x20 (spellID), 0x28 (caster), 0x48/0x4c/0x50
// (y/x/z) and 0x54 (confirmed) are all direct reads in the disassembly above;
// the field names are our own labels for what the client does with them.
struct Translocate_Struct
{
/*000*/	char	zone[16];       // destination zone SHORT name; client resolves the
                                // long name for the prompt and strcmp's this
                                // against the current zone to pick move vs zone
/*016*/	uint8	unknown016[16];
/*032*/	uint32	spellID;        // read as a DWORD at 0x4959e3; 1422 / 1334 = to-bind
/*036*/	uint8	unknown036[4];
/*040*/	char	caster[16];     // caster name shown in the prompt
/*056*/	uint8	unknown056[16];
/*072*/	float	y;
/*076*/	float	x;
/*080*/	float	z;
/*084*/	uint32	confirmed;      // out: 0 = ask.  in: 1 = accept, 0xFFFFFFFF = decline
/*088*/
};

// -------------------------------------------------------------------------
// Petition / bug-report family
//
// Every offset below was pinned against eqgame.exe (v29c, 22 Aug 2001).
// Two of them are easy to get wrong (noted inline).
// -------------------------------------------------------------------------

/*
** PetitionUpdate_Struct -- outbound 0x0f20, one row of the GM petition queue
**
** Size: 116 bytes (0x74), fixed.  Pinned at eqgame.exe 0x491c78: the queue
** handler memcpy's exactly 0x74 bytes of the packet into the slot it matched,
** so the packet IS the client-side row.  The table is 25 slots living at
** chatobj+0x4c, chatobj = ds:0x6efe2c.
**
** Client behaviour that the field semantics come from:
**   0x491c71  row match is on petnumber (offset 0)
**   0x491c81  status (offset 8) == 0xFFFFFFFF or == 1 -> the row is dropped
**   0x491c47  accountid (offset 16) is defaulted to "Unknown User" if empty
**   0x491c2b  quetotal (offset 80) is stored to chatobj+0xba0
**   0x4369db  color (offset 4) picks the row's text colour:
**             0 -> 0x0e (green), 1 -> 0x0f (yellow), >=2 -> 0x0d (red)
**   0x436a09  accountid is drawn as column 1
**   0x436a42  charname (offset 84) is drawn as column 2
**   0x43786a  accountid is also the argument the client builds "/who all %s"
**             from when a GM checks the petition out
*/
struct PetitionUpdate_Struct
{
/*000*/	uint32	petnumber;
/*004*/	uint32	color;                 // 0 green, 1 yellow, 2 red
/*008*/	uint32	status;                // 0xFFFFFFFF drops the row from the queue
/*012*/	uint32	senttime;
/*016*/	char	accountid[32];         // queue column 1 / "/who all" argument
/*048*/	char	gmsenttoo[32];
/*080*/	uint32	quetotal;              // stored to chatobj+0xba0
/*084*/	char	charname[32];          // queue column 2
/*116*/
};

/*
** Petition_Struct -- 0x8e21 (server -> client, the checked-out petition) and
** 0x9e21 (client -> server, check-in).  0x8e21 in the other direction is a
** bare uint32 petition id, as are 0x9f21 (un-checkout) and 0xa021 (delete).
**
** Fixed part is 1188 bytes; gmtext is appended as a variable-length string.
** The client stores the whole thing at petitionwnd+0x118 and sends it back
** verbatim on check-in (eqgame.exe 0x437c90) with
**     size = strlen(gmtext) + 0x4a8
** i.e. the 1188-byte body plus the text plus slack.
**
** Every field offset below is a read the detail renderer makes, so the labels
** are the client's own (eqgame.exe 0x436d2b onward):
**   +000 "ID NUMBER: %d"     +136 "LEVEL: %d"
**   +004 urgency ->          +140 "CLASS: %s"   (read as a WORD)
**        0 "NORMAL PETITION" +144 "RACE: %s %d" (read as a WORD)
**        1 "URGENT"          +152 "CHECKOUTS: %d"
**        2 "EMERGENCY"       +156 "UNAVAILABLE: %d"
**   +008 "USER HANDLE: %s"   +160 "TIME: %s"    (ctime of a 32-bit time_t)
**   +040 "LAST GUIDE: %s"    +164 "USER TEXT: %s"
**   +072 "ZONE: %s"          +1188 "GM TEXT: %s"
**   +104 "CHARACTER: %s"
**
** NOTE: the client reads TIME from 160 (after CHECKOUTS 152 and UNAVAILABLE
** 156); nothing reads 148, so senttime is NOT at 148.  The client also sends
** gmtext after petitiontext (0x437c90).  EQEmu's own internal
** Petition_Struct has the field ORDER right (unknown, checkouts, unavail,
** senttime); only the widths differ.
*/
struct Petition_Struct
{
/*0000*/	uint32	petnumber;
/*0004*/	uint32	urgency;               // 0 normal, 1 urgent, 2 emergency
/*0008*/	char	accountid[32];
/*0040*/	char	lastgm[32];
/*0072*/	char	zone[32];              // zone SHORT NAME, not an id
/*0104*/	char	charname[32];
/*0136*/	uint32	charlevel;
/*0140*/	uint32	charclass;
/*0144*/	uint32	charrace;
/*0148*/	uint32	unknown148;
/*0152*/	uint32	checkouts;
/*0156*/	uint32	unavail;
/*0160*/	uint32	senttime;              // 32-bit time_t, fed to ctime()
/*0164*/	char	petitiontext[1024];
/*1188*/	char	gmtext[1024];          // variable-length on the wire
/*2212*/
};

// Wire size of the fixed part of Petition_Struct -- everything up to and
// including petitiontext.  gmtext is appended after this, NUL-terminated.
static const uint32 PETITION_FIXED_SIZE = 1188;

/*
** BugReport_Struct -- inbound 0xb320 (/bug, /bugreport) and 0x3c21
** (/feedback).  Same struct both ways; the client picks the opcode from the
** window's mode field, set by the command that opened it (eqgame.exe
** 0x4dbf36: /bugreport passes 0, /feedback passes 1) and branched on at
** 0x463622.
**
** Size: 1099 bytes (0x44b), pinned at the send site (eqgame.exe 0x46362d).
** playername is strcpy'd from the player object at 0x46360e, so offset 0 is
** the character name.  The reset routine at eqgame.exe 0x4520a5 clears
** sub-strings at 0, 32, 64 and 69 and the two flag bytes at 73 and 74, so
** the first 72 bytes are four separate UI-entered fields rather than one
** long name -- only the first is written by code, the rest are bound
** straight to edit controls.  They are carried through verbatim and logged
** rather than guessed at.
**
** Flag polarity is taken from the client's own label rendering:
**   offset 73 (eqgame.exe 0x44e96b): 0 draws "cannot", non-zero draws "can"
**   offset 74 (eqgame.exe 0x44eaa7): 0 draws "non-crash", non-zero "crash"
** Both raw bytes are also copied into the stored report body so a live
** capture can settle it without a code change.
*/
struct BugReport_Struct
{
/*0000*/	char	playername[32];        // strcpy'd from the player object
/*0032*/	char	unknown032[32];        // UI field, contents unidentified
/*0064*/	char	unknown064[5];         // UI field, contents unidentified
/*0069*/	char	unknown069[3];         // UI field, contents unidentified
/*0072*/	uint8	blankspot;             // never written by the client
/*0073*/	uint8	can_duplicate;         // non-zero -> "can duplicate"
/*0074*/	uint8	is_crash;              // non-zero -> "crash"
/*0075*/	char	bugdescription[1024];
/*1099*/
};
// -------------------------------------------------------------------------
// Restore structure packing to default
// -------------------------------------------------------------------------
#pragma pack()

// -------------------------------------------------------------------------
// Session signature collision check
//
// EQStreamIdentifier selects a patch by matching the first application-layer
// packet's (opcode, payload_size) pair.  These assertions confirm that the
// Trilogy signature sizes are distinct from Titanium's so the identifier
// cannot misclassify a connecting client.
//
//   World: Trilogy  LoginInfo_Struct  = 40  bytes
//          Titanium LoginInfo_Struct  = 488 bytes   → no collision
//   Zone:  Trilogy  ClientZoneEntry_Struct = 34 bytes (uint32 + name[30])
//          Titanium ClientZoneEntry_Struct = 68 bytes  → no collision
//   Note: Zone connections are handled by TrilogyZoneServer (EQNetwork/OnUnknownPacket);
//         the Daybreak patch signature is a dead-code fallback.
// -------------------------------------------------------------------------
static_assert(sizeof(LoginInfo_Struct)       == 40,
	"Trilogy LoginInfo_Struct must be 40 bytes "
	"(world-stream discriminator vs Titanium 488 bytes)");

static_assert(sizeof(ClientZoneEntry_Struct) == 34,
	"Trilogy ClientZoneEntry_Struct must be 34 bytes "
	"(uint32 unknown00 + char name[30])");


static_assert(sizeof(CharacterSelect_Struct) == 1248,
	"Trilogy CharacterSelect_Struct must be 1248 bytes");

// -------------------------------------------------------------------------
// Phase 3: Key struct size assertions
// -------------------------------------------------------------------------
static_assert(sizeof(SpellBuff_Struct)        == 10,
	"Trilogy SpellBuff_Struct must be 10 bytes");

static_assert(sizeof(ItemProperties_Struct)   == 10,
	"Trilogy ItemProperties_Struct must be 10 bytes");

static_assert(sizeof(PlayerProfile_Struct)    == 8104,
	"Trilogy PlayerProfile_Struct must be 8104 bytes");

static_assert(sizeof(ClassTrain_Struct)       == 148,
	"Trilogy ClassTrain_Struct must be 148 bytes");

static_assert(sizeof(LevelUpdate_Struct)      == 12,
	"Trilogy LevelUpdate_Struct must be 12 bytes (eqgame.exe 0x49494e reads three dwords)");

static_assert(sizeof(CastOn_Struct)           == 36,
	"Trilogy CastOn_Struct must be 36 bytes");
static_assert(offsetof(CastOn_Struct, instrument_mod) == 12,
	"CastOn instrument_mod is read at +0x0C (eqgame.exe 0x4220e9)");
static_assert(offsetof(CastOn_Struct, heading) == 20,
	"CastOn heading is read at +0x14 (eqgame.exe 0x4207ed)");

static_assert(sizeof(InspectRequest_Struct)   == 8,
	"Trilogy InspectRequest_Struct must be 8 bytes");
static_assert(sizeof(InspectAnswer_Struct)    == 1044,
	"Trilogy InspectAnswer_Struct must be 1044 bytes");
static_assert(offsetof(InspectAnswer_Struct, item_icons) == 0x2c8 &&
              offsetof(InspectAnswer_Struct, text)       == 0x2f4 &&
              offsetof(InspectAnswer_Struct, title)      == 0x3f4,
	"Trilogy InspectAnswer_Struct must match eqgame.exe 0x496743 jt[38]");

static_assert(sizeof(ZoneServerInfo_Struct)   == 130,
	"Trilogy ZoneServerInfo_Struct must be 130 bytes");

static_assert(sizeof(ServerZoneEntry_Struct)  == 312,
	"Trilogy ServerZoneEntry_Struct must be 312 bytes");

static_assert(sizeof(MissingReagents_Struct)  == 208,
              "MissingReagents_Struct must be 208 bytes");
static_assert(sizeof(NewZone_Struct)          == 372,
	"Trilogy NewZone_Struct must be 372 bytes");

static_assert(sizeof(Spawn_Struct)            == 164,
	"Trilogy Spawn_Struct must be 164 bytes");

static_assert(sizeof(NewSpawn_Struct)         == 168,
	"Trilogy NewSpawn_Struct must be 168 bytes");

static_assert(sizeof(DeleteSpawn_Struct)      ==   6,
	"Trilogy DeleteSpawn_Struct must be 6 bytes");

static_assert(sizeof(SpawnPositionUpdate_Struct) == 15,
	"Trilogy SpawnPositionUpdate_Struct must be 15 bytes");

static_assert(sizeof(Illusion_Struct) == 72,
	"Trilogy Illusion_Struct must be 72 bytes (EQClassic Zone/Common format)");

static_assert(sizeof(ClientTarget_Struct)   ==   4,
	"Trilogy ClientTarget_Struct must be 4 bytes");

static_assert(sizeof(MoneyOnCorpse_Struct)  ==  20,
	"Trilogy MoneyOnCorpse_Struct must be 20 bytes");

static_assert(sizeof(LootingItem_Struct)    ==  16,
	"Trilogy LootingItem_Struct must be 16 bytes");

static_assert(sizeof(Resurrect_Struct)      == 160,
	"Trilogy Resurrect_Struct must be 160 bytes "
	"(bidirectional 0x2a21 / 0x9b21 / 0xec21)");

static_assert(sizeof(Translocate_Struct)    ==  88,
	"Trilogy Translocate_Struct must be 88 bytes "
	"(0x0622; eqgame.exe 0x481e4c pushes 0x58 as the reply size)");

static_assert(offsetof(Translocate_Struct, confirmed) == 84,
	"Trilogy Translocate_Struct confirmed must be at offset 84 "
	"(eqgame.exe 0x4959a0 reads [packet+0x54])");

static_assert(offsetof(Translocate_Struct, spellID) == 32,
	"Trilogy Translocate_Struct spellID must be at offset 32 "
	"(eqgame.exe 0x4959e3 reads [packet+0x20])");

static_assert(sizeof(PetitionUpdate_Struct) == 116,
	"Trilogy PetitionUpdate_Struct must be 116 bytes "
	"(0x0f20 queue row; eqgame.exe 0x491c78 memcpy's exactly 0x74)");

static_assert(offsetof(Petition_Struct, gmtext) == PETITION_FIXED_SIZE,
	"Trilogy Petition_Struct fixed part must be 1188 bytes "
	"(eqgame.exe 0x437c90 appends gmtext at petitionwnd+0x5bc)");

static_assert(offsetof(Petition_Struct, senttime) == 160,
	"Trilogy Petition_Struct senttime must be at offset 160 "
	"(eqgame.exe 0x43702b renders TIME from +0x1b8; EQClassic has it at 148)");

static_assert(sizeof(BugReport_Struct)      == 1099,
	"Trilogy BugReport_Struct must be 1099 bytes "
	"(0xb320 / 0x3c21; eqgame.exe 0x46362d pushes size 0x44b)");

static_assert(sizeof(UseDiscipline_Struct)  ==   4,
	"Trilogy UseDiscipline_Struct must be 4 bytes "
	"(0xe621; eqgame.exe 0x4a5aa4 pushes size 4 with &[ebp-4])");


	} /*structs*/

// ---------------------------------------------------------------------
// Wire helper: normalise an EQEmu items.color / armor_tint value for the
// v29c client's armour-tint pipeline (spawn equipcolors[], ServerZoneEntry
// helmcolor, char-select cs_colors[], WearChange color).
//
// v29c reads the alpha byte as a "apply this tint" gate — alpha != 0
// means "multiply the RGB over the material's default texture", alpha == 0
// means "no tint, render the material's default colour". Modern EQEmu code
// (Client::GetEquipmentColor, char-select paperdoll) falls back to
// items.color when there is no explicit dye. That table stores a legacy
// sentinel of 0xFF000000 (alpha=FF, RGB=0) for the majority of legacy
// gear (leather, chain, cloth). Modern clients ignore that because they
// gate tint on PlayerProfile.item_tint[i].UseTint; v29c has no such flag
// and happily paints those pieces pitch-black.
//
// Rule: an all-zero RGB is never a real tint — strip the alpha so v29c
// renders the material's default colour. Otherwise force alpha=FF so a
// real dye (RGB != 0) actually applies (the legacy inventory.color dye
// column stores dyes as 0x00RRGGBB with no alpha and would silently
// no-op on v29c without the re-arm).
// ---------------------------------------------------------------------
inline uint32 NormalizeTintColor(uint32 color)
{
	if ((color & 0x00FFFFFFu) == 0) return 0;
	return color | 0xFF000000u;
}

} /*Trilogy*/

#endif /*COMMON_TRILOGY_STRUCTS_H*/
