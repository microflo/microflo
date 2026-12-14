/*
 * MicroFlo 2.0 — in-process fbp-spec runner (doc/modernization.md §8.2).
 *
 * Loads the shared volvelle fbp-spec suite files (JSON form) as-is and
 * runs them against the compiled-in MicroFlo components.
 *
 * Input forms: a port-map object (single-activation semantics), the
 * legacy [port, value] pair sequence (the pinned snapshot's sequence
 * form), and the datasheet step form — an array of port-map objects with
 * a pairwise expect array, each step's expectations evaluated against the
 * packets received during that step's window (the reference runner's
 * sequence semantics, work document #56).
 *
 * Expectation vocabulary: the full datasheet operator set — equals,
 * approx, above, below, type, contains, haveKeys, includeKeys, noterror,
 * the volvelle envelope operator — evaluated per step against the
 * packet's payload (Bytes packets decode their MsgPack payload), plus
 * silence ([]), AND-lists on a port (all applied to the same packet),
 * and the error-port rule: a packet on a port named 'error' fails the
 * case unless the step expects data on it. The legacy sequence-equals
 * deviation (an array under equals spanning the whole case) is kept for
 * the pinned snapshot and applies only to the legacy input form. The
 * `path` JSONPath modifier is not implemented: the shared suites do not
 * use it, and the evaluator fails loudly rather than skipping.
 *
 * Suite files are not copied; the volvelle checkout is the conformance
 * contract.
 */

#ifndef MICROFLO_FBPSPEC_RUNNER_H
#define MICROFLO_FBPSPEC_RUNNER_H

#include "microflo/microflo.h"
#include "microflo/component.hpp"
#include "microflo/msgpack.hpp"
#include "RecCompiler.hpp"  // from tools/ via the test include path
extern const char *RECPARSE_GRAPH_JSON;
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <algorithm>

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

// ---- Packet payloads as JSON values (predicate evaluation) ---------------
//
// The predicate operators evaluate against the packet's payload in the
// shared JSON value model: scalars surface as their value (bang as null),
// Bytes packets decode their MsgPack payload. Bin payloads decode as
// strings — byte-transparent and predicate-compatible; the equality path
// above stays on the binary form. ArduinoJson 7 copies every string into
// its pool, so the decoder's std::string temporaries are safe.

bool decodeMsgPackInto(MsgPack::Reader &r, JsonVariant out, int depth)
{
    if (depth > 16) {
        return false;
    }
    switch (r.peek()) {
    case MsgPack::Type::Nil: {
        if (!r.readNil()) {
            return false;
        }
        out.set(nullptr);
        return true;
    }
    case MsgPack::Type::Bool: {
        bool v = false;
        if (!r.readBool(v)) {
            return false;
        }
        out.set(v);
        return true;
    }
    case MsgPack::Type::Int: {
        int32_t v = 0;
        if (!r.readInt(v)) {
            return false;
        }
        out.set(v);
        return true;
    }
    case MsgPack::Type::Float: {
        double v = 0;
        if (!r.readFloat(v)) {
            return false;
        }
        out.set(v);
        return true;
    }
    case MsgPack::Type::Str: {
        const char *s = 0;
        size_t l = 0;
        if (!r.readStr(s, l)) {
            return false;
        }
        out.set(std::string(s, l));
        return true;
    }
    case MsgPack::Type::Bin: {
        const uint8_t *d = 0;
        size_t l = 0;
        if (!r.readBin(d, l)) {
            return false;
        }
        out.set(std::string((const char *)d, l));
        return true;
    }
    case MsgPack::Type::Array: {
        size_t n = 0;
        if (!r.readArrayHeader(n)) {
            return false;
        }
        JsonArray arr = out.to<JsonArray>();
        for (size_t i = 0; i < n; i++) {
            // Materialize the element slot before binding: a JsonVariant
            // copied from an unmaterialized MemberProxy does not write
            // through
            arr.add(nullptr);
            if (!decodeMsgPackInto(r, arr[arr.size() - 1], depth + 1)) {
                return false;
            }
        }
        return true;
    }
    case MsgPack::Type::Map: {
        size_t n = 0;
        if (!r.readMapHeader(n)) {
            return false;
        }
        JsonObject obj = out.to<JsonObject>();
        for (size_t i = 0; i < n; i++) {
            const char *k = 0;
            size_t kl = 0;
            if (!r.readStr(k, kl)) {
                return false;
            }
            const std::string key(k, kl);
            // Materialize the member slot before binding (as above)
            obj[key.c_str()] = nullptr;
            if (!decodeMsgPackInto(r, obj[key.c_str()], depth + 1)) {
                return false;
            }
        }
        return true;
    }
    default:
        return false;
    }
}

