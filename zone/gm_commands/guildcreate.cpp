#include "../client.h"

// #guildcreate <guild name>
// For players. The 2001 client has no way to found a guild (it took a letter to
// a GM), and #guild is a GM command: it can also rename and delete them.
void command_guildcreate(Client* c, const Seperator* sep)
{
	std::string name = sep->argplus[1] ? sep->argplus[1] : "";
	Strings::Trim(name);
	if (name.empty()) {
		c->Message(Chat::White, "Usage: #guildcreate [Guild Name] - makes a new guild with you as its leader.");
		return;
	}
	c->CreateOwnGuild(name);
}
