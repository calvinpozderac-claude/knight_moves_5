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
LAB = climbs ways rewalk reroute profile middle around bigbeam ideal caps flips extra splits finish
lab: $(addprefix build/,$(LAB))
build/climbs: lab/climbs.cpp $(HEADERS)
	mkdir -p build
	$(CXX) $(CXXFLAGS) -std=c++17 -pthread -o $@ lab/climbs.cpp
$(addprefix build/,$(filter-out climbs,$(LAB))): build/%: lab/%.cpp $(NEW) $(HEADERS)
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

.PHONY: all lab test bench clean
