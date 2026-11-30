# Included by the root Makefile. Profilers never modify the production build.
PROFILE_GENERATED_HEADERS = $(OBJ_DIR)/generated/configurer_profile.hpp $(OBJ_DIR)/generated/bundled_documentation.hpp $(OBJ_DIR)/generated/build_version.hpp
include profiling/size.mk
PROFILE_PYTHON ?= python3
PROFILE_BINARY ?= ./nebula
PROFILE_ARGS ?=
PROFILE_FLAGS = -std=c++17 -Wall -Wextra -Werror -Iinclude -I$(OBJ_DIR)/generated -MMD -MP -g -fno-omit-frame-pointer
PROFILE_debug_FLAGS = -O2
PROFILE_asan_FLAGS = -O1 -fsanitize=address,undefined -Wno-error
PROFILE_scaled_FLAGS = -O2 -DCPPHTTPLIB_THREAD_POOL_COUNT=128 -DCPPHTTPLIB_THREAD_POOL_MAX_COUNT=128

define PROFILE_VARIANT
PROFILE_$(1)_OBJS := $(patsubst src/%.cc,profiling/build/$(1)/%.o,$(NEBULA_SRCS) $(SHARED_SRCS)) profiling/build/$(1)/linenoise.o
$$(PROFILE_$(1)_OBJS): | $$(PROFILE_GENERATED_HEADERS)
profiling/build/$(1)/nebula: $$(PROFILE_$(1)_OBJS)
	$$(CXX) $$(PROFILE_FLAGS) $$(PROFILE_$(1)_FLAGS) -o $$@ $$^ $$(LIBS)
profiling/build/$(1)/%.o: src/%.cc
	@mkdir -p $$(dir $$@)
	$$(CXX) $$(PROFILE_FLAGS) $$(PROFILE_$(1)_FLAGS) -c $$< -o $$@
profiling/build/$(1)/%.o: src/%.c
	@mkdir -p $$(dir $$@)
	$$(CC) -Iinclude -MMD -MP -g -fno-omit-frame-pointer $$(PROFILE_$(1)_FLAGS) -c $$< -o $$@
-include $$(PROFILE_$(1)_OBJS:.o=.d)
endef
$(foreach variant,debug asan scaled,$(eval $(call PROFILE_VARIANT,$(variant))))

.PHONY: profile profiling profile-smoke profile-soak profile-test profile-symbols profile-leaks profile-heap profile-memcheck profile-cpu profile-perf profile-scaled profile-report
profile profiling: $(PROFILE_BINARY)
	$(PROFILE_PYTHON) profiling/run.py --binary "$(PROFILE_BINARY)" --suite full $(PROFILE_ARGS)

profile-smoke: $(PROFILE_BINARY)
	$(PROFILE_PYTHON) profiling/run.py --binary "$(PROFILE_BINARY)" --suite smoke $(PROFILE_ARGS)

profile-soak: $(PROFILE_BINARY)
	$(PROFILE_PYTHON) profiling/run.py --binary "$(PROFILE_BINARY)" --suite leak $(PROFILE_ARGS)

profile-test: $(PROFILE_BINARY)
	PROFILE_TEST_BINARY="$(abspath $(PROFILE_BINARY))" $(PROFILE_PYTHON) -m unittest discover -s profiling -p 'test_*.py' -v

profile-symbols: profiling/build/debug/nebula

profile-leaks: profiling/build/asan/nebula
	$(PROFILE_PYTHON) profiling/run.py --binary profiling/build/asan/nebula --suite leak --sanitized $(PROFILE_ARGS)

profile-heap:
	@command -v heaptrack >/dev/null || { echo 'Optional dependency required: heaptrack (see profiling/README.md)'; exit 1; }
	$(MAKE) profile-symbols
	$(PROFILE_PYTHON) profiling/run.py --binary profiling/build/debug/nebula --suite alloc --tool heaptrack $(PROFILE_ARGS)

profile-memcheck:
	@command -v valgrind >/dev/null || { echo 'Optional dependency required: valgrind (see profiling/README.md)'; exit 1; }
	$(MAKE) profile-symbols
	$(PROFILE_PYTHON) profiling/run.py --binary profiling/build/debug/nebula --suite leak --tool memcheck --timeout 600 $(PROFILE_ARGS)

