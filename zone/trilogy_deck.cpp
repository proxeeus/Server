// Bots and pets on a ferry (Bots:RideBoats).
//
// A player on a ferry is carried by their own client; the server's bots used to
// run after the hull instead.  Here they get a place on deck and keep it:
//   1. The client says when it steps on or off a boat (0xbb21 / 0xbc21).  After a
//      crossing it does not say so again, so in a new zone the server looks for
//      itself: a ferry close by, and neither ground nor water under the player.
//   2. While the ferry lies still, everyone who follows gets a place where the
//      player has stood on it.  That is deck for sure; the server knows nothing
//      else about the hull.
//   3. Under way each keeps its place, and its position in the zone is worked out
//      from the ferry's.  The client carries them; TrilogyZoneServer::SendDeckRows
//      sends the few rows it needs.
//   4. When the player steps off they come along, and one that gets into a fight
//      is let go.
// The ferries themselves, their scripts and their paths are not touched.

#include "trilogy_client.h"
#include "bot.h"
#include "boat_deck.h"
#include "entity.h"
#include "map.h"
#include "npc.h"
#include "trilogy_motion.h"
#include "water_map.h"
#include "zone.h"
#include "../common/races.h"
#include "../common/rulesys.h"
#include "../common/timer.h"

#include <algorithm>
#include <cmath>

extern Zone* zone;

namespace {

constexpr uint32 kLapseMs = 3000;

bool IsFerry(const Mob* m) { return m && m->GetIsBoat() && !m->IsControllableBoat(); }
bool IsSkiff(const Mob* m) { return m->GetRace() == Race::Launch; }

// How far around a known spot there is still deck.
float Reach(const Mob* ferry) { return IsSkiff(ferry) ? 2.0f : 5.0f; }

float FlatDistance(const Mob* a, const Mob* b) { return std::hypot(a->GetX() - b->GetX(), a->GetY() - b->GetY()); }

float ClientSize(const Mob* m) { return m->GetSize() > 0.0f ? m->GetSize() : 6.0f; }

// A position is the middle of a body: a taller one stands with it higher.
float HeightOver(const Mob* m, const Mob* player)
{
	return (ClientSize(m) - ClientSize(player)) * TrilogyMotion::kClientHeight;
}

// Fighting, dead or run off: a rider no more.
bool CannotStand(Mob* m)
{
	return m->IsCorpse() || m->GetHP() <= 0 || m->IsEngaged() || m->IsFeared() ||
	       (m->IsBot() && m->CastToBot()->IsCharmedByNPC());
}

uint32 NextDeckSeq()
{
	static uint32 seq = 0;
	return ++seq ? seq : ++seq;
}

} // namespace

// ============================================================
// Mob: one rider
// ============================================================

bool Mob::IsOnDeck() const
{
	return m_deck_ride.boat_id != 0 && Timer::GetCurrentTime() - m_deck_ride.seen_ms < kLapseMs;
}

void Mob::PutOnDeck(const Mob* boat, const BoatDeck::Spot& at, bool loose)
{
	if (IsMoving()) {
		StopMoving();
	}
	m_deck_ride.boat_id     = boat->GetID();
	m_deck_ride.at          = at;
	m_deck_ride.heading     = GetHeading() - boat->GetHeading();
	m_deck_ride.set_heading = GetHeading();
	m_deck_ride.seq         = NextDeckSeq();
	m_deck_ride.loose       = loose;
	CarryOnDeck(boat);
}

void Mob::CarryOnDeck(const Mob* boat)
{
	auto& ride = m_deck_ride;
	if (IsMoving() && !turning) {
		StopMoving();
	}
	if (std::fabs(GetHeading() - ride.set_heading) > 0.01f) {
		ride.heading = GetHeading() - boat->GetHeading(); // turned to somebody
	}

	const auto p = BoatDeck::ToZone(boat->GetX(), boat->GetY(), boat->GetHeading(), ride.at);
	SetPosition(p.x, p.y, p.z);
	ride.set_heading = BoatDeck::Normalize(boat->GetHeading() + ride.heading);
	SetHeading(ride.set_heading);
	ride.seen_ms = Timer::GetCurrentTime();
}

