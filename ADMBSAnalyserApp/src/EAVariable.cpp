#include <string>
#include <sstream>
#include "EAVariable.h"

#include <iostream>

#include <algorithm>
#include <iterator>

/////// -- Base Class -- /////////

template<typename T>
std::string toString(const T& value)
{
    std::ostringstream oss;
    oss << value;
    return oss.str();
}

EAVariable::EAVariable() {}

EAVariable::EAVariable(std::string n, EAVariable::EAValueType_t t) : name(n), type(t) {}

EAVariable::~EAVariable() {}

int EAVariable::getIntValue() {declareError("Int value sought for non-int type"); return 0;}

double EAVariable::getDoubleValue() {declareError("Double value sought for non-double type"); return 0.0;}

std::string EAVariable::getStringValue() {declareError("String value sought for non-string type"); return "";}

std::string EAVariable::getRandomValidValue() {declareError("Unknown type"); return "";}

void EAVariable::setRandomValue() {declareError("Unknown type");}

EAVariable::EAValueType_t EAVariable::getType() {
    return type;
}

EAVariable::ErrorLogFn EAVariable::errorLogFn_ = nullptr;

void EAVariable::setErrorLogCallback(ErrorLogFn fn) {
    errorLogFn_ = fn;
}

void EAVariable::declareError(std::string msg) {
    if (errorLogFn_) {
        errorLogFn_(msg);
    } else {
        std::cout<<"ERROR: "<<msg<<std::endl;
    }
}

std::vector<std::string> EAVariable::getAllowedValues() {declareError("sought allowed values for non-enum type");
    std::vector<std::string> v;
    return v;}
int     EAVariable::setValue(std::string) {declareError("Failed to set value of base EAVariable class");return 1;}
int     EAVariable::setValue(int) {declareError("Failed to set value of base EAVariable class");return 1;}
int     EAVariable::setValue(double) {declareError("Failed to set value of base EAVariable class");return 1;}
double  EAVariable::getDoubleMax() {declareError("sought double value (max) for non-double type");return 0.0;}
double  EAVariable::getDoubleMin() {declareError("sought double value (min) for non-double type");return 0.0;}
int     EAVariable::getIntMax()    {declareError("sought double value (max) for non-integer type");return 0;}
int     EAVariable::getIntMin()    {declareError("sought double value (min) for non-integer type");return 0;}



/////////////////////////////////////////////////////////

EAEnum::EAEnum(std::string n, int v, std::vector<std::string> a_v) : EAVariable(n, EAVariable::EATypeEnum), value(v) {
    for (unsigned i=0;i<a_v.size();i++) {
        allowed_values.push_back(a_v.at(i));
    }
    if (a_v.size() == 0) {
        declareError("enum \"" + n + "\" has no allowed values");
        allowed_values.push_back("");
    }
}

EAEnum::~EAEnum() {}

std::string EAEnum::getStringValue() {
    if (value < 0 || static_cast<size_t>(value) >= allowed_values.size()) {
        declareError("enum " + name + " value index " + toString(value) + " out of range (0.."
                     + toString(allowed_values.size()) + ")");
        return allowed_values.empty() ? std::string() : allowed_values.front();
    }
    return allowed_values.at(value);
}

int EAEnum::getIntValue() {return value;}

std::string EAEnum::getRandomValidValue() {
    int returnIndex = rand() % (allowed_values.size());
    return allowed_values.at(returnIndex);
}

void EAEnum::setRandomValue() { value = rand() % (allowed_values.size()); }

int EAEnum::setValue(std::string v) {    
    bool isFound = false;
    for (unsigned i=0;i<allowed_values.size();i++) {
        if (allowed_values.at(i) == v) {
            value = i;
            isFound = true;
            break;
        }
    }
    if (!isFound) {declareError("assigned value [" + v + "] not found in enum " + name); return 1;}
    return 0;
}

int EAEnum::setValue(int v) {
    // Check for negative values which would pass unsigned comparison
    if (v < 0) return 1;
    unsigned int u_v = v;
    if(u_v < allowed_values.size()){
        value = v;
        return 0;
    } else {
        return 1;
    }
}

std::vector<std::string> EAEnum::getAllowedValues() {return allowed_values;}

/////////////////////////////////////

EAInt::EAInt(std::string n, int v) : EAVariable(n, EAVariable::EATypeInteger), value(v), min(0), max(100000) {}

EAInt::EAInt(std::string n, int v, int m_n, int m_x) : EAVariable(n, EAVariable::EATypeInteger), value(v), min(m_n), max(m_x) {}

EAInt::~EAInt() {}

std::string EAInt::getStringValue() {return toString(value);}

int EAInt::getIntValue() {return value;}

std::string EAInt::getRandomValidValue() {
    if (max <= min) return toString(min);
    return toString(min + (rand() % (max - min)));
}

void EAInt::setRandomValue() {
    value = (max <= min) ? min : (min + (rand() % (max - min)));
}

int EAInt::setValue(std::string v) {std::stringstream(v.c_str()) >> value;return 0;}
int EAInt::setValue(int v) {value = v;return 0;}

int EAInt::getIntMin() {return min;}
int EAInt::getIntMax() {return max;}

/////////////////////////////////////

EADouble::EADouble(std::string n, double v, double m_min, double m_max) : EAVariable(n, EAVariable::EATypeDouble), value(v), min(m_min), max(m_max) {}

EADouble::EADouble(std::string n, double v) : EAVariable(n, EAVariable::EATypeDouble), value(v), min(0.0), max(0.0) {}

EADouble::~EADouble() {}

std::string EADouble::getStringValue() {return toString(value);}

double EADouble::getDoubleValue() {return value;}

std::string EADouble::getRandomValidValue() {
    if (max <= min) return toString(min);
    return toString(min + (max - min) * ((double)rand() / RAND_MAX));
}

void EADouble::setRandomValue() {
    value = (max <= min) ? min : (min + (max - min) * ((double)rand() / RAND_MAX));
}

int EADouble::setValue(std::string v) {std::stringstream(v.c_str()) >> value;return 0;}
int EADouble::setValue(double v) {value = v;return 0;}

double EADouble::getDoubleMin() {return min;}
double EADouble::getDoubleMax() {return max;}

/////////////////////////////////////

EAString::EAString(std::string n, std::string s) : EAVariable(n, EAVariable::EATypeString), value(s) {}

EAString::~EAString() {}

std::string EAString::getStringValue() {return value;}

std::string EAString::getRandomValidValue() {
    static const char alphanum[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    std::string returnString = "";
    for (int i=0;i<10;i++){
        returnString += alphanum[rand() % 36];
    }
    return returnString;
}

void EAString::setRandomValue() {value = getRandomValidValue();}

int EAString::setValue(std::string v) {value = v;return 0;}
