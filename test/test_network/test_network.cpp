/*
 * Network unit tests for MicroFlo 2.0.
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 *
 * Smoke coverage of the legacy engine core: node lifecycle, connections,
 * message delivery, run-state gating, and the message queue. These are
 * written against the 0.6.x API and are the base the 2.0 engine suites
 * (doc/modernization.md M2: edge table, limits 64/128/128) build on.
 */



#include <unity.h>
#include <memory>

#include "microflo/microflo.h"
#include "microflo/component.hpp"
#include "microflo/component.hpp"
#include "microflo/io.hpp"

void setUp(void) {}
void tearDown(void) {}

namespace {

// Records every non-tick packet it receives
class CaptureSink : public Component {
public:
    CaptureSink()
        : Component(0)
        , count(0)
    {}
    virtual void process(Packet in, MicroFlo::PortId port) {
        if (in.isTick()) {
            return;
        }
        last = in;
        count++;
    }
    Packet last;
    int count;
};

// Passes data packets through unchanged
class Forward : public SingleOutputComponent {
public:
    virtual void process(Packet in, MicroFlo::PortId port) {
        if (in.isData()) {
            send(in);
        }
    }
};

struct TestHarness {
    NullIO io;
    const std::unique_ptr<FixedMessageQueue> queue{new FixedMessageQueue()};
    ComponentRegistry registry;
    Network network;

    TestHarness()
        : network(&io, queue.get(), &registry)
    {}

    CaptureSink *addSink() {
        CaptureSink *sink = new CaptureSink();
        MicroFlo::NodeId id = 0;
        const MicroFlo::Error err = network.addNode(sink, &id);
        TEST_ASSERT_EQUAL(0, err);
        return sink;
    }

    Forward *addForward() {
        Forward *fwd = new Forward();
        MicroFlo::NodeId id = 0;
        const MicroFlo::Error err = network.addNode(fwd, &id);
        TEST_ASSERT_EQUAL(0, err);
        return fwd;
    }
};

} // namespace

void testAddNodeAssignsSequentialIds(void) {
    TestHarness h;
    CaptureSink *a = h.addSink();
    CaptureSink *b = h.addSink();

    TEST_ASSERT_EQUAL(1, a->id());
    TEST_ASSERT_EQUAL(2, b->id());
}

void testConnectDeliversData(void) {
    TestHarness h;
    Forward *fwd = h.addForward();
    CaptureSink *sink = h.addSink();

    TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, sink->id(), 0));
    TEST_ASSERT_EQUAL(0, h.network.start());

    TEST_ASSERT_EQUAL(0, h.network.sendMessageFrom(fwd, 0, Packet::makeInt(42)));
    h.network.runTick();

    TEST_ASSERT_EQUAL_INT(1, sink->count);
    TEST_ASSERT_EQUAL_INT(42, sink->last.asInt());
}

void testMessageDeliveredOncePerSend(void) {
    TestHarness h;
    Forward *fwd = h.addForward();
    CaptureSink *sink = h.addSink();
    TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, sink->id(), 0));
    TEST_ASSERT_EQUAL(0, h.network.start());

    TEST_ASSERT_EQUAL(0, h.network.sendMessageFrom(fwd, 0, Packet::makeInt(1)));
    h.network.runTick();
    h.network.runTick();
    h.network.runTick();

    // Ticks must not re-deliver queued or previously delivered messages
    TEST_ASSERT_EQUAL_INT(1, sink->count);
}

void testUnconnectedOutportDropsMessage(void) {
    TestHarness h;
    Forward *fwd = h.addForward();
    CaptureSink *sink = h.addSink();
    (void)sink;
    // No connection made
    TEST_ASSERT_EQUAL(0, h.network.start());

    TEST_ASSERT_EQUAL(0, h.network.sendMessageFrom(fwd, 0, Packet::makeInt(99)));
    h.network.runTick();

    TEST_ASSERT_EQUAL_INT(0, sink->count);
}

