TOP=../..

include $(TOP)/configure/CONFIG

# Use old C++ ABI to match asyn/areaDetector libraries built without C++11 ABI
USR_CXXFLAGS += -D_GLIBCXX_USE_CXX11_ABI=0

LIBRARY_IOC = JsonGenerator
JsonGenerator_SRCS += JsonGenerator.cpp
INC += JsonGenerator.h

#include	schema_def
#INC += schema_def

INC += rapidjson.h
INC += document.h
INC += schema.h
INC += prettywriter.h
INC += reader.h
INC += allocators.h
INC += stream.h
INC += encodings.h
INC += encodedstream.h
INC += memorystream.h
INC += writer.h
INC += stringbuffer.h
INC += filereadstream.h
INC += pointer.h

INC += internal/biginteger.h
INC += internal/diyfp.h
INC += internal/ieee754.h
INC += internal/meta.h
INC += internal/regex.h
INC += internal/strfunc.h
INC += internal/swap.h
INC += internal/clzll.h
INC += internal/dtoa.h
INC += internal/itoa.h
INC += internal/pow10.h
INC += internal/stack.h
INC += internal/strtod.h

INC += error/error.h
INC += error/en.h

include $(TOP)/configure/RULES