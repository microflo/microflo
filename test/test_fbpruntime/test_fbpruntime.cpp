/*
 * FBP Protocol 2.0 runtime tests for MicroFlo 2.0.
 *
 * Exercises the opcode surface over a loopback transport (doc/modernization.md
 * §7): handshake, CRDT sync + ops with rebuild semantics, ephemeral fixture
 * planes, packet injection, run control, registry and telemetry. Wire shapes
 * follow the FBP 2.0 spec (flat positional MsgPack arrays).
 */

#include <unity.h>

#include "fbpruntime/Runtime.hpp"
#include "fbpruntime/GraphModel.hpp"
#include "components/components.hpp"
#include "microflo/io.hpp"
#include "microflo/msgpack.hpp"
#include <string.h>
#include <stdio.h>
#include <stdio.h>
#include <stdio.h>
#include <memory>

void setUp(void) {}
void tearDown(void) {}

namespace {

// Loopback transport: records everything the runtime sends
class LoopbackTransport : public MicroFlo::Runtime::FbpTransport {
public:
    struct Sent {
        uintptr_t peer;
        bool isResource;
        char resourceHash[80];
        uint8_t data[MICROFLO_MAX_FRAME_BYTES];
        size_t len;
    };
    Sent sent[32];
    int count = 0;

    virtual void sendFrame(uintptr_t peer, const uint8_t *data, size_t len) {
        if (count < 32 && len <= sizeof(sent[0].data)) {
            Sent &s = sent[count++];
            s.peer = peer;
            s.isResource = false;
            s.resourceHash[0] = '\0';
            memcpy(s.data, data, len);
            s.len = len;
        }
    }
    virtual void sendResource(uintptr_t peer, const char *hash, const uint8_t *data, size_t len) {
        if (count < 32 && len <= sizeof(sent[0].data)) {
            Sent &s = sent[count++];
            s.peer = peer;
            s.isResource = true;
            strncpy(s.resourceHash, hash, sizeof(s.resourceHash) - 1);
            s.resourceHash[sizeof(s.resourceHash) - 1] = '\0';
            memcpy(s.data, data, len);
            s.len = len;
        }
    }
    void reset() { count = 0; }
    const Sent *last() const { return count > 0 ? &sent[count - 1] : 0; }

    // Frame decode helper: [opcode, ...] flat array walk
    static bool decode(const Sent &s, MsgPack::Reader &r) {
        r = MsgPack::Reader(s.data, s.len);
        return r.peek() == MsgPack::Type::Int;
    }
    static MsgPack::Reader decode(const Sent &s) {
        MsgPack::Reader r(s.data, s.len);
        size_t arity = 0;
        r.readArrayHeader(arity);
        return r;
    }
};

struct TestHarness {
    NullIO io;
    const std::unique_ptr<FixedMessageQueue> queue{new FixedMessageQueue()};
    ComponentRegistry registry;
    LoopbackTransport transport;
    MicroFlo::Runtime::PermissiveCapabilityEvaluator caps;
    MicroFlo::Runtime::FbpRuntime *runtime = 0;

    TestHarness() {
        TEST_ASSERT_TRUE(registerPureComponents(registry));
        runtime = new MicroFlo::Runtime::FbpRuntime(&io, *queue.get(), registry, transport, caps);
        runtime->setNodeName("test-node");
    }
    ~TestHarness() {
        delete runtime;
    }

    void connect(uintptr_t peerId) {
        MicroFlo::Runtime::PeerIdentity id;
        memset(id.hash, (int)peerId, sizeof(id.hash));
        runtime->onLinkEstablished(peerId, id);
    }

    // Sends a frame built with a writer lambda
    template <typename BUILD>
    void send(uintptr_t peer, BUILD build) {
        uint8_t buf[512];
        MsgPack::Writer w(buf, sizeof(buf));
        TEST_ASSERT_TRUE(build(w));
        runtime->onFrame(peer, buf, w.size());
    }

    // The last frame's opcode
    int lastOpcode() {
        if (transport.count == 0) return -1;
        MsgPack::Reader r = LoopbackTransport::decode(transport.sent[transport.count - 1]);
        int32_t op = -1;
        r.readInt(op);
        return (int)op;
    }
};

// Builds [0x14, plane, client, clock, op, entity, payload]
bool buildUpdate(MsgPack::Writer &w, const char *plane, const char *client,
                 int clock, int opType, const char *entity)
{
    w.putArrayHeader(7);
    w.putInt(0x14);
    if (plane) { w.putStr(plane, strlen(plane)); } else { w.putNil(); }
    w.putStr(client, strlen(client));
    w.putInt(clock);
    w.putInt(opType);
    if (entity) { w.putStr(entity, strlen(entity)); } else { w.putNil(); }
    return true;
}

} // namespace

