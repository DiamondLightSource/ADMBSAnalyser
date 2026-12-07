#ifndef ADMB_DATA_PROCESSOR_H
#define ADMB_DATA_PROCESSOR_H

// This file (together with ADMBDataProcessor.cpp) groups the data-processing
// member functions of ADMBAnalyser into a dedicated translation unit:
//
//   setEnergyScales()     - energy and lens scale setup
//   getSpectra()          - spectral data request
//   substract_images()    - image arithmetic helper
//   reapplyVoltages()     - voltage reapplication helper
//   dataCallback()        - acquired image data callback
//   liveDataCallback()    - live preview data callback
//   specCallback()        - spectrum data callback
//   getImageSize()        - image dimension update
//   validateImageSize()   - image dimension validation
//
// ADMBAnalyser.h is included in the .cpp; no additional header is needed.

#endif // ADMB_DATA_PROCESSOR_H
