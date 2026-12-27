#include "../bot_command.h"

// ^guildremove [all]
void bot_command_guildremove(Client* bot_owner, const Seperator* sep)
{
	if (helper_command_alias_fail(bot_owner, "bot_command_guildremove", sep->arg[0], "guildremove")) {
		return;
	}
	if (helper_is_help_or_usage(sep->arg[1])) {
		bot_owner->Message(Chat::White, "usage: <target_bot> %s | %s all", sep->arg[0], sep->arg[0]);
		return;
	}

	if (!strcasecmp(sep->arg[1], "all")) {
		for (Bot* b : entity_list.GetBotsByBotOwnerCharacterID(bot_owner->CharacterID())) {
			if (b && b->IsInAGuild()) {
				b->SetGuild(GUILD_NONE);
			}
		}
		database.QueryDatabase(fmt::format(
			"DELETE g FROM bot_guilds g JOIN bot_data d ON d.bot_id = g.bot_id WHERE d.owner_id = {}",
			bot_owner->CharacterID()
		));
		bot_owner->Message(Chat::White, "None of your bots is in a guild now.");
		return;
	}

	auto my_bot = ActionableBots::AsTarget_ByBot(bot_owner);
	if (!my_bot) {
		bot_owner->Message(Chat::White, "Target one of your bots, or use %s all.", sep->arg[0]);
		return;
	}
	if (!my_bot->IsInAGuild()) {
		bot_owner->Message(Chat::White, "%s is not in a guild.", my_bot->GetCleanName());
		return;
	}
	my_bot->SetGuild(GUILD_NONE);
	bot_owner->Message(Chat::White, "%s left the guild.", my_bot->GetCleanName());
}
