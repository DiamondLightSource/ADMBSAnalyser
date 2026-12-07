# LabVIEW Interface Requirements for ADMBSAnalyser

**Document scope:** This document describes all inputs and outputs required at the boundary between the LabVIEW application (A1Soft / GenAcqTE) and the C++ EPICS driver (ADMBSAnalyser). It is written from the perspective of the C++ driver: what it expects LabVIEW to provide, and what it sends to LabVIEW.
Internal implementation details of either side are intentionally omitted.

---

## 1. Transport Layer

### 1.1 Three independent TCP socket connections

The C++ driver requires **three separate TCP/IP socket connections** to be offered by the LabVIEW application simultaneously. All three must be available before acquisition can start.

| Socket | Direction | Purpose |
|--------|-----------|---------|
| **JSON/Control socket** | Bidirectional | Sending commands and receiving parameter values / acknowledgements |
| **Data socket** | LabVIEW → C++ | Transferring acquired image frames on request |
| **Live-data socket** | LabVIEW → C++ | Streaming a continuous live preview image |

The port numbers are configured in LabVIEW's `parameters.ini` file (keywords `json_socket`, `data_socket`, `live_data_socket`). The default values used by the reference test client are **1234**, **1235**, and **1236** respectively. The C++ driver receives the port names as constructor arguments at IOC startup.

### 1.2 Connection behaviour

- LabVIEW must accept reconnections at any time on all three sockets. The C++ driver performs a forced disconnect/reconnect sequence on each socket at startup and after a detected failure.
- LabVIEW must not close the JSON socket due to inactivity; the driver inserts a 1-second wait after reconnecting to allow the LabVIEW server to be ready before the first message is sent.
- All three sockets must remain open and accepting data independently. The driver uses the JSON socket for commands and uses completely separate socket handles for the data and live-data channels.

---

## 2. JSON Control Channel Protocol

All communication on the JSON/control socket uses **line-delimited JSON** messages, each terminated with **`\r\n`** (CR + LF). Messages are synchronous: the C++ driver sends one command and waits for a single reply before sending the next.

### 2.1 Command message format (C++ → LabVIEW)

```json
{"cmd": "<COMMAND>", "id": <integer>, "values": <VALUE>}
```

| Field | Type | Description |
|-------|------|-------------|
| `cmd` | String | One of: `GET`, `SET`, `ACTION`, `DATA` |
| `id` | Integer | Monotonically-incrementing message index. Used by the driver to detect out-of-order replies. |
| `values` | String / Object / Integer | Meaning depends on `cmd` (see below) |

### 2.2 Response message format (LabVIEW → C++)

```json
{"response": "OK|ERROR", "id": <integer>, "acqState": <boolean>, "values": [...]}
```

| Field | Type | Description |
|-------|------|-------------|
| `response` | String | `OK` on success, `ERROR` on failure |
| `id` | Integer | Must echo back the `id` of the command being replied to |
| `acqState` | Boolean | Current acquisition running state (included in ACTION responses) |
| `values` | Array | For GET/SET responses: list of parameters, each with `name`, `value`, `type` fields |
| `Error` | String | Human-readable error description, present when `response` is `ERROR` |

If `response` is `ERROR` the driver records the error string in the EPICS status message PV and stops processing.

If the `id` in the response does not match the `id` in the command, the driver treats this as a protocol error.

### 2.3 Commands

#### GET – Read one or more parameters
```json
{"cmd": "GET", "id": 1, "values": "*"}
{"cmd": "GET", "id": 2, "values": "centreKe"}
```

`values` is either the string `"*"` (request all parameters) or a comma-separated list of parameter names. LabVIEW must return the current value and type for every requested parameter in the response `values` array.

#### SET – Write one or more parameters
```json
{"cmd": "SET", "id": 3, "values": {"centreKe": "200.0"}}
{"cmd": "SET", "id": 4, "values": {"acqMode": "Fixed"}}
```

`values` is a JSON object of `parameter_name: value_as_string` pairs. LabVIEW must apply the change (if the value differs from the current value and is within limits), then return the resulting values in the response, confirming what was actually set.

If the value is unchanged, LabVIEW acknowledges with `OK` without touching the hardware. If the value is out of range, LabVIEW returns `ERROR`.

#### ACTION – Trigger a LabVIEW operation
```json
{"cmd": "ACTION", "id": 5, "values": "START"}
```

`values` is a single action string. The supported actions are:

| Action string | Description |
|---------------|-------------|
| `START` | Start an acquisition |
| `STOP` | Abort or stop the current acquisition |
| `GET_IMAGE` | Initiate a transfer of the current image over the data socket |
| `GET_ACQ_STATS` | Write only the data header (no image) to the data socket |
| `DET_OFF` | Switch the detector off |
| `MONITOR_ON` | Enable live-data streaming |
| `MONITOR_OFF` | Disable live-data streaming |

LabVIEW must respond with a JSON acknowledgement for every ACTION before writing any data to the data socket.

#### DATA – Request image at a specific index (alternative data request path)
```json
{"cmd": "DATA", "id": 6, "index": 3}
```

`index` is the frame index to retrieve. This is an alternative to the `GET_IMAGE` action for index-addressed frame retrieval.

---

## 3. Data Socket Binary Protocol

Data is written by LabVIEW to the data socket in **big-endian (network byte order)** binary. All integer fields are 4 bytes wide (32-bit signed or unsigned). The C++ driver never writes to the data socket; it only reads.

### 3.1 Acquisition status header (GET_ACQ_STATS)

When LabVIEW receives `GET_ACQ_STATS`, it writes exactly **40 bytes** to the data socket. No image data follows.

| Byte offset | Size | Field | Description |
|-------------|------|-------|-------------|
| 0–3 | 4 | Marker | Validity marker; must equal `0xF0F0` |
| 4–7 | 4 | Frame index | Index of the most recently acquired frame. Starts at **1** in Fixed and Dither modes; starts at **0** in Swept mode. |
| 8–11 | 4 | Acquisition state | `0` = standby, `1` = running, `2` = moving |
| 12–15 | 4 | Active scan | Number of the currently executing scan |
| 16–39 | 24 | Reserved | Padding to 40 bytes; may be zero |

If the marker field is not `0xF0F0`, the C++ driver treats the message as corrupt and flushes the data channel.

### 3.2 Full image data (GET_IMAGE)

When LabVIEW receives `GET_IMAGE`, it writes a **40-byte header** followed by **two image arrays** to the data socket.

#### Header (40 bytes)

| Byte offset | Size | Field | Description |
|-------------|------|-------|-------------|
| 0–3 | 4 | Marker | Must equal `0xF0F0` |
| 4–7 | 4 | Frame index | Index of this image frame (negative = invalid/pre-scan). Starts at **1** in Fixed and Dither modes; starts at **0** in Swept mode. |
| 8–11 | 4 | Acquisition state | `0` = standby, `1` = running, `2` = moving |
| 12–15 | 4 | Completed scans | Number of fully completed scans so far |
| 16–19 | 4 | Image1 width | Column count of Image1 |
| 20–23 | 4 | Image1 height | Row count of Image1 |
| 24–27 | 4 | Image1 byte length | Total bytes in Image1 array |
| 28–31 | 4 | Image2 width | Column count of Image2 |
| 32–35 | 4 | Image2 height | Row count of Image2 |
| 36–39 | 4 | Image2 byte length | Total bytes in Image2 array |

#### Image arrays

Immediately after the header, Image1 data is written, then Image2 data.

| Image | A1Soft source | Content |
|-------|---------------|---------|
| **Image1** | `Image32Main` | Single-acquisition image (the most recently completed full scan or step) |
| **Image2** | `ImageBuf` in Fixed/Dither mode; `ImageBuf + Image32Main` in Swept mode | Accumulated/cumulative image across all completed scans |

- Each pixel is a **32-bit signed integer (`Int32`)**, 4 bytes, big-endian.
- Total bytes per image = `width × height × 4`.
- If `frame_index < 0`, the frame is considered invalid (pre-scan dummy) and the C++ driver discards the image data without publishing it to EPICS.

### 3.3 Timing constraints

The driver uses a 100 ms timeout when polling for the status header and a 1.5 s timeout when reading full image data. LabVIEW must write the complete header and both image arrays within this window once the GET_IMAGE action has been acknowledged.

---

## 4. Live-Data Socket Binary Protocol

LabVIEW streams live preview frames continuously to the live-data socket at a rate configured in `parameters.ini` (default ~3 Hz). The C++ driver never writes to this socket; it only reads.

Each frame consists of a **20-byte header** followed by the image data.

### 4.1 Live-data header (20 bytes)

| Byte offset | Size | Field | Description |
|-------------|------|-------|-------------|
| 0–3 | 4 | Marker | Must equal `0xF0F0` |
| 4–7 | 4 | Frame index | Always `-1` for live-data frames |
| 8–11 | 4 | Image width | Column count |
| 12–15 | 4 | Image height | Row count |
| 16–19 | 4 | Byte length | Total bytes of image data that follow |

### 4.2 Live-data image

