# Linux / WSL2 / macOS build.  `make` -> build/az
CXX      ?= g++
CXXFLAGS ?= -O3 -march=native -ffast-math -std=c++17

all: build/az build/opening_search build/nrpa build/snrpa build/libnnastar.so build/libmz.so build/libmz1.so build/libmz2.so build/libmz3.so

build/az: src/az.cpp src/eng.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ src/az.cpp

clean:
	rm -rf build

.PHONY: all clean

build/opening_search: src/opening_search.cpp src/eng.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ src/opening_search.cpp

build/nrpa: src/nrpa.cpp src/eng.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -pthread -o $@ src/nrpa.cpp

build/libnnastar.so: src/nnastar.cpp src/eng.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -fPIC -shared -pthread -o $@ src/nnastar.cpp

build/heur_search: src/heur_search.cpp src/eng.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -pthread -o $@ src/heur_search.cpp

build/reach_lab: src/reach_lab.cpp src/heur_search.cpp src/eng.h
	g++ -O3 -march=native -std=c++17 -pthread -o $@ src/reach_lab.cpp

build/snrpa: src/snrpa.cpp src/eng.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -pthread -o $@ src/snrpa.cpp

build/middle_exact: src/middle_exact.cpp src/eng.h
	g++ -O3 -march=native -std=c++17 -o $@ src/middle_exact.cpp

build/libmz.so: src/mz.cpp src/eng.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -fPIC -shared -pthread -o $@ src/mz.cpp

build/libmz1.so: src/mz1.cpp src/eng.h
	$(CXX) $(CXXFLAGS) -fPIC -shared -pthread -o $@ src/mz1.cpp

build/libmz2.so: src/mz2.cpp src/eng.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -fPIC -shared -pthread -o $@ src/mz2.cpp

build/libmz3.so: src/mz3.cpp src/eng.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -fPIC -shared -pthread -o $@ src/mz3.cpp
