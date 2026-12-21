#include "../bot_command.h"

void bot_command_mesmerize(Client *c, const Seperator *sep)
{
	bcst_list* local_list = &bot_command_spells[BCEnum::SpT_Mesmerize];
	if (helper_spell_list_fail(c, local_list, BCEnum::SpT_Mesmerize) || helper_command_alias_fail(c, "bot_command_mesmerize", sep->arg[0], "mesmerize"))
		return;
	if (helper_is_help_or_usage(sep->arg[1])) {
		c->Message(Chat::White, "usage: <enemy_target> %s", sep->arg[0]);
		helper_send_usage_required_bots(c, BCEnum::SpT_Mesmerize);
		return;
	}

	ActionableTarget::Types actionable_targets;
	Bot* my_bot = nullptr;
	std::list<Bot*> sbl;
	MyBots::PopulateSBL_BySpawnedBots(c, sbl);

	// The best mez a bot of ours can cast now: the list is in spell id order,
	// not by level.
	Mob*         best_target = nullptr;
	STBaseEntry* best_entry  = nullptr;

	for (auto list_iter : *local_list) {
		auto local_entry = list_iter;
		if (helper_spell_check_fail(local_entry))
			continue;

		auto target_mob = actionable_targets.Select(c, local_entry->target_type, ENEMY);
		if (!target_mob)
			continue;

		// No max level (0) means the default one, as in Mob::IsImmuneToSpell.
		int max_level = spells[local_entry->spell_id].max_value[EFFECTIDTOINDEX(1)];
		if (!max_level)
			max_level = RuleI(Spells, BaseImmunityLevel);
		if (max_level < target_mob->GetLevel())
			continue;

		if (best_entry && local_entry->spell_level <= best_entry->spell_level)
			continue;

		auto candidate = ActionableBots::Select_ByMinLevelAndClass(c, local_entry->target_type, sbl, local_entry->spell_level, local_entry->caster_class, target_mob);
		if (!candidate || !candidate->CheckSpellRecastTimer(local_entry->spell_id))
			continue;

		my_bot      = candidate;
		best_target = target_mob;
		best_entry  = local_entry;
	}

	if (my_bot) {
		uint32 dont_root_before = 0;
		if (helper_cast_standard_spell(my_bot, best_target, best_entry->spell_id, true, &dont_root_before))
			best_target->SetDontRootMeBefore(dont_root_before);
	}

	helper_no_available_bots(c, my_bot);
}