- Same pixel format as full image data: **32-bit signed integer (`Int32`)**, big-endian.
- Total bytes = `width × height × 4`.
- If the marker field is not `0xF0F0` the driver flushes the live socket and waits for the next valid frame.

The C++ driver reads live data from a dedicated EPICS thread independently of the acquisition thread. The live socket must remain open and streaming regardless of whether an acquisition is in progress.

---

## 5. LabVIEW Parameters Accessible via GET/SET

All parameters below are transferred over the JSON control channel. The JSON parameter name (as used in GET/SET messages) is listed alongside the corresponding EPICS PV record suffix for reference.

### 5.1 Parameters that the C++ driver can set (C++ → LabVIEW on user request)

| JSON name | Type | Allowed values | EPICS PV suffix | Notes |
|-----------|------|----------------|-----------------|-------|
| `acqMode` | Enum/String | `Fixed`, `Swept`, `Dither` | `AcqMode` | Acquisition mode; drives which other parameters are relevant |
| `centreKe` | Float | −10 000 to 10 000 | `CentreKE` | Centre kinetic energy; used in Fixed and Dither modes |
| `startKe` | Float | −10 000 to 10 000 | `StartKE` | Start kinetic energy; used in Swept mode |
| `endKe` | Float | −10 000 to 10 000 | `EndKE` | End kinetic energy; used in Swept mode (also set indirectly when `NumSteps` is changed) |
| `stepSize` | Float | > 0 | `StepSize` | Energy step size; Swept mode only (default set to 0.01 when switching to Swept) |
| `dithSteps` | Unsigned Int | 1 – 1 000 | `DithSteps` | Number of dither steps; Dither mode only. Hard-coded to 18 on first connection |
| `frames` | Unsigned Int | 0 – 120 | `Frames` | Number of frames per step (exposure time in ms is `frames / 1000`) |
| `numScans` | Unsigned Int | 0 – 10 000 | `NumScans` | Total number of scans to complete |
| `lensMode` | Enum/String | `L4Ang0d6`, `L4Ang0d8`, `L4Ang1d6`, `L4Ang3d9`, `L4Spat5` | `LensMode` | Lens operating mode |
| `passEnergy` | Enum/String | `PE001`, `PE002`, `PE005`, `PE010`, `PE020`, `PE030`, `PE050`, `PE100`, `PE200` | `PassEnergy` | Pass energy selection |
| `deflX` | Float | | `DeflX` | Deflector X |
| `deflY` | Float | | `DeflY` | Deflector Y |
| `addFms` | Unsigned Int | | `AddFms` | Additional frames |
| `regName` | String | | `RegName` | Region name |
| `nameString` | String | | `NameString` | Measurement name |
| `relativePath` | String | | `RelativePath` | Relative file path for data saving |
| `comment1` | String | | `Comment1` | Free-text comment |
| `startTime` | String | | `StartTime` | Start time string |
| `startX` | Integer | > 0 | `StartX` | Detector ROI start column |
| `startY` | Integer | > 0 | `StartY` | Detector ROI start row |
| `endX` | Integer | > 0 | `EndX` | Detector ROI end column |
| `endY` | Integer | > 0 | `EndY` | Detector ROI end row |
| `numSlice` | Integer | > 0 | `NumSlice` | Number of spatial slices |
| `softBinX` | Integer | > 0 | `SoftBinX` | Software binning in X (triggers image size recalculation) |
| `softBinY` | Integer | > 0 | `SoftBinY` | Software binning in Y (triggers image size recalculation) |
| `spinOffs` | Float | | `SpinOffs` | Spin offset |
| `presentation` | Enum | `EDC`, `IMAGE`, `Y Distribution` | `Presentation` | Data presentation mode |

> **Mode constraints enforced by the C++ driver:**
> - `NumSteps` cannot be set in Fixed or Dither mode.
> - `DithSteps` cannot be set in Fixed or Swept mode.
> - Setting `NumSteps` in Swept mode implicitly adjusts `EndKE` based on the current `StartKE` and `StepSize`.

### 5.2 Parameters returned by LabVIEW (read-only from the C++ side)

These are returned in GET responses and in responses to every SET command. The C++ driver uses their values to update EPICS PVs and to drive the energy/lens scale calculations.

