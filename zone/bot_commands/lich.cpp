#include "../bot_command.h"

void bot_command_lich(Client* c, const Seperator* sep)
{
	if (helper_command_alias_fail(c, "bot_command_lich", sep->arg[0], "lich"))
		return;

	auto my_bot = ActionableBots::AsTarget_ByBot(c);
	if (!my_bot) {
		c->Message(Chat::Red, "You must <target> a bot that you own to use this command");
		return;
	}

	if (my_bot->GetClass() != Class::Necromancer) {
		c->Message(Chat::Red, "Your currently targeted bot isn't a Necromancer.");
		return;
	}

	// The line, best first, at the levels the spell table gives (it used to be
	// Lich at 8-19, and Demi Lich, a level 60 spell, from 56).
	int lich_id = 0;
	for (const uint16 id : {1416, 1611, 644, 643, 642, 641}) { // Arch Lich, Demi Lich, Lich, Call of Bones, Allure of Death, Dark Pact
		if (IsValidSpell(id) && spells[id].classes[Class::Necromancer - 1] <= my_bot->GetLevel()) {
			lich_id = id;
			break;
		}
	}

	if (!lich_id) {
		c->Message(Chat::Red, "%s has no such spell yet.", my_bot->GetCleanName());
		return;
	}

	bool cast_success = false;
	cast_success = helper_cast_standard_spell(my_bot, my_bot, lich_id);

	return;
}
