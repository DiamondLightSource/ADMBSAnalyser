// FrameProtocol.cpp
//
// Binary frame parsing for the MB Scientific analyser data protocol.
// No EPICS / asyn / NDArray dependencies.

#include "FrameProtocol.h"
#include <arpa/inet.h>   // ntohl
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

// ---------------------------------------------------------------------------
// Internal helpers
// ---------------------------------------------------------------------------

static const size_t DATA_HEADER_BYTES = 44;

// Debug verbosity, set via setFrameProtocolDebugLevel(). Kept module-local (not
// the driver's global debug_level) so this file stays free of EPICS dependencies.
static int g_debugLevel = 0;

void setFrameProtocolDebugLevel(int level)
{
    g_debugLevel = level;
}

// Mirrors the driver-wide DEBUG(level, message) macro (timestamp + level gate),
// without needing epicsTime, so this file remains link-independent of EPICS.
#define FP_DEBUG(level, fmt, ...) do { \
    if (g_debugLevel >= (level)) { \
        std::time_t fp_now = std::time(nullptr); \
        struct tm fp_tm; \
        localtime_r(&fp_now, &fp_tm); \
        char fp_ts[20]; \
        std::strftime(fp_ts, sizeof(fp_ts), "%Y-%m-%d %H:%M:%S", &fp_tm); \
        fprintf(stderr, "%s " fmt "\n", fp_ts, ##__VA_ARGS__); \
    } \
} while (0)

// Unpack a big-endian int32 from a byte offset within a buffer.
static int be32(const char *buf, size_t byteOffset = 0)
{
    uint32_t v;
    std::memcpy(&v, buf + byteOffset, 4);
    return (int)(int32_t)ntohl(v);
}

// Debug aid: dump whatever bytes were actually read, raw and as big-endian int32s,
// so a changed/unexpected LabVIEW response format can be inspected directly.
// Gated at level 4 (very verbose); the string building below is skipped entirely
// when disabled, so this costs nothing at the driver's normal debug levels.
static void dumpRawBuffer(const char *label, const char *buf, size_t nread)
{
    if (g_debugLevel < 4) return;

    std::string hex;
    hex.reserve(nread * 3);
    char tmp[16];
    for (size_t i = 0; i < nread; ++i) {
        snprintf(tmp, sizeof(tmp), " %02x", (unsigned char)buf[i]);
        hex += tmp;
    }

    std::string ints;
    for (size_t i = 0; i + 4 <= nread; i += 4) {
        snprintf(tmp, sizeof(tmp), " %d", be32(buf, i));
        ints += tmp;
    }

    FP_DEBUG(4, "%s: read %zu byte(s), raw:%s\n%s: as int32 (big-endian):%s",
             label, nread, hex.c_str(), label, ints.c_str());
}

// ---------------------------------------------------------------------------
// Internal: parse all 10 fields of a 44-byte header into a RawHeader.
// ---------------------------------------------------------------------------

struct RawHeader {
    bool    valid;
    int     marker, msgId, index, acqState, completedScans;
    int     width1, height1, len1;
    int     width2, height2, len2;
};

static RawHeader parseDataHeader(const char *buf)
{
    RawHeader h;
    h.marker         = be32(buf,  0);
    h.msgId          = be32(buf,  4);
    h.index          = be32(buf,  8);
    h.acqState       = be32(buf, 12);
    h.completedScans = be32(buf, 16);
    h.width1         = be32(buf, 20);
    h.height1        = be32(buf, 24);
    h.len1           = be32(buf, 28);
    h.width2         = be32(buf, 32);
    h.height2        = be32(buf, 36);
    h.len2           = be32(buf, 40);
    h.valid          = (h.marker == FRAME_MARKER);
    return h;
}

