/*
 * MicroFlo 2.0 packet unit tests.
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 *
 * Exercises the 2.0 value model (doc/modernization.md §6.1): the five
 * wire-safe payload types (bang, bool, int, str, bytes), bracket framing,
 * and the standard error envelope ([u8 code, str source, str message] as
 * a bounded MsgPack Bytes packet).
 */



#include <unity.h>

#include "microflo/microflo.h"
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

void testBangPacket(void) {
	const Packet p = Packet::bang();
	TEST_ASSERT_EQUAL(Packet::Type::Bang, p.type());
	TEST_ASSERT_TRUE(p.isBang());
	TEST_ASSERT_TRUE(p.isData());
	TEST_ASSERT_EQUAL_STRING("bang", Packet::typeName(p.type()));
}

void testBoolPacket(void) {
	const Packet t = Packet::makeBool(true);
	TEST_ASSERT_TRUE(t.isBool());
	TEST_ASSERT_TRUE(t.isData());
	TEST_ASSERT_TRUE(t.asBool());
	TEST_ASSERT_EQUAL_STRING("bool", Packet::typeName(t.type()));

	const Packet f = Packet::makeBool(false);
	TEST_ASSERT_FALSE(f.asBool());
	TEST_ASSERT_TRUE(t != f);
}

void testIntPacket(void) {
	const Packet p = Packet::makeInt(-123456);
	TEST_ASSERT_TRUE(p.isInt());
	TEST_ASSERT_TRUE(p.isData());
	TEST_ASSERT_EQUAL_INT32(-123456, p.asInt());
	TEST_ASSERT_EQUAL_STRING("int", Packet::typeName(p.type()));

	// Full signed 32-bit range (the long parity bug is fixed by int32_t)
	const Packet lo = Packet::makeInt(-2147483647 - 1);
	const Packet hi = Packet::makeInt(2147483647);
	TEST_ASSERT_EQUAL_INT32(-2147483648, lo.asInt());
	TEST_ASSERT_EQUAL_INT32(2147483647, hi.asInt());
}

void testStrPacket(void) {
	const char *hello = "hello";
	const Packet p = Packet::makeStr(hello);
	TEST_ASSERT_TRUE(p.isStr());
	TEST_ASSERT_TRUE(p.isData());
	TEST_ASSERT_EQUAL_STRING(hello, p.asStr());
	TEST_ASSERT_EQUAL_UINT32(5, p.strLength());
	TEST_ASSERT_EQUAL_STRING("string", Packet::typeName(p.type()));

	// Over-long strings truncate at a UTF-8 code-point boundary
	char longStr[MICROFLO_MAX_STR_BYTES + 10];
	memset(longStr, 'a', sizeof(longStr));
	const Packet truncated = Packet::makeStr(longStr);
	TEST_ASSERT_EQUAL_UINT32(MICROFLO_MAX_STR_BYTES, truncated.strLength());
	TEST_ASSERT_EQUAL_STRING_LEN(longStr, truncated.asStr(), MICROFLO_MAX_STR_BYTES);
}

void testStrPacketUtf8Boundary(void) {
	// 255-byte cap. Fill with 2-byte sequences (for example 0xC3 0xA5 = å). The
	// truncation must never split a code point: byte count stays even, so
	// an odd cap lands one byte short
	char utf[MICROFLO_MAX_STR_BYTES + 4];
	for (size_t i = 0; i + 1 < sizeof(utf); i += 2) {
		utf[i] = (char)0xC3;
		utf[i + 1] = (char)0xA5;
	}
	const Packet p = Packet::makeStr(utf, sizeof(utf));
	// Never splits a code point: byte count is even, so an odd cap lands
	// exactly one byte short
	TEST_ASSERT_EQUAL_UINT32(MICROFLO_MAX_STR_BYTES - 1, p.strLength());
	TEST_ASSERT_TRUE(p.asStr() != 0);
	TEST_ASSERT_EQUAL_UINT32(0, p.strLength() % 2);
}

void testBytesPacket(void) {
	const uint8_t data[] = { 0x01, 0x02, 0x03, 0xFF };
	const Packet p = Packet::makeBytes(data, sizeof(data));
	TEST_ASSERT_TRUE(p.isBytes());
	TEST_ASSERT_TRUE(p.isData());
	TEST_ASSERT_EQUAL_UINT32(sizeof(data), p.bytesLength());
	TEST_ASSERT_EQUAL_MEMORY(data, p.asBytes(), sizeof(data));
	TEST_ASSERT_EQUAL_STRING("buffer", Packet::typeName(p.type()));

	// Over-long byte slices clamp to the wire limit
	uint8_t big[MICROFLO_MAX_PACKET_BYTES + 10];
	memset(big, 7, sizeof(big));
	const Packet clamped = Packet::makeBytes(big, sizeof(big));
	TEST_ASSERT_EQUAL_UINT32(MICROFLO_MAX_PACKET_BYTES, clamped.bytesLength());
	TEST_ASSERT_EQUAL_MEMORY(big, clamped.asBytes(), MICROFLO_MAX_PACKET_BYTES);
}

void testBracketPackets(void) {
	const Packet start = Packet::bracketStart();
	TEST_ASSERT_TRUE(start.isBracketStart());
	TEST_ASSERT_FALSE(start.isBracketEnd());

	const Packet end = Packet::bracketEnd();
	TEST_ASSERT_TRUE(end.isBracketEnd());
	TEST_ASSERT_FALSE(end.isBracketStart());

	// Brackets are stream framing, and count as data
	TEST_ASSERT_TRUE(start.isData());
	TEST_ASSERT_TRUE(end.isData());
}

