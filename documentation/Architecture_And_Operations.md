# ADMBSAnalyser — Architecture & Operations Reference

This document supplements [README.md](../README.md) (which already covers source-code
organisation, protocol details, build instructions, and the PV reference table in depth) with:
diagrams of the driver's control flow and concurrency model, a consolidated public-API /
error-condition / usage-pattern summary, and the concurrency model referenced by
[REFACTORING_PLAN.md](REFACTORING_PLAN.md) Phase 10 (thread-safety) and Phase 9
(protocol/transport robustness).

Read this alongside README.md §§1–8 rather than as a replacement for it.

---

## 1. Purpose and scope (one paragraph)

`ADMBSAnalyser` is an EPICS areaDetector driver (`ADDriver` subclass) that operates an **MB
Scientific hemispherical electron energy analyser** by acting as a TCP client to a proprietary
LabVIEW server application ("A1Soft", VI `GenAcqTE`). It translates EPICS record writes into
line-delimited JSON commands (`GET`/`SET`/`ACTION`) over a control socket, drives a Fixed/Swept/
Dither acquisition state machine, and republishes binary image frames received over two further
TCP sockets (data + live-preview) as standard areaDetector `NDArray`s, so that the full
areaDetector plugin chain (file writers, ROI, statistics, PVAccess) works unmodified.

## 2. Supported hardware / software versions

| Component | Version / identity |
|---|---|
| Analyser | MB Scientific hemispherical electron analyser |
| Control software | LabVIEW "A1Soft", VI `GenAcqTE`, v20250227 (32-bit LabVIEW 2016 for Windows) — see README header |
| EPICS base | R3.14.12.7 |
| Base classes | `asyn`, `areaDetector`/`ADCore` (`ADDriver`) |
| Transport | 3 independent TCP/IP sockets: control (JSON), data, live-data — default ports 1234/1235/1236 |

## 3. Configuration and input requirements

- **Constructor / IOC-shell arguments** (`ADMBAnalyserConfig`): `portName`, three asyn port names
  (already configured via `drvAsynIPPortConfigure` pointing at the LabVIEW host:port), asynPort
  I/O buffer sizing (`maxBuffers`, `maxMemory`), thread `priority`/`stackSize`, and `debugLevel`
  (0–5, see the logging policy table in [REFACTORING_PLAN.md](REFACTORING_PLAN.md) Phase 7).
- **Network reachability**: the IOC host must be able to reach the LabVIEW host on all three
  ports simultaneously; LabVIEW must accept reconnects on all three at any time (README §1.2 in
  the original interface requirements doc — see `LabVIEW_Interface_Requirements.md`).
- **EPICS database**: `db/ADMBSAnalyser_detail.template` + `db/detApp.template`, loaded with the
  usual `$(P)$(R)` macros.
- **`EPICS_CA_MAX_ARRAY_BYTES`** must be raised (example startup script uses 20,000,000) to
  accommodate full-resolution image arrays.

## 4. Main public API surface

| Surface | Entry points |
|---|---|
| IOC-shell function | `ADMBAnalyserConfig(portName, ctrlPort, dataPort, livePort, maxBuffers, maxMemory, priority, stackSize, debugLevel)` |
| asyn parameter interfaces implemented | `asynInt32`, `asynFloat64`, `asynOctet`, `asynEnum`, `asynFloat64Array` (energy/lens scale waveforms), plus everything inherited from `ADDriver`/`asynNDArrayDriver` |
| Key write entry points (override `ADDriver`) | `writeInt32`, `writeFloat64`, `writeOctet`, `readEnum` |
| Key EPICS PVs (control) | `Acquire`, `AcqMode`, `NumScans`, `NumSteps`, `Frames`, `AbortAfterScan`, `PAUSE`, `CONNECT`, `DetectorOff` — full table in README §8 |
| Key EPICS PVs (readback / data) | `EScale_RBV`, `LensScale_RBV`, `Progress_RBV`, `ProgressPct_RBV`, `CompletedScans_RBV`, image data via the standard `NDArray`/`NDStdArrays` plugin chain |

## 5. Expected outputs

- One `NDArray` callback per acquired frame, containing **two images** side by side in the
  driver's internal accounting (Image1 = single-acquisition frame, Image2 = accumulated frame —
  see `LabVIEW_Interface_Requirements.md` §3.2), delivered to the standard areaDetector plugin
  chain (`NDStdArrays`, `NDFileHDF5`, etc. as configured downstream).
