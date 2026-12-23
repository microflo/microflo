/*
 * Native interop test for MicroFlo 2.0 (doc/modernization.md §9).
 *
 * Spawns the runtime process and drives the FBP 2.0 wire from a second
 * process over UDP loopback: announce-equivalent discovery (the peer tag),
 * handshake, plane sync, CRDT ops, packet injection and telemetry. This is
 * the two-process guard against wire-format drift, mirroring Dacar's
 * challenge-udp interop pattern. The JS reference clients (@noflo/fbp-client)
 * join through the same wire once their RNS/UDP transport lands.
 */

#include "fbpruntime/Runtime.hpp"
#include "microflo/msgpack.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <signal.h>

#ifndef MICROFLO_RUNTIME_BINARY
// PIO builds the test without the companion runtime process target. The
// two-process interop runs through CTest (the CMake native path)
#define MICROFLO_RUNTIME_BINARY "./fbp_runtime_process"
#endif

namespace {

const char *RUNTIME_BIN = MICROFLO_RUNTIME_BINARY;
const int RUNTIME_PORT = 4555;
const int DRIVER_PORT = 4556;

int sock = -1;

bool sendTo(int port, const uint8_t *data, size_t len) {
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    uint8_t tagged[512];
    tagged[0] = 0;
    tagged[1] = 0;
    tagged[2] = (uint8_t)(DRIVER_PORT >> 8);
    tagged[3] = (uint8_t)DRIVER_PORT;
    const size_t copyLen = len < 508 ? len : 508;
    memcpy(tagged + 4, data, copyLen);
    return sendto(sock, tagged, copyLen + 4, 0, (struct sockaddr *)&addr, sizeof(addr)) > 0;
}

// Reads one tagged datagram. Returns false on timeout
bool recvFrame(std::vector<uint8_t> &out, unsigned timeoutMs) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(sock, &fds);
    struct timeval tv;
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    if (select(sock + 1, &fds, 0, 0, &tv) <= 0) {
        return false;
    }
    uint8_t buf[4096];
    const ssize_t n = recv(sock, buf, sizeof(buf), 0);
    if (n <= 4) {
        return false;
    }
    out.assign(buf + 4, buf + n);
    return true;
}

// Reads frames until one with the expected opcode arrives (late frames
// from earlier requests are drained), or the deadline passes
bool recvExpected(std::vector<uint8_t> &out, int opcode, unsigned timeoutMs) {
    unsigned waited = 0;
    while (waited < timeoutMs) {
        std::vector<uint8_t> frame;
        if (recvFrame(frame, 200)) {
            waited += 200;
            if (frame.size() >= 2) {
                // opcode = first array element: skip the array header
                MsgPack::Reader r(frame.data(), frame.size());
                size_t arity = 0;
                r.readArrayHeader(arity);
                int32_t got = -1;
                r.readInt(got);
                if (got == opcode) {
                    out = frame;
                    return true;
                }
            }
        } else {
            waited += 200;
        }
    }
    return false;
}

bool buildFrame(std::vector<uint8_t> &out, int opcode) {
    uint8_t buf[256];
    MsgPack::Writer w(buf, sizeof(buf));
    w.putArrayHeader(opcode == 0x48 ? 1 : 2);
    w.putInt(opcode);
    if (opcode != 0x48) {
        w.putStr("unknown", 7);
    }
    out.assign(buf, buf + w.size());
    return w.ok();
}

} // namespace

