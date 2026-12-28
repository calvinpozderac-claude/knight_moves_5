# make         builds build/boards (the search), build/walklab, build/mergelab, build/aimlns and build/openings (g++ 9 or newer, nothing else)
# make test    self-test, exact check of the best tour, and a short search run
# make bench   one minute of the new search on all threads: the last line gives tries and walk searches
CXX ?= g++
# Turning off auto-vectorization for aimlns is on purpose: its hot loops use AVX-512 intrinsics where the CPU has them.
CXXFLAGS ?= -O2 -march=native -fno-tree-vectorize -fno-tree-slp-vectorize
BOARDFLAGS ?= -O2 -march=native -mprefer-vector-width=512 -ftree-vectorize -fno-tree-slp-vectorize -ffast-math -Wno-stringop-overflow
HEADERS = src/board.h src/groups.h src/dance.h src/beam.h
# one pool of lines and no training, so that the numbers of `make bench` can be compared
SIMPLE = --main-share 1 --archive-share 0 --learn 0 --breaks 0
BEST = $(lastword $(sort $(wildcard data/tours/rules_1*.txt)))

all: build/boards build/walklab build/mergelab build/aimlns build/openings

NEW = src/reroute.h src/families.h src/walk.h src/walknet.h src/boardvalue.h src/valuenet.h src/lookahead.h src/simd.h src/mergescore.h src/mergebeam.h src/mergetrain.h

build/boards: src/boards.cpp $(NEW) $(HEADERS)
	mkdir -p build
	$(CXX) $(BOARDFLAGS) -std=c++17 -pthread -o $@ src/boards.cpp

build/walklab: src/walklab.cpp $(NEW) $(HEADERS)
	mkdir -p build
	$(CXX) $(BOARDFLAGS) -std=c++17 -pthread -o $@ src/walklab.cpp

build/mergelab: src/mergelab.cpp $(NEW) $(HEADERS)
	mkdir -p build
	$(CXX) $(BOARDFLAGS) -std=c++17 -pthread -o $@ src/mergelab.cpp

build/aimlns: src/main.cpp $(HEADERS)
	mkdir -p build
	$(CXX) $(CXXFLAGS) -std=c++17 -pthread -o $@ src/main.cpp

build/openings: src/openings.cpp $(HEADERS)
	mkdir -p build
	$(CXX) $(CXXFLAGS) -std=c++17 -pthread -o $@ src/openings.cpp

# the experiments of 2026-12-26, see lab/ (every file says what it does and how to call it)
LAB = climbs ways rewalk reroute profile middle around bigbeam ideal caps flips extra splits finish walktest walkgap walkgap2 walkvar walk2test early gap deepwalk count31 famloss suspect valuetrain freshnets
# the same with the general walk solver (src/walk2.h); boards2 is the search to use since 2026-12-26
GENERAL = bigbeam2 reroute2 middle2 caps2 ideal2 flips2 extra2
NEW2 = src/walk2.h src/walknet2.h src/boardvalue2.h
lab: $(addprefix build/,$(LAB)) build/ladders build/shortclimb general
general: build/boards2 build/walklab2 build/relax build/beamvar $(addprefix build/,$(GENERAL))
build/boards2: src/boards.cpp $(NEW) $(NEW2) $(HEADERS)
	mkdir -p build
	$(CXX) $(BOARDFLAGS) -std=c++17 -pthread -DGENERAL -o $@ src/boards.cpp
build/walklab2: src/walklab2.cpp $(NEW) $(NEW2) $(HEADERS)
	mkdir -p build
	$(CXX) $(BOARDFLAGS) -std=c++17 -pthread -o $@ src/walklab2.cpp
# dances with hops, leaves and the longer ending (2026-12-27): tests on single boards, every one says how to call it
HOPS = hops hopwhy hopsets kbest reserve tricks freedance
hops: $(addprefix build/,$(HOPS)) build/countbreaks
build/countbreaks: lab/countbreaks.cpp $(NEW) $(HEADERS)
	mkdir -p build
	$(CXX) $(BOARDFLAGS) -std=c++17 -pthread -o $@ $<
build/relax build/beamvar $(addprefix build/,$(HOPS)): build/%: lab/%.cpp $(NEW) $(NEW2) $(HEADERS)
	mkdir -p build
	$(CXX) $(BOARDFLAGS) -std=c++17 -pthread -DGENERAL -o $@ $<
$(addprefix build/,$(GENERAL)): build/%2: lab/%.cpp $(NEW) $(NEW2) $(HEADERS)
	mkdir -p build
	$(CXX) $(BOARDFLAGS) -std=c++17 -pthread -DGENERAL -o $@ $<
build/climbs build/ladders build/shortclimb: build/%: lab/%.cpp $(HEADERS)
	mkdir -p build
	$(CXX) $(CXXFLAGS) -std=c++17 -pthread -o $@ $<
$(addprefix build/,$(filter-out climbs,$(LAB))): build/%: lab/%.cpp $(NEW) $(NEW2) $(HEADERS)
	mkdir -p build
	$(CXX) $(BOARDFLAGS) -std=c++17 -pthread -o $@ $<

test: all
	./build/aimlns selftest
	python3 tools/check.py $(BEST)
	rm -rf build/test-run
	./build/boards --out build/test-run --hours 0.01 $(SIMPLE) data/tours/rules_10002.txt
	python3 tools/check.py build/test-run/best.txt

bench: all
	rm -rf build/bench-run
	./build/boards --out build/bench-run --hours 0.0167 $(SIMPLE) data/tours/rules_10002.txt | tail -1

clean:
	rm -rf build

.PHONY: all lab general hops test bench clean

# the exact searches of the cloud session (plans/, 2026-12-27); they need numpy, highspy and pyscipopt
plans: build/libplan.so build/libmerge.so
build/libplan.so: plans/planlib.cpp src/families.h $(HEADERS)
	mkdir -p build
	$(CXX) $(BOARDFLAGS) -std=c++17 -shared -fPIC -o $@ plans/planlib.cpp
build/libmerge.so: plans/mergelib.cpp src/board.h
	mkdir -p build
	$(CXX) $(BOARDFLAGS) -std=c++17 -shared -fPIC -o $@ plans/mergelib.cpp
.PHONY: plans