// ============================================================
// TrilogyClient: the player they follow
// ============================================================

void TrilogyClient::NoteBoardBoat(const std::string& wire_name)
{
	m_deck_says      = DeckSays::Aboard;
	m_deck_boat_name = wire_name;
}

void TrilogyClient::NoteLeaveBoat()
{
	m_deck_says = DeckSays::Ashore;
	m_deck_boat_name.clear();
}

std::vector<Mob*> TrilogyClient::DeckParty()
{
	std::vector<Mob*> party;
	auto add = [&](Mob* m) {
		if (m) {
			party.push_back(m);
		}
	};
	// Each bot before its pet: the pet stands beside it.
	for (Bot* bot : entity_list.GetBotsByBotOwnerCharacterID(CharacterID())) {
		if (bot && bot->GetBotOwner() == this) {
			add(bot);
			add(bot->GetPet());
		}
	}
	add(GetPet());
	return party;
}

bool TrilogyClient::MayRideDeck(Mob* m)
{
	if (CannotStand(m) || m->IsCasting() || m->IsStunned()) {
		return false;
	}
	if (m->IsBot()) {
		Bot*      bot = m->CastToBot();
		glm::vec3 camp;
		return !bot->GetGuardFlag() && !bot->GetPullingFlag() && !bot->IsFDPulling() && !bot->TacticsCampSlot(camp);
	}
	return m->IsNPC() && (m->GetPetOrder() == SPO_Follow || m->GetPetOrder() == SPO_Sit);
}

Mob* TrilogyClient::FindDeckBoat(Mob* current, uint32 now)
{
	if (m_deck_says == DeckSays::Ashore || IsDead() || IsZoning()) {
		return nullptr;
	}

	Mob* found = nullptr;
	if (IsFerry(current) && FlatDistance(current, this) <= BoatDeck::LostRange(IsSkiff(current))) {
		found = current;
	}
	else {
		// The one the client named, else the nearest.  A name can be out of date:
		// stepping from a skiff straight onto a ship is not reported.
		float best       = 1.0f;
		bool  best_named = false;
		for (const auto& kv : entity_list.GetNPCList()) {
			NPC* npc = kv.second;
			if (!npc || !(npc->GetIsBoat() || npc->IsControllableBoat())) {
				continue;
			}
			const bool  small = IsSkiff(npc) || npc->IsControllableBoat();
			const float d     = BoatDeck::Fit(small, FlatDistance(npc, this), GetZ() - npc->GetZ());
			const bool  named = !current && !m_deck_boat_name.empty() && m_deck_boat_name == npc->GetCleanName();
			if (d >= 1.0f || (best_named && !named) || (named == best_named && d >= best)) {
				continue;
			}
			found      = npc;
			best       = d;
			best_named = named;
		}
		if (!IsFerry(found)) {
			return nullptr; // none, or a rowboat
		}
	}

	if (m_deck_says == DeckSays::Aboard) {
		return found;
	}

	// The client has said nothing in this zone.  On a deck there is neither
	// ground nor water under the feet, and one does not fall.
	const float feet    = GetZ() - ClientSize(this) * TrilogyMotion::kClientHeight;
	bool        footing = zone->HasWaterMap() && zone->watermap->InLiquid(glm::vec3(GetX(), GetY(), feet));
	if (!footing && zone->HasMap()) {
		glm::vec3   from(GetX(), GetY(), GetZ() + 2.0f);
		const float ground = zone->zonemap->FindBestZ(from, nullptr);
		footing            = ground != BEST_Z_INVALID && std::fabs(feet - ground) < 4.0f;
	}
	if (!footing) {
		m_deck_ground_ms = 0;
	}
	else if (!m_deck_ground_ms) {
		m_deck_ground_ms = now;
	}

	if (found == current) {
		return m_deck_ground_ms && now - m_deck_ground_ms >= 1000 ? nullptr : found;
	}
	return !footing && m_deck_level_ms && now - m_deck_level_ms >= 1000 ? found : nullptr;
}

