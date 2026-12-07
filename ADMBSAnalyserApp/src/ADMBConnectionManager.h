// ADMBConnectionManager.h
//
// Sentinel header for ADMBConnectionManager.cpp.
// No new class is declared here; all methods below are members of ADMBAnalyser
// (declared in ADMBAnalyser.h) and are defined in ADMBConnectionManager.cpp.
//
// Methods contained:
//   makeConnection()    - establish control, data and live-data channel connections
//   connect()           - connect the control (JSON command) asyn port
//   connectData()       - connect the image data asyn port
//   connectLiveData()   - connect the live-preview data asyn port
//   disconnect()        - close all three asyn port connections
//   getAll()            - request all EA parameters via JSON ("*" GET)
//   readStatus()        - heartbeat: poll parameters and disconnect on failure
//   waitForLabViewStandby() - poll GET state until LabVIEW reports STANDBY or timeout
