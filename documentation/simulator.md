# LabVIEW Analyser Simulator

! PLEASE NOTE THAT THE SIMULATOR IS NOT FULLY FUNCTIONAL YET.
! SOME FEATURES ARE NOT MIRRORING THE LABVIEW INTERFACE (E.G. SWEPT MODE)

## Overview

`etc/simulator/labview_simulator.py` is a Python script that replaces the A1Soft/GenAcqTE
LabVIEW application for the purpose of developing and testing the ADMBSAnalyser
EPICS driver without the real analyser hardware.

It presents exactly the same three-socket TCP interface that the real LabVIEW
server exposes, responds to all JSON commands in the correct format, and streams
synthetic image data over the binary channels.  The EPICS driver cannot
distinguish it from the real instrument at the protocol level.

---

## What the simulator implements

### Transport layer

Three independent TCP server sockets, matching the default port assignments in
`parameters.ini`:

| Socket | Default port | Direction | Purpose |
|--------|-------------|-----------|---------|
| JSON/control | 1234 | bidirectional | Synchronous command/response |
| Data | 1235 | simulator → driver | Acquired image frames on demand |
| Live-data | 1236 | simulator → driver | Continuous live preview stream |

All three sockets accept reconnections at any time.  The driver performs a
forced disconnect/reconnect cycle on startup; the simulator handles this
correctly.

### JSON control channel

Messages are line-delimited JSON terminated with `\r\n`, processed one at a
time (synchronous request/response).  Every response echoes back the `id` field
from the command.

**Supported commands:**

| Command | `values` field | Behaviour |
|---------|---------------|-----------|
| `GET` | `"*"` or `"param1,param2"` | Returns current values for all or named parameters |
| `SET` | `{"param": "value", ...}` | Applies updates; returns the full parameter list |
| `ACTION` | action name string | Triggers a state change (see below) |

**Supported ACTION values:**

| Action | Behaviour |
|--------|-----------|
| `START` | Starts the acquisition loop; sets `acqState=true` |
| `STOP` | Stops acquisition; sets `acqState=false` |
| `GET_IMAGE` | Sends a 40-byte header + two Int32 image arrays to the data socket |
| `GET_ACQ_STATS` | Sends the 40-byte status header (no image) to the data socket |
| `DET_OFF` | No-op; returns `OK` |
| `STARTLD` | Enables live-data streaming |

### Data socket binary protocol

Responses to `GET_ACQ_STATS` and `GET_IMAGE` are written to the data socket
immediately after the JSON acknowledgement is sent, following the protocol
described in `documentation/LabVIEW_Interface_Requirements.md`.

**Acquisition status header (40 bytes):**

| Bytes | Field | Value |
|-------|-------|-------|
| 0–3 | Marker | `0xF0F0` |
| 4–7 | Frame index | Increments on every acquisition tick |
| 8–11 | Acquisition state | 0=standby, 1=running, 2=moving |
| 12–15 | Active scan | Current scan number |
| 16–39 | Reserved | Zeroes |

**Full image header (40 bytes) + image data:**

The same marker/frame/state/scan fields as above, plus image dimensions and byte
lengths for Image1 and Image2.  Each pixel is a 32-bit signed integer in
big-endian (network) byte order.

Image dimensions are derived from the current ROI parameters
(`startX`, `endX`, `startY`, `endY`, `softBinX`, `softBinY`).  With the default
parameters from the real instrument the images are **992 × 750 pixels** (5.95 MB
per image pair).

Synthetic image content is a Gaussian intensity band centred in the energy axis,
simulating a photo-emission peak.  When `numpy` is installed the images are
generated quickly using vectorised operations; without it a pure-Python fallback
is used.

### Live-data socket binary protocol

When `STARTLD` has been issued, the simulator streams frames continuously at
`--live-rate` Hz (default 3 Hz).  Each frame consists of:

| Bytes | Field | Value |
|-------|-------|-------|
| 0–3 | Marker | `0xF0F0` |
| 4–7 | Frame index | Always `-1` for live frames |
| 8–11 | Image width | Derived from current ROI |
| 12–15 | Image height | Derived from current ROI |
| 16–19 | Byte length | `width × height × 4` |
| 20 onwards | Image data | Int32 big-endian pixels |

Streaming stops when `START` is issued (matching the real LabVIEW behaviour).

### Parameter store

All ~60 parameters from the real instrument are present with their correct
default values (taken from a real `GET "*"` response captured 2026-07-10).
Notable defaults:

| Parameter | Default |
|-----------|---------|
| `acqMode` | `Fixed` |
| `centreKe` | 59.697989 eV |
| `frames` | 1000 |
| `numSteps` | 992 |
| `startX` / `endX` | 218 / 1209 |
| `startY` / `endY` | 178 / 927 |
| `EScaleMin` | 57.686832 eV |
| `EScaleMult` | 0.004056 eV/step |
| `XScaleMult` | 0.052027 deg/slice |
| `passEnergy` | `PE050` |
| `lensMode` | `L4Ang0d8` |

**Derived parameters** are automatically recomputed on `SET`:
- `EScaleMin`, `EScaleMult`, `EScaleMax`, and `numSteps` are updated whenever
  any energy-range parameter (`startKe`, `endKe`, `stepSize`, `centreKe`) is
  changed.
- `totSteps` is updated when `numScans` or `numSteps` changes.

The enum option lists (`PEList`, `LMList`, `AcqModeList`, `SlitNoList`) are
returned verbatim and match the real instrument.

### Acquisition state machine

```
            START
  STANDBY ──────────> RUNNING ──────────> STANDBY
     ^                  |   (numScans         |
     |                  |    reached)         |
     └──────────────────┘                     │
              STOP                            │
     <────────────────────────────────────────┘
```

The acquisition loop runs in a background thread.  In Fixed/Dither mode the
frame index is 1-based and increments once per period.  In Swept mode the frame
index is 0-based and increments one step at a time through all energy steps
before advancing the scan counter.

When `numScans` is 0 the acquisition runs indefinitely until `STOP` is received.

---

## How to use it

### Prerequisites

Python **3.10 or later** is required (the simulator uses structural pattern
matching — PEP 634).  Python 3.11 and 3.12 are both available on DLS Linux
as `/usr/bin/python3.11` and `/usr/bin/python3.12`.

A dedicated virtual environment is strongly recommended to isolate the
requirements from the system Python.