| JSON name | Type | EPICS PV suffix | Notes |
|-----------|------|-----------------|-------|
| `actScans` | Unsigned Int | `ActScans_RBV` | Number of active/completed scans (reported by LabVIEW) |
| `dateNumber` | Boolean | `DateNumber_RBV` | |
| `dbl10` | Float | `Dbl10_RBV` | Spare double |
| `firstEnergy` | Float | `FirstEnergy_RBV` | First energy step |
| `fitting` | Enum | `Fitting_RBV` | Peak fitting mode: `NONE`, `GAUSSIAN`, `FERMI` |
| `generatedName` | String | `GeneratedName_RBV` | Auto-generated file name |
| `locDet` | Boolean | `LocDet_RBV` | Local detector flag |
| `numSteps` | Unsigned Int | `NumSteps_RBV` | Actual number of steps (set indirectly via EndKE) |
| `totSteps` | Unsigned Int | `TotSteps_RBV` | Total steps across all scans |
| `regNum` | Unsigned Int | `RegNum_RBV` | Region number |
| `spin` | Boolean | `Spin_RBV` | Spin channel flag |
| `width` | Float | `Width_RBV` | Energy window width |
| `Discr` | Integer | `Discr_RBV` | Discriminator threshold |
| `adcMask` | Integer | `AdcMask_RBV` | ADC channel mask |
| `adcOffset` | Integer | `AdcOffset_RBV` | ADC offset |
| `pCntType` | Integer | `PCntType_RBV` | Pulse count type |
| `pcMask` | Integer | `PcMask_RBV` | Pulse count mask |
| `EScaleMult` | Float | `EScaleMult_RBV` | Energy scale: step multiplier |
| `EScaleMax` | Float | `EScaleMax_RBV` | Energy scale: maximum value |
| `EScaleMin` | Float | `EScaleMin_RBV` | Energy scale: minimum value (used to build the energy axis waveform) |
| `YScaleMult` | Float | `YScaleMult_RBV` | Y scale multiplier |
| `YScaleMax` | Float | `YScaleMax_RBV` | Y scale maximum |
| `YScaleMin` | Float | `YScaleMin_RBV` | Y scale minimum |
| `YScaleName` | String | `YScaleName_RBV` | Y axis label |
| `XScaleMult` | Float | `XScaleMult_RBV` | Lens/X scale multiplier (used to build the lens axis waveform) |
| `XScaleMax` | Float | `XScaleMax_RBV` | Lens/X scale maximum |
| `XScaleMin` | Float | `XScaleMin_RBV` | Lens/X scale minimum |
| `XScaleName` | String | `XScaleName_RBV` | X axis label |
| `PsuMode` | String | `PsuMode_RBV` | PSU operating mode |
| `OverRange` | Boolean | `OverRange_RBV` | Over-range flag |
| `OverRArr` | String (serialised bool array) | `OverRArr_RBV` | Per-channel over-range array |
| `Progress` | Integer | `Progress_RBV` | Acquisition progress (0–100) reported by LabVIEW |
| `xtab` | Integer | *(internal)* | Look-up table index |

> **Image size parameters:** `startX`, `startY`, `endX`, `endY`, `softBinX`, `softBinY` are sent by the C++ driver but are also read back from LabVIEW. Changes to any of them trigger an image dimension recalculation in the driver. The resulting `NDArraySizeX` / `NDArraySizeY` EPICS parameters are derived from these values.

---

## 6. Derived / Computed EPICS PVs

The following EPICS PVs are computed by the C++ driver from the data received from LabVIEW. They are not direct mappings to LabVIEW parameters and do not require any additional output from LabVIEW.

| EPICS PV suffix | Source |
|-----------------|--------|
| `EScale_RBV` | Waveform computed as `EScaleMin + index × EScaleMult` for `numSteps` points |
| `LensScale_RBV` | Waveform computed as `XScaleMin + index × XScaleMult` for `numSlice` points |
| `CurrentStepNumber_RBV` | Step counter maintained by the C++ acquisition state machine |
| `CurrentScanNumber_RBV` | Scan counter maintained by the C++ acquisition state machine |
| `CompletedScans_RBV` | Taken from the `Completed scans` field of the data channel image header |
| `ProgressCounter_RBV` | Absolute frame counter maintained by the C++ state machine |
| `ProgressPct_RBV` | Percentage progress: `ProgressCounter / TotSteps × 100` |
| `ScanTime_RBV` | Wall-clock duration of the current scan, timed by the C++ driver |
| `LastScanTime_RBV` | Wall-clock duration of the most recently completed scan |
| `TotalTime_RBV` | Elapsed time since acquisition start |

---

## 7. Acquisition Workflow and Required LabVIEW Responses

The following describes the sequence of messages the C++ driver exchanges with LabVIEW during a typical acquisition. LabVIEW must respond correctly to each step.

### 7.1 Startup / first connection

