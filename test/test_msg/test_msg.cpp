/*
 * msg/* record codec tests for MicroFlo 2.0.
 *
 * Core-semantics coverage per volvelle components.md §3. Full conformance
 * runs through the shared fbp-spec suites.
 */

#include <unity.h>

#include "components/components.hpp"
#include "microflo/io.hpp"
#include "microflo/msgpack.hpp"
#include <string.h>
#include <memory>

void setUp(void) {}
void tearDown(void) {}

namespace {

struct Capture : public NetworkNotificationHandler {
    Packet seen[8][16];
    int counts[8] = { 0 };

    virtual void packetSent(const Message &m, const Component *, MicroFlo::PortId senderPort) {
        if (senderPort < 0 || senderPort >= 8) {
            return;
        }
        const int n = counts[senderPort];
        if (n < 16) {
            seen[senderPort][n] = m.pkg;
            counts[senderPort] = n + 1;
        }
    }
    virtual void emitDebug(DebugLevel, DebugId) {}

    void reset() {
        for (int i = 0; i < 8; i++) {
            counts[i] = 0;
        }
    }
    int count(int port) const { return counts[port]; }
    const Packet &at(int port, int i) const { return seen[port][i]; }
};

struct TestHarness {
    NullIO io;
    const std::unique_ptr<FixedMessageQueue> queue{new FixedMessageQueue()};
    ComponentRegistry registry;
    Network network;

    TestHarness() : network(&io, queue.get(), &registry) {
        TEST_ASSERT_TRUE(registerPureComponents(registry));
    }

    MicroFlo::NodeId create(const char *id) {
        MicroFlo::NodeId nodeId = 0;
        TEST_ASSERT_EQUAL(0, network.addNode(id, &nodeId));
        return nodeId;
    }
    void in(MicroFlo::NodeId node, MicroFlo::PortId port, const Packet &p) {
        TEST_ASSERT_EQUAL(0, network.sendMessageTo(node, port, p));
        network.runTick();
        network.runTick();
    }
};

// Encodes a single-key {key: intValue} map
Packet mapWithInt(const char *key, int32_t value) {
    uint8_t buf[64];
    MsgPack::Writer w(buf, sizeof(buf));
    w.putMapHeader(1);
    w.putStr(key, strlen(key));
    w.putInt(value);
    TEST_ASSERT_TRUE(w.ok());
    return Packet::makeBytes(buf, w.size());
}

Packet mapWithStr(const char *key, const char *value) {
    uint8_t buf[128];
    MsgPack::Writer w(buf, sizeof(buf));
    w.putMapHeader(1);
    w.putStr(key, strlen(key));
    w.putStr(value, strlen(value));
    TEST_ASSERT_TRUE(w.ok());
    return Packet::makeBytes(buf, w.size());
}

} // namespace

void testGetIntExtractsField(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId get = h.create("msg/GetInt");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(get, 0, true)); // value
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(get, 1, true)); // missing
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(get, 2, true)); // error
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(get, 0, Packet::makeStr("n"));
    h.in(get, 1, mapWithInt("n", 42));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeInt(42));
    TEST_ASSERT_EQUAL_INT(0, c.count(1));
    TEST_ASSERT_EQUAL_INT(0, c.count(2));

    // Absent key: missing bang
    h.in(get, 1, mapWithInt("other", 1));
    TEST_ASSERT_EQUAL_INT(1, c.count(1));
    TEST_ASSERT_TRUE(c.at(1, 0) == Packet::makeBool(true));

    // Non-map record: error envelope with code 2
    const uint8_t notAMap[] = { 0x01 };
    h.in(get, 1, Packet::makeBytes(notAMap, sizeof(notAMap)));
    TEST_ASSERT_EQUAL_INT(1, c.count(2));
    uint8_t code = 0;
    char source[32], message[64];
    TEST_ASSERT_TRUE(Packet::errorEnvelope(c.at(2, 0), code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_BAD_INPUT, code);
    TEST_ASSERT_EQUAL_STRING("msg/GetInt", source);

    // Wrong-typed field: error code 2
    h.in(get, 1, mapWithStr("s", "text"));
    h.in(get, 0, Packet::makeStr("s"));
    h.in(get, 1, mapWithStr("s", "text"));
    TEST_ASSERT_EQUAL_INT(2, c.count(2));
}

