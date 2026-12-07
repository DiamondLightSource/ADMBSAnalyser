CXX      = g++
CXXFLAGS = -std=c++11 -Wall -Wextra

SRC_DIR  = ../../ADMBSAnalyserApp/src
SRCS     = test_AcquisitionCounters.cpp $(SRC_DIR)/AcquisitionCounters.cpp
TARGET   = test_AcquisitionCounters

all: $(TARGET)

$(TARGET): $(SRCS)
	$(CXX) $(CXXFLAGS) -I$(SRC_DIR) -o $@ $(SRCS)

run: $(TARGET)
	./$(TARGET)

clean:
	rm -f $(TARGET)

.PHONY: all run clean
