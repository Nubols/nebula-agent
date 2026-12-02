# Optional builds use isolated objects and never overwrite ./nubols or obj/.
SIZE_FLAGS = -std=c++17 -Wall -Wextra -Werror -Iinclude -I$(OBJ_DIR)/generated -MMD -MP -Os -ffunction-sections -fdata-sections
SIZE_C_FLAGS = -Iinclude -MMD -MP -Os -ffunction-sections -fdata-sections
SLIM_CURL_JOBS ?= 2
SLIM_CURL_DEPENDENCY_PREFIX ?=

define SIZE_VARIANT
SIZE_$(1)_OBJS := $(patsubst src/%.cc,profiling/build/$(1)/%.o,$(NUBOLS_SRCS) $(SHARED_SRCS)) profiling/build/$(1)/linenoise.o
$$(SIZE_$(1)_OBJS): | $$(PROFILE_GENERATED_HEADERS)
profiling/build/$(1)/nubols: $$(SIZE_$(1)_OBJS)
	$$(CXX) $$(SIZE_FLAGS) $$(SIZE_$(1)_EXTRA) -Wl,--gc-sections -o $$@ $$^ $$(LIBS)
profiling/build/$(1)/%.o: src/%.cc
	@mkdir -p $$(dir $$@)
	$$(CXX) $$(SIZE_FLAGS) $$(SIZE_$(1)_EXTRA) -c $$< -o $$@
profiling/build/$(1)/%.o: src/%.c
	@mkdir -p $$(dir $$@)
	$$(CC) $$(SIZE_C_FLAGS) $$(SIZE_$(1)_EXTRA) -c $$< -o $$@
-include $$(SIZE_$(1)_OBJS:.o=.d)
endef
SIZE_size-lto_EXTRA = -flto=2
$(foreach variant,size size-lto,$(eval $(call SIZE_VARIANT,$(variant))))

profiling/build/slim/curl/.ready: profiling/build_slim_curl.py
	$(PROFILE_PYTHON) profiling/build_slim_curl.py --jobs $(SLIM_CURL_JOBS) $(if $(SLIM_CURL_DEPENDENCY_PREFIX),--dependency-prefix "$(SLIM_CURL_DEPENDENCY_PREFIX)")

# Reuse LTO objects: libcurl's stable C ABI permits the existing system headers.
# The private library travels with the binary; no global LD_LIBRARY_PATH needed.
profiling/build/slim/nubols: $(SIZE_size-lto_OBJS) profiling/build/slim/curl/.ready
	$(CXX) $(SIZE_FLAGS) $(SIZE_size-lto_EXTRA) -Wl,--gc-sections -o $@ $(SIZE_size-lto_OBJS) -Lprofiling/build/slim/curl/lib -Wl,-rpath,'$$ORIGIN/curl/lib' $(LIBS)

.PHONY: build-size build-size-lto build-slim profile-build-size profile-build-size-lto profile-build-slim profile-size-benchmark
build-size profile-build-size: profiling/build/size/nubols
build-size-lto profile-build-size-lto: profiling/build/size-lto/nubols
build-slim profile-build-slim: profiling/build/slim/nubols
profile-size-benchmark: nubols build-size build-size-lto build-slim
	$(PROFILE_PYTHON) profiling/size_benchmark.py --binary normal=./nubols --binary size=profiling/build/size/nubols --binary lto=profiling/build/size-lto/nubols --binary slim=profiling/build/slim/nubols $(PROFILE_ARGS)

profiling/build/curl-system-probe: profiling/curl_probe.cc
	@mkdir -p $(dir $@)
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Werror $< -o $@ -lcurl
profiling/build/slim/curl-probe: profiling/curl_probe.cc profiling/build/slim/curl/.ready
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Werror -Iprofiling/build/slim/curl/include $< -o $@ -Lprofiling/build/slim/curl/lib -Wl,-rpath,'$$ORIGIN/curl/lib' -lcurl
.PHONY: profile-curl-checks
profile-curl-checks: profiling/build/curl-system-probe profiling/build/slim/curl-probe
	$(PROFILE_PYTHON) profiling/curl_checks.py --probe profiling/build/curl-system-probe --probe profiling/build/slim/curl-probe
