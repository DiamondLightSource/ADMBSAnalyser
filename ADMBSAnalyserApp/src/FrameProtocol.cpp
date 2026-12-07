// FrameProtocol.cpp
//
// Binary frame parsing for the MB Scientific analyser data protocol.
// No EPICS / asyn / NDArray dependencies.

#include "FrameProtocol.h"
#include <arpa/inet.h>   // ntohl
#include <cstring>
#include <vector>

// ---------------------------------------------------------------------------
// Internal helpers
// ---------------------------------------------------------------------------

static const size_t DATA_HEADER_BYTES = 40;
static const size_t LIVE_HEADER_BYTES = 20;

// Unpack a big-endian int32 from a byte offset within a buffer.
static int be32(const char *buf, size_t byteOffset = 0)
{
    uint32_t v;
    std::memcpy(&v, buf + byteOffset, 4);
    return (int)(int32_t)ntohl(v);
}

// ---------------------------------------------------------------------------
// StatsFrame
// ---------------------------------------------------------------------------

StatsFrame readStatsFrame(ITransport &transport, double timeout)
{
    StatsFrame result;
    std::vector<char> buf(DATA_HEADER_BYTES, 0);
    size_t nread = 0;

    TransportStatus s = transport.read(buf.data(), DATA_HEADER_BYTES,
                                       timeout, &nread);

    if (nread == DATA_HEADER_BYTES) {
        if (be32(buf.data(), 0) != FRAME_MARKER) {
            result.status = StatsFrame::InvalidMarker;
            return result;
        }
        result.index      = be32(buf.data(),  4);
        result.acqState   = be32(buf.data(),  8);
        result.activeScan = be32(buf.data(), 12);
        result.status     = StatsFrame::OK;
    } else if (nread > 0) {
        result.status = StatsFrame::PartialRead;
    } else {
        result.status = (s == TransportTimeout) ? StatsFrame::Timeout
                                                : StatsFrame::PartialRead;
    }

    return result;
}

// ---------------------------------------------------------------------------
// Internal: parse all 10 fields of a 40-byte header into a RawHeader.
// ---------------------------------------------------------------------------

struct RawHeader {
    bool    valid;
    int     marker, index, acqState, completedScans;
    int     width1, height1, len1;
    int     width2, height2, len2;
};

static RawHeader parseDataHeader(const char *buf)
{
    RawHeader h;
    h.marker         = be32(buf,  0);
    h.index          = be32(buf,  4);
    h.acqState       = be32(buf,  8);
    h.completedScans = be32(buf, 12);
    h.width1         = be32(buf, 16);
    h.height1        = be32(buf, 20);
    h.len1           = be32(buf, 24);
    h.width2         = be32(buf, 28);
    h.height2        = be32(buf, 32);
    h.len2           = be32(buf, 36);
    h.valid          = (h.marker == FRAME_MARKER);
    return h;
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

// Build a DataFrame from a parsed header and two pixel bodies.
static DataFrame makeDataFrame(const RawHeader &h,
                                std::vector<char> pixels1,
                                std::vector<char> pixels2)
{
    DataFrame df;
    df.status        = DataFrame::OK;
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

// ---------------------------------------------------------------------------
// DataFrame
// ---------------------------------------------------------------------------

DataFrame readDataFrame(ITransport &transport,
                        double headerTimeout,
                        double bodyTimeout,
                        double followUpTimeout,
                        int    maxFollowAttempts)
{
    DataFrame result;
    std::vector<char> hdrBuf(DATA_HEADER_BYTES, 0);
    size_t nread = 0;

    // Read the 40-byte header.
    TransportStatus s = transport.read(hdrBuf.data(), DATA_HEADER_BYTES,
                                       headerTimeout, &nread);

    if (nread == 0) {
        result.status = (s == TransportTimeout) ? DataFrame::Timeout
                                                : DataFrame::PartialHeader;
        return result;
    }
    if (nread != DATA_HEADER_BYTES) {
        result.status = DataFrame::PartialHeader;
        return result;
    }

    RawHeader h = parseDataHeader(hdrBuf.data());
    if (!h.valid) {
        result.status = DataFrame::InvalidMarker;
        return result;
    }

    // Zero-dim placeholder (both body lengths == 0): LabVIEW will send the
    // real frame header shortly after. Poll for it.
    if (h.len1 == 0 && h.len2 == 0) {
        for (int attempt = 0; attempt < maxFollowAttempts; ++attempt) {
            nread = 0;
            transport.read(hdrBuf.data(), DATA_HEADER_BYTES,
                           followUpTimeout, &nread);

            if (nread != DATA_HEADER_BYTES) {
                continue;  // timeout — real frame not available yet
            }

            RawHeader fh = parseDataHeader(hdrBuf.data());
            if (!fh.valid) {
                result.status = DataFrame::InvalidMarker;
                return result;
            }
            if (fh.len1 == 0 && fh.len2 == 0) {
                continue;  // another placeholder — keep polling
            }

            // Got the real header; read the two bodies.
            std::vector<char> p1, p2;
            if (!readBody(transport, fh.len1, bodyTimeout, p1)) {
                result.status = DataFrame::BodyReadError;
                return result;
            }
            if (!readBody(transport, fh.len2, bodyTimeout, p2)) {
                result.status = DataFrame::BodyReadError;
                return result;
            }
            return makeDataFrame(fh, std::move(p1), std::move(p2));
        }

        // All follow-up attempts timed out.
        result.status = DataFrame::Timeout;
        return result;
    }

    // Normal frame — read the two bodies directly.
    std::vector<char> p1, p2;
    if (!readBody(transport, h.len1, bodyTimeout, p1)) {
        result.status = DataFrame::BodyReadError;
        return result;
    }
    if (!readBody(transport, h.len2, bodyTimeout, p2)) {
        result.status = DataFrame::BodyReadError;
        return result;
    }
    return makeDataFrame(h, std::move(p1), std::move(p2));
}

// ---------------------------------------------------------------------------
// LiveFrame
// ---------------------------------------------------------------------------

LiveFrame readLiveFrame(ITransport &transport, double timeout)
{
    LiveFrame result;
    std::vector<char> buf(LIVE_HEADER_BYTES, 0);
    size_t nread = 0;

    TransportStatus s = transport.read(buf.data(), LIVE_HEADER_BYTES,
                                       timeout, &nread);

    if (nread == 0) {
        result.status = (s == TransportTimeout) ? LiveFrame::Timeout
                                                : LiveFrame::PartialHeader;
        return result;
    }
    if (nread != LIVE_HEADER_BYTES) {
        result.status = LiveFrame::PartialHeader;
        return result;
    }

    if (be32(buf.data(), 0) != FRAME_MARKER) {
        result.status = LiveFrame::InvalidMarker;
        return result;
    }

    result.index  = be32(buf.data(),  4);
    result.width  = be32(buf.data(),  8);
    result.height = be32(buf.data(), 12);
    int len       = be32(buf.data(), 16);

    if (len > 0) {
        result.pixels.resize((size_t)len, 0);
        nread = 0;
        transport.read(result.pixels.data(), (size_t)len, timeout, &nread);
        if (nread != (size_t)len) {
            result.status = LiveFrame::BodyReadError;
            return result;
        }
    }

    result.status = LiveFrame::OK;
    return result;
}
