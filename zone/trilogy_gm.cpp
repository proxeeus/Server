// GM tools the 2001 client has of its own.  All handlers are in eqgame.exe
// 0x496743 and act only on the player named in the packet.

#include "trilogy_client.h"
#include "entity.h"
#include "popup_text.h"
#include "trilogy_zone.h"
#include "../common/emu_constants.h"
#include "../common/skills.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace {
constexpr uint16_t kNoAttackOn  = 0x7820; // 0x4b2c1e skips every weapon swing and shot
constexpr uint16_t kNoAttackOff = 0xc920;
constexpr uint16_t kMuteOn      = 0x7920; // every chat line and emote is dropped
constexpr uint16_t kMuteOff     = 0xc720;
constexpr uint16_t kSnoopOn     = 0x7a20; // copy my chat to the GM named at 30
constexpr uint16_t kSnoopOff    = 0x0221;
constexpr uint16_t kSnoopedChat = 0x3321;
constexpr uint16_t kSkillDump   = 0xe021;
constexpr uint16_t kMoveItem    = 0x2c21;
constexpr uint16_t kBankGone    = 0xb421;

constexpr size_t kNameLen = 30;

// 0x3321: names at 0 (the GM), 32 and 64, channel at 96, text from 98.
constexpr uint32_t kSnoopText    = 98;
constexpr uint32_t kSnoopMaxText = 2048;

struct SkillDump_Struct {
	char    name[32];
	int16_t level;
	int16_t class_;
	int16_t skills[74]; // -1 = not shown
};
static_assert(sizeof(SkillDump_Struct) == 184, "read from 0x496743 compare 0x21e0");
} // namespace

// The client forgets both when it enters a zone, so this is sent again there.
void TrilogyClient::SendGMRestrictions()
{
	uint8_t me[61] = {};
	strn0cpy(reinterpret_cast<char*>(me), GetName(), kNameLen);
	m_tzs->SendToSession(m_session_key, IsGMMuted() ? kMuteOn : kMuteOff, me, sizeof(me));
	m_tzs->SendToSession(m_session_key, IsGMNoAttack() ? kNoAttackOn : kNoAttackOff, me, sizeof(me));
}

bool TrilogyClient::SetSnooper(Client* gm)
{
	uint8_t out[61] = {};
	strn0cpy(reinterpret_cast<char*>(out), GetName(), kNameLen);
	m_snooper = gm ? gm->GetName() : "";
	strn0cpy(reinterpret_cast<char*>(out) + kNameLen, m_snooper.c_str(), kNameLen);
	m_tzs->SendToSession(m_session_key, gm ? kSnoopOn : kSnoopOff, out, sizeof(out));
	return true;
}

// The client copied a line it said or heard.  Only the GM who asked gets it,
// whatever name the packet carries.
void TrilogyClient::HandleSnoopedChat(const uint8_t* payload, uint32_t plen)
{
	if (m_snooper.empty() || plen <= kSnoopText) return;

	Client* gm = entity_list.GetClientByName(m_snooper.c_str());
	if (!gm || !gm->IsTrilogyClient()) {
		SetSnooper(nullptr); // left the zone
		return;
	}

	std::vector<uint8_t> out(payload, payload + std::min(plen, kSnoopText + kSnoopMaxText));
	out.push_back(0);
	std::memset(out.data(), 0, 32);
	strn0cpy(reinterpret_cast<char*>(out.data()), gm->GetName(), 32);
	out[63] = out[95] = 0;

	auto* to = static_cast<TrilogyClient*>(gm);
	to->m_tzs->SendToSession(to->m_session_key, kSnoopedChat, out.data(), static_cast<uint32_t>(out.size()));
}

void TrilogyClient::SyncCarriedItems()
{
	m_tzs->ReloadCarriedItems(this);
}

// Deletes from the range and ammo slots are never sent, since the client counts
// its own shots; a wipe has to say so itself.  0x492102 frees the item.
void TrilogyClient::SendEmptySlot(int16 slot_id)
{
	int32_t wire = slot_id;
	if (slot_id == EQ::invslot::slotAmmo) wire = EQ::invslot::slotAmmo - 1;
	else if (slot_id != EQ::invslot::slotRange) return;

	Trilogy::structs::MoveItem_Struct mv{};
	mv.from_slot       = static_cast<uint32_t>(wire);
	mv.to_slot         = 0xFFFFFFFFu;
	mv.number_in_stack = 0u;
	m_tzs->SendToSession(m_session_key, kMoveItem, reinterpret_cast<const uint8_t*>(&mv), sizeof(mv));
}

// 0x21b4 takes everything with this number out of the bank: 0 for bags and for
// what was there at zone-in, the item's id for the rest.
void TrilogyClient::SendBankItemsGone(const std::set<uint32>& refnums)
{
	struct {
		char     name[32];
		uint32_t refnum;
	} out{};
	strn0cpy(out.name, GetName(), sizeof(out.name));
	for (const uint32 refnum : refnums) {
		out.refnum = refnum;
		m_tzs->SendToSession(m_session_key, kBankGone, reinterpret_cast<const uint8_t*>(&out), sizeof(out));
	}
}

bool TrilogyClient::SendSkillsOf(Client* other)
{
	if (!other) return false;

	SkillDump_Struct out{};
	strn0cpy(out.name, other->GetName(), sizeof(out.name));
	out.level  = static_cast<int16_t>(other->GetLevel());
	out.class_ = static_cast<int16_t>(other->GetClass());
	for (int i = 0; i < 74; ++i) {
		const auto skill = static_cast<EQ::skills::SkillType>(i);
		out.skills[i] = other->CanHaveSkill(skill) && other->MaxSkill(skill)
		              ? static_cast<int16_t>(std::min<uint16>(other->GetRawSkill(skill), 253)) : -1;
	}
	m_tzs->SendToSession(m_session_key, kSkillDump, reinterpret_cast<const uint8_t*>(&out), sizeof(out));
	return true;
}

// #show stats and many other commands answer in a popup window.
void TrilogyClient::PrintPopup(const EQApplicationPacket* app)
{
	if (!app || app->size < sizeof(::OnLevelMessage_Struct)) return;
	const auto* popup = reinterpret_cast<const ::OnLevelMessage_Struct*>(app->pBuffer);

	// Sent on every target change by the developer tools, which print it too.
	if (popup->PopupID == static_cast<uint32>(EQ::popupresponse::MOB_INFO_DISMISS)) return;

	const std::string title(popup->Title, strnlen(popup->Title, sizeof(popup->Title)));
	const std::string text(popup->Text, strnlen(popup->Text, sizeof(popup->Text)));
	if (!title.empty()) Message(Chat::Yellow, "%s", title.c_str());
	for (const auto& line : PopupText::Lines(text)) {
		Message(Chat::White, "%s", line.c_str());
	}
}
