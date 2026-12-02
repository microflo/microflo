/*
 * MicroFlo 2.0 — in-process fbp-spec runner (doc/modernization.md §8.2).
 *
 * Loads the shared volvelle fbp-spec suite files (JSON form) as-is and
 * runs them against the compiled-in MicroFlo components: inputs posted in
 * port order with single-activation semantics, expectations evaluated per
 * outport (equals / empty / error envelope). Suite files are not copied;
 * the volvelle checkout is the conformance contract.
 */

#ifndef MICROFLO_FBPSPEC_RUNNER_H
#define MICROFLO_FBPSPEC_RUNNER_H

#include "microflo/microflo.h"
#include "microflo/component.hpp"
#include "microflo/msgpack.hpp"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

namespace FbpSpec {

// ---- TestIO: the deterministic fixture IO for the io/* suites ------------
//
// The shared volvelle suites cover the pure components; the io/* components
// need a deterministic IO: scripted pin levels for the reads, a recorded
// write log for the writes (observable through the suite's __io
// expectation), and a virtual clock the runner advances for io/Timer.

class TestIO : public IO {
public:
    // Pin state (the reads' answers)
    bool digital[64] = {};
    long analog[64] = {};
    // The write log: pin, kind (0 digital, 1 pwm), value
    struct Write {
        int pin;
        int kind;
        long value;
    };
    std::vector<Write> writes;
    long clockMs_ = 0;

    void advanceTime(long ms) { clockMs_ += ms; }
    void reset() {
        writes.clear();
        clockMs_ = 0;
        for (int i = 0; i < 64; i++) {
            digital[i] = false;
            analog[i] = 0;
        }
    }

