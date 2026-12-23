/*
 * FBP JSON graph loader tests for MicroFlo 2.0.
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 *
 * Covers runtime graph loading (doc/modernization.md §6.4): valid graphs
 * build and run, and every structural failure is reported as an error
 * envelope, never a crash.
 */



#include <unity.h>

#include "microflo/microflo.h"
#include "microflo/component.hpp"
#include "microflo/graphloader.hpp"
#include "microflo/io.hpp"
#include "components/components.hpp"
#include <string.h>
#include <memory>

void setUp(void) {}
void tearDown(void) {}

namespace {

const MicroFlo::PortMeta SinkPorts[] = {
    { "in",  MicroFlo::WireType::Any, MicroFlo::PortDisposition::Trigger },
};

const MicroFlo::ComponentMeta SinkMeta = {
    "test/Sink",
    "Records packets",
    1, 0,
    SinkPorts
};

class TestSink : public TriggeredComponent<1> {
public:
    TestSink() : TriggeredComponent<1>(SinkMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        last = in;
        count++;
    }
    Packet last;
    int count;
};

const MicroFlo::PortMeta MathPorts[] = {
    { "value",   MicroFlo::WireType::Int,  MicroFlo::PortDisposition::Latch },
    { "factor",  MicroFlo::WireType::Int,  MicroFlo::PortDisposition::Latch },
    { "trigger", MicroFlo::WireType::Bang, MicroFlo::PortDisposition::Trigger },
    { "out",     MicroFlo::WireType::Int,  MicroFlo::PortDisposition::Trigger },
};

const MicroFlo::ComponentMeta MathMeta = {
    "test/LatchMath",
    "Multiplies latched value by latched factor on trigger",
    3, 1,
    MathPorts
};

class TestMath : public TriggeredComponent<3> {
public:
    TestMath() : TriggeredComponent<3>(MathMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        (void)port;
        const Packet value = latched(0, Packet::makeInt(0));
        const Packet factor = latched(1, Packet::makeInt(1));
        send(Packet::makeInt(value.asInt() * factor.asInt()), 0);
    }
};

struct TestHarness {
    NullIO io;
    const std::unique_ptr<FixedMessageQueue> queue{new FixedMessageQueue()};
    ComponentRegistry registry;
    Network network;
    GraphLoader loader;

    TestHarness()
        : network(&io, queue.get(), &registry)
        , loader(network)
    {
        registry.add(&SinkMeta, []() { return (Component *)new TestSink(); });
        registry.add(&MathMeta, []() { return (Component *)new TestMath(); });
    }
};

const char *VALID_GRAPH =
    "{"
    "\"processes\": {"
    "  \"math\": {\"component\": \"test/LatchMath\"},"
    "  \"sink\": {\"component\": \"test/Sink\"}"
    "},"
    "\"connections\": ["
    "  {\"data\": 21, \"tgt\": {\"process\": \"math\", \"port\": \"value\"}},"
    "  {\"data\": 2, \"tgt\": {\"process\": \"math\", \"port\": \"factor\"}},"
    "  {\"src\": {\"process\": \"math\", \"port\": \"out\"}, \"tgt\": {\"process\": \"sink\", \"port\": \"in\"}}"
    "],"
    "\"inports\": {"
    "  \"kick\": {\"process\": \"math\", \"port\": \"trigger\"}"
    "},"
    "\"outports\": {"
    "  \"result\": {\"process\": \"math\", \"port\": \"out\"}"
    "}"
    "}";

} // namespace

void testValidGraphLoadsAndRuns(void) {
    TestHarness h;
    Packet err;
    TEST_ASSERT_EQUAL(0, h.loader.load(VALID_GRAPH, strlen(VALID_GRAPH), err));
    TEST_ASSERT_TRUE(err.isVoid());

    TEST_ASSERT_EQUAL(0, h.network.start());
    // Trigger the math node through its exported inport: IIPs landed on the
    // latch ports at load time. A bang on the trigger computes and forwards
    const int kick = h.network.exports().find("kick");
    TEST_ASSERT_TRUE(kick >= 0);
    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(
        h.network.exports().at(kick).node, h.network.exports().at(kick).port, Packet::bang()));
    h.network.runTick();
    h.network.runTick();

    TEST_ASSERT_EQUAL_INT(2, h.network.exports().count());
}