void testSendMessageToTargetsNodeInport(void) {
    TestHarness h;
    CaptureSink *sink = h.addSink();
    TEST_ASSERT_EQUAL(0, h.network.start());

    // IIP-style: no connection, direct node+port addressing
    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(sink->id(), 0, Packet::makeBool(true)));
    h.network.runTick();

    TEST_ASSERT_EQUAL_INT(1, sink->count);
    TEST_ASSERT_TRUE(sink->last.asBool());
}

void testRunStateGatesDelivery(void) {
    TestHarness h;
    Forward *fwd = h.addForward();
    CaptureSink *sink = h.addSink();
    TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, sink->id(), 0));

    TEST_ASSERT_EQUAL(0, h.network.sendMessageFrom(fwd, 0, Packet::makeInt(5)));

    // Fresh network has not started: nothing is delivered
    TEST_ASSERT_NOT_EQUAL(Network::Running, h.network.currentState());
    h.network.runTick();
    TEST_ASSERT_EQUAL_INT(0, sink->count);

    // Starting the network releases the queued message
    TEST_ASSERT_EQUAL(0, h.network.start());
    TEST_ASSERT_EQUAL(Network::Running, h.network.currentState());
    h.network.runTick();
    TEST_ASSERT_EQUAL_INT(1, sink->count);

    // Stopping gates delivery again
    TEST_ASSERT_EQUAL(0, h.network.stop());
    TEST_ASSERT_EQUAL(0, h.network.sendMessageFrom(fwd, 0, Packet::makeInt(6)));
    h.network.runTick();
    TEST_ASSERT_EQUAL_INT(1, sink->count);
    TEST_ASSERT_EQUAL(0, h.network.start());
    h.network.runTick();
    TEST_ASSERT_EQUAL_INT(2, sink->count);
    TEST_ASSERT_EQUAL_INT(6, sink->last.asInt());
}

void testDisconnectStopsDelivery(void) {
    TestHarness h;
    Forward *fwd = h.addForward();
    CaptureSink *sink = h.addSink();
    TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, sink->id(), 0));
    TEST_ASSERT_EQUAL(0, h.network.start());

    TEST_ASSERT_EQUAL(0, h.network.sendMessageFrom(fwd, 0, Packet::makeInt(1)));
    h.network.runTick();
    TEST_ASSERT_EQUAL_INT(1, sink->count);

    TEST_ASSERT_EQUAL(0, h.network.disconnect(fwd->id(), 0, sink->id(), 0));
    TEST_ASSERT_EQUAL(0, h.network.sendMessageFrom(fwd, 0, Packet::makeInt(2)));
    h.network.runTick();
    TEST_ASSERT_EQUAL_INT(1, sink->count);
}

void testRemoveNodeSilencesTarget(void) {
    TestHarness h;
    CaptureSink *removed = h.addSink();
    CaptureSink *survivor = h.addSink();
    TEST_ASSERT_EQUAL(0, h.network.start());

    const MicroFlo::NodeId removedId = removed->id();
    TEST_ASSERT_EQUAL(0, h.network.removeNode(removedId));

    // Messages to a removed node are dropped, not crashed on
    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(removedId, 0, Packet::makeInt(1)));
    h.network.runTick();
    TEST_ASSERT_EQUAL_INT(0, survivor->count);

    // The network keeps working for the surviving nodes
    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(survivor->id(), 0, Packet::makeInt(2)));
    h.network.runTick();
    TEST_ASSERT_EQUAL_INT(1, survivor->count);
    TEST_ASSERT_EQUAL_INT(2, survivor->last.asInt());
}

void testClearNodesResetsNetwork(void) {
    TestHarness h;
    h.addSink();
    h.addSink();

    TEST_ASSERT_EQUAL(0, h.network.clearNodes());

    // After clearing, node ids start over from the first id again
    CaptureSink *fresh = h.addSink();
    TEST_ASSERT_EQUAL(Network::firstNodeId, fresh->id());
}