- A continuous stream of live-preview `NDArray` callbacks (~3 Hz by default) independent of
  whether an acquisition is running, while `ADMBAnalyser_LIVEDATA_ENABLE` is set.
- Progress/timing PVs updated throughout an acquisition (`CurrentStepNumber_RBV`,
  `CurrentScanNumber_RBV`, `ScanTime_RBV`, etc.).
- Energy (`EScale_RBV`) and lens (`LensScale_RBV`) axis waveforms recomputed whenever the
  relevant parameters change.

## 6. Error conditions and operator-visible signals

| Condition | Detection | Operator-visible signal | Recovery |
|---|---|---|---|
| LabVIEW unreachable / connection lost | `asynStatus` from connect calls, or heartbeat (`readStatus`) failure | `ADMBAnalyser_CONNECTED=0`, `ADStatus=ADStatusError`, `ADStatusMessage="Disconnected from the LabVIEW application"` | Write any value to `CONNECT` PV, or driver's own reconnect-on-write-attempt logic |
| JSON reply `id` mismatch (out-of-order reply) | `ADMBProtocolHandler::tryWriteReadCommand` | Logged at ERROR (level 0); command treated as failed | Next command attempt; if persistent, indicates a LabVIEW-side desync — reconnect |
| JSON reply `response:"ERROR"` | `doJsonCommand` | `ADStatusMessage` set to LabVIEW's error string | Depends on cause (usually an out-of-range SET); operator corrects the value |
| Corrupt/unexpected frame marker (≠ `0xF0F0`) | `asynDataStatsWriteRead`/`asynDataWriteRead`/`asynLiveDataRead` | Logged at ERROR; frame discarded, `flushData()` invoked (data channel) | Automatic; if marker errors recur, the data socket may be desynchronised — reconnect |
| Parameter write rejected due to acquisition/mode state | `writeInt32`/`writeFloat64` gatekeeping (see README §5, `Interface_Improvement_Suggestions.md`) | `asynError` return + explanatory `ADStatusMessage` (e.g. "Cannot set NumSteps in fixed mode") | Change mode/stop acquisition first, then retry |
| Stuck acquisition (frame index not advancing) | Watchdog counter (`stuckSentinelCount`) in the acquisition task | Logged at WARNING once the threshold is hit; acquisition eventually errors out rather than hanging forever | Investigate LabVIEW-side state; reconnect/restart acquisition |
| Out-of-range parameter value | LabVIEW's own SET validation (driver does not currently pre-validate — see Phase 15.2 of the refactoring plan) | LabVIEW returns `ERROR`; surfaced as above | Correct the value |

## 7. Typical usage patterns

1. **Startup**: configure the three asyn IP ports, instantiate `ADMBAnalyserConfig(...)`, load
   the database, `iocInit`. The driver performs its first connection and parameter sync
   automatically (`makeConnection()` → `getAll()`).
2. **Configure an acquisition**: set `AcqMode`, then mode-specific energy parameters in the
   documented order for Swept mode (`StepSize` → `StartKE` → `NumSteps`, see
   `LabVIEW_Interface_Requirements.md` §5.3), then `NumScans`, `Frames`.
3. **Run**: set `Acquire=1`; monitor `Progress_RBV`/`ProgressPct_RBV`/`CurrentScanNumber_RBV`;
   images arrive via the configured `NDArray` plugin chain (file writer, PVAccess viewer, etc.).
4. **Pause/resume**: set `PAUSE=1` to stop requesting new images while continuing to poll status;
   clear it to resume.
5. **Abort**: set `Acquire=0` to stop immediately, or set `AbortAfterScan=N` beforehand to stop
   cleanly after N scans complete.
6. **Live preview outside acquisition**: enable `ADMBAnalyser_LIVEDATA_ENABLE` at any time
   (independent of `Acquire`) to stream the live-preview channel to its own `NDArray` output.
7. **Recover from a dropped connection**: write any value to `CONNECT`; the driver re-runs the
   full connect/reconnect sequence for all three sockets and re-syncs parameters.

---

## 8. Component / responsibility diagram

