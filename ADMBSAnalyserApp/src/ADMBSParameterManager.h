// ADMBSParameterManager.h
//
// Sentinel header for ADMBSParameterManager.cpp.
// No new class is declared here; all methods below are members of ADMBSAnalyser
// (declared in ADMBSAnalyser.h) and are defined in ADMBSParameterManager.cpp.
//
// Methods contained:
//   updateParameters()  - sync JSON response values back to EPICS parameters
//   getParamIndex()     - look up a parameter index by name
//   createEAParams()    - initialise all EA parameters (called from constructor)
//   createEAParam()     - create a single EA parameter and register it
//   getEAParam()        - retrieve a parameter by name or index (two overloads)
//   pushParams()        - push the full parameter list to the JSON generator
//   printParams()       - debug: print all parameter names and values
//   pushParam()         - push a single parameter to the device via JSON
//
// Note: setEAParam() template implementations remain in ADMBSAnalyser.cpp
//       because template definitions must be visible wherever they are
//       instantiated (ADMBSAnalyser.cpp, ADMBSDataProcessor.cpp).