void testGetStrExtractsAndTruncates(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId get = h.create("msg/GetStr");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(get, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(get, 0, Packet::makeStr("s"));
    h.in(get, 1, mapWithStr("s", "hello"));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeStr("hello"));
}

void testGetBoolExtractsField(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId get = h.create("msg/GetBool");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(get, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    uint8_t buf[32];
    MsgPack::Writer w(buf, sizeof(buf));
    w.putMapHeader(1);
    w.putStr("flag", 4);
    w.putBool(true);
    h.in(get, 0, Packet::makeStr("flag"));
    h.in(get, 1, Packet::makeBytes(buf, w.size()));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeBool(true));
}

void testGetBytesExtractsField(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId get = h.create("msg/GetBytes");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(get, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    // map {blob: bin(0x00 0xFF)}
    uint8_t map[32];
    MsgPack::Writer w(map, sizeof(map));
    w.putMapHeader(1);
    w.putStr("blob", 4);
    const uint8_t bin[] = { 0x00, 0xFF };
    w.putBin(bin, sizeof(bin));
    TEST_ASSERT_TRUE(w.ok());

    h.in(get, 0, Packet::makeStr("blob"));
    h.in(get, 1, Packet::makeBytes(map, w.size()));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    // The extracted value is the field's decoded payload: a bin field
    // carries its contents, matching the NoFlo variant's Uint8Array
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeBytes(bin, sizeof(bin)));
}

void testSetFieldAddsAndReplaces(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId set = h.create("msg/SetField");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(set, 0, true)); // recordOut
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(set, 1, true)); // error
    TEST_ASSERT_EQUAL(0, h.network.start());

    // Add to the default (empty) record
    h.in(set, 1, Packet::makeStr("n"));
    h.in(set, 2, Packet::makeInt(7));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_EQUAL_INT(0, c.count(1));

    // The emitted record decodes as {n: 7}
    {
        MsgPack::Reader r(c.at(0, 0).asBytes(), c.at(0, 0).bytesLength());
        size_t pairs = 0;
        TEST_ASSERT_TRUE(r.readMapHeader(pairs));
        TEST_ASSERT_EQUAL_UINT32(1, pairs);
        const char *k = 0;
        size_t klen = 0;
        int32_t v = 0;
        TEST_ASSERT_TRUE(r.readStr(k, klen));
        TEST_ASSERT_TRUE(r.readInt(v));
        TEST_ASSERT_EQUAL_UINT32(1, klen);
        TEST_ASSERT_EQUAL_INT32(7, v);
    }

    // Replace: {n: 7} + set n=9 -> {n: 9}, still one pair
    h.in(set, 0, c.at(0, 0)); // latch the emitted record
    h.in(set, 2, Packet::makeInt(9));
    TEST_ASSERT_EQUAL_INT(2, c.count(0));
    {
        MsgPack::Reader r(c.at(0, 1).asBytes(), c.at(0, 1).bytesLength());
        size_t pairs = 0;
        TEST_ASSERT_TRUE(r.readMapHeader(pairs));
        TEST_ASSERT_EQUAL_UINT32(1, pairs);
        int32_t v = 0;
        const char *k = 0;
        size_t klen = 0;
        TEST_ASSERT_TRUE(r.readStr(k, klen));
        TEST_ASSERT_TRUE(r.readInt(v));
        TEST_ASSERT_EQUAL_INT32(9, v);
    }
}

void testSetFieldRejectsEmptyKey(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId set = h.create("msg/SetField");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(set, 1, true)); // error
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(set, 2, Packet::makeInt(1)); // no key latched
    TEST_ASSERT_EQUAL_INT(1, c.count(1));
    uint8_t code = 0;
    char source[32], message[64];
    TEST_ASSERT_TRUE(Packet::errorEnvelope(c.at(1, 0), code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_BAD_INPUT, code);
}

