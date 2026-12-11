/*
 * MicroFlo 2.0 — pure component tests (flow/*, logic/*, math/*).
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 *
 * Core-semantics coverage per volvelle components.md §2; full conformance
 * runs through the shared fbp-spec suites (the in-process runner).
 */



#include <unity.h>

#include "components/components.hpp"
#include "microflo/io.hpp"
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

namespace {

// Captures packets sent by the component under test, per outport.
// Subscription notifications fire at send time, so no extra ticks are
// needed and arrival order is exact.
struct Capture : public NetworkNotificationHandler {
    // per outport: up to 16 packets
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
        network.runTick(); // flush sends from this activation to the sink
    }
};

} // namespace

void testGateForwardsOnlyWhenOpen(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId gate = h.create("flow/Gate");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(gate, 0, true)); // out
    TEST_ASSERT_EQUAL(0, h.network.start());

    // Closed (default): dropped
    h.in(gate, 1, Packet::makeStr("x"));
    TEST_ASSERT_EQUAL_INT(0, c.count(0));

    // Open: forwarded
    h.in(gate, 0, Packet::makeBool(true));
    h.in(gate, 1, Packet::makeStr("x"));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeStr("x"));

    // Closed again: dropped
    h.in(gate, 0, Packet::makeBool(false));
    h.in(gate, 1, Packet::makeStr("y"));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
}

void testSwitchRoutesBySelect(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId sw = h.create("flow/Switch");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(sw, 0, true)); // trueOut
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(sw, 1, true)); // falseOut
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(sw, 1, Packet::makeInt(1));   // select default false -> falseOut
    TEST_ASSERT_EQUAL_INT(0, c.count(0));
    TEST_ASSERT_EQUAL_INT(1, c.count(1));
    TEST_ASSERT_TRUE(c.at(1, 0) == Packet::makeInt(1));

    h.in(sw, 0, Packet::makeBool(true));
    h.in(sw, 1, Packet::makeInt(2));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeInt(2));
    TEST_ASSERT_EQUAL_INT(1, c.count(1)); // no new falseOut packet
}

void testDemuxRoutesByIndexAndDrops(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId demux = h.create("flow/Demux");
    for (MicroFlo::PortId p = 0; p < 4; p++) {
        TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(demux, p, true));
    }
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(demux, 1, Packet::makeStr("a")); // index 0 -> out0
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_EQUAL_INT(0, c.count(1));

    h.in(demux, 0, Packet::makeInt(2));
    h.in(demux, 1, Packet::makeStr("b")); // -> out2
    TEST_ASSERT_EQUAL_INT(1, c.count(2));

    h.in(demux, 0, Packet::makeInt(5));   // out of range: dropped
    h.in(demux, 1, Packet::makeStr("c"));
    TEST_ASSERT_EQUAL_INT(0, c.count(3));
    TEST_ASSERT_EQUAL_INT(1, c.count(2)); // unchanged
}

void testSplitClonesToAllLegs(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId split = h.create("flow/Split");
    for (MicroFlo::PortId p = 0; p < 4; p++) {
        TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(split, p, true));
    }
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(split, 0, Packet::makeInt(9));
    for (MicroFlo::PortId p = 0; p < 4; p++) {
        TEST_ASSERT_EQUAL_INT(1, c.count(p));
        TEST_ASSERT_TRUE(c.at(p, 0) == Packet::makeInt(9));
    }
}