// A graph with an exported inport: shared by the stream tests. The runtime
// has already synced (handshake done) when this runs.
static void buildCountGraphWithExport(TestHarness &h, const char *plane,
                                      const char *publicName)
{
    h.send(1, [&](MsgPack::Writer &w) {
        TEST_ASSERT_TRUE(buildUpdate(w, plane, "cli", 1, 0x01, "count"));
        w.putMapHeader(1);
        w.putStr("component", 9);
        w.putStr("math/Count", 10);
        return w.ok();
    });
    h.send(1, [&](MsgPack::Writer &w) {
        TEST_ASSERT_TRUE(buildUpdate(w, plane, "cli", 2, 0x06, "x1"));
        w.putMapHeader(3);
        w.putStr("direction", 9);
        w.putStr("in", 2);
        w.putStr("public", 6);
        w.putStr(publicName, strlen(publicName));
        w.putStr("internal", 8);
        w.putMapHeader(2);
        w.putStr("node", 4);
        w.putStr("count", 5);
        w.putStr("port", 4);
        w.putStr("inc", 3);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0, h.transport.count); // no rejections
}

// The 0x49/0x4A client streams: open/eot bookkeeping with the reference's
// rejection semantics (the remote fbp-spec runner's case flow requires
// this surface)
void testClientStreams(void) {
    TestHarness h;
    h.connect(1);
    // Sync first: the CRDT ops need the runtime's clock (the sync reply
    // initializes the epoch)
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(4);
        w.putInt(0x10);
        w.putNil();
        w.putStr("0000", 4);
        w.putMapHeader(0);
        return w.ok();
    });
    TEST_ASSERT_TRUE(h.transport.count >= 1);
    h.transport.reset();
    buildCountGraphWithExport(h, 0, "kick");

    // 1. EOT without an open stream: INVALID_STATE
    h.transport.reset();
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(3);
        w.putInt(0x4A);
        w.putNil();
        w.putStr("kick", 4);
        return w.ok();
    });
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[0]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x17, v);
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x4A, v);
    }

    // 2. Open a stream: no reply frame on success
    h.transport.reset();
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(3);
        w.putInt(0x49);
        w.putNil();
        w.putStr("kick", 4);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0, h.transport.count);

    // 2. Double-open: INVALID_STATE
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(3);
        w.putInt(0x49);
        w.putNil();
        w.putStr("kick", 4);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(1, h.transport.count);
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[0]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x17, v);
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x49, v);
        TEST_ASSERT_TRUE(r.skip()); // plane
        // detail map {reason, message?}
        TEST_ASSERT_EQUAL(MsgPack::Type::Map, r.peek());
        size_t pairs = 0;
        TEST_ASSERT_TRUE(r.readMapHeader(pairs));
        int reason = -1;
        for (size_t i = 0; i < pairs; i++) {
            const char *k = 0;
            size_t klen = 0;
            TEST_ASSERT_TRUE(r.readStr(k, klen));
            if (klen == 6 && strncmp(k, "reason", klen) == 0) {
                TEST_ASSERT_TRUE(r.readInt(v));
                reason = v;
            } else {
                TEST_ASSERT_TRUE(r.skip());
            }
        }
        TEST_ASSERT_EQUAL_INT(0x0A, reason);
    }

    // 4. Packets still flow into the open-stream port (0x47)
    h.transport.reset();
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(4);
        w.putInt(0x47);
        w.putNil();
        w.putStr("kick", 4);
        w.putInt(7);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0, h.transport.count);

    // 5. Unknown export: UNKNOWN_TARGET
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(3);
        w.putInt(0x49);
        w.putNil();
        w.putStr("nosuch", 6);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(1, h.transport.count);
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[0]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x17, v);
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x49, v);
        TEST_ASSERT_TRUE(r.skip()); // plane
        TEST_ASSERT_EQUAL(MsgPack::Type::Map, r.peek());
    }

    // 6. Close the stream: no reply. Reopening succeeds again
    h.transport.reset();
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(3);
        w.putInt(0x4A);
        w.putNil();
        w.putStr("kick", 4);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0, h.transport.count);
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(3);
        w.putInt(0x49);
        w.putNil();
        w.putStr("kick", 4);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0, h.transport.count);

    // 7. Plane drop clears the plane's streams: reopen the same plane id
    //    after a drop and the open succeeds (no stale INVALID_STATE)
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(4);
        w.putInt(0x10);
        w.putStr("fix1", 4);
        w.putStr("unknown", 7);
        w.putMapHeader(0);
        return w.ok();
    });
    TEST_ASSERT_TRUE(h.transport.count >= 1);
    h.transport.reset();
    buildCountGraphWithExport(h, "fix1", "kick");
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(3);
        w.putInt(0x49);
        w.putStr("fix1", 4);
        w.putStr("kick", 4);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0, h.transport.count);
    // Drop the plane: streams for it are cleared
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(2);
        w.putInt(0x15);
        w.putStr("fix1", 4);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(1, h.transport.count); // the 0x15 ack
    // Re-sync the same plane id and reopen: succeeds (the stale entry is gone)
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(4);
        w.putInt(0x10);
        w.putStr("fix1", 4);
        w.putStr("unknown", 7);
        w.putMapHeader(0);
        return w.ok();
    });
    h.transport.reset();
    buildCountGraphWithExport(h, "fix1", "kick");
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(3);
        w.putInt(0x49);
        w.putStr("fix1", 4);
        w.putStr("kick", 4);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0, h.transport.count);
}

// --- subgraph planes ---------------------------------------------------------

const char *const ADDCONST_DEF =
    "{"
    "\"processes\": {\"add\": {\"component\": \"math/Add\"}},"
    "\"connections\": [],"
    "\"inports\": {"
    "  \"a\": {\"process\": \"add\", \"port\": \"a\"},"
    "  \"b\": {\"process\": \"add\", \"port\": \"b\"}"
    "},"
    "\"outports\": {"
    "  \"sum\": {\"process\": \"add\", \"port\": \"out\"}"
    "}"
    "}";

// Reads [0x17, cmd, plane_id, {reason: N}] and returns the rejection reason
int rejectionReason(const LoopbackTransport::Sent &s, int *rejectedCmd = 0) {
    MsgPack::Reader r = LoopbackTransport::decode(s);
    int32_t v = 0;
    r.readInt(v);
    if (v != 0x17) {
        return -1;
    }
    r.readInt(v);
    if (rejectedCmd) {
        *rejectedCmd = (int)v;
    }
    r.skip(); // plane id
    size_t pairs = 0;
    r.readMapHeader(pairs);
    const char *k = 0;
    size_t klen = 0;
    r.readStr(k, klen);
    r.readInt(v);
    return (int)v;
}

