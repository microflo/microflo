/**
 * (c) 2026 Henri Bergius
 * SPDX-License-Identifier: MIT (this driver); protocol codecs CC0/EUPL as published
 *
 * FBP Protocol 2.0 interop driver: a real @reticulum/node client against
 * the native MicroFlo runtime process over RNS/UDP (doc/modernization.md
 * §9). This is the guard against wire-format drift between the C++ runtime
 * and the reference protocol implementation.
 *
 * Mirrors the @noflo/runtime integration test's flow: announce discovery
 * through the fbp.runtime aspect and app_data codec, Reticulum link
 * establishment with zero-trust identity, the unilateral 0x02 auth
 * response, registry sync, graph sync, run control and an unknown-opcode
 * rejection. The runtime process is spawned by the driver.
 *
 * Usage: node interop_rns_test.mjs <path-to-fbp_runtime_process>
 */

import assert from "node:assert";
import { spawn } from "node:child_process";
import { setTimeout as sleep } from "node:timers/promises";
import { MicroMsgPack } from "@reticulum/core/src/utils/msgpack.js";

import { TransportCore } from "@reticulum/core/src/transport/transport.js";
import {
  Destination,
  Identity,
  LinkStatus,
  Packet,
  PacketType,
  Reticulum,
} from "@reticulum/core";
import { UDPInterface, useNodeStamper, FileStorageAdapter } from "@reticulum/node";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import {
  ANNOUNCE_ASPECT,
  CMD_AUTH_RESPONSE,
  CMD_COMP_MANIFEST,
  CMD_GET_STATUS,
  CMD_OP_REJECTED,
  CMD_RUN_CTRL,
  CMD_CRDT_STALE_EPOCH,
  CMD_FRAME_REF,
  decodeAnnounceAppData,
  decodeAuthResponse,
  decodeCompManifest,
  decodeCrdtStaleEpoch,
  decodeGetStatusRes,
  decodeOpRejected,
  encodeCompSyncReq,
  encodeCrdtSyncReq,
  encodeRunCtrl,
  encodeGetStatus,
  PROTOCOL_VERSION,
  REASON,
} from "@noflo/fbp-protocol";

// reticulum-js stamps announces/path-requests by default. Mining a
// value-25.0 stamp takes ~90 s. Peers accept unstamped traffic (stamp
// enforcement is off everywhere by default), so the test transport
// broadcasts without stamps, the same knobs the @noflo/runtime E2E sets.
TransportCore.STAMP_DESTINATIONS = false;
TransportCore.STAMP_PATH_REQUESTS = false;

// The runtime process binds this port. The driver listens on port+1 and
// forwards to the runtime (point-to-point loopback: broadcast does not
// reach the other process on a single host)
const RUNTIME_PORT = Number(process.env.FBP_INTEROP_PORT || 4555);
const DRIVER_PORT = RUNTIME_PORT + 1;

const RUNTIME_BIN = process.argv[2] || "../fbp_runtime_process";

/** Poll until the predicate holds or the deadline passes. */
async function waitFor(predicate, timeoutMs, what) {
  const deadline = Date.now() + timeoutMs;
  while (!predicate()) {
    if (Date.now() > deadline) {
      throw new Error(`timed out after ${timeoutMs}ms waiting for ${what}`);
    }
    await sleep(100);
  }
}

/** Build the driver's Reticulum instance over the UDP bus. */
async function driverInstance() {
  useNodeStamper();
  // Fresh storage per run: stale paths from earlier runs would replay old
  // announces and confuse discovery
  const storageDir = mkdtempSync(join(tmpdir(), "fbp-interop-"));
  const rns = new Reticulum({
    logLevel: process.env.FBP_JS_DEBUG ? "debug" : "error",
    storageAdapter: new FileStorageAdapter(storageDir),
  });
  const iface = new UDPInterface({
    name: "fbp-interop-driver",
    listenIp: "0.0.0.0",
    listenPort: DRIVER_PORT,
    forwardIp: "127.0.0.1",
    forwardPort: RUNTIME_PORT,
  });
  await iface.connect();
  rns.addInterface(iface, true);
  return rns;
}

/** §7: a 0x33 carrier resolves to its carried frame over link.request.
 * The fetch error propagates: a swallowed failure would surface as a bogus
 * opcode mismatch instead of the real cause. */
async function resolveCarried(link, payload) {
  const decoded = MicroMsgPack.decode(payload);
  if (Array.isArray(decoded) && decoded.length === 2 && decoded[0] === CMD_FRAME_REF
      && typeof decoded[1] === "string") {
    return await link.request(decoded[1]);
  }
  return payload;
}