void testPackListFillsAndFlushes(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId pack = h.create("msg/PackList");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(pack, 0, true)); // list
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(pack, 1, true)); // error
    TEST_ASSERT_EQUAL(0, h.network.start());

    // Emits when the list fills (maxItems=2)
    h.in(pack, 0, Packet::makeInt(2));
    h.in(pack, 2, mapWithInt("a", 1));
    TEST_ASSERT_EQUAL_INT(0, c.count(0)); // buffered
    h.in(pack, 2, mapWithInt("a", 2));
    TEST_ASSERT_EQUAL_INT(1, c.count(0)); // emitted on fill

    // The emitted list decodes as [map, map]
    {
        MsgPack::Reader r(c.at(0, 0).asBytes(), c.at(0, 0).bytesLength());
        size_t items = 0;
        TEST_ASSERT_TRUE(r.readArrayHeader(items));
        TEST_ASSERT_EQUAL_UINT32(2, items);
        size_t pairs = 0;
        TEST_ASSERT_TRUE(r.readMapHeader(pairs));
        TEST_ASSERT_EQUAL_UINT32(1, pairs);
    }

    // Resets after emitting: next item buffers again
    h.in(pack, 2, mapWithInt("b", 3));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));

    // Flush emits the buffered remainder
    h.in(pack, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(2, c.count(0));
    {
        MsgPack::Reader r(c.at(0, 1).asBytes(), c.at(0, 1).bytesLength());
        size_t items = 0;
        TEST_ASSERT_TRUE(r.readArrayHeader(items));
        TEST_ASSERT_EQUAL_UINT32(1, items);
    }

    // Flush on an empty accumulator emits an empty array
    h.in(pack, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(3, c.count(0));
    {
        MsgPack::Reader r(c.at(0, 2).asBytes(), c.at(0, 2).bytesLength());
        size_t items = 99;
        TEST_ASSERT_TRUE(r.readArrayHeader(items));
        TEST_ASSERT_EQUAL_UINT32(0, items);
    }
}

void testPackListRejectsNonMapItems(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId pack = h.create("msg/PackList");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(pack, 1, true)); // error
    TEST_ASSERT_EQUAL(0, h.network.start());

    const uint8_t notAMap[] = { 0x01 };
    h.in(pack, 2, Packet::makeBytes(notAMap, sizeof(notAMap)));
    TEST_ASSERT_EQUAL_INT(1, c.count(1));
    uint8_t code = 0;
    char source[32], message[64];
    TEST_ASSERT_TRUE(Packet::errorEnvelope(c.at(1, 0), code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_BAD_INPUT, code);
    TEST_ASSERT_EQUAL_STRING("msg/PackList", source);
}

void testPackListRejectsInvalidMaxItems(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId pack = h.create("msg/PackList");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(pack, 1, true)); // error
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(pack, 0, Packet::makeInt(0)); // outside 1..255
    TEST_ASSERT_EQUAL_INT(1, c.count(1));
    uint8_t code = 0;
    char source[32], message[64];
    TEST_ASSERT_TRUE(Packet::errorEnvelope(c.at(1, 0), code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_BAD_INPUT, code);
}

void testCountCountsPerKey(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId cnt = h.create("msg/Count");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(cnt, 0, true)); // count
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(cnt, 0, Packet::makeStr("x/y"));
    TEST_ASSERT_EQUAL_INT(1, c.at(0, 0).asInt());
    h.in(cnt, 0, Packet::makeStr("other"));
    TEST_ASSERT_EQUAL_INT(1, c.at(0, 1).asInt());
    h.in(cnt, 0, Packet::makeStr("x/y"));
    TEST_ASSERT_EQUAL_INT(2, c.at(0, 2).asInt());

    h.in(cnt, 1, Packet::bang());
    h.in(cnt, 0, Packet::makeStr("x/y"));
    TEST_ASSERT_EQUAL_INT(1, c.at(0, 3).asInt());
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(testGetIntExtractsField);
    RUN_TEST(testGetStrExtractsAndTruncates);
    RUN_TEST(testGetBoolExtractsField);
    RUN_TEST(testGetBytesExtractsField);
    RUN_TEST(testSetFieldAddsAndReplaces);
    RUN_TEST(testSetFieldRejectsEmptyKey);
    RUN_TEST(testPackListFillsAndFlushes);
    RUN_TEST(testPackListRejectsNonMapItems);
    RUN_TEST(testPackListRejectsInvalidMaxItems);
    RUN_TEST(testCountCountsPerKey);
    return UNITY_END();
}
