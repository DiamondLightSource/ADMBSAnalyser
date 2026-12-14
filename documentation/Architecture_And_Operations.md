# Architecture and operations

This guide describes the checked-in implementation. For wire fields see the
[LabVIEW interface](LabVIEW_Interface_Requirements.md); for test scope and
open work see [development status](Development_Status.md).

## Components and ownership

```mermaid
flowchart LR
    PV[EPICS records] --> Driver[ADMBSAnalyser : ADDriver]
    Driver --> Params[Parameter manager / EAVariable]
    Driver --> Acq[Acquisition controller]
    Driver --> Conn[Connection manager]
    Acq --> Protocol[Protocol handler]
    Conn --> Protocol
    Protocol --> JSON[JsonGenerator / RapidJSON]
    Protocol --> Frame[FrameProtocol]
    Protocol --> Transport[ITransport / AsynTransport]
    Frame --> Transport
    Transport <-->|JSON control| LV[LabVIEW server]
    Transport <-->|binary data and live| LV
    Protocol --> Data[Data processor]
    Data --> Plugins[NDArray plugins]
```

The subsystem `.cpp` files implement methods of **one** `ADMBSAnalyser` class,
not independent manager objects. The headers beside them are navigation aids;
the class and shared state are declared in
[ADMBSAnalyser.h](../ADMBSAnalyserApp/src/ADMBSAnalyser.h).

| Location | Responsibility |
|---|---|
| [ADMBSAnalyser.cpp](../ADMBSAnalyserApp/src/ADMBSAnalyser.cpp) | IOC configuration, construction, EPICS writes, validation and enum reads |
| [ADMBSAcquisitionController.cpp](../ADMBSAnalyserApp/src/ADMBSAcquisitionController.cpp) | Acquisition and live threads, commands, index tracking and termination |
| [ADMBSConnectionManager.cpp](../ADMBSAnalyserApp/src/ADMBSConnectionManager.cpp) | Three connections, heartbeat, standby polling and shutdown |
| [ADMBSParameterManager.cpp](../ADMBSAnalyserApp/src/ADMBSParameterManager.cpp) | EA parameter registration, name lookup and JSON-to-EPICS import |
| [ADMBSProtocolHandler.cpp](../ADMBSAnalyserApp/src/ADMBSProtocolHandler.cpp) | Control I/O, frame reads, error handling and callbacks |
| [ADMBSDataProcessor.cpp](../ADMBSAnalyserApp/src/ADMBSDataProcessor.cpp) | Image conversion/callbacks, ROI sizing and axis waveforms |
| [EAVariable.cpp](../ADMBSAnalyserApp/src/EAVariable.cpp), [JsonGenerator.cpp](../ADMBSAnalyserApp/JsonGenerator/JsonGenerator.cpp) | Typed EA values and JSON serialisation/parsing using vendored RapidJSON |
| [FrameProtocol.cpp](../ADMBSAnalyserApp/src/FrameProtocol.cpp), [ITransport.h](../ADMBSAnalyserApp/src/ITransport.h), [AsynTransport.cpp](../ADMBSAnalyserApp/src/AsynTransport.cpp) | Binary parsing and transport abstraction; `MockTransport` supports standalone tests |
| [AcquisitionCounters.cpp](../ADMBSAnalyserApp/src/AcquisitionCounters.cpp), [ModeRestriction.h](../ADMBSAnalyserApp/src/ModeRestriction.h) | Testable counter, start-up stale-frame and mode-restriction helpers |
| [Db](../ADMBSAnalyserApp/Db), [op](../ADMBSAnalyserApp/op), [etc](../etc) | Records, displays, example IOC definition, builder, simulator and tests |

`paramMap` owns typed EA values by asyn parameter index; `paramNameMap` maps
LabVIEW names to indices. A JSON GET/SET response replaces matching EA values
and updates EPICS parameters. String-backed mode/lens/pass-energy/slit choices
are mapped to indices from their comma-separated list parameters. Some ADBase
parameters are aliases rather than independent LabVIEW values; see
[readback classification](RBV_Import_Classification.md).

### Protocol and test navigation

| Entry point | Maintenance purpose |
|---|---|
| `doJsonCommand()` / `tryWriteReadCommand()` | Send a generated control request, parse its reply and check IDs |
| `asynDataStatsWriteRead()` / `asynDataWriteRead()` / `asynLiveDataRead()` | Coordinate control requests, binary parsers, error handling and callbacks |
| `readStatsFrame()` / `readDataFrame()` / `readLiveFrame()` | Parse frames via `ITransport`, returning status and parsed data without EPICS dependencies |
| `AsynTransport` / `MockTransport` | Production asyn adapter / scripted transport for parser tests |
| `dataCallback()` / `setEnergyScales()` | Publish acquired NDArrays / calculate axis waveforms |

