// /inquire, /praise and /warn: the soulmark page of the client's guide screen.

#include "trilogy_client.h"
#include "data_bucket.h"
#include "soulmarks.h"
#include "trilogy_zone.h"
#include "zonedb.h"

namespace {
constexpr uint16_t kLookup = 0xd021; // both ways
constexpr uint16_t kSave   = 0xd121;
constexpr uint16_t kAdd    = 0xd221;

std::string BucketOf(uint32 account_id) { return fmt::format("soulmarks_{}", account_id); }

// The commands take a character name and a "PID"; the name is enough here, and
// the PID may be the account's number when the character is gone.
uint32 FindAccount(const std::string& name, const std::string& id)
{
	const uint32 by_name = name.empty() ? 0 : database.GetAccountIDByChar(name);
	if (by_name) return by_name;
	const uint32 number = Strings::IsNumber(id) ? Strings::ToUnsignedInt(id) : 0;
	return number && !database.GetAccountName(number).empty() ? number : 0;
}
} // namespace

void TrilogyClient::HandleSoulmarks(uint16_t opcode, const uint8_t* payload, uint32_t plen)
{
	if (opcode == kLookup && plen >= sizeof(Soulmarks::Lookup_Struct)) {
		Soulmarks::Lookup_Struct in;
		memcpy(&in, payload, sizeof(in));
		m_soulmark_account = FindAccount(Soulmarks::Text(in.name), Soulmarks::Text(in.id));

		// With no entries the client says there is nothing to show.
		Soulmarks::Window_Struct out{};
		Soulmarks::Put(out.gm_name, GetName());
		if (m_soulmark_account) {
			const auto list = Soulmarks::Load(DataBucket::GetData(BucketOf(m_soulmark_account)));
			std::copy(list.begin(), list.end(), out.entries);
		}
		m_tzs->SendToSession(m_session_key, kLookup, reinterpret_cast<const uint8_t*>(&out), sizeof(out));
	}
	else if (opcode == kSave && plen >= sizeof(Soulmarks::Window_Struct) && m_soulmark_account) {
		Soulmarks::Window_Struct in;
		memcpy(&in, payload, sizeof(in));
		const auto bucket = BucketOf(m_soulmark_account);
		const auto list   = Soulmarks::Edit(Soulmarks::Load(DataBucket::GetData(bucket)), in.entries);
		if (list.empty()) DataBucket::DeleteData(bucket);
		else              DataBucket::SetData(bucket, Soulmarks::Store(list));
		m_soulmark_account = 0;
	}
	else if (opcode == kAdd && plen >= sizeof(Soulmarks::Entry_Struct)) {
		Soulmarks::Entry_Struct in;
		memcpy(&in, payload, sizeof(in));
		const auto   name    = Soulmarks::Text(in.name);
		const uint32 account = FindAccount(name, Soulmarks::Text(in.id));
		if (!account || (in.type != Soulmarks::Praise && in.type != Soulmarks::Warning)) {
			Message(Chat::Red, "There is no character named %s.", name.c_str());
			return;
		}

		const auto bucket = BucketOf(account);
		auto       list   = Soulmarks::Load(DataBucket::GetData(bucket));
		if (list.size() >= Soulmarks::kMax) {
			Message(Chat::Red, "That account already has %zu soulmarks. Delete one first with /inquire.", Soulmarks::kMax);
			return;
		}
		Soulmarks::Put(in.id, std::to_string(account));
		Soulmarks::Put(in.gm_name, GetName());
		Soulmarks::Put(in.gm_id, std::to_string(AccountID()));
		in.time = static_cast<int32_t>(std::time(nullptr));
		list.push_back(in);
		DataBucket::SetData(bucket, Soulmarks::Store(list));
		Message(Chat::Yellow, "%s for %s saved.", in.type == Soulmarks::Praise ? "Praise" : "Warning", name.c_str());
	}
}
