/*
 * Text component tests for MicroFlo 2.0.
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 *
 * Covers the generic text utility group (bounded-memory text operators:
 * lines, splitting, lexical scanning, trimming, prefix matching,
 * joining, formatting). Structural formats are parsed by graphs built
 * from these, not by the components themselves.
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

// Captures packets sent by the component under test, per outport.
// Subscription notifications fire at send time, so no extra ticks are
// needed and arrival order is exact.
struct Capture : public NetworkNotificationHandler {
    // per outport: up to 32 packets
    Packet seen[8][32];
    int counts[8] = { 0 };

    virtual void packetSent(const Message &m, const Component *, MicroFlo::PortId senderPort) {
        if (senderPort < 0 || senderPort >= 8) {
            return;
        }
        const int n = counts[senderPort];
        if (n < 32) {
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
        network.runTick(); // flush sends from this activation to the sink
    }
};

bool strEq(const Packet &p, const char *s) {
    if (!p.isStr()) {
        return false;
    }
    const size_t len = strlen(s);
    return p.strLength() == len && memcmp(p.asStr(), s, len) == 0;
}

// Decodes a {kind, value, bin} token record. kind is copied, value
// returned as (pointer, length) for either encoding
struct TokenOut {
    char kind[16];
    const uint8_t *value;
    size_t valueLen;
    bool isStrValue;
};

bool decodeToken(const Packet &p, TokenOut &out) {
    if (!p.isBytes()) {
        return false;
    }
    MsgPack::Reader r(p.asBytes(), p.bytesLength());
    size_t pairs = 0;
    if (!r.readMapHeader(pairs) || pairs != 3) {
        return false;
    }
    const char *k = 0;
    size_t klen = 0;
    if (!r.readStr(k, klen) || klen != 4 || memcmp(k, "kind", 4) != 0) {
        return false;
    }
    if (!r.readStr(k, klen) || klen >= sizeof(out.kind)) {
        return false;
    }
    memcpy(out.kind, k, klen);
    out.kind[klen] = '\0';
    if (!r.readStr(k, klen) || klen != 5 || memcmp(k, "value", 5) != 0) {
        return false;
    }
    if (r.peek() == MsgPack::Type::Str) {
        const char *s = 0;
        if (!r.readStr(s, out.valueLen)) {
            return false;
        }
        out.value = (const uint8_t *)s;
        out.isStrValue = true;
        return true;
    }
    if (r.peek() == MsgPack::Type::Bin) {
        if (!r.readBin(out.value, out.valueLen)) {
            return false;
        }
        out.isStrValue = false;
        return true;
    }
    return false;
}

} // namespace

// text/Lines: outports line(0), done(1), error(2)
// text/Lines: outports line(0), done(1), error(2). inports append(0), end(1), next(2)
void testLinesStreamsLinesAndDone(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId lines = h.create("text/Lines");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(lines, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(lines, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(lines, 2, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    // Chunks append to the queue. One line per next
    h.in(lines, 0, Packet::makeStr("a\nbb\n"));
    TEST_ASSERT_EQUAL_INT(0, c.count(0));
    h.in(lines, 2, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "a"));
    h.in(lines, 2, Packet::bang());
    TEST_ASSERT_EQUAL_INT(2, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 1), "bb"));
    TEST_ASSERT_EQUAL_INT(0, c.count(1));

    // Trailing partial line is held until end
    h.in(lines, 0, Packet::makeStr("cc"));
    h.in(lines, 1, Packet::bang()); // end
    h.in(lines, 2, Packet::bang());
    TEST_ASSERT_EQUAL_INT(3, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 2), "cc"));
    h.in(lines, 2, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1, c.count(1)); // done after end + drained queue
}

void testLinesSplitsAcrossChunks(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId lines = h.create("text/Lines");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(lines, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(lines, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(lines, 0, Packet::makeStr("fir"));
    h.in(lines, 0, Packet::makeStr("st\nsecond"));
    TEST_ASSERT_EQUAL_INT(0, c.count(0));
    h.in(lines, 2, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "first"));
    // "second" is a trailing partial: only flushes after end
    h.in(lines, 1, Packet::bang());
    h.in(lines, 2, Packet::bang());
    TEST_ASSERT_TRUE(strEq(c.at(0, 1), "second"));
    h.in(lines, 2, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1, c.count(1));
}

void testLinesDropsOverlongLineWithEnvelope(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId lines = h.create("text/Lines");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(lines, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(lines, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(lines, 2, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    // A line spanning 300 bytes: the chunk truncates to the 255-byte Str
    // cap with no newline, so it accumulates as a pending partial line.
    // It only overflows once a terminator arrives: the accumulated line
    // is dropped with an error envelope, and scanning resumes.
    char big[260];
    for (int i = 0; i < 260; i++) {
        big[i] = 'x';
    }
    big[259] = '\0';
    h.in(lines, 0, Packet::makeStr(big, 259));
    TEST_ASSERT_EQUAL_INT(0, c.count(0));
    TEST_ASSERT_EQUAL_INT(0, c.count(2));

    h.in(lines, 0, Packet::makeStr("tail\nok\n"));
    TEST_ASSERT_EQUAL_INT(0, c.count(2));
    h.in(lines, 2, Packet::bang()); // next: the overlong line errors
    TEST_ASSERT_EQUAL_INT(1, c.count(2));
    TEST_ASSERT_EQUAL_INT(0, c.count(0));
    h.in(lines, 2, Packet::bang()); // next: "ok"
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "ok"));
}

// text/Split: outports field(0), done(1)
void testSplitWhitespaceModeCollapsesRuns(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId split = h.create("text/Split");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(split, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(split, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(split, 0, Packet::makeStr("  a  b\tc  ")); // latch text
    h.in(split, 3, Packet::bang()); // next (no delim latch: whitespace mode)
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "a"));
    h.in(split, 3, Packet::bang());
    TEST_ASSERT_TRUE(strEq(c.at(0, 1), "b"));
    h.in(split, 3, Packet::bang());
    TEST_ASSERT_TRUE(strEq(c.at(0, 2), "c"));
    h.in(split, 3, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1, c.count(1)); // done
    TEST_ASSERT_EQUAL_INT(3, c.count(0));
}

void testSplitWithDelimiterDropsEmptyFields(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId split = h.create("text/Split");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(split, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(split, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(split, 0, Packet::makeStr("a,,b")); // latch text
    h.in(split, 1, Packet::makeStr(",")); // latch delim
    h.in(split, 3, Packet::bang()); // next
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "a"));
    h.in(split, 3, Packet::bang());
    TEST_ASSERT_TRUE(strEq(c.at(0, 1), "b"));
    h.in(split, 3, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1, c.count(1));
    TEST_ASSERT_EQUAL_INT(2, c.count(0));
}

// text/Scan: outport out(0)
void testScanTokensChains(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId scan = h.create("text/Scan");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(scan, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(scan, 0, Packet::makeStr("A(b) OUT -> 'i p'"));
    TokenOut t;
    struct Expect {
        const char *kind;
        const char *value;
    };
    const Expect seq[] = {
        { "ident", "A" }, { "punct", "(" }, { "ident", "b" }, { "punct", ")" },
        { "ident", "OUT" }, { "punct", "-" }, { "punct", ">" },
        { "string", "'i p'" }, { "end", "" },
    };
    for (unsigned i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
        h.in(scan, 1, Packet::bang());
        TEST_ASSERT_TRUE_MESSAGE(decodeToken(c.at(0, i), t), "token record expected");
        TEST_ASSERT_EQUAL_STRING(seq[i].kind, t.kind);
        TEST_ASSERT_EQUAL_INT(strlen(seq[i].value), (int)t.valueLen);
        TEST_ASSERT_TRUE(memcmp(t.value, seq[i].value, t.valueLen) == 0);
    }
}

void testScanTokensJsonLiterals(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId scan = h.create("text/Scan");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(scan, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    TokenOut t;
    h.in(scan, 0, Packet::makeStr("{ \"a\": 1, \"b\": \"x(y)\" }"));
    h.in(scan, 1, Packet::bang());
    TEST_ASSERT_TRUE(decodeToken(c.at(0, 0), t));
    TEST_ASSERT_EQUAL_STRING("json", t.kind);
    TEST_ASSERT_EQUAL_INT(23, (int)t.valueLen);
    TEST_ASSERT_TRUE(memcmp(t.value, "{ \"a\": 1, \"b\": \"x(y)\" }", 23) == 0);

    h.in(scan, 1, Packet::bang());
    TEST_ASSERT_TRUE(decodeToken(c.at(0, 1), t));
    TEST_ASSERT_EQUAL_STRING("end", t.kind);

    // Nested object/array and an embedded apostrophe
    h.in(scan, 0, Packet::makeStr("[ {\"k\": \"a'b\"}, 42 ]"));
    h.in(scan, 1, Packet::bang());
    TEST_ASSERT_TRUE(decodeToken(c.at(0, 2), t));
    TEST_ASSERT_EQUAL_STRING("json", t.kind);
    TEST_ASSERT_EQUAL_INT(20, (int)t.valueLen);
    TEST_ASSERT_TRUE(memcmp(t.value, "[ {\"k\": \"a'b\"}, 42 ]", 20) == 0);
}

void testScanStringEscapeAndUnterminated(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId scan = h.create("text/Scan");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(scan, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    TokenOut t;
    h.in(scan, 0, Packet::makeStr("'a\\'b' -> IN C(c)"));
    h.in(scan, 1, Packet::bang());
    TEST_ASSERT_TRUE(decodeToken(c.at(0, 0), t));
    TEST_ASSERT_EQUAL_STRING("string", t.kind);
    TEST_ASSERT_EQUAL_INT(6, (int)t.valueLen);
    TEST_ASSERT_TRUE(memcmp(t.value, "'a\\'b'", 6) == 0);

    h.in(scan, 1, Packet::bang());
    TEST_ASSERT_TRUE(decodeToken(c.at(0, 1), t));
    TEST_ASSERT_EQUAL_STRING("punct", t.kind);
    TEST_ASSERT_EQUAL_INT(1, (int)t.valueLen);
    TEST_ASSERT_TRUE(memcmp(t.value, "-", 1) == 0);

    // Unterminated string reports an error token and keeps scanning
    h.in(scan, 0, Packet::makeStr("'oops tail"));
    h.in(scan, 1, Packet::bang());
    TEST_ASSERT_TRUE(decodeToken(c.at(0, 2), t));
    TEST_ASSERT_EQUAL_STRING("error", t.kind);
    h.in(scan, 1, Packet::bang());
    TEST_ASSERT_TRUE(decodeToken(c.at(0, 3), t));
    TEST_ASSERT_EQUAL_STRING("end", t.kind);
}

void testScanIdentClassIncludesSlashesAndDashes(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId scan = h.create("text/Scan");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(scan, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    TokenOut t;
    h.in(scan, 0, Packet::makeStr("core/my-comp_1 42"));
    h.in(scan, 1, Packet::bang());
    TEST_ASSERT_TRUE(decodeToken(c.at(0, 0), t));
    TEST_ASSERT_EQUAL_STRING("ident", t.kind);
    TEST_ASSERT_EQUAL_INT(14, (int)t.valueLen);
    TEST_ASSERT_TRUE(memcmp(t.value, "core/my-comp_1", 14) == 0);
    h.in(scan, 1, Packet::bang());
    TEST_ASSERT_TRUE(decodeToken(c.at(0, 1), t));
    TEST_ASSERT_EQUAL_STRING("json", t.kind);
    TEST_ASSERT_EQUAL_INT(2, (int)t.valueLen);
    TEST_ASSERT_TRUE(memcmp(t.value, "42", 2) == 0);
}

// text/Trim: outport out(0)
void testTrimStripsBothEnds(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId trim = h.create("text/Trim");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(trim, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(trim, 1, Packet::makeStr("  hello\t"));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "hello"));

    h.in(trim, 0, Packet::makeStr("-"));
    h.in(trim, 1, Packet::makeStr("--x-"));
    TEST_ASSERT_EQUAL_INT(2, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 1), "x"));
}

// text/StartsWith: outports match(0), rest(1)
void testStartsWithMatchAndRest(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId sw = h.create("text/StartsWith");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(sw, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(sw, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(sw, 0, Packet::makeStr("INPORT="));
    h.in(sw, 1, Packet::makeStr("INPORT=Read.IN:read"));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeBool(true));
    TEST_ASSERT_TRUE(strEq(c.at(1, 0), "Read.IN:read"));

    h.in(sw, 1, Packet::makeStr("A(a) -> B(b)"));
    TEST_ASSERT_EQUAL_INT(2, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 1) == Packet::makeBool(false));
    TEST_ASSERT_TRUE(strEq(c.at(1, 1), "A(a) -> B(b)"));
}

// text/Concat: outports out(0), error(1)
void testConcatJoinsAndLimits(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId cat = h.create("text/Concat");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(cat, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(cat, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(cat, 0, Packet::makeStr("a"));
    h.in(cat, 1, Packet::makeStr("b"));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "ab"));

    // 255-byte cap: 200 + 200 overflows. The left latch holds 200 bytes,
    // then a 200-byte right overflows it.
    char big[201];
    for (int i = 0; i < 200; i++) {
        big[i] = 'x';
    }
    big[200] = '\0';
    h.in(cat, 0, Packet::makeStr(big));
    h.in(cat, 1, Packet::makeStr(big));
    TEST_ASSERT_EQUAL_INT(1, c.count(1));
    TEST_ASSERT_EQUAL_INT(1, c.count(0)); // unchanged
}

// text/FromInt: outport out(0)
void testFromIntRendersDecimal(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId fi = h.create("text/FromInt");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(fi, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(fi, 0, Packet::makeInt(42));
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "42"));
    h.in(fi, 0, Packet::makeInt(-7));
    TEST_ASSERT_TRUE(strEq(c.at(0, 1), "-7"));
    h.in(fi, 0, Packet::makeInt(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 2), "0"));
}

// text/Replace: outport out(0), error(1)
void testReplaceSubstitutesCharset(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId rep = h.create("text/Replace");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(rep, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(rep, 0, Packet::makeStr("/."));
    h.in(rep, 1, Packet::makeStr("_"));
    h.in(rep, 2, Packet::makeStr("a/b.c"));
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "a_b_c"));
    h.in(rep, 2, Packet::makeStr("plain"));
    TEST_ASSERT_TRUE(strEq(c.at(0, 1), "plain"));
}

// text/ToInt: outports out(0), valid(1)
void testToIntParsesSignedDecimal(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId ti = h.create("text/ToInt");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(ti, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(ti, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(ti, 0, Packet::makeStr("42"));
    TEST_ASSERT_EQUAL_INT(42, c.at(0, 0).asInt());
    TEST_ASSERT_TRUE(c.at(1, 0).asBool());
    h.in(ti, 0, Packet::makeStr("-7"));
    TEST_ASSERT_EQUAL_INT(-7, c.at(0, 1).asInt());
    h.in(ti, 0, Packet::makeStr("x"));
    TEST_ASSERT_EQUAL_INT(3, c.count(1));
    TEST_ASSERT_FALSE(c.at(1, 2).asBool());
}

// text/Join: outports out(0), done(1)
void testJoinAccumulatesAndChunks(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId join = h.create("text/Join");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(join, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(join, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(join, 0, Packet::makeStr(", "));
    h.in(join, 1, Packet::makeStr("a"));
    h.in(join, 1, Packet::makeStr("b"));
    h.in(join, 2, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "a, b"));
    TEST_ASSERT_EQUAL_INT(1, c.count(1));

    // Chunks over 255 bytes: Str packets cap at 255, so accumulate
    // 255 + 50 = 305 bytes total
    char big[256];
    for (int i = 0; i < 255; i++) {
        big[i] = 'x';
    }
    h.in(join, 1, Packet::makeStr(big, 255));
    char tail[51];
    for (int i = 0; i < 50; i++) {
        tail[i] = 'y';
    }
    tail[50] = '\0';
    h.in(join, 1, Packet::makeStr(tail, 50));
    h.in(join, 2, Packet::bang());
    TEST_ASSERT_EQUAL_INT(3, c.count(0));
    TEST_ASSERT_EQUAL_INT(255, (int)c.at(0, 1).strLength());
    TEST_ASSERT_EQUAL_INT(52, (int)c.at(0, 2).strLength()); // sep + 50
    TEST_ASSERT_EQUAL_INT(2, c.count(1));

    // Accumulator reset after flush
    h.in(join, 1, Packet::makeStr("next"));
    h.in(join, 2, Packet::bang());
    TEST_ASSERT_EQUAL_INT(4, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 3), "next"));
}

void testJoinStreamsWhenFull(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId join = h.create("text/Join");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(join, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(join, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    char big[256];
    for (int i = 0; i < 255; i++) {
        big[i] = 'x';
    }
    h.in(join, 1, Packet::makeStr(big, 255));
    h.in(join, 2, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1, c.count(0)); // one 255-byte chunk

    // 8 packets of 255 bytes fill the 2048-byte buffer. The ninth streams
    // the accumulated bytes out as full chunks and keeps appending
    for (int i = 0; i < 9; i++) {
        h.in(join, 1, Packet::makeStr(big, 255));
    }
    TEST_ASSERT_EQUAL_INT(1 + 8, c.count(0)); // 8 streamed chunks of 255
    for (int i = 1; i <= 8; i++) {
        TEST_ASSERT_EQUAL_INT(255, (int)c.at(0, i).strLength());
    }
    TEST_ASSERT_EQUAL_INT(1, c.count(1)); // only the first flush's done so far
    h.in(join, 2, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1 + 8 + 1, c.count(0)); // remainder chunk
    TEST_ASSERT_EQUAL_INT(255, (int)c.at(0, 9).strLength());
    TEST_ASSERT_EQUAL_INT(2, c.count(1)); // done on each flush
}

// text/Cut: outports out(0), missing(1)
void testCutExtractsFieldsPositionally(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId cut = h.create("text/Cut");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(cut, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(cut, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(cut, 0, Packet::makeStr("Read.IN"));
    h.in(cut, 1, Packet::makeStr("."));
    h.in(cut, 2, Packet::makeInt(0));
    h.in(cut, 3, Packet::bang());
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "Read"));

    h.in(cut, 2, Packet::makeInt(1));
    h.in(cut, 3, Packet::bang());
    TEST_ASSERT_TRUE(strEq(c.at(0, 1), "IN"));

    h.in(cut, 2, Packet::makeInt(5));
    h.in(cut, 3, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1, c.count(1)); // missing
}

void testCutPreservesEmptyFields(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId cut = h.create("text/Cut");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(cut, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(cut, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(cut, 0, Packet::makeStr("a::c"));
    h.in(cut, 1, Packet::makeStr(":"));
    h.in(cut, 2, Packet::makeInt(1));
    h.in(cut, 3, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), ""));
}

// text/Dispatch: outports rest(0), index(1), none(2)
void testDispatchRoutesByPrefixTable(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId disp = h.create("text/Dispatch");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(disp, 0, true)); // rest
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(disp, 1, true)); // index
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(disp, 2, true)); // none
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(disp, 0, Packet::makeStr("@|#|INPORT=|OUTPORT="));
    h.in(disp, 1, Packet::makeStr("# a comment"));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), " a comment"));
    TEST_ASSERT_EQUAL_INT(1, c.count(1));
    TEST_ASSERT_TRUE(c.at(1, 0) == Packet::makeInt(1));
    TEST_ASSERT_EQUAL_INT(0, c.count(2));

    h.in(disp, 1, Packet::makeStr("INPORT=Read.IN:read"));
    TEST_ASSERT_EQUAL_INT(2, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 1), "Read.IN:read"));
    TEST_ASSERT_TRUE(c.at(1, 1) == Packet::makeInt(2));

    h.in(disp, 1, Packet::makeStr("A(a) -> B(b)"));
    TEST_ASSERT_EQUAL_INT(3, c.count(0));
    TEST_ASSERT_TRUE(strEq(c.at(0, 2), "A(a) -> B(b)"));
    TEST_ASSERT_EQUAL_INT(1, c.count(2)); // none
}

// text/Pair: outports out(0), first(1)
void testPairEmitsPrevAndCur(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId pair = h.create("text/Pair");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(pair, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(pair, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    // The first input emits only the first bang: nothing to pair with yet
    h.in(pair, 0, Packet::makeStr("a"));
    TEST_ASSERT_EQUAL_INT(0, c.count(0));
    TEST_ASSERT_EQUAL_INT(1, c.count(1)); // first

    h.in(pair, 0, Packet::makeStr("b"));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_EQUAL_INT(1, c.count(1)); // no second first

    MsgPack::Reader r(c.at(0, 0).asBytes(), c.at(0, 0).bytesLength());
    size_t pairs = 0;
    TEST_ASSERT_TRUE(r.readMapHeader(pairs));
    TEST_ASSERT_EQUAL_INT(2, (int)pairs);
    const char *k = 0;
    size_t klen = 0;
    TEST_ASSERT_TRUE(r.readStr(k, klen));
    TEST_ASSERT_EQUAL_INT(4, (int)klen);
    TEST_ASSERT_TRUE(memcmp(k, "prev", 4) == 0);
    const char *s = 0;
    size_t slen = 0;
    TEST_ASSERT_TRUE(r.readStr(s, slen));
    TEST_ASSERT_EQUAL_INT(1, (int)slen);
    TEST_ASSERT_TRUE(memcmp(s, "a", 1) == 0);

    h.in(pair, 0, Packet::makeStr("c"));
    TEST_ASSERT_EQUAL_INT(2, c.count(0));
    TEST_ASSERT_EQUAL_INT(1, c.count(1));
}


// text/Fields: outports f0(0), f1(1), f2(2), count(3)
void testFieldsExtractsPositionalTokens(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId f = h.create("text/Fields");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(f, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(f, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(f, 2, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(f, 3, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(f, 0, Packet::makeStr("IN  B"));
    h.in(f, 1, Packet::bang());
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "IN"));
    TEST_ASSERT_TRUE(strEq(c.at(1, 0), "B"));
    TEST_ASSERT_TRUE(strEq(c.at(2, 0), ""));
    TEST_ASSERT_TRUE(c.at(3, 0) == Packet::makeInt(2));

    h.in(f, 0, Packet::makeStr("  A  B  OUT  "));
    h.in(f, 1, Packet::bang());
    TEST_ASSERT_TRUE(strEq(c.at(0, 1), "A"));
    TEST_ASSERT_TRUE(strEq(c.at(1, 1), "B"));
    TEST_ASSERT_TRUE(strEq(c.at(2, 1), "OUT"));
    TEST_ASSERT_TRUE(c.at(3, 1) == Packet::makeInt(3));

    h.in(f, 0, Packet::makeStr(""));
    h.in(f, 1, Packet::bang());
    TEST_ASSERT_TRUE(strEq(c.at(0, 2), ""));
    TEST_ASSERT_TRUE(strEq(c.at(1, 2), ""));
    TEST_ASSERT_TRUE(strEq(c.at(2, 2), ""));
    TEST_ASSERT_TRUE(c.at(3, 2) == Packet::makeInt(0));
}

// text/Pick: outport out(0)
void testPickSelectsByEmptiness(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId pick = h.create("text/Pick");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(pick, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(pick, 0, Packet::makeStr("OUT")); // test
    h.in(pick, 1, Packet::makeStr("OUT")); // a
    h.in(pick, 2, Packet::makeStr("IN"));  // b
    h.in(pick, 3, Packet::bang());
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "OUT"));

    h.in(pick, 0, Packet::makeStr(""));
    h.in(pick, 1, Packet::makeStr("OUT"));
    h.in(pick, 2, Packet::makeStr("IN"));
    h.in(pick, 3, Packet::bang());
    TEST_ASSERT_TRUE(strEq(c.at(0, 1), "IN"));
}

// text/Format: outports out(0), record(1), error(2)
void testFormatFillsTemplateAndRecord(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId fmt = h.create("text/Format");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(fmt, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(fmt, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(fmt, 2, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(fmt, 0, Packet::makeStr("{\"~1\": {\"component\": \"~2\"}}"));
    h.in(fmt, 1, Packet::makeStr("Read"));
    h.in(fmt, 2, Packet::makeStr("ReadFile"));
    h.in(fmt, 7, Packet::bang());
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "{\"Read\": {\"component\": \"ReadFile\"}}"));

    MsgPack::Reader r(c.at(1, 0).asBytes(), c.at(1, 0).bytesLength());
    size_t pairs = 0;
    TEST_ASSERT_TRUE(r.readMapHeader(pairs));
    TEST_ASSERT_EQUAL_INT(6, (int)pairs);
    const char *k = 0;
    size_t klen = 0;
    TEST_ASSERT_TRUE(r.readStr(k, klen));
    TEST_ASSERT_EQUAL_INT(1, (int)klen);
    TEST_ASSERT_TRUE(memcmp(k, "1", 1) == 0);
    const char *s = 0;
    size_t slen = 0;
    TEST_ASSERT_TRUE(r.readStr(s, slen));
    TEST_ASSERT_EQUAL_INT(4, (int)slen);
    TEST_ASSERT_TRUE(memcmp(s, "Read", 4) == 0);

    // Int and Bool values substitute and carry into the record
    h.in(fmt, 3, Packet::makeInt(7));
    h.in(fmt, 4, Packet::makeBool(true));
    h.in(fmt, 7, Packet::bang());
    TEST_ASSERT_TRUE(strEq(c.at(0, 1), "Read7true"));

    // Unlatched values substitute as empty
    h.in(fmt, 0, Packet::makeStr("[~4|~5]"));
    h.in(fmt, 7, Packet::bang());
    TEST_ASSERT_TRUE(strEq(c.at(0, 2), "[true|]"));
}

// text/Dequote: outports out(0), missing(1)
void testDequoteDecodesSingleQuotedLiteral(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId deq = h.create("text/Dequote");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(deq, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(deq, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(deq, 0, Packet::makeStr("'hello'"));
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "hello"));

    // \' is the only escape. Other backslashes pass through
    h.in(deq, 0, Packet::makeStr("'it\\'s'"));
    TEST_ASSERT_TRUE(strEq(c.at(0, 1), "it's"));

    h.in(deq, 0, Packet::makeStr("'a\\\\b'"));
    TEST_ASSERT_TRUE(strEq(c.at(0, 2), "a\\\\b"));

    // bin token values (the Scan wire shape) dequote the same way
    h.in(deq, 0, Packet::makeBytes((const uint8_t *)"'x'", 3));
    TEST_ASSERT_TRUE(strEq(c.at(0, 3), "x"));

    // unquoted input emits missing
    h.in(deq, 0, Packet::makeStr("hello"));
    TEST_ASSERT_EQUAL_INT(1, c.count(1));
}

// text/JsonQuote: outports out(0), error(1)
void testJsonQuoteEncodesStringLiteral(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId jq = h.create("text/JsonQuote");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(jq, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(jq, 1, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(jq, 0, Packet::makeStr("hello"));
    TEST_ASSERT_TRUE(strEq(c.at(0, 0), "\"hello\""));

    // apostrophes need no JSON escaping. Quotes and backslashes do
    h.in(jq, 0, Packet::makeStr("it's \"quoted\"\\"));
    TEST_ASSERT_TRUE(strEq(c.at(0, 1), "\"it's \\\"quoted\\\"\\\\\""));

    h.in(jq, 0, Packet::makeStr("a\nb"));
    TEST_ASSERT_TRUE(strEq(c.at(0, 2), "\"a\\nb\""));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(testLinesStreamsLinesAndDone);
    RUN_TEST(testLinesSplitsAcrossChunks);
    RUN_TEST(testLinesDropsOverlongLineWithEnvelope);
    RUN_TEST(testSplitWhitespaceModeCollapsesRuns);
    RUN_TEST(testSplitWithDelimiterDropsEmptyFields);
    RUN_TEST(testScanTokensChains);
    RUN_TEST(testScanTokensJsonLiterals);
    RUN_TEST(testScanStringEscapeAndUnterminated);
    RUN_TEST(testScanIdentClassIncludesSlashesAndDashes);
    RUN_TEST(testTrimStripsBothEnds);
    RUN_TEST(testStartsWithMatchAndRest);
    RUN_TEST(testConcatJoinsAndLimits);
    RUN_TEST(testFromIntRendersDecimal);
    RUN_TEST(testReplaceSubstitutesCharset);
    RUN_TEST(testToIntParsesSignedDecimal);
    RUN_TEST(testJoinAccumulatesAndChunks);
    RUN_TEST(testJoinStreamsWhenFull);
    RUN_TEST(testCutExtractsFieldsPositionally);
    RUN_TEST(testCutPreservesEmptyFields);
    RUN_TEST(testDequoteDecodesSingleQuotedLiteral);
    RUN_TEST(testJsonQuoteEncodesStringLiteral);
    RUN_TEST(testDispatchRoutesByPrefixTable);
    RUN_TEST(testPairEmitsPrevAndCur);
    return UNITY_END();
}