// The JSON view of a packet's payload for predicate evaluation.
bool packetPayloadJson(const Packet &p, JsonDocument &doc)
{
    switch (p.type()) {
    case Packet::Type::Bang:
        doc.set(nullptr);
        return true;
    case Packet::Type::Bool:
        doc.set(p.asBool());
        return true;
    case Packet::Type::Int:
        doc.set(p.asInt());
        return true;
    case Packet::Type::Str:
        doc.set(std::string(p.asStr(), p.strLength()));
        return true;
    case Packet::Type::Bytes: {
        MsgPack::Reader r(p.asBytes(), p.bytesLength());
        return decodeMsgPackInto(r, doc.to<JsonVariant>(), 0);
    }
    default:
        return false;
    }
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

    // Runs one suite file; returns the number of failed cases.
    // A .rec datasheet compiles in-process through the embedded recparse2
    // compiler graph (stage 3: no compiled-JSON snapshot round trip); a
    // .json suite runs as-is (the pinned volvelle snapshot).
    int runSuiteFile(const char *path)
    {
        const std::string p = path;
        if (p.size() > 4 && p.substr(p.size() - 4) == ".rec") {
            return runRecSuiteFile(path);
        }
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
        return runSuiteDoc(doc, doc["component"] | doc["name"] | "unknown");
    }

    // Compiles a .rec datasheet through the embedded compiler graph and
    // runs the compiled model. The component resolves from the compiled
    // model's topic (the recfile datasheet names the component on its
    // Topic: line); graph-fixture datasheets are not component cases and
    // fail loudly here rather than being skipped.
    int runRecSuiteFile(const char *path)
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

        RecCompiler compiler;
        const RecCompilerResult compiled = compiler.compile(RECPARSE_GRAPH_JSON, strlen(RECPARSE_GRAPH_JSON),
                                                            buf.data(), len);
        for (const std::string &err : compiled.errors) {
            fprintf(stderr, "FBPSPEC: rec compile error in %s: %s\n", path, err.c_str());
        }
        if (!compiled.ok) {
            return 1;
        }

        JsonDocument doc;
        const DeserializationError err = deserializeJson(doc, compiled.suiteJson.c_str(), compiled.suiteJson.size());
        if (err) {
            fprintf(stderr, "FBPSPEC: compiled model is not valid JSON in %s: %s\n", path, err.c_str());
            return 1;
        }
        if (!doc["fixture"].isNull()) {
            fprintf(stderr, "FBPSPEC: %s compiles to a graph-fixture suite; the component runner has no fixture support\n", path);
            return 1;
        }
        const char *component = doc["topic"] | (const char *)0;
        if (!component) {
            fprintf(stderr, "FBPSPEC: %s compiles without a topic (component name)\n", path);
            return 1;
        }
        const std::string saved = suiteComponent_;
        suiteComponent_ = component;
        const int rc = runSuiteDoc(doc, component);
        suiteComponent_ = saved;
        return rc;
    }

    int runSuiteDoc(JsonDocument &doc, const char *suiteName)
    {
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
        // The queue is heap-allocated: 8192 messages x ~520 B is too much for
        // the main thread's stack frame
        std::unique_ptr<FixedMessageQueue> queue(new FixedMessageQueue());
        Network network(&io, queue.get(), &registry_);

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
            componentName = currentComponent();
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

        // Post inputs step by step. Scratch is double the packet bound:
        // record field values may exceed it before the component applies
        // its own limit.
        uint8_t scratch[MICROFLO_MAX_PACKET_BYTES * 2];
        JsonVariant inputs = caseVar["inputs"];
        JsonVariant expect = caseVar["expect"];

        struct TimedSend {
            std::string port;
            Packet pkt;
            long waitMs; // the virtual clock advances this much before delivery
        };
        struct StepSpec {
            std::vector<TimedSend> sends;
            JsonVariant expect; // null when the step carries none
        };
        std::vector<StepSpec> steps;
        long pendingWaitMs = 0;

        // Whether the case uses the legacy deviations (array input values
        // are packet lists; array equals values are packet sequences
        // spanning the whole case). Only the bare-object and pair-sequence
        // input forms carry them; the datasheet step form uses the
        // reference semantics.
        bool legacySequence = false;

        auto pushInput = [&](StepSpec &step, const char *port, Packet p) {
            step.sends.push_back({port, p, pendingWaitMs});
            pendingWaitMs = 0;
        };
        auto buildObjectStep = [&](JsonVariant map, JsonVariant stepExpect) {
            StepSpec step;
            for (JsonPair kv : map.as<JsonObject>()) {
                if (kv.value().is<JsonArray>()) {
                    if (legacySequence) {
                        // Legacy deviation: an array value is a sequence
                        // of packets on that port
                        for (JsonVariant e : kv.value().as<JsonArray>()) {
                            pushInput(step, kv.key().c_str(), packetFromJson(e, scratch, sizeof(scratch)));
                        }
                    } else {
                        // Reference semantics: an array value is one
                        // packet whose payload is the array
                        pushInput(step, kv.key().c_str(), packetFromJson(kv.value(), scratch, sizeof(scratch)));
                    }
                } else {
                    pushInput(step, kv.key().c_str(), packetFromJson(kv.value(), scratch, sizeof(scratch)));
                }
            }
            step.expect = stepExpect;
            return step;
        };
        if (inputs.is<JsonObject>()) {
            legacySequence = true;
            steps.push_back(buildObjectStep(inputs, expect));
        } else if (inputs.is<JsonArray>()) {
            bool objectSteps = true;
            for (JsonVariant e : inputs.as<JsonArray>()) {
                if (!e.is<JsonObject>()) {
                    objectSteps = false;
                }
            }
            if (objectSteps) {
                // The datasheet step form: expectations zip pairwise
                for (JsonVariant e : inputs.as<JsonArray>()) {
                    steps.push_back(buildObjectStep(e, JsonVariant()));
                }
                if (expect.is<JsonArray>()) {
                    JsonArray expSteps = expect.as<JsonArray>();
                    if (expSteps.size() != steps.size()) {
                        result.ok = false;
                        result.detail = "mismatch between number of inputs and expect steps";
                        return result;
                    }
                    size_t i = 0;
                    for (JsonVariant e : expSteps) {
                        steps[i++].expect = e;
                    }
                } else if (!expect.isNull()) {
                    if (steps.size() != 1) {
                        result.ok = false;
                        result.detail = "mismatch between number of inputs and expect steps";
                        return result;
                    }
                    steps[0].expect = expect;
                }
            } else {
                // Legacy sequence form: [[port, value], ...] — one
                // pseudo-step, expectations accumulate over the whole case
                legacySequence = true;
                StepSpec step;
                for (JsonVariant e : inputs.as<JsonArray>()) {
                    JsonArray pair = e.as<JsonArray>();
                    const char *port = pair[0] | "";
                    // The io suites' clock directive: advance the virtual
                    // clock between steps (the Timer cases' pacing)
                    if (strcmp(port, "__wait") == 0) {
                        // The clock advances at send time: attach the wait
                        // to the next packet (the pairs form keeps the
                        // ordering)
                        pendingWaitMs += pair[1].as<long>();
                        continue;
                    }
                    pushInput(step, port, packetFromJson(pair[1], scratch, sizeof(scratch)));
                }
                step.expect = expect;
                steps.push_back(step);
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

        // Run the steps: each step's sends execute, then its expectations
        // evaluate against that step's packet window. The __io key asserts
        // the TestIO's recorded writes instead of packets.
        for (const StepSpec &step : steps) {
            const size_t windowBase = capture.records.size();
            for (const TimedSend &in : step.sends) {
                if (in.waitMs > 0) {
                    io.advanceTime(in.waitMs);
                }
                const MicroFlo::PortId port = network.inPortIndex(nodeId, in.port.c_str());
                if (port < 0) {
                    result.ok = false;
                    result.detail = "unknown input port " + in.port;
                    return result;
                }
                if (in.pkt.isVoid()) {
                    result.ok = false;
                    result.detail = "input value outside the value model on " + in.port;
                    return result;
                }
                if (network.sendMessageTo(nodeId, port, in.pkt) != MicroFlo::ErrorOk) {
                    result.ok = false;
                    result.detail = "input rejected on " + in.port;
                    return result;
                }
                network.runTick();
                network.runTick(); // flush sends from this activation
            }
            if (step.expect.isNull()) {
                continue;
            }
            evaluateStepExpect(step.expect, windowBase, legacySequence, capture, meta, io, result);
            if (!result.ok) {
                return result;
            }
        }
        return result;
    }

    std::vector<Recorded> packetsOn(const SendCapture &capture, MicroFlo::PortId port,
                                    size_t windowBase = 0) const
    {
        std::vector<Recorded> out;
        for (size_t i = windowBase; i < capture.records.size(); i++) {
            if (capture.records[i].port == port) {
                out.push_back(capture.records[i]);
            }
        }
        return out;
    }

    // The operator of an expectation object: the first key that is a known
    // operator (`path` is a modifier carried alongside and is skipped —
    // the native evaluator rejects it before operator lookup). Returns 0
    // when the object carries no known operator.
    static const char *expectOperator(JsonVariant exp)
    {
        static const char *const kOps[] = {
            "equals", "approx", "above", "below", "type", "contains",
            "haveKeys", "includeKeys", "noterror", "envelope"
        };
        for (JsonPair kv : exp.as<JsonObject>()) {
            const char *key = kv.key().c_str();
            if (strcmp(key, "path") == 0) {
                continue;
            }
            for (const char *op : kOps) {
                if (strcmp(key, op) == 0) {
                    return op;
                }
            }
        }
        return 0;
    }

    // The chai-compatible type names the reference runner's `type` operator
    // uses (arrays and null keep their names; the value model has no
    // date/regexp forms)
    static const char *typeNameOf(JsonVariant v)
    {
        if (v.isNull()) {
            return "null";
        }
        if (v.is<JsonArray>()) {
            return "array";
        }
        if (v.is<JsonObject>()) {
            return "object";
        }
        if (v.is<bool>()) {
            return "boolean";
        }
        if (v.is<double>() || v.is<int>()) {
            return "number";
        }
        return "string";
    }

    // Number check covering the integer and float spellings
    static bool isNum(JsonVariant v)
    {
        return v.is<double>() || v.is<int>();
    }

    // Actual keys in Object.keys order semantics: object keys, array
    // indices as strings, an empty list for scalars
    static void keysOf(JsonVariant v, std::vector<std::string> &out)
    {
        if (v.is<JsonObject>()) {
            for (JsonPair kv : v.as<JsonObject>()) {
                out.push_back(kv.key().c_str());
            }
        } else if (v.is<JsonArray>()) {
            char buf[16];
            const size_t n = v.as<JsonArray>().size();
            for (size_t i = 0; i < n; i++) {
                snprintf(buf, sizeof(buf), "%d", (int)i);
                out.push_back(buf);
            }
        }
    }

    // One predicate against a decoded payload. `expected` is the operator's
    // value from the suite (the envelope object for `envelope`, the epsilon
    // object for `approx`, the key list for haveKeys/includeKeys).
    void evaluatePredicate(const char *op, JsonVariant actual, JsonVariant expected,
                           const char *outName, CaseResult &result)
    {
        const auto failWith = [&](const std::string &detail) {
            result.ok = false;
            result.detail = std::string(outName) + ": " + detail;
        };
        if (strcmp(op, "equals") == 0) {
            if (!(actual == expected)) {
                std::string gotJson, wantJson;
                serializeJson(actual, gotJson);
                serializeJson(expected, wantJson);
                failWith("expected deep equality with " + wantJson + ", got " + gotJson);
            }
            return;
        }
        if (strcmp(op, "approx") == 0) {
            JsonVariant value = expected["value"];
            JsonVariant epsilon = expected["epsilon"];
            if (!isNum(value) || !isNum(epsilon)) {
                failWith("approx expects a numeric 'value' and non-negative 'epsilon'");
                return;
            }
            if (epsilon.as<double>() < 0) {
                failWith("approx expects a non-negative 'epsilon'");
                return;
            }
            if (!isNum(actual)) {
                failWith("expected a finite number");
                return;
            }
            if (fabs(actual.as<double>() - value.as<double>()) > epsilon.as<double>()) {
                failWith("value outside the approx window");
            }
            return;
        }
        if (strcmp(op, "above") == 0 || strcmp(op, "below") == 0) {
            if (!isNum(actual) || !isNum(expected)) {
                failWith(std::string(op) + " expects numbers");
                return;
            }
            const double a = actual.as<double>();
            const double e = expected.as<double>();
            const bool ok = strcmp(op, "above") == 0 ? a > e : a < e;
            if (!ok) {
                failWith("value outside the bound");
            }
            return;
        }
        if (strcmp(op, "type") == 0) {
            const char *got = typeNameOf(actual);
            if (strcmp(got, expected | "") != 0) {
                char buf[96];
                snprintf(buf, sizeof(buf), "expected type '%s', got '%s'", (const char *)(expected | ""), got);
                failWith(buf);
            }
            return;
        }
        if (strcmp(op, "contains") == 0) {
            const char *tn = typeNameOf(actual);
            if (strcmp(tn, "string") == 0) {
                const std::string hay = actual.as<std::string>();
                if (!expected.is<std::string>() || hay.find(expected.as<std::string>()) == std::string::npos) {
                    failWith("string does not contain the expected value");
                }
                return;
            }
            if (strcmp(tn, "array") == 0) {
                bool found = false;
                for (JsonVariant member : actual.as<JsonArray>()) {
                    if (member == expected) {
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    failWith("array does not contain the expected value");
                }
                return;
            }
            if (strcmp(tn, "object") == 0) {
                if (!expected.is<JsonObject>()) {
                    failWith("contains on an object expects an object");
                    return;
                }
                for (JsonPair kv : expected.as<JsonObject>()) {
                    if (!(actual[kv.key()] == kv.value())) {
                        failWith("object does not contain the expected value");
                        return;
                    }
                }
                return;
            }
            failWith("cannot check contains on " + std::string(tn));
            return;
        }
        if (strcmp(op, "haveKeys") == 0 || strcmp(op, "includeKeys") == 0) {
            if (!expected.is<JsonArray>()) {
                failWith(std::string(op) + " expects a key list");
                return;
            }
            std::vector<std::string> got;
            keysOf(actual, got);
            std::vector<std::string> want;
            for (JsonVariant e : expected.as<JsonArray>()) {
                want.push_back(e.as<std::string>());
            }
            if (strcmp(op, "haveKeys") == 0) {
                std::sort(got.begin(), got.end());
                std::sort(want.begin(), want.end());
                if (got != want) {
                    failWith("keys do not match");
                }
            } else {
                for (const std::string &key : want) {
                    if (std::find(got.begin(), got.end(), key) == got.end()) {
                        failWith("key list does not include '" + key + "'");
                        return;
                    }
                }
            }
            return;
        }
        failWith(std::string("unsupported operator '") + op + "'");
    }

    // One expectation object against a port's step window.
    void evaluateExpectationObject(JsonVariant exp, const std::vector<Recorded> &window,
                                   const char *outName, bool legacySequence,
                                   const Packet &gotPacket, CaseResult &result)
    {
        const auto failWith = [&](const std::string &detail) {
            result.ok = false;
            result.detail = std::string(outName) + ": " + detail;
        };
        if (!exp.is<JsonObject>()) {
            failWith("expectation must be an object");
            return;
        }
        if (!exp["path"].isNull()) {
            // JSONPath targeting is deliberately not in the native
            // evaluator (the shared suites do not use it); fail loudly
            failWith("the path operator is not supported by the native evaluator");
            return;
        }
        const char *op = expectOperator(exp);
        if (!op) {
            failWith("no known operator in expectation");
            return;
        }

        // Envelope expectations keep the binary-form check: the packet
        // must be the standard error envelope
        if (strcmp(op, "envelope") == 0) {
            if (window.size() != 1) {
                char buf[96];
                snprintf(buf, sizeof(buf), "expected one error envelope, got %d", (int)window.size());
                failWith(buf);
                return;
            }
            uint8_t gotCode = 0;
            char gotSource[MICROFLO_MAX_STR_BYTES + 1];
            char gotMessage[MICROFLO_MAX_STR_BYTES + 1];
            if (!Packet::errorEnvelope(window[0].pkt, gotCode, gotSource, sizeof(gotSource), gotMessage, sizeof(gotMessage))) {
                failWith("packet is not an error envelope");
                return;
            }
            const int code = exp["envelope"]["code"] | 0;
            const char *source = exp["envelope"]["source"] | "";
            if (gotCode != code || strcmp(gotSource, source) != 0) {
                char buf[160];
                snprintf(buf, sizeof(buf), "envelope code %d source %s, expected code %d source %s",
                         (int)gotCode, gotSource, code, source);
                failWith(buf);
            }
            return;
        }

        // noterror operates on the packet form (an error envelope is the
        // error-like value); every other predicate evaluates the payload
        if (strcmp(op, "noterror") == 0) {
            uint8_t code = 0;
            char source[MICROFLO_MAX_STR_BYTES + 1];
            char message[MICROFLO_MAX_STR_BYTES + 1];
            if (Packet::errorEnvelope(gotPacket, code, source, sizeof(source), message, sizeof(message))) {
                failWith("unexpected error envelope");
            }
            return;
        }

        if (strcmp(op, "equals") == 0 && legacySequence && exp["equals"].is<JsonArray>()) {
            // The legacy deviation: an array equals value is a packet
            // sequence on the port, matched in order across the window
            JsonArray seq = exp["equals"].as<JsonArray>();
            if (window.size() != seq.size()) {
                char buf[96];
                snprintf(buf, sizeof(buf), "expected %d packets, got %d", (int)seq.size(), (int)window.size());
                failWith(buf);
                return;
            }
            size_t i = 0;
            uint8_t scratch[MICROFLO_MAX_PACKET_BYTES * 2];
            for (JsonVariant e : seq) {
                const Packet expected = packetFromJson(e, scratch, sizeof(scratch));
                if (!packetMatches(window[i].pkt, expected)) {
                    char buf[96];
                    snprintf(buf, sizeof(buf), "packet %d mismatch", (int)i);
                    failWith(buf);
                    return;
                }
                i++;
            }
            return;
        }

        // Data predicates apply to the same packet: the last one received
        // in the window (the reference runner keeps the last received
        // value per port)
        if (window.empty()) {
            failWith("no data received");
            return;
        }
        JsonDocument payload;
        if (!packetPayloadJson(window.back().pkt, payload)) {
            failWith("packet payload not evaluable");
            return;
        }
        evaluatePredicate(op, payload.as<JsonVariant>(), exp[op], outName, result);
    }

    // One port's expectation against its step window. Shapes:
    // - []: silence — the port must have received no packets in the window
    // - an object: one expectation (single operator, optional path)
    // - a non-empty array of expectation objects: the AND list — every
    //   expectation applies to the same packet (the last received in the
    //   window, per the reference runner)
    void evaluateExpectationList(JsonVariant exp, const std::vector<Recorded> &window,
                                 const char *outName, bool legacySequence,
                                 const Packet &gotPacket, CaseResult &result)
    {
        const auto failWith = [&](const std::string &detail) {
            result.ok = false;
            result.detail = std::string(outName) + ": " + detail;
        };
        if (exp.is<JsonArray>() && exp.as<JsonArray>().size() == 0) {
            if (!window.empty()) {
                char buf[64];
                snprintf(buf, sizeof(buf), "expected no packets, got %d", (int)window.size());
                failWith(buf);
            }
            return;
        }
        if (exp.is<JsonArray>()) {
            for (JsonVariant e : exp.as<JsonArray>()) {
                if (!e.is<JsonObject>()) {
                    failWith("expectation list entries must be objects");
                    return;
                }
                evaluateExpectationObject(e, window, outName, legacySequence, gotPacket, result);
                if (!result.ok) {
                    return;
                }
            }
            return;
        }
        evaluateExpectationObject(exp, window, outName, legacySequence, gotPacket, result);
    }

    // One step's expectations against that step's packet window. Also
    // applies the reference runner's error-port rule: a data packet on a
    // port named 'error' fails the case unless the step expects data on
    // it. The __io key asserts the TestIO's recorded writes.
    void evaluateStepExpect(JsonVariant expStep, size_t windowBase, bool legacySequence,
                            const SendCapture &capture, const MicroFlo::ComponentMeta *meta,
                            const TestIO &io, CaseResult &result)
    {
        if (!expStep.is<JsonObject>()) {
            result.ok = false;
            result.detail = "expect step must be an object";
            return;
        }
        // The error-port rule runs before the port loop so an unexpected
        // error envelope fails regardless of what the step asserts
        MicroFlo::PortId errorPort = (MicroFlo::PortId)-1;
        for (int o = 0; o < meta->outPortCount; o++) {
            if (strcmp(meta->ports[meta->inPortCount + o].name, "error") == 0) {
                errorPort = (MicroFlo::PortId)o;
                break;
            }
        }
        bool errorExpected = !expStep["error"].isNull();
        if (errorPort >= 0 && !errorExpected) {
            for (size_t i = windowBase; i < capture.records.size(); i++) {
                if (capture.records[i].port == errorPort) {
                    result.ok = false;
                    result.detail = "unexpected error packet on port 'error'";
                    return;
                }
            }
        }

        for (JsonPair kv : expStep.as<JsonObject>()) {
            const char *outName = kv.key().c_str();
            if (strcmp(outName, "__io") == 0) {
                evaluateIoExpectation(kv.value(), io, result);
                if (!result.ok) {
                    return;
                }
                continue;
            }
            MicroFlo::PortId outPort = (MicroFlo::PortId)-1;
            for (int o = 0; o < meta->outPortCount; o++) {
                if (strcmp(meta->ports[meta->inPortCount + o].name, outName) == 0) {
                    outPort = (MicroFlo::PortId)o;
                    break;
                }
            }
            if (outPort < 0) {
                result.ok = false;
                result.detail = std::string("unknown expected port ") + outName;
                return;
            }
            const std::vector<Recorded> window = packetsOn(capture, outPort, windowBase);
            // The packet the AND list and the single-object form bind to:
            // the last one received in the window
            const Packet lastPacket = window.empty() ? Packet() : window.back().pkt;
            evaluateExpectationList(kv.value(), window, outName, legacySequence, lastPacket, result);
            if (!result.ok) {
                return;
            }
        }
    }

public:
    // The component under test for the current suite (suite-level "component")
    // The suite-level component name; owned here (a suite file's JSON
    // document dies with its scope, so a pointer into it would dangle)
    void setSuiteComponent(const char *name) { suiteComponent_ = name ? name : ""; }
    const char *currentComponent() const { return suiteComponent_.c_str(); }
private:
    std::string suiteComponent_;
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
