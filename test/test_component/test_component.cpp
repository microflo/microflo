/*
 * Component registry tests for MicroFlo 2.0.
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 *
 * Covers the string-id component model (doc/modernization.md §6.3):
 * case-sensitive "group/Name" ids, metadata tables as the single source
 * of truth, bounded registration, and node creation through the registry.
 */



#include <unity.h>
#include <stdio.h>
#include <memory>

#include "microflo/microflo.h"
#include "microflo/component.hpp"
#include "microflo/io.hpp"

void setUp(void) {}
void tearDown(void) {}

namespace {

// A minimal trigger passthrough used as registry test fodder
const MicroFlo::PortMeta TestPassPorts[] = {
    { "in",  MicroFlo::WireType::Any, MicroFlo::PortDisposition::Trigger },
    { "out", MicroFlo::WireType::Any, MicroFlo::PortDisposition::Trigger },
};

const MicroFlo::ComponentMeta TestPassMeta = {
    "test/Pass",
    "Forwards trigger inport packets to out",
    1, 1,
    TestPassPorts
};

class TestPass : public TriggeredComponent<1> {
public:
    TestPass() : TriggeredComponent<1>(TestPassMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        send(in, outPorts() - 1);
    }
};

const MicroFlo::PortMeta TestLatchPorts[] = {
    { "value",  MicroFlo::WireType::Int,    MicroFlo::PortDisposition::Latch },
    { "factor", MicroFlo::WireType::Int,    MicroFlo::PortDisposition::Latch },
    { "trigger",MicroFlo::WireType::Bang,   MicroFlo::PortDisposition::Trigger },
    { "out",    MicroFlo::WireType::Int,    MicroFlo::PortDisposition::Trigger },
};

const MicroFlo::ComponentMeta TestLatchMeta = {
    "test/LatchMath",
    "Multiplies latched value by latched factor on trigger",
    3, 1,
    TestLatchPorts
};

class TestLatchMath : public TriggeredComponent<3> {
public:
    TestLatchMath() : TriggeredComponent<3>(TestLatchMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const Packet value = latched(0, Packet::makeInt(0));
        const Packet factor = latched(1, Packet::makeInt(1));
        send(Packet::makeInt(value.asInt() * factor.asInt()), outPortIndex("out"));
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
};

} // namespace

namespace {
Component *nullFactory() { return 0; }
}

void testRegistryAddAndFind(void) {
    ComponentRegistry r;
    TEST_ASSERT_TRUE(r.add(&TestPassMeta, nullFactory));
    TEST_ASSERT_EQUAL_INT(1, r.count());
    TEST_ASSERT_TRUE(r.find("test/Pass") == &TestPassMeta);
    TEST_ASSERT_NULL(r.find("test/pass"));     // case-sensitive
    TEST_ASSERT_NULL(r.find("test/Other"));
    TEST_ASSERT_NULL(r.find("Pass"));
}

void testRegistryRejectsDuplicates(void) {
    ComponentRegistry r;
    TEST_ASSERT_TRUE(r.add(&TestPassMeta, nullFactory));
    TEST_ASSERT_FALSE(r.add(&TestPassMeta, nullFactory));
    TEST_ASSERT_EQUAL_INT(1, r.count());
}

void testRegistryRejectsInvalid(void) {
    ComponentRegistry r;
    TEST_ASSERT_FALSE(r.add(0, nullFactory));
    TEST_ASSERT_FALSE(r.add(&TestPassMeta, 0));
    TEST_ASSERT_EQUAL_INT(0, r.count());
}

void testRegistryBounded(void) {
    ComponentRegistry r;
    MicroFlo::ComponentMeta metas[MICROFLO_MAX_COMPONENTS + 1];
    static char names[MICROFLO_MAX_COMPONENTS + 1][MICROFLO_MAX_COMPONENT_NAME];
    for (int i = 0; i <= MICROFLO_MAX_COMPONENTS; i++) {
        snprintf(names[i], sizeof(names[i]), "test/C%d", i);
        metas[i] = TestPassMeta;
        metas[i].name = names[i];
        const bool ok = r.add(&metas[i], nullFactory);
        TEST_ASSERT_TRUE_MESSAGE(ok == (i < MICROFLO_MAX_COMPONENTS), "bound at MAX_COMPONENTS");
    }
    TEST_ASSERT_EQUAL_INT(MICROFLO_MAX_COMPONENTS, r.count());
}

void testNetworkCreatesNodesByComponentId(void) {
    TestHarness h;
    TEST_ASSERT_TRUE(h.registry.add(&TestPassMeta, []() { return (Component *)new TestPass(); }));

    MicroFlo::NodeId id = 0;
    TEST_ASSERT_EQUAL(0, h.network.addNode("test/Pass", &id));
    TEST_ASSERT_EQUAL(Network::firstNodeId, id);
    TEST_ASSERT_EQUAL(0, h.network.addNode("test/Pass", &id));
    TEST_ASSERT_EQUAL(Network::firstNodeId + 1, id);

    // Unknown component ids are rejected, not crashed on
    TEST_ASSERT_EQUAL(MicroFlo::ErrorUnknownComponent, h.network.addNode("test/Nope", &id));
    TEST_ASSERT_EQUAL(MicroFlo::ErrorUnknownComponent, h.network.addNode("test/pass", &id));
}

void testLatchTriggerSemantics(void) {
    TestHarness h;
    TEST_ASSERT_TRUE(h.registry.add(&TestLatchMeta, []() { return (Component *)new TestLatchMath(); }));

    MicroFlo::NodeId mathId = 0;
    TEST_ASSERT_EQUAL(0, h.network.addNode("test/LatchMath", &mathId));

    // Latch ports store without producing output
    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(mathId, 0, Packet::makeInt(21)));
    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(mathId, 1, Packet::makeInt(2)));
    TEST_ASSERT_EQUAL(0, h.network.start());
    h.network.runTick();

    // Trigger fires the action using the latched inputs
    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(mathId, 2, Packet::bang()));
    h.network.runTick();

    // Re-latch then re-trigger: latches updated mid-run
    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(mathId, 1, Packet::makeInt(3)));
    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(mathId, 2, Packet::bang()));
    h.network.runTick();
}

