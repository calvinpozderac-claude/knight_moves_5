# make: builds build/evolve and build/probe (g++ with AVX-512)
CXX ?= g++
FLAGS = -O3 -march=native -mprefer-vector-width=512 -std=c++20 -pthread -Wall -Wno-maybe-uninitialized
HEADERS = src/rules.h src/net.h src/beam.h
all: build/evolve build/probe
build/%: src/%.cpp $(HEADERS)
	mkdir -p build
	$(CXX) $(FLAGS) -o $@ $<
clean:
	rm -rf build
.PHONY: all clean