namespace {

class PacketSentRecorder : public NetworkNotificationHandler {
public:
    PacketSentRecorder()
        : packets(0)
        , lastPort(-1)
    {}
    virtual void packetSent(const Message &m, const Component *sender, MicroFlo::PortId senderPort) {
        packets++;
        lastSender = sender;
        lastPort = senderPort;
        lastValue = m.pkg.asInt();
    }
    virtual void emitDebug(DebugLevel level, DebugId id) {
        (void)level;
        (void)id;
    }
    int packets;
    const Component *lastSender;
    MicroFlo::PortId lastPort;
    long lastValue;
};

} // namespace

void testSubscribeToPortNotifies(void) {
    TestHarness h;
    Forward *fwd = h.addForward();
    CaptureSink *sink = h.addSink();
    TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, sink->id(), 0));

    PacketSentRecorder recorder;
    h.network.setNotificationHandler(&recorder);
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(fwd->id(), 0, true));

    TEST_ASSERT_EQUAL(0, h.network.start());
    TEST_ASSERT_EQUAL(0, h.network.sendMessageFrom(fwd, 0, Packet::makeInt(33)));
    h.network.runTick();

    TEST_ASSERT_EQUAL_INT(1, recorder.packets);
    TEST_ASSERT_EQUAL(fwd, recorder.lastSender);
    TEST_ASSERT_EQUAL_INT(0, recorder.lastPort);
    TEST_ASSERT_EQUAL_INT(33, recorder.lastValue);
    TEST_ASSERT_EQUAL_INT(1, sink->count);
}


void testFanOutDeliversToAllTargets(void) {
    TestHarness h;
    Forward *fwd = h.addForward();
    CaptureSink *a = h.addSink();
    CaptureSink *b = h.addSink();
    CaptureSink *c = h.addSink();
    TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, a->id(), 0));
    TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, b->id(), 0));
    TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, c->id(), 0));
    TEST_ASSERT_EQUAL(0, h.network.start());

    TEST_ASSERT_EQUAL(0, h.network.sendMessageFrom(fwd, 0, Packet::makeInt(7)));
    h.network.runTick();

    TEST_ASSERT_EQUAL_INT(1, a->count);
    TEST_ASSERT_EQUAL_INT(1, b->count);
    TEST_ASSERT_EQUAL_INT(1, c->count);
    TEST_ASSERT_EQUAL_INT(7, a->last.asInt());
    TEST_ASSERT_EQUAL_INT(7, c->last.asInt());
}

void testEdgeLimitEnforced(void) {
    TestHarness h;
    Forward *fwd = h.addForward();
    CaptureSink *sink = h.addSink();

    // Fill the edge table (duplicated edges are legal in the table)
    for (int i = 0; i < MICROFLO_MAX_EDGES; i++) {
        TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, sink->id(), 0));
    }
    // The table is full: the next connect must fail with the limit error
    TEST_ASSERT_EQUAL(MicroFlo::ErrorLimitExceeded,
                      h.network.connect(fwd->id(), 0, sink->id(), 0));
}

void testDisconnectRemovesOnlyMatchingEdge(void) {
    TestHarness h;
    Forward *fwd = h.addForward();
    CaptureSink *a = h.addSink();
    CaptureSink *b = h.addSink();
    TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, a->id(), 0));
    TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, b->id(), 0));
    TEST_ASSERT_EQUAL(0, h.network.start());

    // Disconnect only fwd->a. b must keep receiving
    TEST_ASSERT_EQUAL(0, h.network.disconnect(fwd->id(), 0, a->id(), 0));
    TEST_ASSERT_EQUAL(0, h.network.sendMessageFrom(fwd, 0, Packet::makeInt(3)));
    h.network.runTick();

    TEST_ASSERT_EQUAL_INT(0, a->count);
    TEST_ASSERT_EQUAL_INT(1, b->count);
}

