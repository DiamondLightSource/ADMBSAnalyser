TOP=../..

include $(TOP)/configure/CONFIG
#----------------------------------------

# # Additional debug flags
# USR_CXXFLAGS += -g -rdynamic -std=c++11

# Build the LIBRARY
LIBRARY_IOC = ADMBSAnalyser

# det.dbd will be created and installed
DBD += ADMBSAnalyser.dbd

#############
ADMBSAnalyser_SRCS     += ADMBAnalyser.cpp
ADMBSAnalyser_INC      += ADMBAnalyser.h

ADMBSAnalyser_SRCS     += EAVariable.cpp
ADMBSAnalyser_INC      += EAVariable.h
#############


ADMBSAnalyser_LIBS   += $(EPICS_BASE_HOST_LIBS)
ADMBSAnalyser_LIBS   += $(EPICS_BASE_IOC_LIBS)
ADMBSAnalyser_LIBS   += asyn
ADMBSAnalyser_LIBS   += ADBase


# Finally link IOC to the EPICS Base libraries
ADMBSAnalyser_LIBS += $(EPICS_BASE_IOC_LIBS)
ADMBSAnalyser_LIBS += JsonGenerator

include $(TOP)/configure/RULES
#----------------------------------------
#  ADD EXTRA GNUMAKE RULES BELOW HERE