> **`uv` required** — the virtual environment is created and managed with
> [`uv`](https://docs.astral.sh/uv/).  On DLS Linux it is available at
> `/dls_sw/apps/uv/0.10.12/bin/uv`; ensure that directory is on your `PATH`
> before running the commands below (e.g. add it to your shell profile or 'module load uv').

```bash
# Create the environment and install dependencies once (from the repository root):
uv venv --python 3.11 etc/simulator/.venv
uv pip install --python etc/simulator/.venv/bin/python -r etc/simulator/requirements-simulator.txt

# Activate it (needed in every new shell before using the simulator or tests):
source etc/simulator/.venv/bin/activate
```

`etc/simulator/requirements-simulator.txt` pins:

| Package | Purpose |
|---------|---------|
| `numpy >= 1.20` | Fast vectorised image generation (pure-Python fallback exists) |
| `pytest >= 7.4` | Protocol regression test runner |
| `pytest-cov >= 4.1` | Optional coverage reporting |

The virtual environment directory (`etc/simulator/.venv/`) is listed in `.gitignore` and
should never be committed.

### Starting the simulator

```bash
# Activate the venv first:
source etc/simulator/.venv/bin/activate

# From the repository root, using default ports:
python3 etc/simulator/labview_simulator.py

# With verbose logging to watch the protocol exchange:
python3 etc/simulator/labview_simulator.py --log-level DEBUG

# Faster acquisition ticks (useful for tests):
python3 etc/simulator/labview_simulator.py --frame-rate 5.0

# Non-default ports (if 1234-1236 are in use):
python3 etc/simulator/labview_simulator.py --json-port 2234 --data-port 2235 --live-port 2236
```

All options:

| Option | Default | Description |
|--------|---------|-------------|
| `--json-port` | 1234 | JSON control channel TCP port |
| `--data-port` | 1235 | Binary data channel TCP port |
| `--live-port` | 1236 | Live-data channel TCP port |
| `--frame-rate` | 1.0 | Acquisition tick rate in Hz |
| `--live-rate` | 3.0 | Live-data streaming rate in Hz |
| `--log-level` | INFO | Logging verbosity (DEBUG/INFO/WARNING/ERROR) |

Stop with `Ctrl-C`.

### Configuring the EPICS driver

The simulator uses the same port numbers that the driver's startup script
normally points at the real LabVIEW host.  Start the IOC pointing at `localhost`
(or the machine running the simulator):

```
ADMBSAnalyserConfig("ADMBSA1", "localhost", 1234, 1235, 1236, ...)
```

No other IOC changes are required.

---

## Regression tests

`etc/simulator/test_labview_simulator.py` contains a pytest suite of 64 protocol
tests that verify the simulator's behaviour.  They start the simulator as a
subprocess on ports 15234–15236 (to avoid clashing with a running development
instance) and exercise every protocol path.

### Running the tests

```bash
# Activate the venv, then from the repository root:
source etc/simulator/.venv/bin/activate
pytest etc/simulator/test_labview_simulator.py -v

# Run a specific group:
pytest etc/simulator/test_labview_simulator.py -v -k "acquisition"

# With coverage:
pytest etc/simulator/test_labview_simulator.py --cov=etc/simulator/labview_simulator -v
```

### Test coverage

| Group | Tests |
|-------|-------|
| `TestConnection` | Ports open, reconnect, simultaneous connections |
| `TestGetCommand` | GET `"*"`, named GET, default values, types, id echo |
| `TestSetCommand` | Integer/double/string SET, multi-param SET, derived recomputation (Swept mode) |
| `TestActionBasic` | STOP/DET_OFF/STARTLD, unknown action, id echo |
| `TestGetAcqStats` | 40-byte header, `0xF0F0` marker, standby state, field layout |
| `TestAcquisitionFlow` | START/STOP cycle, frame index advancing, image dimensions, byte counts, completion |
| `TestLiveData` | STARTLD streaming, header fields, data completeness, stopped by START |
| `TestUnknownCommand` | ERROR response for unknown and removed (DATA) commands, connection not dropped |
| `TestRobustness` | Sequential commands, id echo for edge-case ids, valid JSON always returned |

### When to run the tests

Run the test suite whenever you modify either the simulator or any part of the
driver that touches the protocol (JSON command building, binary frame parsing,
connection management).  A full run takes under 15 seconds.

---

## Limitations

The following aspects of the real LabVIEW behaviour are **not** simulated:

- **Detector physics**: Image pixel values are a synthetic Gaussian band, not
  real photoelectron counts.  Energy calibration offsets and non-linearity
  corrections are not applied.
- **Hardware interlocks**: The real instrument enforces limits on parameters such
  as `centreKe`, `passEnergy`, and detector ROI.  The simulator accepts any
  value and echoes it back without range checking.
- **Moving state**: `acqState=2` (moving) is never emitted by the simulator;
  the motor-positioning phase of Swept mode is not modelled.
- **`FixedTrigd` mode**: Present in `AcqModeList` but treated identically to
  Fixed mode.
[can51182@pc0053 : ADMBSAnalyser2]  (refactoring) $ which uv && uv --version
/dls_sw/apps/uv/0.10.12/bin/uv
uv 0.10.12 (x86_64-unknown-linux-gnu)