void testSubgraphPlaneRegistration(void) {
    TestHarness h;
    Packet err;
    TEST_ASSERT_TRUE(registerSubgraph(h.registry, "subgraph/AddConst", "", ADDCONST_DEF, strlen(ADDCONST_DEF), err));
    const char *graph = "{\"processes\": {\"inst\": {\"component\": \"subgraph/AddConst\"}}}";
    TEST_ASSERT_TRUE(h.runtime->loadMainGraph(graph, strlen(graph)));

    // The instance is registered as a plane at build: deterministic id, tree
    // position, and the component it resolves to in the catalog
    TEST_ASSERT_EQUAL_INT(1, h.runtime->subgraphPlaneCount());
    TEST_ASSERT_EQUAL_STRING("sg/main/inst", h.runtime->subgraphPlaneId(0));
    TEST_ASSERT_EQUAL_STRING("main", h.runtime->subgraphPlaneParent(0));
    TEST_ASSERT_EQUAL_STRING("inst", h.runtime->subgraphPlaneNode(0));
    TEST_ASSERT_EQUAL_STRING("subgraph/AddConst", h.runtime->subgraphPlaneComponent(0));

    // The plane tree follows the component's presence: tombstone drops it,
    // re-insert mints it again
    h.connect(1);
    h.send(1, [&](MsgPack::Writer &w) {
        TEST_ASSERT_TRUE(buildUpdate(w, 0, "cli", 1, 0x04, "inst"));
        w.putMapHeader(0);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0, h.runtime->subgraphPlaneCount());
    h.send(1, [&](MsgPack::Writer &w) {
        TEST_ASSERT_TRUE(buildUpdate(w, 0, "cli", 2, 0x01, "inst"));
        w.putMapHeader(1);
        w.putStr("component", 9);
        w.putStr("subgraph/AddConst", 17);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(1, h.runtime->subgraphPlaneCount());
    TEST_ASSERT_EQUAL_STRING("sg/main/inst", h.runtime->subgraphPlaneId(0));
}

void testSubgraphPlaneCommandGuards(void) {
    TestHarness h;
    Packet err;
    TEST_ASSERT_TRUE(registerSubgraph(h.registry, "subgraph/AddConst", "", ADDCONST_DEF, strlen(ADDCONST_DEF), err));
    const char *graph = "{\"processes\": {\"inst\": {\"component\": \"subgraph/AddConst\"}}}";
    TEST_ASSERT_TRUE(h.runtime->loadMainGraph(graph, strlen(graph)));
    h.connect(1);
    const char *planeId = "sg/main/inst";

    // 0x14 ops: subgraph definitions are runtime-owned, not editable
    h.transport.reset();
    h.send(1, [&](MsgPack::Writer &w) {
        TEST_ASSERT_TRUE(buildUpdate(w, planeId, "cli", 1, 0x01, "n1"));
        w.putMapHeader(1);
        w.putStr("component", 9);
        w.putStr("math/Add", 8);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0x05, rejectionReason(h.transport.sent[h.transport.count - 1]));

    // 0x10 sync: served read-only. A stale epoch answers 0x12 naming the
    // plane (the baseline rides the regular resource path, not a sentinel)
    h.transport.reset();
    h.send(1, [&](MsgPack::Writer &w) {
        w.putArrayHeader(4);
        w.putInt(0x10);
        w.putStr(planeId, strlen(planeId));
        w.putStr("unknown", 7);
        w.putMapHeader(0);
        return w.ok();
    });
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[0]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x12, v);
        const char *str = 0;
        size_t len = 0;
        TEST_ASSERT_TRUE(r.readStr(str, len));
        TEST_ASSERT_EQUAL_MEMORY(planeId, str, strlen(planeId));
    }

    // 0x15 drop: subgraph planes follow the graph, never a lifecycle command
    h.transport.reset();
    h.send(1, [&](MsgPack::Writer &w) {
        w.putArrayHeader(2);
        w.putInt(0x15);
        w.putStr(planeId, strlen(planeId));
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0x0a, rejectionReason(h.transport.sent[h.transport.count - 1]));

    // 0x40 run control: lifecycle follows the parent (§5)
    h.transport.reset();
    h.send(1, [&](MsgPack::Writer &w) {
        w.putArrayHeader(3);
        w.putInt(0x40);
        w.putInt(0x04); // Start
        w.putStr(planeId, strlen(planeId));
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0x05, rejectionReason(h.transport.sent[h.transport.count - 1]));

    // 0x47 injection into a subgraph plane: remote-subgraph packets are a
    // deliberate protocol omission (§12)
    h.transport.reset();
    h.send(1, [&](MsgPack::Writer &w) {
        w.putArrayHeader(4);
        w.putInt(0x47);
        w.putStr(planeId, strlen(planeId));
        w.putStr("a", 1);
        w.putInt(1);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0x05, rejectionReason(h.transport.sent[h.transport.count - 1]));

    // 0x49 streams: the omission covers the stream surface too
    h.transport.reset();
    h.send(1, [&](MsgPack::Writer &w) {
        w.putArrayHeader(3);
        w.putInt(0x49);
        w.putStr(planeId, strlen(planeId));
        w.putStr("a", 1);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0x05, rejectionReason(h.transport.sent[h.transport.count - 1]));

    // Unknown sg/ ids answer UNSUPPORTED (runtime-minted namespace)
    h.transport.reset();
    h.send(1, [&](MsgPack::Writer &w) {
        w.putArrayHeader(2);
        w.putInt(0x15);
        w.putStr("sg/main/ghost", 13);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0x05, rejectionReason(h.transport.sent[h.transport.count - 1]));

    // And the plane still exists for the guarded id
    TEST_ASSERT_EQUAL_INT(1, h.runtime->subgraphPlaneCount());
}

void testSubgraphDescendantsDropWithEphemeral(void) {
    TestHarness h;
    Packet err;
    TEST_ASSERT_TRUE(registerSubgraph(h.registry, "subgraph/AddConst", "", ADDCONST_DEF, strlen(ADDCONST_DEF), err));
    h.connect(1);

    // Materialize a fixture plane and put a subgraph instance in it
    h.send(1, [&](MsgPack::Writer &w) {
        w.putArrayHeader(4);
        w.putInt(0x10);
        w.putStr("fix1", 4);
        w.putStr("unknown", 7);
        w.putMapHeader(0);
        return w.ok();
    });
    h.transport.reset();
    h.send(1, [&](MsgPack::Writer &w) {
        TEST_ASSERT_TRUE(buildUpdate(w, "fix1", "cli", 1, 0x01, "inst"));
        w.putMapHeader(1);
        w.putStr("component", 9);
        w.putStr("subgraph/AddConst", 17);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(1, h.runtime->subgraphPlaneCount());
    TEST_ASSERT_EQUAL_STRING("sg/fix1/inst", h.runtime->subgraphPlaneId(0));
    TEST_ASSERT_EQUAL_STRING("fix1", h.runtime->subgraphPlaneParent(0));

    // Dropping the ephemeral plane removes its subgraph descendants (§5)
    h.transport.reset();
    h.send(1, [&](MsgPack::Writer &w) {
        w.putArrayHeader(2);
        w.putInt(0x15);
        w.putStr("fix1", 4);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(1, h.transport.count); // the 0x15 ack
    TEST_ASSERT_EQUAL_INT(0, h.runtime->subgraphPlaneCount());
}

// Walks every flowtrace chunk, invoking the callback per DATA event with
// (planeId, srcNode, srcPort, tgtNode, tgtPort, value)
template <typename FN>
static void forEachDataEvent(TestHarness &h, FN fn) {
    for (int i = 0; i < h.transport.count; i++) {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[i]);
        int32_t op = -1;
        r.readInt(op);
        if (op != 0x32) continue;
        { int32_t unused = 0; r.readInt(unused); } // sub id
        const char *str = 0;
        size_t len = 0;
        char planeId[MICROFLO_MAX_NODE_NAME + 1] = { 0 };
        bool hasPlane = false;
        if (r.peek() == MsgPack::Type::Str) {
            TEST_ASSERT_TRUE(r.readStr(str, len));
            memcpy(planeId, str, len);
            hasPlane = true;
        } else {
            TEST_ASSERT_TRUE(r.readNil());
        }
        (void)hasPlane;
        { int32_t unused = 0; r.readInt(unused); } // timestamp
        size_t events = 0;
        TEST_ASSERT_TRUE(r.readArrayHeader(events));
        for (size_t e = 0; e < events; e++) {
            size_t fields = 0;
            TEST_ASSERT_TRUE(r.readArrayHeader(fields));
            int32_t delta = 0, type = 0;
            TEST_ASSERT_TRUE(r.readInt(delta));
            TEST_ASSERT_TRUE(r.readInt(type));
            if (type != 0x01) {
                r.skip();
                continue;
            }
            size_t env = 0;
            TEST_ASSERT_TRUE(r.readArrayHeader(env));
            TEST_ASSERT_EQUAL_UINT32(3, env);
            char srcNode[MICROFLO_MAX_NODE_NAME + 1] = { 0 };
            char srcPort[MICROFLO_MAX_PORT_NAME + 1] = { 0 };
            char tgtNode[MICROFLO_MAX_NODE_NAME + 1] = { 0 };
            char tgtPort[MICROFLO_MAX_PORT_NAME + 1] = { 0 };
            size_t ref = 0;
            TEST_ASSERT_TRUE(r.readArrayHeader(ref));
            TEST_ASSERT_TRUE(r.readStr(str, len));
            memcpy(srcNode, str, len);
            TEST_ASSERT_TRUE(r.readStr(str, len));
            memcpy(srcPort, str, len);
            if (r.peek() == MsgPack::Type::Nil) {
                TEST_ASSERT_TRUE(r.readNil());
            } else {
                TEST_ASSERT_TRUE(r.readArrayHeader(ref));
                TEST_ASSERT_TRUE(r.readStr(str, len));
                memcpy(tgtNode, str, len);
                TEST_ASSERT_TRUE(r.readStr(str, len));
                memcpy(tgtPort, str, len);
            }
            fn(planeId, srcNode, srcPort, tgtNode, tgtPort);
        }
    }
}

void testSubgraphCatalogKind(void) {
    TestHarness h;
    Packet err;
    TEST_ASSERT_TRUE(registerSubgraph(h.registry, "subgraph/AddConst", "", ADDCONST_DEF, strlen(ADDCONST_DEF), err));
    h.connect(1);

    // The detail reply reports the subgraph kind with its interface ports
    h.transport.reset();
    h.send(1, [&](MsgPack::Writer &w) {
        w.putArrayHeader(2);
        w.putInt(0x23);
        w.putArrayHeader(1);
        w.putStr("subgraph/AddConst", 17);
        return w.ok();
    });
    bool sawKind = false;
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[0]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x24, v);
        size_t pairs = 0;
        TEST_ASSERT_TRUE(r.readMapHeader(pairs));
        TEST_ASSERT_EQUAL_UINT32(1, pairs);
        const char *str = 0;
        size_t len = 0;
        TEST_ASSERT_TRUE(r.readStr(str, len));
        TEST_ASSERT_EQUAL_MEMORY("subgraph/AddConst", str, 17);
        TEST_ASSERT_TRUE(r.readMapHeader(pairs));
        for (size_t f = 0; f < pairs; f++) {
            TEST_ASSERT_TRUE(r.readStr(str, len));
            if (len == 4 && memcmp(str, "type", 4) == 0) {
                TEST_ASSERT_TRUE(r.readStr(str, len));
                TEST_ASSERT_EQUAL_MEMORY("subgraph", str, 8);
                sawKind = true;
            } else if (len == 2 && memcmp(str, "in", 2) == 0) {
                size_t ports = 0;
                TEST_ASSERT_TRUE(r.readArrayHeader(ports));
                TEST_ASSERT_EQUAL_UINT32(2, ports);
                for (size_t p = 0; p < ports; p++) r.skip();
            } else if (len == 3 && memcmp(str, "out", 3) == 0) {
                size_t ports = 0;
                TEST_ASSERT_TRUE(r.readArrayHeader(ports));
                TEST_ASSERT_EQUAL_UINT32(1, ports);
                for (size_t p = 0; p < ports; p++) r.skip();
            } else {
                r.skip();
            }
        }
    }
    TEST_ASSERT_TRUE(sawKind);

    // Elementary components stay elementary
    h.transport.reset();
    h.send(1, [&](MsgPack::Writer &w) {
        w.putArrayHeader(2);
        w.putInt(0x23);
        w.putArrayHeader(1);
        w.putStr("math/Add", 8);
        return w.ok();
    });
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[0]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x24, v);
        size_t pairs = 0;
        TEST_ASSERT_TRUE(r.readMapHeader(pairs));
        const char *str = 0;
        size_t len = 0;
        TEST_ASSERT_TRUE(r.readStr(str, len));
        TEST_ASSERT_EQUAL_MEMORY("math/Add", str, 8);
        TEST_ASSERT_TRUE(r.readMapHeader(pairs));
        TEST_ASSERT_TRUE(r.readStr(str, len)); // "type"
        TEST_ASSERT_TRUE(r.readStr(str, len));
        TEST_ASSERT_EQUAL_MEMORY("elementary", str, 10);
    }
}

void testSubgraphPlaneListing(void) {
    TestHarness h;
    Packet err;
    TEST_ASSERT_TRUE(registerSubgraph(h.registry, "subgraph/AddConst", "", ADDCONST_DEF, strlen(ADDCONST_DEF), err));
    const char *graph = "{\"processes\": {\"inst\": {\"component\": \"subgraph/AddConst\"}}}";
    TEST_ASSERT_TRUE(h.runtime->loadMainGraph(graph, strlen(graph)));
    h.connect(1);

    h.transport.reset();
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(1);
        w.putInt(0x16);
        return w.ok();
    });
    // [0x16, [[plane_id, kind, parent_plane, node_id, component, name], ...]]
    bool sawMain = false;
    bool sawSubgraph = false;
    MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[0]);
    int32_t v = 0;
    r.readInt(v);
    TEST_ASSERT_EQUAL_INT32(0x16, v);
    size_t planes = 0;
    TEST_ASSERT_TRUE(r.readArrayHeader(planes));
    TEST_ASSERT_EQUAL_UINT32(2, planes); // main + the instance
    for (size_t p = 0; p < planes; p++) {
        size_t fields = 0;
        TEST_ASSERT_TRUE(r.readArrayHeader(fields));
        TEST_ASSERT_EQUAL_UINT32(6, fields);
        const char *str = 0;
        size_t len = 0;
        char id[MICROFLO_MAX_NODE_NAME + 1] = { 0 };
        if (r.peek() == MsgPack::Type::Str) {
            TEST_ASSERT_TRUE(r.readStr(str, len));
            memcpy(id, str, len);
        } else {
            TEST_ASSERT_TRUE(r.readNil());
        }
        char kind[16] = { 0 };
        TEST_ASSERT_TRUE(r.readStr(str, len));
        memcpy(kind, str, len);
        if (strcmp(kind, "main") == 0) {
            sawMain = true;
            TEST_ASSERT_TRUE(r.readNil()); // parent
            TEST_ASSERT_TRUE(r.readNil()); // node id
            TEST_ASSERT_TRUE(r.readNil()); // component
            TEST_ASSERT_TRUE(r.readNil()); // name
        } else {
            TEST_ASSERT_EQUAL_MEMORY("subgraph", kind, 8);
            TEST_ASSERT_EQUAL_MEMORY("sg/main/inst", id, 11);
            sawSubgraph = true;
            TEST_ASSERT_TRUE(r.readStr(str, len));
            TEST_ASSERT_EQUAL_MEMORY("main", str, 4); // parent plane
            TEST_ASSERT_TRUE(r.readStr(str, len));
            TEST_ASSERT_EQUAL_MEMORY("inst", str, 4); // node id
            TEST_ASSERT_TRUE(r.readStr(str, len));
            TEST_ASSERT_EQUAL_MEMORY("subgraph/AddConst", str, 16); // component
            TEST_ASSERT_TRUE(r.readNil()); // name
        }
    }
    TEST_ASSERT_TRUE(sawMain && sawSubgraph);
}

void testSubgraphTelemetryAttribution(void) {
    TestHarness h;
    Packet err;
    TEST_ASSERT_TRUE(registerSubgraph(h.registry, "subgraph/AddConst", "", ADDCONST_DEF, strlen(ADDCONST_DEF), err));
    // Instance feeding a flow/Once: the boundary edge lives in the main
    // plane's model, the add's emission in the subgraph plane's
    const char *graph =
        "{"
        "\"processes\": {"
        "  \"inst\": {\"component\": \"subgraph/AddConst\"},"
        "  \"out\": {\"component\": \"flow/Once\"}"
        "},"
        "\"connections\": ["
        "  {\"src\": {\"process\": \"inst\", \"port\": \"sum\"},"
        "   \"tgt\": {\"process\": \"out\", \"port\": \"in\"}}"
        "],"
        "\"inports\": {"
        "  \"kick\": {\"process\": \"inst\", \"port\": \"a\"},"
        "  \"b\": {\"process\": \"inst\", \"port\": \"b\"}"
        "}"
        "}";
    TEST_ASSERT_TRUE(h.runtime->loadMainGraph(graph, strlen(graph)));
    TEST_ASSERT_EQUAL_INT(1, h.runtime->subgraphPlaneCount());
    h.connect(1);

    // Sync (stale), subscribe, start
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(4);
        w.putInt(0x10);
        w.putNil();
        w.putStr("unknown", 7);
        w.putMapHeader(1);
        w.putStr("cli", 3);
        w.putInt(1);
        return w.ok();
    });
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(5);
        w.putInt(0x30);
        w.putInt(1);
        w.putNil();
        w.putNil();
        w.putInt(0);
        return w.ok();
    });
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(3);
        w.putInt(0x40);
        w.putInt(0x04); // Start
        w.putNil();
        return w.ok();
    });

    // IIP through the instance boundary: 3 rides into the child's latch b.
    // (IIPs landed at load. Inject the trigger instead via 0x47 with an int
    // payload of 4 on the instance's "a" trigger port)
    h.transport.reset();
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(4);
        w.putInt(0x47);
        w.putNil();
        w.putStr("kick", 4);
        w.putInt(4);
        return w.ok();
    });
    h.runtime->poll();
    h.runtime->poll();
    h.runtime->poll();

    // The add's emission is attributed to the subgraph plane (nil target:
    // the def's outport crosses the boundary, it has no internal edges)
    bool sawSubgraphEvent = false;
    bool sawBoundaryEvent = false;
    int boundaryEvents = 0;
    forEachDataEvent(h, [&](const char *planeId, const char *srcNode, const char *srcPort,
                            const char *tgtNode, const char *tgtPort) {
        if (strcmp(planeId, "sg/main/inst") == 0
                && strcmp(srcNode, "add") == 0 && strcmp(srcPort, "out") == 0
                && tgtNode[0] == '\0') {
            sawSubgraphEvent = true;
        }
        if (planeId[0] == '\0'
                && strcmp(srcNode, "inst") == 0 && strcmp(srcPort, "sum") == 0
                && strcmp(tgtNode, "out") == 0 && strcmp(tgtPort, "in") == 0) {
            sawBoundaryEvent = true;
            boundaryEvents++;
        }
    });
    TEST_ASSERT_TRUE(sawSubgraphEvent);
    TEST_ASSERT_TRUE(sawBoundaryEvent);
    TEST_ASSERT_EQUAL_INT(1, boundaryEvents);
}