// Read and parse a single 44-byte header. Handles the raw-buffer dump and all
// diagnostic logging so readStatsFrame() (which only needs the header, no body)
// and readOneDataFrame()'s initial/follow-up reads all share this instead of
// each duplicating the same read-classify-parse sequence.
static DataFrame::Status readOneHeader(ITransport &transport, double timeout,
                                       const char *context, RawHeader &outHeader)
{
    std::vector<char> hdrBuf(DATA_HEADER_BYTES, 0);
    size_t total = 0;

    // Accumulate across multiple read() calls instead of giving up on the first short
    // read: a slow or fragmented TCP stream can legitimately deliver the 44-byte header
    // split across several reads, and discarding a partial read desynchronises the
    // stream (the remaining bytes of this header get misparsed as the start of the next
    // one). Bounded retry count, each using the same per-call timeout budget.
    static const int maxPartialRetries = 5;
    for (int attempt = 0; attempt <= maxPartialRetries && total < DATA_HEADER_BYTES; ++attempt) {
        size_t nread = 0;
        TransportStatus s = transport.read(hdrBuf.data() + total, DATA_HEADER_BYTES - total,
                                           timeout, &nread);
        if (nread > 0) {
            dumpRawBuffer(context, hdrBuf.data() + total, nread);
            total += nread;
            continue;
        }
        if (total == 0) {
            // Nothing at all arrived on the very first attempt -- normal "not ready yet"
            // polling condition, not a partial read.
            FP_DEBUG(2, "%s: read timed out (0 bytes, transport status=%d)", context, (int)s);
            return (s == TransportTimeout) ? DataFrame::Timeout : DataFrame::PartialHeader;
        }
        break;  // had some bytes already, but nothing more arrived this attempt
    }

    if (total != DATA_HEADER_BYTES) {
        FP_DEBUG(1, "%s: partial header, got %zu/%zu bytes", context, total, DATA_HEADER_BYTES);
        return DataFrame::PartialHeader;
    }

    outHeader = parseDataHeader(hdrBuf.data());
    if (!outHeader.valid) {
        FP_DEBUG(1, "%s: invalid marker", context);
        return DataFrame::InvalidMarker;
    }
    return DataFrame::OK;
}

// ---------------------------------------------------------------------------
// StatsFrame
// ---------------------------------------------------------------------------

StatsFrame readStatsFrame(ITransport &transport, double timeout, int expectedMsgId, int maxStaleReads)
{
    for (int attempt = 0; attempt <= maxStaleReads; ++attempt) {
        StatsFrame result;
        RawHeader h;

        // DataFrame::Status is reused here purely as a generic header-read outcome
        // (readOneHeader has no notion of a "stats" vs "data" frame); map it onto
        // StatsFrame::Status, which has no BodyReadError case to worry about.
        switch (readOneHeader(transport, timeout, "readStatsFrame", h)) {
            case DataFrame::OK:
                result.msgId      = h.msgId;
                result.index      = h.index;
                result.acqState   = h.acqState;
                result.activeScan = h.completedScans;  // same wire slot as DataFrame's completedScans
                result.status     = StatsFrame::OK;
                break;
            case DataFrame::Timeout:
                result.status = StatsFrame::Timeout;
                break;
            case DataFrame::InvalidMarker:
                result.status = StatsFrame::InvalidMarker;
                break;
            default:  // PartialHeader
                result.status = StatsFrame::PartialRead;
                break;
        }

        if (result.status != StatsFrame::OK || expectedMsgId < 0 || result.msgId == expectedMsgId) {
            return result;
        }

        // Header parsed fine but answers an older, already-superseded request:
        // discard it and read the next one instead of handing stale data upstream.
        FP_DEBUG(2, "readStatsFrame: stale msgId=%d (expected %d), discarding and re-reading",
                 result.msgId, expectedMsgId);
    }

    // Maximum number of stale reads exceeded; return a timeout.
    StatsFrame timedOut;
    timedOut.status = StatsFrame::Timeout;
    return timedOut;
}

// Read exactly `n` bytes; return true on success, false on partial/timeout.
static bool readBody(ITransport &transport, int n, double timeout,
                     std::vector<char> &out)
{
    if (n <= 0) {
        out.clear();
        return true;
    }
    out.resize((size_t)n, 0);
    size_t nread = 0;
    transport.read(out.data(), (size_t)n, timeout, &nread);
    return (nread == (size_t)n);
}

// Generous upper bound on a single image body; real frames are a few MB at most.
// Guards against a corrupt/adversarial length field triggering a huge allocation.
static const int MAX_PLAUSIBLE_BODY_BYTES = 64 * 1024 * 1024;
static const int BYTES_PER_PIXEL = 4;  // wire format: big-endian Int32 pixels

