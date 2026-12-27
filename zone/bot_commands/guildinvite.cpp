#include "../bot_command.h"
#include "../guild_mgr.h"
#include "../playerbot_chat.h"

// ^guildinvite [all]
// The target, or every bot the player owns: the ones standing here change at
// once, the others wear the tag the next time they are spawned.
void bot_command_guildinvite(Client* bot_owner, const Seperator* sep)
{
	if (helper_command_alias_fail(bot_owner, "bot_command_guildinvite", sep->arg[0], "guildinvite")) {
		return;
	}
	if (helper_is_help_or_usage(sep->arg[1])) {
		bot_owner->Message(Chat::White, "usage: <target_bot> %s | %s all", sep->arg[0], sep->arg[0]);
		return;
	}
	if (!bot_owner->IsInAGuild()) {
		bot_owner->Message(Chat::White, "You are not in a guild yet. Make one with #guildcreate <guild name>.");
		return;
	}

	const uint32 guild_id = bot_owner->GuildID();

	if (!strcasecmp(sep->arg[1], "all")) {
		uint32 joined = 0;
		Bot*   greet  = nullptr;
		for (Bot* b : entity_list.GetBotsByBotOwnerCharacterID(bot_owner->CharacterID())) {
			if (b && (!b->IsInAGuild() || !guild_mgr.GuildExists(b->GuildID()))) {
				b->SetGuild(guild_id);
				greet = b;
				++joined;
			}
		}

		// Bots that are not spawned. One in another guild stays there.
		auto results = database.QueryDatabase(fmt::format(
			"REPLACE INTO bot_guilds (bot_id, guild_id) "
			"SELECT d.bot_id, {} FROM bot_data d "
			"LEFT JOIN bot_guilds g ON g.bot_id = d.bot_id LEFT JOIN guilds u ON u.id = g.guild_id "
			"WHERE d.owner_id = {} AND u.id IS NULL",
			guild_id, bot_owner->CharacterID()
		));
		if (!results.Success()) {
			bot_owner->Message(Chat::Red, "Your bots could not be added to the guild.");
			return;
		}
		joined += results.RowsAffected();

		bot_owner->Message(
			Chat::White,
			joined ? "%u of your bots joined %s." : "All your bots are already in a guild.",
			joined, guild_mgr.GetGuildName(guild_id)
		);
		if (greet) {
			playerbot_chat.NotifyGuildJoin(greet);
		}
		return;
	}

	auto my_bot = ActionableBots::AsTarget_ByBot(bot_owner);
	if (!my_bot) {
		bot_owner->Message(Chat::White, "Target one of your bots, or use %s all.", sep->arg[0]);
		return;
	}
	my_bot->JoinOwnersGuild(bot_owner);
}
