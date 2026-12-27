// /guildwar and /guildpeace.  The rules are in guild_war.h; this is the talk
// between the two leaders' clients.

#include "trilogy_client.h"
#include "entity.h"
#include "guild_mgr.h"
#include "guild_war.h"
#include "trilogy_zone.h"

#include <cstring>
#include <unordered_map>

namespace {
constexpr uint16_t kAskWar       = 0x6f21;
constexpr uint16_t kAskPeace     = 0x9121;
constexpr uint16_t kWarAnswer    = 0x9321;
constexpr uint16_t kPeaceAnswer  = 0x9421;
constexpr uint16_t kGuildRow     = 0x7b21; // one line of the guild name table

constexpr std::time_t kAnswerTime = 30; // the box itself closes after 10 seconds

struct Offer {
	uint32      asker_id;
	uint32      asker_guild;
	uint32      guild;
	int         days;
	bool        war;
	std::time_t made;
};
std::unordered_map<uint32, Offer> s_offers; // by the character who has to answer

#pragma pack(push, 1)
struct GuildRow_Struct {
	uint32_t                                index;
	Trilogy::structs::GuildsListEntry_Struct row;
};
#pragma pack(pop)
static_assert(sizeof(GuildRow_Struct) == 64, "read from 0x496743 case 0x217b");
} // namespace

void TrilogyClient::SendGuildWar(uint16_t opcode, const char* sender, int32_t guild, int32_t days, int32_t result)
{
	GuildWar::Packet_Struct out{};
	strn0cpy(out.receiver, GetName(), sizeof(out.receiver));
	strn0cpy(out.sender, sender, sizeof(out.sender));
	out.guild_id = guild;
	out.days     = days;
	out.result   = result;
	m_tzs->SendToSession(m_session_key, opcode, reinterpret_cast<const uint8_t*>(&out), sizeof(out));
}

void TrilogyClient::HandleGuildWar(uint16_t opcode, const uint8_t* payload, uint32_t plen)
{
	GuildWar::Packet_Struct in{};
	if (plen < sizeof(in)) return;
	std::memcpy(&in, payload, sizeof(in));
	in.receiver[sizeof(in.receiver) - 1] = 0;

	const bool war = opcode == kAskWar || opcode == kWarAnswer;
	if (opcode == kWarAnswer || opcode == kPeaceAnswer) {
		AnswerGuildWar(war, in.result);
	} else if (in.result != GuildWar::Ask) {
		AnswerGuildWar(war, GuildWar::TimedOut); // nobody clicked in the box
	} else {
		AskGuildWar(war, in.receiver, in.days);
	}
}

void TrilogyClient::AskGuildWar(bool war, const std::string& name, int days)
{
	if (!IsInAGuild()) {
		Message(Chat::Red, "You are not in a guild.");
		return;
	}

	if (name.empty()) { // no name typed and nobody targeted
		const auto lines = GuildWar::Describe(GuildID());
		if (lines.empty()) Message(Chat::Yellow, "Your guild is not at war.");
		for (const auto& line : lines) Message(Chat::Yellow, "%s", line.c_str());
		return;
	}

	// The client adds "Could not declare war ... Try again." to these.
	auto refuse = [&](const std::string& why) {
		Message(Chat::Red, "%s", why.c_str());
		SendGuildWar(war ? kWarAnswer : kPeaceAnswer, name.c_str(), 0, 0, GuildWar::Failed);
	};

	if (!guild_mgr.IsGuildLeader(GuildID(), CharacterID())) {
		refuse("Only the leader of a guild can do that.");
		return;
	}

	Client* other = entity_list.GetClientByName(name.c_str());
	if (!other || other == this || !other->IsTrilogyClient()) {
		refuse(fmt::format("{} is not a player in this zone.", name));
		return;
	}
	if (!other->IsInAGuild() || other->GuildID() == GuildID() ||
	    !guild_mgr.IsGuildLeader(other->GuildID(), other->CharacterID())) {
		refuse(fmt::format("{} is not the leader of another guild.", other->GetName()));
		return;
	}
	if (GuildWar::AtWar(GuildID(), other->GuildID()) == war) {
		refuse(war ? "Your guilds are already at war." : "Your guilds are not at war.");
		return;
	}
	// The box names the guild by its place in a table of 512, unchecked.
	if (GuildID() >= Trilogy::structs::MAX_GUILDS) {
		refuse("The game client cannot show your guild's name.");
		return;
	}

	const std::time_t now    = std::time(nullptr);
	const auto        offer  = s_offers.find(other->CharacterID());
	if (offer != s_offers.end() && now - offer->second.made < kAnswerTime) {
		SendGuildWar(war ? kWarAnswer : kPeaceAnswer, other->GetName(), 0, 0, GuildWar::Busy);
		return;
	}

	days = GuildWar::ClampDays(days);
	s_offers[other->CharacterID()] = { CharacterID(), GuildID(), other->GuildID(), days, war, now };

	// A guild made since the other player logged in has no name there yet.
	GuildRow_Struct row{};
	row.index = GuildID();
	Trilogy::structs::FillGuildsListEntry(row.row, GuildID(), guild_mgr.GetGuildName(GuildID()));

	auto* to = static_cast<TrilogyClient*>(other);
	to->m_tzs->SendToSession(to->m_session_key, kGuildRow, reinterpret_cast<const uint8_t*>(&row), sizeof(row));
	to->SendGuildWar(war ? kAskWar : kAskPeace, GetName(), static_cast<int32_t>(GuildID()), days, GuildWar::Ask);
	LogInfo("[TrilogyGuild] {} asks {} for {} ({} days)", GetName(), other->GetName(), war ? "war" : "peace", days);
}

void TrilogyClient::AnswerGuildWar(bool war, int32_t result)
{
	const auto it = s_offers.find(CharacterID());
	if (it == s_offers.end() || it->second.war != war) return;
	const Offer offer = it->second;
	s_offers.erase(it);

	Client* asker = entity_list.GetClientByCharID(offer.asker_id);
	LogInfo("[TrilogyGuild] {} answers {} to {} of guild {}", GetName(), result, war ? "war" : "peace", offer.asker_guild);

	if (result == GuildWar::Accepted) {
		const bool valid = std::time(nullptr) - offer.made < kAnswerTime && GuildID() == offer.guild &&
		                   guild_mgr.IsGuildLeader(offer.guild, CharacterID()) &&
		                   guild_mgr.IsGuildLeader(offer.asker_guild, offer.asker_id);
		if (valid && (war ? GuildWar::Declare(offer.asker_guild, offer.guild, offer.days)
		                  : GuildWar::MakePeace(offer.asker_guild, offer.guild))) {
			return; // both guilds have been told
		}
		Message(Chat::Red, "That offer no longer stands.");
		result = GuildWar::Failed;
	} else if (result != GuildWar::Declined) {
		result = GuildWar::Busy; // the client has no line for a box that timed out
	}

	if (asker && asker->IsTrilogyClient()) {
		static_cast<TrilogyClient*>(asker)->SendGuildWar(
			war ? kWarAnswer : kPeaceAnswer, GetName(), 0, 0, result);
	}
}
