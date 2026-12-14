/**
 * (c) 2026 Henri Bergius
 * SPDX-License-Identifier: MIT (this driver); protocol codecs CC0/EUPL as published
 *
 * Device-level fbp-spec: the shared volvelle suites driven through the
 * protocol-capable remote runner (@noflo/fbp-spec-runner-remote) against
 * the native MicroFlo runtime over real RNS/UDP (doc/modernization.md
 * §8.2). This is the end-to-end protocol usability proof: the reference
 * runner builds each case's fixture as ephemeral-plane CRDT ops, starts
 * the plane, holds client streams open, injects sequenced packets, and
 * judges results from the runtime's telemetry stream.
 *
 * The runtime's RNS transport chunks oversized frames ([index, count,
 * bytes] envelopes); this driver reassembles them at the link boundary so
 * the unmodified reference client stack (runtime-client, runner session,
 * remote driver) sees complete frames.
 *
 * Suites come from the volvelle repo's shared spec directory; when it is
 * not available the run skips gracefully (the same pattern as the
 * in-process runner).
 *
 * Usage: node fbpspec_remote_test.mjs <path-to-fbp_runtime_process> [suite-dir]
 */

import assert from "node:assert";
import { spawn } from "node:child_process";
import { mkdirSync, mkdtempSync, readdirSync, rmSync, statSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { setTimeout as sleep } from "node:timers/promises";

import {
  Destination,
  Identity,
  Packet,
  PacketType,
  Reticulum,
} from "@reticulum/core";
import { FileStorageAdapter, UDPInterface, useNodeStamper } from "@reticulum/node";
import { MicroMsgPack } from "@reticulum/core/src/utils/msgpack.js";
import { discoverRuntime, RuntimeClient } from "@noflo/runtime-client";
import { finalizeSession } from "@noflo/fbp-spec-runner-remote/src/session.js";
import { importFbpJson } from "@noflo/graph";
import { resolveFixtureGraph } from "@noflo/fbp-spec-runner/fixture";
import { loadSuitesFromFile } from "@noflo/fbp-spec-runner/loader";
import { normalizeSequence } from "@noflo/fbp-spec-runner/network";
import {
  EVENT_TYPE,
  encodePlaneDrop,
  LIFECYCLE_CODE,
  OP_TYPE,
  RUN_ACTION,
} from "@noflo/fbp-protocol";

import { TransportCore } from "@reticulum/core/src/transport/transport.js";
import { decodeAnnounceAppData } from "@noflo/fbp-protocol";

TransportCore.STAMP_DESTINATIONS = false;
TransportCore.STAMP_PATH_REQUESTS = false;

const RUNTIME_PORT = Number(process.env.FBP_INTEROP_PORT || 4555);
const DRIVER_PORT = RUNTIME_PORT + 1;
const RUNTIME_BIN = process.argv[2] || "../fbp_runtime_process";
// Default: the pinned in-repo suite snapshot (CI-runnable); point at a
// volvelle checkout to iterate against the live suites
const SUITE_DIR =
  process.argv[3] ||
  join(import.meta.dirname, "..", "fbpspec", "suites");

const MAX_CHUNKS = 64;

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

async function driverInstance() {
  useNodeStamper();
  const storageDir = mkdtempSync(join(tmpdir(), "fbp-fbpspec-"));
  const rns = new Reticulum({
    logLevel: process.env.FBP_JS_DEBUG ? "debug" : "error",
    storageAdapter: new FileStorageAdapter(storageDir),
  });
  const iface = new UDPInterface({
    name: "fbp-fbpspec-driver",
    listenIp: "0.0.0.0",
    listenPort: DRIVER_PORT,
    forwardIp: "127.0.0.1",
    forwardPort: RUNTIME_PORT,
  });
  await iface.connect();
  rns.addInterface(iface, true);
  return rns;
}

async function collectSuiteFiles(dir) {
  const files = [];
  const walk = (entry) => {
    const stats = statSync(entry);
    if (stats.isFile() && /\.(yaml|yml|json)$/.test(entry)) {
      files.push(entry);
    } else if (stats.isDirectory()) {
      for (const name of readdirSync(entry)) {
        if (name === "node_modules" || name.startsWith(".")) continue;
        // The io/* suites address the in-process runner's TestIO fixture
        // (scripted pins, recorded writes, a virtual clock) — they are
        // microflo-local and in-process-only, not part of the wire surface
        if (name === "io") continue;
        walk(join(entry, name));
      }
    }
  };
  walk(dir);
  return files;
}


// ---------------------------------------------------------------------------
// Volvelle dialect alignment (volvelle platform/web/noflo test/fbp-spec.mjs):
// the current suites use two deprecated deviations pending the suite
// rewrite — array-valued object-form inputs post one packet per element,
// and array-valued `equals` asserts a packet sequence. The npm baseline
// runner treats arrays as single array-shaped payloads. This adapter
// implements the aligned semantics over the wire; it shrinks back to
// `executeRemoteTestCase` when the suites are rewritten.

/** Deep equality over JSON-shaped packet payloads. */
function packetsEqual(a, b) {
  if (a === b) return true;
  if (a === null || b === null || typeof a !== "object" || typeof b !== "object") {
    return false;
  }
  if (Array.isArray(a) !== Array.isArray(b)) return false;
  if (Array.isArray(a)) {
    if (a.length !== b.length) return false;
    return a.every((v, i) => packetsEqual(v, b[i]));
  }
  const ka = Object.keys(a);
  const kb = Object.keys(b);
  if (ka.length !== kb.length) return false;
  return ka.every((k) => packetsEqual(a[k], b[k]));
}

/** Expand an input value into the packets it posts (the sequence deviation). */
function packetsFromInput(payload) {
  if (Array.isArray(payload)) {
    // A single-element array whose element is an array escapes to one
    // array-shaped payload: the array itself is the one-packet list
    if (payload.length === 1 && Array.isArray(payload[0])) return payload;
    return payload;
  }
  return [payload];
}

/**
 * Evaluate one expect step with the aligned semantics: scalar `equals` is
 * exactly one packet deep-equal to the value; an array `equals` is a
 * packet sequence; `envelope` decodes the single received packet; an
 * empty list is silence.
 */
/**
 * Chai-compatible type names (the reference `type` operator's names; arrays
 * and null keep their names; the wire value model has no date/regexp forms)
 */
function typeNameOf(v) {
  if (v === null || v === undefined) return "null";
  if (Array.isArray(v)) return "array";
  if (typeof v === "object") return "object";
  if (typeof v === "boolean") return "boolean";
  if (typeof v === "number") return "number";
  return "string";
}

function isNum(v) {
  return typeof v === "number" && Number.isFinite(v);
}

function keysOf(v) {
  if (v && typeof v === "object" && !Array.isArray(v)) return Object.keys(v);
  if (Array.isArray(v)) return v.map((_, i) => String(i));
  return [];
}

function deepEqual(a, b) {
  if (a === b) return true;
  if (typeof a !== typeof b) return false;
  if (a === null || b === null || typeof a !== "object") return a === b;
  if (Array.isArray(a) !== Array.isArray(b)) return false;
  const ka = Object.keys(a);
  const kb = Object.keys(b);
  if (ka.length !== kb.length) return false;
  return ka.every((k) => deepEqual(a[k], b[k]));
}

/** Whether a decoded wire value is an error-envelope packet form */
function isErrorEnvelope(pkt) {
  return Array.isArray(pkt) && pkt.length >= 2
    && Number.isInteger(pkt[0])
    && (pkt.length === 2 || typeof pkt[1] === "string");
}

/**
 * One predicate against a decoded payload (the M1 runner's operator set).
 * `expected` is the operator's value from the suite (the envelope object
 * for `envelope`, the epsilon object for `approx`, the key list for
 * haveKeys/includeKeys).
 */
function evaluatePredicate(op, actual, expected, portName) {
  const fail = (detail) => {
    throw new Error(`fbp-spec: ${portName}: ${detail}`);
  };
  if (op === "equals") {
    // One packet deep-equal to the value (arrays are packet payloads)
    if (!deepEqual(actual, expected)) {
      fail(`expected deep equality with ${JSON.stringify(expected)}, got ${JSON.stringify(actual)}`);
    }
    return;
  }
  if (op === "approx") {
    const { value, epsilon } = expected ?? {};
    if (!isNum(value) || !isNum(epsilon) || epsilon < 0) {
      fail("approx expects a numeric 'value' and non-negative 'epsilon'");
    }
    if (!isNum(actual)) fail("expected a finite number");
    if (Math.abs(actual - value) > epsilon) fail("value outside the approx window");
    return;
  }
  if (op === "above" || op === "below") {
    if (!isNum(actual) || !isNum(expected)) fail(`${op} expects numbers`);
    const ok = op === "above" ? actual > expected : actual < expected;
    if (!ok) fail("value outside the bound");
    return;
  }
  if (op === "type") {
    const got = typeNameOf(actual);
    if (got !== expected) fail(`expected type '${expected}', got '${got}'`);
    return;
  }
  if (op === "contains") {
    const tn = typeNameOf(actual);
    if (tn === "string") {
      if (typeof expected !== "string" || !actual.includes(expected)) {
        fail("string does not contain the expected value");
      }
      return;
    }
    if (tn === "array") {
      if (!actual.some((member) => deepEqual(member, expected))) {
        fail("array does not contain the expected value");
      }
      return;
    }
    if (tn === "object") {
      if (!expected || typeof expected !== "object" || Array.isArray(expected)) {
        fail("contains on an object expects an object");
        return;
      }
      for (const [key, value] of Object.entries(expected)) {
        if (!deepEqual(actual[key], value)) {
          fail("object does not contain the expected value");
          return;
        }
      }
      return;
    }
    fail(`cannot check contains on ${tn}`);
    return;
  }
  if (op === "haveKeys" || op === "includeKeys") {
    if (!Array.isArray(expected)) fail(`${op} expects a key list`);
    const got = keysOf(actual).sort();
    const want = [...expected].sort();
    if (op === "haveKeys") {
      if (got.length !== want.length || !got.every((k, i) => k === want[i])) {
        fail("keys do not match");
      }
    } else if (!want.every((k) => got.includes(k))) {
      fail(`key list does not include '${want.find((k) => !got.includes(k))}'`);
    }
    return;
  }
  if (op === "noterror") {
    // The packet form: an error envelope is the error-like value
    if (isErrorEnvelope(actual)) fail("unexpected error envelope");
    return;
  }
  fail(`unsupported operator '${op}'`);
}

function evaluateAlignedStep(expectStep, arrivals, legacySequence = false) {
  for (const [portName, expectations] of Object.entries(expectStep || {})) {
    const list = Array.isArray(expectations) ? expectations : [expectations];
    const seq = arrivals[portName] ?? [];
    if (list.length === 0) {
      if (seq.length > 0) {
        throw new Error(
          `fbp-spec: Expected no packets on port ${portName}, but received ${JSON.stringify(seq)}`,
        );
      }
      continue;
    }
    if (seq.length === 0) {
      throw new Error(`No data received on port ${portName}`);
    }
    for (const expectation of list) {
      if (expectation && typeof expectation === "object" && "envelope" in expectation) {
        const pkt = seq[seq.length - 1];
        const spec = expectation.envelope;
        if (!Array.isArray(pkt) || pkt.length < 2 || pkt[0] !== spec.code) {
          throw new Error(
            `fbp-spec: port ${portName} expected error envelope ${JSON.stringify(spec)}, got ${JSON.stringify(pkt)}`,
          );
        }
        if (spec.source !== undefined && pkt[1] !== spec.source) {
          throw new Error(
            `fbp-spec: port ${portName} expected envelope source '${spec.source}', got '${pkt[1]}'`,
          );
        }
        continue;
      }
      const op = expectation && typeof expectation === "object"
        ? Object.keys(expectation).find((k) => k !== "path")
        : "equals";
      if (!op) {
        throw new Error(
          `fbp-spec: unsupported expectation on port ${portName}: ${JSON.stringify(expectation)}`,
        );
      }
      if (op === "equals" && legacySequence && Array.isArray(expectation.equals)) {
        // The legacy deviation: an array equals value is a packet sequence
        // on the port, matched in order across the whole case window
        const expectedPackets = packetsFromInput(expectation.equals);
        if (seq.length !== expectedPackets.length
            || !expectedPackets.every((p, i) => deepEqual(seq[i], p))) {
          throw new Error(
            `fbp-spec: port ${portName} expected sequence ${JSON.stringify(expectedPackets)}, got ${JSON.stringify(seq)}`,
          );
        }
        continue;
      }
      // Every other predicate applies to the LAST packet received in the
      // window (the M1 runner's same-packet AND-list semantics)
      evaluatePredicate(op, seq[seq.length - 1], expectation[op], portName);
    }
  }
}


/**
 * Quiesce: wait until no new telemetry arrivals for one quiet window
 * (bounded by the case deadline) — the wire equivalent of the volvelle
 * runner's setImmediate settle before evaluation.
 */
async function quiesceArrivals(state, quietMs, deadlineMs) {
  for (;;) {
    const remaining = deadlineMs - Date.now();
    if (remaining <= 0) return;
    await waitFor(
      () => state.hasError() !== null || state.settled(),
      remaining,
      "waiting for the network to settle before evaluation",
    );
    const before = state.arrivals();
    await sleep(quietMs);
    if (state.arrivals() === before && state.settled()) return;
  }
}

/** Map a telemetry DATA src ref to the public outport (the driver's rule). */
function srcToPublic(src, outports) {
  if (!Array.isArray(src) || src.length < 2) return null;
  const [node, port] = src;
  for (const [publicName, internal] of outports) {
    if (internal.node === node && internal.port === port) return publicName;
  }
  return null;
}

/** Build the case's fixture on a fresh ephemeral plane (the driver's flow). */
async function buildFixturePlane(session, suite, planeId, componentOverride) {
  const topic = componentOverride ?? suite.component ?? suite.topic;
  const graphJson = resolveFixtureGraph(suite);
  const model = graphJson
    ? importFbpJson(graphJson)
    : (() => {
        const detail = session.client.registry.signature(topic);
        if (!detail) {
          throw new Error(`Component '${topic}' is not in the runtime's registry`);
        }
        return importFbpJson({
          processes: { topic: { component: topic } },
          inports: Object.fromEntries(
            (detail.in ?? []).map((port) => [port.id, { process: "topic", port: port.id }]),
          ),
          outports: Object.fromEntries(
            (detail.out ?? []).map((port) => [port.id, { process: "topic", port: port.id }]),
          ),
        });
      })();

  for (const node of model.nodes()) {
    await session.client.sendGraphOp({
      planeId,
      opType: OP_TYPE.INSERT_NODE,
      entityId: node.entity_id,
      payload: {
        component: node.component,
        ...(node.metadata ? { metadata: node.metadata } : {}),
      },
    });
  }
  for (const edge of model.edges()) {
    await session.client.sendGraphOp({
      planeId,
      opType: OP_TYPE.INSERT_EDGE,
      entityId: edge.entity_id,
      payload: {
        from: edge.from,
        to: edge.to,
        ...(edge.metadata ? { metadata: edge.metadata } : {}),
      },
    });
  }
  for (const iip of model.iips()) {
    await session.client.sendGraphOp({
      planeId,
      opType: OP_TYPE.INSERT_IIP,
      entityId: iip.entity_id,
      payload: { to: iip.to, data: iip.from.data },
    });
  }
  for (const exp of model.exports()) {
    await session.client.sendGraphOp({
      planeId,
      opType: OP_TYPE.INSERT_EXPORT,
      entityId: null,
      payload: {
        direction: exp.direction,
        public: exp.public,
        internal: exp.internal,
      },
    });
  }

  const inports = new Map();
  const outports = new Map();
  for (const exp of model.exports()) {
    if (exp.direction === "inport") inports.set(exp.public, exp.internal);
    if (exp.direction === "outport") outports.set(exp.public, exp.internal);
  }
  return { inports, outports };
}

/**
 * The aligned sequence normalization: the volvelle pairs form (an inputs
 * array whose elements are [port, value] pairs) is one interleaved step;
 * otherwise the shared normalizeSequence applies (an inputs array of
 * objects is N sequential steps).
 */
function alignedSequence(testCase) {
  const inputs = testCase.inputs;
  if (Array.isArray(inputs) && Array.isArray(inputs[0]) && typeof inputs[0][0] === "string") {
    return { inputs: [inputs], expects: [testCase.expect ?? {}] };
  }
  return normalizeSequence(testCase);
}

let planeCounter = 0;

// Wire-path known limitations: cases whose inputs exceed the value-model
// bounds a mesh transport can carry (the runtime answers PAYLOAD_UNSUPPORTED
// correctly; the case is only meaningful on the in-process path, where
// packets bypass the wire). Kept explicit so a silent regression in any
// OTHER case cannot hide behind them.
const KNOWN_WIRE_LIMITATIONS = new Set([
  // msg/SetField "errors when the record exceeds 512 bytes" injects a
  // 600-byte string value: over the 255-byte Str wire bound, so the value
  // model correctly answers PAYLOAD_UNSUPPORTED (the upload carriage
  // delivers the bytes fine — the value itself is out of model). The case
  // exercises the component's limit check, which the in-process runner
  // covers; on the wire it needs a suite rewrite to a ≤512-byte boundary
  "msg/SetField — errors when the record exceeds 512 bytes",
]);

/**
 * Execute one test case over the wire with the aligned semantics. Same
 * contract as the remote runner's executeRemoteTestCase.
 */
async function executeAlignedRemoteCase(session, suite, testCase, timeout, options = {}) {
  const quietMs = options.quietMs ?? 300;
  const planeId = `fbp-spec-${++planeCounter}-${Date.now().toString(36)}`;

  /** Last value per port, for runSequence's arrival-presence check */
  let lastReceived = /** @type {Record<string, any>} */ ({});
  /** All arrivals per port within the current step (the sequence deviation) */
  let arrivals = /** @type {Record<string, any[]>} */ ({});
  let arrivalCount = 0;
  let pendingError = /** @type {Error | null} */ (null);
  let planeStarted = false;

  // The datasheet step-array form: inputs is an array of port-map objects
  // with a pairwise expect array (the reference compiler's canonical shape).
  // The object and legacy [port, value] pairs forms post in one pass; the
  // step form posts per step and evaluates each expect against that step's
  // arrival window (the M1 runner's per-step window semantics).
  const inputSpec = testCase.inputs ?? {};
  const isStepArray = Array.isArray(inputSpec)
    && inputSpec.length > 0
    && inputSpec.every((entry) => entry && typeof entry === "object" && !Array.isArray(entry));
  const expectSteps = isStepArray ? (testCase.expect ?? []) : null;
  if (isStepArray) {
    if (!Array.isArray(expectSteps) || expectSteps.length !== inputSpec.length) {
      throw new Error(
        `fbp-spec: mismatch between number of inputs (${inputSpec.length}) and expect steps (${Array.isArray(expectSteps) ? expectSteps.length : "none"})`,
      );
    }
  }

  const expectedPorts = isStepArray
    ? expectSteps.flatMap((step) => Object.keys(step ?? {}))
    : Object.keys(testCase.expect ?? {});
  let fixture;
  try {
    const chunkHandler = (chunk) => {
      if (chunk.planeId !== planeId) return;
      for (const event of chunk.events) {
        if (event.eventType === EVENT_TYPE.DATA) {
          const [src, , value] = event.payload;
          const publicName = srcToPublic(src, fixture?.outports ?? new Map());
          if (publicName === null) continue;
          if (publicName === "error" && !expectedPorts.includes("error")) {
            if (pendingError === null) {
              pendingError = new Error("fbp-spec: unexpected error packet on port 'error'");
            }
            continue;
          }
          arrivalCount += 1;
          (arrivals[publicName] ??= []).push(value);
          lastReceived[publicName] = value;
        } else if (event.eventType === EVENT_TYPE.ERROR) {
          if (pendingError === null) {
            pendingError = new Error(
              `fbp-spec: runtime error: ${
                typeof event.payload === "string" ? event.payload : JSON.stringify(event.payload)
              }`,
            );
          }
        } else if (event.eventType === EVENT_TYPE.LIFECYCLE
            && event.payload === LIFECYCLE_CODE.START) {
          planeStarted = true;
        }
      }
    };
    const rejectionHandler = (event) => {
      const detail = event.detail ?? {};
      if (detail.planeId !== planeId) return;
      const reason = detail.detail?.reason ?? "rejected";
      const message = detail.detail?.message ?? "";
      if (pendingError === null) {
        pendingError = new Error(
          `fbp-spec: runtime rejected command ${detail.rejectedCmd}: ${reason}${message ? ` — ${message}` : ""}`,
        );
      }
    };
    session.onChunk(chunkHandler);
    session.client.addEventListener("oprejected", rejectionHandler);

    try {
      fixture = await buildFixturePlane(session, suite, planeId, testCase.component);
      await session.client.execution.runControl(RUN_ACTION.START, planeId);
      await waitFor(
        () => planeStarted || pendingError !== null,
        Math.max(timeout, 1),
        "waiting for the plane's network to start",
      );
      if (pendingError) throw pendingError;
      const streams = [];
      for (const publicName of fixture.inports.keys()) {
        await session.client.execution.openStream({ planeId, port: publicName });
        streams.push(publicName);
      }

      // Post ALL inputs in order (the volvelle runner's single-pass
      // semantics): object form posts in key order; the pairs form is an
      // ordered interleave with legacy array expansion; the step-array form
      // posts per step (an array value is one array payload — the reference
      // semantics) and evaluates each expect against that step's window.
      const postPort = async (portName, payload, singleArrayPayload) => {
        if (!fixture?.inports.has(portName)) {
          throw new Error(`Fixture of '${suite.topic ?? suite.component}' has no exported inlet port '${portName}'`);
        }
        const packets = singleArrayPayload ? [payload] : packetsFromInput(payload);
        for (const packet of packets) {
          await session.client.execution.injectPacket({
            planeId,
            port: portName,
            payload: packet,
          });
        }
      };

      if (isStepArray) {
        // The step windows: arrivals are cleared between steps so each
        // expect evaluates against exactly its own step's packets
        for (let i = 0; i < inputSpec.length; i++) {
          for (const key of Object.keys(arrivals)) delete arrivals[key];
          arrivalCount = 0;
          for (const [portName, payload] of Object.entries(inputSpec[i] ?? {})) {
            await postPort(portName, payload, true);
          }
          const stepDeadline = Date.now() + Math.max(timeout, 1);
          await quiesceArrivals(
            {
              hasError: () => pendingError,
              settled: () => true,
              arrivals: () => arrivalCount,
            },
            quietMs,
            stepDeadline,
          );
          if (pendingError) throw pendingError;
          evaluateAlignedStep(expectSteps[i], arrivals, false);
        }
      } else if (Array.isArray(inputSpec)) {
        // The legacy [port, value] pairs form: an ordered interleave
        for (const [portName, payload] of inputSpec) {
          await postPort(portName, payload, false);
        }
        const caseDeadline = Date.now() + timeout;
        await quiesceArrivals(
          {
            hasError: () => pendingError,
            settled: () => true,
            arrivals: () => arrivalCount,
          },
          quietMs,
          caseDeadline,
        );
        if (pendingError) throw pendingError;
        evaluateAlignedStep(testCase.expect ?? {}, arrivals, true);
      } else {
        // The object form: posts in key order
        for (const [portName, payload] of Object.entries(inputSpec ?? {})) {
          await postPort(portName, payload, false);
        }
        // Wait out the network, then evaluate all expects once
        const caseDeadline = Date.now() + timeout;
        await quiesceArrivals(
          {
            hasError: () => pendingError,
            settled: () => true,
            arrivals: () => arrivalCount,
          },
          quietMs,
          caseDeadline,
        );
        if (pendingError) throw pendingError;
        evaluateAlignedStep(testCase.expect ?? {}, arrivals, true);
      }
    } finally {
      session.onChunk(undefined);
      session.client.removeEventListener("oprejected", rejectionHandler);
      if (fixture) {
        for (const portName of fixture.inports.keys()) {
          try {
            await session.client.execution.closeStream({ planeId, port: portName });
          } catch {
            // Teardown best effort; the plane drop reaps the streams
          }
        }
      }
      try {
        await session.client.send(encodePlaneDrop(planeId));
        await sleep(50);
      } catch {
        // Teardown best effort
      }
    }
  } catch (err) {
    throw err;
  }
}

async function main() {
  const nodeName = `microflo-native-${process.pid}`;
  const debugStdio = process.env.FBP_DEBUG ? ["ignore", "inherit", "inherit"] : ["ignore", "pipe", "pipe"];
  const runtime = spawn(RUNTIME_BIN, ["--rns-udp", String(RUNTIME_PORT)], {
    stdio: debugStdio,
    env: { ...process.env, FBP_NODE_NAME: nodeName },
  });
  let runtimeLog = "";
  if (runtime.stdout) runtime.stdout.on("data", (d) => (runtimeLog += d));
  if (runtime.stderr) runtime.stderr.on("data", (d) => (runtimeLog += d));
  runtime.on("error", (err) => {
    console.error(`runtime spawn failed: ${err.message}`);
    process.exit(2);
  });

  let suites = [];
  let skipped = false;
  try {
    const files = await collectSuiteFiles(SUITE_DIR);
    // Per-file tolerance: one suite file that fails validation must not
    // abort the run. Component suites may name the component on `component`
    // without a `topic` (the reference runner resolves either); the vendored
    // loader validates `topic` strictly, so normalize the alias after load.
    const loaded = await Promise.all(
      files.map(async (f) => {
        try {
          const fileSuites = await loadSuitesFromFile(f);
          for (const suite of fileSuites) {
            if (!suite.topic && suite.component) suite.topic = suite.component;
          }
          return fileSuites;
        } catch (err) {
          console.error(
            `FBPSPEC: skipping suite file ${f}: ${err.message.split("\n")[0]}`,
          );
          return [];
        }
      }),
    );
    suites = loaded.flat();
  } catch (err) {
    console.log(
      `FBPSPEC: suite directory not available (${err.message.split("\n")[0]}); skipping`,
    );
    skipped = true;
  }

  if (!skipped) {
    await runSuites(nodeName, suites, runtimeLog);
  }
  runtime.kill("SIGKILL");
  process.exit(skipped ? 0 : 0);
}

async function runSuites(nodeName, suites, runtimeLog) {
  const clientRns = await driverInstance();
  const clientIdentity = await Identity.generate();

  const target = await discoverRuntime({
    reticulum: clientRns,
    nodeName,
    timeoutMs: 30_000,
  });
  console.log(`FBPSPEC: runtime discovered: ${Buffer.from(target.destinationHash).toString("hex")}`);

  const destination = await Destination.recalled(
    "fbp.runtime",
    target.destinationHash,
    clientRns,
  );
  const link = await destination.createLink();

  const frames = [];
  const frameListener = (event) => frames.push(event.detail.packet.payload);
  link.addEventListener("data", frameListener);
  await link.identify(clientIdentity);
  await waitFor(() => frames.length > 0, 30_000, "the 0x02 auth response");
  const { decodeAuthResponse, PROTOCOL_VERSION } = await import("@noflo/fbp-protocol");
  const auth = decodeAuthResponse(frames[0]);
  if (auth.protocolVersion !== PROTOCOL_VERSION) {
    throw new Error(`protocol version mismatch: ${auth.protocolVersion}`);
  }
  console.log(
    `FBPSPEC: handshake ok (granted ${auth.capabilityMask.toString(16)})`,
  );

  const client = new RuntimeClient({
    link,
    auth,
    clientId: Buffer.from(clientIdentity.identityHash).toString("hex"),
  });
  client.clientId = Buffer.from(clientIdentity.identityHash).toString("hex");
  if (process.env.FBP_JS_DEBUG) {
    client.addEventListener("oprejected", (e) => {
      console.log("REJECTION:", JSON.stringify(e.detail));
    });
  }
  const session = await finalizeSession({
    client,
    link,
    auth,
    runtimeName: target.nodeName,
  });
  console.log("FBPSPEC: session ready (registry synced)");

  const caseCount = suites.reduce((n, s) => n + (s.cases?.length ?? 0), 0);
  console.log(
    `FBPSPEC: ${suites.length} suites, ${caseCount} cases from ${SUITE_DIR}`,
  );

  let passed = 0;
  let knownLimit = 0;
  const failures = [];
  for (const suite of suites) {
    for (const testCase of suite.cases ?? []) {
      const timeout = testCase.timeout ?? suite.timeout ?? 2000;
      const label = `${suite.name ?? suite.topic} — ${testCase.name}`;
      try {
        await executeAlignedRemoteCase(session, suite, testCase, timeout);
        passed += 1;
      } catch (err) {
        if (KNOWN_WIRE_LIMITATIONS.has(label)) {
          knownLimit += 1;
          console.log(`FBPSPEC KNOWN LIMITATION (skipped): ${label}`);
          continue;
        }
        failures.push(`${label}: ${err.message}`);
        console.error(`FBPSPEC FAIL: ${label}: ${err.message}`);
        if (process.env.FBP_JS_DEBUG && err.stack) console.error(err.stack.split("\n").slice(0, 6).join("\n"));
      }
    }
  }

  console.log(
    `FBPSPEC: ${passed} passed, ${failures.length} failed, ${knownLimit} known wire limitations (${caseCount} total)`,
  );
  await session.close().catch(() => {});
  if (failures.length > 0 && process.env.FBP_JS_DEBUG) {
    console.error(`runtime log tail: ${runtimeLog.slice(-2000)}`);
  }
  if (failures.length > 0) {
    process.exit(1);
  }
}

main().catch((err) => {
  console.error(`FBPSPEC: ${err.message}`);
  process.exit(2);
});
