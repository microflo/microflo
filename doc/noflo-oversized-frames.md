# Oversized FBP Protocol 2.0 frames over Reticulum: handoff for the noflo side

SPDX-License-Identifier: CC0-1.0

This brief is written for the noflo/noflo monorepo's implementer (human or LLM). It documents a wire-level gap that the MicroFlo 2.0 modernization hit first, states what was verified in which code, and proposes concrete fixes. Everything below was verified against the actual working-tree code of both repos on 2026-12.

## Context

MicroFlo 2.0 (github.com/microflo/microflo, branch `modernize`) is a C++17 reimplementation of the MicroFlo engine serving FBP Protocol 2.0 over Reticulum. Its interop suite (`test/interop/`) links the native runtime against the reference JS clients: `@noflo/fbp-protocol` (codecs), `@noflo/runtime-client`, and `@noflo/fbp-spec-runner-remote` (the protocol-capable fbp-spec runner), all at 2.0.0-alpha.15, with @reticulum 0.10.2. The full device-level run passes: 29 suites, 102 cases, 101 pass (the one exception is a value-model bound issue unrelated to framing), over real RNS/UDP with announce discovery, link establishment, and live telemetry.

Everything below is about one thing that had to be solved on the MicroFlo side to make that work, and that the noflo side will hit too on any catalog bigger than one component.

## The problem: one RNS link packet cannot carry real protocol frames

- reticulum-js fixes the packet MTU at 500 bytes (`@reticulum/core/src/transport/transport.js`, `const MTU = 500`), and a link DATA packet's usable payload (`link.mdu`) is 431 bytes at that MTU (`link.js` `get mdu()`, with header 19 B + Token overhead 48 B, rounded to the AES block grid).
- reticulum-js does not segment oversized payloads: `link.send()` builds exactly one packet. `transport.sendPacket` rejects anything over MTU with "Packet size exceeds MTU".
- The FBP 2.0 registry manifest (`0x22`) is one frame carrying the whole catalog: `[0x22, registry_hash, {name: [sig_hash, kind]}, …]`. At ~90 to 100 bytes per entry, 34 components serialize to ~3.1 KB. That is ~7 packets over the 431-byte MDU. The Two-Step Cache design (SPEC.md §6) reduces the manifest to `sig_hash` and kind per component, which is already minimal. It cannot shrink below the one-packet floor for any catalog of more than about 4 or 5 components.
- The reference `@noflo/runtime` sends the manifest as one frame through one `link.send()` (`packages/runtime/src/reticulum-binding.js`, `#transmit`), so it has the same latent gap. The reference integration test (`spec/integration-rnsd.js`) never notices because its catalog is exactly one component (`math/Add`).
- The same applies to `0x24 COMP_DETAIL_RES` when the client requests many names in one request: the 34-component detail response is ~3 to 4 KB. Telemetry chunks (`0x32`) are runtime-cadence-buffered and do not have this problem.

## Link MTU negotiation exists, but it never engages over UDP and TCP interfaces

This is the important correction to the "MTU is fixed" framing:

- reticulum-js implements RNS LINK_MTU_DISCOVERY by default (`TransportCore.LINK_MTU_DISCOVERY = true`, `transport.js` around line 1591): when establishing a link, the initiator signals the next-hop interface's hardware MTU in the LINKREQUEST signalling trailer, and the responder adopts it and echoes it in the LRPROOF (`link.js` around lines 733 to 765, `signallingBytes`).
- However, the negotiation only offers a value when the next-hop interface exposes one: `TransportCore.nextHopHwMtu()` reads `iface.hwMtu`, which is set only for interfaces that declare `AUTOCONFIGURE_MTU` or a fixed MTU. Grep of `@reticulum/node/src/` shows **no interface (UDP, TCP client) declares an `hwMtu` at all**. So every link established through @reticulum/node stays at the 500-byte protocol floor regardless of what the path could carry.
- microReticulum (the C++ implementation MicroFlo embeds) has the identical machinery (`Link.h`: `signalling_bytes`, `mtu_from_lr_packet`, `Link::mtu()`. `Transport.cpp` consults `interface.HW_MTU()`), and its vendored UDPInterface likewise declares no HW_MTU.

So the 3.1 KB manifest fails today not because Reticulum cannot carry it, but because neither stack's UDP and TCP interfaces participate in the negotiation that the RNS protocol already supports.

## What MicroFlo did as a stopgap (historical)

Superseded: the Fix C status below records that the noflo side landed the `0x33` resource carriage, and MicroFlo removed the chunk envelopes and the reassembly wrappers. This section describes the interim stopgap only.

`src/fbpruntime/RnsTransport.hpp` chunks oversized frames at the transport boundary: the encoded frame is split into 420-byte pieces, each sent as a link DATA packet whose payload is the MsgPack envelope `[chunk_index, chunk_count, bytes]`. The interop drivers reassemble these at the link boundary (a Proxy wrapper around the reticulum-js Link that intercepts `data` events), so the reference client stack runs unmodified.

Properties of this stopgap:

- The protocol frames themselves are byte-exact per SPEC. The chunking is below the frame layer, and it is invisible to frame decoders.
- It assumes a lossless, in-order link (fine on loopback UDP. Not a real-mesh guarantee: there is no retransmission and no provenance hash).
- It is a MicroFlo-transport convention only. The SPEC does not define it.
- Treat it as scaffolding, and remove it once the noflo side lands one of the fixes below.