```mermaid
graph TB
    subgraph EPICS["EPICS / areaDetector layer"]
        Rec[EPICS Database Records]
        Plugins[areaDetector Plugin Chain<br/>NDStdArrays, NDFileHDF5, NDPva, ...]
    end

    subgraph Driver["ADMBAnalyser driver (libADMBSAnalyser.so)"]
        Main[ADMBAnalyser.cpp<br/>ctor, writeInt32/Float64/Octet]
        Acq[ADMBAcquisitionController.cpp<br/>acquisition + live-data task loops]
        Conn[ADMBConnectionManager.cpp<br/>connect/disconnect/heartbeat]
        Data[ADMBDataProcessor.cpp<br/>image callbacks, energy/lens scales]
        Param[ADMBParameterManager.cpp<br/>EA <-> EPICS parameter sync]
        Proto[ADMBProtocolHandler.cpp<br/>asyn I/O, JSON dispatch]
        EAV[EAVariable.cpp<br/>typed parameter values]
        FP[FrameProtocol.cpp<br/>binary frame parsing]
        AC[AcquisitionCounters.cpp<br/>scan/step arithmetic]
        IA[ImageArithmetic.h]
        JG[JsonGenerator<br/>JSON build/parse]
        IT[ITransport.h / AsynTransport.cpp]
    end

    subgraph LV["LabVIEW A1Soft / GenAcqTE"]
        JSONSock[(Control socket :1234<br/>JSON)]
        DataSock[(Data socket :1235<br/>binary frames)]
        LiveSock[(Live-data socket :1236<br/>binary frames)]
    end

    Rec <--> Main
    Main --> Param
    Main --> Conn
    Acq --> Proto
    Acq --> Data
    Acq --> AC
    Conn --> Proto
    Conn --> Param
    Proto --> FP
    Proto --> JG
    Proto --> IT
    Data --> IA
    Data --> Plugins
    Main --> EAV
    Param --> EAV
    IT <--> JSONSock
    IT <--> DataSock
    IT <--> LiveSock
```

## 9. Connection / reconnection sequence

```mermaid
sequenceDiagram
    participant Op as Operator (write to CONNECT PV)
    participant Main as ADMBAnalyser
    participant CM as ADMBConnectionManager
    participant Ctrl as Control socket :1234
    participant DataS as Data socket :1235
    participant LiveS as Live-data socket :1236

    Op->>Main: writeInt32(CONNECT, x)
    Main->>CM: makeConnection()
    CM->>CM: new JsonGenerator() (first connect only)
    CM->>Ctrl: pasynCommonSyncIO connect/reconnect
    Ctrl-->>CM: connected
    Note over CM: sleep(1) — LabVIEW must be<br/>ready before first message
    CM->>DataS: connect (no forced reconnect on first connect)
    DataS-->>CM: connected
    CM->>LiveS: connect (liveMutex_ held)
    LiveS-->>CM: connected
    CM->>Ctrl: GET "*"  (getAll)
    Ctrl-->>CM: full parameter set (JSON)
    CM->>CM: updateParameters() -> EPICS PVs
    CM->>Main: ADMBAnalyserParamsInstantiated_ = true
    Main-->>Op: ADMBAnalyser_CONNECTED = 1
```

## 10. Acquisition state machine (Fixed/Dither mode shown; Swept differs per README §5.2)

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> AwaitingReadiness: Acquire=1 -> ACTION START
    AwaitingReadiness --> Running: data-socket header index=0 received<br/>(readiness signal, lastIndex -1 -> 0)
    Running --> Running: new frame index received -> dataCallback() -> NDArray
    Running --> Paused: PAUSE=1 (still polls GET_ACQ_STATS)
    Paused --> Running: PAUSE=0
    Running --> ScanBoundary: previousScanNumber != currentScanNumber
    ScanBoundary --> Running: NumScans not reached
    ScanBoundary --> Stopping: NumScans reached OR AbortAfterScan hit
    Running --> Stopping: Acquire=0 (manual stop)
    Running --> Stuck: frame index unchanged for stuckSentinelCount polls
    Stuck --> Stopping: watchdog gives up (logged WARNING)
    Stopping --> Idle: ACTION STOP acknowledged, stop event signalled
