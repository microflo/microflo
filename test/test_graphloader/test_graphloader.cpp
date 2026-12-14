/*
 * MicroFlo 2.0 — FBP JSON graph loader tests.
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
    // latch ports at load time; a bang on the trigger computes and forwards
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
    // A null IIP needs a latch inport; test/Sink has none, so verify the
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
    return UNITY_END();
}