1. Driver connects all three sockets.
2. Driver sends `ACTION STOP` → LabVIEW must acknowledge with `OK`.
3. Driver sends `ACTION DET_OFF` → LabVIEW must acknowledge with `OK`.
4. Driver sends `SET acqMode = "Dither"` → `OK`.
5. Driver sends `SET dithSteps = 18` → `OK`.
6. Driver sends `SET acqMode = "Fixed"` → `OK`.
7. Driver sends `SET centreKe = 200.0` → `OK`.
8. Driver sends `GET *` → LabVIEW must return the full parameter set.
9. Driver reads image dimensions from the returned parameters and validates them.

### 7.2 Idle / heartbeat

While not acquiring, the driver sends `GET *` approximately once per second. LabVIEW must return the full parameter set within the 1.5 s timeout. Failure causes the driver to close all connections.

### 7.3 Pre-acquisition parameter push

Before starting an acquisition, the EPICS operator sets parameters via EPICS PVs. Each write triggers a `SET <parameter> = <value>` command. LabVIEW must accept and confirm each SET.

### 7.4 Acquisition loop

1. Driver sends `ACTION START` → LabVIEW starts acquisition and responds with `OK`.
2. Driver polls repeatedly:
   a. Sends `ACTION GET_ACQ_STATS` → LabVIEW writes the 40-byte status header to the data socket.
   b. Driver reads 40 bytes from the data socket.
   c. When the frame index in the header advances (new frame available), the driver sends `ACTION GET_IMAGE` → LabVIEW writes the 40-byte image header followed by Image1 and Image2 to the data socket.
   d. Driver reads header + images from the data socket and publishes them as EPICS array data.
3. The loop repeats until the required number of scans/steps is complete (tracked by the driver using the `completed scans` and `frame index` fields).
4. Driver sends `ACTION STOP` → LabVIEW stops acquisition and responds with `OK`.
5. Optionally, driver sends `ACTION DET_OFF`.

### 7.5 Pause / Resume

When the EPICS `PAUSE` PV is set, the driver stops issuing `GET_IMAGE` requests but continues polling with `GET_ACQ_STATS`. LabVIEW must continue to respond to `GET_ACQ_STATS` during a pause and must hold the current frame available until the driver resumes requesting images.

### 7.6 Abort-after-scan

The driver supports an "abort after the current scan" feature. This is managed entirely by the C++ state machine; no special LabVIEW action is required beyond normal `STOP` handling.

---

## 8. Voltage Reapplication (Workaround)

To force LabVIEW to reapply detector voltages after certain mode changes, the C++ driver sends a two-step SET sequence:

1. `SET centreKe = <current_value> × 1.0001` (a small perturbation)
2. `SET centreKe = <current_value>` (restore the original value)

In Swept mode, `startKe` is used instead of `centreKe`. LabVIEW must apply both SET commands in sequence as normal parameter writes; no special handling is required.

---

## 9. Summary of All Required LabVIEW Outputs

The table below summarises everything LabVIEW must provide for the C++ driver to function correctly.

| Category | What LabVIEW must provide |
|----------|--------------------------|
| **Sockets** | Three independently connectable TCP sockets (`json`, `data`, `live_data`) available simultaneously |
| **JSON responses** | `OK` or `ERROR` reply (with matching `id`) to every `GET`, `SET`, and `ACTION` command, within 1.5 s |
| **GET response payload** | Full list of parameters with name, value, and type for every parameter name in Table 5.2, or all parameters when `values = "*"` |
| **SET confirmation** | After each `SET`, return the parameter's new value (confirming the change was applied) |
| **Data socket – status header** | 40 bytes, big-endian, marker `0xF0F0`, with the fields defined in Section 3.1, written after every `GET_ACQ_STATS` action |
| **Data socket – image data** | 40-byte header (Section 3.2) + Image1 + Image2 arrays (Int32, big-endian) written after every `GET_IMAGE` action |
| **Live-data socket** | Continuous stream of 20-byte headers (Section 4.1) + Int32 image data at ≥1 Hz |
| **Acquisition state** | Correct `acquisition state` codes (0/1/2) in data headers and `acqState` boolean in ACTION responses |
| **Frame indexing** | Monotonically-increasing `frame index` in data headers. Valid frames: starts at **1** in Fixed/Dither mode, **0** in Swept mode. Negative values indicate pre-scan / invalid frames (Swept mode only). |
| **Parameter completeness** | The `GET *` response must include at minimum all parameters listed in Sections 5.1 and 5.2, including all scale parameters (`EScaleMin`, `EScaleMult`, `XScaleMin`, `XScaleMult`, `numSteps`, `numSlice`) required for derived waveform generation |