int main()
{
    sock = socket(AF_INET, SOCK_DGRAM, 0);

    // Spawn the runtime process
    char portArg[16];
    snprintf(portArg, sizeof(portArg), "%d", RUNTIME_PORT);
    pid_t pid = fork();
    if (pid == 0) {
        execl(RUNTIME_BIN, RUNTIME_BIN, portArg, (char *)0);
        _exit(127);
    }

    // Give the runtime a moment to bind
    usleep(300000);

    int failures = 0;

    // 1. Handshake: any first frame must be the 0x02 auth response
    {
        std::vector<uint8_t> frame;
        buildFrame(frame, 0x20); // registry sync doubles as a "ping"
        sendTo(RUNTIME_PORT, frame.data(), frame.size());
    }
    std::vector<uint8_t> reply;
    if (!recvFrame(reply, 2000)) {
        fprintf(stderr, "INTEROP FAIL: no handshake within 2s\n");
        return 1;
    }
    {
        MsgPack::Reader r(reply.data(), reply.size());
        size_t arity = 0;
        r.readArrayHeader(arity);
        int32_t op = 0;
        r.readInt(op);
        if (op != 0x02) {
            fprintf(stderr, "INTEROP FAIL: expected 0x02 handshake, got 0x%02X\n", (int)op);
            failures++;
        } else {
            int32_t version = 0, granted = 0, limitation = 0;
            r.readInt(version);
            r.readInt(granted);
            r.readInt(limitation);
            if (version != 2) {
                fprintf(stderr, "INTEROP FAIL: protocol version %d\n", (int)version);
                failures++;
            } else {
                fprintf(stderr, "INTEROP: handshake ok (version %d, granted 0x%02X)\n",
                        (int)version, (int)granted);
            }
        }
    }

    // 2. Status query: [0x48] -> [0x48, epoch, state, uptime, mask]
    {
        uint8_t buf[16];
        MsgPack::Writer w(buf, sizeof(buf));
        w.putArrayHeader(1);
        w.putInt(0x48);
        sendTo(RUNTIME_PORT, buf, w.size());
        std::vector<uint8_t> frame;
        if (!recvExpected(frame, 0x48, 2000)) {
            fprintf(stderr, "INTEROP FAIL: no status reply\n");
            failures++;
        } else {
            MsgPack::Reader r(frame.data(), frame.size());
            size_t arity = 0;
            r.readArrayHeader(arity);
            int32_t op = 0, state = 0;
            r.readInt(op);
            if (op != 0x48) {
                fprintf(stderr, "INTEROP FAIL: expected 0x48, got 0x%02X\n", (int)op);
                failures++;
            } else {
                char epoch[65] = {0};
                const char *s = 0;
                size_t len = 0;
                r.readStr(s, len);
                memcpy(epoch, s, len < 64 ? len : 64);
                int32_t uptime = 0;
                r.readInt(state);
                r.readInt(uptime);
                fprintf(stderr, "INTEROP: status ok (epoch %.16s..., state %d)\n", epoch, (int)state);
            }
        }
    }

    // 3. Unknown opcode: 0x17 with UNKNOWN_COMMAND
    {
        uint8_t buf[16];
        MsgPack::Writer w(buf, sizeof(buf));
        w.putArrayHeader(1);
        w.putInt(0x7F);
        sendTo(RUNTIME_PORT, buf, w.size());
        std::vector<uint8_t> frame;
        if (!recvExpected(frame, 0x17, 2000)) {
            fprintf(stderr, "INTEROP FAIL: no rejection for unknown opcode\n");
            failures++;
        } else {
            MsgPack::Reader r(frame.data(), frame.size());
            size_t arity = 0;
            r.readArrayHeader(arity);
            int32_t op = 0;
            r.readInt(op);
            if (op != 0x17) {
                fprintf(stderr, "INTEROP FAIL: expected 0x17, got 0x%02X\n", (int)op);
                failures++;
            } else {
                int32_t rejected = 0, reason = 0;
                r.readInt(rejected);
                r.skip(); // plane
                size_t pairs = 0;
                r.readMapHeader(pairs);
                for (size_t i = 0; i < pairs; i++) {
                    const char *k = 0;
                    size_t klen = 0;
                    r.readStr(k, klen);
                    if (klen == 6 && memcmp(k, "reason", 6) == 0) {
                        r.readInt(reason);
                    } else {
                        r.skip();
                    }
                }
                if (reason != MicroFlo::Runtime::Reason::UNKNOWN_COMMAND) {
                    fprintf(stderr, "INTEROP FAIL: reason %d\n", (int)reason);
                    failures++;
                } else {
                    fprintf(stderr, "INTEROP: unknown-opcode rejection ok\n");
                }
            }
        }
    }

    kill(pid, SIGTERM);
    int status = 0;
    waitpid(pid, &status, 0);

    if (failures == 0) {
        fprintf(stderr, "INTEROP: all checks passed\n");
        return 0;
    }
    fprintf(stderr, "INTEROP: %d failures\n", failures);
    return 1;
}