void testRemoveNodeDropsItsEdges(void) {
    TestHarness h;
    Forward *fwd = h.addForward();
    CaptureSink *a = h.addSink();
    CaptureSink *b = h.addSink();
    TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, a->id(), 0));
    TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, b->id(), 0));
    TEST_ASSERT_EQUAL(0, h.network.start());

    // Removing fwd frees its edges: a new edge fits again
    TEST_ASSERT_EQUAL(0, h.network.removeNode(fwd->id()));
    Forward *late = h.addForward();
    TEST_ASSERT_EQUAL(0, h.network.connect(late->id(), 0, a->id(), 0));
}

void testSubscribeNotifiesOncePerSendNotPerEdge(void) {
    TestHarness h;
    Forward *fwd = h.addForward();
    CaptureSink *a = h.addSink();
    CaptureSink *b = h.addSink();
    TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, a->id(), 0));
    TEST_ASSERT_EQUAL(0, h.network.connect(fwd->id(), 0, b->id(), 0));

    PacketSentRecorder recorder;
    h.network.setNotificationHandler(&recorder);
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(fwd->id(), 0, true));

    TEST_ASSERT_EQUAL(0, h.network.start());
    TEST_ASSERT_EQUAL(0, h.network.sendMessageFrom(fwd, 0, Packet::makeInt(9)));
    h.network.runTick();

    TEST_ASSERT_EQUAL_INT(1, recorder.packets);
    TEST_ASSERT_EQUAL_INT(2, a->count + b->count);
}

void testFixedMessageQueueFifoPerTick(void) {
    NullIO io;
    const std::unique_ptr<FixedMessageQueue> queue{new FixedMessageQueue()};

    Message a, b;
    a.pkg = Packet::makeInt(1);
    a.node = 1;
    a.port = 0;
    a.targetReferred = true;
    b.pkg = Packet::makeInt(2);
    b.node = 2;
    b.port = 1;
    b.targetReferred = false;

    TEST_ASSERT_TRUE(queue->push(a));
    TEST_ASSERT_TRUE(queue->push(b));

    queue->newTick();
    Message out;
    TEST_ASSERT_TRUE(queue->pop(out));
    TEST_ASSERT_EQUAL_INT(1, out.pkg.asInt());
    TEST_ASSERT_EQUAL(1, out.node);
    TEST_ASSERT_TRUE(queue->pop(out));
    TEST_ASSERT_EQUAL_INT(2, out.pkg.asInt());
    TEST_ASSERT_EQUAL(2, out.node);
    TEST_ASSERT_FALSE(queue->pop(out));

    // Messages pushed after the tick started are not delivered this tick
    TEST_ASSERT_TRUE(queue->push(a));
    TEST_ASSERT_FALSE(queue->pop(out));
    queue->newTick();
    TEST_ASSERT_TRUE(queue->pop(out));
    TEST_ASSERT_EQUAL_INT(1, out.pkg.asInt());

    queue->clear();
    queue->newTick();
    TEST_ASSERT_FALSE(queue->pop(out));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(testAddNodeAssignsSequentialIds);
    RUN_TEST(testConnectDeliversData);
    RUN_TEST(testMessageDeliveredOncePerSend);
    RUN_TEST(testUnconnectedOutportDropsMessage);
    RUN_TEST(testSendMessageToTargetsNodeInport);
    RUN_TEST(testRunStateGatesDelivery);
    RUN_TEST(testDisconnectStopsDelivery);
    RUN_TEST(testRemoveNodeSilencesTarget);
    RUN_TEST(testClearNodesResetsNetwork);
    RUN_TEST(testSubscribeToPortNotifies);
    RUN_TEST(testFanOutDeliversToAllTargets);
    RUN_TEST(testEdgeLimitEnforced);
    RUN_TEST(testDisconnectRemovesOnlyMatchingEdge);
    RUN_TEST(testRemoveNodeDropsItsEdges);
    RUN_TEST(testSubscribeNotifiesOncePerSendNotPerEdge);
    RUN_TEST(testFixedMessageQueueFifoPerTick);
    return UNITY_END();
}