## Recommended fixes, in order

### Fix A: expose hwMtu on the @reticulum/node interfaces (unblocks the common case)

Give `@reticulum/node`'s UDPInterface (and TCPClientInterface) an `hwMtu` that the negotiation can use:

- For UDP, the OS interface MTU is the honest value (loopback ~64 KB, real LAN ~1500). Since RNS overhead is fixed, exposing the OS MTU minus a conservative margin is sufficient (for example 40 B for the IP and UDP headers, plus 80 B for RNS and TCP margins). A simple approach is `AUTOCONFIGURE_MTU`-style probing, or just an optional constructor knob (`UDPInterface({ hwMtu: 8192 })`) plus a sane default for loopback use in tests.
- Same on the C++ side: MicroFlo's vendored UDPInterface will gain a matching `HW_MTU()` and autoconfigure so mR signals it. This is the MicroFlo side, not noflo's concern, listed here for symmetry.
- Acceptance: with a negotiated MTU of at least ~3.2 KB, the 34-component manifest travels as one link DATA packet, and MicroFlo's interop driver and the fbp-spec smoke pass with the chunking code deleted. That is fbp-protocol 2.x running fully unmodified end-to-end.

### Fix B: batch the `0x23` detail requests in runtime-client (works on any MTU today)

`@noflo/runtime-client`'s `RegistryCache.sync()` currently requests all unknown component names in one `0x23` request and expects one `0x24` reply frame (`registry-cache.js`, `sync()` + `#requestReply`). The runtime already answers exactly what is asked, and the SPEC fixes no request batching, so this is a purely client-side change: iterate the unknown names in batches sized to stay under the peer link's `mdu` (for example 4 to 6 names per request, computed from `link.mdu`), one round trip per batch. Detail responses are then always one small frame.

- Acceptance: registry sync completes on a default-MTU link for any catalog size, with the runtime unmodified.

### Fix C: a spec-level oversized-frame mechanism (needed for constrained mesh paths)

STATUS (2026-12, superseding the text below): the noflo side landed this as work document #57 (SPEC.md §7, `@noflo` 2.0.0-alpha.16): the `0x33 CMD_FRAME_REF` resource carriage, `0x23`/`0x28` request batching to the peer MDU, the `noflo/upload` path for over-MDU client payloads, and MDU-aware telemetry chunk-splitting. MicroFlo 2.0 implements the C++ side (the `0x33` carriage, the upload path, telemetry splitting) and its interop suite runs green against the reference client stack at alpha.16. The interim chunk envelopes and the driver-side reassembly wrappers are removed. The remaining constraint is the value model itself, not framing: a 600-byte string payload exceeds the 255-byte Str wire bound and correctly answers PAYLOAD_UNSUPPORTED (the SetField suite case needs that rewrite regardless).

Even with negotiation, real mesh paths cap link MTU near 500 (RNode 508, LoRa-class radios), so a ~3 KB manifest will never fit one packet there. The protocol needs a defined carriage for frames that exceed the link MDU. Two candidate mechanisms. Pick one and write it into `SPEC.md`:

1. **RNS Resource carriage** (preferred): a frame whose encoded size exceeds the link MDU is served as a Reticulum Resource, and the runtime announces it with a small carrier frame. This reuses the SPEC's established resource pattern (the `0x12` baseline reference, the schema body rule), and reticulum-js's Resource machinery handles retransmission, ordering, and the provenance digest. Client-side change: `RuntimeClient` currently only listens for the link `data` event (`index.js` ~274/388), but assembled resources arrive on the link's `resource` event (`@reticulum/core/link.js` `_routeAssembledResource`), so the client must feed `resource.data` into the same frame FIFO.
2. **Chunk envelope convention**: standardize the shape MicroFlo shipped interim (`[chunk_index, chunk_count, bytes]` on link DATA packets) plus the same client-side reassembly. This is a simpler wire change. It loses the Resource transport guarantees on lossy paths.

Either way, the acceptance test is the same as Fix A's, at default MTU.

## Suggested sequencing

Fix B first (pure client-side, immediate value, zero spec change), then Fix A (interface plumbing in both repos, it removes the whole class of oversized frames on capable paths), then Fix C (spec decision, needed for constrained mesh paths). Once any of A or C is in place, MicroFlo removes its chunk envelopes and the driver-side reassembly wrappers.

## Version pins for reproduction

- noflo monorepo packages at 2.0.0-alpha.15. @reticulum/core and @reticulum/node 0.10.2.
- MicroFlo: microReticulum pinned at 40fa628 (one interop patch rides along as a FetchContent patch: standard PKCS7 padding bytes, PR branch `fix/pkcs7-standard-padding` against attermann/microReticulum master). The link RESPONSE envelope needs no patch: mR's splice convention is byte-identical to Python RNS given its documented callback contract, and the FBP baseline handler bin-wraps its raw bytes to meet it.
- The MicroFlo-side reproduction commands: `cmake -B build -S . && cmake --build build`, then `node test/interop/interop_rns_test.mjs build/fbp_runtime_process` and `node test/interop/fbpspec_remote_test.mjs build/fbp_runtime_process`.
