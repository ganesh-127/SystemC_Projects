# Ubuntu/Debian/WSL:  sudo apt install g++ libsystemc-dev
# Manual SystemC install: set SYSTEMC_HOME and uncomment the next two lines.
#SYSTEMC_HOME ?= /usr/local/systemc
#CXXFLAGS += -I$(SYSTEMC_HOME)/include -L$(SYSTEMC_HOME)/lib-linux64 -Wl,-rpath=$(SYSTEMC_HOME)/lib-linux64
CXX      ?= g++
CXXFLAGS += -std=c++17 -O2 -Wall

ppa_sim: src/main.cpp
	$(CXX) $(CXXFLAGS) $< -o $@ -lsystemc

clean:
	rm -f ppa_sim
