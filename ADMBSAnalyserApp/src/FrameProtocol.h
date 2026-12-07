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
//   Stats / Data header (10 × 4 = 40 bytes):
//     [0]  marker          — must be 0xF0F0
//     [1]  index           — frame number
//     [2]  acqState        — 0=standby, 1=running, 2=moving
//     [3]  completedScans
//     [4]  width1          — single-scan (Image32Main) width
//     [5]  height1         — single-scan height
//     [6]  msgLength1      — single-scan body byte count (0 if not present)
//     [7]  width2          — accumulated (ImageBuff) width
//     [8]  height2         — accumulated height
//     [9]  msgLength2      — accumulated body byte count
//
//   Live header (5 × 4 = 20 bytes):
//     [0]  marker
//     [1]  index
//     [2]  width
//     [3]  height
//     [4]  msgLength       — pixel body byte count

#ifndef FRAME_PROTOCOL_H
#define FRAME_PROTOCOL_H

#include <vector>
#include <cstdint>
#include "ITransport.h"

static const int FRAME_MARKER = 0xF0F0;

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
    int index      = -999;
    int acqState   = 0;
    int activeScan = 0;
};

/// Read and parse the 40-byte stats header from the data channel.
/// Only the first four int32 fields are extracted; the remaining bytes
/// (image dimensions, lengths) are consumed but ignored.
StatsFrame readStatsFrame(ITransport &transport,
                          double timeout = 0.1);

// ---------------------------------------------------------------------------
// Data frame — result of readDataFrame()
// ---------------------------------------------------------------------------

struct DataFrame {
    enum Status {
        OK,
        Timeout,         ///< No bytes arrived (keep polling)
        PartialHeader,   ///< Incomplete 40-byte header
        InvalidMarker,   ///< Header marker was not 0xF0F0
        BodyReadError    ///< Could not read pixel body
    };
    Status status       = Timeout;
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

/// Read and parse a full data frame (40-byte header + two pixel bodies)
/// from the data channel.  Transparently handles zero-dim placeholder
/// frames: if the first header has both body lengths == 0, the function
/// polls for the real follow-up header (LabVIEW quirk, scan 2+).
DataFrame readDataFrame(ITransport &transport,
                        double headerTimeout     = 0.1,
                        double bodyTimeout       = 1.5,
                        double followUpTimeout   = 0.15,
                        int    maxFollowAttempts = 20);

// ---------------------------------------------------------------------------
// Live-data frame — result of readLiveFrame()
// ---------------------------------------------------------------------------

struct LiveFrame {
    enum Status {
        OK,
        Timeout,         ///< No bytes arrived
        PartialHeader,   ///< Incomplete 20-byte header
        InvalidMarker,   ///< Header marker was not 0xF0F0
        BodyReadError    ///< Could not read pixel body
    };
    Status status  = Timeout;
    int index      = 0;
    int width      = 0;
    int height     = 0;
    std::vector<char> pixels;
};

/// Read and parse a 20-byte live header + pixel body from the live-data channel.
LiveFrame readLiveFrame(ITransport &transport,
                        double timeout = 1.5);

#endif // FRAME_PROTOCOL_H