profile-cpu:
	@command -v valgrind >/dev/null || { echo 'Optional dependency required: valgrind (Callgrind; see profiling/README.md)'; exit 1; }
	$(MAKE) profile-symbols
	$(PROFILE_PYTHON) profiling/run.py --binary profiling/build/debug/nebula --suite alloc --tool callgrind --timeout 600 $(PROFILE_ARGS)

profile-perf:
	@command -v perf >/dev/null || { echo 'Optional dependency required: perf (see profiling/README.md)'; exit 1; }
	$(MAKE) profile-symbols
	$(PROFILE_PYTHON) profiling/run.py --binary profiling/build/debug/nebula --suite alloc --tool perf $(PROFILE_ARGS)

# Opt-in transport capacity experiment: this is a different binary/configuration.
profile-scaled: profiling/build/scaled/nebula
	$(PROFILE_PYTHON) profiling/run.py --binary profiling/build/scaled/nebula --suite full $(PROFILE_ARGS)

profile-report:
	@test -n "$(PROFILE_RESULT)" || { echo 'Usage: make profile-report PROFILE_RESULT=profiling/results/<run>'; exit 1; }
	$(PROFILE_PYTHON) profiling/report.py "$(PROFILE_RESULT)"

.PHONY: profile-compare
profile-compare:
	@test -n "$(PROFILE_BASELINE)" -a -n "$(PROFILE_RESULT)" || { echo 'Usage: make profile-compare PROFILE_BASELINE=<old-run> PROFILE_RESULT=<new-run>'; exit 1; }
	$(PROFILE_PYTHON) profiling/compare.py "$(PROFILE_BASELINE)" "$(PROFILE_RESULT)"

# Isolate event storage from providers, histories, curl and worker threads.
.PHONY: profile-events
profile-events:
	$(PROFILE_PYTHON) profiling/event_channel_profile.py --cxx "$(CXX)" $(PROFILE_ARGS)

# Optional glibc counters; adds a sampler thread, never a production dependency.
.PHONY: profile-heap-probe
profile-heap-probe: $(PROFILE_BINARY)
	$(PROFILE_PYTHON) profiling/heap_probe_profile.py --binary "$(PROFILE_BINARY)" --cc "$(CC)" $(PROFILE_ARGS)

.PHONY: profile-tui-history
profile-tui-history: $(PROFILE_BINARY)
	$(PROFILE_PYTHON) profiling/tui_history_memory.py --binary "$(PROFILE_BINARY)" $(PROFILE_ARGS)

.PHONY: profile-capabilities
profile-capabilities: $(SHARED_OBJS)
	$(CXX) $(CXXFLAGS) -o $(OBJ_DIR)/capability_bench profiling/capability_bench.cc $^ $(LIBS)
	./$(OBJ_DIR)/capability_bench

.PHONY: profile-conversation-screen
profile-conversation-screen: nebula
	python3 tests/conversation_screen_test.py ./nebula --profile

.PHONY: profile-tool-catalog
profile-tool-catalog: configuration_service_test
	./$(OBJ_DIR)/configuration_service_test --profile
.PHONY: reliability-soak
reliability-soak: nebula
	python3 profiling/tui_history_memory.py --rounds 20 --cycles 6 --repeats 2 --scenarios small-tools large-tools --tool-mode mixed --reply-bytes 2048 --output $(SOAK_RESULTS)/tui
	python3 profiling/tui_history_memory.py --mode http --rounds 20 --cycles 6 --repeats 2 --scenarios small-tools large-tools --tool-mode mixed --reply-bytes 2048 --output $(SOAK_RESULTS)/http
	python3 profiling/check_reliability_soak.py $(SOAK_RESULTS)/tui $(SOAK_RESULTS)/http
ifndef SOAK_RESULTS
SOAK_RESULTS := profiling/results/reliability-soak-$(shell date +%Y%m%d-%H%M%S)
endif


.PHONY: profile-clean
profile-clean:
	rm -rf profiling/build