For parser changes, extend [test_FrameProtocol.cpp](../etc/tests/test_FrameProtocol.cpp)
with fragmented input, malformed frames or response ordering as appropriate.
Mock tests do not prove behaviour of the real asyn stack or LabVIEW server.

## Connections and lifecycle

```mermaid
sequenceDiagram
    participant IOC
    participant Driver
    participant Server as LabVIEW
    IOC->>Driver: ADMBSAnalyserConfig (three asyn port names)
    Driver->>Server: connect control, data, live
    Note over Driver: Control connect waits 1 s
    Driver->>Server: GET *
    Server-->>Driver: parameter values
    Driver->>Driver: import, size/validate ROI, initialise parameters
    Driver->>Driver: start acquisition and live threads
    Note over IOC,Driver: Idle ReadStatus record triggers GET * heartbeat
    IOC->>Driver: CONNECT write after failure
    Driver->>Server: reconnect channels
```

First connection does not deliberately send STOP or DET_OFF: LabVIEW may
still be acquiring after an IOC restart. The first successful parameter import
performs image-size validation and `pushParams()`; subsequent
`makeConnection()` calls do **not** explicitly perform a full `getAll()`.
`pushParams()` populates the generator's type list; it is not a bulk hardware
SET. ROI validation can send SETs if it finds invalid dimensions. Idle
`ReadStatus` provides subsequent refreshes. If initial construction
returns on connection failure, the two task threads and exit hook are not
created; a later CONNECT can reconnect but does not create those threads.
Start the server before the IOC and restart the IOC if initialisation failed.

The idle heartbeat disconnects on GET failure. `CONNECT` is the explicit
reconnection path; other writes are not a general automatic reconnect.
`connectData()` also reconnects immediately before each START. Initial TCP
connect can block on older asyn versions independently of `ControlTimeout`.
At IOC exit the hook requests both threads to stop, wakes the acquisition
thread and disconnects after a short wait; it does not join the threads.

## Acquisition sequence

```mermaid
sequenceDiagram
    participant Op as EPICS client
    participant Task as acquisition thread
    participant Ctrl as control socket
    participant Data as data socket
    participant Plug as NDArray plugins
    Op->>Task: Acquire=1 (start event)
    Task->>Data: drain stale bytes
    Task->>Task: reset counters; select mode; build axes
    Task->>Data: reconnect; release old acquired arrays
    Task->>Ctrl: ACTION START
    Ctrl-->>Task: acknowledgement
    Note over Task: optional AcqStartDelay; drain data again
    loop while acquiring
        Task->>Ctrl: ACTION GET_ACQ_STATS
        Ctrl-->>Task: acknowledgement
        Data-->>Task: 44-byte correlated stats header
        alt accepted changed index
            Task->>Ctrl: ACTION GET_IMAGE
            Ctrl-->>Task: acknowledgement
            Data-->>Task: 44-byte header and image bodies
            Task->>Plug: eligible Image32Main and accumulated callbacks
            Task->>Task: update counters, times and scan boundary
        else unchanged, stale or not ready
            Task->>Task: re-poll / check terminal conditions and watchdog
        end
    end
    opt worker observes Acquire=0 in its end sequence
        Task->>Ctrl: ACTION STOP
    end
```

`Acquire=1` signals the worker, which initialises from the imported EA values,
not a bulk SET of all acquisition parameters. Individual EPICS writes send
their SETs earlier. A 2 ms minimum stats-poll interval limits request rate;
timeouts with no stats header normally cause another poll. A changed index is
filtered for readiness, stale data and scan-boundary cases before GET_IMAGE.
`ImageIndex_RBV` is the raw stats index; it is not proof that its image was
published.

| Property | Fixed / FixedTrigd / Dither | Swept |
|---|---|---|
| Expected first real index | 1; index 0, if observed, is consumed as readiness, not an image (the driver does not depend on seeing it) | 0; negative indices represent pre-images |
| Driver progress total | `numScans` | `numScans * numSteps`, excluding pre-images |
| Scan boundary | Each successfully processed non-negative frame | Derived from the frame index: the frame with step `idx % numSteps + 1 == numSteps` ends scan `idx / numSteps + 1`. If that frame is missed, the next scan's first pre-image (or first real frame) marks the boundary |
| Pre-images | Not normally expected | Update pre-progress; bodies may be read but negative-index images are not published or counted |
| Final frame | Held back (re-polled) until the server reports standby, final index `totSteps` | Held back until standby, final index `totSteps - 1` |
| Finite terminal evidence | Standby, final index `totSteps`, and reported scans at least `numScans` | Standby, final index `totSteps - 1`, and reported scans at least `numScans` |

