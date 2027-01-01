#include "../bot_command.h"
#include "../bot_epics.h"

// Epic contracts: how a bot earns the epic of its class. See bot_epics.h.

void bot_command_epic(Client* c, const Seperator* sep)
{
	if (helper_command_alias_fail(c, "bot_command_epic", sep->arg[0], "epic")) {
		return;
	}

	const std::string action = Strings::ToLower(sep->arg[1]);

	if (
		helper_is_help_or_usage(sep->arg[1]) ||
		(!action.empty() && action != "start" && action != "pay" && action != "summon" && action != "finish" && action != "swap" && action != "use" && action != "list")
	) {
		c->Message(Chat::White, "Usage: target your bot, then:");
		c->Message(Chat::White, "  ^epic - where it stands, and what it needs");
		c->Message(Chat::White, "  ^epic start - it starts to earn the epic of its class");
		c->Message(Chat::White, "  ^epic pay - it buys its pieces with your platinum, and skips its errands");
		c->Message(Chat::White, "  ^epic summon - calls the boss, if that boss has to be called");
		c->Message(Chat::White, "  ^epic finish - it completes its epic: with you at the quest NPC, or alone if you were there with another bot of its class");
		c->Message(Chat::White, "  ^epic swap - warriors: two swords to two-hander, and back");
		c->Message(Chat::White, "  ^epic use on | off - it uses its epic by itself (on), or only when you tell it to");
		c->Message(Chat::White, "  ^epic list - all your bots with an epic, or on the way to one");
		return;
	}

	if (action != "use" && !bot_epics.Available(true)) {
		c->Message(Chat::Yellow, "Epic contracts are not set up here (is 2026_12_23_bots_epic_contracts.sql applied?).");
		return;
	}

	if (action == "list") {
		bot_epics.List(c);
		return;
	}

	auto my_bot = ActionableBots::AsTarget_ByBot(c);
	if (!my_bot) {
		c->Message(Chat::White, "You must <target> a bot that you own to use this command");
		return;
	}

	if (action == "use") {
		bot_epics.Use(c, my_bot, Strings::ToLower(sep->arg[2]));
	} else if (action == "start") {
		bot_epics.Start(c, my_bot);
	} else if (action == "pay") {
		bot_epics.Pay(c, my_bot, Strings::ToLower(sep->arg[2]) == "confirm");
	} else if (action == "summon") {
		bot_epics.Summon(c, my_bot);
	} else if (action == "finish") {
		bot_epics.Finish(c, my_bot);
	} else if (action == "swap") {
		bot_epics.Swap(c, my_bot);
	} else {
		bot_epics.Status(c, my_bot);
	}
}