void testMergeFanInInArrivalOrder(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId merge = h.create("flow/Merge");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(merge, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(merge, 0, Packet::makeStr("a"));
    h.in(merge, 1, Packet::makeStr("b"));
    h.in(merge, 0, Packet::makeStr("c"));
    TEST_ASSERT_EQUAL_INT(3, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeStr("a"));
    TEST_ASSERT_TRUE(c.at(0, 1) == Packet::makeStr("b"));
    TEST_ASSERT_TRUE(c.at(0, 2) == Packet::makeStr("c"));
}

void testLatchHoldsAndReleases(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId latch = h.create("flow/Latch");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(latch, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    // Release before any value: silent
    h.in(latch, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(0, c.count(0));

    h.in(latch, 0, Packet::makeStr("v"));
    h.in(latch, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeStr("v"));

    // Latest value wins
    h.in(latch, 0, Packet::makeStr("2"));
    h.in(latch, 1, Packet::bang());
    TEST_ASSERT_TRUE(c.at(0, 1) == Packet::makeStr("2"));
}

void testOncePassesFirstThenBlocksAndRearms(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId once = h.create("flow/Once");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(once, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(once, 1, Packet::makeStr("a"));
    h.in(once, 1, Packet::makeStr("b"));
    h.in(once, 1, Packet::makeStr("c"));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeStr("a"));

    // reset re-arms
    h.in(once, 0, Packet::bang());
    h.in(once, 1, Packet::makeStr("b"));
    TEST_ASSERT_EQUAL_INT(2, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 1) == Packet::makeStr("b"));
}

void testDropRepeatDropsRepeatsAndRespectsReset(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId dr = h.create("flow/DropRepeat");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(dr, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    const char *seq[] = { "a", "a", "b", "a", "b", "b" };
    for (size_t i = 0; i < 6; i++) {
        h.in(dr, 1, Packet::makeStr(seq[i]));
    }
    TEST_ASSERT_EQUAL_INT(4, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeStr("a"));
    TEST_ASSERT_TRUE(c.at(0, 1) == Packet::makeStr("b"));
    TEST_ASSERT_TRUE(c.at(0, 2) == Packet::makeStr("a"));
    TEST_ASSERT_TRUE(c.at(0, 3) == Packet::makeStr("b"));

    // reset lets the same value through again
    h.in(dr, 0, Packet::bang());
    h.in(dr, 1, Packet::makeStr("b"));
    TEST_ASSERT_EQUAL_INT(5, c.count(0));

    // numbers and strings are distinct
    h.in(dr, 1, Packet::makeInt(1));
    h.in(dr, 1, Packet::makeStr("1"));
    TEST_ASSERT_EQUAL_INT(7, c.count(0));
}

void testTriggerEatsAnyPayload(void) {
    // A Bang (trigger) inport reacts to the arrival of an IP regardless of
    // its payload: an Str packet on flow/Const's trigger fires the action.
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId konst = h.create("flow/Const");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(konst, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());
    h.in(konst, 0, Packet::makeInt(7)); // latch a value

    h.in(konst, 1, Packet::makeStr("anything"));
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeInt(7));
}

void testPipeForwardsPacketUnchanged(void) {
    // flow/Pipe is a pure pass-through relay: whatever arrives is forwarded,
    // payload and all (its outport declares Any, never Bang).
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId pipe = h.create("flow/Pipe");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(pipe, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(pipe, 0, Packet::makeInt(42));
    h.in(pipe, 0, Packet::makeStr("hi"));
    h.in(pipe, 0, Packet::makeBool(true));
    h.in(pipe, 0, Packet::bang());
    TEST_ASSERT_EQUAL_INT(4, c.count(0));
    const Packet want = Packet::makeStr("hi");
    const Packet got = c.at(1, 0);
    for (int i = 0; i < 4; i++) {
        fprintf(stderr, "dbg: seen[%d].type=%d len=%u\n", i,
                (int)c.at(0, i).type(), (unsigned)c.at(0, i).strLength());
    }
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeInt(42));
    TEST_ASSERT_TRUE(c.at(0, 1) == Packet::makeStr("hi"));
    TEST_ASSERT_TRUE(c.at(0, 2) == Packet::makeBool(true));
    TEST_ASSERT_TRUE(c.at(0, 3) == Packet::bang());
}

void testConstEmitsOnEveryTrigger(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId konst = h.create("flow/Const");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(konst, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(konst, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(0, c.count(0)); // no value latched yet

    h.in(konst, 0, Packet::makeInt(7));
    h.in(konst, 1, Packet::bang());
    h.in(konst, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(2, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 1) == Packet::makeInt(7));
}

void testLogicToggleFlipsState(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId toggle = h.create("logic/Toggle");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(toggle, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    // Defaults: starts false, first trigger flips to true
    h.in(toggle, 1, Packet::bang());
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeBool(true));
    h.in(toggle, 1, Packet::makeInt(7)); // any packet toggles
    TEST_ASSERT_TRUE(c.at(0, 1) == Packet::makeBool(false));
    h.in(toggle, 1, Packet::bang());
    TEST_ASSERT_TRUE(c.at(0, 2) == Packet::makeBool(true));

    // start latch sets the current state; next trigger emits the flip
    h.in(toggle, 0, Packet::makeBool(true));
    h.in(toggle, 1, Packet::bang());
    TEST_ASSERT_TRUE(c.at(0, 3) == Packet::makeBool(false));
    // re-latching start re-arms from that value
    h.in(toggle, 0, Packet::makeBool(false));
    h.in(toggle, 1, Packet::bang());
    TEST_ASSERT_TRUE(c.at(0, 4) == Packet::makeBool(true));
}

void testLogicGates(void) {
    TestHarness h;
    Capture cNot, cAnd, cOr, cXor;
    h.network.setNotificationHandler(&cNot); // one handler at a time per phase

    const MicroFlo::NodeId not1 = h.create("logic/Not");
    const MicroFlo::NodeId and1 = h.create("logic/And");
    const MicroFlo::NodeId or1 = h.create("logic/Or");
    const MicroFlo::NodeId xor1 = h.create("logic/Xor");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(not1, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(and1, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(or1, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(xor1, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.network.setNotificationHandler(&cNot);
    h.in(not1, 0, Packet::makeBool(true));
    TEST_ASSERT_TRUE(cNot.at(0, 0) == Packet::makeBool(false));

    // And: b defaults false
    h.network.setNotificationHandler(&cAnd);
    // a fires with b at its default: emits false
    h.in(and1, 1, Packet::makeBool(true));
    TEST_ASSERT_TRUE(cAnd.at(0, 0) == Packet::makeBool(false));
    // b latches true after a fired once: re-evaluates to true
    h.in(and1, 0, Packet::makeBool(true));
    TEST_ASSERT_TRUE(cAnd.at(0, 1) == Packet::makeBool(true));
    // b changes to false: re-evaluates to false
    h.in(and1, 0, Packet::makeBool(false));
    TEST_ASSERT_TRUE(cAnd.at(0, 2) == Packet::makeBool(false));

    // Or: b defaults false
    h.network.setNotificationHandler(&cOr);
    h.in(or1, 1, Packet::makeBool(true));
    TEST_ASSERT_TRUE(cOr.at(0, 0) == Packet::makeBool(true));

    // Xor: b=false, a=true -> true; b=true latch then a=true -> false
    h.network.setNotificationHandler(&cXor);
    h.in(xor1, 1, Packet::makeBool(true));
    TEST_ASSERT_TRUE(cXor.at(0, 0) == Packet::makeBool(true));
    h.in(xor1, 0, Packet::makeBool(true)); // b latch: Xor has no re-evaluation
    h.in(xor1, 1, Packet::makeBool(true));
    TEST_ASSERT_TRUE(cXor.at(0, 1) == Packet::makeBool(false));
}

void testMathCompareInRangeStrEqual(void) {
    TestHarness h;
    Capture cCmp, cRange, cSeq;

    const MicroFlo::NodeId cmp = h.create("math/Compare");
    const MicroFlo::NodeId range = h.create("math/InRange");
    const MicroFlo::NodeId seq = h.create("math/StrEqual");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(cmp, 0, true)); // below
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(cmp, 1, true)); // equal
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(cmp, 2, true)); // above
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(range, 0, true)); // inside
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(range, 1, true)); // outside
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(seq, 0, true)); // match
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(seq, 1, true)); // yes
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(seq, 2, true)); // no
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.network.setNotificationHandler(&cCmp);

    h.in(cmp, 0, Packet::makeInt(10));
    h.in(cmp, 1, Packet::makeInt(5));
    TEST_ASSERT_TRUE(cCmp.at(0, 0) == Packet::makeBool(true));  // below
    TEST_ASSERT_TRUE(cCmp.at(1, 0) == Packet::makeBool(false)); // equal
    TEST_ASSERT_TRUE(cCmp.at(2, 0) == Packet::makeBool(false)); // above
    h.in(cmp, 1, Packet::makeInt(10));
    TEST_ASSERT_TRUE(cCmp.at(0, 1) == Packet::makeBool(false));
    TEST_ASSERT_TRUE(cCmp.at(1, 1) == Packet::makeBool(true));
    TEST_ASSERT_TRUE(cCmp.at(2, 1) == Packet::makeBool(false));
    h.in(cmp, 1, Packet::makeInt(11));
    TEST_ASSERT_TRUE(cCmp.at(0, 2) == Packet::makeBool(false));
    TEST_ASSERT_TRUE(cCmp.at(1, 2) == Packet::makeBool(false));
    TEST_ASSERT_TRUE(cCmp.at(2, 2) == Packet::makeBool(true));

    h.network.setNotificationHandler(&cRange);
    h.in(range, 0, Packet::makeInt(0));
    h.in(range, 1, Packet::makeInt(3));
    h.in(range, 2, Packet::makeInt(3)); // inclusive
    TEST_ASSERT_TRUE(cRange.at(0, 0) == Packet::makeBool(true));
    TEST_ASSERT_TRUE(cRange.at(1, 0) == Packet::makeBool(false));

    h.network.setNotificationHandler(&cSeq);
    h.in(seq, 0, Packet::makeStr("go"));
    h.in(seq, 1, Packet::makeStr("go"));
    TEST_ASSERT_TRUE(cSeq.at(0, 0) == Packet::makeBool(true));
    TEST_ASSERT_EQUAL_INT(1, cSeq.count(1)); // yes fired
    TEST_ASSERT_EQUAL_INT(0, cSeq.count(2));
    h.in(seq, 1, Packet::makeStr("stop"));
    TEST_ASSERT_EQUAL_INT(1, cSeq.count(1));
    TEST_ASSERT_EQUAL_INT(1, cSeq.count(2)); // no fired
}

