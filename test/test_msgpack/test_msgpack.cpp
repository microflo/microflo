/*
 * MsgPack subset codec tests for MicroFlo 2.0.
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 *
 * Round-trips and malformed-input handling for the bounded MsgPack codec
 * that msg/* components (and later the FBP runtime codecs) build on.
 */



#include <unity.h>

#include "microflo/msgpack.hpp"
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

void testIntRoundTrip(void) {
	uint8_t buf[64];
	const int32_t values[] = {
		0, 1, 127, -1, -33, 128, 255, 256, 65535, 65536,
		2147483647, -128, -32768, -2147483647 - 1
	};
	for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
		MsgPack::Writer w(buf, sizeof(buf));
		TEST_ASSERT_TRUE(w.putInt(values[i]));
		MsgPack::Reader r(buf, w.size());
		int32_t out = 0;
		TEST_ASSERT_TRUE(r.readInt(out));
		TEST_ASSERT_EQUAL_INT32(values[i], out);
		TEST_ASSERT_TRUE(r.done());
	}
}

void testBoolAndNilRoundTrip(void) {
	uint8_t buf[16];
	MsgPack::Writer w(buf, sizeof(buf));
	TEST_ASSERT_TRUE(w.putNil());
	TEST_ASSERT_TRUE(w.putBool(true));
	TEST_ASSERT_TRUE(w.putBool(false));

	MsgPack::Reader r(buf, w.size());
	TEST_ASSERT_EQUAL(MsgPack::Type::Nil, r.peek());
	TEST_ASSERT_TRUE(r.readNil());
	bool b = false;
	TEST_ASSERT_TRUE(r.readBool(b));
	TEST_ASSERT_TRUE(b);
	TEST_ASSERT_TRUE(r.readBool(b));
	TEST_ASSERT_FALSE(b);
	TEST_ASSERT_TRUE(r.done());
}

void testStrRoundTrip(void) {
	uint8_t buf[128];
	MsgPack::Writer w(buf, sizeof(buf));

	// fixstr (≤31), str8 (≤255)
	const char *shortStr = "hello";
	const char longStr[40] = "012345678901234567890123456789012345678";
	TEST_ASSERT_TRUE(w.putStr(shortStr, strlen(shortStr)));
	TEST_ASSERT_TRUE(w.putStr(longStr, strlen(longStr)));

	MsgPack::Reader r(buf, w.size());
	const char *s = 0;
	size_t len = 0;
	TEST_ASSERT_TRUE(r.readStr(s, len));
	TEST_ASSERT_EQUAL_UINT32(5, len);
	TEST_ASSERT_EQUAL_MEMORY(shortStr, s, 5);
	TEST_ASSERT_TRUE(r.readStr(s, len));
	TEST_ASSERT_EQUAL_UINT32(strlen(longStr), len);
	TEST_ASSERT_EQUAL_MEMORY(longStr, s, len);
	TEST_ASSERT_TRUE(r.done());
}

void testBinRoundTrip(void) {
	uint8_t buf[64];
	MsgPack::Writer w(buf, sizeof(buf));
	const uint8_t payload[] = { 0x00, 0xFF, 0x42, 0x00 };
	TEST_ASSERT_TRUE(w.putBin(payload, sizeof(payload)));

	MsgPack::Reader r(buf, w.size());
	TEST_ASSERT_EQUAL(MsgPack::Type::Bin, r.peek());
	const uint8_t *d = 0;
	size_t len = 0;
	TEST_ASSERT_TRUE(r.readBin(d, len));
	TEST_ASSERT_EQUAL_UINT32(sizeof(payload), len);
	TEST_ASSERT_EQUAL_MEMORY(payload, d, len);
	TEST_ASSERT_TRUE(r.done());
}

void testArrayAndMapRoundTrip(void) {
	uint8_t buf[64];
	MsgPack::Writer w(buf, sizeof(buf));
	TEST_ASSERT_TRUE(w.putArrayHeader(2));
	TEST_ASSERT_TRUE(w.putInt(1));
	TEST_ASSERT_TRUE(w.putInt(2));

	MsgPack::Reader r(buf, w.size());
	size_t n = 0;
	TEST_ASSERT_TRUE(r.readArrayHeader(n));
	TEST_ASSERT_EQUAL_UINT32(2, n);
	int32_t v = 0;
	TEST_ASSERT_TRUE(r.readInt(v));
	TEST_ASSERT_EQUAL_INT32(1, v);
	TEST_ASSERT_TRUE(r.readInt(v));
	TEST_ASSERT_EQUAL_INT32(2, v);
	TEST_ASSERT_TRUE(r.done());

	MsgPack::Writer w2(buf, sizeof(buf));
	TEST_ASSERT_TRUE(w2.putMapHeader(1));
	TEST_ASSERT_TRUE(w2.putStr("k", 1));
	TEST_ASSERT_TRUE(w2.putInt(7));

	MsgPack::Reader r2(buf, w2.size());
	TEST_ASSERT_TRUE(r2.readMapHeader(n));
	TEST_ASSERT_EQUAL_UINT32(1, n);
	const char *key = 0;
	size_t klen = 0;
	TEST_ASSERT_TRUE(r2.readStr(key, klen));
	TEST_ASSERT_EQUAL_UINT32(1, klen);
	TEST_ASSERT_TRUE(r2.readInt(v));
	TEST_ASSERT_EQUAL_INT32(7, v);
	TEST_ASSERT_TRUE(r2.done());
}