void testHandshakeOnLinkEstablished(void) {
    TestHarness h;
    h.connect(1);

    TEST_ASSERT_TRUE(h.transport.count >= 1);
    const LoopbackTransport::Sent &s = h.transport.sent[0];
    MsgPack::Reader r = LoopbackTransport::decode(s);
    int32_t v = 0;
    TEST_ASSERT_TRUE(r.readInt(v));
    TEST_ASSERT_EQUAL_INT32(0x02, v);           // opcode
    TEST_ASSERT_TRUE(r.readInt(v));
    TEST_ASSERT_EQUAL_INT32(2, v);              // PROTOCOL_VERSION
    TEST_ASSERT_TRUE(r.readInt(v));
    TEST_ASSERT_EQUAL_INT32(0xFF, v);           // granted (permissive)
    TEST_ASSERT_TRUE(r.readInt(v));
    TEST_ASSERT_EQUAL_INT32(0x00, v);           // limitation: full access
    // runtime_metadata map: type/label/version/planes/value_model/source
    TEST_ASSERT_EQUAL(MsgPack::Type::Map, r.peek());
    size_t pairs = 0;
    TEST_ASSERT_TRUE(r.readMapHeader(pairs));
    TEST_ASSERT_EQUAL_UINT32(6, pairs);
    const char *k = 0;
    size_t klen = 0;
    TEST_ASSERT_TRUE(r.readStr(k, klen));
    TEST_ASSERT_EQUAL_MEMORY("type", k, 4);
    const char *val = 0;
    size_t vlen = 0;
    TEST_ASSERT_TRUE(r.readStr(val, vlen));
    TEST_ASSERT_EQUAL_MEMORY("microflo", val, 8);
    for (size_t i = 1; i < pairs; i++) {
        TEST_ASSERT_TRUE(r.readStr(k, klen));
        TEST_ASSERT_TRUE(r.skip()); // value
    }
    TEST_ASSERT_TRUE(r.readInt(v));
    TEST_ASSERT_EQUAL_INT32(0x5B, v);           // advertised surface
}

