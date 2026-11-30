/*
 * MicroFlo 2.0 — Packet unit tests.
 *
 * Exercises the legacy 0.6.x Packet model (union of bool/byte/integer/float/
 * pointer/error) while it is still the engine's value type. The 2.0 value
 * model (doc/modernization.md §6.1) replaces this suite in M2.
 *
 * Ported from test/pointertypes.cpp and test/errors.cpp of the 0.6.x tree.
 */

#include <unity.h>

#include "microflo/microflo.h"

void setUp(void) {}
void tearDown(void) {}

void testBoolPacket(void) {
	const Packet t = Packet(true);
	TEST_ASSERT_EQUAL(MsgBoolean, t.type());
	TEST_ASSERT_TRUE(t.isValid());
	TEST_ASSERT_TRUE(t.isBool());
	TEST_ASSERT_TRUE(t.isData());
	TEST_ASSERT_TRUE(t.asBool());

	const Packet f = Packet(false);
	TEST_ASSERT_TRUE(f.isBool());
	TEST_ASSERT_FALSE(f.asBool());
}

void testIntegerPacket(void) {
	const Packet p = Packet((long)-123456);
	TEST_ASSERT_EQUAL(MsgInteger, p.type());
	TEST_ASSERT_TRUE(p.isInteger());
	TEST_ASSERT_TRUE(p.isData());
	TEST_ASSERT_EQUAL_INT(-123456, p.asInteger());

	const Packet zero = Packet((long)0);
	TEST_ASSERT_EQUAL_INT(0, zero.asInteger());
}

void testBytePacket(void) {
	const Packet p = Packet((unsigned char)200);
	TEST_ASSERT_EQUAL(MsgByte, p.type());
	TEST_ASSERT_TRUE(p.isByte());
	TEST_ASSERT_TRUE(p.isData());
	TEST_ASSERT_EQUAL_UINT8(200, p.asByte());
}

void testFloatPacket(void) {
	const Packet p = Packet(1.5f);
	TEST_ASSERT_EQUAL(MsgFloat, p.type());
	TEST_ASSERT_TRUE(p.isFloat());
	TEST_ASSERT_TRUE(p.isNumber());
	TEST_ASSERT_EQUAL_FLOAT(1.5, p.asFloat());

	// Integers are numbers too
	const Packet i = Packet((long)7);
	TEST_ASSERT_TRUE(i.isNumber());
}

void testVoidPacket(void) {
	const Packet p = Packet();
	TEST_ASSERT_EQUAL(MsgVoid, p.type());
	TEST_ASSERT_TRUE(p.isVoid());
	TEST_ASSERT_TRUE(p.isValid());

	// Void reads as neutral values, per 0.6.x behavior
	TEST_ASSERT_TRUE(p.asBool());
	TEST_ASSERT_EQUAL_INT(0, p.asInteger());
}

void testErrorPacket(void) {
	const Packet err = Packet(ErrorUnsupportedType);

	// Errors can be detected with isError()
	TEST_ASSERT_TRUE(err.isError());
	// Errors are data
	TEST_ASSERT_TRUE(err.isData());
	// The error type/code is stored
	TEST_ASSERT_EQUAL_INT(ErrorUnsupportedType, err.asError());

	// Regular data does not pass isError()
	const Packet notError = Packet(true);
	TEST_ASSERT_FALSE(notError.isError());
}

// Each pointer type gets its own value, starting from 0
static MicroFlo::PointerType Point2Type = MICROFLO_DEFINE_POINTER_TYPE("Point2");
static MicroFlo::PointerType FloatBufferType = MICROFLO_DEFINE_POINTER_TYPE("FloatBuffer");

struct Point2 {
	int x;
	int y;
};

void testPointerPackets(void) {
	TEST_ASSERT_EQUAL_INT(0, Point2Type);
	TEST_ASSERT_EQUAL_INT(1, FloatBufferType);

	Point2 point = { 19, 84 };
	const Packet pointPacket = Packet(Point2Type, &point);
	TEST_ASSERT_TRUE(pointPacket.isData());

	// Should not pass for the wrong type
	TEST_ASSERT_NULL(pointPacket.asPointer(FloatBufferType));

	// Should pass as the right type, with pointed-to data intact
	const Point2 *packetPointer = (Point2 *)pointPacket.asPointer(Point2Type);
	TEST_ASSERT_NOT_NULL(packetPointer);
	TEST_ASSERT_EQUAL_INT(19, packetPointer->x);
	TEST_ASSERT_EQUAL_INT(84, packetPointer->y);
}

void testBracketPackets(void) {
	const Packet start = Packet(MsgBracketStart);
	TEST_ASSERT_TRUE(start.isStartBracket());
	TEST_ASSERT_FALSE(start.isEndBracket());

	const Packet end = Packet(MsgBracketEnd);
	TEST_ASSERT_TRUE(end.isEndBracket());
	TEST_ASSERT_FALSE(end.isStartBracket());

	// Brackets are stream framing, and count as data in the 0.6.x model
	TEST_ASSERT_TRUE(start.isData());
}

void testPacketEquality(void) {
	const Packet a = Packet((long)10);
	const Packet b = Packet((long)10);
	const Packet c = Packet((long)11);
	const Packet d = Packet(true);

	TEST_ASSERT_TRUE(a == b);
	TEST_ASSERT_FALSE(a == c);
	TEST_ASSERT_FALSE(a == d);
}

int main(void) {
	UNITY_BEGIN();
	RUN_TEST(testBoolPacket);
	RUN_TEST(testIntegerPacket);
	RUN_TEST(testBytePacket);
	RUN_TEST(testFloatPacket);
	RUN_TEST(testVoidPacket);
	RUN_TEST(testErrorPacket);
	RUN_TEST(testPointerPackets);
	RUN_TEST(testBracketPackets);
	RUN_TEST(testPacketEquality);
	return UNITY_END();
}
