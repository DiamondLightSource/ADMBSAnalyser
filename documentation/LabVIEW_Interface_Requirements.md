# LabVIEW interface expected by the current driver

This is a description of the implementation, not a vendor specification or a
guarantee for other A1Soft releases. Compare captures from the target server
with [FrameProtocol.h](../ADMBSAnalyserApp/src/FrameProtocol.h),
[JsonGenerator.cpp](../ADMBSAnalyserApp/JsonGenerator/JsonGenerator.cpp) and
the vendor's [interface document](Server_Interface_Control.md). The latter
describes an older/different layout; notably it does not specify the current
driver's `msgId` field. Do not mix the layouts.

## Connections and control

Three independent TCP connections use default ports 1234 (control), 1235
(requested stats/images) and 1236 (live images). The IOC configures the
underlying asyn IP ports. Control uses CRLF-terminated JSON request/reply
messages. The driver increments command IDs and expects matching reply IDs;
see [protocol handler](../ADMBSAnalyserApp/src/ADMBSProtocolHandler.cpp) for
its first-reply and mismatch handling.

```json
{"cmd":"GET","id":1,"values":"*"}
{"cmd":"GET","id":2,"values":["state"]}
{"cmd":"SET","id":3,"values":[{"centreKe":200.0}]}
{"cmd":"ACTION","id":4,"values":"GET_ACQ_STATS"}
```

GET/SET responses contain `response`, `id`, and `values`, an array of typed
objects with `name`, `type`, and `value`, optionally `limits` or
`allowed values`. ACTION responses carry `response` and `id`; the server may
include `acqState`. Errors use `response: "ERROR"` and `Error`. The driver
imports known returned variables into its parameter map. Enum labels are also
supplied by the list parameters `AcqModeList`, `LMList`, `PEList`, and
`SlitNoList`.

| ACTION | Use |
|---|---|
| `START`, `STOP` | Start/stop a measurement |
| `GET_ACQ_STATS` | Request a status header on the data channel |
| `GET_IMAGE` | Request a header and image bodies on the data channel |
| `DET_OFF` | Request detector off |
| `STARTLD` | Request live streaming |

The driver waits for the control reply before reading the requested data
channel response. The default control I/O timeout is 24 seconds, configurable
via `ControlTimeout`; it is not the TCP connection timeout.

## Binary header

The current parser consumes **44 bytes, eleven big-endian 32-bit fields**, for
stats, images and live frames. Offsets are bytes from the start of the header.

| Offset | Field | Stats | Image | Live |
|---:|---|---|---|---|
| 0 | marker | `0x0000F0F0` | same | same |
| 4 | message ID | matches request ID | matches request ID | parsed, not correlated |
| 8 | frame index | signed | signed | parsed |
| 12 | acquisition state | 0 standby, 1 running, 2 moving | same | parsed |
| 16 | scan field | active scan | completed scans | ignored |
| 20, 24, 28 | width, height, byte length 1 | consumed/ignored | Image32Main | live image |
| 32, 36, 40 | width, height, byte length 2 | consumed/ignored | accumulated image | ignored |

Stats have no bodies. Image responses have body 1 followed by body 2; live
responses have body 1 only. Each pixel occupies four bytes. Lengths are limited
to 64 MiB per body and, when dimensions are positive, checked against
`width * height * 4`. A header with both image lengths zero causes the image
parser to look for a follow-up header. The driver allows up to 20 follow-up
attempts with a 0.15-second read timeout each; timeouts, partial headers and
additional zero-length placeholders are retried, and exhaustion returns a
timeout. An invalid marker returns an error instead. These are read timeouts,
not fixed sleep intervals or a guaranteed total wall-clock deadline. Stale
data frames are consumed including their bodies before being discarded by
message ID, to retain stream alignment. The parser accumulates fragmented
headers but currently requests each body in a single read.

