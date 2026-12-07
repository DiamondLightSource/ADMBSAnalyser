TOP=../..

include $(TOP)/configure/CONFIG
#----------------------------------------

# Additional debug flags
USR_CXXFLAGS += -g -rdynamic -std=c++11
# Use old C++ ABI to match asyn/areaDetector libraries built without C++11 ABI
USR_CXXFLAGS += -D_GLIBCXX_USE_CXX11_ABI=0
# Catch real bugs at compile time; etc/tests already builds with these
USR_CXXFLAGS += -Wall -Wextra

# Opt-in ASan+UBSan build for local debugging: `make clean && make SANITIZE=1`
# Not used in normal/production builds; asyn/EPICS libs are not sanitizer-instrumented
# so this is best-effort (expect noise from third-party code) rather than CI-clean.
ifeq ($(SANITIZE),1)
USR_CXXFLAGS += -fsanitize=address,undefined -fno-omit-frame-pointer
USR_LDFLAGS  += -fsanitize=address,undefined
endif

# Build the LIBRARY
LIBRARY_IOC = ADMBSAnalyser

# det.dbd will be created and installed
DBD += ADMBSAnalyser.dbd

#############
ADMBSAnalyser_SRCS     += ADMBSAnalyser.cpp
ADMBSAnalyser_INC      += ADMBSAnalyser.h
ADMBSAnalyser_INC      += ModeRestriction.h

ADMBSAnalyser_SRCS     += EAVariable.cpp
ADMBSAnalyser_INC      += EAVariable.h

ADMBSAnalyser_SRCS     += ADMBSProtocolHandler.cpp
ADMBSAnalyser_INC      += ADMBSProtocolHandler.h

ADMBSAnalyser_SRCS     += ADMBSDataProcessor.cpp
ADMBSAnalyser_INC      += ADMBSDataProcessor.h

ADMBSAnalyser_SRCS     += ADMBSParameterManager.cpp
ADMBSAnalyser_INC      += ADMBSParameterManager.h

ADMBSAnalyser_SRCS     += ADMBSConnectionManager.cpp
ADMBSAnalyser_INC      += ADMBSConnectionManager.h

ADMBSAnalyser_SRCS     += ADMBSAcquisitionController.cpp
ADMBSAnalyser_INC      += ADMBSAcquisitionController.h

ADMBSAnalyser_SRCS     += AcquisitionCounters.cpp
ADMBSAnalyser_INC      += AcquisitionCounters.h

ADMBSAnalyser_SRCS     += AsynTransport.cpp
ADMBSAnalyser_INC      += AsynTransport.h
ADMBSAnalyser_INC      += ITransport.h

ADMBSAnalyser_SRCS     += FrameProtocol.cpp
ADMBSAnalyser_INC      += FrameProtocol.h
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

