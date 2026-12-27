#ifndef EQEMU_SOULMARKS_H
#define EQEMU_SOULMARKS_H

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

// Soulmarks: praises, warnings and notes a GM keeps about a player's account.
// The client's guide screen shows them (/inquire) and adds them (/praise, /warn).
namespace Soulmarks {

constexpr size_t kMax = 12; // rows in the client's window

enum Type : int32_t { Null = 0, Praise = 1, Warning = 2, Note = 3 };

struct Entry_Struct {
	char    name[32];
	char    id[32];
	char    gm_name[32];
	char    gm_id[32];
	int32_t time;
	int32_t type;
	char    text[256];
};
static_assert(sizeof(Entry_Struct) == 0x188, "read from eqgame.exe 0x4371c0");

struct Window_Struct {
	char         gm_name[32];
	Entry_Struct entries[kMax];
};
static_assert(sizeof(Window_Struct) == 0x1280, "read from eqgame.exe 0x437dd5");

struct Lookup_Struct {
	char gm_name[32];
	char unused[32];
	char name[32];
	char id[32];
};
static_assert(sizeof(Lookup_Struct) == 128, "read from eqgame.exe 0x4380c0");

template <size_t N>
inline std::string Text(const char (&field)[N])
{
	return std::string(field, strnlen(field, N));
}

template <size_t N>
inline void Put(char (&field)[N], const std::string& value)
{
	std::memset(field, 0, N);
	std::memcpy(field, value.data(), std::min(value.size(), N - 1));
}

using List = std::vector<Entry_Struct>;

// One line per soulmark, fields split by tabs.
inline std::string Store(const List& list)
{
	auto clean = [](std::string s) {
		for (auto& c : s) {
			if (static_cast<unsigned char>(c) < ' ') c = ' ';
		}
		return s;
	};
	std::string out;
	for (const auto& e : list) {
		out += std::to_string(e.type) + '\t' + std::to_string(e.time) + '\t' + clean(Text(e.name)) + '\t' +
		       clean(Text(e.id)) + '\t' + clean(Text(e.gm_name)) + '\t' + clean(Text(e.gm_id)) + '\t' +
		       clean(Text(e.text)) + '\n';
	}
	return out;
}

inline List Load(const std::string& stored)
{
	List   list;
	size_t at = 0;
	while (at < stored.size() && list.size() < kMax) {
		const size_t      end  = std::min(stored.find('\n', at), stored.size());
		const std::string line = stored.substr(at, end - at);
		at = end + 1;

		std::vector<std::string> f;
		size_t                   from = 0;
		for (size_t tab; f.size() < 6 && (tab = line.find('\t', from)) != std::string::npos; from = tab + 1) {
			f.push_back(line.substr(from, tab - from));
		}
		if (f.size() != 6) continue;

		Entry_Struct e{};
		e.type = static_cast<int32_t>(std::strtol(f[0].c_str(), nullptr, 10));
		e.time = static_cast<int32_t>(std::strtol(f[1].c_str(), nullptr, 10));
		if (e.type < Praise || e.type > Note) continue;
		Put(e.name, f[2]);
		Put(e.id, f[3]);
		Put(e.gm_name, f[4]);
		Put(e.gm_id, f[5]);
		Put(e.text, line.substr(from));
		list.push_back(e);
	}
	return list;
}

// The window can only change a soulmark's type, and "NULL" deletes it.
inline List Edit(const List& stored, const Entry_Struct (&shown)[kMax])
{
	List out;
	for (size_t i = 0; i < stored.size(); ++i) {
		Entry_Struct e = stored[i];
		if (i < kMax && shown[i].time == e.time && shown[i].type >= Null && shown[i].type <= Note) {
			e.type = shown[i].type;
		}
		if (e.type != Null) out.push_back(e);
	}
	return out;
}

} // namespace Soulmarks

#endif