    void SerialBegin(uint8_t, int) override {}
    long SerialDataAvailable(uint8_t) override { return 0; }
    unsigned char SerialRead(uint8_t) override { return 0; }
    void SerialWrite(uint8_t, unsigned char) override {}
    void PinSetMode(MicroFlo::PinId, PinMode) override {}
    void PinSetPullup(MicroFlo::PinId, PullupMode) override {}
    void DigitalWrite(MicroFlo::PinId pin, bool val) override {
        writes.push_back({(int)pin, 0, val ? 1 : 0});
        digital[pin % 64] = val;
    }
    bool DigitalRead(MicroFlo::PinId pin) override { return digital[pin % 64]; }
    long AnalogRead(MicroFlo::PinId pin) override { return analog[pin % 64]; }
    void PwmWrite(MicroFlo::PinId pin, long dutyPercent) override {
        writes.push_back({(int)pin, 1, dutyPercent});
    }
    long TimerCurrentMs() override { return clockMs_; }
    void AttachExternalInterrupt(uint8_t, IO::Interrupt::Mode, IOInterruptFunction, void *) override {}
};

// ---- JSON value -> Packet (value model + record payloads) ----------------

// Encodes a JSON value as MsgPack into a bounded buffer
bool encodeJson(MsgPack::Writer &w, JsonVariant v)
{
    if (v.isNull()) {
        return w.putNil();
    }
    if (v.is<bool>()) {
        return w.putBool(v.as<bool>());
    }
    if (v.is<const char *>()) {
        const char *s = v.as<const char *>();
        return w.putStr(s, strlen(s));
    }
    if (v.is<double>()) {
        const double d = v.as<double>();
        if (d == (double)((int32_t)d)) {
            return w.putInt((int32_t)d);
        }
        return w.putFloat(d);
    }
    if (v.is<JsonArray>()) {
        JsonArray arr = v.as<JsonArray>();
        if (!w.putArrayHeader(arr.size())) {
            return false;
        }
        for (JsonVariant e : arr) {
            if (!encodeJson(w, e)) {
                return false;
            }
        }
        return true;
    }
    if (v.is<JsonObject>()) {
        JsonObject obj = v.as<JsonObject>();
        if (!w.putMapHeader(obj.size())) {
            return false;
        }
        for (JsonPair kv : obj) {
            const char *key = kv.key().c_str();
            if (!w.putStr(key, strlen(key)) || !encodeJson(w, kv.value())) {
                return false;
            }
        }
        return true;
    }
    return false;
}

Packet packetFromJson(JsonVariant v, uint8_t *scratch, size_t scratchCap)
{
    if (v.isNull()) {
        return Packet::bang();
    }
    if (v.is<bool>()) {
        return Packet::makeBool(v.as<bool>());
    }
    if (v.is<const char *>()) {
        const char *s = v.as<const char *>();
        // Port-level Str is bounded at 64 bytes; longer strings travel as
        // MsgPack payloads in Bytes packets (record field values)
        if (strlen(s) > MICROFLO_MAX_STR_BYTES) {
            MsgPack::Writer w(scratch, scratchCap);
            if (w.putStr(s, strlen(s)) && w.ok()) {
                return Packet::makeBytes(scratch, w.size());
            }
            return Packet();
        }
        return Packet::makeStr(s);
    }
    if (v.is<double>()) {
        const double d = v.as<double>();
        if (d != (double)((int32_t)d)) {
            return Packet(); // fractional scalar outside the port model
        }
        return Packet::makeInt((int32_t)d);
    }
    // Arrays and objects travel as MsgPack payloads in Bytes packets
    MsgPack::Writer w(scratch, scratchCap);
    if (!encodeJson(w, v) || !w.ok()) {
        return Packet();
    }
    return Packet::makeBytes(scratch, w.size());
}

// ---- Deep MsgPack equality (ordered maps, exact scalars) ------------------

bool msgpackEqual(MsgPack::Reader &a, MsgPack::Reader &b)
{
    const MsgPack::Type ta = a.peek();
    const MsgPack::Type tb = b.peek();
    if (ta != tb) {
        return false;
    }
    switch (ta) {
    case MsgPack::Type::Nil:
        return a.readNil() && b.readNil();
    case MsgPack::Type::Bool: {
        bool va = false, vb = false;
        return a.readBool(va) && b.readBool(vb) && va == vb;
    }
    case MsgPack::Type::Int: {
        int32_t va = 0, vb = 0;
        return a.readInt(va) && b.readInt(vb) && va == vb;
    }
    case MsgPack::Type::Float: {
        double va = 0, vb = 0;
        return a.readFloat(va) && b.readFloat(vb) && va == vb;
    }
    case MsgPack::Type::Str: {
        const char *sa = 0, *sb = 0;
        size_t la = 0, lb = 0;
        return a.readStr(sa, la) && b.readStr(sb, lb)
            && la == lb && memcmp(sa, sb, la) == 0;
    }
    case MsgPack::Type::Bin: {
        const uint8_t *da = 0, *db = 0;
        size_t la = 0, lb = 0;
        return a.readBin(da, la) && b.readBin(db, lb)
            && la == lb && memcmp(da, db, la) == 0;
    }
    case MsgPack::Type::Array: {
        size_t na = 0, nb = 0;
        if (!a.readArrayHeader(na) || !b.readArrayHeader(nb) || na != nb) {
            return false;
        }
        for (size_t i = 0; i < na; i++) {
            if (!msgpackEqual(a, b)) {
                return false;
            }
        }
        return true;
    }
    case MsgPack::Type::Map: {
        size_t na = 0, nb = 0;
        if (!a.readMapHeader(na) || !b.readMapHeader(nb) || na != nb) {
            return false;
        }
        for (size_t i = 0; i < na; i++) {
            if (!msgpackEqual(a, b)) {
                return false;
            }
        }
        return true;
    }
    default:
        return false;
    }
}

bool bytesEqual(const Packet &a, const Packet &b)
{
    if (!a.isBytes() || !b.isBytes()) {
        return false;
    }
    MsgPack::Reader ra(a.asBytes(), a.bytesLength());
    MsgPack::Reader rb(b.asBytes(), b.bytesLength());
    return msgpackEqual(ra, rb);
}

// Graph ports must not depend on the representation (volvelle §1): a
// scalar expectation matches a Bytes packet whose MsgPack payload decodes
// to the same value, and vice versa.
bool packetMatches(const Packet &got, const Packet &expected)
{
    if (got.isBytes() && expected.isBytes()) {
        return bytesEqual(got, expected);
    }
    if (got.isBytes() != expected.isBytes()) {
        // Encode the scalar side and compare the MsgPack encodings
        uint8_t buf[MICROFLO_MAX_PACKET_BYTES];
        MsgPack::Writer w(buf, sizeof(buf));
        const Packet &scalar = got.isBytes() ? expected : got;
        switch (scalar.type()) {
        case Packet::Type::Bang: w.putNil(); break;
        case Packet::Type::Bool: w.putBool(scalar.asBool()); break;
        case Packet::Type::Int: w.putInt(scalar.asInt()); break;
        case Packet::Type::Str: w.putStr(scalar.asStr(), scalar.strLength()); break;
        default: return false;
        }
        if (!w.ok()) {
            return false;
        }
        const Packet &bytesSide = got.isBytes() ? got : expected;
        MsgPack::Reader rb(bytesSide.asBytes(), bytesSide.bytesLength());
        MsgPack::Reader re(buf, w.size());
        return msgpackEqual(rb, re);
    }
    return got == expected;
}

// ---- Case execution -------------------------------------------------------

struct Recorded {
    MicroFlo::PortId port;
    Packet pkt;
};

class SendCapture : public NetworkNotificationHandler {
public:
    std::vector<Recorded> records;