void testUnknownAndUnsupportedOpcodes(void) {
    TestHarness h;
    h.connect(1);

    // Unknown opcode: UNKNOWN_COMMAND
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(1);
        w.putInt(0x7F);
        return w.ok();
    });
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[h.transport.count - 1]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x17, v);
        r.readInt(v);   // rejected cmd
        TEST_ASSERT_EQUAL_INT32(0x7F, v);
        TEST_ASSERT_TRUE(r.readNil()); // plane
        TEST_ASSERT_EQUAL(MsgPack::Type::Map, r.peek());
        size_t pairs = 0;
        r.readMapHeader(pairs);
        const char *k = 0;
        size_t klen = 0;
        r.readStr(k, klen);
        TEST_ASSERT_EQUAL_MEMORY("reason", k, 6);
        int32_t reason = 0;
        r.readInt(reason);
        TEST_ASSERT_EQUAL_INT32(MicroFlo::Runtime::Reason::UNKNOWN_COMMAND, reason);
    }

    // Client sending a runtime→client frame: UNSUPPORTED
    h.transport.reset();
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(1);
        w.putInt(0x32); // FLOWTRACE_CHUNK is runtime→client
        return w.ok();
    });
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[h.transport.count - 1]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x17, v);
        r.readInt(v);
        int32_t reason = 0;
        TEST_ASSERT_TRUE(r.readNil());
        // walk to the reason value
        size_t pairs = 0;
        TEST_ASSERT_TRUE(r.readMapHeader(pairs));
        for (size_t i = 0; i < pairs; i++) {
            const char *k = 0;
            size_t klen = 0;
            TEST_ASSERT_TRUE(r.readStr(k, klen));
            if (klen == 6 && memcmp(k, "reason", 6) == 0) {
                int32_t reason = 0;
                TEST_ASSERT_TRUE(r.readInt(reason));
                TEST_ASSERT_EQUAL_INT32(MicroFlo::Runtime::Reason::UNSUPPORTED, reason);
            } else {
                TEST_ASSERT_TRUE(r.skip());
            }
        }
    }
}