**Pixel byte order needs commissioning:** header fields are converted from
network order, but the driver copies pixel bytes into `NDInt32` NDArrays without
byte swapping. The simulator generates little-endian pixels for the current
little-endian linux-x86_64 IOC target, regardless of the simulator host's
byte order. This agreement does not establish the real server's pixel format or
support for a big-endian IOC. Validate actual numeric values using the
[hardware validation procedure](Hardware_Validation.md) before trusting them.

## Parameters and mode constraints

The authoritative mapping is `createEAParams()` and `updateParameters()` in
[ADMBSParameterManager.cpp](../ADMBSAnalyserApp/src/ADMBSParameterManager.cpp),
plus the [database](../ADMBSAnalyserApp/Db/detApp.template).

The following table maps server names to record suffixes under `$(P)$(R)`.
Unless otherwise indicated, matching `_RBV` records exist. Record existence
does not guarantee that the server permits a write; the server's returned
metadata and the driver's mode and acquisition restrictions still apply.

| LabVIEW name | Driver type | EPICS record(s) / use |
|---|---|---|
| `acqMode` / `AcqModeList` | String / string list | `AcqMode`: enum index backed by the returned list |
| `lensMode` / `LMList`, `passEnergy` / `PEList`, `SlitNo` / `SlitNoList` | String / string list | `LensMode`, `PassEnergy`, `SlitNo`: enum indices; `SlitNumber_RBV` is disabled in the template |
| `frames` | Integer | `Frames`; `AcquireTime` is its seconds alias, converted to integer milliseconds |
| `numScans` | Integer | `NumScans`; `NumExposures` aliases the scan count |
| `numSteps`, `dithSteps` | Integer | `NumSteps`, `DithSteps` |
| `centreKe`, `startKe`, `endKe`, `stepSize` | Double | `CentreKE`, `StartKE`, `EndKE`, `StepSize`; related values are resynchronised after energy writes |
| `firstEnergy`, `width` | Double | `FirstEnergy`, `Width` |
| `deflX`, `deflY` | Double | `DeflX`, `DeflY` |
| `startX`, `endX`, `startY`, `endY` | Integer | `StartX`, `EndX`, `StartY`, `EndY`; ROI aliases use inclusive endpoints |
| `softBinX`, `softBinY`, `numSlice` | Integer | `SoftBinX`, `SoftBinY`, `NumSlice`; contribute to sizing and axes |
| `discr`, `adcMask`, `adcOffset`, `pCntType`, `pcMask` | Integer | `Discr`, `AdcMask`, `AdcOffset`, `PCntType`, `PcMask` |
| `actScans`, `totSteps` | Integer | `ActScans`; `TotSteps` and `TotSteps_RBV` bind to driver progress, imported from `totSteps` when idle and overwritten during acquisition |
| `state`, `Connection`, `MonitorOn`, `OverRange` | String | `State_RBV`, `Connection_RBV`, `LiveDataMonitor_RBV`, `OverRange_RBV` |
| `EScaleMin`, `EScaleMax`, `EScaleMult`; `XScaleMin`, `XScaleMax`, `XScaleMult`, `XScaleName`; corresponding `YScale*` | Double / string | Same-named `_RBV` records; energy and lens-axis waveforms are derived as described in the architecture guide |

`ConnList` and `OverRArr` are also imported into EA parameters; they do not
have dedicated records in the detector template. Default limits in
`createEAParams()` are initial metadata, not a substitute for checking the
target server's returned limits and the driver's actual validation.

Fixed and Dither disallow writes to `NumSteps`, `StepSize`, `StartKE` and
`EndKE`; Fixed also disallows `DithSteps`, as does Swept. The restriction
table does not explicitly list FixedTrigd. `NumSteps` is sent directly in
Swept mode, not translated into an `endKe` SET. For reproducible energy
configuration, set step size, start energy, then number of steps and verify
all returned readbacks; subsequent energy writes can change related values.
See the architecture guide for restrictions during acquisition and local
validation.

The server's behaviour for unchanged SETs and live streaming across START
depends on its version. The simulator stops live streaming on START; current
driver comments expect real LabVIEW to continue streaming. Check on the target
release rather than relying on either assumption.
