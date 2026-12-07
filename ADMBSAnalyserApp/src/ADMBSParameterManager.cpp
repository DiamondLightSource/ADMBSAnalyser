// ADMBSParameterManager.cpp
//
// Parameter management member functions of ADMBSAnalyser, grouped in a
// separate translation unit for readability. The class declaration remains in
// ADMBSAnalyser.h; no new class is introduced here.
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

#include <iostream>
#include <algorithm>
#include <sstream>
#include <string>
#include <epicsString.h>
#include "ADMBSAnalyser.h"

asynStatus ADMBSAnalyser::updateParameters()
/**
 * Sync the latest parameter values from the JSON response back to the EPICS
 * parameters. Called after every JSON command to ensure EPICS parameters are
 * up to date.
 */
{
    DEBUG(5, "ADMBSAnalyser::updateParameters() has been called.");

    asynStatus status = asynSuccess;
    bool updateImageSize = false;
    DEBUG(3, "Updating " << jg->returnVariables.size() << " parameter map variables with their latest values");

    for (std::vector<EAVariable *>::iterator varIt = jg->returnVariables.begin(); varIt < jg->returnVariables.end(); varIt++)
    {
        EAVariable *newParam = *varIt;
        int varIndex = getParamIndex(newParam->name);

        if (varIndex != -1)
        {
            auto &existing = paramMap.at(varIndex);

            // Compare the incoming LabVIEW value against what EPICS currently holds
            // (not against the EAVariable, which setEAParam() may have pre-updated
            // without calling setDoubleParam/setIntegerParam — comparing EAVariable
            // values would incorrectly suppress the EPICS parameter update).
            bool changed = true;
            switch (newParam->getType())
            {
            case EAVariable::EATypeDouble:
            {
                double currentEpicsVal = 0.0;
                getDoubleParam(varIndex, &currentEpicsVal);
                changed = (currentEpicsVal != newParam->getDoubleValue());
                break;
            }
            case EAVariable::EATypeInteger:
            case EAVariable::EATypeEnum:
            {
                int currentEpicsVal = 0;
                getIntegerParam(varIndex, &currentEpicsVal);
                changed = (currentEpicsVal != newParam->getIntValue());
                break;
            }
            case EAVariable::EATypeString:  changed = (existing->getStringValue() != newParam->getStringValue()); break;
            default: break;
            }

            existing.reset(newParam); // Take ownership (i.e. create unique_ptr from raw pointer) regardless of whether the value changed

            // If LabVIEW reports a value EPICS already holds, this is a silent no-op: no
            // setXxxParam call, no DEBUG line, no record processing. This avoids redundant PV
            // churn on every heartbeat GET, but it also means a LabVIEW-side change that happens
            // to land back on the previous value is indistinguishable from "nothing happened" --
            // unconfirmed whether that is the intended behaviour or an overlooked edge case.
            if (!changed)
                continue;

            switch (newParam->getType())
            {
            case EAVariable::EATypeDouble:
                setDoubleParam(varIndex, newParam->getDoubleValue());
                DEBUG(4, "Double Parameter '" << newParam->name << "' has been updated to value " << newParam->getDoubleValue())
                break;
            case EAVariable::EATypeInteger:
                setIntegerParam(varIndex, newParam->getIntValue());
                DEBUG(4, "Int Parameter '" << newParam->name << "' has been updated to value " << newParam->getIntValue())
                if (newParam->name == "frames")
                {
                    double exp_time = ((double)newParam->getIntValue()) / 1000.0;
                    setDoubleParam(ADAcquireTime, exp_time);
                    callParamCallbacks();
                }
                else if (newParam->name == "numScans")
                {
                    // NumScans is the EA-backed source for ADBase NumExposures.
                    setIntegerParam(ADNumExposures, newParam->getIntValue());
                }
                else if (newParam->name == "softBinX")
                {
                    setIntegerParam(ADBinX, newParam->getIntValue());
                    updateImageSize = true;
                }
                else if (newParam->name == "softBinY")
                {
                    setIntegerParam(ADBinY, newParam->getIntValue());
                    updateImageSize = true;
                }
                else if ((newParam->name == "startX") || (newParam->name == "startY") || (newParam->name == "endX") || (newParam->name == "endY"))
                {
                    updateImageSize = true;
                }
                else if (newParam->name == "totSteps")
                {
                    // TotSteps_RBV is bound to the driver's total-progress parameter, not the EA param.
                    // Only seed it from LabVIEW's raw value before the first acquisition has run;
                    // afterwards the driver's own computed total (initAcquisitionParameters()) is
                    // authoritative and must not be clobbered by a later idle-time getAll().
                    if (!totStepsSeeded_) {
                        setIntegerParam(ADMBSAnalyserTotalProgress_, newParam->getIntValue());
                    }
                }
                break;
            case EAVariable::EATypeString:
                // AcqMode, LensMode, PassEnergy and SlitNo are asynParamInt32 (mbbo/mbbi), so do NOT
                // call setStringParam on them — their integer index is synced after the loop.
                if (varIndex != AcqMode && varIndex != LensMode && varIndex != PassEnergy && varIndex != SlitNo)
                {
                    asynStatus strStatus = setStringParam(varIndex, newParam->getStringValue());
                    if (strStatus != asynSuccess)
                    {
                        DEBUG(0, "ERROR: setStringParam failed for parameter '" << newParam->name << "' (index " << varIndex << "), wrong type or invalid index");
                    }
                    else
                    {
                        DEBUG(4, "String Parameter '" << newParam->name << "' has been updated to value " << newParam->getStringValue())
                    }
                }
                // When state is in the response, update the analyser state parameter immediately.
                // Reading the cached paramMap value after the loop would overwrite the binary data socket header
                // update in asynDataStatsWriteRead with a stale cached value (e.g. "STANDBY" from last getAll()).
                if (varIndex == State)
                {
                    std::string sv = newParam->getStringValue();
                    setStringParam(varIndex, sv);
                    std::transform(sv.begin(), sv.end(), sv.begin(), ::toupper);
                    int acqState = 1;  // default: busy/unknown
                    if      (sv == "STANDBY") acqState = 0;
                    else if (sv == "RUNNING") acqState = 1;
                    else if (sv == "MOVING")  acqState = 2;
                    setIntegerParam(ADMBSAnalyserState_, acqState);
                    DEBUG(3, "AnalyserState updated from JSON state '" << sv << "' -> " << acqState);
                }
                // When a list parameter changes, refresh enum choices for the corresponding mbbo/mbbi parameter
                if (varIndex == AcqModeList || varIndex == LMList || varIndex == PEList || varIndex == SlitNoList)
                {
                    int enumParam = (varIndex == AcqModeList) ? AcqMode : (varIndex == LMList) ? LensMode
                                                                         : (varIndex == PEList) ? PassEnergy
                                                                                               : SlitNo;
                    std::vector<std::string> items = splitCommaList(newParam->getStringValue());
                    const size_t maxEnums = 16;
                    // Owns each epicsStrDup'd string via a free()-deleter so it is released
                    // automatically (even if doCallbacksEnum were to throw) instead of relying
                    // on a manual free() loop running after the call.
                    std::vector<std::unique_ptr<char, void(*)(void*)>> enumStringsOwner;
                    char *enumStrings[maxEnums] = {};
                    int enumValues[maxEnums] = {};
                    int enumSeverities[maxEnums] = {};
                    size_t nEnums = std::min(items.size(), maxEnums);
                    for (size_t i = 0; i < nEnums; i++)
                    {
                        enumStringsOwner.emplace_back(epicsStrDup(items[i].c_str()), &free);
                        enumStrings[i] = enumStringsOwner.back().get();
                        enumValues[i] = (int)i;
                        enumSeverities[i] = 0;
                    }
                    doCallbacksEnum(enumStrings, enumValues, enumSeverities, nEnums, enumParam, 0);
                }
                break;
            case EAVariable::EATypeEnum:
                setIntegerParam(varIndex, newParam->getIntValue());
                DEBUG(4, "Enum Parameter '" << newParam->name << "' has been updated to value " << newParam->getIntValue())
                break;
            default:
                DEBUG(0, "ERROR: param type not recognised (" << newParam->name << ")");
            }
        }
        else
        {
            DEBUG(0, "ERROR: param " << newParam->name << " not found, cannot import");
        }
    }

    if (updateImageSize)
    {
        getImageSize();
    }

    // Sync integer indices for string-backed enum parameters (AcqMode, LensMode, PassEnergy, SlitNo).
    // These are stored as EAString in paramMap but exposed as asynParamInt32 to EPICS mbbo/mbbi.
    // We do this after the main loop so that both value and list params are fully updated.
    auto syncEnumIndex = [&](int enumParam, int listParam)
    {
        std::string listStr;
        getStringParam(listParam, listStr);
        if (listStr.empty())
            return;
        std::string currentStr = paramMap.count(enumParam) ? paramMap.at(enumParam)->getStringValue() : "";
        std::vector<std::string> items = splitCommaList(listStr);
        auto it = std::find(items.begin(), items.end(), currentStr);
        int idx = (it != items.end()) ? static_cast<int>(it - items.begin()) : 0;
        setIntegerParam(enumParam, idx);
    };
    syncEnumIndex(AcqMode, AcqModeList);
    syncEnumIndex(LensMode, LMList);
    syncEnumIndex(PassEnergy, PEList);
    syncEnumIndex(SlitNo, SlitNoList);

    callParamCallbacks();

    return status;
}