    virtual void packetSent(const Message &m, const Component *, MicroFlo::PortId senderPort) {
        Recorded r;
        r.port = senderPort;
        r.pkt = m.pkg;
        records.push_back(r);
    }
    virtual void emitDebug(DebugLevel, DebugId) {}
};

struct CaseResult {
    bool ok = true;
    std::string detail;
};

class Runner {
public:
    explicit Runner(ComponentRegistry &registry) : registry_(registry) {}

    int failures = 0;
    int passed = 0;

    // Runs one suite file; returns the number of failed cases
    int runSuiteFile(const char *path)
    {
        FILE *f = fopen(path, "rb");
        if (!f) {
            fprintf(stderr, "FBPSPEC: cannot open %s\n", path);
            return 1;
        }
        fseek(f, 0, SEEK_END);
        const long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        std::vector<char> buf(size + 1);
        const size_t len = fread(buf.data(), 1, size, f);
        fclose(f);
        buf[len] = '\0';

        JsonDocument doc;
        const DeserializationError err = deserializeJson(doc, buf.data(), len);
        if (err) {
            fprintf(stderr, "FBPSPEC: parse error in %s: %s\n", path, err.c_str());
            return 1;
        }
        const char *suiteName = doc["component"] | doc["name"] | "unknown";
        currentIoState_ = doc["io"];
        int suiteFailures = 0;
        for (JsonVariant caseVar : doc["cases"].as<JsonArray>()) {
            CaseResult r = runCase(caseVar);
            if (r.ok) {
                passed++;
            } else {
                suiteFailures++;
                failures++;
                const char *caseName = caseVar["name"] | "unnamed";
                fprintf(stderr, "FBPSPEC FAIL %s :: %s\n  %s\n", suiteName, caseName, r.detail.c_str());
            }
        }
        return suiteFailures;
    }

private:
    CaseResult runCase(JsonVariant caseVar)
    {
        CaseResult result;
        TestIO io;
        FixedMessageQueue queue;
        Network network(&io, &queue, &registry_);

        // The suite's "io" object scripts the fixture's pin state for the
        // reads: {"digital": {"5": true}, "analog": {"2": 512}}. A case
        // that declares its own io replaces it wholesale (each case states
        // its full pin state)
        if (caseVar["io"].isNull() && currentIoState_.is<JsonObjectConst>()) {
            JsonObjectConst ioObj = currentIoState_.as<JsonObjectConst>();
            for (JsonPairConst kv : ioObj) {
                if (strcmp(kv.key().c_str(), "digital") == 0) {
                    for (JsonPairConst pin : kv.value().as<JsonObjectConst>()) {
                        io.digital[atoi(pin.key().c_str()) % 64] = pin.value().as<bool>();
                    }
                } else if (strcmp(kv.key().c_str(), "analog") == 0) {
                    for (JsonPairConst pin : kv.value().as<JsonObjectConst>()) {
                        io.analog[atoi(pin.key().c_str()) % 64] = pin.value().as<long>();
                    }
                }
            }
        }

        const char *componentName = caseVar["component"] | (const char *)0;
        // Component suites name the component at the suite level; the case
        // may override for shared fixtures. Resolve from the enclosing run.
        if (!componentName) {
            componentName = currentComponent_;
        }
        if (!componentName) {
            result.ok = false;
            result.detail = "no component under test";
            return result;
        }

        MicroFlo::NodeId nodeId = 0;
        if (network.addNode(componentName, &nodeId) != MicroFlo::ErrorOk) {
            result.ok = false;
            result.detail = std::string("cannot instantiate ") + componentName;
            return result;
        }
        const MicroFlo::ComponentMeta *meta = 0;
        {
            Component *node = 0;
            // The node's meta comes from the registry entry we just used
            meta = registry_.find(componentName);
        }
        if (!meta) {
            result.ok = false;
            result.detail = "no metadata for component";
            return result;
        }

        // Subscribe to every outport of the component under test
        SendCapture capture;
        network.setNotificationHandler(&capture);
        for (int out = 0; out < meta->outPortCount; out++) {
            network.subscribeToPort(nodeId, (MicroFlo::PortId)out, true);
        }
        network.start();

        // Post inputs in order (single-activation semantics). Scratch is
        // double the packet bound: record field values may exceed it before
        // the component applies its own limit.
        uint8_t scratch[MICROFLO_MAX_PACKET_BYTES * 2];
        JsonVariant inputs = caseVar["inputs"];
        struct TimedInput {
            std::string port;
            Packet packet;
            long waitMs; // the virtual clock advances this much before delivery
        };
        std::vector<TimedInput> inputPackets;
        long pendingWaitMs = 0;
        auto pushInput = [&](const char *port, Packet p) {
            inputPackets.push_back({port, p, pendingWaitMs});
            pendingWaitMs = 0;
        };
        if (inputs.is<JsonObject>()) {
            for (JsonPair kv : inputs.as<JsonObject>()) {
                if (kv.value().is<JsonArray>()) {
                    // A list value is a sequence of packets on that port
                    for (JsonVariant e : kv.value().as<JsonArray>()) {
                        pushInput(kv.key().c_str(), packetFromJson(e, scratch, sizeof(scratch)));
                    }
                } else {
                    pushInput(kv.key().c_str(), packetFromJson(kv.value(), scratch, sizeof(scratch)));
                }
            }
        } else if (inputs.is<JsonArray>()) {
            // Sequence form: [[port, value], ...]
            for (JsonVariant e : inputs.as<JsonArray>()) {
                JsonArray pair = e.as<JsonArray>();
                const char *port = pair[0] | "";
                // The io suites' clock directive: advance the virtual clock
                // between steps (the Timer cases' pacing)
                if (strcmp(port, "__wait") == 0) {
                    // The clock advances at send time: attach the wait to
                    // the next packet (the pairs form keeps the ordering)
                    pendingWaitMs += pair[1].as<long>();
                    continue;
                }
                if (pair[1].is<JsonArray>() && !pair[1].isNull()) {
                    // Distinguish a sequence-of-packets from a packet that
                    // IS an array payload: fbp-spec sequences carry the
                    // port first, so a list here is always a packet list
                    // only when the case says so; in the sequence form each
                    // entry is one packet.
                    pushInput(port, packetFromJson(pair[1], scratch, sizeof(scratch)));
                } else {
                    pushInput(port, packetFromJson(pair[1], scratch, sizeof(scratch)));
                }
            }
        }

        // A case-level io fixture replaces the suite's (each case states
        // its full pin state)
        if (caseVar["io"].is<JsonObject>()) {
            JsonObject caseIo = caseVar["io"].as<JsonObject>();
            for (JsonPair kv : caseIo) {
                if (strcmp(kv.key().c_str(), "digital") == 0) {
                    for (JsonPair pin : kv.value().as<JsonObject>()) {
                        io.digital[atoi(pin.key().c_str()) % 64] = pin.value().as<bool>();
                    }
                } else if (strcmp(kv.key().c_str(), "analog") == 0) {
                    for (JsonPair pin : kv.value().as<JsonObject>()) {
                        io.analog[atoi(pin.key().c_str()) % 64] = pin.value().as<long>();
                    }
                }
            }
        }

        std::vector<std::pair<MicroFlo::PortId, Packet>> sent;
        for (const auto &in : inputPackets) {
            if (in.waitMs > 0) {
                io.advanceTime(in.waitMs);
            }
            const MicroFlo::PortId port = network.inPortIndex(nodeId, in.port.c_str());
            if (port < 0) {
                result.ok = false;
                result.detail = "unknown input port " + in.port;
                return result;
            }
            if (in.packet.isVoid()) {
                result.ok = false;
                result.detail = "input value outside the value model on " + in.port;
                return result;
            }
            const size_t before = capture.records.size();
            (void)before;
            if (network.sendMessageTo(nodeId, port, in.packet) != MicroFlo::ErrorOk) {
                result.ok = false;
                result.detail = "input rejected on " + in.port;
                return result;
            }
            network.runTick();
            network.runTick(); // flush sends from this activation
        }

        // Evaluate expectations per outport; the __io key asserts the
        // TestIO's recorded writes instead of packets
        JsonVariant expect = caseVar["expect"];
        if (!expect.isNull()) {
            for (JsonPair kv : expect.as<JsonObject>()) {
                const char *outName = kv.key().c_str();
                if (strcmp(outName, "__io") == 0) {
                    evaluateIoExpectation(kv.value(), io, result);
                    if (!result.ok) {
                        return result;
                    }
                    continue;
                }
                MicroFlo::PortId outPort = -1;
                for (int o = 0; o < meta->outPortCount; o++) {
                    if (strcmp(meta->ports[meta->inPortCount + o].name, outName) == 0) {
                        outPort = (MicroFlo::PortId)o;
                        break;
                    }
                }
                if (outPort < 0) {
                    result.ok = false;
                    result.detail = std::string("unknown expected port ") + outName;
                    return result;
                }
                evaluateExpectation(kv.value(), outName, outPort, capture, result);
                if (!result.ok) {
                    return result;
                }
            }
        }
        return result;
    }

