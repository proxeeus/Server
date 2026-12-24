#include "../bot_command.h"
#include "../bot_events.h"

// Event contracts: how a bot earns the reward of a long quest line. See bot_events.h.

static void bot_command_event_contract(Client* c, const Seperator* sep, uint8 event, const std::string& word)
{
	const std::string action = Strings::ToLower(sep->arg[1]);
	const bool        war    = event == BotEvents::Ring; // its fight has to be started

	if (
		helper_is_help_or_usage(sep->arg[1]) ||
		(!action.empty() && action != "start" && action != "pay" && action != "finish" && action != "list" && !(war && action == "summon"))
	) {
		auto line = [&](const std::string& text) {
			c->Message(Chat::White, "%s", text.c_str());
		};
		line("Usage: target your bot, then:");
		line(fmt::format("  ^{} - where it stands, and what it needs", word));
		line(fmt::format("  ^{} start - it starts to earn its own {}", word, word));
		line(fmt::format("  ^{} pay - it buys what it needs with your platinum, and skips its errands", word));
		if (war) {
			line(fmt::format("  ^{} summon - it starts the war for Thurgadin, at Sentry Badain in the Great Divide", word));
		}
		line(fmt::format("  ^{} finish - it completes its {}, at the quest NPC", word, word));
		line(fmt::format("  ^{} list - all your bots with a {}, or on the way to one", word, word));
		return;
	}

	if (!bot_events.Available(true)) {
		c->Message(Chat::Yellow, "Event contracts are not set up here (is 2026_12_24_bots_event_contracts.sql applied?).");
		return;
	}

	if (action == "list") {
		bot_events.List(c, event);
		return;
	}

	auto my_bot = ActionableBots::AsTarget_ByBot(c);
	if (!my_bot) {
		c->Message(Chat::White, "You must <target> a bot that you own to use this command");
		return;
	}

	if (action == "start") {
		bot_events.Start(c, my_bot, event);
	} else if (action == "pay") {
		bot_events.Pay(c, my_bot, event, Strings::ToLower(sep->arg[2]) == "confirm");
	} else if (action == "summon") {
		bot_events.Summon(c, my_bot, event);
	} else if (action == "finish") {
		bot_events.Finish(c, my_bot, event);
	} else {
		bot_events.Status(c, my_bot, event);
	}
}

void bot_command_ring(Client* c, const Seperator* sep)
{
	if (helper_command_alias_fail(c, "bot_command_ring", sep->arg[0], "ring")) {
		return;
	}

	bot_command_event_contract(c, sep, BotEvents::Ring, "ring");
}

void bot_command_shawl(Client* c, const Seperator* sep)
{
	if (helper_command_alias_fail(c, "bot_command_shawl", sep->arg[0], "shawl")) {
		return;
	}

	bot_command_event_contract(c, sep, BotEvents::Shawl, "shawl");
}