int ADMBSAnalyser::getParamIndex(std::string paramName)
/**
 * Look up the parameter index associated with a given parameter name.
 * Returns -1 if the parameter name is not found.
 */
{
    DEBUG(5, "ADMBSAnalyser::getParamIndex(std::string) has been called.");

    DEBUG(5, "Getting index associated with parameter '" << paramName << "'");
    auto it = paramNameMap.find(paramName);
    if (it != paramNameMap.end())
    {
        return it->second;
    }
    DEBUG(0, "ERROR: Param '" << paramName << "' not found");
    return -1;
}

void ADMBSAnalyser::createEAParams()
/**
 * Initialise all EA parameters and register them in the parameter map. Called from the constructor.
 */
{
    DEBUG(5, "ADMBSAnalyser::createEAParams() has been called.");

    DEBUG(2, "Creating MBS EA parameters...");

    createEAParam(State, std::unique_ptr<EAVariable>(new EAString("state", "")));
    createEAParam(Connection, std::unique_ptr<EAVariable>(new EAString("Connection", "")));
    createEAParam(ConnectionList, std::unique_ptr<EAVariable>(new EAString("ConnList", "")));
    createEAParam(MonitorOn, std::unique_ptr<EAVariable>(new EAString("MonitorOn", "")));

    createEAParam(AcqMode, std::unique_ptr<EAVariable>(new EAString("acqMode", "")), asynParamInt32);
    createEAParam(AcqModeList, std::unique_ptr<EAVariable>(new EAString("AcqModeList", "")));
    createEAParam(LensMode, std::unique_ptr<EAVariable>(new EAString("lensMode", "")), asynParamInt32);
    createEAParam(LMList, std::unique_ptr<EAVariable>(new EAString("LMList", "")));
    createEAParam(PassEnergy, std::unique_ptr<EAVariable>(new EAString("passEnergy", "")), asynParamInt32);
    createEAParam(PEList, std::unique_ptr<EAVariable>(new EAString("PEList", "")));
    createEAParam(SlitNo, std::unique_ptr<EAVariable>(new EAString("SlitNo", "")), asynParamInt32);
    createEAParam(SlitNoList, std::unique_ptr<EAVariable>(new EAString("SlitNoList", "")));

    // 5000 is a generous sanity ceiling, not a true per-camera sensor size: confirmed
    // (2026-12-03) there is no LabVIEW GET parameter reporting the camera's actual max
    // resolution, so this is the only bound the driver has available for these four.
    createEAParam(StartX, std::unique_ptr<EAVariable>(new EAInt("startX", 0, 0, 5000)));
    createEAParam(EndX, std::unique_ptr<EAVariable>(new EAInt("endX", 512, 0, 5000)));
    createEAParam(StartY, std::unique_ptr<EAVariable>(new EAInt("startY", 0, 0, 5000)));
    createEAParam(EndY, std::unique_ptr<EAVariable>(new EAInt("endY", 512, 0, 5000)));
    createEAParam(SoftBinX, std::unique_ptr<EAVariable>(new EAInt("softBinX", 0, 0, 1000)));
    createEAParam(SoftBinY, std::unique_ptr<EAVariable>(new EAInt("softBinY", 0, 0, 1000)));
    createEAParam(NumSlice, std::unique_ptr<EAVariable>(new EAInt("numSlice", 0, 0, 1000)));

    // CentreKE/StartKE/EndKE: the +-10000.0 bound below does not reflect real LabVIEW
    // behaviour (confirmed values over 10 million are accepted) and no safe replacement
    // bound is currently known - these three are deliberately never range-checked in
    // writeFloat64().
    createEAParam(CentreKE, std::unique_ptr<EAVariable>(new EADouble("centreKe", 0.0, -10000.0, 10000.0)));
    createEAParam(Frames, std::unique_ptr<EAVariable>(new EAInt("frames", 0, 0, 120)));
    createEAParam(NumSteps, std::unique_ptr<EAVariable>(new EAInt("numSteps", 0, 0, MAX_NO_OF_STEPS)));
    // DithSteps: confirmed (2026-12-03) LabVIEW accepts 0 up to ~1,000,000 before a
    // different parameter reports a voltage overrange; the meaning of 0 itself is
    // unconfirmed. Only the lower bound (reject negative) is enforced in writeInt32() -
    // the upper bound below is an approximation, not a hard LabVIEW limit.
    createEAParam(DithSteps, std::unique_ptr<EAVariable>(new EAInt("dithSteps", 1, 0, 1000000)));
    createEAParam(DeflX, std::unique_ptr<EAVariable>(new EADouble("deflX", 0.0, 0.0, 10000.0)));
    createEAParam(DeflY, std::unique_ptr<EAVariable>(new EADouble("deflY", 0.0, 0.0, 10000.0)));
    createEAParam(ActScans, std::unique_ptr<EAVariable>(new EAInt("actScans", 0, 0, 10000)));
    createEAParam(NumScans, std::unique_ptr<EAVariable>(new EAInt("numScans", 0, 0, 10000)));

    createEAParam(FirstEnergy, std::unique_ptr<EAVariable>(new EADouble("firstEnergy", 0.0, 0.0, 10000.0)));
    createEAParam(StartKE, std::unique_ptr<EAVariable>(new EADouble("startKe", 0.0, -10000.0, 10000.0)));
    createEAParam(EndKE, std::unique_ptr<EAVariable>(new EADouble("endKe", 2.0, -10000.0, 10000.0)));
    createEAParam(Width, std::unique_ptr<EAVariable>(new EADouble("width", 0.0, 0.0, 10000.0)));
    // StepSize: confirmed (2026-12-03) minimum is 0.000761 (LabVIEW coerces back to this
    // if a lower value is entered); confirmed no upper limit exists. Only the lower bound
    // is enforced in writeFloat64() - the 10000.0 max below is unused for enforcement,
    // kept only as a bound for getRandomValidValue()/setRandomValue().
    createEAParam(StepSize, std::unique_ptr<EAVariable>(new EADouble("stepSize", 0.0, 0.000761, 10000.0)));
    createEAParam(TotSteps, std::unique_ptr<EAVariable>(new EAInt("totSteps", 0, 0, 100000)));

    createEAParam(EscaleMult, std::unique_ptr<EAVariable>(new EADouble("EScaleMult", 0.0, -10000.0, 10000.0)));
    createEAParam(EscaleMax, std::unique_ptr<EAVariable>(new EADouble("EScaleMax", 0.0, -10000.0, 10000.0)));
    createEAParam(EscaleMin, std::unique_ptr<EAVariable>(new EADouble("EScaleMin", 0.0, -10000.0, 10000.0)));
    createEAParam(XScaleMult, std::unique_ptr<EAVariable>(new EADouble("XScaleMult", 0.0, -10000.0, 10000.0)));
    createEAParam(XScaleMax, std::unique_ptr<EAVariable>(new EADouble("XScaleMax", 0.0, -10000.0, 10000.0)));
    createEAParam(XScaleMin, std::unique_ptr<EAVariable>(new EADouble("XScaleMin", 0.0, -10000.0, 10000.0)));
    createEAParam(XScaleName, std::unique_ptr<EAVariable>(new EAString("XScaleName", "")));
    createEAParam(YScaleMult, std::unique_ptr<EAVariable>(new EADouble("YScaleMult", 0.0, -10000.0, 10000.0)));
    createEAParam(YScaleMax, std::unique_ptr<EAVariable>(new EADouble("YScaleMax", 0.0, -10000.0, 10000.0)));
    createEAParam(YScaleMin, std::unique_ptr<EAVariable>(new EADouble("YScaleMin", 0.0, -10000.0, 10000.0)));
    createEAParam(YScaleName, std::unique_ptr<EAVariable>(new EAString("YScaleName", "")));

    createEAParam(Discr, std::unique_ptr<EAVariable>(new EAInt("discr", 0, 0, 1000)));
    createEAParam(AdcMask, std::unique_ptr<EAVariable>(new EAInt("adcMask", 0, 0, 1000)));
    createEAParam(AdcOffset, std::unique_ptr<EAVariable>(new EAInt("adcOffset", 0, 0, 1000)));
    createEAParam(PCntType, std::unique_ptr<EAVariable>(new EAInt("pCntType", 0, 0, 1000)));
    createEAParam(PcMask, std::unique_ptr<EAVariable>(new EAInt("pcMask", 0, 0, 1000)));
    createEAParam(OverRange, std::unique_ptr<EAVariable>(new EAString("OverRange", "")));
    createEAParam(OverRArr, std::unique_ptr<EAVariable>(new EAString("OverRArr", "")));
}