// Validate a body length before trusting it enough to read/allocate that many bytes.
// Rejects negative or implausibly large lengths outright, and (when dimensions are
// non-zero) cross-checks against width*height*BYTES_PER_PIXEL so a corrupted length
// field that happens to be positive and small is still caught.
static bool validateBodyLength(int len, int width, int height, const char *label)
{
    if (len < 0 || len > MAX_PLAUSIBLE_BODY_BYTES) {
        FP_DEBUG(0, "%s: implausible body length %d (negative or over %d bytes), treating as corrupt",
                 label, len, MAX_PLAUSIBLE_BODY_BYTES);
        return false;
    }
    if (len > 0 && width > 0 && height > 0) {
        long long expected = (long long)width * height * BYTES_PER_PIXEL;
        if ((long long)len != expected) {
            FP_DEBUG(0, "%s: body length %d does not match declared dimensions %dx%d (expected %lld bytes)",
                     label, len, width, height, expected);
            return false;
        }
    }
    return true;
}

// Build a DataFrame from a parsed header and two pixel bodies.
static DataFrame makeDataFrame(const RawHeader &h,
                                std::vector<char> pixels1,
                                std::vector<char> pixels2)
{
    DataFrame df;
    df.status        = DataFrame::OK;
    df.msgId         = h.msgId;
    df.index         = h.index;
    df.acqState      = h.acqState;
    df.completedScans = h.completedScans;
    df.width1        = h.width1;
    df.height1       = h.height1;
    df.pixels1       = std::move(pixels1);
    df.width2        = h.width2;
    df.height2       = h.height2;
    df.pixels2       = std::move(pixels2);
    return df;
}

// Read both pixel bodies for an already-parsed header and assemble the DataFrame.
static DataFrame readFrameBodies(ITransport &transport, const RawHeader &h, double bodyTimeout)
{
    DataFrame result;
    if (!validateBodyLength(h.len1, h.width1, h.height1, "readDataFrame: image1") ||
        !validateBodyLength(h.len2, h.width2, h.height2, "readDataFrame: image2")) {
        result.status = DataFrame::InvalidBodyLength;
        return result;
    }
    std::vector<char> p1, p2;
    if (!readBody(transport, h.len1, bodyTimeout, p1)) {
        FP_DEBUG(1, "readDataFrame: body1 read failed (expected %d bytes)", h.len1);
        result.status = DataFrame::BodyReadError;
        return result;
    }
    if (!readBody(transport, h.len2, bodyTimeout, p2)) {
        FP_DEBUG(1, "readDataFrame: body2 read failed (expected %d bytes)", h.len2);
        result.status = DataFrame::BodyReadError;
        return result;
    }
    return makeDataFrame(h, std::move(p1), std::move(p2));
}

// ---------------------------------------------------------------------------
// DataFrame
// ---------------------------------------------------------------------------

