# ADMBSAnalyser — EPICS areaDetector Driver for the MB Scientific Electron Analyser

**Version:** 1.193.0  
**Framework:** EPICS R3.14.12.7 / areaDetector (ADDriver)  
**Beamline (example):** BL05I, Diamond Light Source  
**LabVIEW host (example):** `labview-host.example.com`, ports 1234 / 1235 / 1236  
**A1Soft version:** v20250227 (32-bit LabVIEW 2016 for Windows)

---

## Table of Contents

1. [Overview](#1-overview)
2. [System Architecture](#2-system-architecture)
3. [Source Code Organisation](#3-source-code-organisation)
   - 3.1 [ADMBAnalyser (main driver class)](#31-admbanalyser-main-driver-class)
   - 3.2 [ADMBAcquisitionController — acquisition state machine](#32-admbacquisitioncontroller--acquisition-state-machine)
   - 3.3 [ADMBConnectionManager — connection lifecycle](#33-admbconnectionmanager--connection-lifecycle)
   - 3.4 [ADMBDataProcessor — image and spectral processing](#34-admbdataprocessor--image-and-spectral-processing)
   - 3.5 [ADMBParameterManager — EA parameter table](#35-admbparametermanager--ea-parameter-table)
   - 3.6 [ADMBProtocolHandler — asyn communication layer](#36-admbprotocolhandler--asyn-communication-layer)
   - 3.7 [EAVariable hierarchy](#37-eavariable-hierarchy)
   - 3.8 [JsonGenerator](#38-jsongenerator)
   - 3.9 [EPICS database (detApp.template)](#39-epics-database-detapptemplate)
4. [Communication Protocol](#4-communication-protocol)
   - 4.1 [Control channel (TCP port 1234)](#41-control-channel-tcp-port-1234)
   - 4.2 [Data channel (TCP port 1235)](#42-data-channel-tcp-port-1235)
   - 4.3 [Live-data channel (TCP port 1236)](#43-live-data-channel-tcp-port-1236)
5. [Acquisition State Machine](#5-acquisition-state-machine)
   - 5.1 [Fixed / Dither mode](#51-fixed--dither-mode)
   - 5.2 [Swept mode](#52-swept-mode)
   - 5.3 [Multi-image (ADImageMultiple) mode](#53-multi-image-adimagemultiple-mode)
   - 5.4 [Known LabVIEW quirks handled](#54-known-labview-quirks-handled)
6. [Build Instructions](#6-build-instructions)
7. [IOC Startup (example)](#7-ioc-startup-example)
8. [Key EPICS PV Reference](#8-key-epics-pv-reference)
9. [Refactoring History and Code Quality](#9-refactoring-history-and-code-quality)
   - 9.1 [Phase 1–4: Acquisition state-machine decomposition](#91-phase-14-acquisition-state-machine-decomposition)
   - 9.2 [Phase 5: Subsystem separation into translation units](#92-phase-5-subsystem-separation-into-translation-units)
   - 9.3 [Fixes applied during refactoring](#93-fixes-applied-during-refactoring)
   - 9.4 [Remaining known issues](#94-remaining-known-issues)
   - 9.5 [Phase 6 onward: supervised refactoring plan](#95-phase-6-onward-supervised-refactoring-plan)
10. [Licence / Acknowledgements](#10-licence--acknowledgements)

---

## 1. Overview

ADMBSAnalyser is an EPICS Input/Output Controller (IOC) driver that integrates an **MB Scientific hemispherical electron analyser** into the EPICS control system following the **areaDetector** interface convention (see https://areadetector.github.io/areaDetector/).

The analyser is controlled by a proprietary LabVIEW application ("A1Soft", VI: `GenAcqTE`) that exposes a **TCP server** interface. This driver acts as the TCP client, translating EPICS record writes into JSON commands sent to A1Soft, and streaming the resulting detector images back through the standard NDArray plugin chain (file saving, statistics, ROI, PVAccess live view, etc.).

Three independent TCP connections are maintained simultaneously:

| Connection | Purpose | Default port |
|---|---|---|
| Control (JSON) | JSON text commands (GET / SET / ACTION) | 1234 |
| Data | Binary image frames (accumulated + per-scan) | 1235 |
| Live data | Binary live monitor frames | 1236 |

The driver source was substantially refactored from a single ~3100-line monolithic file into clearly separated subsystem translation units. See [Section 9](#9-refactoring-history-and-code-quality) for details.

---

## 2. System Architecture

```
┌─────────────────────────────────────────────────────────┐
│                        EPICS IOC                        │
│                                                         │
│  ┌──────────────────────────────────────────────────┐   │
│  │            ADMBAnalyser (ADDriver)               │   │
│  │  ┌──────────────────────────────────────────┐    │   │
│  │  │   ADMBParameterManager                   │    │   │
│  │  │   paramMap (int → unique_ptr<EAVariable>) │    │   │
│  │  │   paramNameMap (string → int, O(log N))   │    │   │
│  │  └──────────────────────────────────────────┘    │   │
│  │  ┌──────────────────────────────────────────┐    │   │
│  │  │   JsonGenerator (jg) — RapidJSON wrapper │    │   │
│  │  └──────────────────────────────────────────┘    │   │
│  │  ┌──────────────────────────────────────────┐    │   │
│  │  │   ADMBDataProcessor                      │    │   │
│  │  │   energy_scale[100000], lens_scale[2000] │    │   │
│  │  └──────────────────────────────────────────┘    │   │
│  │                                                  │   │
│  │  Thread 1: ADMBAnalyserTask       (acquisition)  │   │
│  │            → ADMBAcquisitionController methods   │   │
│  │  Thread 2: ADMBAnalyserLiveDataTask (live image) │   │
│  └────────────┬──────────────┬──────────────┬───────┘   │
│               │              │              │           │
│          Control          Data          LiveData        │
│          asynOctet        asynOctet      asynOctet      │
│  ADMBProtocolHandler  ADMBProtocolHandler               │
└───────────────┼──────────────┼──────────────┼───────────┘
                │              │              │
           TCP :1234      TCP :1235      TCP :1236
                │              │              │
        ┌───────┴──────────────┴──────────────┴──────┐
        │     LabVIEW A1Soft / GenAcqTE application  │
        │     (MB Scientific, Windows, LV2016 32-bit) │
        └─────────────────────────────────────────────┘
                          │
                  MB Scientific
              Hemispherical Electron
                    Analyser
```

### NDArray data flow

```
asynDataWriteRead()
    │
    ├─► dataCallback(Image32Main, addr=2)   ← single scan image
    │       │
    │       └─► doCallbacksGenericPointer → NDPlugins (HDF5, stats, ROI…)
    │
    └─► dataCallback(ImageBuff, addr=0)    ← accumulated image
            │
            └─► doCallbacksGenericPointer → NDPlugins

asynLiveDataRead()
    │
    └─► liveDataCallback(addr=1)           ← live monitor
            │
            └─► doCallbacksGenericPointer → NDPva (live view)
```

---

## 3. Source Code Organisation

All source files are located in `ADMBSAnalyserApp/src/`. The `ADMBAnalyser` class is still a single class inheriting from `ADDriver`, but its ~3100 lines of implementation are split across six focused translation units. Each subsystem file contains a sentinel header (`*.h`) documenting which methods it provides, with the class declaration remaining in `ADMBAnalyser.h`.

### 3.1 ADMBAnalyser (main driver class)

**Files:** `ADMBAnalyser.h`, `ADMBAnalyser.cpp`

The central class inheriting from `ADDriver` (areaDetector). `ADMBAnalyser.h` contains the full class declaration. `ADMBAnalyser.cpp` retains:

- Constructor and destructor
- `readEnum()` — populates `mbbo/mbbi` enum records dynamically from `EAVariable::getAllowedValues()`
- `writeInt32()`, `writeFloat64()`, `writeOctet()` — translate EPICS record writes into JSON SET/ACTION commands
- `setMBSValue()` — generic helper to encode and dispatch a parameter value
- Template methods `setEAParam<T>()` — update an `EAVariable` in `paramMap`

**Constructor key actions (in order):**
1. Allocate `energy_scale[MAX_ENERGY_SCALE]` and `lens_scale[MAX_LENS_SCALE]` on the heap.
2. Call `createEAParams()` — creates all paramMap entries with placeholder values.
3. Create control/status asyn parameters and set default string params (manufacturer, model, version).
4. Create `startEventId_`, `stopEventId_` epicsEvents and `liveMutex_`.
5. Call `makeConnection()` — connects all three TCP ports, stops any running acquisition, sends hardcoded defaults to A1Soft, then calls `getAll()` to populate `paramMap` with live hardware values.
6. Spawn `ADMBAnalyserTask` (4 MB stack) and `ADMBAnalyserLiveDataTask` (4 MB stack) threads.

### 3.2 ADMBAcquisitionController — acquisition state machine

**Files:** `ADMBAcquisitionController.h`, `ADMBAcquisitionController.cpp`

Contains the acquisition thread entry points and all state-machine helpers:

| Method | Purpose |
|---|---|
| `ADMBAnalyserTask()` | Main acquisition loop — waits for start event, polls A1Soft |
| `ADMBAnalyserLiveDataTask()` | Continuous live-image streaming loop |
| `startAcquisition()` | Send START action to LabVIEW |
| `stopAcquisition()` | Send STOP action and reset status |
| `getAcquisitionStats()` | Request acquisition status via JSON |
| `getAcquisitionImage()` | Request current image frame via JSON |
| `detectorOff()` | Send DET_OFF command |
| `handleAcquisitionWaitingState()` | Reset counters, wait for start event, configure energy scales |
| `processReceivedImageIndex()` | Validate frame index, handle pre-images and frame skips |
| `readAndProcessImage()` | Request and read a full image frame |
| `updateAcquisitionProgressCounters()` | Update scan/step counters and progress PVs |
| `handleMultiImageSequence()` | Decide continue/stop for multi-image mode |
| `handleAcquisitionStatsError()` | Handle errors from stats queries |
| `readAcquisitionStats()` | Thin wrapper around `asynDataStatsWriteRead` |
| `handleAbortAfterScan()` | Check and action abort-after-scan condition |
| `handleImageDataReading()` | Read frame, update timing and progress |
| `handleAcquisitionEndSequence()` | Stop acquisition and signal stop event |

### 3.3 ADMBConnectionManager — connection lifecycle

**Files:** `ADMBConnectionManager.h`, `ADMBConnectionManager.cpp`

Manages connection establishment and status polling:

| Method | Purpose |
|---|---|
| `makeConnection()` | Establish all three TCP connections; stop any running scan; send defaults; fetch all parameters |
| `connect()` | Connect the control (JSON) asyn port |
| `connectData()` | Connect the image-data asyn port |
| `connectLiveData()` | Connect the live-preview asyn port |
| `disconnect()` | Close all three asyn port connections |
| `getAll()` | Send `GET *` and populate `paramMap` with live hardware values |
| `readStatus()` | Heartbeat: poll parameters via `GET *`; disconnect on failure |

### 3.4 ADMBDataProcessor — image and spectral processing

**Files:** `ADMBDataProcessor.h`, `ADMBDataProcessor.cpp`

Handles all image and spectra data processing:

| Method | Purpose |
|---|---|
| `setEnergyScales()` | Build and push energy-axis and lens-axis waveforms |
| `getSpectra()` | Request spectral data from A1Soft |
| `dataCallback()` | Wrap raw binary pixel data into `NDArray`; vertical flip; push to plugins |
| `liveDataCallback()` | Wrap live-preview binary data into `NDArray`; push to NDPva |
| `specCallback()` | Handle spectrum data |
| `getImageSize()` | Update image dimension parameters from hardware |
| `validateImageSize()` | Guard against zero-dimension images |
| `substract_images()` | Per-pixel image subtraction (used for Fixed-mode last-scan correction) |

### 3.5 ADMBParameterManager — EA parameter table

**Files:** `ADMBParameterManager.h`, `ADMBParameterManager.cpp`

Manages the bidirectional mapping between asyn integer parameter indices and `EAVariable` objects:

| Method | Purpose |
|---|---|
| `createEAParams()` | Initialise all ~60 EA parameters with placeholder values |
| `createEAParam()` | Create one EA parameter; register in `paramMap` and `paramNameMap` |
| `getEAParam(name)` | Look up a parameter by string name (O(log N) via `paramNameMap`) |
| `getEAParam(index)` | Look up a parameter by asyn integer index |
| `getParamIndex()` | Return asyn index for a given parameter name |
| `pushParams()` | Push all parameters to the JSON generator for a SET command |
| `pushParam()` | Push one parameter to the device via JSON |
| `updateParameters()` | Sync JSON response values back to `paramMap` and EPICS PVs |
| `printParams()` | Debug: print all parameter names and values |

### 3.6 ADMBProtocolHandler — asyn communication layer

**Files:** `ADMBProtocolHandler.h`, `ADMBProtocolHandler.cpp`

All low-level asyn port I/O:

| Method | Purpose |
|---|---|
| `asynPortConnect()` | Open a named asyn IP port |
| `asynPortDisconnect()` | Close an asyn port connection |
| `asynWriteRead()` | Send a JSON command and receive the response on the control channel |
| `tryWriteReadCommand()` | Parse a JSON reply and validate the response/id |
| `doJsonCommand()` | Dispatch the decoded JSON command to the parameter table |
| `flushData()` | Drain the data channel (discard stale frames) |
| `flushLiveData()` | Drain the live-data channel |
| `asynDataStatsWriteRead()` | Send `GET_ACQ_STATS` and read the binary header from the data port |
| `asynDataWriteRead()` | Send `GET_IMAGE` and read the full image frame from the data port |
| `asynLiveDataRead()` | Read one live-preview frame from the live-data port |

### 3.7 EAVariable hierarchy

**Files:** `EAVariable.h`, `EAVariable.cpp`

A lightweight polymorphic type system mapping the four LabVIEW parameter types to C++ objects:

```
EAVariable (abstract base)
  ├── EADouble  — floating-point, with optional [min, max]
  ├── EAInt     — integer, with [min=0, max=100000] defaults
  ├── EAEnum    — integer index into an allowed-values string vector
  └── EAString  — free-form string
```

All subtypes expose a uniform `setValue(string|int|double)` / `getStringValue()` / `getIntValue()` / `getDoubleValue()` interface.  
`getAllowedValues()` on an `EAEnum` is used by `readEnum()` to populate EPICS `mbbo/mbbi` records dynamically.

### 3.8 JsonGenerator

**Files:** `ADMBSAnalyserApp/JsonGenerator/JsonGenerator.h`, `ADMBSAnalyserApp/JsonGenerator/JsonGenerator.cpp`

Wraps **RapidJSON** (bundled header-only library) to build and parse all JSON messages exchanged with A1Soft.

- **Build side:** `get()`, `put()`, `action()`, `startAcq()`, `stopAcq()`, `getAcqStats()`, `getImg()`, `detectorOff()` — all return `std::string` JSON payloads.
- **Parse side:** `parseResponse()` — populates `returnVariables` (a `vector<EAVariable*>`) from the parsed JSON, handling Double/Int/Enum/String types and extracting limits.
- **State kept:** `cmd`, `rpnse`, `act`, `spectrum`, `returnVariables`, `ADParamSet`, and a monotonically increasing command/reply index for out-of-order detection.

### 3.9 EPICS database (detApp.template)

**File:** `ADMBSAnalyserApp/Db/detApp.template`

An EPICS substitution template (~1200 lines) creating all PV records for the driver. It includes `ADBase.template` (standard areaDetector fields) then adds MBS-specific records grouped by type:

- `ao/ai` pairs for floating-point parameters (KE ranges, step size, deflectors…)
- `mbbo/mbbi` pairs for enum parameters (AcqMode, LensMode, PassEnergy)
- `longout/longin` pairs for integer parameters
- `stringout/stringin` pairs for string metadata
- `waveform` records for `EScale_RBV` (100,000 elements) and `LensScale_RBV` (2,000 elements)
- Progress and timing readbacks

---

## 4. Communication Protocol

All communication with A1Soft is via the `GenAcqTE` VI. The server is enabled by setting `TangoInstance = EPICS` in A1Soft's `HardwareDefinitions.txt`.  
See `documentation/Server_Interface_Control.md` and `documentation/Server_User_Manual` for the authoritative reference.

### 4.1 Control channel (TCP port 1234)

JSON text messages, newline-terminated (`\r\n`). A monotonically increasing `"id"` field in both command and reply is used to detect out-of-order responses.

**GET all parameters:**
```json
{"cmd":"GET","id":1,"values":"*"}
```
**Response:**
```json
{"response":"OK","id":1,"values":[
  {"name":"centreKe","type":"Double","value":200.0,"limits":[-10000.0,10000.0]},
  {"name":"acqMode","type":"Enum","value":"Fixed","allowed values":["Fixed","Swept","Dither"]},
  {"name":"numSteps","type":"Int","value":100,"limits":[0,500]},
  {"name":"nameString","type":"String","value":"scan001"}
]}
```

**SET a parameter:**
```json
{"cmd":"SET","id":2,"values":[{"centreKe":200.0}]}
```

**ACTION commands:**
```json
{"cmd":"ACTION","id":3,"values":"START"}
{"cmd":"ACTION","id":4,"values":"STOP"}
{"cmd":"ACTION","id":5,"values":"GET_ACQ_STATS"}
{"cmd":"ACTION","id":6,"values":"GET_IMAGE"}
{"cmd":"ACTION","id":7,"values":"DET_OFF"}
{"cmd":"ACTION","id":8,"values":"LOAD_RP_DEFAULT"}
```

For ACTION commands the response also includes an `acqState` boolean field indicating whether acquisition is currently active.

**Notes on SET behaviour (from A1Soft server):**
- If the new value equals the current value, A1Soft takes no action and returns `OK` immediately.
- If the value is new and within limits, it is applied to the GenAcqTE front panel and then verified.

### 4.2 Data channel (TCP port 1235)

Pure binary. Two image payloads are streamed per detected frame. A1Soft writes data as a LabVIEW byte array (big-endian for multi-byte integers in the header section).

**Header format (40 bytes, 10 × uint32 big-endian):**

| Field | Description | Notes |
|---|---|---|
| Message start marker | Always `0x0000F0F0` | Used to detect stream alignment; treat any other value as corrupt/stale |
| Frame index | Signed; negative values = swept-mode pre-images | Cumulative across acquisitions; not reset between runs |
| Acquisition state | 0 = standby / completed; 1 = running (unlimited-scan mode only); 2 = moving | For finite-scan modes the state returns to 0 immediately after the last frame is written |
| Completed scans | Number of scans fully completed so far | |
| Image1 width | Width of Image32Main (pixels) | 0 in a stats-only (zero-dim placeholder) response |
| Image1 height | Height of Image32Main | 0 in a stats-only response |
| Image1 length | Byte length of Image32Main data | 0 = no image payload follows (stats-only response) |
| Image2 width | Width of Image2 (pixels) | |
| Image2 height | Height of Image2 | |
| Image2 length | Byte length of Image2 data | |

**Image payload:**  
- **Image1** is always `Image32Main` from A1Soft (single acquisition frame).  
- **Image2** is `Image32Main + ImageBuf` (accumulated) in Swept mode, or `ImageBuf` only otherwise.

After the header, two raw `epicsInt32` pixel arrays follow: Image1, then Image2.

The driver reads the header first (via `asynDataStatsWriteRead`), then on the next pass reads the full payload (via `asynDataWriteRead`).

### 4.3 Live-data channel (TCP port 1236)

Same structure as the data channel but with a reduced header (marker, index set to `−1`, width, height, data length), followed by one `epicsInt32` pixel array. Streamed continuously at a rate configured in A1Soft's `parameters.ini` (default 3 Hz). Read by `ADMBAnalyserLiveDataTask`.

---

## 5. Acquisition State Machine

`ADMBAnalyserTask` runs an infinite loop. When `ADAcquire=0` it blocks on `epicsEventWait(startEventId_)`. When `ADAcquire=1` it polls A1Soft for data. The state machine is now decomposed into focused helper methods (see [Section 3.2](#32-admbacquisitioncontroller--acquisition-state-machine)).

### 5.1 Fixed / Dither mode

- Frame indices count from **1** upward to `numScans`.
- `totSteps = numScans`; one scan = one frame.
- `previousScanNumber == currentScanNumber` triggers completion / next-image logic.
- In Fixed mode the last scan's `Image32Main` frame from LabVIEW contains zeros; the driver corrects this in `dataCallback()` by computing `Image32Main_corrected = ImageBuff_current − ImageBuff_previous`.
- Immediately after acknowledging `START`, LabVIEW pushes a **readiness signal** to the data socket: a header with `index = 0`. The acquisition controller initialises `lastIndex = -1` (not 0) so that this signal is correctly detected (`0 ≠ -1`); `waitingForZeroIndex` is cleared and `lastIndex` set to `0`. Real frames (index ≥ 1) are then processed normally. Using `lastIndex = 0` would silently swallow the readiness signal and cause the first acquisition after IOC startup to deadlock.

### 5.2 Swept mode

- Frame indices count from **0** upward; negative indices signal pre-image (settling) frames that are counted for progress display but not pushed to plugins.
- `totSteps = numScans × numSteps`.
- A scan completes when `imageAcqCounter % numSteps == 0`.

### 5.3 Multi-image (ADImageMultiple) mode

Both modes support `ADImageMultiple`: after `numImages` full scans complete, the driver re-signals A1Soft to start another scan, resets counters, and continues until the requested number of images is reached.

### 5.4 Known LabVIEW quirks handled

| Quirk | Workaround |
|---|---|
| Wrong frame index returned on the last frame of a swept scan | Index is corrected by detecting a shift of exactly `numSteps` and overwriting `receivedIndex = currentIndex` |
| `Image32Main` contains zeros for the last scan in fixed mode | Corrected in `dataCallback()` by computing `Image32Main_corrected = ImageBuff_current − ImageBuff_previous`, stored in `pArrays[2]` before the callback |
| LabVIEW drops the connection on inactivity | On reconnect, a forced disconnect/reconnect cycle (`pasynCommonSyncIO->disconnectDevice` + `connectDevice`) with a 1-second sleep is performed |
| **Zero-dimension placeholder header before each frame (scan 2 onwards)** | LabVIEW writes a 40-byte header with `imgWidth = imgHeight = 0` to the data socket before the real frame header for every scan after the first. `asynDataWriteRead` detects this (width = 0 or height = 0 with a valid marker), immediately reads the follow-up 40-byte header, and processes the real frame normally. If the follow-up header marker is unexpected, `flushData()` is called to resync. |
| `state` field is always 0 for finite-scan acquisitions | The driver does not rely on `state` to detect acquisition completion; it uses frame-index tracking (`lastIndex`) instead |

---

## 6. Build Instructions

Requires a working EPICS base R3.14.12.7 installation and the `asyn` and `areaDetector` (ADCore) support modules. Adjust `configure/RELEASE.local` to point to your module paths (see `configure/RELEASE.local` for the Diamond defaults).

```bash
# From the top-level ADMBSAnalyser directory:
make
```

The build system compiles in this order:
1. `ADMBSAnalyserApp/JsonGenerator/`  → `libJsonGenerator.so`
2. `ADMBSAnalyserApp/src/`            → `libADMBSAnalyser.so`  
   (compiles `ADMBAnalyser.cpp` + all five subsystem `.cpp` files)
3. `ADMBSAnalyserApp/Db/`             → expanded `.db` files
4. `iocs/example/`                    → example IOC
5. `etc/tests/`                       → unit test executables (compiled but not installed)

### 6.1 Unit tests

Standalone unit tests live in `etc/tests/`. They cover the EPICS-independent
layers of the driver and require only a plain C++11 compiler — no EPICS
installation needed.

The test executables are **compiled automatically** as part of every full IOC
build (`make install`), so a code change that breaks compilation will fail the
build immediately.

To also **run** the tests and see pass/fail output, use:

```bash
cd etc/tests
make run
```

This is recommended whenever modifying any of the files listed below.
Each test suite exits with a non-zero status if any check fails, making it
suitable for use in automated CI scripts.

| Test executable            | Source file(s) under test                                       |
|----------------------------|-----------------------------------------------------------------|
| `test_AcquisitionCounters` | `AcquisitionCounters.cpp` — scan/step counter logic             |
| `test_EAVariable`          | `EAVariable.cpp` — parameter type hierarchy                     |
| `test_JsonGenerator`       | `JsonGenerator.cpp` — JSON building and parsing                 |
| `test_FrameProtocol`       | `FrameProtocol.cpp` — binary-frame parsers (MockTransport-based)|
| `test_ImageArithmetic`     | `ImageArithmetic.h` — pixel subtraction arithmetic              |

---

## 7. IOC Startup (example)

The example startup script (`iocs/example/iocBoot/iocexample/stexample.src`) illustrates a complete deployment:

```bash
# Increase CA buffer for large image arrays (up to ~20 MB)
epicsEnvSet "EPICS_CA_MAX_ARRAY_BYTES", '20000000'

# Configure three asyn IP ports pointing at the LabVIEW host
drvAsynIPPortConfigure("MB.IP",        "labview-host.example.com:1234", 100, 0, 0)
drvAsynIPPortConfigure("MB.IPDATA",    "labview-host.example.com:1235", 100, 0, 0)
drvAsynIPPortConfigure("MB.IPLIVEDATA","labview-host.example.com:1236", 100, 0, 0)

# Create the analyser driver instance
# ADMBAnalyserConfig(portName, ctrlPort, dataPort, livePort,
#                   maxBuffers, maxMemory, priority, stackSize, debugLevel)
ADMBAnalyserConfig("MB.CAM","MB.IP","MB.IPDATA","MB.IPLIVEDATA", 50, 0, 0, 100000, 5)

# Standard areaDetector plugins: array output, ROI, stats, HDF5, PVAccess
NDStdArraysConfigure("MB.image", 16, 0, "MB.CAM", 2, ...)
NDROIConfigure(...)
NDStatsConfigure(...)
NDFileHDF5Configure(...)
NDPvaConfigure(...)

dbLoadRecords 'db/example_expanded.db'
iocInit
```

The `debugLevel` argument (last parameter) controls verbosity: 0 = errors only, 5 = full trace.

---

## 8. Key EPICS PV Reference

PV prefix: `$(P)$(R)` (e.g. `BL05I-EA-SIM-02:`)

### Acquisition control

| PV | Type | Description |
|---|---|---|
| `Acquire` | bo/bi | Start (1) / Stop (0) acquisition |
| `AcqMode` | mbbo/mbbi | Fixed / Swept / Dither |
| `NumScans` | longout/longin | Number of scans per image |
| `NumSteps` | longout/longin | Energy steps per scan (Swept only) |
| `Frames` | ao/ai | Exposure time per step in ms (maps to `ADAcquireTime` × 1000) |
| `AbortAfterScan` | longout | Stop acquisition after this many scans (0 = disabled) |
| `PAUSE` | bo/bi | Pause / resume acquisition |
| `CONNECT` | longout | Write any value to trigger reconnection |

### Energy settings

| PV | Type | Description |
|---|---|---|
| `CentreKE` | ao/ai | Centre kinetic energy (Fixed/Dither mode) |
| `StartKE` | ao/ai | Start kinetic energy (Swept mode) |
| `EndKE` | ao/ai | End kinetic energy (Swept mode) |
| `StepSize` | ao/ai | Energy step size in eV (Swept mode) |
| `PassEnergy` | mbbo/mbbi | Pass energy (values from hardware, e.g. PE001…PE200) |
| `LensMode` | mbbo/mbbi | Lens mode (values from hardware) |
| `DeflX` | ao/ai | X deflector voltage |
| `DeflY` | ao/ai | Y deflector voltage |
| `DithSteps` | longout/longin | Number of dither steps (Dither mode) |
| `SpinOffset` | ao/ai | Spin offset energy |

### Spatial / binning parameters

| PV | Type | Description |
|---|---|---|
| `StartX` | longout/longin | Region of interest start X |
| `StartY` | longout/longin | Region of interest start Y |
| `EndX` | longout/longin | Region of interest end X |
| `EndY` | longout/longin | Region of interest end Y |
| `NumSlice` | longout/longin | Number of slices |
| `SoftBinX` | longout/longin | Software binning in X |
| `SoftBinY` | longout/longin | Software binning in Y |

### Detector safety

| PV | Type | Description |
|---|---|---|
| `DetectorOff` | bo | Manually switch off detector voltages |

### Progress and timing

| PV | Type | Description |
|---|---|---|
| `Progress_RBV` | longin | Total progress (0 → TotSteps) |
| `ProgressPct_RBV` | longin | Progress as percentage |
| `CurrentStepNumber_RBV` | longin | Current step within scan |
| `CurrentScanNumber_RBV` | longin | Current scan number |
| `CompletedScans_RBV` | longin | Scans fully completed |
| `ScanTime_RBV` | ai | Time elapsed in current scan (s) |
| `LastScanTime_RBV` | ai | Duration of the last completed scan (s) |
| `TotalTime_RBV` | ai | Total acquisition time so far (s) |

### Calibration waveforms

| PV | Type | Description |
|---|---|---|
| `EScale_RBV` | waveform (DOUBLE, 100000) | Energy axis scale array |
| `LensScale_RBV` | waveform (DOUBLE, 2000) | Lens axis scale array |

### Metadata / scan naming

| PV | Type | Description |
|---|---|---|
| `NameString` | stringout/stringin | Scan name |
| `RegName` | stringout/stringin | Region name |
| `Comment1` | stringin | Comment field |
| `GeneratedName` | stringin | Auto-generated scan name from A1Soft |
| `StartTime` | stringout | Acquisition start time |

---

## 9. Refactoring History and Code Quality

This section summarises the systematic refactoring carried out on the driver source, the fixes applied, and the issues that remain open.

### 9.1 Phase 1–4: Acquisition state-machine decomposition

The original `ADMBAnalyserTask()` was a monolithic ~420-line function with six levels of nested conditionals and deeply interleaved concerns (state management, protocol operations, error handling, progress tracking, abort logic). During Phases 1–4 this was decomposed into 10 focused helper methods, reducing the main loop to ~210 lines with at most 2–3 levels of nesting.

**Helper methods introduced:**

| Method | Lines | Responsibility |
|---|---|---|
| `handleAcquisitionWaitingState()` | ~73 | Reset counters; wait for start event; configure energy scales |
| `handleMultiImageSequence()` | ~42 | Multi-image continue/stop decision |
| `processReceivedImageIndex()` | ~67 | Index validation; pre-image handling; frame-skip recovery |
| `readAndProcessImage()` | ~53 | Image data acquisition; timing |
| `updateAcquisitionProgressCounters()` | ~40 | All progress PV updates |
| `handleAcquisitionStatsError()` | ~10 | Centralised error state management |
| `readAcquisitionStats()` | ~8 | Thin wrapper around `asynDataStatsWriteRead` |
| `handleAbortAfterScan()` | ~16 | Abort-after-scan FSM |
| `handleImageDataReading()` | ~65 | Frame reading; timing; scan completion |
| `handleAcquisitionEndSequence()` | ~8 | Cleanup and stop signal |

### 9.2 Phase 5: Subsystem separation into translation units

Following Phase 4, the ~3400-line `ADMBAnalyser.cpp` was split into six focused translation units while keeping a single `ADMBAnalyser` class. No new classes were introduced; the subsystem `.cpp` files are simply separate compilation units for groups of methods. Each subsystem has a sentinel header documenting its contents.

| File | Lines (approx.) | Content |
|---|---|---|
| `ADMBAnalyser.cpp` | ~500 | Constructor, write handlers, `setMBSValue`, template instantiations |
| `ADMBAcquisitionController.cpp` | ~700 | Acquisition thread and all state-machine helpers |
| `ADMBConnectionManager.cpp` | ~300 | Connection management and status polling |
| `ADMBDataProcessor.cpp` | ~400 | Image/spectral callbacks; voltage reapplication |
| `ADMBParameterManager.cpp` | ~350 | EA parameter table management |
| `ADMBProtocolHandler.cpp` | ~400 | All asyn port I/O |

**Benefits achieved:**
- Independently compilable units reduce incremental build times
- Clear single-responsibility boundaries for each subsystem
- Code navigation and review simplified considerably

### 9.3 Fixes applied during refactoring

The following issues (identified during code review) were addressed:

| Issue | Fix |
|---|---|
| **Duplicate voltage re-application code in four places** | ~~Extracted into `reapplyVoltages()`~~ — subsequently removed entirely; LabVIEW reapplies voltages itself after parameter changes |
| **O(N) parameter name lookup** | Added `paramNameMap` (a `std::map<std::string, int>`) populated in `createEAParam()`; `getParamIndex()` is now O(log N) |
| **Excessive thread stack size** (240 MB total for 2 threads) | Replaced `RETURN_BUFFER_DATA * 3` with `THREAD_STACK_SIZE = 4 * 1024 * 1024` (4 MB); image buffers moved to the heap |
| **`createEAParams` / `updateParameters` memory leaks** | `paramMap` changed from `std::map<int, EAVariable*>` to `std::map<int, std::unique_ptr<EAVariable>>`; ownership is now explicit |
| **`set_debug_level` defined in a header** (duplicate symbol risk) | Function is now only declared in `ADMBAnalyser.h`; defined once in the appropriate `.cpp` file |
| **Zero-byte body reads misaligning the data stream** | Added `if (data_msg_length > 0)` guard before both image-body reads in `asynDataWriteRead`; previously `pasynOctetSyncIO->read(buf, 0, …)` silently consumed one byte per call, shifting all subsequent reads by one byte |
| **Stale bytes mis-parsed as valid acquisition stats** | Added `if (header_marker != 0xF0F0)` check at the start of `asynDataStatsWriteRead`; the function now returns `asynTimeout` immediately when the marker is wrong, preventing garbage data from being decoded as a valid stats header |
| **Zero-dimension placeholder frame consuming the following real frame** | `asynDataWriteRead` detects a placeholder header (`imgWidth = 0` or `imgHeight = 0` with a valid marker), reads the follow-up 40-byte header (the real frame), and processes it with the normal `WRITEREAD_TIMEOUT`; falls back to `flushData()` if the follow-up marker is unexpected. LabVIEW sends this placeholder as a timing signal before every real frame from scan 2 onwards |
| **First acquisition after IOC startup deadlocked** | Changed `lastIndex` initialisation from `0` to `-1` in three places in `ADMBAcquisitionController.cpp`. LabVIEW signals readiness by pushing `index = 0` to the data socket after START; with `lastIndex = 0` the comparison `receivedIndex != lastIndex` was false and the signal was silently swallowed, leaving `waitingForZeroIndex = true` permanently |

### 9.4 Remaining known issues

The following issues were identified during code review but have not yet been addressed:

#### Memory management

**`substract_images()` — per-pixel heap allocations**  
Three `char*` arrays are heap-allocated inside the pixel loop; `dataSize` is always `sizeof(epicsInt32) = 4`. These allocations are unnecessary. Recommend working directly with typed `epicsInt32*` pointers:

```cpp
char* ADMBAnalyser::substract_images(const char* image1, const char* image2,
                                     int length, int /*dataSize*/) {
    char *result = new char[length * sizeof(epicsInt32)];
    const epicsInt32 *p1 = reinterpret_cast<const epicsInt32*>(image1);
    const epicsInt32 *p2 = reinterpret_cast<const epicsInt32*>(image2);
    epicsInt32       *pr = reinterpret_cast<epicsInt32*>(result);
    for (int i = 0; i < length; ++i) pr[i] = p1[i] - p2[i];
    return result;
}
```

**`dataCallback()` — unnecessary heap allocation for image flip**  
An intermediate `imageBuffer` is allocated, the flip is written there, then `memcpy`'d into `pImage->pData`. Since `pImage->pData` is already allocated by `pNDArrayPool->alloc()`, the flip can be performed directly into `pData`.

#### Bug in `liveDataCallback()` image flip

The row-copy end pointer is `((i+1)*width - 1)*dataSize`, which is **one pixel short** per row. Should be `(i+1)*width*dataSize`. This introduces a systematic one-pixel corruption in every live-preview row.

#### String search in `asynWriteRead`

Two `std::string::find("{\"cmd\":\"GET\"}")` calls execute on every command. Since `jg->cmd` already tracks the command type, these can be replaced with a direct enum comparison, eliminating two string constructions and two O(N) searches per command.

#### `EADouble` constructor parameter naming

In `EAVariable.cpp`, the `EADouble` constructor parameters are named `m_x` (max) and `m_n` (min) but the member initialiser list stores them in the expected order. Renaming to `m_min` / `m_max` would remove the ambiguity.

#### Miscellaneous

| Issue | Location | Recommendation |
|---|---|---|
| `sprintf(cmd, jsonOut.c_str())` used as a string copy — format-string injection risk if `jsonOut` contains `%` characters | `writeInt32`, `writeFloat64` | Use `snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str())` |
| `EAEnum::setValue(int)` performs an unsigned comparison; negative `int` values silently wrap and pass | `EAVariable.cpp` | Add `if (v < 0) return 1;` before the cast |
| Dead debug loop in `dataCallback()` iterates only 8 bytes (uses `sizeof(char*)` instead of array length) | `dataCallback()` | Remove or fix the loop bound |
| RapidJSON headers duplicated in `JsonGenerator/` and `src/rapidjson/` | Build structure | Consolidate into one location |

### 9.5 Phase 6 onward: supervised refactoring plan

The issues above, plus a fresh full-codebase audit (logging-level consistency, thread-safety,
additional memory-safety findings, dead-code candidates, and test-coverage gaps), have been
organised into a numbered, independently-reviewable set of phases in
[documentation/REFACTORING_PLAN.md](documentation/REFACTORING_PLAN.md). Apply one phase at a
time; see that document for risk ratings and validation steps per phase. A companion document,
[documentation/Architecture_And_Operations.md](documentation/Architecture_And_Operations.md),
provides Mermaid sequence/state/component diagrams and a consolidated error-condition /
usage-pattern reference.

---

## 10. Licence / Acknowledgements

This driver was developed at **Diamond Light Source** for use on beamlines equipped with the MB Scientific hemispherical electron analyser.  
It uses the **areaDetector** framework (https://github.com/areaDetector) and **RapidJSON** (https://rapidjson.org, MIT licence).

The A1Soft server documentation (interface control document and user manual) is provided by MB Scientific and is included in the `documentation/` directory for reference.