void ADMBSAnalyser::createEAParam(int &index, std::unique_ptr<EAVariable> v)
/**
 * Create a single EA parameter and register it with the driver.
 * The parameter is created with asyn types according to the EAVariable type,
 * and stored in the paramMap for later retrieval.
 */
{
    DEBUG(5, "ADMBSAnalyser::createEAParam(int, unique_ptr<EAVariable>) has been called.");

    DEBUG(2, "Create EAParam: " << v->name << ", EAValuetype=" << v->getType());
    std::string name = v->name;
    std::transform(name.begin(), name.end(), name.begin(), ::toupper);
    // Seed the asyn parameter with the EAVariable's own default value immediately, rather
    // than leaving it at asyn's generic 0/0.0/"" until the first getAll() response arrives.
    // Without this, a parameter whose real LabVIEW default coincides with that generic
    // default (e.g. adcOffset=0, YScaleMult/Max/Min=0.0) never triggers updateParameters()'s
    // change-detection on import, so its _RBV record never processes and stays UDF/invalid
    // (white) indefinitely instead of just showing a stale-but-valid default.
    switch (v->getType())
    {
    case EAVariable::EATypeDouble:
        createParam(name.c_str(), asynParamFloat64, &index);
        setDoubleParam(index, v->getDoubleValue());
        break;
    case EAVariable::EATypeInteger:
        createParam(name.c_str(), asynParamInt32, &index);
        defaultIntLimits_[index] = std::make_pair(v->getIntMin(), v->getIntMax());
        setIntegerParam(index, v->getIntValue());
        break;
    case EAVariable::EATypeString:
        createParam(name.c_str(), asynParamOctet, &index);
        setStringParam(index, v->getStringValue());
        break;
    case EAVariable::EATypeEnum:
        createParam(name.c_str(), asynParamInt32, &index);
        setIntegerParam(index, v->getIntValue());
        break;
    default:
        DEBUG(0, "ERROR: param type not recognised.");
    }
    std::string paramName = v->name; // Grab name before moving
    paramMap[index] = std::move(v);  // Move unique_ptr into map
    paramNameMap[paramName] = index;
    callParamCallbacks();
}

