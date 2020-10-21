#ifndef EA_VARIABLE_H
#define EA_VARIABLE_H

#include <string>
#include <vector>

#include "rapidjson.h"
#include "document.h"

// #include "JsonGenerator.h"
#include "EAVariable.h"


class EAVariable {
public:
    enum EAValueType_t
    {
      EATypeDouble,
      EATypeInteger,
      EATypeString,
      EATypeBool,
      EATypeEnum
    };
    EAVariable();
    ~EAVariable();
    virtual int setValue(std::string v);
    virtual int setValue(int i);
    virtual int setValue(double d);
    virtual int getIntValue();
    virtual double getDoubleValue();
    virtual std::string getStringValue();
    virtual std::string getRandomValidValue();
    virtual void setRandomValue();
    virtual std::vector<std::string> getAllowedValues();
    virtual double getDoubleMax();
    virtual double getDoubleMin();
    virtual int getIntMax();
    virtual int getIntMin();
    const std::string name;
    EAValueType_t getType();
    bool sendAsString;
protected:
    EAVariable(std::string n, EAValueType_t type);
    EAValueType_t type;
    void declareError(std::string msg);
};


class EAEnum : public EAVariable {
public:
    EAEnum(std::string n, int v, std::vector<std::string> a_v);
    ~EAEnum();
    std::string getStringValue();
    int getIntValue();
    std::string getRandomValidValue();
    void setRandomValue();
    int setValue(std::string v);
    int setValue(int v);
    std::vector<std::string> getAllowedValues();
private:
    std::vector<std::string> allowed_values;
    int value;
};

class EAInt : public EAVariable {
public:
    EAInt(std::string n, int v);
    EAInt(std::string n, int v, int min, int max);
    ~EAInt();
    std::string getStringValue();
    std::string getRandomValidValue();
    void setRandomValue();
    int getIntValue();
    int setValue(std::string v);
    int setValue(int i);
    int getIntMin();
    int getIntMax();
private:
    int value, min, max;
};

class EADouble : public EAVariable {
public:
    EADouble(std::string n, double v, double m_n, double m_x);
    EADouble(std::string n, double v);
    ~EADouble();
    std::string getStringValue();
    double getDoubleValue();
    std::string getRandomValidValue();
    void setRandomValue();
    int setValue(std::string v);
    int setValue(double d);
    double getDoubleMin();
    double getDoubleMax();
private:
    double value, min, max;
};

class EAString : public EAVariable {
public:
    EAString(std::string n, std::string v);
    ~EAString();
    std::string getStringValue();
    std::string getRandomValidValue();
    void setRandomValue();
    int setValue(std::string v);
private:
    std::string value;
};

#endif