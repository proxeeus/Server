#ifndef EQEMU_GUILD_WAR_H
#define EQEMU_GUILD_WAR_H

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <map>
#include <string>
#include <utility>
#include <vector>

// Wars between player guilds, the way the 2001 client does them.
//
// A leader asks another leader with /guildwar or /guildpeace, whose client
// opens a yes/no box for ten seconds.  The client keeps no list of wars: it lets
// members of any two guilds swing at each other (eqgame.exe 0x4b2561, checked
// with no spell) and leaves the verdict to the server.  Harmful spells still
// need PvP on both sides there, so a war is fought with weapons only.
//
// A war is one data bucket, "guild_war_<low id>_<high id>", that expires by
// itself.
namespace GuildWar {

constexpr int kMinDays = 1;
constexpr int kMaxDays = 14; // the client's own limit and default (0x4a560f)

enum Result : int32_t {
	Ask      = 1,
	Accepted = 0,
	Busy     = -1,
	Declined = -2,
	TimedOut = -3, // sent beside the guild id of a request; its result is 0
	Failed   = -5
};

// 0x216f ask war, 0x2191 ask peace, 0x2193 and 0x2194 the answers: 72 bytes.
// Every reader looks for the other side's name in "sender".
struct Packet_Struct {
	char    receiver[30];
	char    sender[30];
	int32_t guild_id;
	int32_t days;
	int32_t result;
};
static_assert(sizeof(Packet_Struct) == 72, "read from eqgame.exe 0x4cb10b");

using Pair = std::pair<uint32_t, uint32_t>;

struct War {
	std::time_t expires = 0;
	std::string first; // guild names, kept so a deleted guild can still be named
	std::string second;
};

using List = std::map<Pair, War>;

struct Change {
	Pair pair;
	War  war;
	bool started;
};

inline Pair PairOf(uint32_t a, uint32_t b) { return { std::min(a, b), std::max(a, b) }; }

inline std::string Key(const Pair& p)
{
	return "guild_war_" + std::to_string(p.first) + "_" + std::to_string(p.second);
}

inline bool ParseKey(const std::string& key, Pair& out)
{
	unsigned a = 0, b = 0;
	int      used = 0;
	if (std::sscanf(key.c_str(), "guild_war_%u_%u%n", &a, &b, &used) != 2) return false;
	if (static_cast<size_t>(used) != key.size() || a >= b) return false;
	out = { a, b };
	return true;
}

inline int ClampDays(int days) { return std::clamp(days, kMinDays, kMaxDays); }

inline int DaysLeft(std::time_t expires, std::time_t now)
{
	return expires <= now ? 0 : static_cast<int>((expires - now + 86399) / 86400);
}

inline bool IsActive(const List& wars, uint32_t a, uint32_t b, std::time_t now)
{
	if (a == b) return false;
	const auto it = wars.find(PairOf(a, b));
	return it != wars.end() && it->second.expires > now;
}

inline std::vector<Change> Diff(const List& before, const List& after)
{
	std::vector<Change> out;
	for (const auto& [pair, war] : before) {
		if (!after.count(pair)) out.push_back({ pair, war, false });
	}
	for (const auto& [pair, war] : after) {
		if (!before.count(pair)) out.push_back({ pair, war, true });
	}
	return out;
}

// --- this zone's copy (guild_war.cpp) ---

bool AtWar(uint32_t guild_a, uint32_t guild_b);
bool Declare(uint32_t guild_a, uint32_t guild_b, int days);
bool MakePeace(uint32_t guild_a, uint32_t guild_b);
void Reload(bool tell_members); // read the list again; optionally announce what changed
void Process();                 // ends wars whose time is up
std::vector<std::string> Describe(uint32_t guild_id);

} // namespace GuildWar

#endif