void ADMBSAnalyser::createEAParam(int &index, std::unique_ptr<EAVariable> v, asynParamType forceType)
/**
 * Create a single EA parameter with an explicitly specified asyn parameter type.
 * Use this when the EAVariable storage type differs from the asyn interface type
 * (e.g. EAString backed by asynParamInt32 for mbbo/mbbi records).
 */
{
    DEBUG(5, "ADMBSAnalyser::createEAParam(int, unique_ptr<EAVariable>, asynParamType) has been called.");

    DEBUG(2, "Create EAParam: " << v->name << ", forced asynParamType=" << forceType);
    std::string name = v->name;
    std::transform(name.begin(), name.end(), name.begin(), ::toupper);
    createParam(name.c_str(), forceType, &index);
    std::string paramName = v->name;
    paramMap[index] = std::move(v);
    paramNameMap[paramName] = index;
    callParamCallbacks();
}

EAVariable *ADMBSAnalyser::getEAParam(std::string name)
/**
 * Retrieve a parameter by name.
 * Returns nullptr if the parameter is not found.
 */
{
    return paramMap[getParamIndex(name)].get();
}

EAVariable *ADMBSAnalyser::getEAParam(int index)
/**
 * Retrieve a parameter by index.
 * Returns nullptr if the parameter is not found.
 */
{
    return paramMap[index].get();
}

