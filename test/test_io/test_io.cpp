/*
 * io/* component tests for MicroFlo 2.0, with a mock IO backend.
 *
 * The I/O components are the engine's hardware surface. A controllable
 * mock keeps the tests deterministic (doc/modernization.md §9).
 */

#include <unity.h>

#include "components/components.hpp"
#include "microflo/io.hpp"
#include <string.h>
#include <memory>

void setUp(void) {}
void tearDown(void) {}

namespace {

// Controllable fake IO backend
class MockIO : public IO {
public:
    // Serial
    virtual void SerialBegin(uint8_t, int) {}
    virtual long SerialDataAvailable(uint8_t) { return 0; }
    virtual unsigned char SerialRead(uint8_t) { return 0; }
    virtual void SerialWrite(uint8_t, unsigned char) {}

    // Pin config
    virtual void PinSetMode(MicroFlo::PinId pin, PinMode mode) {
        pinModes[pin] = mode;
    }
    virtual void PinSetPullup(MicroFlo::PinId, PullupMode) {}

    // Digital
    virtual void DigitalWrite(MicroFlo::PinId pin, bool val) {
        digitalState[pin] = val;
        digitalWrites++;
    }
    virtual bool DigitalRead(MicroFlo::PinId pin) { return digitalState[pin]; }

    // Analog
    virtual long AnalogRead(MicroFlo::PinId pin) { return analogState[pin]; }

    // Pwm
    virtual void PwmWrite(MicroFlo::PinId pin, long duty) {
        pwmState[pin] = duty;
        pwmWrites++;
    }

    // Timer
    virtual long TimerCurrentMs() { return nowMs; }

    virtual void AttachExternalInterrupt(uint8_t, IO::Interrupt::Mode, IOInterruptFunction, void *) {}

    // Test state
    long nowMs = 0;
    int digitalWrites = 0;
    int pwmWrites = 0;
    bool digitalState[128];
    long analogState[128];
    long pwmState[128];
    int pinModes[128];

    MockIO() {
        for (int i = 0; i < 128; i++) {
            digitalState[i] = false;
            analogState[i] = 0;
            pwmState[i] = -1;
            pinModes[i] = -1;
        }
    }
};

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

    int count(int port) const { return counts[port]; }
    const Packet &at(int port, int i) const { return seen[port][i]; }
};

struct TestHarness {
    MockIO io;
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

} // namespace

void testDigitalWrite(void) {
    TestHarness h;
    const MicroFlo::NodeId out = h.create("io/DigitalWrite");
    TEST_ASSERT_EQUAL(0, h.network.start());

    // No pin wired: no hardware access
    h.in(out, 1, Packet::makeBool(true));
    TEST_ASSERT_EQUAL_INT(0, h.io.digitalWrites);

    h.in(out, 0, Packet::makeInt(13));
    TEST_ASSERT_EQUAL_INT(IO::OutputPin, h.io.pinModes[13]); // pin direction configured
    h.in(out, 1, Packet::makeBool(true));
    TEST_ASSERT_EQUAL_INT(1, h.io.digitalWrites);
    TEST_ASSERT_EQUAL_INT(1, (int)h.io.digitalState[13]);

    h.in(out, 1, Packet::makeBool(false));
    TEST_ASSERT_EQUAL_INT(2, h.io.digitalWrites);
    TEST_ASSERT_EQUAL_INT(0, (int)h.io.digitalState[13]);
}

void testDigitalReadPolls(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId in = h.create("io/DigitalRead");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(in, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    // No pin wired: poll produces nothing
    h.in(in, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(0, c.count(0));

    h.io.digitalState[7] = true;
    h.in(in, 0, Packet::makeInt(7));
    h.in(in, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeBool(true));

    h.io.digitalState[7] = false;
    h.in(in, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(2, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 1) == Packet::makeBool(false));
}

void testAnalogReadPolls(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId in = h.create("io/AnalogRead");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(in, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.io.analogState[3] = 1023;
    h.in(in, 0, Packet::makeInt(3));
    h.in(in, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeInt(1023));
}

void testPwmWriteClamps(void) {
    TestHarness h;
    const MicroFlo::NodeId out = h.create("io/PwmWrite");
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(out, 0, Packet::makeInt(5));
    h.in(out, 1, Packet::makeInt(50));
    TEST_ASSERT_EQUAL_INT(1, h.io.pwmWrites);
    TEST_ASSERT_EQUAL_INT(50, (int)h.io.pwmState[5]);

    h.in(out, 1, Packet::makeInt(150));
    TEST_ASSERT_EQUAL_INT(100, (int)h.io.pwmState[5]);

    h.in(out, 1, Packet::makeInt(-5));
    TEST_ASSERT_EQUAL_INT(0, (int)h.io.pwmState[5]);
}

void testTimerEmitsPerInterval(void) {
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId timer = h.create("io/Timer");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(timer, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(timer, 0, Packet::makeInt(100)); // interval 100 ms

    // First poll arms the timer
    h.in(timer, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(0, c.count(0));

    // 50 ms later: no emit
    h.io.nowMs = 50;
    h.in(timer, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(0, c.count(0));

    // 100 ms since arm: emits
    h.io.nowMs = 100;
    h.in(timer, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeBool(true));

    // Next interval
    h.io.nowMs = 200;
    h.in(timer, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(2, c.count(0));

    // Before the next interval: silent
    h.io.nowMs = 250;
    h.in(timer, 1, Packet::bang());
    TEST_ASSERT_EQUAL_INT(2, c.count(0));
}

void testTimerPollsOnTick(void) {
    // Standalone mode: with no poll loop wired, the engine tick polls the
    // timer. This is what makes blink-style graphs run on any board.
    TestHarness h;
    Capture c;
    h.network.setNotificationHandler(&c);
    const MicroFlo::NodeId timer = h.create("io/Timer");
    TEST_ASSERT_EQUAL(0, h.network.subscribeToPort(timer, 0, true));
    TEST_ASSERT_EQUAL(0, h.network.start());

    h.in(timer, 0, Packet::makeInt(100)); // interval 100 ms; harness ticks arm the timer
    TEST_ASSERT_EQUAL_INT(0, c.count(0));

    h.io.nowMs = 50;
    h.network.runTick();
    h.network.runTick(); // poll, then deliver
    TEST_ASSERT_EQUAL_INT(0, c.count(0)); // mid-interval: silent

    h.io.nowMs = 100;
    h.network.runTick(); // tick poll emits (queued)
    h.network.runTick(); // delivers the bang
    TEST_ASSERT_EQUAL_INT(1, c.count(0));
    TEST_ASSERT_TRUE(c.at(0, 0) == Packet::makeBool(true));

    h.io.nowMs = 150;
    h.network.runTick();
    h.network.runTick();
    TEST_ASSERT_EQUAL_INT(1, c.count(0)); // drift-corrected: no double fire
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(testDigitalWrite);
    RUN_TEST(testDigitalReadPolls);
    RUN_TEST(testAnalogReadPolls);
    RUN_TEST(testPwmWriteClamps);
    RUN_TEST(testTimerEmitsPerInterval);
    RUN_TEST(testTimerPollsOnTick);
    return UNITY_END();
}
