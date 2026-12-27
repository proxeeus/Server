<div align="center">

# EQEmu for the EverQuest Trilogy client

**An EverQuest server made for one client: the original game, as it was in August 2001.**<br>
Classic, Kunark and Velious, with the login, the stone interface and the rules of the time.

![Client: 21 August 2001](https://img.shields.io/badge/client-21%20August%202001-c8942b)
![Eras: Classic, Kunark, Velious](https://img.shields.io/badge/eras-Classic%20%C2%B7%20Kunark%20%C2%B7%20Velious-6e7fa8)
![C++](https://img.shields.io/badge/C%2B%2B-with%20Lua%20and%20Perl%20quests-555555)
[![Built on EQEmu](https://img.shields.io/badge/built%20on-EQEmu-4a7a5c)](https://github.com/EQEmu/Server)
[![Licence: GPLv3](https://img.shields.io/badge/licence-GPLv3-7a5c3a)](LICENSE)

[Screenshots](#screenshots) · [What it is](#what-it-is) · [What it does](#what-it-does) · [Get it running](#get-it-running) · [State](#state) · [How it works](#how-it-works) · [The other repositories](#the-other-repositories) · [Thanks to EQEmu](#thanks-to-eqemu)

<a href="docs/screens/world-combat.webp"><img src="docs/screens/world-combat.webp" width="820" alt="A fight in the forest at night in the 2001 client: a garter snake bites, a groupmate casts, and the chat scroll fills up"></a>

</div>

This is a fork of [EQEmu](https://github.com/EQEmu/Server), the open source EverQuest server. EQEmu supports clients from
Titanium on. This fork goes further back, to the Trilogy client, and everything done here is done for that client.

> [!IMPORTANT]
> **No game files are in this repository, and none may be added.** You need your own copy of the Trilogy client.

## Screenshots

The 2001 client, here in its [native Mac version](https://github.com/proxeeus/everquest-trilogy-mac). Click one to enlarge it.

<table>
<tr>
<td align="center" width="33%"><a href="docs/screens/login.webp"><img src="docs/screens/login.webp" alt="The login screen"></a><br><sub>Login</sub></td>
<td align="center" width="33%"><a href="docs/screens/server-select.webp"><img src="docs/screens/server-select.webp" alt="The server list, with one server and its number of players"></a><br><sub>Server select</sub></td>
<td align="center" width="33%"><a href="docs/screens/create-race-class.webp"><img src="docs/screens/create-race-class.webp" alt="Creating an iksar monk"></a><br><sub>Race, class and abilities</sub></td>
</tr>
<tr>
<td align="center" width="33%"><a href="docs/screens/create-city.webp"><img src="docs/screens/create-city.webp" alt="The map of Norrath, with Cabilis picked as the starting city"></a><br><sub>Choosing a starting city</sub></td>
<td align="center" width="33%"><a href="docs/screens/character-select.webp"><img src="docs/screens/character-select.webp" alt="Character select, with an iksar monk in East Cabilis"></a><br><sub>Character select</sub></td>
<td align="center" width="33%"><a href="docs/screens/world-group.webp"><img src="docs/screens/world-group.webp" alt="Sitting in the forest with a groupmate who casts buffs"></a><br><sub>In the world, in a group</sub></td>
</tr>
</table>

## What it is

| | |
|---|---|
| **The client** | EverQuest Trilogy: `eqgame.exe`, built 21 August 2001 (protocol version `8-09-2001 14:25`, also known as v29c) |
| **The reference** | That same client, decompiled. When a packet, a formula or a limit is in question, what the client does is the answer |
| **The base** | EQEmu's world, zones, combat, spells, database and quest engines |

> [!NOTE]
> EQEmu's code for later clients is still in the tree, but this project is not about them. To play with Titanium or
> anything newer, use [EQEmu itself](https://github.com/EQEmu/Server).

## What it does

**It speaks the client's own language.** The 2001 client has a different network protocol, login and packet format from
every client EQEmu knows. This server handles all of it: login, server list, character creation and select, zoning, and
play. After a short network drop, the client carries on where it was.

**It plays by the rules of 2001.** Spells come from the client's own spell file. Class abilities, skill caps and many
combat formulas follow the client, and the documented rules of the era where the client has no answer.

**It looks right.** Faces, sizes, armor, weapon models, attack animations and movement are sent the way this client
draws them.

**The world isn't empty.** PlayerBots roam the zones: they hunt, trade, talk and die, even when you are the only one
logged in. Recruit one with `^invite` and it follows, fights, heals and buffs for you.

| With bots you can | How |
|---|---|
| Play alone in a full group | Bots pull, tank, heal, mez and rest by themselves |
| Lead a raid of up to 72 | `^createraid` turns your bots into one |
| Give orders | Plain words in chat, or commands that start with `^` |
| Earn their epics | `^epic`: errands, then the fight for it |
| Earn the 10th Coldain ring and the last prayer shawl | `^ring` and `^shawl` |

## Get it running

**The easy way** is [eqemu-docker](https://github.com/proxeeus/eqemu-docker). It compiles this server, downloads a database
with all the game content, adds the quests and maps, and starts everything:

```bash
git clone https://github.com/proxeeus/eqemu-docker.git
cd eqemu-docker
cp .env.example .env
./eqctl build
docker compose up -d
```

Fill in `.env` before you build. The [full steps](https://github.com/proxeeus/eqemu-docker#first-time-setup) are there, with
the spell file patch for the client.

**Then point the client at your server**, in the `eqhost.txt` of its folder:

```
[Registration Servers]
{
"192.168.1.XX:9000"
}
[Login Servers]
{
"192.168.1.XX:5996"
}
```

| Play on | With |
|---|---|
| Windows | your Trilogy client |
| A Mac with Apple silicon | [everquest-trilogy-mac](https://github.com/proxeeus/everquest-trilogy-mac), which turns your copy into a native app |

<details>
<summary><b>Building it yourself</b></summary>

```bash
git clone --recurse-submodules https://github.com/proxeeus/Server.git
cd Server
mkdir build && cd build
cmake -G "Unix Makefiles" -DEQEMU_BUILD_LOGIN=ON ..
make
```

The libraries it needs, and the Windows steps, are in [BUILD.md](BUILD.md). You also need a MySQL or MariaDB database:
use [our own](https://github.com/proxeeus/eqemu_db), as a standard EQEmu database lacks the tables made for this client.

</details>

<details>
<summary><b>Ports</b></summary>

| Port | Use |
|---|---|
| UDP 5996 | Login for the Trilogy client (`trilogy_port` in the login server's settings) |
| UDP 9000 | World |
| UDP, a range you choose | Zones |

</details>

## State

A work in progress: expect some bugs.

| ✅ Works | 🚧 Has gaps | ❌ Missing |
|---|---|---|
| Login, character creation and select, zoning | Bags and books arrive as plain items on the cursor and in loot | Guild wars |
| Combat, skills, spells and buffs | Guild messages | Giving an item by hand to another player |
| Groups, raids, chat, `/who`, inspect | Some skill result messages | Many of the client's GM tools |
| Inventory, loot, trade, merchants, bank, tradeskills | | |
| Doors, corpses, duels, petitions, quests | | |

[Client support](https://github.com/proxeeus/eqemu-docker/tree/main/client-support) goes through all 325 of the client's
opcodes, one by one.

## How it works

The client's packets go to code written for them, and come out as a normal EQEmu player:

| Part | Where | What it does |
|---|---|---|
| `TrilogyLoginServer` | `loginserver/trilogy_ls.*` | Login and the server list |
| `TrilogyWorldServer` | `world/trilogy_world.*` | Character select, and the way into a zone |
| `TrilogyZoneServer` | `zone/trilogy_zone.*` | The connection during play, and what the client sends |
| `TrilogyClient` | `zone/trilogy_client.*` | The player. It is a real EQEmu `Client`, so aggro, groups and raids work as usual, and it translates what the server sends |
| Packet layouts and limits | `common/patches/trilogy*` | 256 spells in the book, 15 buffs, and the rest of the client's sizes |

The bots are in `zone/bot*` and `zone/playerbot*`.

Before changing something, read [CLAUDE.md](CLAUDE.md): it explains the protocol, and the traps that cost us the most time.

## The other repositories

| Repository | What it is |
|---|---|
| [eqemu-docker](https://github.com/proxeeus/eqemu-docker) | The whole server in Docker, web tools included |
| [everquest-trilogy-mac](https://github.com/proxeeus/everquest-trilogy-mac) | The client as a native Mac app, from your own copy |
| [VisualEQ](https://github.com/proxeeus/VisualEQ) | 3D editor for NPCs, routes, zone lines and doors |
| [eqemu_db](https://github.com/proxeeus/eqemu_db) | The database: game content, no player data |
| [quests](https://github.com/proxeeus/quests), [plugins](https://github.com/proxeeus/plugins), [lua_modules](https://github.com/proxeeus/lua_modules) | Quest scripts and what they use |
| [maps](https://github.com/proxeeus/maps) | Zone maps for the server |

## Contributing

Pull requests for the Trilogy client are welcome here. Problems with this fork are ours: please report them in
[eqemu-docker](https://github.com/proxeeus/eqemu-docker/issues), not to the EQEmu team.

## Thanks to EQEmu

None of this would exist without the [EQEmulator project](https://www.eqemulator.org/). Its developers wrote an EverQuest
server from scratch and have kept it open for more than twenty years. The world, zones, combat, spells and quest engines
that the Trilogy client plays on are their work, and so is much of what surrounds them:

- [EQEmu/Server](https://github.com/EQEmu/Server), the server this one is built on
- [ProjectEQ](https://github.com/ProjectEQ/projecteqquests), for the quests and the world's content
- [Zone Utilities](https://github.com/EQEmu/zone-utilities), for reading and handling zone files
- Akkadius, for the maps and the installer
- The [EQEmulator forums](http://www.eqemulator.org/forums), [Discord](https://discord.gg/QHsm7CD) and
  [documentation](https://docs.eqemu.dev/), the places to go for EQEmu itself

**The EQEmu contributors:**

<a href="https://github.com/EQEmu/Server/graphs/contributors">
  <img src="https://contributors-img.firebaseapp.com/image?repo=EQEmu/server" alt="The contributors to EQEmu">
</a>

## Licence

The server code and utilities are released under the [GPLv3](LICENSE), like EQEmu. It includes some small libraries that
may be under different licences:

- SocketLib - GPL
- LibXML
- zlib - zlib license
- MariaDB/MySQL - GPL
- GPL Perl - GPL / ActiveState (under the assumption that this is a free project)
- CPPUnit - LGPL
- StringUtilities - Apache
- Lua - MIT

EverQuest and its files belong to their owners. This project is not connected with or endorsed by them. The screenshots show
the game's artwork, which belongs to its owners too. They are here only to show the client running.