void TrilogyClient::NoteDeckPosition(int8_t anim)
{
	const uint32    now  = Timer::GetCurrentTime();
	const glm::vec3 here = glm::vec3(GetPosition());
	const bool      level = std::fabs(here.z - m_deck_last.z) <= 0.5f;
	const bool      still = anim == 0 && std::hypot(here.x - m_deck_last.x, here.y - m_deck_last.y) <= 1.5f;
	if (!level || !m_deck_level_ms) {
		m_deck_level_ms = now;
	}
	if (!still || !m_deck_still_ms) {
		m_deck_still_ms = now;
	}
	m_deck_last = here;

	Mob* boat = m_deck_boat_id ? entity_list.GetMob(m_deck_boat_id) : nullptr;
	if (!boat) {
		return;
	}
	if (!DeckBoatAtRest(now)) {
		if (anim != 0) {
			m_deck_at_ok = false; // walking under way: where to is only clear at the next stop
		}
		return;
	}

	m_deck_at    = BoatDeck::ToDeck(boat->GetX(), boat->GetY(), boat->GetHeading(), { here.x, here.y, here.z });
	m_deck_at_ok = true;
	if (level) {
		BoatDeck::AddSpot(m_deck_spots, m_deck_at);
	}
}

BoatDeck::Point TrilogyClient::DeckPlaceNow(const BoatDeck::Ride& ride) const
{
	const Mob* boat = entity_list.GetMob(m_deck_boat_id);
	if (!boat) {
		return { GetX(), GetY(), ride.at.z };
	}
	const float heading = boat->GetHeading();
	if (DeckBoatAtRest(Timer::GetCurrentTime())) {
		return BoatDeck::ToZone(boat->GetX(), boat->GetY(), heading, ride.at);
	}
	if (m_deck_at_ok) {
		// Under way: from where we say we are, back to the ferry's middle.
		const auto me = BoatDeck::ToZone(0.0f, 0.0f, heading, m_deck_at);
		return BoatDeck::ToZone(GetX() - me.x, GetY() - me.y, heading, ride.at);
	}
	// We walked about since the last stop: beside us is deck.
	const auto at = BoatDeck::Around({ 0.0f, 0.0f, ride.at.z - m_deck_at.z + GetZ() }, 1 + ride.seq % 6, Reach(boat));
	return BoatDeck::ToZone(GetX(), GetY(), heading, at);
}

void TrilogyClient::LeaveDeckAll(Mob* boat)
{
	const bool come_along = !IsDead() && !IsZoning();
	int        riders     = 0;
	for (Mob* m : DeckParty()) {
		if (m->GetDeckRide().boat_id == 0) {
			continue;
		}
		m->LeaveDeck();
		++riders;
		if (come_along && !CannotStand(m)) {
			// To the player: there is no way from a deck to the shore.
			m->SetPosition(GetX(), GetY(), GetZ() + HeightOver(m, this));
			m->SetHeading(GetHeading());
		}
	}
	LogInfo("[BoatDeck] [{}] off [{}], riders [{}]", GetCleanName(), boat ? boat->GetCleanName() : "(gone)", riders);
}