void testMetaPortLookup(void) {
    TestPass pass;
    TEST_ASSERT_EQUAL(0, pass.portIndex("in"));
    TEST_ASSERT_EQUAL(1, pass.portIndex("out"));
    TEST_ASSERT_EQUAL(-1, pass.portIndex("nope"));
    TEST_ASSERT_FALSE(pass.isLatchPort(0));

    TestLatchMath math;
    TEST_ASSERT_TRUE(math.isLatchPort(0));
    TEST_ASSERT_TRUE(math.isLatchPort(1));
    TEST_ASSERT_FALSE(math.isLatchPort(2));
}

void testComponentIdHelpers(void) {
    TEST_ASSERT_TRUE(MicroFlo::componentIdEquals("flow/Gate", "flow/Gate"));
    TEST_ASSERT_FALSE(MicroFlo::componentIdEquals("flow/Gate", "flow/gate"));
    TEST_ASSERT_FALSE(MicroFlo::componentIdEquals("flow/Gate", 0));
    TEST_ASSERT_EQUAL_INT(9, MicroFlo::componentIdLength("flow/Gate"));
}

void testRegistrySubgraphSlots(void) {
    ComponentRegistry registry;

    MicroFlo::SubgraphDef *def = registry.addSubgraph("subgraph/Math");
    TEST_ASSERT_TRUE(def != 0);
    TEST_ASSERT_EQUAL_STRING("subgraph/Math", def->name);
    TEST_ASSERT_TRUE(registry.findSubgraph("subgraph/Math") == def);
    TEST_ASSERT_TRUE(registry.findSubgraph("subgraph/math") == 0); // case-sensitive
    TEST_ASSERT_TRUE(registry.findSubgraph("test/Pass") == 0);
    // Findable through the component id surface immediately (ports filled
    // later by the loader)
    TEST_ASSERT_TRUE(registry.find("subgraph/Math") != 0);
    TEST_ASSERT_EQUAL(0, registry.find("subgraph/Math")->inPortCount);

    // Duplicate ids rejected across both kinds
    TEST_ASSERT_TRUE(registry.addSubgraph("subgraph/Math") == 0);
    TEST_ASSERT_TRUE(registry.add(&TestPassMeta, []() { return (Component *)new TestPass(); }));
    TEST_ASSERT_TRUE(registry.add(&TestPassMeta, []() { return (Component *)new TestPass(); }) == false);
    TEST_ASSERT_TRUE(registry.addSubgraph("test/Pass") == 0); // component id taken
    TEST_ASSERT_TRUE(registry.addSubgraph("subgraph/Math") == 0); // subgraph id taken
    TEST_ASSERT_EQUAL(1, registry.subgraphCount());
    TEST_ASSERT_TRUE(registry.subgraphAt(0) != 0);
    TEST_ASSERT_TRUE(registry.subgraphAt(1) == 0);

    // Component/subgraph id namespaces do not overlap
    registry.reset();
    TEST_ASSERT_TRUE(registry.add(&TestPassMeta, []() { return (Component *)new TestPass(); }));
    TEST_ASSERT_TRUE(registry.addSubgraph("test/Pass") == 0);
    TEST_ASSERT_EQUAL(0, registry.subgraphCount());

    // Invalid names rejected
    TEST_ASSERT_TRUE(registry.addSubgraph("") == 0);
    TEST_ASSERT_TRUE(registry.addSubgraph(0) == 0);
}

