# RBV Import Classification (getAll / updateParameters)

This table summarises selected readbacks and their sources. The database and
implementation are authoritative. Import updates are conditional on a
detected value change, so an unchanged value does not necessarily trigger
the alias side effects listed below.

Source records: `ADMBSAnalyserApp/Db/ADMBSAnalyser_detail.template` and
`ADMBSAnalyserApp/Db/detApp.template`.
Update logic: `ADMBSAnalyserApp/src/ADMBParameterManager.cpp` (`updateParameters()`),
`ADMBSAnalyserApp/src/ADMBAcquisitionController.cpp`,
`ADMBSAnalyserApp/src/ADMBConnectionManager.cpp`,
`ADMBSAnalyserApp/src/ADMBDataProcessor.cpp`,
`ADMBSAnalyserApp/src/ADMBProtocolHandler.cpp`.

## Classification key

- **Direct EA-backed** — the RBV's driver parameter is set straight from the
  matching LabVIEW EA variable in `updateParameters()` when a change is detected.
- **Aliased** — the RBV's driver parameter is not the EA-backed parameter
  itself but is mirrored from one, either inside `updateParameters()` or by
  `getImageSize()`.
- **Acquisition/status-derived** — sourced from the acquisition state machine,
  data processing or connection manager; dual-source cases are noted.

## Summary table