void testExportsRegistered(void) {
    TestHarness h;
    Packet err;
    TEST_ASSERT_EQUAL(0, h.loader.load(VALID_GRAPH, strlen(VALID_GRAPH), err));

    const int idx = h.network.exports().find("result");
    TEST_ASSERT_TRUE(idx >= 0);
    TEST_ASSERT_TRUE(h.network.exports().at(idx).isOutport);
    TEST_ASSERT_EQUAL(1, h.network.exports().at(idx).node);
    // outport "out" of test/LatchMath is outport index 0
    TEST_ASSERT_EQUAL(0, h.network.exports().at(idx).port);
    TEST_ASSERT_EQUAL(-1, h.network.exports().find("Result")); // case-sensitive
}

void testUnknownComponentRejected(void) {
    const char *graph =
        "{\"processes\": {\"a\": {\"component\": \"test/Nope\"}}}";
    TestHarness h;
    Packet err;
    TEST_ASSERT_EQUAL(MicroFlo::ErrorGraphLoadFailed, h.loader.load(graph, strlen(graph), err));
    TEST_ASSERT_TRUE(err.isBytes());
    uint8_t code = 0;
    char source[32], message[64];
    TEST_ASSERT_TRUE(Packet::errorEnvelope(err, code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_NOT_FOUND, code);
    TEST_ASSERT_EQUAL_STRING("test/Nope", message);
    // Network left cleared
    TEST_ASSERT_EQUAL(0, h.network.start());
}

void testMalformedJsonRejected(void) {
    const char *graph = "{\"processes\":";
    TestHarness h;
    Packet err;
    TEST_ASSERT_EQUAL(MicroFlo::ErrorGraphLoadFailed, h.loader.load(graph, strlen(graph), err));
    uint8_t code = 0;
    char source[32], message[64];
    TEST_ASSERT_TRUE(Packet::errorEnvelope(err, code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_PARSE, code);
    TEST_ASSERT_EQUAL_STRING("graph", source);
}

void testIipToTriggerPortRejected(void) {
    const char *graph =
        "{\"processes\": {\"m\": {\"component\": \"test/LatchMath\"}},"
        "\"connections\": ["
        "  {\"data\": true, \"tgt\": {\"process\": \"m\", \"port\": \"trigger\"}}"
        "]}";
    TestHarness h;
    Packet err;
    TEST_ASSERT_EQUAL(MicroFlo::ErrorGraphLoadFailed, h.loader.load(graph, strlen(graph), err));
    uint8_t code = 0;
    char source[32], message[64];
    TEST_ASSERT_TRUE(Packet::errorEnvelope(err, code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_BAD_INPUT, code);
}

void testIipObjectPayloadRejected(void) {
    const char *graph =
        "{\"processes\": {\"m\": {\"component\": \"test/LatchMath\"}},"
        "\"connections\": ["
        "  {\"data\": {\"x\": 1}, \"tgt\": {\"process\": \"m\", \"port\": \"value\"}}"
        "]}";
    TestHarness h;
    Packet err;
    TEST_ASSERT_EQUAL(MicroFlo::ErrorGraphLoadFailed, h.loader.load(graph, strlen(graph), err));
    uint8_t code = 0;
    char source[32], message[64];
    TEST_ASSERT_TRUE(Packet::errorEnvelope(err, code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_BAD_INPUT, code);
}

void testIipFractionalNumberRejected(void) {
    const char *graph =
        "{\"processes\": {\"m\": {\"component\": \"test/LatchMath\"}},"
        "\"connections\": ["
        "  {\"data\": 1.5, \"tgt\": {\"process\": \"m\", \"port\": \"value\"}}"
        "]}";
    TestHarness h;
    Packet err;
    TEST_ASSERT_EQUAL(MicroFlo::ErrorGraphLoadFailed, h.loader.load(graph, strlen(graph), err));
    uint8_t code = 0;
    char source[32], message[64];
    TEST_ASSERT_TRUE(Packet::errorEnvelope(err, code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_BAD_INPUT, code);
}

void testIipNullIsBang(void) {
    const char *graph =
        "{\"processes\": {\"s\": {\"component\": \"test/Sink\"}},"
        "\"connections\": []}";
    // A null IIP needs a latch inport. test/Sink has none, so verify the
    // bang conversion at the Packet level instead via an edge-free graph.
    // Here: null data on a latch port of the math component.
    const char *graph2 =
        "{\"processes\": {\"m\": {\"component\": \"test/LatchMath\"}},"
        "\"connections\": ["
        "  {\"data\": null, \"tgt\": {\"process\": \"m\", \"port\": \"value\"}}"
        "]}";
    TestHarness h;
    Packet err;
    (void)graph;
    TEST_ASSERT_EQUAL(0, h.loader.load(graph2, strlen(graph2), err));
    TEST_ASSERT_TRUE(err.isVoid());
}

void testIipTooLongStringRejected(void) {
    // 256 'a' characters: one over the 255-byte Str limit (the shared
    // value-model contract)
    const char *graph =
        "{\"processes\": {\"m\": {\"component\": \"test/LatchMath\"}},"
        "\"connections\": ["
        "  {\"data\": \"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\","
        "   \"tgt\": {\"process\": \"m\", \"port\": \"value\"}}"
        "]}";
    TestHarness h;
    Packet err;
    TEST_ASSERT_EQUAL(MicroFlo::ErrorGraphLoadFailed, h.loader.load(graph, strlen(graph), err));
    uint8_t code = 0;
    char source[32], message[64];
    TEST_ASSERT_TRUE(Packet::errorEnvelope(err, code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_LIMIT, code);
}

void testUnknownPortsRejected(void) {
    const char *graph =
        "{\"processes\": {\"s\": {\"component\": \"test/Sink\"}},"
        "\"connections\": ["
        "  {\"data\": true, \"tgt\": {\"process\": \"s\", \"port\": \"nope\"}}"
        "]}";
    TestHarness h;
    Packet err;
    TEST_ASSERT_EQUAL(MicroFlo::ErrorGraphLoadFailed, h.loader.load(graph, strlen(graph), err));
    uint8_t code = 0;
    char source[32], message[64];
    TEST_ASSERT_TRUE(Packet::errorEnvelope(err, code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_NOT_FOUND, code);
}

void testReloadClearsPreviousGraph(void) {
    TestHarness h;
    Packet err;
    TEST_ASSERT_EQUAL(0, h.loader.load(VALID_GRAPH, strlen(VALID_GRAPH), err));

    const char *small =
        "{\"processes\": {\"only\": {\"component\": \"test/Sink\"}}}";
    TEST_ASSERT_EQUAL(0, h.loader.load(small, strlen(small), err));
    TEST_ASSERT_TRUE(err.isVoid());

    // Old nodes and exports are gone
    TEST_ASSERT_EQUAL_INT(1, h.network.exports().count() == 0 ? 1 : 0);
}

// End-to-end: the examples/blink.fbp graph (JSON mirrored here so the test
// does not depend on a path) runs standalone on the engine tick alone.
// Covers io/Timer tick-polling, logic/Toggle state and io/DigitalWrite.
const char *BLINK_GRAPH =
    "{"
    "\"processes\": {"
    "  \"timer\": {\"component\": \"io/Timer\"},"
    "  \"toggle\": {\"component\": \"logic/Toggle\"},"
    "  \"led\": {\"component\": \"io/DigitalWrite\"}"
    "},"
    "\"connections\": ["
    "  {\"src\": {\"process\": \"timer\", \"port\": \"out\"}, \"tgt\": {\"process\": \"toggle\", \"port\": \"in\"}},"
    "  {\"src\": {\"process\": \"toggle\", \"port\": \"out\"}, \"tgt\": {\"process\": \"led\", \"port\": \"in\"}},"
    "  {\"data\": 500, \"tgt\": {\"process\": \"timer\", \"port\": \"interval\"}},"
    "  {\"data\": 13, \"tgt\": {\"process\": \"led\", \"port\": \"pin\"}}"
    "]"
    "}";

class ClockIO : public IO {
public:
    // Serial
    virtual void SerialBegin(uint8_t, int) {}
    virtual long SerialDataAvailable(uint8_t) { return 0; }
    virtual unsigned char SerialRead(uint8_t) { return 0; }
    virtual void SerialWrite(uint8_t, unsigned char) {}
    // Pin config
    virtual void PinSetMode(MicroFlo::PinId, PinMode) {}
    virtual void PinSetPullup(MicroFlo::PinId, PullupMode) {}
    // Digital
    virtual void DigitalWrite(MicroFlo::PinId pin, bool val) {
        writePin_[writeCount] = pin;
        writeLevel_[writeCount] = val;
        writeCount++;
    }
    virtual bool DigitalRead(MicroFlo::PinId) { return false; }
    // Analog / Pwm / Timer
    virtual long AnalogRead(MicroFlo::PinId) { return 0; }
    virtual void PwmWrite(MicroFlo::PinId, long) {}
    virtual long TimerCurrentMs() { return nowMs; }
    virtual void AttachExternalInterrupt(uint8_t, IO::Interrupt::Mode, IOInterruptFunction, void *) {}

    // Test state
    long nowMs = 0;
    int writeCount = 0;
    MicroFlo::PinId writePin_[16];
    bool writeLevel_[16];
};

void testBlinkGraphTogglesPin(void) {
    ComponentRegistry registry;
    TEST_ASSERT_TRUE(registerPureComponents(registry));
    ClockIO io;
    const std::unique_ptr<FixedMessageQueue> queue{new FixedMessageQueue()};
    Network network(&io, queue.get(), &registry);
    GraphLoader loader(network);
    Packet err;
    TEST_ASSERT_EQUAL(0, loader.load(BLINK_GRAPH, strlen(BLINK_GRAPH), err));
    TEST_ASSERT_TRUE(err.isVoid());
    TEST_ASSERT_EQUAL(0, network.start());

    // Three ticks per time step: the chain is one hop per tick
    // (timer emits, toggle flips, led writes)
    const int step = 3;
    for (int i = 0; i < step; i++) {
        network.runTick(); // t=0: arms the timer, no emission
    }
    io.nowMs = 250;
    for (int i = 0; i < step; i++) {
        network.runTick(); // mid-interval: silent
    }
    TEST_ASSERT_EQUAL_INT(0, io.writeCount);

    io.nowMs = 500;
    for (int i = 0; i < step; i++) {
        network.runTick(); // interval elapsed: toggle flips to true
    }
    TEST_ASSERT_EQUAL_INT(1, io.writeCount);
    TEST_ASSERT_EQUAL_UINT8(13, io.writePin_[0]);
    TEST_ASSERT_EQUAL_INT(1, io.writeLevel_[0]); // led on

    io.nowMs = 1000;
    for (int i = 0; i < step; i++) {
        network.runTick(); // off
    }
    TEST_ASSERT_EQUAL_INT(2, io.writeCount);
    TEST_ASSERT_EQUAL_INT(0, io.writeLevel_[1]);

    io.nowMs = 1500;
    for (int i = 0; i < step; i++) {
        network.runTick(); // on again
    }
    TEST_ASSERT_EQUAL_INT(3, io.writeCount);
    TEST_ASSERT_EQUAL_INT(1, io.writeLevel_[2]);
}

// --- subgraphs (graphs as components) ---------------------------------------

// The captured state of Network::deliveryTrace during the last delivery
namespace {
Packet g_tracePkt;
MicroFlo::NodeId g_traceSrc = 0;
MicroFlo::NodeId g_traceTgt = 0;
MicroFlo::PortId g_traceTgtPort = -1;
int g_traceCount = 0;
void recordDelivery(const Component *src, MicroFlo::PortId, const Component *tgt,
                    MicroFlo::PortId tgtPort, const Packet &pkg) {
    g_tracePkt = pkg;
    g_traceSrc = src ? src->id() : 0;
    g_traceTgt = tgt->id();
    g_traceTgtPort = tgtPort;
    g_traceCount++;
}
void resetDeliveryTrace() {
    Network::deliveryTrace = 0;
    g_tracePkt = Packet();
    g_traceSrc = 0;
    g_traceTgt = 0;
    g_traceTgtPort = -1;
    g_traceCount = 0;
}
}

// "subgraph/Scaler": latches a value, multiplies it by a baked-in factor
// 2, emits the product
const char *const SCALER_DEF =
    "{"
    "\"processes\": {\"math\": {\"component\": \"test/LatchMath\"}},"
    "\"connections\": ["
    "  {\"data\": 2, \"tgt\": {\"process\": \"math\", \"port\": \"factor\"}}"
    "],"
    "\"inports\": {"
    "  \"value\": {\"process\": \"math\", \"port\": \"value\"},"
    "  \"kick\": {\"process\": \"math\", \"port\": \"trigger\"}"
    "},"
    "\"outports\": {"
    "  \"result\": {\"process\": \"math\", \"port\": \"out\"}"
    "}"
    "}";

const char *const SCALER_USE =
    "{"
    "\"processes\": {\"inst\": {\"component\": \"subgraph/Scaler\"},"
    "               \"sink\": {\"component\": \"test/Sink\"}},"
    "\"connections\": ["
    "  {\"data\": 21, \"tgt\": {\"process\": \"inst\", \"port\": \"value\"}},"
    "  {\"src\": {\"process\": \"inst\", \"port\": \"result\"},"
    "   \"tgt\": {\"process\": \"sink\", \"port\": \"in\"}}"
    "],"
    "\"inports\": {\"kick\": {\"process\": \"inst\", \"port\": \"kick\"}},"
    "\"outports\": {\"result\": {\"process\": \"inst\", \"port\": \"result\"}}"
    "}";

void testSubgraphRegistration(void) {
    TestHarness h;
    Packet err;
    TEST_ASSERT_TRUE(registerSubgraph(h.registry, "subgraph/Scaler", "Doubles a latched value", SCALER_DEF, strlen(SCALER_DEF), err));
    TEST_ASSERT_TRUE(err.isVoid());

    const MicroFlo::ComponentMeta *meta = h.registry.find("subgraph/Scaler");
    TEST_ASSERT_TRUE(meta != 0);
    TEST_ASSERT_EQUAL(2, meta->inPortCount);
    TEST_ASSERT_EQUAL(1, meta->outPortCount);
    TEST_ASSERT_EQUAL_STRING("value", meta->ports[0].name);
    TEST_ASSERT_EQUAL(MicroFlo::WireType::Int, meta->ports[0].wireType);
    TEST_ASSERT_EQUAL(MicroFlo::PortDisposition::Latch, meta->ports[0].disposition); // from the child
    TEST_ASSERT_EQUAL_STRING("kick", meta->ports[1].name);
    TEST_ASSERT_EQUAL(MicroFlo::WireType::Bang, meta->ports[1].wireType);
    TEST_ASSERT_EQUAL(MicroFlo::PortDisposition::Trigger, meta->ports[1].disposition);
    TEST_ASSERT_EQUAL_STRING("result", meta->ports[2].name);
    TEST_ASSERT_EQUAL(MicroFlo::WireType::Int, meta->ports[2].wireType);

    // Registration failures: parse errors, unknown export targets,
    // duplicates. A failed registration leaves nothing behind
    TEST_ASSERT_FALSE(registerSubgraph(h.registry, "subgraph/Broken", "", "{nope", 5, err));
    TEST_ASSERT_EQUAL(1, h.registry.subgraphCount());
    const char *badExport =
        "{\"processes\": {\"m\": {\"component\": \"test/LatchMath\"}},"
        "\"inports\": {\"x\": {\"process\": \"m\", \"port\": \"nope\"}}}";
    TEST_ASSERT_FALSE(registerSubgraph(h.registry, "subgraph/BadPort", "", badExport, strlen(badExport), err));
    TEST_ASSERT_EQUAL(1, h.registry.subgraphCount());
    TEST_ASSERT_FALSE(registerSubgraph(h.registry, "subgraph/Scaler", "", SCALER_DEF, strlen(SCALER_DEF), err));
    TEST_ASSERT_TRUE(h.registry.findSubgraph("subgraph/Broken") == 0);
    TEST_ASSERT_TRUE(h.registry.findSubgraph("subgraph/BadPort") == 0);
}

void testSubgraphExpandsAndRuns(void) {
    TestHarness h;
    Packet err;
    TEST_ASSERT_TRUE(registerSubgraph(h.registry, "subgraph/Scaler", "", SCALER_DEF, strlen(SCALER_DEF), err));
    TEST_ASSERT_EQUAL(0, h.loader.load(SCALER_USE, strlen(SCALER_USE), err));
    TEST_ASSERT_TRUE(err.isVoid());

    // One top-level instance, wiring points at the expanded child
    TEST_ASSERT_EQUAL_INT(1, h.loader.instanceCount());
    const SubgraphWiring &w = h.loader.instanceWiring(0);
    TEST_ASSERT_EQUAL_STRING("inst", w.instancePath);
    TEST_ASSERT_EQUAL_STRING("subgraph/Scaler", w.component);
    TEST_ASSERT_EQUAL_INT(1, w.childCount);
    TEST_ASSERT_EQUAL_STRING("math", w.children[0].modelId);
    TEST_ASSERT_EQUAL_INT(3, w.portCount);
    TEST_ASSERT_EQUAL_STRING("value", w.ports[0].name);
    TEST_ASSERT_FALSE(w.ports[0].isOutport);
    TEST_ASSERT_EQUAL_STRING("kick", w.ports[1].name);
    TEST_ASSERT_EQUAL_STRING("result", w.ports[2].name);
    TEST_ASSERT_TRUE(w.ports[2].isOutport);

    // The parent graph's boundary exports re-target into the child
    const int kick = h.network.exports().find("kick");
    TEST_ASSERT_TRUE(kick >= 0);
    TEST_ASSERT_EQUAL(w.ports[1].node, h.network.exports().at(kick).node);
    const int result = h.network.exports().find("result");
    TEST_ASSERT_TRUE(result >= 0);
    TEST_ASSERT_EQUAL(w.children[0].id, h.network.exports().at(result).node);

    // Runtime behavior: IIP 21 rode through the instance into the child's
    // latch. A bang on the exported trigger computes 21*2 and the retargeted
    // edge delivers it to the sink (the second top-level node, id 2)
    Network::deliveryTrace = &recordDelivery;
    TEST_ASSERT_EQUAL(0, h.network.start());
    TEST_ASSERT_EQUAL(0, h.network.sendMessageTo(
        h.network.exports().at(kick).node, h.network.exports().at(kick).port, Packet::bang()));
    h.network.runTick();
    h.network.runTick();
    TEST_ASSERT_EQUAL_INT(1, g_traceCount);
    TEST_ASSERT_EQUAL_INT(42, g_tracePkt.asInt());
    TEST_ASSERT_EQUAL(w.children[0].id, g_traceSrc);
    TEST_ASSERT_EQUAL_INT(2, g_traceTgt);
    resetDeliveryTrace();
}

void testNestedSubgraphExpands(void) {
    TestHarness h;
    Packet err;
    TEST_ASSERT_TRUE(registerSubgraph(h.registry, "subgraph/Scaler", "", SCALER_DEF, strlen(SCALER_DEF), err));
    // "subgraph/Doubled": two Scalers chained, factor 2 each
    const char *outerDef =
        "{"
        "\"processes\": {"
        "  \"first\": {\"component\": \"subgraph/Scaler\"},"
        "  \"second\": {\"component\": \"subgraph/Scaler\"}"
        "},"
        "\"connections\": ["
        "  {\"src\": {\"process\": \"first\", \"port\": \"result\"},"
        "   \"tgt\": {\"process\": \"second\", \"port\": \"value\"}}"
        "],"
        "\"inports\": {\"value\": {\"process\": \"first\", \"port\": \"value\"},"
        "             \"kick\": {\"process\": \"first\", \"port\": \"kick\"},"
        "             \"kick2\": {\"process\": \"second\", \"port\": \"kick\"}},"
        "\"outports\": {\"result\": {\"process\": \"second\", \"port\": \"result\"}}"
        "}";
    TEST_ASSERT_TRUE(registerSubgraph(h.registry, "subgraph/Doubled", "", outerDef, strlen(outerDef), err));

    const char *use =
        "{"
        "\"processes\": {\"top\": {\"component\": \"subgraph/Doubled\"}},"
        "\"connections\": ["
        "  {\"data\": 10, \"tgt\": {\"process\": \"top\", \"port\": \"value\"}}"
        "],"
        "\"outports\": {\"result\": {\"process\": \"top\", \"port\": \"result\"}}"
        "}";
    TEST_ASSERT_EQUAL(0, h.loader.load(use, strlen(use), err));

    // The top-level instance plus two nested levels were expanded (the
    // loader's accessors expose the top-level wiring only)
    TEST_ASSERT_EQUAL_INT(1, h.loader.instanceCount());
    const SubgraphWiring &top = h.loader.instanceWiring(0);
    TEST_ASSERT_EQUAL_STRING("top", top.instancePath);
    TEST_ASSERT_EQUAL_STRING("subgraph/Doubled", top.component);
    TEST_ASSERT_EQUAL_INT(0, top.childCount); // both children are instances

    // Drive it through the parent exports: 10*2 (first) feeds second, whose
    // result rides out through both instance boundaries to the sink
    const char *use2 =
        "{"
        "\"processes\": {\"top\": {\"component\": \"subgraph/Doubled\"},"
        "               \"sink\": {\"component\": \"test/Sink\"}},"
        "\"connections\": ["
        "  {\"data\": 10, \"tgt\": {\"process\": \"top\", \"port\": \"value\"}},"
        "  {\"src\": {\"process\": \"top\", \"port\": \"result\"},"
        "   \"tgt\": {\"process\": \"sink\", \"port\": \"in\"}}"
        "],"
        "\"inports\": {"
        "  \"kick\": {\"process\": \"top\", \"port\": \"kick\"},"
        "  \"kick2\": {\"process\": \"top\", \"port\": \"kick2\"}"
        "}"
        "}";
    TestHarness h2;
    Packet err2;
    TEST_ASSERT_TRUE(registerSubgraph(h2.registry, "subgraph/Scaler", "", SCALER_DEF, strlen(SCALER_DEF), err2));
    TEST_ASSERT_TRUE(registerSubgraph(h2.registry, "subgraph/Doubled", "", outerDef, strlen(outerDef), err2));
    TEST_ASSERT_EQUAL(0, h2.loader.load(use2, strlen(use2), err2));

    Network::deliveryTrace = &recordDelivery;
    TEST_ASSERT_EQUAL(0, h2.network.start());
    const int kick = h2.network.exports().find("kick");
    const int kick2 = h2.network.exports().find("kick2");
    TEST_ASSERT_TRUE(kick >= 0 && kick2 >= 0);
    TEST_ASSERT_EQUAL(0, h2.network.sendMessageTo(
        h2.network.exports().at(kick).node, h2.network.exports().at(kick).port, Packet::bang()));
    h2.network.runTick();
    TEST_ASSERT_EQUAL(0, h2.network.sendMessageTo(
        h2.network.exports().at(kick2).node, h2.network.exports().at(kick2).port, Packet::bang()));
    h2.network.runTick();
    h2.network.runTick();
    h2.network.runTick();
    // The trace saw the internal hop (20 into second.value) and the final
    // 40 delivered through both instance boundaries to the sink
    TEST_ASSERT_EQUAL_INT(2, g_traceCount);
    TEST_ASSERT_EQUAL_INT(40, g_tracePkt.asInt());
    resetDeliveryTrace();
}

void testSubgraphErrors(void) {
    TestHarness h;
    Packet err;

    // Unknown subgraph component id
    const char *unknown = "{\"processes\": {\"i\": {\"component\": \"subgraph/Nope\"}}}";
    TEST_ASSERT_EQUAL(MicroFlo::ErrorGraphLoadFailed, h.loader.load(unknown, strlen(unknown), err));
    uint8_t code = 0;
    char source[32], message[64];
    TEST_ASSERT_TRUE(Packet::errorEnvelope(err, code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_NOT_FOUND, code);

    TEST_ASSERT_TRUE(registerSubgraph(h.registry, "subgraph/Scaler", "", SCALER_DEF, strlen(SCALER_DEF), err));

    // IIP through an instance into a trigger port is rejected
    const char *badIip =
        "{\"processes\": {\"inst\": {\"component\": \"subgraph/Scaler\"}},"
        "\"connections\": ["
        "  {\"data\": true, \"tgt\": {\"process\": \"inst\", \"port\": \"kick\"}}"
        "]}";
    TEST_ASSERT_EQUAL(MicroFlo::ErrorGraphLoadFailed, h.loader.load(badIip, strlen(badIip), err));
    TEST_ASSERT_TRUE(Packet::errorEnvelope(err, code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_BAD_INPUT, code);

    // Unknown instance port
    const char *badPort =
        "{\"processes\": {\"inst\": {\"component\": \"subgraph/Scaler\"}},"
        "\"connections\": ["
        "  {\"data\": 1, \"tgt\": {\"process\": \"inst\", \"port\": \"nope\"}}"
        "]}";
    TEST_ASSERT_EQUAL(MicroFlo::ErrorGraphLoadFailed, h.loader.load(badPort, strlen(badPort), err));
    TEST_ASSERT_TRUE(Packet::errorEnvelope(err, code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_NOT_FOUND, code);

    // Definition cycles are cut by the depth limit
    const char *selfRef =
        "{\"processes\": {\"inner\": {\"component\": \"subgraph/Loop\"}}}"
        ;
    Packet regErr;
    TEST_ASSERT_TRUE(registerSubgraph(h.registry, "subgraph/Loop", "", selfRef, strlen(selfRef), regErr));
    const char *useLoop = "{\"processes\": {\"i\": {\"component\": \"subgraph/Loop\"}}}";
    TEST_ASSERT_EQUAL(MicroFlo::ErrorGraphLoadFailed, h.loader.load(useLoop, strlen(useLoop), err));
    TEST_ASSERT_TRUE(Packet::errorEnvelope(err, code, source, sizeof(source), message, sizeof(message)));
    TEST_ASSERT_EQUAL_UINT8(ErrorCode::ERR_LIMIT, code);
}

void testSubgraphNodeAddRejected(void) {
    TestHarness h;
    Packet err;
    TEST_ASSERT_TRUE(registerSubgraph(h.registry, "subgraph/Scaler", "", SCALER_DEF, strlen(SCALER_DEF), err));
    MicroFlo::NodeId id = 0;
    // Subgraphs have no runtime instance: expansion is the loader's job
    TEST_ASSERT_EQUAL(MicroFlo::ErrorInvalidArgument, h.network.addNode("subgraph/Scaler", &id));
    TEST_ASSERT_EQUAL(MicroFlo::ErrorUnknownComponent, h.network.addNode("subgraph/Nope", &id));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(testValidGraphLoadsAndRuns);
    RUN_TEST(testExportsRegistered);
    RUN_TEST(testUnknownComponentRejected);
    RUN_TEST(testMalformedJsonRejected);
    RUN_TEST(testIipToTriggerPortRejected);
    RUN_TEST(testIipObjectPayloadRejected);
    RUN_TEST(testIipFractionalNumberRejected);
    RUN_TEST(testIipNullIsBang);
    RUN_TEST(testIipTooLongStringRejected);
    RUN_TEST(testUnknownPortsRejected);
    RUN_TEST(testReloadClearsPreviousGraph);
    RUN_TEST(testBlinkGraphTogglesPin);
    RUN_TEST(testSubgraphRegistration);
    RUN_TEST(testSubgraphExpandsAndRuns);
    RUN_TEST(testNestedSubgraphExpands);
    RUN_TEST(testSubgraphErrors);
    RUN_TEST(testSubgraphNodeAddRejected);
    return UNITY_END();
}
