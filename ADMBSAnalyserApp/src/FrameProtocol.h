// FrameProtocol.h
//
// Pure binary-frame parsing functions for the MB Scientific analyser protocol.
//
// All three functions (readStatsFrame, readDataFrame, readLiveFrame) operate
// on an ITransport and return plain structs.  They have NO EPICS, asyn, or
// NDArray dependencies, making them directly unit-testable with a MockTransport.
//
// Binary frame format — big-endian int32 fields:
//
//   Stats / Data header (11 × 4 = 44 bytes):
//     [0]  marker          — must be 0xF0F0
//     [1]  msgId           — id of the command this response answers
//     [2]  index           — frame number
//     [3]  acqState        — 0=standby, 1=running, 2=moving
//     [4]  completedScans
//     [5]  width1          — single-scan (Image32Main) width
//     [6]  height1         — single-scan height
//     [7]  msgLength1      — single-scan body byte count (0 if not present)
//     [8]  width2          — accumulated (ImageBuff) width
//     [9]  height2         — accumulated height
//     [10] msgLength2      — accumulated body byte count
//
//   Live header — same 44-byte template as the Stats/Data header above.
//   LabVIEW only exposes a single live image, so fields [5]-[7] (width1,
//   height1, msgLength1) describe it and fields [8]-[10] (width2, height2,
//   msgLength2, for the second/accumulated image) are always 0 and ignored.

#ifndef FRAME_PROTOCOL_H
#define FRAME_PROTOCOL_H

#include <vector>
#include <cstdint>
#include "ITransport.h"

static const int FRAME_MARKER = 0xF0F0;

/// Set this file's debug verbosity (same 0-5 scale as the rest of the driver's
/// DEBUG() macro). Kept independent of the driver's global `debug_level` so this
/// file has no EPICS/driver link dependency; the driver wires the two together
/// by calling this from set_debug_level(). Defaults to 0 (silent).
void setFrameProtocolDebugLevel(int level);

// ---------------------------------------------------------------------------
// Stats frame — result of readStatsFrame()
// ---------------------------------------------------------------------------

struct StatsFrame {
    enum Status {
        OK,
        Timeout,         ///< No bytes arrived (normal "not ready yet")
        PartialRead,     ///< Some bytes arrived but not a complete header
        InvalidMarker    ///< Header marker was not 0xF0F0
    };
    Status status  = Timeout;
    int msgId      = -1;
    int index      = -999;
    int acqState   = 0;
    int activeScan = 0;
};

/// Read and parse the 44-byte stats header from the data channel.
/// Only the first five int32 fields are extracted; the remaining bytes
/// (image dimensions, lengths) are consumed but ignored.
/// If expectedMsgId >= 0, any header whose msgId doesn't match is discarded and
/// the next one is read instead (up to maxStaleReads times) -- this drains a
/// backlog of already-superseded responses instead of returning stale data.
StatsFrame readStatsFrame(ITransport &transport,
                          double timeout = 0.1,
                          int expectedMsgId = -1,
                          int maxStaleReads = 200);

// ---------------------------------------------------------------------------
// Data frame — result of readDataFrame()
// ---------------------------------------------------------------------------

struct DataFrame {
    enum Status {
        OK,
        Timeout,         ///< No bytes arrived (keep polling)
        PartialHeader,   ///< Incomplete 44-byte header
        InvalidMarker,   ///< Header marker was not 0xF0F0
        InvalidBodyLength, ///< A body length was negative, implausibly large, or didn't match width*height*4
        BodyReadError    ///< Could not read pixel body
    };
    Status status       = Timeout;
    int msgId           = -1;
    int index           = -999;
    int acqState        = 0;
    int completedScans  = 0;
    // Image 1 — single-scan (Image32Main)
    int width1          = 0;
    int height1         = 0;
    std::vector<char> pixels1;
    // Image 2 — accumulated (ImageBuff)
    int width2          = 0;
    int height2         = 0;
    std::vector<char> pixels2;
};

/// Read and parse a full data frame (44-byte header + two pixel bodies)
/// from the data channel.  Transparently handles zero-dim placeholder
/// frames: if the first header has both body lengths == 0, the function
/// polls for the real follow-up header (LabVIEW quirk, scan 2+).
/// If expectedMsgId >= 0, any complete frame whose msgId doesn't match is
/// discarded and the next one is read instead (up to maxStaleReads times) --
/// drains a backlog of already-superseded responses instead of returning stale data.
DataFrame readDataFrame(ITransport &transport,
                        double headerTimeout     = 0.1,
                        double bodyTimeout       = 1.5,
                        double followUpTimeout   = 0.15,
                        int    maxFollowAttempts = 20,
                        int    expectedMsgId     = -1,
                        int    maxStaleReads     = 200);

// ---------------------------------------------------------------------------
// Live-data frame — result of readLiveFrame()
// ---------------------------------------------------------------------------

struct LiveFrame {
    enum Status {
        OK,
        Timeout,         ///< No bytes arrived
        PartialHeader,   ///< Incomplete 44-byte header
        InvalidMarker,   ///< Header marker was not 0xF0F0
        InvalidBodyLength, ///< Body length was negative, implausibly large, or didn't match width*height*4
        BodyReadError    ///< Could not read pixel body
    };
    Status status  = Timeout;
    int msgId      = -1;
    int index      = 0;
    int acqState   = 0;
    // Live Image
    int width      = 0;
    int height     = 0;
    std::vector<char> pixels;
};

/// Read and parse a 44-byte live header (same template as the data header,
/// second-image fields unused) + pixel body from the live-data channel.
LiveFrame readLiveFrame(ITransport &transport,
                        double timeout = 1.5);

#endif // FRAME_PROTOCOL_H
