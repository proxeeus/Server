#ifndef COMMON_TRILOGY_NET_H
#define COMMON_TRILOGY_NET_H

#include <cstdint>
#include <string>
#include <vector>

// Wire rules of the 2001 client's network layer that login, world and zone share.
// Header only and free of server types: tests/trilogy_net_test.h.
namespace TrilogyNet {

constexpr uint8_t AckCumulative = 0x04;
constexpr uint8_t AckWindow     = 0x08;

// Bytes the ack takes in a client packet, after SEQ: a 2-byte ack if either ack bit is set, then
// (hdr1 >> 4) mask bytes (eqgame.exe 0x4f2990; written by 0x4f60a0).  0x08 is the client's form when
// it is missing a packet and already holds later ones: its ack is where the mask starts, NOT "I have
// everything up to here", so it must be skipped and never used to drop packets waiting for a resend.
constexpr int AckBytes(uint8_t hdr1)
{
	return ((hdr1 & (AckCumulative | AckWindow)) ? 2 : 0) + (hdr1 >> 4);
}

// Fragments AFTER the first one, 0 = goes out whole.  The client cuts opcode + payload into pieces of
// 512 (0x4f3570), so the first piece holds 510 bytes of payload.
constexpr int ExtraFragments(uint32_t plen)
{
	return static_cast<int>((plen + 1) >> 9);
}

// LS_OP_SessionId.  The client reads string, string, int32 back to back (eqmain.dll 0x10021c20), so the
// second string starts right after the first one, however long that is.
inline std::vector<uint8_t> SessionId(const std::string& session_id)
{
	std::vector<uint8_t> out(session_id.begin(), session_id.end());
	out.push_back(0);
	for (const char c : std::string("unused")) out.push_back(static_cast<uint8_t>(c));
	out.push_back(0);
	out.insert(out.end(), { 4, 0, 0, 0 });
	return out;
}

} // namespace TrilogyNet

#endif