/** The next inbound frame whose decoded opcode matches (0x33-carried frames
 * match their carried opcode per §7: the carrier references the reply). */
async function waitForFrame(link, frames, opcode, timeoutMs, what) {
  const deadline = Date.now() + timeoutMs;
  for (;;) {
    const idx = frames.findIndex((p) => {
      try {
        const decoded = MicroMsgPack.decode(p);
        if (Array.isArray(decoded) && decoded[0] === opcode) return true;
        // A 0x33 carrier may carry the frame being waited for. Resolve
        // via resolveCarried after the match
        if (Array.isArray(decoded) && decoded[0] === CMD_FRAME_REF) return true;
        return false;
      } catch {
        return false;
      }
    });
    if (idx !== -1) {
      const payload = frames[idx];
      frames.splice(idx, 1);
      return resolveCarried(link, payload);
    }
    if (Date.now() > deadline) {
      throw new Error(`timed out after ${timeoutMs}ms waiting for ${what}`);
    }
    await sleep(50);
  }
}

async function main() {
  // --- Spawn the runtime under test -------------------------------------
  // Unique node name per run: stale runtimes from failed runs announce
  // with older names and are ignored by the discovery filter
  const nodeName = `microflo-native-${process.pid}`;
  const runtime = spawn(RUNTIME_BIN, ["--rns-udp", String(RUNTIME_PORT)], {
    stdio: ["ignore", "pipe", "pipe"],
    env: { ...process.env, FBP_NODE_NAME: nodeName },
  });
  let runtimeLog = "";
  const chunkBuffers = new Map();
  if (runtime.stdout) {
    runtime.stdout.on("data", (d) => (runtimeLog += d));
  }
  if (runtime.stderr) {
    runtime.stderr.on("data", (d) => (runtimeLog += d));
  }
  const exited = new Promise((resolve) => runtime.on("exit", resolve));
  runtime.on("error", (err) => {
    console.error(`runtime spawn failed: ${err.message}`);
    process.exit(2);
  });

  const clientRns = await driverInstance();
  const clientIdentity = await Identity.generate();

  const failures = [];
  const check = (name, fn) => {
    try {
      fn();
    } catch (err) {
      failures.push(`${name}: ${err.message}`);
      console.error(`INTEROP FAIL ${name}: ${err.message}`);
    }
  };

  let link = null;
  try {
    // --- Discovery: the runtime's fbp.runtime announce (§3) -------------
    /** @type {{ destinationHash: Uint8Array, nodeName: string }|null} */
    let discovered = null;
    clientRns.transport.addEventListener("announce", (/** @type {any} */ event) => {
      if (discovered || !event.detail.appData) {
        return;
      }
      try {
        const decoded = decodeAnnounceAppData(event.detail.appData);
        // The FBP announce is addressed to its own destination: a
        // transport-internal (provisioning) announce carries a different
        // packet destination and is ignored
        if (
          decoded.protocolVersion === PROTOCOL_VERSION &&
          decoded.nodeName === nodeName &&
          Buffer.from(decoded.destinationHash).equals(
            Buffer.from(event.detail.destinationHash),
          )
        ) {
          discovered = {
            destinationHash: decoded.destinationHash,
            nodeName: decoded.nodeName,
          };
        }
      } catch {
        // Not an FBP announce. Ignore.
      }
    });
    await waitFor(
      () => discovered !== null,
      30_000,
      `the runtime's announce (runtime log: ${runtimeLog.slice(-200)})`,
    );
    check("announce", () => {
      assert.equal(discovered.nodeName, nodeName);
    });
    console.log(`INTEROP: announce discovered, nodeName ok (${nodeName})`);


    // --- Link establishment with zero-trust identity (§4) ---------------
    console.log("INTEROP: announcing hash:", Buffer.from(discovered.destinationHash).toString("hex"));
    const destination = await Destination.recalled(
      ANNOUNCE_ASPECT,
      discovered.destinationHash,
      clientRns,
    );
    console.log("INTEROP: recalled dest hash:", Buffer.from(destination.destinationHash).toString("hex"));
    // The frames listener attaches BEFORE the link request goes out: the
    // runtime sends the 0x02 auth response the moment the link establishes
    const frames = [];

    link = await destination.createLink();
    assert.equal(link.status, LinkStatus.ACTIVE);
    link.addEventListener("data", (/** @type {any} */ event) => {
      frames.push(event.detail.packet.payload);
    });
    // The client identifies itself (zero-trust identity, §4)
  await link.identify(clientIdentity);
    await waitFor(() => frames.length > 0, 15_000, "the auth response");
    const auth = decodeAuthResponse(frames[0]);
    check("handshake", () => {
      assert.equal(auth.cmd, CMD_AUTH_RESPONSE);
      assert.equal(auth.protocolVersion, PROTOCOL_VERSION);
      assert.equal(auth.capabilityMask & 0x01, 0x01); // GRAPH_READ
      assert.equal(auth.runtimeMetadata.planes, "ephemeral");
      assert.equal(auth.runtimeMetadata.value_model, "volvelle");
      assert.equal(auth.runtimeMetadata.type, "microflo");
    });
    console.log("INTEROP: handshake ok (version 2, planes ephemeral)");

    // --- Registry sync over the link (§6) -------------------------------
    await link.send(new Packet({
      packetType: PacketType.DATA,
      payload: encodeCompSyncReq("stale"),
    }));
    const manifest = decodeCompManifest(await waitForFrame(link, frames, CMD_COMP_MANIFEST, 15_000, "the registry manifest"));
    check("registry", () => {
      assert.equal(manifest.cmd, CMD_COMP_MANIFEST);
      assert.ok(Object.keys(manifest.entries).includes("math/Add"));
      assert.ok(Object.keys(manifest.entries).includes("flow/Gate"));
      assert.equal(manifest.entries["math/Add"].type, "elementary");
    });
    console.log(`INTEROP: registry manifest ok (${Object.keys(manifest.entries).length} components)`);

    // --- Graph sync: stale epoch answers with a servable baseline (§5) --
    await link.send(new Packet({
      packetType: PacketType.DATA,
      payload: encodeCrdtSyncReq(null, "0000", {}),
    }));
    const stale = decodeCrdtStaleEpoch(await waitForFrame(link, frames, CMD_CRDT_STALE_EPOCH, 15_000, "the stale-epoch reply"));
    check("graph-sync", () => {
      assert.equal(stale.cmd, CMD_CRDT_STALE_EPOCH);
      assert.notEqual(stale.newEpochId, "0000");
      // The empty main plane serves a real baseline (not the ephemeral
      // sentinel): the fetchable graph JSON
      assert.notEqual(stale.rnsResourceHash, "ephemeral");
    });
    const baseline = await link.request(stale.rnsResourceHash);
    const canonical = JSON.parse(new TextDecoder().decode(baseline));
    check("baseline", () => {
      assert.deepEqual(canonical.connections, []);
      assert.deepEqual(canonical.processes, {});
    });
    console.log("INTEROP: graph sync ok, baseline fetched over RNS Resource");

    // --- Run control: status starts stopped, start flips to running -----
    // START is fire-and-forget: lifecycle changes stream via telemetry (§7),
    // so ask for status right away and check the flip
    const beforeStatus = frames.length;
    await link.send(new Packet({
      packetType: PacketType.DATA,
      payload: encodeRunCtrl(0x04), // START
    }));
    await sleep(300);
    await link.send(new Packet({
      packetType: PacketType.DATA,
      payload: encodeGetStatus(),
    }));
    const status = decodeGetStatusRes(await waitForFrame(link, frames, CMD_GET_STATUS, 15_000, "the status reply"));
    check("run-control", () => {
      assert.equal(status.cmd, CMD_GET_STATUS);
      assert.equal(status.runState, 0x01); // RUNNING
      assert.equal(status.advertisedMask & 0x01, 0x01);
    });
    console.log("INTEROP: run control ok (started, status running)");

    // --- Unknown opcode: 0x17 UNKNOWN_COMMAND (§1) ----------------------
    await link.send(new Packet({
      packetType: PacketType.DATA,
      payload: MicroMsgPack.encode([0x7F]),
    }));
    const rejection = decodeOpRejected(await waitForFrame(link, frames, CMD_OP_REJECTED, 15_000, "the rejection"));
    check("unknown-opcode", () => {
      assert.equal(rejection.cmd, CMD_OP_REJECTED);
      assert.equal(rejection.detail.reason, REASON.UNKNOWN_COMMAND);
    });
    console.log("INTEROP: unknown-opcode rejection ok");
  } catch (err) {
    failures.push(`setup: ${err.message}`);
    console.error(`INTEROP FAIL: ${err.message}`);
  } finally {
    if (link) {
      await link.teardown().catch(() => {});
    }
    await clientRns.stop().catch(() => {});
    runtime.kill("SIGTERM");
    await Promise.race([exited, sleep(2000)]);
  }

  if (failures.length > 0 || process.env.FBP_DEBUG) {
    console.error(`INTEROP: ${failures.length} failure(s)`);
    console.error("runtime child log:");
    console.error(runtimeLog);
    process.exit(1);
  }
  console.log("INTEROP: all checks passed");
  process.exit(0);
}

main().catch((err) => {
  console.error(err);
  process.exit(2);
});