// Read one full data frame (header + bodies), resolving zero-dim placeholders.
// Does not know about msgId correlation -- readDataFrame() below wraps this to
// discard stale (already-superseded) frames and try again.
//
// Note: an earlier version of this function checked msgId right after the header
// and skipped the body read entirely for a stale frame, to avoid the cost of
// reading a frame that would just be discarded. That is unsafe on a stream
// transport (TCP): the body bytes are still sitting in the stream and *must* be
// consumed to keep the next header read aligned -- skipping them desynchronises
// every subsequent read (confirmed by test_Data_StaleMsgIdDiscardedUntilMatch
// failing when this was tried). The full read-then-check-msgId approach below is
// therefore necessary, not merely cautious.
static DataFrame readOneDataFrame(ITransport &transport,
                                  double headerTimeout,
                                  double bodyTimeout,
                                  double followUpTimeout,
                                  int    maxFollowAttempts)
{
    DataFrame result;
    RawHeader h;

    DataFrame::Status hs = readOneHeader(transport, headerTimeout, "readDataFrame: initial header", h);
    if (hs != DataFrame::OK) {
        result.status = hs;
        return result;
    }

    // Zero-dim placeholder (both body lengths == 0): LabVIEW will send the
    // real frame header shortly after. Poll for it.
    if (h.len1 == 0 && h.len2 == 0) {
        FP_DEBUG(3, "readDataFrame: zero-dim placeholder header received, polling up to %d follow-up attempt(s)",
                 maxFollowAttempts);
        for (int attempt = 0; attempt < maxFollowAttempts; ++attempt) {
            RawHeader fh;
            DataFrame::Status fhs = readOneHeader(transport, followUpTimeout,
                                                  "readDataFrame: follow-up header", fh);
            if (fhs == DataFrame::Timeout || fhs == DataFrame::PartialHeader) {
                FP_DEBUG(4, "readDataFrame: follow-up attempt %d/%d not ready, retrying",
                         attempt + 1, maxFollowAttempts);
                continue;  // real frame not available yet
            }
            if (fhs != DataFrame::OK) {
                result.status = fhs;  // InvalidMarker
                return result;
            }
            if (fh.len1 == 0 && fh.len2 == 0) {
                FP_DEBUG(4, "readDataFrame: follow-up attempt %d/%d is another placeholder, retrying",
                         attempt + 1, maxFollowAttempts);
                continue;
            }
            return readFrameBodies(transport, fh, bodyTimeout);
        }

        // All follow-up attempts timed out.
        FP_DEBUG(2, "readDataFrame: exhausted all %d follow-up attempt(s) after zero-dim placeholder, giving up",
                 maxFollowAttempts);
        result.status = DataFrame::Timeout;
        return result;
    }

    // Normal frame — read the two bodies directly.
    return readFrameBodies(transport, h, bodyTimeout);
}

DataFrame readDataFrame(ITransport &transport,
                        double headerTimeout,
                        double bodyTimeout,
                        double followUpTimeout,
                        int    maxFollowAttempts,
                        int    expectedMsgId,
                        int    maxStaleReads)
{
    for (int attempt = 0; attempt <= maxStaleReads; ++attempt) {
        DataFrame result = readOneDataFrame(transport, headerTimeout, bodyTimeout,
                                            followUpTimeout, maxFollowAttempts);
        if (result.status != DataFrame::OK || expectedMsgId < 0 || result.msgId == expectedMsgId) {
            return result;
        }

        // Frame parsed and its body was fully consumed, but it answers an older,
        // already-superseded request: discard it and read the next one.
        FP_DEBUG(2, "readDataFrame: stale msgId=%d (expected %d), discarding and re-reading",
                 result.msgId, expectedMsgId);
    }

    // Maximum number of stale reads exceeded; return a timeout.
    DataFrame timedOut;
    timedOut.status = DataFrame::Timeout;
    return timedOut;
}

// ---------------------------------------------------------------------------
// LiveFrame
// ---------------------------------------------------------------------------

LiveFrame readLiveFrame(ITransport &transport, double timeout)
{
    LiveFrame result;
    RawHeader h;

    // Live headers use the same 44-byte template as Stats/Data (width1/height1/len1
    // hold the live image's dimensions/body length; width2/height2/len2 are unused).
    switch (readOneHeader(transport, timeout, "readLiveFrame: initial header", h)) {
        case DataFrame::OK:
            break;
        case DataFrame::Timeout:
            result.status = LiveFrame::Timeout;
            return result;
        case DataFrame::InvalidMarker:
            result.status = LiveFrame::InvalidMarker;
            return result;
        default:  // PartialHeader
            result.status = LiveFrame::PartialHeader;
            return result;
    }

    result.msgId    = h.msgId;
    result.index    = h.index;
    result.acqState = h.acqState;
    result.width    = h.width1;
    result.height   = h.height1;
    int len         = h.len1;

    if (!validateBodyLength(len, result.width, result.height, "readLiveFrame: image")) {
        result.status = LiveFrame::InvalidBodyLength;
        return result;
    }

    if (len > 0) {
        result.pixels.resize((size_t)len, 0);
        size_t nread = 0;
        transport.read(result.pixels.data(), (size_t)len, timeout, &nread);
        if (nread != (size_t)len) {
            result.status = LiveFrame::BodyReadError;
            return result;
        }
    }

    result.status = LiveFrame::OK;
    return result;
}
