#include "../client.h"

void command_snoop(Client *c, const Seperator *sep)
{
	const bool stop = !strcasecmp(sep->arg[1], "off");
	Client* t = c->GetTarget() && c->GetTarget()->IsClient() ? c->GetTarget()->CastToClient() : nullptr;

	if (stop) {
		for (const auto& e : entity_list.GetClientList()) {
			if (e.second && e.second->GetSnooper() == c->GetName()) {
				e.second->SetSnooper(nullptr);
			}
		}
		c->Message(Chat::White, "You no longer listen to anybody.");
		return;
	}

	if (sep->arg[1][0]) {
		t = entity_list.GetClientByName(sep->arg[1]);
	}

	if (!t || t == c) {
		c->Message(Chat::White, "Usage: #snoop [Character Name|off] - or target a player in this zone.");
		return;
	}

	if (t->Admin() >= c->Admin()) {
		c->Message(Chat::White, "Your status is not high enough to listen to this player.");
		return;
	}

	if (!c->IsTrilogyClient() || !t->SetSnooper(c)) {
		c->Message(Chat::White, "This needs the Trilogy client on both sides.");
		return;
	}

	c->Message(
		Chat::White,
		fmt::format(
			"You listen to {} until one of you leaves the zone, or #snoop off.",
			c->GetTargetDescription(t)
		).c_str()
	);
}