    std::vector<Recorded> packetsOn(const SendCapture &capture, MicroFlo::PortId port) const
    {
        std::vector<Recorded> out;
        for (const Recorded &r : capture.records) {
            if (r.port == port) {
                out.push_back(r);
            }
        }
        return out;
    }

    void evaluateExpectation(JsonVariant exp, const char *outName, MicroFlo::PortId outPort,
                             const SendCapture &capture, CaseResult &result)
    {
        const std::vector<Recorded> got = packetsOn(capture, outPort);

        if (exp.is<JsonArray>() && exp.as<JsonArray>().size() == 0) {
            // Empty expectation: no packets
            if (!got.empty()) {
                result.ok = false;
                char buf[64];
                snprintf(buf, sizeof(buf), "%s: expected no packets, got %d", outName, (int)got.size());
                result.detail = buf;
            }
            return;
        }
        if (exp["envelope"].is<JsonObject>()) {
            JsonObject env = exp["envelope"];
            const int code = env["code"] | 0;
            const char *source = env["source"] | "";
            if (got.size() != 1) {
                result.ok = false;
                char buf[96];
                snprintf(buf, sizeof(buf), "%s: expected one error envelope, got %d", outName, (int)got.size());
                result.detail = buf;
                return;
            }
            uint8_t gotCode = 0;
            char gotSource[MICROFLO_MAX_STR_BYTES + 1];
            char gotMessage[MICROFLO_MAX_STR_BYTES + 1];
            if (!Packet::errorEnvelope(got[0].pkt, gotCode, gotSource, sizeof(gotSource), gotMessage, sizeof(gotMessage))) {
                result.ok = false;
                result.detail = std::string(outName) + ": packet is not an error envelope";
                return;
            }
            if (gotCode != code || strcmp(gotSource, source) != 0) {
                char buf[160];
                snprintf(buf, sizeof(buf), "%s: envelope code %d source %s, expected code %d source %s",
                         outName, (int)gotCode, gotSource, code, source);
                result.ok = false;
                result.detail = buf;
            }
            return;
        }
        if (exp["equals"].is<JsonArray>()) {
            // Sequence expectation
            JsonArray seq = exp["equals"].as<JsonArray>();
            if (got.size() != seq.size()) {
                char buf[96];
                snprintf(buf, sizeof(buf), "%s: expected %d packets, got %d",
                         outName, (int)seq.size(), (int)got.size());
                result.ok = false;
                result.detail = buf;
                return;
            }
            size_t i = 0;
            uint8_t scratch[MICROFLO_MAX_PACKET_BYTES * 2];
            for (JsonVariant e : seq) {
                const Packet expected = packetFromJson(e, scratch, sizeof(scratch));
                if (!packetMatches(got[i].pkt, expected)) {
                    char buf[96];
                    snprintf(buf, sizeof(buf), "%s: packet %d mismatch", outName, (int)i);
                    result.ok = false;
                    result.detail = buf;
                    return;
                }
                i++;
            }
            return;
        }
        // Single-packet expectation (null = a bang); objects travel as
        // MsgPack payloads in Bytes packets
        if (got.size() != 1) {
            char buf[96];
            snprintf(buf, sizeof(buf), "%s: expected one packet, got %d", outName, (int)got.size());
            result.ok = false;
            result.detail = buf;
            return;
        }
        uint8_t scratch[MICROFLO_MAX_PACKET_BYTES * 2];
        const Packet expected = packetFromJson(exp["equals"], scratch, sizeof(scratch));
        if (expected.isVoid()) {
            result.ok = false;
            result.detail = std::string(outName) + ": expectation outside the value model";
            return;
        }
        if (!packetMatches(got[0].pkt, expected)) {
            result.ok = false;
            result.detail = std::string(outName) + ": packet value mismatch";
        }
    }

public:
    // The component under test for the current suite (suite-level "component")
    const char *currentComponent_ = 0;
    JsonVariantConst currentIoState_;

