#include "../bot_command.h"

void bot_command_charm(Client *c, const Seperator *sep)
{
	if (helper_is_help_or_usage(sep->arg[1])) {
		c->Message(Chat::White, "usage: <enemy_target> %s", sep->arg[0]);
		helper_send_usage_required_bots(c, BCEnum::SpT_Charm);
		return;
	}

	Bot* my_bot = nullptr;
	std::list<Bot*> sbl;
	MyBots::PopulateSBL_BySpawnedBots(c, sbl);

	bool cast_success = false;


	auto target_mob = ActionableTarget::VerifyEnemy(c, BCEnum::TT_Single);
	if (!target_mob) {
		c->Message(Chat::Red, "Your current target is not charmable.");
		return;
	}

	my_bot = ActionableBots::AsSpawned_ByClass(c, sbl, Class::Enchanter);
	if (!my_bot) {
		c->Message(Chat::Red, "No currently spawned bots are available to charm your target.");
		return;
	}

	// The enchanter's charm line, best first.  12 used to stand for Charm: that
	// is Healing, cast on the enemy.  1706 is a copy of Boltran's no class has.
	int charmId = 0;
	for (const uint16 id : {1707, 1705, 184, 183, 182, 300}) { // Dictate, Boltran's Agacerie, Allure, Cajoling Whispers, Beguile, Charm
		if (IsValidSpell(id) && spells[id].classes[Class::Enchanter - 1] <= my_bot->GetLevel()) {
			charmId = id;
			break;
		}
	}

	if (!charmId) {
		c->Message(Chat::Red, "%s is not high enough level to charm anything.", my_bot->GetCleanName());
		return;
	}

	cast_success = helper_cast_standard_spell(my_bot, target_mob, charmId);
	helper_no_available_bots(c, my_bot);
}