void testPlaneSyncAndOpRebuild(void) {
    TestHarness h;
    h.connect(1);

    // Sync with an unknown epoch: stale-epoch + baseline resource (main plane)
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(4);
        w.putInt(0x10);
        w.putNil();
        w.putStr("unknown", 7);
        w.putMapHeader(1);
        w.putStr("cli", 3);
        w.putInt(1);
        return w.ok();
    });
    TEST_ASSERT_TRUE(h.transport.count >= 3);
    {
        // sent[0] is the handshake. The stale-epoch reply and the baseline
        // resource follow
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[1]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x12, v);
        TEST_ASSERT_TRUE(r.readNil()); // main plane
        char epoch[65] = { 0 };
        const char *s = 0;
        size_t len = 0;
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_UINT32(64, len);
        memcpy(epoch, s, len);
        char resourceHash[80] = { 0 };
        TEST_ASSERT_TRUE(r.readStr(s, len));
        memcpy(resourceHash, s, len < 79 ? len : 79);
        // The baseline arrives as a Resource with the same hash
        TEST_ASSERT_TRUE(h.transport.sent[2].isResource);
        TEST_ASSERT_EQUAL_STRING(resourceHash, h.transport.sent[2].resourceHash);
        // The baseline payload is the canonical graph JSON
        TEST_ASSERT_EQUAL_MEMORY("{\"connections\":", h.transport.sent[2].data, 15);
    }

    // Insert a node + edge + IIP via ops. The network rebuilds
    h.transport.reset();
    h.send(1, [&](MsgPack::Writer &w) {
        TEST_ASSERT_TRUE(buildUpdate(w, 0, "cli", 1, 0x01, "count"));
        w.putMapHeader(1);
        w.putStr("component", 9);
        w.putStr("math/Count", 10);
        return w.ok();
    });
    h.send(1, [&](MsgPack::Writer &w) {
        TEST_ASSERT_TRUE(buildUpdate(w, 0, "cli", 2, 0x01, "out"));
        w.putMapHeader(1);
        w.putStr("component", 9);
        w.putStr("flow/Once", 9);
        return w.ok();
    });
    h.send(1, [&](MsgPack::Writer &w) {
        TEST_ASSERT_TRUE(buildUpdate(w, 0, "cli", 3, 0x02, "e1"));
        w.putMapHeader(2);
        w.putStr("from", 4);
        w.putMapHeader(2);
        w.putStr("node", 4);
        w.putStr("count", 5);
        w.putStr("port", 4);
        w.putStr("count", 5);
        w.putStr("to", 2);
        w.putMapHeader(2);
        w.putStr("node", 4);
        w.putStr("out", 3);
        w.putStr("port", 4);
        w.putStr("in", 2);
        return w.ok();
    });
    // No rejection received: the ops applied
    TEST_ASSERT_EQUAL_INT(0, h.transport.count);

    // The runtime's main network was rebuilt with the graph: inject a bang
    // into the count node's exported... the export op first:
    h.send(1, [&](MsgPack::Writer &w) {
        TEST_ASSERT_TRUE(buildUpdate(w, 0, "cli", 4, 0x06, "x1"));
        w.putMapHeader(3);
        w.putStr("direction", 9);
        w.putStr("in", 2);
        w.putStr("public", 6);
        w.putStr("kick", 4);
        w.putStr("internal", 8);
        w.putMapHeader(2);
        w.putStr("node", 4);
        w.putStr("count", 5);
        w.putStr("port", 4);
        w.putStr("inc", 3);
        return w.ok();
    });
    TEST_ASSERT_EQUAL_INT(0, h.transport.count);

    // Subscribe to telemetry, then inject via 0x47 and observe DATA events
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(5);
        w.putInt(0x30);
        w.putInt(1);    // sub id
        w.putNil();     // target type
        w.putNil();     // target id
        w.putInt(0);    // flush immediately
        return w.ok();
    });

    // Start the network (lifecycle event) and inject
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(3);
        w.putInt(0x40);
        w.putInt(0x04); // Start
        w.putNil();
        return w.ok();
    });
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(4);
        w.putInt(0x47);
        w.putNil();
        w.putStr("kick", 4);
        w.putInt(0);    // null = bang
        return w.ok();
    });
    h.runtime->poll();
    h.runtime->poll();
    h.runtime->poll();

    // Expect flowtrace chunks with DATA events from the count node
    bool sawData = false;
    bool sawLifecycle = false;
    int dataEvents = 0;
    for (int i = 0; i < h.transport.count; i++) {

        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[i]);
        int32_t op = -1;
        r.readInt(op);
        if (op != 0x32) continue;
        int32_t sub = 0;
        r.readInt(sub);
        TEST_ASSERT_TRUE(r.readNil()); // main plane
        int32_t ts = 0;
        r.readInt(ts);
        TEST_ASSERT_EQUAL(MsgPack::Type::Array, r.peek());
        size_t events = 0;
        TEST_ASSERT_TRUE(r.readArrayHeader(events));
        for (size_t e = 0; e < events; e++) {
            size_t fields = 0;
            TEST_ASSERT_TRUE(r.readArrayHeader(fields));
            int32_t delta = 0, type = 0;
            TEST_ASSERT_TRUE(r.readInt(delta));
            TEST_ASSERT_TRUE(r.readInt(type));
            if (type == 0x01) { // DATA
                sawData = true;
                // [src, tgt, value]. The chunk carries count's emission
                // (tgt = out/in) and out's forwarded packet (tgt = nil)
                size_t env = 0;
                TEST_ASSERT_TRUE(r.readArrayHeader(env));
                TEST_ASSERT_EQUAL_UINT32(3, env);
                const char *s = 0;
                size_t len = 0;
                size_t ref = 0;
                // src ref [node, port]
                TEST_ASSERT_TRUE(r.readArrayHeader(ref));
                TEST_ASSERT_TRUE(r.readStr(s, len));
                TEST_ASSERT_EQUAL_MEMORY(dataEvents == 0 ? "count" : "out", s, len);
                TEST_ASSERT_TRUE(r.readStr(s, len));
                TEST_ASSERT_EQUAL_MEMORY(dataEvents == 0 ? "count" : "out", s, len);
                // tgt: a [node, port] ref when connected, nil when not
                if (r.peek() == MsgPack::Type::Nil) {
                    TEST_ASSERT_EQUAL_INT(1, dataEvents);
                    TEST_ASSERT_TRUE(r.readNil());
                } else {
                    TEST_ASSERT_EQUAL_INT(0, dataEvents);
                    TEST_ASSERT_TRUE(r.readArrayHeader(ref));
                    TEST_ASSERT_TRUE(r.readStr(s, len));
                    TEST_ASSERT_EQUAL_MEMORY("out", s, len);
                    TEST_ASSERT_TRUE(r.readStr(s, len));
                    TEST_ASSERT_EQUAL_MEMORY("in", s, len);
                }
                // value: whatever the component emitted (count's Int, or
                // out's forwarded packet, undelivered)
                TEST_ASSERT_TRUE(r.skip());
                dataEvents++;
            } else if (type == 0x06) { // LIFECYCLE
                sawLifecycle = true;
                TEST_ASSERT_TRUE(r.skip());
            } else {
                TEST_ASSERT_TRUE(r.skip());
            }
        }
    }
    TEST_ASSERT_TRUE(sawData);
    TEST_ASSERT_TRUE(sawLifecycle);
    TEST_ASSERT_EQUAL_INT(2, dataEvents); // count emission + out's forward
}