    // The __io expectation: assert the TestIO's recorded writes. Shape:
    // {"digital": [[pin, value], ...], "pwm": [[pin, duty], ...]} — the
    // writes of each kind, in order. An absent kind asserts none.
    void evaluateIoExpectation(JsonVariant exp, const TestIO &io, CaseResult &result)
    {
        if (!exp.is<JsonObject>()) {
            result.ok = false;
            result.detail = "__io expectation must be an object";
            return;
        }
        struct KindSpec {
            const char *name;
            int kind;
        };
        const KindSpec kinds[] = {{"digital", 0}, {"pwm", 1}};
        for (const KindSpec &kind : kinds) {
            JsonVariant list = exp[kind.name];
            std::vector<TestIO::Write> got;
            for (const TestIO::Write &wr : io.writes) {
                if (wr.kind == kind.kind) {
                    got.push_back(wr);
                }
            }
            const size_t wantCount = list.isNull() ? 0 : list.as<JsonArray>().size();
            if (got.size() != wantCount) {
                char buf[96];
                snprintf(buf, sizeof(buf), "__io.%s: expected %d writes, got %d",
                         kind.name, (int)wantCount, (int)got.size());
                result.ok = false;
                result.detail = buf;
                return;
            }
            size_t i = 0;
            if (list.isNull()) {
                return;
            }
            for (JsonVariant e : list.as<JsonArray>()) {
                JsonArray pair = e.as<JsonArray>();
                const long wantPin = pair[0].as<long>();
                const long wantVal = pair[1].as<long>();
                if (got[i].pin != wantPin || got[i].value != wantVal) {
                    char buf[128];
                    snprintf(buf, sizeof(buf), "__io.%s: write %d got pin %ld value %ld, expected pin %ld value %ld",
                             kind.name, (int)i, got[i].pin, got[i].value, wantPin, wantVal);
                    result.ok = false;
                    result.detail = buf;
                    return;
                }
                i++;
            }
        }
        result.ok = true;
    }

private:
    ComponentRegistry &registry_;
};

} // namespace FbpSpec

#endif // MICROFLO_FBPSPEC_RUNNER_H
