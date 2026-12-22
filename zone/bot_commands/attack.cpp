#include "../bot_command.h"
#include "../bot_tactics.h"

void bot_command_attack(Client *c, const Seperator *sep)
{
	if (helper_command_alias_fail(c, "bot_command_attack", sep->arg[0], "attack")) {
		return;
	}
	if (helper_is_help_or_usage(sep->arg[1])) {

		c->Message(Chat::White, "usage: <enemy_target> %s [actionable: byname | ownergroup | ownerraid | namesgroup | healrotation | byclass | byrace | default: spawned] ([actionable_name])", sep->arg[0]);
		c->Message(Chat::White, "       the main tank goes first, the others once it has its lead");
		c->Message(Chat::White, "usage: <enemy_target> %s now -- all of them at once", sep->arg[0]);
		return;
	}
	const int ab_mask = ActionableBots::ABM_Type2;

	Mob* target_mob = ActionableTarget::AsSingle_ByAttackable(c);
	if (!target_mob) {

		c->Message(Chat::White, "You must <target> an enemy to use this command");
		return;
	}

	// ^attack now: no waiting for the tank.
	bool now = Strings::ToLower(sep->arg[1]) == "now";

	std::string ab_arg(sep->arg[1]);
	if (ab_arg.empty() || now) {
		ab_arg = "spawned";
	}

	std::string class_race_arg(sep->arg[1]);
	bool class_race_check = false;
	if (!class_race_arg.compare("byclass") || !class_race_arg.compare("byrace")) {
		class_race_check = true;
	}

	std::list<Bot*> sbl;
	if (ActionableBots::PopulateSBL(c, ab_arg.c_str(), sbl, ab_mask, !class_race_check ? sep->arg[2] : nullptr, class_race_check ? atoi(sep->arg[2]) : 0) == ActionableBots::ABT_None) {
		return;
	}

	// Ordered at a mob one of ours is still pulling: the pull is over, it is the
	// camp's fight now. Until then it was "incoming" and the raid never took it
	// up: eleven ^attack orders on the guardian wurm, 33 s with only the tank on
	// it while the monk's ^fdpull still held it 64 out (Temple of Veeshan
	// 2026-12-22). The puller keeps its aggro, the tank takes it from there.
	{
		std::list<Bot*> mine;
		MyBots::PopulateSBL_BySpawnedBots(c, mine);
		const uint16 id = target_mob->GetID();
		for (Bot* b : mine) {
			if (b->IsFDPulling() && b->GetFDPullTargetID() == id) {
				LogInfo("[BotTactics] [{}] ^attack on [{}]: the feign pull is over", b->GetCleanName(), target_mob->GetCleanName());
				b->FDPullHandOver(c, target_mob);
			}
			else if ((b->GetPullingFlag() || b->GetReturningFlag()) && ((b->GetTarget() && b->GetTarget()->GetID() == id) || b->GetBringingInID() == id)) {
				LogInfo("[BotTactics] [{}] ^attack on [{}]: the pull is over", b->GetCleanName(), target_mob->GetCleanName());
				b->SetOwnerTarget(c, target_mob);
			}
		}
	}

	size_t attacker_count = 0;
	Bot *first_attacker = nullptr;
	sbl.remove(nullptr);

	// Only some of them, without the main tank: nobody to wait for.
	if (!now && !sbl.empty()) {
		const BotTacticsPlan* p    = sbl.front()->GetTacticsPlan();
		const uint16          tank = p ? p->main_tank_id : 0;
		now = tank && std::none_of(sbl.begin(), sbl.end(), [&](Bot* b) {
			return b->GetID() == tank && b->GetAppearance() != eaDead && b->GetBotStance() != Stance::Passive && !b->GetHoldFlag();
		});
	}

	for (auto bot_iter : sbl) {

		if (bot_iter->GetAppearance() != eaDead && bot_iter->GetBotStance() != Stance::Passive) {

			if (!first_attacker) {
				first_attacker = bot_iter;
			}
			++attacker_count;

			bot_iter->SetAttackOrder(target_mob->GetID(), now);
		}
	}

	if (attacker_count == 1 && first_attacker) {
		Bot::BotGroupSay(
			first_attacker,
			fmt::format(
				"Attacking {}.",
				target_mob->GetCleanName()
			).c_str()
		);
	} else if (now) {
		c->Message(
			Chat::White,
			fmt::format("All {} of your bots attack {} now.", attacker_count, target_mob->GetCleanName()).c_str()
		);
	} else {
		c->Message(
			Chat::White,
			fmt::format(
				"{} of your bots are attacking {}, the main tank first (^attack now: all at once).",
				attacker_count,
				target_mob->GetCleanName()
			).c_str()
		);
	}
}