Short exposures can make LabVIEW's frame period shorter than one `GET_IMAGE`
round trip (which scales with image size), so the driver routinely misses
frames. Scan, step, completion and percentage progress are therefore derived
from LabVIEW's frame index, not from the number of frames read, and are
unaffected by missed frames. Scan counters never move backwards, so a frame
re-delivered by LabVIEW is harmless.

| Readback | Source and behaviour |
|---|---|
| `CurrentScanNumber_RBV` | Scan in progress, from the frame index (Swept: `idx / numSteps + 1`; fixed-like: the index is the scan number). It moves to the next scan at the previous scan's last frame, so it already shows the next scan during that scan's pre-images |
| `CurrentStepNumber_RBV` | Swept: step within the scan from the frame index, and -1 from a scan's last frame until the next scan's first real frame (also pushed as -1 at acquisition start). Fixed-like: always 1 |
| `CompletedScans_RBV` | GET_ACQ_STATS scan field on accepted (non-stale) stats frames, which becomes N at scan N's last frame. It never decreases within an image and is limited to `numScans` and to what the frame index allows (`boundCompletedScans()`: fixed-like, the index itself; Swept, `(index + 1) / numSteps`, or the scans before the one in progress during pre-images), which rejects stale counts from the previous run. It is set to `numScans` whenever the image completes (normal or standby terminal path), and reset at start and for each image of a Multiple-mode sequence |
| `ProgressPct_RBV` | LabVIEW's position from the frame index, so it reaches 100 % however many frames were missed. Not updated when `numScans=0` |
| `ProgressCounter_RBV`, `NumExposuresCounter_RBV` | Real frames actually read and processed by the driver; with short exposures this shows how many frames were missed |
| `PreProgress_RBV` | Swept pre-image progress, clamped to 0-100 %. Not updated for an index -1 that does not follow another pre-image (a transient -1 just before a sweep's last frame, or a stale -1 after START) |
| `TotalTime_RBV`, `ScanTime_RBV`, `LastScanTime_RBV` | All reset to 0 at acquisition start; scan time restarts, and last-scan time is captured, at each scan boundary |

### Acquisition state for debugging

These are worker variables, not all EPICS readbacks. Some are grouped in
`AcquisitionFrameState` while processing an index. Initial values below apply
after acquisition setup, before processing real frames.

| Variable | Meaning and initial value |
|---|---|
| `currentIndex` | Next expected real frame index: 1 for fixed-like modes, 0 for Swept |
| `lastIndex` | Index used to detect an unchanged poll: initially -1 for fixed-like modes, -1033 for Swept. It can also be updated for a filtered index, so it is not proof of a published frame |
| `nextIndex` | Candidate next expected index calculated during index processing; the data frame's actual index can affect the final update |
| `receivedIndex` | Index from the stats response; the image read can replace it with the data frame's index |
| `acquisitionState`, `receivedActScan` | State and active-scan fields from the stats header; compare them with the index when investigating stale or terminal frames |
| `totSteps` | Driver's finite progress total: `numScans` for fixed-like modes or `numScans * numSteps` for Swept; it excludes pre-images |
| `imageAcqCounter` | Successfully read non-negative frames counted toward the current image; initially 0. Drives `ProgressCounter_RBV` only, not scan boundaries |
| `currentScanNumber`, `previousScanNumber` | Current scan and most recently completed scan; initially 1 and 0. Completion is `previousScanNumber == currentScanNumber` (finite `numScans`), reached exactly at the final scan's last frame; terminal recovery can align them to signal completion |
| `currentScanStepNumber` | Step position within the scan; initially 1 for fixed-like modes and -1 for Swept |
| `stuckSentinelCount` | Count of qualifying unchanged Swept sentinel/standby checks; reset on idle and on other unchanged-index conditions |

The terminal evidence above is checked on an **unchanged** index as a
recovery path, in addition to the normal counter-based completion path.
Swept starts with the LabVIEW sentinel `-1033`. More than 50 consecutive
unchanged sentinel/standby polls trigger the watchdog; it is not a general
watchdog for every stuck index. Index jumps are logged and accommodated, but
missed frames cannot be recreated. The driver also filters lower-than-expected
Swept scan-boundary indices. Compare stats index, message ID, state, active
scan and the subsequent image header when diagnosing a skip.

Right after START the server can still report the previous acquisition's
index. Until something has been accepted in the new acquisition (a pre-image
or frame in Swept; the readiness signal or a frame in fixed-like modes), and
only within 5 s of the START acknowledgement, a positive index is ignored as
stale when:
- **Swept:** it carries a non-zero active scan in a non-standby state, or the
  server reports pre-images for this configuration.
- **Fixed-like:** the server reports the moving state (2).

The time bound means a missed readiness signal or missed pre-images (for
example after a long `AcqStartDelay`) can only delay frame acceptance, never
stall the acquisition. The decision is `isStaleStartupFrame()` in
`AcquisitionCounters.cpp` and is unit-tested.

The following are idealised driver expectations for a finite run, not a
guarantee that every index is observed; asynchronous polling can skip frames.
Each listed poll is a control ACTION/acknowledgement plus a data-header read,
followed by GET_IMAGE/acknowledgement and an image read when accepted.

| Example | Expected progression |
|---|---|
| Fixed / FixedTrigd / Dither, 2 scans | START; stats index 0 is consumed if seen; indices 1 and 2 each request an image and advance one scan; the final frame is read once the server reports standby; completion returns to idle or starts the next image |
| Swept, 2 scans of 3 steps | START; negative pre-image indices appear before each scan's real data; real indices expected 0, 1, 2 then 3, 4, 5; index 2 ends scan 1 (step -1, scan 2) and index 5 completes the acquisition once the server reports standby; if index 2 is missed, scan 2's first pre-image or index 3/4 marks the boundary instead |

```mermaid
flowchart TD
    Start[START acknowledged] --> Stale[Ignore stale previous-run indices]
    Stale --> Mode{Acquisition mode}
    Mode -->|Fixed / FixedTrigd / Dither| Ready[Index 0 if observed: readiness only]
    Ready --> Fixed[Each accepted real frame: one scan]
    Mode -->|Swept| Pre[Negative indices: pre-progress; first one marks a missed boundary]
    Pre --> Swept[Accepted real frames: scan and step from the frame index]
    Swept --> Boundary{Last step of its scan?}
    Boundary -->|no| Swept
    Boundary -->|yes| Scan[Advance scan]
    Fixed --> End{Finite image complete?}
    Scan --> End
    End -->|no| Mode
    End -->|yes| Next{More images?}
    Next -->|yes| Start
    Next -->|no| Stop[Clear Acquire and return to idle]
```

For finite `numScans`, completion increments `NumImagesCounter`. Single mode
stops; Multiple mode starts another LabVIEW acquisition until `NumImages` is
reached; continuous mode continues. Each image comprises `numScans` scans,
not the other way round. `numScans=0` (unlimited) bypasses the finite
completion check; stop it with `Acquire=0` or `AbortAfterScan`. In all
modes the scan and step readbacks, `CompletedScans_RBV` and `AbortAfterScan`
behave as in a finite run, with the scan number following the frame index
without limit (missed frames included); `ProgressPct_RBV` and the final-frame
hold-back do not apply (there is no total). In fixed-like modes
`AbortAfterScan` stops at the next poll, since every frame is a complete
scan. Normal finite
completion clears Acquire in `handleMultiImageSequence()` and returns to idle;
it does not itself send STOP. The worker's explicit end sequence sends STOP
when it observes Acquire cleared after polling.

A nonzero `AbortAfterScan` requests a stop at the current
scan boundary (in Swept, the target is captured from `CompletedScans_RBV`); set it
**after** starting because start resets it. `Acquire=0` requests detector off
and waits up to five seconds for the worker's stop event; this should not be
assumed to provide lossless acquisition.

## Image and axis handling

| Address | Data | Processing |
|---:|---|---|
| 0 | Image 2, accumulated | `dataCallback`, vertical row reversal, `NDInt32` |
| 1 | Live image | separate thread, vertical row reversal, `NDInt32` |
| 2 | Image 1, Image32Main | `dataCallback`, vertical row reversal, `NDInt32` |

The plugin callbacks depend on `NDArrayCallbacks`. Frames with negative index,
invalid dimensions or moving state are not published as acquired images.
Both images are published exactly as received for every scan, the final one
included. Image 2 is the running total including the current scan, so
Image 1 of scan N equals Image 2(N) - Image 2(N-1); the server sends the real
final-scan Image 1, so no driver-side reconstruction is applied. The
`--final-image-check` mode of [real_client.py](../etc/scripts/real_client.py)
re-verifies this, and the pixel byte order, against a server.

`LastBuffer` requests GET_IMAGE through the normal data path without START,
provided the IOC's own `Acquire` is off and control/data connections are
available. It does not confirm that LabVIEW is idle; error reporting in this
path also needs care (see development status). The live thread reads whenever
the live connection is present, regardless of `LiveDataEnable`; writing that
PV to 1 sends STARTLD, while writing 0 only clears the flag. Actual streaming
behaviour is server-dependent.

`setEnergyScales()` produces `EScaleMin + i * EScaleMult` for `numSteps`
points and `XScaleMin + i * XScaleMult` for `numSlice` points. It is called
at acquisition setup and on some energy writes, not automatically for every
possible scale parameter update. Buffers have fixed capacities of 100000 and
2000 respectively; changes to server limits require explicit review.

## Writes and concurrency

When idle, many analyser integer/float writes and Acquire wait for LabVIEW's
`state` to become STANDBY (100 ms polling, default 5000 ms). During acquisition,
`NumScans`/`NumExposures` must exceed current scan + 1; other analyser integer
settings are generally blocked except control actions. In Fixed/FixedTrigd,
AcquireTime, CentreKE and DeflX/Y can be changed; Swept/Dither block float
changes. The mode restriction table applies separately. ROI bounds and
NumSteps are checked locally; DithSteps rejects negative values, and StepSize
has a minimum of 0.000761. Energy bounds are not enforced locally.

The driver-side settings `AcqStartDelay`, `ControlTimeout` and
`StandbyTimeout` are not LabVIEW parameters: writes are stored immediately,
at any time (idle, acquiring or disconnected), without a STANDBY wait or a
SET to LabVIEW, and negative values are rejected. `AcqStartDelay` applies
from the next START.

The acquisition thread normally holds the asyn driver lock for parameter
state, releasing it around blocking data reads, waits and callbacks.
The live thread uses the live transport mutex for reads and the driver lock
for parameter access/callback preparation. Each transport pointer is protected
by its channel mutex across I/O and replacement. When releasing the driver
lock around data I/O, release the channel mutex **before** reacquiring the
driver lock; see the invariant in `ADMBSAnalyser.h`. Control commands and the
shared `JsonGenerator` have additional concurrency limitations: a channel
mutex does not by itself serialize command construction with response parsing.
Do not assume the generator is independently thread-safe.

## Troubleshooting

| Symptom | Inspect |
|---|---|
| IOC starts but cannot acquire after initial connection failure | Initial constructor failure prevents task creation; start server and restart IOC |
| No progress after START | Data connection, 44-byte header and matching `msgId`, index/state, `AcqStartDelay`; Swept sentinel watchdog only covers one failure pattern |
| Invalid marker or length | Capture bytes on the affected channel and compare header layout; image/live paths flush on these errors, stats invalid marker is treated as timeout without flushing |
| Progress differs from LabVIEW | Compare raw `ImageIndex_RBV`, `ActScans_RBV`, `CompletedScans_RBV`, mode, and `ProgressCounter_RBV` (frames read) against `ProgressPct_RBV` (LabVIEW position); a large gap between them means frames are being missed, so consider binning/ROI or longer exposures. `TotSteps_RBV` becomes driver-owned after start |
| Acquisition ends early or counters jump at start | Look for "Ignoring stale previous-run frame" in the log; a stale index accepted after the 5 s window would indicate a server change |
| Unexpected image values | Check dimensions, byte order, address and vertical flip using a known pattern; follow [hardware validation](Hardware_Validation.md) |
| Writes blocked or slow | `StatusMessage_RBV`, mode restrictions, STANDBY state, `StandbyTimeout`, `ControlTimeout` and network connect timing |
| Live image absent | Check live connection, STARTLD and server behaviour across START, not just `LiveDataEnable_RBV` |

`LastFrameLatency_RBV` is updated on each acquired image callback, including
both image addresses; it is not necessarily the period between distinct
measurements. `ReconnectCount_RBV` counts successful `makeConnection()` calls
after parameter initialisation; `StuckCount_RBV` counts sentinel watchdog
triggers. These are diagnostics, not proofs of data integrity.

## Logging

`ADMBSAnalyserConfig` sets a cumulative debug level from 0 to 5; level 2 is
the recommended production starting point. Higher levels can generate
substantial output and level 3 includes JSON command/reply contents.

| Level | Intended detail |
|---:|---|
| 0 | Errors and critical failures |
| 1 | Unexpected but handled conditions and warnings |
| 2 | Lifecycle events and acquisition summaries |
| 3 | Individual operations, JSON requests/replies and frame dimensions |
| 4 | High-frequency polling and array counters |
| 5 | Function and iteration traces |

`ADMBSAnalyserSetStructuredLogging(1)` enables key-value fields on the
instrumented messages; it does not convert every message to structured form.
