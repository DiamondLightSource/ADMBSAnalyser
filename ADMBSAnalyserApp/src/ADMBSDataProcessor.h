#ifndef ADMBS_DATA_PROCESSOR_H
#define ADMBS_DATA_PROCESSOR_H

// This file (together with ADMBSDataProcessor.cpp) groups the data-processing
// member functions of ADMBSAnalyser into a dedicated translation unit:
//
//   setEnergyScales()     - energy and lens scale setup
//   getSpectra()          - spectral data request
//   substract_images()    - image arithmetic helper
//   dataCallback()        - acquired image data callback
//   liveDataCallback()    - live preview data callback
//   specCallback()        - spectrum data callback
//   getImageSize()        - image dimension update
//   validateImageSize()   - image dimension validation
//
// ADMBSAnalyser.h is included in the .cpp; no additional header is needed.

#endif // ADMBS_DATA_PROCESSOR_H
