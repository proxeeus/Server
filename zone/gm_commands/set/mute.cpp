#include "../../client.h"

// Shared by #set mute and #set no_attack: both restrict one targeted player.
static Client* RestrictionTarget(Client *c, const Seperator *sep, const char* name)
{
	if (sep->argnum < 2) {
		c->Message(Chat::White, fmt::format("Usage: #set {} [on|off] - target a player first.", name).c_str());
		return nullptr;
	}

	Mob* m = c->GetTarget();
	if (!m || !m->IsClient() || m == c) {
		c->Message(Chat::White, "You must target another player to use this command.");
		return nullptr;
	}

	Client* t = m->CastToClient();
	if (t->Admin() >= c->Admin()) {
		c->Message(Chat::White, "Your status is not high enough to do this to this player.");
		return nullptr;
	}

	return t;
}

void SetMute(Client *c, const Seperator *sep)
{
	Client* t = RestrictionTarget(c, sep, "mute");
	if (!t) {
		return;
	}

	const bool on = Strings::ToBool(sep->arg[2]);
	t->SetGMMuted(on);
	c->Message(Chat::White, fmt::format("{} can {} talk.", c->GetTargetDescription(t), on ? "no longer" : "now").c_str());
}

void SetNoAttack(Client *c, const Seperator *sep)
{
	Client* t = RestrictionTarget(c, sep, "no_attack");
	if (!t) {
		return;
	}

	const bool on = Strings::ToBool(sep->arg[2]);
	t->SetGMNoAttack(on);
	c->Message(Chat::White, fmt::format("{} can {} attack.", c->GetTargetDescription(t), on ? "no longer" : "now").c_str());
}