void TrilogyClient::ProcessDeck()
{
	const uint32 now = Timer::GetCurrentTime();
	if (now - m_deck_tick_ms < 50) {
		return;
	}
	m_deck_tick_ms = now;

	Mob* boat = m_deck_boat_id ? entity_list.GetMob(m_deck_boat_id) : nullptr;
	const bool check = now - m_deck_check_ms >= 250;
	if (check || (m_deck_boat_id && !boat)) {
		m_deck_check_ms = now;
		Mob* under = RuleB(Bots, RideBoats) ? FindDeckBoat(boat, now) : nullptr;
		if (under != boat || (m_deck_boat_id && !boat)) {
			if (m_deck_boat_id) {
				LeaveDeckAll(boat);
			}
			boat             = under;
			m_deck_boat_id   = under ? under->GetID() : 0;
			m_deck_since_ms  = now;
			m_deck_rest_ms   = 0;
			m_deck_settled   = false;
			m_deck_ground_ms = 0;
			m_deck_at_ok     = false;
			m_deck_spots.clear();
			if (under) {
				LogInfo("[BoatDeck] [{}] on [{}] at [{:.0f}, {:.0f}, {:.0f}], told by the client [{}]",
				        GetCleanName(), under->GetCleanName(), GetX(), GetY(), GetZ(),
				        m_deck_says == DeckSays::Aboard ? "yes" : "no");
			}
		}
	}
	if (!boat) {
		return;
	}

	if (boat->IsMoving()) {
		m_deck_rest_ms = 0;
		m_deck_settled = false;
	}
	else if (!m_deck_rest_ms) {
		m_deck_rest_ms = now;
	}
	const bool at_rest = DeckBoatAtRest(now);

	const auto party = DeckParty();
	for (Mob* m : party) {
		if (m->GetDeckRide().boat_id == 0) {
			continue;
		}
		if (CannotStand(m)) {
			m->LeaveDeck();
			continue;
		}
		m->CarryOnDeck(boat);
	}
	if (!check) {
		return;
	}

	// New places.  Lying still: once we stand, so that the way we came is known.
	// Under way: right beside us, until the next stop.
	const bool have_spots = at_rest && m_deck_at_ok && !m_deck_spots.empty();
	if (at_rest && !(have_spots && (now - m_deck_still_ms >= 1500 || now - m_deck_since_ms >= 6000))) {
		return;
	}
	if (!at_rest && m_deck_rest_ms) {
		return; // it has only just stopped: wait and see
	}

	const float reach = Reach(boat);
	const auto  mine  = m_deck_at_ok
		? m_deck_at
		: BoatDeck::ToDeck(boat->GetX(), boat->GetY(), boat->GetHeading(), { GetX(), GetY(), GetZ() });

	std::vector<BoatDeck::Spot> taken{ mine };
	for (Mob* m : party) {
		const auto& ride = m->GetDeckRide();
		if (ride.boat_id != 0 && !(at_rest && ride.loose)) {
			taken.push_back(ride.at);
		}
	}

	int placed = 0;
	for (Mob* m : party) {
		const auto ride   = m->GetDeckRide();
		const bool riding = ride.boat_id != 0;
		if (riding && at_rest && !ride.loose && !m_deck_settled) {
			m->PutOnDeck(boat, ride.at, false); // say it again: a row can get lost
			continue;
		}
		if (riding ? !(at_rest && ride.loose) : !MayRideDeck(m)) {
			continue;
		}

		Mob* owner = m->IsBot() ? nullptr : m->GetOwner();
		if (owner && owner->IsBot() && owner->GetDeckRide().boat_id == 0) {
			continue; // a pet goes where its bot goes
		}

		BoatDeck::Spot at;
		if (owner && owner->IsBot()) {
			at   = BoatDeck::Around(owner->GetDeckRide().at, 1, 2.0f);
			at.z = at.z - HeightOver(owner, this);
		}
		else if (at_rest) {
			at = BoatDeck::Pick(m_deck_spots, taken, reach);
		}
		else {
			at = BoatDeck::Around(mine, taken.size(), reach);
		}
		taken.push_back(at);
		at.z += HeightOver(m, this);
		m->PutOnDeck(boat, at, !at_rest);
		++placed;
	}
	if (at_rest) {
		m_deck_settled = true;
	}
	if (placed) {
		LogInfo("[BoatDeck] [{}] placed [{}] on [{}], spots [{}], under way [{}]",
		        GetCleanName(), placed, boat->GetCleanName(), m_deck_spots.size(), at_rest ? "no" : "yes");
	}
}