void testMathArithmeticSaturates(void) {
    TestHarness h;
    Capture cAdd, cSub, cClamp, cCount;

    const MicroFlo::NodeId add = h.create("math/Add");
    const MicroFlo::NodeId sub = h.create("math/Sub");
    const MicroFlo::NodeId clamp = h.create("math/Clamp");
    const MicroFlo::NodeId count = h.create("math/Count");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(add, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(sub, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(clamp, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(count, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    // Add: b latch first, then trigger a; saturates at INT32_MAX
    h.network.setNotificationHandler(&cAdd);
    h.in(add, 0, Packet::makeInt(1));
    h.in(add, 1, Packet::makeInt(2147483647));
    TEST_ASSERT_TRUE(cAdd.at(0, 0) == Packet::makeInt(2147483647));

    // Sub: a = INT32_MIN - b saturates at INT32_MIN
    h.network.setNotificationHandler(&cSub);
    h.in(sub, 0, Packet::makeInt(5));
    h.in(sub, 1, Packet::makeInt(-2147483647 - 1));
    TEST_ASSERT_TRUE(cSub.at(0, 0) == Packet::makeInt(-2147483647 - 1));

    // Clamp
    h.network.setNotificationHandler(&cClamp);
    h.in(clamp, 0, Packet::makeInt(0));
    h.in(clamp, 1, Packet::makeInt(10));
    h.in(clamp, 2, Packet::makeInt(99));
    TEST_ASSERT_TRUE(cClamp.at(0, 0) == Packet::makeInt(10));

    // Count
    h.network.setNotificationHandler(&cCount);
    h.in(count, 2, Packet::bang());
    h.in(count, 2, Packet::bang());
    TEST_ASSERT_TRUE(cCount.at(0, 0) == Packet::makeInt(1));
    TEST_ASSERT_TRUE(cCount.at(0, 1) == Packet::makeInt(2));
    h.in(count, 0, Packet::bang()); // reset
    TEST_ASSERT_TRUE(cCount.at(0, 2) == Packet::makeInt(0));
    h.in(count, 1, Packet::makeInt(5));
    h.in(count, 2, Packet::bang());
    TEST_ASSERT_TRUE(cCount.at(0, 3) == Packet::makeInt(5));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(testGateForwardsOnlyWhenOpen);
    RUN_TEST(testSwitchRoutesBySelect);
    RUN_TEST(testDemuxRoutesByIndexAndDrops);
    RUN_TEST(testSplitClonesToAllLegs);
    RUN_TEST(testMergeFanInInArrivalOrder);
    RUN_TEST(testLatchHoldsAndReleases);
    RUN_TEST(testOncePassesFirstThenBlocksAndRearms);
    RUN_TEST(testDropRepeatDropsRepeatsAndRespectsReset);
    RUN_TEST(testTriggerEatsAnyPayload);
    RUN_TEST(testPipeForwardsPacketUnchanged);
    RUN_TEST(testConstEmitsOnEveryTrigger);
    RUN_TEST(testLogicGates);
    RUN_TEST(testLogicToggleFlipsState);
    RUN_TEST(testMathCompareInRangeStrEqual);
    RUN_TEST(testMathArithmeticSaturates);
    return UNITY_END();
}
