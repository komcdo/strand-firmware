# Host tests for the strand engine. Needs clang++ (or g++) and node. Output goes to build/.
#   make test     golden (vs fx.js) + invariants + config + RAM report
#   make bench    host frame times, then op counts -> ESP8266 estimate
#   make check32  compile the engine for a 32-bit no-FPU target (catches double use and 64-bit assumptions)
#   make sizes32  object sizes on a 32-bit target (what the controller's memory numbers are made of)
#   make esp      compile with the ESP8266 toolchain (needs a runnable xtensa-lx106-elf-g++)
#   make spec     regenerate ../strand_spec.h from fx.js
CXX ?= clang++
ENGINE_FLAGS = -std=c++17 -O2 -Wall -Wextra -Wshadow -Wdouble-promotion -Wfloat-conversion -fno-exceptions -fno-rtti
TEST_FLAGS = -std=c++17 -O2 -Wall -Wextra -fno-exceptions -fno-rtti
SRC = ../strand_engine.cpp ../strand_engine.h ../strand_spec.h $(wildcard ../strand_fx_*.inc)
FXJS = ../../../design/review/fx.js
XTENSA ?= $(HOME)/.platformio-arm/packages/toolchain-xtensa/bin/xtensa-lx106-elf-g++

STUB32 = clang++ --target=armv6m-none-eabi -ffreestanding -nostdlibinc -Ibuild/stub -std=gnu++17 -Os -fno-exceptions -fno-rtti -DESP8266

.PHONY: test bench spec esp check32 sizes32 clean
test: build/run_tests build/golden.txt build/softfloat_test
	./build/run_tests build/golden.txt
	./build/softfloat_test

# the controller's float compares and float -> int (../strand_softfloat.h) against this machine's floats
build/softfloat_test: softfloat_test.cpp ../strand_softfloat.h | build
	$(CXX) $(TEST_FLAGS) softfloat_test.cpp -o $@

bench: build/bench build/bench_ops
	./build/bench
	./build/bench_ops

spec:
	node ../../../design/review/tools/gen-spec-cpp.js

build/golden.txt: golden.js $(wildcard golden_*.js) $(FXJS) | build
	node golden.js > $@

build/engine.o: $(SRC) | build
	$(CXX) $(ENGINE_FLAGS) -c ../strand_engine.cpp -o $@

build/engine_ops.o: $(SRC) cfloat.h | build
	$(CXX) $(ENGINE_FLAGS) -DSTRAND_COUNT_OPS -I. -c ../strand_engine.cpp -o $@

# The tests' engine allocates through the test's own malloc and free, so they can count what is
# really on the heap and make any allocation fail.
build/engine_hook.o: $(SRC) | build
	$(CXX) $(ENGINE_FLAGS) -Dmalloc=strand_test_malloc -Dfree=strand_test_free -c ../strand_engine.cpp -o $@

build/run_tests: run_tests.cpp build/engine_hook.o build/sizes32.h | build
	$(CXX) $(TEST_FLAGS) -o $@ run_tests.cpp build/engine_hook.o

# 32-bit object sizes for the RAM report (0 = unknown: no clang for a 32-bit target here)
build/sizes32.h: sizes32.cpp $(SRC) | build/stub
	@( $(STUB32) -S -o - sizes32.cpp 2>/dev/null || true ) | awk '/^strand_sizeof_/ { sub(":", "", $$1); name = $$1 } /\.long/ && name { print "#define " toupper(name) "_32 " $$2; name = "" }' > $@
	@grep -q STRAND_SIZEOF_ENGINE_32 $@ || printf '#define STRAND_SIZEOF_ENGINE_32 0\n#define STRAND_SIZEOF_STACK_32 0\n#define STRAND_SIZEOF_CONFIG_32 0\n' > $@

sizes32: build/sizes32.h
	@cat build/sizes32.h

build/bench: bench.cpp build/engine.o | build
	$(CXX) $(TEST_FLAGS) -o $@ bench.cpp build/engine.o

# same engine with every float op counted (cfloat.h), for the ESP8266 estimate
build/bench_ops: bench.cpp cfloat.h build/engine_ops.o | build
	$(CXX) $(TEST_FLAGS) -DSTRAND_COUNT_OPS -I. -o $@ bench.cpp build/engine_ops.o

# 32-bit ARMv6-M (no FPU) with stub libc headers: must build, and must reference no double helpers
build/stub: | build
	mkdir -p build/stub
	printf '#pragma once\n#include <stddef.h>\nextern "C" { void* memcpy(void*, const void*, size_t); void* memmove(void*, const void*, size_t); void* memset(void*, int, size_t); size_t strlen(const char*); int strcmp(const char*, const char*); }\n' > build/stub/string.h
	printf '#pragma once\n#include <stddef.h>\nextern "C" { void* malloc(size_t); void free(void*); }\n' > build/stub/stdlib.h
	printf '#pragma once\nextern "C" float sqrtf(float);\n' > build/stub/math.h

check32: | build/stub
	$(STUB32) -Wall -Wextra -Wdouble-promotion -Wfloat-conversion -c ../strand_engine.cpp -o build/engine32.o
	@if nm build/engine32.o | grep -E '__aeabi_d|__.*df'; then echo "double-precision helpers referenced"; exit 1; else echo "check32: ok, float only"; fi

esp: | build
	$(XTENSA) -std=gnu++17 -Os -mlongcalls -mtext-section-literals -falign-functions=4 -ffunction-sections -fdata-sections \
	  -fno-exceptions -fno-rtti -DESP8266 -DARDUINO_ARCH_ESP8266 -Wall -Wextra -Wdouble-promotion \
	  -c ../strand_engine.cpp -o build/strand_engine.esp.o
	$(dir $(XTENSA))xtensa-lx106-elf-size build/strand_engine.esp.o

build:
	mkdir -p build

clean:
	rm -rf build