void testVoidAndTickPackets(void) {
	const Packet v = Packet();
	TEST_ASSERT_TRUE(v.isVoid());
	TEST_ASSERT_FALSE(v.isData());

	const Packet t = Packet::tick();
	TEST_ASSERT_TRUE(t.isTick());
	TEST_ASSERT_FALSE(t.isData());
}

void testPacketEquality(void) {
	const Packet a = Packet::makeInt(10);
	const Packet b = Packet::makeInt(10);
	const Packet c = Packet::makeInt(11);
	const Packet d = Packet::makeBool(true);
	const Packet s1 = Packet::makeStr("x");
	const Packet s2 = Packet::makeStr("x");
	const Packet s3 = Packet::makeStr("y");

	TEST_ASSERT_TRUE(a == b);
	TEST_ASSERT_TRUE(s1 == s2);
	TEST_ASSERT_FALSE(a == c);
	TEST_ASSERT_FALSE(a == d);
	TEST_ASSERT_FALSE(s1 == s3);
	TEST_ASSERT_TRUE(a != c);
	TEST_ASSERT_TRUE(Packet::bang() == Packet::bang());
	TEST_ASSERT_TRUE(Packet() == Packet());
}

void testErrorEnvelopeRoundtrip(void) {
	const Packet p = Packet::makeError(ErrorCode::ERR_BAD_INPUT, "math/Add", "value out of range");
	TEST_ASSERT_TRUE(p.isBytes());
	TEST_ASSERT_TRUE(p.bytesLength() <= MICROFLO_MAX_ERROR_BYTES);

	uint8_t code = 0;
	char source[MICROFLO_MAX_STR_BYTES + 1];
	char message[MICROFLO_MAX_STR_BYTES + 1];
	TEST_ASSERT_TRUE(Packet::errorEnvelope(p, code, source, sizeof(source), message, sizeof(message)));
	TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_BAD_INPUT, code);
	TEST_ASSERT_EQUAL_STRING("math/Add", source);
	TEST_ASSERT_EQUAL_STRING("value out of range", message);
}

void testErrorEnvelopeTruncates(void) {
	char huge[400];
	memset(huge, 'x', sizeof(huge) - 1);
	huge[sizeof(huge) - 1] = '\0';

	const Packet p = Packet::makeError(ErrorCode::ERR_LIMIT, "msg/SetField", huge);
	TEST_ASSERT_TRUE(p.isBytes());
	TEST_ASSERT_TRUE(p.bytesLength() <= MICROFLO_MAX_ERROR_BYTES);

	uint8_t code = 0;
	char source[64];
	char message[64];
	TEST_ASSERT_TRUE(Packet::errorEnvelope(p, code, source, sizeof(source), message, sizeof(message)));
	TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_LIMIT, code);
	TEST_ASSERT_EQUAL_STRING("msg/SetField", source);
	// Message was truncated, UTF-8 safely (all 'x' here)
	const size_t mlen = strlen(message);
	TEST_ASSERT_TRUE(mlen > 0 && mlen < sizeof(message));
}

void testErrorEnvelopeRejectsNonEnvelope(void) {
	const uint8_t garbage[] = { 0x01, 0x02, 0x03, 0x04 };
	const Packet p = Packet::makeBytes(garbage, sizeof(garbage));
	uint8_t code = 0;
	char source[64];
	char message[64];
	TEST_ASSERT_FALSE(Packet::errorEnvelope(p, code, source, sizeof(source), message, sizeof(message)));

	const Packet notBytes = Packet::makeInt(5);
	TEST_ASSERT_FALSE(Packet::errorEnvelope(notBytes, code, source, sizeof(source), message, sizeof(message)));
}

void testUtf8TruncateHelper(void) {
	char dst[8];

	// ASCII string that fits is copied whole
	TEST_ASSERT_EQUAL_UINT32(6, utf8TruncateTo(dst, sizeof(dst), "abcdef", 6));
	TEST_ASSERT_EQUAL_STRING("abcdef", dst);

	// ASCII truncation at cap
	TEST_ASSERT_EQUAL_UINT32(7, utf8TruncateTo(dst, sizeof(dst), "abcdefghij", 10));
	TEST_ASSERT_EQUAL_STRING("abcdefg", dst);

	// Multibyte sequence: cap 8 fits at most 3 complete 2-byte code points
	// (the 4th would need 8 bytes, exceeding the 7-byte safe cap)
	const char utf[] = "\xC3\xA5\xC3\xA5\xC3\xA5\xC3\xA5\xC3\xA5"; // 10 bytes
	TEST_ASSERT_EQUAL_UINT32(6, utf8TruncateTo(dst, sizeof(dst), utf, 10));
	TEST_ASSERT_EQUAL_UINT32(0, utf8TruncateTo(dst, 1, utf, 10));
	TEST_ASSERT_EQUAL_UINT32(0, utf8TruncateTo(dst, 0, "abc", 3));
}

int main(void) {
	UNITY_BEGIN();
	RUN_TEST(testBangPacket);
	RUN_TEST(testBoolPacket);
	RUN_TEST(testIntPacket);
	RUN_TEST(testStrPacket);
	RUN_TEST(testStrPacketUtf8Boundary);
	RUN_TEST(testBytesPacket);
	RUN_TEST(testBracketPackets);
	RUN_TEST(testVoidAndTickPackets);
	RUN_TEST(testPacketEquality);
	RUN_TEST(testErrorEnvelopeRoundtrip);
	RUN_TEST(testErrorEnvelopeTruncates);
	RUN_TEST(testErrorEnvelopeRejectsNonEnvelope);
	RUN_TEST(testUtf8TruncateHelper);
	return UNITY_END();
}
