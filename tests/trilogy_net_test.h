#ifndef __EQEMU_TESTS_TRILOGY_NET_H
#define __EQEMU_TESTS_TRILOGY_NET_H

#include "cppunit/cpptest.h"
#include "../common/patches/trilogy_net.h"

class TrilogyNetTest : public Test::Suite {
	typedef void(TrilogyNetTest::*TestFunction)(void);
public:
	TrilogyNetTest() {
		TEST_ADD(TrilogyNetTest::AckForms);
		TEST_ADD(TrilogyNetTest::FragmentsLikeTheClient);
		TEST_ADD(TrilogyNetTest::NoPieceOver512);
		TEST_ADD(TrilogyNetTest::SessionIdReadBack);
	}
	~TrilogyNetTest() {}

private:
	void AckForms()
	{
		TEST_ASSERT(TrilogyNet::AckBytes(0x00) == 0);
		TEST_ASSERT(TrilogyNet::AckBytes(0x04) == 2);
		TEST_ASSERT(TrilogyNet::AckBytes(0x34) == 5);
		TEST_ASSERT(TrilogyNet::AckBytes(0x08) == 2);
		TEST_ASSERT(TrilogyNet::AckBytes(0xf8) == 17);
	}
	void FragmentsLikeTheClient()
	{
		// 0x4f3570: pieces = (total + 0x1ff) >> 9, total with the 2-byte opcode.
		for (uint32_t plen = 0; plen < 20000; ++plen)
			if (TrilogyNet::ExtraFragments(plen) != static_cast<int>((plen + 2 + 0x1ff) >> 9) - 1) {
				TEST_ASSERT(false);
				return;
			}
		TEST_ASSERT(TrilogyNet::ExtraFragments(510) == 0 && TrilogyNet::ExtraFragments(511) == 1);
	}
	void NoPieceOver512()
	{
		// The senders cut 510, 512, 512, ... and put the rest in the last piece.
		for (uint32_t plen = 511; plen < 20000; ++plen) {
			const int64_t last = static_cast<int64_t>(plen) - 510 - 512 * (TrilogyNet::ExtraFragments(plen) - 1);
			if (last < 1 || last > 512) {
				TEST_ASSERT(false);
				return;
			}
		}
		TEST_ASSERT(true);
	}
	void SessionIdReadBack()
	{
		for (const std::string id : { "ls#4", "ls#123456", "ls#1234567890" }) {
			const auto  b = TrilogyNet::SessionId(id);
			const char* p = reinterpret_cast<const char*>(b.data());
			const std::string first(p), second(p + first.size() + 1);
			const size_t at = first.size() + second.size() + 2;
			TEST_ASSERT(first == id && second == "unused");
			TEST_ASSERT(b.size() == at + 4 && b[at] == 4 && b[at + 1] == 0);
		}
	}
};

#endif