void testSkipWalksNested(void) {
	uint8_t buf[128];
	MsgPack::Writer w(buf, sizeof(buf));
	// [1, {"a": "b"}, 0xFF-bytes]
	TEST_ASSERT_TRUE(w.putArrayHeader(3));
	TEST_ASSERT_TRUE(w.putInt(1));
	TEST_ASSERT_TRUE(w.putMapHeader(1));
	TEST_ASSERT_TRUE(w.putStr("a", 1));
	TEST_ASSERT_TRUE(w.putStr("b", 1));
	TEST_ASSERT_TRUE(w.putBin((const uint8_t *)"\xFF\x01", 2));

	MsgPack::Reader r(buf, w.size());
	TEST_ASSERT_TRUE(r.skip());
	TEST_ASSERT_TRUE(r.done());
}

void testTruncatedInputFailsCleanly(void) {
	uint8_t buf[16];
	MsgPack::Writer w(buf, sizeof(buf));
	TEST_ASSERT_TRUE(w.putStr("hello", 5));

	// Every truncation must fail without overrunning
	for (size_t cut = 0; cut < w.size(); cut++) {
		MsgPack::Reader r(buf, cut);
		const char *s = 0;
		size_t len = 0;
		TEST_ASSERT_FALSE(r.readStr(s, len));
		TEST_ASSERT_FALSE(r.ok());
	}
}

void testFloatPayloadRoundTrip(void) {
	// Floats live inside record payloads. Encode/decode as doubles
	uint8_t buf[16];
	MsgPack::Writer w(buf, sizeof(buf));
	TEST_ASSERT_TRUE(w.putFloat(-9.8));

	MsgPack::Reader r(buf, w.size());
	TEST_ASSERT_EQUAL(MsgPack::Type::Float, r.peek());
	double v = 0;
	TEST_ASSERT_TRUE(r.readFloat(v));
	// Unity double precision needs UNITY_INCLUDE_DOUBLE. Compare via the
	// encoded bit pattern instead
	double expected = -9.8;
	TEST_ASSERT_TRUE(memcmp(&v, &expected, sizeof(double)) == 0);
	TEST_ASSERT_TRUE(r.done());

	// skip() passes over floats (records may carry them)
	uint8_t buf2[16];
	MsgPack::Writer w2(buf2, sizeof(buf2));
	TEST_ASSERT_TRUE(w2.putArrayHeader(2));
	TEST_ASSERT_TRUE(w2.putFloat(1.5));
	TEST_ASSERT_TRUE(w2.putInt(3));
	MsgPack::Reader r2(buf2, w2.size());
	TEST_ASSERT_TRUE(r2.skip());
	TEST_ASSERT_TRUE(r2.done());
}

void testUnsupportedTypesAreInvalid(void) {
	// ext 0xC7 is outside the value model
	const uint8_t extBytes[] = { 0xC7, 0x01, 0x00, 0x42 };
	MsgPack::Reader r(extBytes, sizeof(extBytes));
	TEST_ASSERT_EQUAL(MsgPack::Type::Invalid, r.peek());
	TEST_ASSERT_FALSE(r.ok());
}

void testWriterOverflowFailsCleanly(void) {
	uint8_t buf[5];
	MsgPack::Writer w(buf, sizeof(buf));
	TEST_ASSERT_TRUE(w.putInt(100000)); // exactly 5 bytes
	// Second value exceeds capacity
	TEST_ASSERT_FALSE(w.putInt(100000));
	TEST_ASSERT_FALSE(w.ok());
}

void testEmptyMapAndArray(void) {
	uint8_t buf[8];
	MsgPack::Writer w(buf, sizeof(buf));
	TEST_ASSERT_TRUE(w.putArrayHeader(0));
	TEST_ASSERT_TRUE(w.putMapHeader(0));

	MsgPack::Reader r(buf, w.size());
	size_t n = 99;
	TEST_ASSERT_TRUE(r.readArrayHeader(n));
	TEST_ASSERT_EQUAL_UINT32(0, n);
	TEST_ASSERT_TRUE(r.readMapHeader(n));
	TEST_ASSERT_EQUAL_UINT32(0, n);
	TEST_ASSERT_TRUE(r.done());
}

int main(void) {
	UNITY_BEGIN();
	RUN_TEST(testIntRoundTrip);
	RUN_TEST(testBoolAndNilRoundTrip);
	RUN_TEST(testStrRoundTrip);
	RUN_TEST(testBinRoundTrip);
	RUN_TEST(testArrayAndMapRoundTrip);
	RUN_TEST(testSkipWalksNested);
	RUN_TEST(testTruncatedInputFailsCleanly);
	RUN_TEST(testUnsupportedTypesAreInvalid);
	RUN_TEST(testWriterOverflowFailsCleanly);
	RUN_TEST(testFloatPayloadRoundTrip);
	RUN_TEST(testEmptyMapAndArray);
	return UNITY_END();
}
