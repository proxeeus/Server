#include "../bot_command.h"

void bot_command_summon_corpse(Client *c, const Seperator *sep)
{
	// Hardcoding Summon Corpse

	bcst_list* local_list = &bot_command_spells[BCEnum::SpT_SummonCorpse];
	if (helper_spell_list_fail(c, local_list, BCEnum::SpT_SummonCorpse) || helper_command_alias_fail(c, "bot_command_summon_corpse", sep->arg[0], "summoncorpse"))
		return;
	if (helper_is_help_or_usage(sep->arg[1])) {
		c->Message(Chat::White, "usage: <friendly_target> %s", sep->arg[0]);
		helper_send_usage_required_bots(c, BCEnum::SpT_SummonCorpse);
		return;
	}

	std::list<Bot*> sbl;
	MyBots::PopulateSBL_BySpawnedBots(c, sbl);

	// Whose corpse: the targeted player, else your own (a targeted corpse or
	// bot means you).
	Client* target_mob = ActionableTarget::AsSingle_ByPlayer(c);
	if (!target_mob)
		target_mob = c;

	// Not spell 3 cast at the target: Summon Corpse is self-targeted, and its
	// effect then ran on the bot, read the bot's target as a Client and told
	// the bot "corpse not found". 139 tries in the Temple of Veeshan brought
	// nothing (2026-12-22). The bots' own summon does the move instead, by
	// any summoner of yours, cutting a buff short if it has to.
	Bot::CommandSummonCorpse(c, sbl, target_mob);
}