void ADMBSAnalyser::pushParams()
/**
 * Send the full EA parameters list to the json generator
 * (map including parameter name and indicating if string/number).
 */
{
    DEBUG(5, "ADMBSAnalyser::pushParams() has been called.");

    jg->flushStringList();
    for (auto it = paramMap.begin(); it != paramMap.end(); ++it)
    {
        bool isString = false;
        EAVariable::EAValueType_t t = it->second->getType();
        if ((t == EAVariable::EATypeString) || (t == EAVariable::EATypeEnum))
        {
            isString = true;
        }
        jg->addToStringList(it->second->name, isString);
    }
    DEBUG(2, "Pushed parameters to json generator");
}

void ADMBSAnalyser::printParams()
/**
 * Print a list of all MBS-specific parameter names and their current values.
 */
{
    DEBUG(5, "ADMBSAnalyser::printParams() has been called.");

    DEBUG(0, "Current EA Parameters:");
    DEBUG(0, "Qty: " << paramMap.size());
    DEBUG(0, "Parameters:");
    for (auto it = paramMap.begin(); it != paramMap.end(); it++)
    {
        DEBUG(0, (*it).first << ") " << it->second->name << ", " << it->second->getStringValue());
    }
}

asynStatus ADMBSAnalyser::pushParam(EAVariable *ea)
/**
 * Send a single parameter to the device via JSON.
 */
{
    DEBUG(5, "ADMBSAnalyser::pushParam() has been called.");

    DEBUG(2, "Pushing EA Parameter...");

    asynStatus status = asynSuccess;

    char cmd[EA_MAX_STRING];
    std::vector<EAVariable *> v;
    v.push_back(ea);
    std::string jsonOut(jg->put(v));
    snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
    DEBUG(3, "Pushing EA Parameter command: " << cmd);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    return status;
}