void testEphemeralFixturePlaneLifecycle(void) {
    TestHarness h;
    h.connect(1);

    // First sync to an ephemeral plane materializes it. The stale reply carries
    // the "ephemeral" sentinel and no baseline resource
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(4);
        w.putInt(0x10);
        w.putStr("fix1", 4);
        w.putStr("unknown", 7);
        w.putMapHeader(0);
        return w.ok();
    });
    TEST_ASSERT_TRUE(h.transport.count >= 2);
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[1]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x12, v);
        const char *s = 0;
        size_t len = 0;
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("fix1", s, 4);
        TEST_ASSERT_TRUE(r.readStr(s, len)); // epoch
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("ephemeral", s, 9);
    }
    TEST_ASSERT_EQUAL_INT(2, h.transport.count); // handshake + reply, no baseline

    // Build a fixture: count + sink + export
    h.send(1, [&](MsgPack::Writer &w) {
        TEST_ASSERT_TRUE(buildUpdate(w, "fix1", "cli", 1, 0x01, "count"));
        w.putMapHeader(1);
        w.putStr("component", 9);
        w.putStr("math/Count", 10);
        return w.ok();
    });
    h.send(1, [&](MsgPack::Writer &w) {
        TEST_ASSERT_TRUE(buildUpdate(w, "fix1", "cli", 2, 0x06, "x1"));
        w.putMapHeader(3);
        w.putStr("direction", 9);
        w.putStr("in", 2);
        w.putStr("public", 6);
        w.putStr("inc", 3);
        w.putStr("internal", 8);
        w.putMapHeader(2);
        w.putStr("node", 4);
        w.putStr("count", 5);
        w.putStr("port", 4);
        w.putStr("inc", 3);
        return w.ok();
    });

    // Plane list shows main + the ephemeral plane
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(1);
        w.putInt(0x16);
        return w.ok();
    });
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[h.transport.count - 1]);
        fprintf(stderr, "PLANELIST:");
        for (size_t b = 0; b < h.transport.sent[h.transport.count - 1].len; b++) {
            fprintf(stderr, " %02X", h.transport.sent[h.transport.count - 1].data[b]);
        }
        fprintf(stderr, "\n");
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x16, v);
        size_t planes = 0;
        TEST_ASSERT_TRUE(r.readArrayHeader(planes));
        TEST_ASSERT_EQUAL_UINT32(2, planes);
        // main first
        size_t fields = 0;
        TEST_ASSERT_TRUE(r.readArrayHeader(fields));
        TEST_ASSERT_TRUE(r.readNil());
        const char *s = 0;
        size_t len = 0;
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("main", s, 4);
        // parent_plane, node_id, component_name, name: all nil here
        TEST_ASSERT_TRUE(r.readNil());
        TEST_ASSERT_TRUE(r.readNil());
        TEST_ASSERT_TRUE(r.readNil());
        TEST_ASSERT_TRUE(r.readNil());
        // ephemeral entry
        TEST_ASSERT_TRUE(r.readArrayHeader(fields));
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("fix1", s, 4);
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("ephemeral", s, 9);
        TEST_ASSERT_TRUE(r.readNil());
        TEST_ASSERT_TRUE(r.readNil());
        TEST_ASSERT_TRUE(r.readNil());
        TEST_ASSERT_TRUE(r.readNil());
    }

    // Start the fixture plane and inject one bang
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(3);
        w.putInt(0x40);
        w.putInt(0x04);
        w.putStr("fix1", 4);
        return w.ok();
    });
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(4);
        w.putInt(0x47);
        w.putStr("fix1", 4);
        w.putStr("inc", 3);
        w.putInt(0);
        return w.ok();
    });
    h.runtime->poll();
    h.runtime->poll();

    // Drop the plane: acknowledged by echo
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(2);
        w.putInt(0x15);
        w.putStr("fix1", 4);
        return w.ok();
    });
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[h.transport.count - 1]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x15, v);
    }

    // The main plane is not droppable
    h.transport.reset();
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(2);
        w.putInt(0x15);
        w.putNil();
        return w.ok();
    });
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[h.transport.count - 1]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x17, v);
    }
}

void testComponentRegistrySync(void) {
    TestHarness h;
    h.connect(1);

    // Unknown registry hash: manifest
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(2);
        w.putInt(0x20);
        w.putStr("unknown", 7);
        return w.ok();
    });
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[h.transport.count - 1]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x22, v);
        const char *s = 0;
        size_t len = 0;
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_UINT32(64, len); // registry hash
        TEST_ASSERT_EQUAL(MsgPack::Type::Map, r.peek());
        size_t comps = 0;
        TEST_ASSERT_TRUE(r.readMapHeader(comps));
        TEST_ASSERT_TRUE(comps >= 20); // the pure set
        // spot-check an entry shape [sig_hash, kind]
        const char *k = 0;
        size_t klen = 0;
        TEST_ASSERT_TRUE(r.readStr(k, klen));
        TEST_ASSERT_EQUAL_MEMORY("flow/Const", k, 10);
        size_t pair = 0;
        TEST_ASSERT_TRUE(r.readArrayHeader(pair));
        TEST_ASSERT_EQUAL_UINT32(2, pair);
        TEST_ASSERT_TRUE(r.readStr(s, len)); // sig hash
        TEST_ASSERT_EQUAL_UINT32(64, len);
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("elementary", s, 10);
    }

    // Matching hash: up-to-date
    // (re-request with the hash from the manifest: capture it first)
    char hash[65] = { 0 };
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[h.transport.count - 1]);
        int32_t op = 0;
        r.readInt(op);
        const char *s = 0;
        size_t len = 0;
        if (r.readStr(s, len) && len == 64) {
            memcpy(hash, s, len);
        }
    }
    h.transport.reset();
    fprintf(stderr, "REGHASH captured=%.64s\n", hash);
    h.send(1, [&](MsgPack::Writer &w) {
        w.putArrayHeader(2);
        w.putInt(0x20);
        w.putStr(hash, 64);
        return w.ok();
    });
    fprintf(stderr, "REGHASH reply frame first bytes: %02X %02X\n",
            h.transport.sent[h.transport.count - 1].data[1],
            h.transport.sent[h.transport.count - 1].data[2]);
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[h.transport.count - 1]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x21, v);
    }

    // Detail request: two-step cache second step
    h.transport.reset();
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(2);
        w.putInt(0x23);
        w.putArrayHeader(1);
        w.putStr("math/Add", 8);
        return w.ok();
    });
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[h.transport.count - 1]);
        int32_t v = 0;
        r.readInt(v);
        fprintf(stderr, "DETAIL op=%d frame:", (int)v);
        for (size_t b = 0; b < h.transport.sent[h.transport.count - 1].len && b < 40; b++) {
            fprintf(stderr, " %02X", h.transport.sent[h.transport.count - 1].data[b]);
        }
        fprintf(stderr, "\n");
        TEST_ASSERT_EQUAL_INT32(0x24, v);
        size_t comps = 0;
        TEST_ASSERT_TRUE(r.readMapHeader(comps));
        TEST_ASSERT_EQUAL_UINT32(1, comps);
        const char *s = 0;
        size_t len = 0;
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("math/Add", s, 8);
        size_t fields = 0;
        TEST_ASSERT_TRUE(r.readMapHeader(fields));
        // type, in, out
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("type", s, 4);
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("elementary", s, 10);
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("in", s, 2);
        size_t ports = 0;
        TEST_ASSERT_TRUE(r.readArrayHeader(ports));
        TEST_ASSERT_EQUAL_UINT32(2, ports); // b, a
        // first port map: {id, type, control}
        size_t pf = 0;
        TEST_ASSERT_TRUE(r.readMapHeader(pf));
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("id", s, 2);
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("b", s, 1);
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("type", s, 4);
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("int", s, 3);
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_MEMORY("control", s, 7);
        bool ctrl = false;
        TEST_ASSERT_TRUE(r.readBool(ctrl));
        TEST_ASSERT_TRUE(ctrl);
        TEST_ASSERT_TRUE(r.skip()); // second port
        TEST_ASSERT_TRUE(r.skip()); // out array
    }
}

void testGetStatus(void) {
    TestHarness h;
    h.connect(1);

    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(1);
        w.putInt(0x48);
        return w.ok();
    });
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[h.transport.count - 1]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x48, v);
        const char *s = 0;
        size_t len = 0;
        TEST_ASSERT_TRUE(r.readStr(s, len));
        TEST_ASSERT_EQUAL_UINT32(64, len); // main epoch
        int32_t state = 0;
        TEST_ASSERT_TRUE(r.readInt(state));
        TEST_ASSERT_EQUAL_INT32(0x00, state); // stopped
        int32_t uptime = 0;
        TEST_ASSERT_TRUE(r.readInt(uptime));
        int32_t mask = 0;
        TEST_ASSERT_TRUE(r.readInt(mask));
        TEST_ASSERT_EQUAL_INT32(0x5B, mask);
    }

    // Start, then status reports running
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(3);
        w.putInt(0x40);
        w.putInt(0x04);
        w.putNil();
        return w.ok();
    });
    fprintf(stderr, "AFTER START: frames=%d\n", h.transport.count);
    for (int f = 0; f < h.transport.count; f++) {
        fprintf(stderr, " F%d:", f);
        for (size_t b = 0; b < h.transport.sent[f].len && b < 20; b++) {
            fprintf(stderr, " %02X", h.transport.sent[f].data[b]);
        }
        fprintf(stderr, "\n");
    }
    h.send(1, [](MsgPack::Writer &w) {
        w.putArrayHeader(1);
        w.putInt(0x48);
        return w.ok();
    });
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[h.transport.count - 1]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x48, v);
        TEST_ASSERT_TRUE(r.skip()); // epoch
        int32_t state = 0;
        TEST_ASSERT_TRUE(r.readInt(state));
        TEST_ASSERT_EQUAL_INT32(0x01, state); // running
    }
}