| RBV record | Driver parameter | Classification | Updated by |
|---|---|---|---|
| StartKE_RBV | StartKE | Direct EA-backed | `updateParameters()` |
| EndKE_RBV | EndKE | Direct EA-backed | `updateParameters()` |
| CentreKE_RBV | CentreKE | Direct EA-backed | `updateParameters()` |
| Width_RBV | Width | Direct EA-backed | `updateParameters()` |
| LensMode_RBV | LensMode | Direct EA-backed | `updateParameters()` (enum index synced) |
| AcqMode_RBV | AcqMode | Direct EA-backed | `updateParameters()` (enum index synced) |
| PassEnergy_RBV | PassEnergy | Direct EA-backed | `updateParameters()` (enum index synced) |
| SlitNo_RBV | SlitNo | Direct EA-backed | `updateParameters()` (enum index synced) |
| DeflX_RBV | DeflX | Direct EA-backed | `updateParameters()` |
| DeflY_RBV | DeflY | Direct EA-backed | `updateParameters()` |
| NumScans_RBV | NumScans | Direct EA-backed | `updateParameters()` |
| NumSlice_RBV | NumSlice | Direct EA-backed | `updateParameters()` |
| NumSteps_RBV | NumSteps | Direct EA-backed | `updateParameters()` |
| StepSize_RBV | StepSize | Direct EA-backed | `updateParameters()` |
| DithSteps_RBV | DithSteps | Direct EA-backed | `updateParameters()` |
| Connection_RBV | Connection | Direct EA-backed | `updateParameters()` |
| OverRange_RBV | OverRange | Direct EA-backed | `updateParameters()` |
| State_RBV | State | Direct EA-backed | `updateParameters()` on a response containing state |
| EScaleMult/Min/Max_RBV | EScaleMult/Min/Max | Direct EA-backed | `updateParameters()` |
| XScaleMult/Min/Max/Name_RBV | XScaleMult/Min/Max/Name | Direct EA-backed | `updateParameters()` |
| YScaleMult/Min/Max/Name_RBV | YScaleMult/Min/Max/Name | Direct EA-backed | `updateParameters()` |
| AcquireTime_RBV | ADAcquireTime | Aliased | `updateParameters()`, from EA `frames` |
| NumExposures_RBV | ADNumExposures | Aliased | `updateParameters()`, from EA `numScans` (fixed) |
| BinX_RBV | ADBinX | Aliased | `updateParameters()`, from EA `softBinX` |
| BinY_RBV | ADBinY | Aliased | `updateParameters()`, from EA `softBinY` |
| MinX_RBV / MinY_RBV | ADMinX / ADMinY | Aliased | `getImageSize()`, from EA `startX`/`startY` |
| SizeX_RBV / SizeY_RBV | ADSizeX / ADSizeY | Aliased | `getImageSize()`, from EA `startX`/`endX`/`startY`/`endY` |
| MaxSizeX_RBV / MaxSizeY_RBV | ADMaxSizeX / ADMaxSizeY | Aliased | `getImageSize()` |
| ArraySizeX_RBV / ArraySizeY_RBV / ArraySize_RBV | NDArraySizeX/Y, NDArraySize | Aliased | `getImageSize()` |
| TotSteps_RBV | ADMBAnalyser_TOT_PROG | Aliased (see note) | `updateParameters()`, from EA `totSteps` (fixed); overwritten by acquisition |
| CONNECTED_RBV | ADMBAnalyser_CONNECTED | Acquisition/status-derived | `ADMBConnectionManager.cpp` |
| AnalyserState_RBV | ADMBAnalyser_ANALYSER_STATE | Acquisition/status-derived (dual-source) | `updateParameters()` (idle JSON state) and `ADMBProtocolHandler.cpp` (data-port header) |
| CompletedScans_RBV | ADMBAnalyser_CompletedScans | Acquisition/status-derived | `ADMBProtocolHandler.cpp` |
| ScanTime_RBV | ADMBAnalyser_ScanTime | Acquisition/status-derived | `ADMBAcquisitionController.cpp` |
| LastScanTime_RBV | ADMBAnalyser_LastScanTime | Acquisition/status-derived | `ADMBAcquisitionController.cpp` |
| TotalTime_RBV | ADMBAnalyser_TotalTime | Acquisition/status-derived | `ADMBAcquisitionController.cpp` |
| ImageIndex_RBV | ADMBAnalyser_IMG_IDX | Acquisition/status-derived | `ADMBAcquisitionController.cpp` |
| ProgressCounter_RBV | ADMBAnalyser_PROG_CNTR | Acquisition/status-derived | `ADMBAcquisitionController.cpp` |
| ProgressPct_RBV | ADMBAnalyser_PROG_PCT | Acquisition/status-derived | `ADMBAcquisitionController.cpp` |
| PreProgress_RBV | ADMBAnalyser_PRE_PROG | Acquisition/status-derived | `ADMBAcquisitionController.cpp` |
| NumExposuresCounter_RBV | ADNumExposuresCounter | Acquisition/status-derived | `ADMBAcquisitionController.cpp` |
| NumImagesCounter_RBV | ADNumImagesCounter | Acquisition/status-derived | `ADMBAcquisitionController.cpp` |
| LiveDataEnable_RBV | ADMBAnalyser_LIVEDATA_ENABLE | Acquisition/status-derived | `ADMBAcquisitionController.cpp` |
| EScale_RBV / LensScale_RBV | ADMBAnalyser_EScale / ADMBAnalyser_LScale | Acquisition/status-derived | `setEnergyScales()` (`ADMBDataProcessor.cpp`), called at acquisition setup and on some energy writes |
| LastFrameLatency_RBV | ADMBAnalyser_LAST_FRAME_LATENCY_MS | Acquisition/status-derived | `dataCallback()` |
| ReconnectCount_RBV | ADMBAnalyser_RECONNECT_COUNT | Acquisition/status-derived | `makeConnection()` after parameter initialisation |
| StuckCount_RBV | ADMBAnalyser_STUCK_COUNT | Acquisition/status-derived | Swept sentinel watchdog |

## Special cases

- **NumExposures_RBV** — `NumExposures` has `PINI=NO` in `detApp.template` so
  the IOC does not overwrite the LabVIEW value at boot. Import mirrors
  `numScans` when a change is detected.
- **TotSteps_RBV** — bound to `ADMBAnalyser_TOT_PROG`, not the EA `totSteps`
  parameter directly. A changed imported `totSteps` seeds it before the first
  acquisition, but
  `initAcquisitionParameters()` recomputes and overwrites it
  (`numSteps * numScans` for Swept mode) once an acquisition starts, which is
  expected: the live progress total takes over from the imported value.
- **AnalyserState_RBV** — updated from a changed JSON `state` string when
  imported, and from binary data-port stats headers during acquisition.
