#ifndef EQEMU_ZONE_TRILOGY_APPEARANCE_H
#define EQEMU_ZONE_TRILOGY_APPEARANCE_H

#include <cmath>
#include <cstdint>

// How the v29c client sizes and dresses a spawn.  Pure functions, so the unit
// tests can run them (tests/trilogy_appearance_test.h).
namespace TrilogyAppearance {

// The client's own size per race (eqgame.exe 0x4bc9ba).  It uses this table for
// a spawn whose size is not positive, and the illusion handler (0x496743
// jt[28]) sets the size to -1: every 0x9120 puts its target back to this.
inline float ClientDefaultSize(uint16_t race)
{
	switch (race) {
		case 2:   return 7.0f;
		case 4:   return 5.0f;
		case 6:   return 5.0f;
		case 7:   return 5.5f;
		case 8:   return 4.0f;
		case 9:   return 8.0f;
		case 10:  return 9.0f;
		case 11:  return 3.5f;
		case 12:  return 3.0f;
		case 43:  return 4.7f;
		case 77:  return 5.0f;
		case 81:  return 3.5f;
		case 88:  return 3.0f;
		case 90:  return 7.0f;
		case 92:  return 8.0f;
		case 93:  return 9.0f;
		case 94:  return 8.0f;
		case 112: return 5.0f;
		case 130: return 7.0f;
		default:  return 6.0f;
	}
}

// SpawnAppearance type 29 carries the size as a whole number (0x4939eb casts the
// int32 to float).  Round, so that 4.7 shows as 5 and not as 4.
inline int32_t WireSize(float size)
{
	const long rounded = std::lround(size);
	return rounded < 1 ? 1 : static_cast<int32_t>(rounded);
}

// After an illusion packet: must the size be sent again?  Not when the client's
// default is already at least as close as the whole number we can send.
inline bool NeedsSizeAfterIllusion(uint16_t race, float size)
{
	if (size <= 0.0f) {
		return false;
	}
	const float by_default = std::fabs(ClientDefaultSize(race) - size);
	const float by_packet  = std::fabs(static_cast<float>(WireSize(size)) - size);
	return by_packet < by_default;
}

// Face, for every spawn and illusion packet.  The client knows 0-9 and refuses
// the rest (0x406edc).  EQEmu keeps a second feature in the tens digit of a
// player race (barbarian tattoo up to 87, dwarf woman's beard); 255 means unset.
inline uint8_t WireFace(bool player_race, uint8_t face)
{
	if (face <= 9) {
		return face;
	}
	return player_race && face <= 87 ? face % 10 : 0;
}

// Illusion texture (actor +0xd4): 0xFF draws the worn armor slot by slot, 0-0x1e
// one uniform creature texture and no worn armor.  Texture 0 on a player race
// means "nothing special", so it must show the armor.
inline bool ShowsWornArmor(bool player_race, uint8_t texture)
{
	return texture == 0xFF || (player_race && texture == 0);
}

// Helm of a spawn that shows its worn armor.  0xFF is EQEmu's "unchanged"; the
// client would store it as a helm and draw a bare head.
inline uint8_t IllusionHelm(uint8_t worn_material, uint8_t illusion_helm)
{
	if (worn_material != 0 && worn_material != 0xFF) {
		return worn_material;
	}
	return illusion_helm == 0xFF ? 0 : illusion_helm;
}

} // namespace TrilogyAppearance

#endif
