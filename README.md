# ADMBSAnalyser

EPICS areaDetector driver for an MB Scientific hemispherical electron analyser
controlled by the A1Soft LabVIEW server (GenAcqTE). The IOC is a TCP client:
it sends JSON commands and publishes acquired and live images as NDArrays.

The existing deployment targets EPICS Base R3.14.12.7 and A1Soft v20260924
(32-bit LabVIEW 2016). Other versions and instruments require commissioning;
the simulator is not a substitute for testing on hardware.

## Documentation

| Guide | Contents |
|---|---|
| [Architecture and operations](documentation/Architecture_And_Operations.md) | Components, threads, acquisition sequences, image flow and debugging |
| [LabVIEW interface](documentation/LabVIEW_Interface_Requirements.md) | Driver's JSON and binary protocol expectations |
| [Simulator](documentation/simulator.md) | Setup, tests and limitations |
| [Hardware validation](documentation/Hardware_Validation.md) | Known-pattern byte-order and final-scan checks |
| [Readback classification](documentation/RBV_Import_Classification.md) | Sources of parameter readbacks |
| [Development status](documentation/Development_Status.md) | Achievements, known limitations and suggested future work |
| [Interface improvement suggestions](documentation/Interface_Improvement_Suggestions.md) | Proposed changes to the server and driver |

[Server interface control](documentation/Server_Interface_Control.md) and
[server user manual](documentation/Server_User_Manual) are supplied reference
material. They may describe a different server revision: where they disagree
with the current driver, do not assume compatibility; capture and validate
the actual traffic. Generated Doxygen, when built locally, is available through
[documentation/index.html](documentation/index.html).

## Build and test

The IOC build needs EPICS Base, asyn and areaDetector/ADCore, plus the modules
used by the selected IOC configuration. Set the paths for your installation in
`configure/RELEASE` and/or its local overrides before building. The checked-in
paths are Diamond-specific, not portable defaults. The default top-level build
also generates example IOCs and Doxygen using Diamond's IOC builder and
documentation tools; see the top-level Makefile to disable those parts if
they are unavailable.

```sh
make
make -C etc/tests run
python3 -m pytest etc/simulator/test_labview_simulator.py -v
```

The standalone C++ tests require a C++11 compiler but not EPICS. The simulator
tests require Python 3.10+ and pytest; see [simulator setup](documentation/simulator.md)
for dependencies. GitHub Actions runs these two test groups; it does not build
the full EPICS IOC. For IOC integration, build the example IOC and run
`etc/simulator/run_ioc_simulator_smoketest.sh` on a machine with Channel Access
tools and free simulator ports. The generated example IOC is not tracked, and
the current `iocs/Makefile` does not build it on linux-x86_64: generate it
using the IOC builder and build it separately for that architecture. The
smoke test does not validate image pixels or all acquisition modes.

## Configure an IOC

Configure three asyn IP ports before calling `ADMBSAnalyserConfig`. These are
**asyn port names**, not host names or TCP port numbers passed directly to the
driver. For example, adapt the host and use a real database/plugin configuration:

```text
drvAsynIPPortConfigure("MB.IP", "localhost:1234", 100, 0, 0)
drvAsynIPPortConfigure("MB.IPDATA", "localhost:1235", 100, 0, 0)
drvAsynIPPortConfigure("MB.IPLIVEDATA", "localhost:1236", 100, 0, 0)
ADMBSAnalyserConfig("MB.CAM", "MB.IP", "MB.IPDATA", "MB.IPLIVEDATA", 50, 0, 0, 100000, 2)
```

Arguments are driver port, control/data/live asyn ports, maximum NDArray
buffers and memory, priority, stack size and debug level. See the complete
[example IOC definition](etc/makeIocs/example.xml) and
[database template](ADMBSAnalyserApp/Db/detApp.template). Configure plugins
with address 0 for accumulated images, 2 for per-scan images, and 1 for live
images. Set `EPICS_CA_MAX_ARRAY_BYTES` on both IOC and clients as needed for
the selected image size. Debug level 2 reports lifecycle events; 0 limits
output to errors and 5 enables trace output. Optional connection log fields
can be enabled with `ADMBSAnalyserSetStructuredLogging(1)` in the IOC shell.

## Operating essentials

Record suffixes below use the IOC's `$(P)$(R)` prefix. Consult the template
for the complete list and the architecture guide for mode-specific behaviour.

| PV | Purpose |
|---|---|
| `CONNECTED_RBV`, `CONNECT` | Control connection status; write `CONNECT` to attempt reconnection |
| `AcqMode`, `NumScans`, `NumSteps`, `DithSteps` | Mode and scan configuration |
| `AcquireTime`, `Frames` | Exposure in seconds and LabVIEW `frames` in milliseconds |
| `Acquire`, `PAUSE`, `AbortAfterScan` | Start/abort, suspend driver polling, or request stop after a scan |
| `LiveDataEnable`, `LastBuffer`, `DetectorOff` | Request live streaming, fetch retained image, or turn detector off |
| `ImageIndex_RBV`, `CompletedScans_RBV`, `ProgressCounter_RBV`, `ProgressPct_RBV` | Frame, scan and progress diagnostics |
| `ControlTimeout`, `StandbyTimeout`, `AcqStartDelay` | Control I/O timeout (s), standby wait (ms), post-START delay (s) |
| `LastFrameLatency_RBV`, `ReconnectCount_RBV`, `StuckCount_RBV` | Diagnostic counters/latency; see architecture guide for interpretation |
| `EScale_RBV`, `LensScale_RBV` | Derived energy and lens-axis waveforms |

`AbortAfterScan` is a nonzero request to stop after the current scan, not a
target scan number; it is reset at acquisition start. `PAUSE` pauses the
driver's polling, not the LabVIEW measurement itself. Verify the instrument's
state and the resulting images after an abort, reconnect or IOC restart.

## Licensing and publication

See [NOTICE](NOTICE) for copyright and third-party notices. This checkout
does not contain the `LICENSE` file referenced by that notice; the copyright
holder must establish and add the driver licence before publication. Confirm
permission to redistribute the included vendor documents separately: a driver
licence or a notice cannot grant rights to third-party material. Keep the
existing third-party notices when licensing the driver.