```

## 11. Per-frame data-acquisition sequence (steady-state polling loop)

```mermaid
sequenceDiagram
    participant Task as ADMBAnalyserTask (acquisition thread)
    participant Proto as ADMBProtocolHandler
    participant Ctrl as Control socket
    participant DataS as Data socket
    participant Data as ADMBDataProcessor
    participant NDA as NDArray plugin chain

    loop every ACQ_STATS_POLL_INTERVAL while acquiring
        Task->>Proto: getAcquisitionStats()
        Proto->>Ctrl: ACTION GET_ACQ_STATS
        Ctrl-->>Proto: OK
        Proto->>DataS: read 40-byte stats header
        DataS-->>Proto: marker, frame index, acqState, activeScan
        alt marker invalid or timeout
            Proto-->>Task: handleAcquisitionStatsError() (timeout = normal, else logged ERROR)
        else frame index unchanged
            Proto-->>Task: handleUnchangedIndexConditions() (watchdog, terminal-state checks)
        else new frame index
            Task->>Proto: getAcquisitionImage()
            Proto->>Ctrl: ACTION GET_IMAGE
            Ctrl-->>Proto: OK
            Proto->>DataS: read 40-byte image header + Image1 + Image2
            Note over Proto,DataS: zero-dim placeholder header<br/>(scan 2+) transparently skipped
            DataS-->>Proto: header + pixel bodies
            Proto->>Data: dataCallback(pData, w, h, index)
            Data->>Data: vertical flip; Image32Main-zero<br/>workaround if last scan (Fixed mode)
            Data->>NDA: doCallbacksGenericPointer(NDArray)
        end
    end
```

## 12. Live-data streaming sequence (runs independently of acquisition)

```mermaid
sequenceDiagram
    participant LiveTask as ADMBAnalyserLiveDataTask (live-data thread)
    participant Proto as ADMBProtocolHandler
    participant LiveS as Live-data socket :1236
    participant Data as ADMBDataProcessor
    participant NDA as NDArray plugin chain

    loop continuously while LIVEDATA_ENABLE=1
        LiveTask->>Proto: asynLiveDataRead()
        Proto->>LiveS: read 20-byte header + body
        alt marker invalid
            LiveS-->>Proto: corrupt frame
            Proto-->>LiveTask: discard, no flush (see Phase 11 note on asymmetry)
        else valid frame
            LiveS-->>Proto: marker, index=-1, width, height, body
            Proto->>Data: liveDataCallback(pData, w, h)
            Data->>NDA: doCallbacksGenericPointer(NDArray)
        end
    end
```

## 13. Concurrency model (threads and shared state)

```mermaid
graph LR
    subgraph Threads
        T1[ADMBAnalyserTask<br/>acquisition thread]
        T2[ADMBAnalyserLiveDataTask<br/>live-data thread]
        T3[EPICS callback thread(s)<br/>writeInt32/Float64/Octet]
    end

    subgraph Shared["Shared mutable state"]
        Lock["ADDriver asyn-port lock<br/>this->lock()/unlock()"]
        LiveLock["liveMutex_"]
        JG["jg (JsonGenerator*)"]
        CT["controlTransport_"]
        DT["dataTransport_"]
        LT["liveDataTransport_"]
        PM["paramMap / EPICS parameter library"]
    end

    T1 -- guarded by --> Lock
    T3 -- guarded by --> Lock
    Lock -.protects.-> PM
    Lock -.intended to protect, currently partial - see Phase 10.-> JG
    Lock -.intended to protect, currently partial - see Phase 10.-> CT
    Lock -.intended to protect, currently partial - see Phase 10.-> DT
    T2 -- guarded by --> LiveLock
    LiveLock -.protects only connectLiveData, not steady-state reads - see Phase 10.-> LT
```

---

## 14. Test coverage map (summary — full detail in REFACTORING_PLAN.md Phase 14)

| Testable, EPICS-free layer | Coverage | Not yet unit-testable (requires EPICS/asyn runtime) |
|---|---|---|
| `AcquisitionCounters`, `EAVariable`, `FrameProtocol`, `JsonGenerator`, `ImageArithmetic` | 168 unit tests (`etc/tests/`) | `ADMBAnalyser`, `ADMBAcquisitionController`, `ADMBConnectionManager`, `ADMBParameterManager`, `AsynTransport` |
| Full JSON+binary protocol, server-side | 64 tests (`etc/simulator/test_labview_simulator.py`) | End-to-end IOC-vs-simulator acquisition cycle (manual only today) |

See REFACTORING_PLAN.md Phase 14 for the proposed end-to-end smoke test and other additions,
and Phase 9 for newly-identified FrameProtocol/transport-layer robustness gaps not previously
documented in README §9.4.
