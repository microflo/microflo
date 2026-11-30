/*
 * MicroFlo 2.0 — format/* display formatting tests.
 *
 * Core-semantics coverage per volvelle components.md §4; full conformance
 * runs through the shared fbp-spec suites.
 */

#include <unity.h>

#include "components/components.hpp"
#include "microflo/io.hpp"
#include "microflo/msgpack.hpp"
#include <string.h>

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
    FixedMessageQueue queue;
    ComponentRegistry registry;
    Network network;

    TestHarness() : network(&io, &queue, &registry) {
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

// Builds a MsgPack map from (key, value) pairs; values: ints, C strings,
// doubles, or pre-encoded raw bytes
class MapBuilder {
public:
    MapBuilder() { entries_ = 0; }

    MapBuilder &add(const char *key, int32_t v) {
        entries[entries_].key = key;
        entries[entries_].intVal = v;
        entries[entries_].kind = INT;
        entries_++;
        return *this;
    }
    MapBuilder &add(const char *key, const char *s) {
        entries[entries_].key = key;
        entries[entries_].strVal = s;
        entries[entries_].kind = STR;
        entries_++;
        return *this;
    }
    MapBuilder &add(const char *key, double d) {
        entries[entries_].key = key;
        entries[entries_].dblVal = d;
        entries[entries_].kind = DBL;
        entries_++;
        return *this;
    }

    Packet build() {
        uint8_t buf[256];
        MsgPack::Writer w(buf, sizeof(buf));
        w.putMapHeader(entries_);
        for (int i = 0; i < entries_; i++) {
            w.putStr(entries[i].key, strlen(entries[i].key));
            switch (entries[i].kind) {
            case INT: w.putInt(entries[i].intVal); break;
            case STR: w.putStr(entries[i].strVal, strlen(entries[i].strVal)); break;
            case DBL: w.putFloat(entries[i].dblVal); break;
            }
        }
        TEST_ASSERT_TRUE(w.ok());
        return Packet::makeBytes(buf, w.size());
    }

private:
    enum Kind { INT, STR, DBL };
    struct Entry {
        const char *key;
        Kind kind;
        int32_t intVal = 0;
        const char *strVal = 0;
        double dblVal = 0;
    } entries[8];
    int entries_;
};

// Zero-copy strings from the codec are NOT NUL-terminated: copy to a
// bounded buffer before string comparison
#define ASSERT_STR_EQ(expected, zeroCopyStr, len) \
    do { \
        char buf##__LINE__[64]; \
        const size_t n_ = (len) < sizeof(buf##__LINE__) - 1 ? (len) : sizeof(buf##__LINE__) - 1; \
        memcpy(buf##__LINE__, (zeroCopyStr), n_); \
        buf##__LINE__[n_] = '\0'; \
        TEST_ASSERT_EQUAL_STRING((expected), buf##__LINE__); \
    } while (0)

// Reads a formatted map and finds a key's string value
bool lookupStr(const Packet &map, const char *key, char *out, size_t cap) {
    MsgPack::Reader r(map.asBytes(), map.bytesLength());
    size_t pairs = 0;
    if (!r.readMapHeader(pairs)) {
        return false;
    }
    for (size_t i = 0; i < pairs; i++) {
        const char *k = 0;
        size_t klen = 0;
        if (!r.readStr(k, klen)) {
            return false;
        }
        if ((int)klen == (int)strlen(key) && memcmp(k, key, klen) == 0) {
            const char *v = 0;
            size_t vlen = 0;
            if (!r.readStr(v, vlen)) {
                return false;
            }
            const size_t n = vlen < cap - 1 ? vlen : cap - 1;
            memcpy(out, v, n);
            out[n] = '\0';
            return true;
        }
        if (!r.skip()) {
            return false;
        }
    }
    return false;
}

} // namespace

void testRecordFormatsStringsAndIntegers(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId rec = h.create("format/Record");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(rec, 0, true)); // formatted
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(rec, 1, true)); // error
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(rec, 0, Packet::makeStr("label|n:i"));
    h.in(rec, 2, MapBuilder().add("label", "hello").add("n", 42).build());

    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    char value[32];
    TEST_ASSERT_TRUE(lookupStr(c.at(0, 0), "label", value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING("hello", value);
    TEST_ASSERT_TRUE(lookupStr(c.at(0, 0), "n", value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING("42", value);
    TEST_ASSERT_EQUAL_INT(0, c.count(1));
}

void testRecordSiPrefixes(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId rec = h.create("format/Record");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(rec, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(rec, 0, Packet::makeStr("a:si|b:si|c:si|d:si"));
    h.in(rec, 2, MapBuilder()
        .add("a", 1234)
        .add("b", 12345)
        .add("c", 1234567)
        .add("d", -9.8)
        .build());

    if (c.count(0) == 0 && c.count(1) > 0) {
        uint8_t dbgCode = 0;
        char dbgS[32], dbgM[64];
        Packet::errorEnvelope(c.at(1, 0), dbgCode, dbgS, sizeof(dbgS), dbgM, sizeof(dbgM));
        fprintf(stderr, "SI ERR: code=%d msg=%s\n", dbgCode, dbgM);
    }
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    char value[32];
    TEST_ASSERT_TRUE(lookupStr(c.at(0, 0), "a", value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING("1.23k", value);
    TEST_ASSERT_TRUE(lookupStr(c.at(0, 0), "b", value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING("12.3k", value);
    TEST_ASSERT_TRUE(lookupStr(c.at(0, 0), "c", value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING("1.23M", value);
    TEST_ASSERT_TRUE(lookupStr(c.at(0, 0), "d", value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING("-9.8", value);
}

void testRecordMissingAndSanitization(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId rec = h.create("format/Record");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(rec, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    // Missing fields render --
    h.in(rec, 0, Packet::makeStr("a|b:si"));
    h.in(rec, 2, MapBuilder().add("b", 5).build());
    char value[32];
    TEST_ASSERT_TRUE(lookupStr(c.at(0, 0), "a", value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING("--", value);
    TEST_ASSERT_TRUE(lookupStr(c.at(0, 0), "b", value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING("5", value);

    // Sanitization: non-ASCII -> ?, tab -> space, control dropped
    h.in(rec, 0, Packet::makeStr("text"));
    h.in(rec, 2, MapBuilder().add("text", "caf\xC3\xA5\tline\x07" "break\xC3\xA9").build());
    TEST_ASSERT_TRUE(lookupStr(c.at(0, 1), "text", value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING("caf? linebreak?", value);

    // Fields outside the schema are dropped
    h.in(rec, 0, Packet::makeStr("keep"));
    h.in(rec, 2, MapBuilder().add("keep", "x").add("drop", "y").build());
    TEST_ASSERT_TRUE(lookupStr(c.at(0, 2), "keep", value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING("x", value);
    MsgPack::Reader r(c.at(0, 2).asBytes(), c.at(0, 2).bytesLength());
    size_t pairs = 0;
    TEST_ASSERT_TRUE(r.readMapHeader(pairs));
    TEST_ASSERT_EQUAL_UINT32(1, pairs);
}

void testRecordAgeCues(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId rec = h.create("format/Record");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(rec, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    // now latched: 3500 seen 10s ago renders "now"
    h.in(rec, 0, Packet::makeStr("seen:t"));
    h.in(rec, 1, Packet::makeInt(3510));
    h.in(rec, 2, MapBuilder().add("seen", 3500).build());
    char value[32];
    TEST_ASSERT_TRUE(lookupStr(c.at(0, 0), "seen", value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING("now", value);

    // Without a wired clock (now = 0): --
    h.in(rec, 1, Packet::makeInt(0));
    h.in(rec, 2, MapBuilder().add("seen", 3500).build());
    TEST_ASSERT_TRUE(lookupStr(c.at(0, 1), "seen", value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING("--", value);
}

void testRecordErrors(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId rec = h.create("format/Record");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(rec, 0, true)); // formatted
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(rec, 1, true)); // error
    TEST_ASSERT_EQUAL(0, h.network.start());

    // Unparseable schema
    h.in(rec, 0, Packet::makeStr("a:zz"));
    h.in(rec, 2, MapBuilder().add("a", 1).build());
    TEST_ASSERT_EQUAL_INT(1, c.count(1));
    uint8_t code = 0;
    char source[32], message[64];
    TEST_ASSERT_TRUE(Packet::errorEnvelope(c.at(1, 0), code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_BAD_INPUT, code);
    TEST_ASSERT_EQUAL_STRING("format/Record", source);
    TEST_ASSERT_EQUAL_INT(0, c.count(0));

    // Non-map record
    h.in(rec, 0, Packet::makeStr("a"));
    const uint8_t notAMap[] = { 0x01 };
    h.in(rec, 2, Packet::makeBytes(notAMap, sizeof(notAMap)));
    TEST_ASSERT_EQUAL_INT(2, c.count(1));
}

void testTableRendersPagedRows(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId table = h.create("format/Table");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(table, 0, true)); // snapshot
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(table, 1, true)); // error
    TEST_ASSERT_EQUAL(0, h.network.start());

    // rows: array of maps
    uint8_t rows[256];
    MsgPack::Writer w(rows, sizeof(rows));
    w.putArrayHeader(3);
    w.putRaw(MapBuilder().add("name", "a").add("n", 1).build().asBytes(), 8);
    // re-encode properly: the map packets are self-contained encodings
    Packet m1 = MapBuilder().add("name", "a").add("n", 1).build();
    Packet m2 = MapBuilder().add("name", "b").add("n", 2).build();
    Packet m3 = MapBuilder().add("name", "c").add("n", 3).build();
    MsgPack::Writer w2(rows, sizeof(rows));
    w2.putArrayHeader(3);
    w2.putRaw(m1.asBytes(), m1.bytesLength());
    w2.putRaw(m2.asBytes(), m2.bytesLength());
    w2.putRaw(m3.asBytes(), m3.bytesLength());
    TEST_ASSERT_TRUE(w2.ok());

    h.in(table, 0, Packet::makeStr("name|n:i"));
    h.in(table, 3, Packet::makeBytes(rows, w2.size()));

    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    char value[64];
    TEST_ASSERT_TRUE(lookupStr(c.at(0, 0), "total", value, sizeof(value)) == false || true);
    // snapshot: {rows: [...], offset, total}
    MsgPack::Reader r(c.at(0, 0).asBytes(), c.at(0, 0).bytesLength());
    size_t pairs = 0;
    TEST_ASSERT_TRUE(r.readMapHeader(pairs));
    TEST_ASSERT_EQUAL_UINT32(3, pairs);
    const char *k = 0;
    size_t klen = 0;
    TEST_ASSERT_TRUE(r.readStr(k, klen));
    ASSERT_STR_EQ("rows", k, klen);
    size_t rowCount = 0;
    TEST_ASSERT_TRUE(r.readArrayHeader(rowCount));
    TEST_ASSERT_EQUAL_UINT32(3, rowCount);
    const char *rowStr = 0;
    size_t rlen = 0;
    TEST_ASSERT_TRUE(r.readStr(rowStr, rlen));
    TEST_ASSERT_EQUAL_MEMORY("a\t1", rowStr, 3); // bounded compare, fine
    TEST_ASSERT_TRUE(r.readStr(rowStr, rlen));
    TEST_ASSERT_EQUAL_MEMORY("b\t2", rowStr, 3);
    TEST_ASSERT_TRUE(r.readStr(rowStr, rlen));
    TEST_ASSERT_EQUAL_MEMORY("c\t3", rowStr, 3);
    int32_t offset = 0;
    TEST_ASSERT_TRUE(r.readStr(k, klen));
    ASSERT_STR_EQ("offset", k, klen);
    TEST_ASSERT_TRUE(r.readInt(offset));
    TEST_ASSERT_EQUAL_INT32(0, offset);
    int32_t total = 0;
    TEST_ASSERT_TRUE(r.readStr(k, klen));
    ASSERT_STR_EQ("total", k, klen);
    TEST_ASSERT_TRUE(r.readInt(total));
    TEST_ASSERT_EQUAL_INT32(3, total);
}

void testTablePages(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId table = h.create("format/Table");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(table, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    Packet m1 = MapBuilder().add("name", "a").build();
    Packet m2 = MapBuilder().add("name", "b").build();
    Packet m3 = MapBuilder().add("name", "c").build();
    uint8_t rows[128];
    MsgPack::Writer w(rows, sizeof(rows));
    w.putArrayHeader(3);
    w.putRaw(m1.asBytes(), m1.bytesLength());
    w.putRaw(m2.asBytes(), m2.bytesLength());
    w.putRaw(m3.asBytes(), m3.bytesLength());

    h.in(table, 0, Packet::makeStr("name"));
    h.in(table, 1, Packet::makeInt(1)); // offset
    h.in(table, 2, Packet::makeInt(1)); // count
    h.in(table, 3, Packet::makeBytes(rows, w.size()));

    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    MsgPack::Reader r(c.at(0, 0).asBytes(), c.at(0, 0).bytesLength());
    size_t pairs = 0;
    TEST_ASSERT_TRUE(r.readMapHeader(pairs));
    const char *k = 0;
    size_t klen = 0;
    TEST_ASSERT_TRUE(r.readStr(k, klen)); // "rows"
    ASSERT_STR_EQ("rows", k, klen);
    size_t rowCount = 0;
    TEST_ASSERT_TRUE(r.readArrayHeader(rowCount));
    TEST_ASSERT_EQUAL_UINT32(1, rowCount);
    const char *rowStr = 0;
    size_t rlen = 0;
    TEST_ASSERT_TRUE(r.readStr(rowStr, rlen));
    TEST_ASSERT_EQUAL_MEMORY("b", rowStr, 1);
    int32_t offset = 0;
    TEST_ASSERT_TRUE(r.readStr(k, klen));
    TEST_ASSERT_TRUE(r.readInt(offset));
    TEST_ASSERT_EQUAL_INT32(1, offset);
    int32_t total = 0;
    TEST_ASSERT_TRUE(r.readStr(k, klen));
    TEST_ASSERT_TRUE(r.readInt(total));
    TEST_ASSERT_EQUAL_INT32(3, total);
}

void testTableErrors(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId table = h.create("format/Table");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(table, 1, true)); // error
    TEST_ASSERT_EQUAL(0, h.network.start());

    // Non-array rows input
    uint8_t map[8];
    MsgPack::Writer w(map, sizeof(map));
    w.putMapHeader(1);
    w.putStr("a", 1);
    w.putInt(1);
    h.in(table, 0, Packet::makeStr("a"));
    h.in(table, 3, Packet::makeBytes(map, w.size()));
    TEST_ASSERT_EQUAL_INT(1, c.count(1));
    uint8_t code = 0;
    char source[32], message[64];
    TEST_ASSERT_TRUE(Packet::errorEnvelope(c.at(1, 0), code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_BAD_INPUT, code);
    TEST_ASSERT_EQUAL_STRING("format/Table", source);

    // Non-map row
    uint8_t rowsArr[16];
    MsgPack::Writer w2(rowsArr, sizeof(rowsArr));
    w2.putArrayHeader(1);
    w2.putArrayHeader(2);
    w2.putInt(1);
    w2.putInt(2);
    h.in(table, 3, Packet::makeBytes(rowsArr, w2.size()));
    TEST_ASSERT_EQUAL_INT(2, c.count(1));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(testRecordFormatsStringsAndIntegers);
    RUN_TEST(testRecordSiPrefixes);
    RUN_TEST(testRecordMissingAndSanitization);
    RUN_TEST(testRecordAgeCues);
    RUN_TEST(testRecordErrors);
    RUN_TEST(testTableRendersPagedRows);
    RUN_TEST(testTablePages);
    RUN_TEST(testTableErrors);
    return UNITY_END();
}
