/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * UDP transport for the FBP 2.0 runtime (native interop testing): frames
 * carry a small peer-tag header so one socket serves several links. This
 * mirrors Dacar's two-process interop pattern — a runtime process and a
 * client driver exchanging real wire frames over loopback.
 *
 * Wire form: [uint32 peer_be][frame bytes]
 */

#ifndef MICROFLO_FBP_UDP_TRANSPORT_H
#define MICROFLO_FBP_UDP_TRANSPORT_H

#include "Runtime.hpp"

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <stdio.h>
#include <string.h>

namespace MicroFlo {
namespace Runtime {

class UdpTransport : public FbpTransport {
public:
    // The tagged-UDP loopback has no MDU bound: whole frames deliver
    // (0 = unlimited, so the runtime's sendCarried always inlines)
    UdpTransport(FbpRuntime &runtime, int port)
        : runtime_(runtime)
        , sock_(-1)
        , port_(port)
    {
        sock_ = socket(AF_INET, SOCK_DGRAM, 0);
    }
    ~UdpTransport() {
        if (sock_ >= 0) {
            close(sock_);
        }
    }

    bool bind() {
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(port_);
        return ::bind(sock_, (struct sockaddr *)&addr, sizeof(addr)) == 0;
    }

    // Registers the peer endpoint frames will be sent to
    void addPeer(uintptr_t peer, const char *host, int port) {
        struct hostent *he = gethostbyname(host);
        if (!he) {
            return;
        }
        Peer &p = peers_[peerCount_ % 8];
        p.peer = peer;
        memset(&p.addr, 0, sizeof(p.addr));
        p.addr.sin_family = AF_INET;
        memcpy(&p.addr.sin_addr, he->h_addr_list[0], he->h_length);
        p.addr.sin_port = htons(port);
        peerCount_++;
    }

    // Service loop step: drain inbound datagrams into the runtime
    void poll(unsigned timeoutMs = 100) {
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(sock_, &readfds);
        struct timeval tv;
        tv.tv_sec = timeoutMs / 1000;
        tv.tv_usec = (timeoutMs % 1000) * 1000;

        while (select(sock_ + 1, &readfds, 0, 0, &tv) > 0) {
            uint8_t buf[MICROFLO_MAX_FRAME_BYTES + 4];
            struct sockaddr_in from;
            socklen_t fromLen = sizeof(from);
            const ssize_t n = recvfrom(sock_, buf, sizeof(buf), 0,
                                       (struct sockaddr *)&from, &fromLen);
            if (n <= 5) {
                break;
            }
            // Peer tag: the remote port identifies the link
            const uintptr_t peer = ntohs(from.sin_port);
            if (rememberPeer(peer, from)) {
                // First contact: synthesize link establishment (the UDP
                // transport has no crypto handshake; Reticulum links do)
                MicroFlo::Runtime::PeerIdentity identity;
                memset(identity.hash, (int)(peer & 0xFF), sizeof(identity.hash));
                runtime_.onLinkEstablished(peer, identity);
            }
            runtime_.onFrame(peer, buf + 4, n - 4);
            FD_ZERO(&readfds);
            FD_SET(sock_, &readfds);
            tv.tv_sec = 0;
            tv.tv_usec = 1000;
        }
    }

    // FbpTransport
    virtual void sendFrame(uintptr_t peer, const uint8_t *data, size_t len) {
        sendTagged(peer, data, len);
    }
    virtual void sendResource(uintptr_t peer, const char *hash, const uint8_t *data, size_t len) {
        // Native interop: the baseline rides tagged with a resource marker
        uint8_t tagged[MICROFLO_MAX_FRAME_BYTES];
        tagged[0] = 0xF0; // resource marker
        memcpy(tagged + 1, hash, 64);
        const size_t copyLen = len < MICROFLO_MAX_FRAME_BYTES - 65 ? len : MICROFLO_MAX_FRAME_BYTES - 65;
        memcpy(tagged + 65, data, copyLen);
        sendTagged(peer, tagged, copyLen + 65);
    }

private:
    struct Peer {
        uintptr_t peer;
        struct sockaddr_in addr;
    } peers_[8];
    int peerCount_ = 0;
    FbpRuntime &runtime_;
    int sock_;
    int port_;

    void sendTagged(uintptr_t peer, const uint8_t *data, size_t len) {
        for (int i = 0; i < peerCount_ && i < 8; i++) {
            if (peers_[i].peer != peer) {
                continue;
            }
            uint8_t tagged[MICROFLO_MAX_FRAME_BYTES + 4];
            tagged[0] = (uint8_t)(peer >> 24);
            tagged[1] = (uint8_t)(peer >> 16);
            tagged[2] = (uint8_t)(peer >> 8);
            tagged[3] = (uint8_t)peer;
            const size_t copyLen = len < MICROFLO_MAX_FRAME_BYTES ? len : MICROFLO_MAX_FRAME_BYTES;
            memcpy(tagged + 4, data, copyLen);
            sendto(sock_, tagged, copyLen + 4, 0,
                   (struct sockaddr *)&peers_[i].addr, sizeof(peers_[i].addr));
            return;
        }
    }

    // Returns true when the peer is new (first contact)
    bool rememberPeer(uintptr_t peer, const struct sockaddr_in &addr) {
        for (int i = 0; i < peerCount_ && i < 8; i++) {
            if (peers_[i].peer == peer) {
                return false;
            }
        }
        Peer &p = peers_[peerCount_ % 8];
        p.peer = peer;
        p.addr = addr;
        peerCount_++;
        return true;
    }
};

} // namespace Runtime
} // namespace MicroFlo

#endif // MICROFLO_FBP_UDP_TRANSPORT_H