void testCapabilityDenied(void) {
    TestHarness h;
    MicroFlo::Runtime::PeerIdentity id;
    memset(id.hash, 0, sizeof(id.hash));

    // A restrictive evaluator: no capabilities
    class Restrictive : public MicroFlo::Runtime::CapabilityEvaluator {
    public:
        virtual void evaluate(const MicroFlo::Runtime::PeerIdentity &,
                              uint8_t &grantedMask, uint8_t &limitationCode) {
            grantedMask = 0x00;
            limitationCode = MicroFlo::Runtime::Limitation::PERMISSION_DENIED;
        }
    } restrictive;
    MicroFlo::Runtime::FbpRuntime runtime(&h.io, *h.queue.get(), h.registry, h.transport, restrictive);
    runtime.setNodeName("restricted");

    runtime.onLinkEstablished(9, id);
    // Handshake carries the denied grant
    TEST_ASSERT_TRUE(h.transport.count >= 1);
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[0]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x02, v);
        r.readInt(v); // version
        int32_t granted = 0;
        r.readInt(granted);
        TEST_ASSERT_EQUAL_INT32(0x00, granted);
        int32_t limitation = 0;
        r.readInt(limitation);
        TEST_ASSERT_EQUAL_INT32(MicroFlo::Runtime::Limitation::PERMISSION_DENIED, limitation);
    }

    // A GRAPH_READ command is refused with PERMISSION_DENIED
    // (sent to the restricted runtime directly, not the harness default)
    h.transport.reset();
    {
        uint8_t buf[32];
        MsgPack::Writer w(buf, sizeof(buf));
        w.putArrayHeader(1);
        w.putInt(0x48);
        runtime.onFrame(9, buf, w.size());
    }
    {
        MsgPack::Reader r = LoopbackTransport::decode(h.transport.sent[h.transport.count - 1]);
        int32_t v = 0;
        r.readInt(v);
        TEST_ASSERT_EQUAL_INT32(0x17, v);
        r.readInt(v); // rejected cmd 0x48
        TEST_ASSERT_TRUE(r.readNil());
        size_t pairs = 0;
        TEST_ASSERT_TRUE(r.readMapHeader(pairs));
        int32_t reason = 0;
        for (size_t i = 0; i < pairs; i++) {
            const char *k = 0;
            size_t klen = 0;
            TEST_ASSERT_TRUE(r.readStr(k, klen));
            if (klen == 6 && memcmp(k, "reason", 6) == 0) {
                TEST_ASSERT_TRUE(r.readInt(reason));
            } else {
                TEST_ASSERT_TRUE(r.skip());
            }
        }
        TEST_ASSERT_EQUAL_INT32(MicroFlo::Runtime::Reason::PERMISSION_DENIED, reason);
    }
}

void testGraphModelEpochStability(void) {
    ComponentRegistry registry;
    TEST_ASSERT_TRUE(registerPureComponents(registry));
    MicroFlo::Runtime::GraphModel model(registry);

    char e1[65];
    model.epoch(e1);
    char e1b[65];
    model.epoch(e1b);
    TEST_ASSERT_EQUAL_STRING(e1, e1b); // deterministic

    TEST_ASSERT_EQUAL(0, model.addNode("a", "math/Add"));
    TEST_ASSERT_EQUAL(0, model.addNode("b", "math/Count"));
    TEST_ASSERT_EQUAL(0, model.addEdge("e1", "a", "out", "b", "inc"));
    TEST_ASSERT_EQUAL(0, model.addIip("i1", "b", "step", Packet::makeInt(2)));
    model.epoch(e1);

    char json[2048];
    model.canonicalJson(json, sizeof(json));
    // The canonical form is loader-compatible FBP JSON
    TEST_ASSERT_TRUE(strstr(json, "\"processes\":{") != 0);
    TEST_ASSERT_TRUE(strstr(json, "\"math/Add\"") != 0);

    // The same graph in a different insertion order yields the same epoch
    MicroFlo::Runtime::GraphModel model2(registry);
    TEST_ASSERT_EQUAL(0, model2.addNode("b", "math/Count"));
    TEST_ASSERT_EQUAL(0, model2.addNode("a", "math/Add"));
    TEST_ASSERT_EQUAL(0, model2.addEdge("e1", "a", "out", "b", "inc"));
    TEST_ASSERT_EQUAL(0, model2.addIip("i1", "b", "step", Packet::makeInt(2)));
    char e2[65];
    model2.epoch(e2);
    TEST_ASSERT_EQUAL_STRING(e1, e2); // insertion-order independent

    // A tombstone changes the epoch
    TEST_ASSERT_EQUAL(0, model2.tombstone("e1"));
    model2.epoch(e2);
    TEST_ASSERT_NOT_EQUAL(0, strcmp(e1, e2));
}

int main(void) {
    UNITY_BEGIN();
    if (getenv("FBP_TEST_ONLY") == 0 || strstr(getenv("FBP_TEST_ONLY"), "1"))
        RUN_TEST(testHandshakeOnLinkEstablished);
        RUN_TEST(testSubgraphPlaneRegistration);
        RUN_TEST(testSubgraphPlaneCommandGuards);
        RUN_TEST(testSubgraphDescendantsDropWithEphemeral);
        RUN_TEST(testSubgraphPlaneListing);
        RUN_TEST(testSubgraphCatalogKind);
        RUN_TEST(testSubgraphTelemetryAttribution);
    if (getenv("FBP_TEST_ONLY") == 0 || strstr(getenv("FBP_TEST_ONLY"), "2"))
        RUN_TEST(testUnknownAndUnsupportedOpcodes);
    if (getenv("FBP_TEST_ONLY") == 0 || strstr(getenv("FBP_TEST_ONLY"), "3"))
        RUN_TEST(testPlaneSyncAndOpRebuild);
    if (getenv("FBP_TEST_ONLY") == 0 || strstr(getenv("FBP_TEST_ONLY"), "4"))
        RUN_TEST(testEphemeralFixturePlaneLifecycle);
    if (getenv("FBP_TEST_ONLY") == 0 || strstr(getenv("FBP_TEST_ONLY"), "5"))
        RUN_TEST(testComponentRegistrySync);
    if (getenv("FBP_TEST_ONLY") == 0 || strstr(getenv("FBP_TEST_ONLY"), "6"))
        RUN_TEST(testGetStatus);
    if (getenv("FBP_TEST_ONLY") == 0 || strstr(getenv("FBP_TEST_ONLY"), "7"))
        RUN_TEST(testCapabilityDenied);
    if (getenv("FBP_TEST_ONLY") == 0 || strstr(getenv("FBP_TEST_ONLY"), "8"))
        RUN_TEST(testGraphModelEpochStability);
    if (getenv("FBP_TEST_ONLY") == 0 || strstr(getenv("FBP_TEST_ONLY"), "9"))
        RUN_TEST(testClientStreams);
    return UNITY_END();
}
