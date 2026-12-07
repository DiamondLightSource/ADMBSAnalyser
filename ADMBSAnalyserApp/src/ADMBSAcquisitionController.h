// ADMBSAcquisitionController.h
//
// Sentinel header for ADMBSAcquisitionController.cpp.
// No new class is declared here; all methods below are members of ADMBSAnalyser
// (declared in ADMBSAnalyser.h) and are defined in ADMBSAcquisitionController.cpp.
//
// Task entry points:
//   ADMBSAnalyserTask()          - main acquisition state-machine loop
//   ADMBSAnalyserLiveDataTask()  - live-preview data streaming loop
//
// Acquisition command methods:
//   startAcquisition()          - send start command to LabVIEW
//   stopAcquisition()           - send stop command and reset status
//   getAcquisitionStats()       - request acquisition status via JSON
//   getAcquisitionImage()       - request current image frame via JSON
//   detectorOff()               - send detector-off command to LabVIEW
//
// State-machine helper methods:
//   handleAcquisitionWaitingState()     - reset counters and wait for start event
//   processReceivedImageIndex()         - validate index, handle pre-images and frame skips
//   readAndProcessImage()               - request + read a full image frame
//   updateAcquisitionProgressCounters() - update scan/exposure counters and progress bars
//   handleMultiImageSequence()          - decide continue/stop for multi-image mode
//   handleAcquisitionStatsError()       - handle errors from stats query
//   readAcquisitionStats()              - thin wrapper around asynDataStatsWriteRead
//   handleAbortAfterScan()              - check and action abort-after-scan condition
//   handleImageDataReading()            - read frame, update timing and progress
//   handleAcquisitionEndSequence()      - stop acquisition and signal stop event
//   waitForLabViewActScansReset()       - pre-poll: wait for actScans==0 before entering data loop (all modes)
