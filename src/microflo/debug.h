/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2013-2018 Jon Nordby <jononor@gmail.com>
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Debug event vocabulary. The codes below are the engine/IO set that
 * remains after the legacy command stream was removed; the FBP 2.0
 * runtime (doc/modernization.md M4) replaces this path with telemetry.
 */

#ifndef MICROFLO_DEBUG_H
#define MICROFLO_DEBUG_H

enum DebugLevel {
    DebugLevelInvalid = 0,
    DebugLevelError = 1,
    DebugLevelInfo = 2,
    DebugLevelDetailed = 3,
    DebugLevelVeryDetailed = 4,
    DebugLevelMax = 255
};

enum DebugId {
    DebugInvalidComponentUsed = 0,

    // Network operation failures
    DebugAddNodeInvalidInstance = 10,
    DebugAddNodeInvalidParent = 11,
    DebugComponentSendInvalidPort = 12,
    DebugNetworkConnectInvalidNodes = 13,
    DebugRemoveNodeInvalidInstance = 14,
    DebugSendMessageInvalidNode = 15,
    DebugSubscribePortInvalidNode = 16,
    DebugSubscribePortInvalidPort = 17,

    // IO failures
    DebugIoOperationNotImplemented = 20,
    DebugIoFailure = 21
};

#endif // MICROFLO_DEBUG_H
