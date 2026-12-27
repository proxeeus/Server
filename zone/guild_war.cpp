#include "guild_war.h"

#include "client.h"
#include "data_bucket.h"
#include "entity.h"
#include "guild_mgr.h"
#include "zonedb.h"
#include "../common/repositories/data_buckets_repository.h"

#include <limits>

namespace GuildWar {
namespace {
constexpr uint16      kGuildText = 273; // the colour the client gives these messages
constexpr std::time_t kNever     = std::numeric_limits<std::time_t>::max();

List        s_wars;
std::time_t s_next_end = kNever;

std::string DaysText(int days) { return fmt::format("{} day{}", days, days == 1 ? "" : "s"); }

void Tell(const Change& c)
{
	for (const auto& e : entity_list.GetClientList()) {
		Client*      client = e.second;
		const uint32 guild  = client->GuildID();
		if (guild != c.pair.first && guild != c.pair.second) continue;

		const auto& enemy = guild == c.pair.first ? c.war.second : c.war.first;
		client->Message(kGuildText, "%s", (c.started
			? fmt::format("Your guild is at war with {} for {}.", enemy, DaysText(DaysLeft(c.war.expires, std::time(nullptr))))
			: fmt::format("Your guild is no longer at war with {}.", enemy)).c_str());
	}
}
} // namespace

bool AtWar(uint32_t guild_a, uint32_t guild_b)
{
	return !s_wars.empty() && IsActive(s_wars, guild_a, guild_b, std::time(nullptr));
}

void Reload(bool tell_members)
{
	const std::time_t now = std::time(nullptr);
	List              fresh;
	s_next_end = kNever;

	const auto rows = DataBucketsRepository::GetWhere(
		database, fmt::format("`key` LIKE 'guild\\_war\\_%' AND `expires` > {}", static_cast<int64_t>(now)));
	for (const auto& row : rows) {
		Pair pair;
		if (!ParseKey(row.key_, pair)) continue;
		if (!guild_mgr.GuildExists(pair.first) || !guild_mgr.GuildExists(pair.second)) continue;

		War war;
		war.expires = static_cast<std::time_t>(row.expires);
		war.first   = guild_mgr.GetGuildName(pair.first);
		war.second  = guild_mgr.GetGuildName(pair.second);
		s_next_end  = std::min(s_next_end, war.expires);
		fresh.emplace(pair, std::move(war));
	}

	const auto changes = Diff(s_wars, fresh);
	s_wars = std::move(fresh);
	if (tell_members) {
		for (const auto& c : changes) Tell(c);
	}
}

void Process()
{
	if (std::time(nullptr) >= s_next_end) Reload(true);
}

bool Declare(uint32_t guild_a, uint32_t guild_b, int days)
{
	const auto pair = PairOf(guild_a, guild_b);
	DataBucket::SetData(Key(pair), std::to_string(ClampDays(days)), std::to_string(ClampDays(days) * 86400));
	Reload(true);
	guild_mgr.SendGuildWarChange(guild_a, guild_b);
	return AtWar(guild_a, guild_b);
}

bool MakePeace(uint32_t guild_a, uint32_t guild_b)
{
	DataBucket::DeleteData(Key(PairOf(guild_a, guild_b)));
	Reload(true);
	guild_mgr.SendGuildWarChange(guild_a, guild_b);
	return !AtWar(guild_a, guild_b);
}

std::vector<std::string> Describe(uint32_t guild_id)
{
	const std::time_t        now = std::time(nullptr);
	std::vector<std::string> out;
	for (const auto& [pair, war] : s_wars) {
		if ((pair.first != guild_id && pair.second != guild_id) || war.expires <= now) continue;
		out.push_back(fmt::format("Your guild is at war with {}, {} left.",
			pair.first == guild_id ? war.second : war.first, DaysText(DaysLeft(war.expires, now))));
	}
	return out;
}

} // namespace GuildWar