// CaptureSink lives in test_network.cpp. A local copy for the registry tests
namespace {
class RecordingSink : public Component {
public:
    RecordingSink() : Component(0), count(0) {}
    virtual void process(Packet in, MicroFlo::PortId port) {
        (void)port;
        if (in.isTick()) return;
        last = in;
        count++;
    }
    Packet last;
    int count;
};
}

void testLatchMathEndToEnd(void) {
    TestHarness h;
    TEST_ASSERT_TRUE(h.registry.add(&TestLatchMeta, []() { return (Component *)new TestLatchMath(); }));

    RecordingSink *sink = new RecordingSink();
    MicroFlo::NodeId sinkId = 0;
    TEST_ASSERT_EQUAL(0, h.network.addNode(sink, &sinkId));

    MicroFlo::NodeId mathId = 0;
    TEST_ASSERT_EQUAL(0, h.network.addNode("test/LatchMath", &mathId));

    TEST_ASSERT_EQUAL(0, h.network.connect(mathId, 0, sinkId, 0)); // outport "out"
    TEST_ASSERT_EQUAL(0, h.network.start());

    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(mathId, 0, Packet::makeInt(21)));
    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(mathId, 1, Packet::makeInt(2)));
    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(mathId, 2, Packet::bang()));
    h.network.runTick();  // trigger fires, send queued
    h.network.runTick();  // queued send delivered
    TEST_ASSERT_EQUAL_INT(1, sink->count);
    TEST_ASSERT_EQUAL_INT(42, sink->last.asInt());

    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(mathId, 1, Packet::makeInt(3)));
    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(mathId, 2, Packet::bang()));
    h.network.runTick();
    h.network.runTick();
    TEST_ASSERT_EQUAL_INT(2, sink->count);
    TEST_ASSERT_EQUAL_INT(63, sink->last.asInt());
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(testRegistryAddAndFind);
    RUN_TEST(testRegistryRejectsDuplicates);
    RUN_TEST(testRegistryRejectsInvalid);
    RUN_TEST(testRegistryBounded);
    RUN_TEST(testNetworkCreatesNodesByComponentId);
    RUN_TEST(testLatchTriggerSemantics);
    RUN_TEST(testMetaPortLookup);
    RUN_TEST(testComponentIdHelpers);
    RUN_TEST(testRegistrySubgraphSlots);
    RUN_TEST(testLatchMathEndToEnd);
    return UNITY_END();
}
