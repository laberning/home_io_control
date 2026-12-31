# === Makefile for Home IO Control ===============================================
# Default goal: compile firmware for the default device (v2 / sx1276)
.DEFAULT_GOAL := compile


# === Recipe fragments (shared) ==========================================================
# Every slow target (unit-test-asan, the firmware-test compiles, the fuzz runs) starts its heavy command through
# scripts/slow-run.sh: one lock for the whole machine, so a second slow run (another terminal, checkout or project)
# waits for the first instead of running beside it. See the script.
SLOW_RUN := scripts/slow-run.sh

# $1 is the full config-file stem (e.g., heltec-wifi-lora-32-v2, t3s3-lr1121).
define compile_recipe
	@file="$1.yaml"; \
	echo "Compiling $$$$file"; \
	docker compose run --rm esphome compile "$$$$file"
endef

define upload_recipe
	@file="$1.yaml"; \
	echo "Uploading to $$$$file"; \
	docker compose run --rm esphome run "$$$$file"
endef

# `esphome run` (used by upload_recipe above) already does compile + upload + logs in
# one shot, so run-<suffix> is just a more honestly-named alias for upload-<suffix>.
define run_recipe
	@file="$1.yaml"; \
	echo "Compiling, uploading, and streaming logs for $$$$file"; \
	docker compose run --rm esphome run "$$$$file"
endef

define logs_recipe
	@file="$1.yaml"; \
	echo "Streaming logs from $$$$file"; \
	docker compose run --rm esphome logs "$$$$file"
endef

define clean_recipe
	@file="$1.yaml"; \
	echo "Cleaning build artifacts for $$$$file"; \
	docker compose run --rm esphome clean "$$$$file"
endef

# === Explicit device-variant targets (for tab completion & direct invocation) ===
# Each entry pairs a full config-file stem with the short target suffix used for
# compile-<suffix> / upload-<suffix> / etc. The Heltec entries keep the exact target
# names (compile-v2, ...) that existed before the T3-S3 board was added; only the
# recipe fragments above changed shape (full stem instead of a hardcoded prefix) to
# make room for stems that don't share the "heltec-wifi-lora-32-" prefix.
#
# `v4` is an alias for `v4-3` (Heltec V4.3); `v4-2` and `v4-3` name each revision unambiguously.
DEVICE_VARIANTS := heltec-wifi-lora-32-v2:v2 \
                    heltec-wifi-lora-32-v2-monitor:v2-monitor \
                    heltec-wifi-lora-32-v3:v3 \
                    heltec-wifi-lora-32-v3-monitor:v3-monitor \
                    heltec-wifi-lora-32-v4-2:v4-2 \
                    heltec-wifi-lora-32-v4-3:v4-3 \
                    heltec-wifi-lora-32-v4-3:v4 \
                    heltec-vision-master-e290:e290 \
                    heltec-rcc6-62:rcc6 \
                    heltec-wireless-tracker-v2:tracker-v2 \
                    t3s3-lr1121:t3 \
                    t3s3-lr1121-monitor:t3-monitor \
                    esp32c3-supermini-bridle:c3 \
                    esp32c3-supermini-bridle-868:c3-868 \
                    esp32c3-supermini-bridle-868-phantom:c3-868-phantom \
                    esp32c3-supermini-bridle-bench:c3-bench \
                    esp32c3-supermini-bridle-coex:c3-coex \
                    esp32c3-supermini-idle:c3-idle \
                    itsybitsy-esp32-bridle:itsy \
                    bench868-ref-v3:ref868-v3

variant_stem = $(word 1,$(subst :, ,$1))
variant_suffix = $(word 2,$(subst :, ,$1))

$(foreach v,$(DEVICE_VARIANTS),$(eval compile-$(call variant_suffix,$(v)): ; $(call compile_recipe,$(call variant_stem,$(v)))))
$(foreach v,$(DEVICE_VARIANTS),$(eval upload-$(call variant_suffix,$(v)): ; $(call upload_recipe,$(call variant_stem,$(v)))))
$(foreach v,$(DEVICE_VARIANTS),$(eval logs-$(call variant_suffix,$(v)): ; $(call logs_recipe,$(call variant_stem,$(v)))))
$(foreach v,$(DEVICE_VARIANTS),$(eval clean-$(call variant_suffix,$(v)): ; $(call clean_recipe,$(call variant_stem,$(v)))))
$(foreach v,$(DEVICE_VARIANTS),$(eval run-$(call variant_suffix,$(v)): ; $(call run_recipe,$(call variant_stem,$(v)))))

# === Convenience defaults (delegate to v2) ====================================
compile: compile-v2
upload: upload-v2
logs: logs-v2
clean: clean-v2
run: run-v2

# Remove generated docs (doxygen HTML, pre-processed markdown, downloaded tools)
clean-docs:
	rm -rf docs/doxygen/ build/docs/ build/doxygen-resources/


# === QA targets ================================================================

dashboard:
	docker compose up

# Formatting. CLANG_FORMAT picks the binary; CI pins clang-format-21 (the version an Ubuntu 26.04
# dev machine installs as plain `clang-format`), because versions disagree on comment alignment.
CLANG_FORMAT ?= clang-format

# The generated Bridle headers (scripts/bridle-update.sh) keep the formatting of their release: both
# targets leave them out.
format:
	@echo "Formatting C++ source files with clang-format..."
	find components tests -type f \( -name '*.cpp' -o -name '*.h' \) -not -name radio_bridle_protocol.h -not -path 'tests/bridle/*' \
		-exec $(CLANG_FORMAT) -i {} +

format-check:
	@echo "Checking C++ formatting with clang-format (--dry-run)..."
	find components tests -type f \( -name '*.cpp' -o -name '*.h' \) -not -name radio_bridle_protocol.h -not -path 'tests/bridle/*' \
		-exec $(CLANG_FORMAT) --dry-run --Werror {} +

# YAML linting (safe selection, excludes generated .esphome)
yamllint:
	@echo "Linting YAML configuration files..."
	yamllint config/tests/*.yaml config/boards/*.yaml config/examples/*.yaml config/*.yaml tests/corpus/captures/ tests/python/fixtures/ .github/workflows/*.yml .github/dependabot.yml

# Golden-frame corpus: schema + self-consistency validation of every capture YAML
# (CRC, CTRL0 length, duplicate ids), plus the ingest/build/validate tool self-tests and the
# bench scripts' unit tests (scripts/bench/).
# The generated C++ headers are used for unit-tests
corpus-validate: tools
	@echo "Validating golden-frame corpus captures..."
	@$(PY) scripts/corpus/validate.py
	@$(PY) scripts/corpus/tests/run_tests.py
	@$(PY) scripts/bench/ref868_test.py
	@$(PY) scripts/bench/io2g4_test.py
	@$(PY) scripts/bench/respond_report_test.py
	@python3 scripts/lr1121_firmware/tests/run_tests.py

# libFuzzer targets, seeded from the golden-frame corpus. Time-boxed background checks
# (FUZZ_TIME seconds, default 60), not part of `make check`/`make test`: fuzzing has no pass/fail
# gate the way a fixed test suite does. Each target keeps its own seed and working-corpus
# directories under build/fuzz/, so inputs of different shapes never mix.
#   fuzz-frame     frame parser + its pure decoders (proto_frame/codecs/private_registers/value_codecs/crypto and
#                  device_model/readings/dhw/types/heating_profiles/heating, all ESPHome-free; tests/include only
#                  supplies esp_random.h for proto_crypto.cpp).
#   fuzz-bridle-codec  Bridle framing, message decode, TLV and `ready` parsing (radio_bridle_codec.cpp);
#                  seeded from the Bridle release's vectors and the recorded sessions.
#   fuzz-io2g4-unwrap  2.4 GHz PSDU unwrap (radio_io2g4_phy.cpp), seeded from the io_2g4 captures.
#   fuzz-soft-phy  software-PHY RX decoder (radio_soft_phy.cpp): raw chip buffers through the
#                  length peek, UART probe and CRC recovery. radio_soft_phy.h reaches
#                  esphome/core/hal.h through radio_interface.h, which tests/include stubs.
# A new target is one FUZZ_RUN call: name, extract_fuzz_seeds.py flags, sources.
FUZZ_TIME ?= 60
FUZZ_CXX ?= clang++
FUZZ_CXXFLAGS := -std=c++20 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -g -O1 \
	-Icomponents/home_io_control -Itests/include -Itests/bridle -DIOHOME_BRIDLE -DIOHOME_HELD_LOG

# $(1) = binary/target name, $(2) = extract_fuzz_seeds.py flags, $(3) = seed dir name, $(4) = sources
define FUZZ_RUN
	@mkdir -p build/fuzz/$(3) build/fuzz/corpus_$(1)
	@$(PY) scripts/corpus/extract_fuzz_seeds.py $(2)
	$(FUZZ_CXX) $(FUZZ_CXXFLAGS) $(4) -o build/fuzz/$(1)
	$(SLOW_RUN) ./build/fuzz/$(1) -max_total_time=$(FUZZ_TIME) -print_final_stats=1 build/fuzz/corpus_$(1) build/fuzz/$(3)
endef

fuzz-frame: tools
	$(call FUZZ_RUN,fuzz_frame_parse,,seeds,\
		components/home_io_control/proto_frame.cpp components/home_io_control/proto_codecs.cpp \
		components/home_io_control/device_model.cpp components/home_io_control/device_readings.cpp components/home_io_control/device_dhw.cpp \
		components/home_io_control/device_types.cpp \
		components/home_io_control/device_heating_profiles.cpp components/home_io_control/device_heating.cpp \
		components/home_io_control/proto_private_registers.cpp components/home_io_control/proto_value_codecs.cpp \
		components/home_io_control/proto_crypto.cpp components/home_io_control/proto_constants.cpp \
		tests/fuzz/fuzz_frame_parse.cpp)

fuzz-bridle-codec: tools
	$(call FUZZ_RUN,fuzz_bridle_codec,--bridle,seeds_bridle,\
		components/home_io_control/radio_bridle_codec.cpp components/home_io_control/proto_frame.cpp \
		tests/fuzz/fuzz_bridle_codec.cpp)

fuzz-io2g4-unwrap: tools
	$(call FUZZ_RUN,fuzz_io2g4_unwrap,--io2g4,seeds_io2g4,\
		components/home_io_control/radio_io2g4_phy.cpp components/home_io_control/radio_bridle_codec.cpp \
		components/home_io_control/proto_frame.cpp tests/fuzz/fuzz_io2g4_unwrap.cpp)

fuzz-soft-phy: tools
	$(call FUZZ_RUN,fuzz_soft_phy_rx,--soft-phy,seeds_soft_phy,\
		components/home_io_control/radio_soft_phy.cpp components/home_io_control/proto_frame.cpp \
		tests/fuzz/fuzz_soft_phy_rx.cpp)

# Static analysis (local clang-tidy after building inside Docker)
# The second pass analyzes, in a build with the frame log on, only the translation units that name the frame-log
# or held-log switch or include a header that does (CLANG_TIDY_ONLY_FILES_WITH); the first build has the
# switch off, so without it the code under IOHOME_FRAME_LOG is never analyzed.
CLANG_TIDY_FRAME_LOG_CONFIG := config/tests/test-esp32-sx1262-fem.yaml
# The third pass analyzes the co-processor sources (IOHOME_BRIDLE) and the co-processor firmware update
# (IOHOME_COPROCESSOR_FIRMWARE_UPDATE) in a co-processor build that carries an image and has the frame log on, so the
# trace's frame-log code and the update's controller and entities are analyzed with them.
CLANG_TIDY_BRIDLE_CONFIG := config/tests/test-esp32-bridle-update.yaml
# CI runs the default pass in two shards and the two switch passes in a job of their own (the `tidy` matrix in
# ci.yml): every pass needs a firmware build for its compile database, so each job builds only what it analyzes.
# One after the other, also under -j: the passes write the same compile database.
clang-tidy:
	@$(MAKE) --no-print-directory clang-tidy-default
	@$(MAKE) --no-print-directory clang-tidy-switches

clang-tidy-default:
	@echo "Running clang-tidy..."
	@scripts/run-clang-tidy.sh

clang-tidy-switches:
	@echo "Running clang-tidy on a frame-log build..."
	@CLANG_TIDY_ONLY_FILES_WITH='IOHOME_FRAME_LOG|IOHOME_HELD_LOG' scripts/run-clang-tidy.sh $(CLANG_TIDY_FRAME_LOG_CONFIG)
	@echo "Running clang-tidy on the Bridle sources in a frame-log build..."
	@CLANG_TIDY_ONLY_FILES_WITH='IOHOME_BRIDLE|IOHOME_COPROCESSOR_FIRMWARE_UPDATE' scripts/run-clang-tidy.sh $(CLANG_TIDY_BRIDLE_CONFIG)

# Cross-language check: tuning parameter names must match between tuning.py and the C++ registry
tuning-sync:
	@echo "Checking tuning parameter sync (tuning.py <-> tuning_registry.cpp)..."
	@python3 scripts/check-tuning-sync.py

# Backstop scan for accidentally-committed, byte-exact key-transfer/challenge-response frames in
# tracked prose/doc-shaped and source files (*.md/*.txt/*.yaml/*.yml/*.cpp/*.h/*.hpp outside
# tests/corpus/captures/, which has its own stronger crypto-verifying gate above), plus a check
# that no *_key value from a local config/secrets.yaml (if one exists) leaks verbatim into any
# tracked file. See scripts/check-key-material.py's module docstring for both algorithms.
key-material-scan:
	@echo "Scanning for accidentally-committed key material..."
	@python3 scripts/check-key-material.py
	@python3 scripts/check_key_material_test.py

# Cross-language check: this component's hand-built ready-to-paste YAML emitters
# (build_oneway_adoption_report(), build_key_extraction_report(), build_device_yaml_snippet()) must
# emit keys that exist in their real ESPHome schemas -- see scripts/check-yaml-emitters.py. Also checks that the
# files generated from the table of optional keys (the header the suggested YAML reads, the record of what each kind
# is offered) are what the table says -- see scripts/generate-optional-keys.py.
yaml-emitter-sync:
	@python3 scripts/check-yaml-emitters.py
	@python3 scripts/generate-optional-keys.py --check

# Rewrite the files generated from the table of optional keys (components/home_io_control/optional_keys.py).
optional-keys-gen:
	@python3 scripts/generate-optional-keys.py

# Host-stub drift check: the ESPHome API the component uses, as declared by the stubs in
# tests/include/esphome, must match the real headers of the pinned ESPHome image (ADR 0014) --
# see scripts/check-stub-sync.py. Runs in the container, where `import esphome` finds them.
stub-sync:
	@echo "Checking host stubs against the ESPHome headers..."
	@docker compose run --rm -v "$(CURDIR):/repo:ro" -w /repo -e PYTHONDONTWRITEBYTECODE=1 \
		--entrypoint python3 esphome scripts/check-stub-sync.py

# Layering check: include direction between the component's layers (collaborators and entities
# never include hub_internal.h; only listed files reach hub_core.h; protocol and radio files include
# only their own layer) -- see scripts/check-include-graph.py. Also runs the tests of the symbol-level check
# (scripts/check-wire-symbols.py), which itself needs built objects and runs at the end of unit-test.
include-graph:
	@echo "Checking include-graph layering..."
	@python3 scripts/check-include-graph.py
	@python3 scripts/check_include_graph_test.py
	@python3 scripts/check_wire_symbols_test.py

# Cross-source check: board pinouts documented in the published Markdown (README.md and docs/**)
# must match the single source of truth in config/boards/*.yaml -- see scripts/check-board-pinouts.py.
board-pinout-sync:
	@echo "Checking board pinout sync (docs <-> config/boards/)..."
	@python3 scripts/check_board_pinouts_test.py
	@python3 scripts/check-board-pinouts.py

# Detects (and reports) config/tests/.esphome/build/<env>/ dirs with a stale or
# half-regenerated object cache; see scripts/check-build-cache.py. Wired automatically
# (with --clean) into firmware-test and run-clang-tidy.sh, so this is mainly for manual
# inspection.
check-build-cache:
	@python3 scripts/check-build-cache.py

# Cross-file check: every relative markdown link across tracked docs must resolve.
docs-link-check:
	@echo "Checking documentation cross-links and staging invariants..."
	@python3 scripts/check-docs-links.py
	@python3 scripts/check_docs_links_test.py

# Cross-file check: every corpus capture id cited in a tracked file names a capture that exists.
corpus-citation-check:
	@echo "Checking corpus capture citations..."
	@python3 scripts/check-corpus-citations.py
	@python3 scripts/check_corpus_citations_test.py

# Prose gate for the two writing rules a link checker cannot see: naming a local-only
# path as the source of a fact, narrating this repo's own history, and a paragraph of the
# architecture map over 120 words. It also holds the fixed spellings of the names the
# user docs use often (docs/contributing.md, "Terms").
# See scripts/check-docs-prose.py and scripts/check-docs-terms.py.
docs-prose-check:
	@echo "Checking documentation prose (provenance, history, architecture page length, terms)..."
	@python3 scripts/check-docs-prose.py
	@python3 scripts/check_docs_prose_test.py
	@python3 scripts/check-docs-terms.py
	@python3 scripts/check_docs_terms_test.py

# No tracked file may name a local-only path: a reader cannot open it.
# Covers every tracked text file, not only the published docs.
# See scripts/check-private-paths.py.
private-path-check:
	@echo "Checking tracked files for local-only paths..."
	@python3 scripts/check-private-paths.py
	@python3 scripts/check_private_paths_test.py

# The machine-wide lock of the slow targets: its script against throwaway lock files. See scripts/slow-run.sh.
slow-run-check:
	@echo "Checking the slow-run lock..."
	@python3 scripts/slow_run_test.py

# The host test binary's link stamp: what make rebuilds when a test file is added or deleted. See
# scripts/makefile_link_stamp_test.py.
makefile-link-check:
	@echo "Checking that the host test binary follows its object list..."
	@python3 scripts/makefile_link_stamp_test.py

# Every sub-target of lint has a CI job that runs it. See scripts/check-lint-ci-jobs.py.
lint-ci-check:
	@echo "Checking that CI runs every lint sub-target..."
	@python3 scripts/check_lint_ci_jobs_test.py
	@python3 scripts/check-lint-ci-jobs.py

# Wipes config/tests/.esphome/build/<env>/ for every config/tests/test-*.yaml config (the ones
# make clang-tidy / firmware-test / check build against), plus config/tests/.esphome/storage/
# (per-config validated-YAML cache, keyed by config filename rather than device_name, so it's
# wiped in one shot instead of per-env). Uses Docker rather than a host-side rm — these paths are
# root-owned (created by a previous Docker run), so a plain `rm` on the host fails with Permission
# denied. This is the manual full-wipe hammer; scripts/check-build-cache.py now detects and
# auto-cleans the targeted per-env staleness case automatically (see check-build-cache above), so
# reach for this instead when you want a clean slate (e.g. storage/ permission issues, or a hunch
# the automated check missed something).
clean-test-cache:
	@echo "Cleaning test build caches in config/tests/.esphome/build/"
	@for cfg in config/tests/test-*.yaml; do \
	  name=$$(grep 'device_name:' "$$cfg" | head -1 | cut -d: -f2- | sed "s/['\"]//g" | xargs); \
	  if [ -z "$$name" ]; then echo "ERROR: Could not extract device_name from $$cfg"; exit 1; fi; \
	  echo "=== Cleaning config/tests/.esphome/build/$$name ==="; \
	  docker compose run --rm --entrypoint sh esphome -c "rm -rf /config/tests/.esphome/build/$$name" || exit 1; \
	done
	@echo "Cleaning config/tests/.esphome/storage/"
	@docker compose run --rm --entrypoint sh esphome -c "rm -rf /config/tests/.esphome/storage" || exit 1

# Compilation tests for all platform configs.
# test-esp32-lr1121-fwupdate.yaml is excluded here and built by firmware-test-fwupdate instead:
# it is the only config that downloads firmware images at build time, so keeping it out of this
# loop keeps `make check` runnable without network access.
#
# CI splits the compile across four parallel jobs (the `test-compile` matrix in ci.yml), one per
# group below. The groups are balanced by the compile time each config takes in the CI job log;
# a new config joins the group that finishes sooner. The first config of a chip and framework in a job
# is the slow one (toolchain install, cold compiler cache), so the ESP32-S3 configs share a group; the
# ESP32 ones are too many for one. The two FEM configs share a group so the second compiles warm.
# Every other config/tests/test-*.yaml must be in exactly one group — firmware-test-groups-check fails
# otherwise, so a new config can never silently drop out of CI.
FIRMWARE_TEST_GROUP_1 := test-esp32-arduino.yaml test-esp32-esp-idf-tuning.yaml test-esp32c6-sx1262.yaml
FIRMWARE_TEST_GROUP_2 := test-esp32-bridle.yaml test-esp32-bridle-868.yaml test-esp32-esp-idf.yaml test-esp32-mqtt.yaml
FIRMWARE_TEST_GROUP_3 := test-esp32-lr1121.yaml test-esp32-sx1262-fem-xy16p35.yaml test-esp32-sx1262-fem.yaml test-esp32-sx1276-software.yaml
FIRMWARE_TEST_GROUP_4 := test-esp32c3-bridle-supermini.yaml test-esp32-itsybitsy-bridle.yaml test-esp32-mqtt-no-api.yaml test-esp32-bridle-update.yaml
FIRMWARE_TEST_GROUPS := $(FIRMWARE_TEST_GROUP_1) $(FIRMWARE_TEST_GROUP_2) $(FIRMWARE_TEST_GROUP_3) $(FIRMWARE_TEST_GROUP_4)
FIRMWARE_TEST_EXCLUDED := test-esp32-lr1121-fwupdate.yaml

# Configs compiled by firmware-test; override to compile a subset, e.g.
# `make firmware-test FIRMWARE_TEST_CONFIGS="$(FIRMWARE_TEST_GROUP_1)"`.
FIRMWARE_TEST_CONFIGS ?= $(FIRMWARE_TEST_GROUPS)

firmware-test: firmware-test-groups-check
	@$(SLOW_RUN) $(MAKE) --no-print-directory firmware-test-run FIRMWARE_TEST_CONFIGS="$(FIRMWARE_TEST_CONFIGS)"

# The compiles of firmware-test, which holds the slow-run lock around them.
firmware-test-run:
	@python3 scripts/check-build-cache.py --clean
	@echo "Compiling test configurations in config/tests/"
	@for name in $(FIRMWARE_TEST_CONFIGS); do \
	  echo "=== Compiling $$name ==="; \
	  docker compose run --rm esphome compile "/config/tests/$$name" || exit 1; \
	done

firmware-test-group-1 firmware-test-group-2 firmware-test-group-3 firmware-test-group-4: firmware-test-group-%:
	@$(MAKE) --no-print-directory firmware-test FIRMWARE_TEST_CONFIGS="$(FIRMWARE_TEST_GROUP_$*)"

# Every config/tests/test-*.yaml must appear exactly once across the groups + exclusion list.
firmware-test-groups-check:
	@status=0; \
	listed=" $(FIRMWARE_TEST_GROUPS) $(FIRMWARE_TEST_EXCLUDED) "; \
	for cfg in config/tests/test-*.yaml; do \
	  name=$$(basename "$$cfg"); \
	  count=$$(printf '%s\n' $$listed | grep -cx "$$name"); \
	  if [ "$$count" -ne 1 ]; then \
	    echo "ERROR: $$name appears $$count times in FIRMWARE_TEST_GROUP_*/EXCLUDED (Makefile); expected exactly 1"; \
	    status=1; \
	  fi; \
	done; \
	for name in $$listed; do \
	  if [ ! -f "config/tests/$$name" ]; then \
	    echo "ERROR: $$name is listed in a FIRMWARE_TEST_* group (Makefile) but config/tests/$$name does not exist"; \
	    status=1; \
	  fi; \
	done; \
	exit $$status

# Compile test against the oldest ESPHome the component supports (ADR 0134), read from
# MIN_ESPHOME_VERSION in hub_names.py so the version lives in one place. Runs on a copy of the test
# configs in build/esphome-minimum/, with its own PlatformIO cache, so the main build cache keeps
# the pinned version's toolchain. The copy drops the keys the test configs use that the minimum
# ESPHome does not know yet: `relation:` on a sub-device and `merge_warnings:` (both newer than
# the minimum, neither changes what the component compiles). One config: it covers every platform.
ESPHOME_MIN_VERSION := $(shell sed -n 's/^MIN_ESPHOME_VERSION = (\([0-9]*\), \([0-9]*\), \([0-9]*\))$$/\1.\2.\3/p' components/home_io_control/hub_names.py)
ESPHOME_MIN_DIR := build/esphome-minimum
ESPHOME_MIN_CONFIG := test-esp32-esp-idf.yaml

firmware-test-minimum:
	@test -n "$(ESPHOME_MIN_VERSION)" || { echo "ERROR: MIN_ESPHOME_VERSION not found in hub_names.py"; exit 1; }
	@echo "Compiling config/tests/$(ESPHOME_MIN_CONFIG) against ESPHome $(ESPHOME_MIN_VERSION)"
	@mkdir -p $(ESPHOME_MIN_DIR)/tests $(ESPHOME_MIN_DIR)/examples
	@cp config/tests/*.yaml $(ESPHOME_MIN_DIR)/tests/
	@cp config/examples/*.yaml $(ESPHOME_MIN_DIR)/examples/  # the MQTT configs include ../examples/mqtt-actions.yaml
	@sed -i -E '/^[[:space:]]*(relation|merge_warnings):/d' $(ESPHOME_MIN_DIR)/tests/*.yaml
	@$(SLOW_RUN) docker run --rm -v "$(CURDIR)/$(ESPHOME_MIN_DIR):/config" -v "$(CURDIR)/components:/config/components" \
		-e PLATFORMIO_CORE_DIR=/config/.pio ghcr.io/esphome/esphome:$(ESPHOME_MIN_VERSION) \
		compile "/config/tests/$(ESPHOME_MIN_CONFIG)"

# Compile test for the LR1121 firmware-update + bootloader-rewrite features. Separate from
# firmware-test because it fetches two images from GitHub. Without it, IOHOME_LR1121_FIRMWARE_UPDATE
# and IOHOME_LR1121_BOOTLOADER_UPDATE are only ever compiled by the x86-64 host unit-test build --
# a different compiler with different type widths from the Xtensa target (this repo has already
# been bitten once by uint32_t being `long` there).
firmware-test-fwupdate:
	@echo "=== Compiling test-esp32-lr1121-fwupdate.yaml (downloads firmware images) ==="
	@$(SLOW_RUN) docker compose run --rm esphome compile "/config/tests/test-esp32-lr1121-fwupdate.yaml"

# === Unit test configuration ===================================================

# All component source files needed for tests (protocol + platform + hub + radio drivers)
COMPONENT_SRCS := $(wildcard components/home_io_control/*.cpp)

# Test stubs (only global symbols — App, global_preferences, fnv1_hash) plus per-test isolation:
# test_isolation.cpp resets test_scheduler's pending-timer registry and enforces the ManualClock
# RAII rule between tests.
STUB_SRCS := tests/stubs/stubs.cpp tests/support/test_isolation.cpp tests/support/fake_coprocessor.cpp

# All test files (*_test.cpp), one directory per layer under tests/ (proto/, radio/, hub/, platform/,
# oneway/, tuning/, corpus/, sync/, harness/). tests/fuzz/ holds libFuzzer targets, built separately.
TEST_SRCS := $(sort $(shell find tests -name '*_test.cpp' -not -path 'tests/fuzz/*' -not -path 'tests/fullstack/*' -not -path 'tests/noapi/*'))

# The tests that need a build without the native API (tests/noapi/) run in their own binary (unit-test-noapi).
NOAPI_TEST_SRCS := $(sort $(wildcard tests/noapi/*_test.cpp))

# The full-stack suite (tests/fullstack/) needs a simulator and is built and run by `make fullstack` on its own,
# never into the unit-test binary.
FULLSTACK_SRCS := $(sort $(wildcard tests/fullstack/*.cpp)) tests/support/io_blind_emulator.cpp tests/support/sim_coprocessor.cpp

# Include paths (build/corpus holds the generated golden-frame corpus header — see corpus-gen below).
# -Itests comes last: test files name shared harness headers relative to tests/ ("stubs/…",
# "support/…") from whichever layer directory they live in; component headers still win.
INCLUDES := -Icomponents/home_io_control \
            -Itests/include \
            -Itests/support \
            -Ibuild/corpus \
            -Ibuild/bridle \
            -Itests/bridle \
            -Itests

# Mirror the ESPHome API defines (API_DEFINES): USE_API is what the api component defines when `api:` is configured and
# the other three are what the hub's code generation adds next to it (__init__.py).
# Without these, host builds silently compile native_api_link.cpp to its empty form and
# the action and event tests only exercise a reduced slice of the feature. The noapi variant below
# builds the component without them.
# IOHOME_LR1121_FIRMWARE_UPDATE is normally only set when a YAML config has a
# lr1121_firmware_update: block, but host tests need it unconditionally: without it,
# COMPONENT_SRCS's wildcard picks up radio_lr1121_firmware_updater.cpp and lr1121_firmware_update_controller.cpp
# and compiles each to an empty TU, so their tests would have nothing to link against.
# IOHOME_LR1121_BOOTLOADER_UPDATE is the same story one level down: normally only set when a
# `bootloader:` sub-block is configured, but the 0x81xx primitives and the three-stage
# orchestration it gates need to be always-on for their host tests to have anything to link.
# IOHOME_BRIDLE compiles the Bridle radio sources (a firmware configuration with `radio_type: bridle` sets it). The
# Bridle driver writes its trace through the held log, so IOHOME_HELD_LOG comes with it (log_frame.h), and the hold
# takes HOST_HELD_LOG_LINES, the lines of a co-processor build: 36 without the frame log (bridle_held_log_lines() in
# hub_validators.py; radio_bridle_trace.cpp fails to compile on another number). The frame log stays off, as in an SPI
# build; the framelog variant (unit-test-framelog) runs the tests that need it.
# USE_WIFI is what ESPHome defines in a build with the wifi component: the hub reads its Wi-Fi channel behind it
# (tests/include/esphome/components/wifi/wifi_component.h is the stub). USE_TEXT is what ESPHome defines when the
# `text` component is loaded, which a water heater with `heating_slots:` does (tests/include/esphome/components/text).
HOST_HELD_LOG_LINES ?= 36
API_DEFINES := -DUSE_API \
			 -DUSE_API_USER_DEFINED_ACTIONS \
			 -DUSE_API_CUSTOM_SERVICES \
			 -DUSE_API_HOMEASSISTANT_SERVICES
UNIT_TEST_DEFINES := $(API_DEFINES) \
			 -DIOHOME_LR1121_FIRMWARE_UPDATE \
			 -DIOHOME_LR1121_BOOTLOADER_UPDATE \
			 -DIOHOME_BRIDLE \
			 -DIOHOME_COPROCESSOR_FIRMWARE_UPDATE \
			 -DIOHOME_HELD_LOG \
			 -DIOHOME_HELD_LOG_LINES=$(HOST_HELD_LOG_LINES) \
			 -DUSE_WIFI \
			 -DUSE_TEXT

# Bridle: the generated headers of one Bridle release are committed (components/home_io_control/radio_bridle_protocol.h,
# tests/bridle/) and named by BRIDLE_VERSION; scripts/bridle-update.sh is the only thing that writes them. The Python
# tools (session linter, header generator for the recorded sessions) come from the release's wheel, pinned in
# scripts/requirements-dev.txt, into a venv under build/tools/. For a local Bridle build,
# BRIDLE_WHEEL=<wheel from the Bridle checkout's `make release`> installs the same file (its hash must
# equal BRIDLE_VERSION's); without it, the sibling checkout's ../bridle/dist/ is used when its wheel is that file.
TOOLS_VENV := build/tools/venv
BRIDLE_TOOLS_BIN := $(TOOLS_VENV)/bin
PY := $(BRIDLE_TOOLS_BIN)/python
BRIDLE_WHEEL ?=

$(TOOLS_VENV)/.stamp: scripts/requirements-dev.txt BRIDLE_VERSION
	@python3 -m venv --clear $(TOOLS_VENV)
	@want=$$(sed -n 's/^wheel_sha256=//p' BRIDLE_VERSION); wheel="$(BRIDLE_WHEEL)"; \
	if [ -n "$$wheel" ]; then \
	  [ "$$(sha256sum "$$wheel" | cut -d' ' -f1)" = "$$want" ] || { echo "BRIDLE_WHEEL is not the wheel BRIDLE_VERSION names"; exit 1; }; \
	else \
	  for c in ../bridle/dist/bridle_protocol-*.whl; do \
	    [ -f "$$c" ] && [ "$$(sha256sum "$$c" | cut -d' ' -f1)" = "$$want" ] && wheel="$$c"; \
	  done; \
	fi; \
	if [ -n "$$wheel" ]; then \
	  grep -v '^bridle-protocol @' scripts/requirements-dev.txt | $(TOOLS_VENV)/bin/pip install -q -r /dev/stdin "$$wheel"; \
	else $(TOOLS_VENV)/bin/pip install -q -r scripts/requirements-dev.txt \
	  || { echo "could not fetch the pinned wheel; pass BRIDLE_WHEEL=<wheel> to install a local Bridle build"; exit 1; }; fi
	@touch $@

tools: $(TOOLS_VENV)/.stamp

# The committed headers and the wheel pin are the ones BRIDLE_VERSION names (no network).
bridle-check:
	@scripts/bridle-update.sh --check

# The recorded sessions the playback tests replay (tests/corpus/sessions/), rendered into this repository's own
# namespace.
BRIDLE_GEN_DIR := build/bridle
BRIDLE_SESSION_FILES := $(sort $(wildcard tests/corpus/sessions/*.yaml))

$(BRIDLE_GEN_DIR)/sessions_generated.h: $(TOOLS_VENV)/.stamp $(BRIDLE_SESSION_FILES)
	@mkdir -p $(BRIDLE_GEN_DIR)
	@$(BRIDLE_TOOLS_BIN)/bridle-session gen-cpp $@ --namespace esphome::home_io_control::bridle $(BRIDLE_SESSION_FILES)

bridle-gen: $(BRIDLE_GEN_DIR)/sessions_generated.h

# The session linter (Bridle specification section 12.1) over the recorded session fixtures.
bridle-session-check: tools
	@echo "Linting the Bridle session fixtures..."
	@$(BRIDLE_TOOLS_BIN)/bridle-session validate tests/corpus/sessions/*.yaml
	@for f in tests/corpus/sessions/*.yaml; do $(BRIDLE_TOOLS_BIN)/bridle-session check "$$f" || exit 1; done

# Regenerates build/corpus/corpus_generated.h from tests/corpus/captures/**/*.yaml.
# see tests/corpus/README.md.
corpus-gen:
	@mkdir -p build
	@python3 scripts/corpus/build.py

# --- Host unit-test build (incremental; objects mirror source paths) ---
# HOST_VARIANT selects the object/binary tree; "asan" adds sanitizer flags (see unit-test-asan), "framelog" the frame
# log, also sanitized (see unit-test-framelog), "noapi" the build without the native API (see unit-test-noapi).
HOST_VARIANT ?= default
HOST_BUILD_DIR := build/host/$(HOST_VARIANT)
HOST_OBJ_DIR := $(HOST_BUILD_DIR)/obj
HOST_EXTRA_FLAGS ?=
# Extra flags for the component's own sources, not the tests.
HOST_COMPONENT_FLAGS ?=
# -Wno-unused-variable / -Wno-unused-but-set-variable are deliberately ABSENT here — do not
# re-add them. tests/include/esphome/core/log.h's ESP_LOG* stubs name their arguments in a
# dead branch, so values only computed for logging still read as "used" on host. If a wave of
# unused-variable warnings ever reappears, that stub was broken — fix it there, not here.
# -Wno-unused-parameter stays: callback signatures conforming to an interface genuinely have
# unused parameters. -Wno-reorder stays: member-init-order patterns here rely on it.
# -std=c++20 matches the device build (ESP-IDF compiles this component as gnu++20), so the host
# tests exercise the sources under the same language rules the firmware does. They were on c++17,
# which meant C++20 library calls the device build accepts -- and that clang-tidy's device-side
# analysis actively recommends, e.g. modernize-use-starts-ends-with -- would not compile here.
# -Werror: every host warning fails the build, so warnings cannot pile up between clang-tidy runs.
# Safe because every CI job is pinned to ubuntu-26.04, the release the local dev toolchain runs, so CI
# and local builds use the same distribution g++ (the CodeQL build, host-component-objs, too); a warning
# that appears only in CI means that pin drifted. It also makes -Wswitch hard: several
# switches over DeviceType / capability-class enums deliberately omit a default: label so an
# unhandled new enumerator is caught at build time rather than silently mapping to UNKNOWN, and the
# reverse cross-language sync tests (device_type_sync_test.cpp) rely on every enumerator being
# reachable through a named case.
HOST_CXXFLAGS := -std=c++20 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-reorder -DIRAM_ATTR= \
                 $(UNIT_TEST_DEFINES) $(INCLUDES) $(HOST_EXTRA_FLAGS)

HOST_SRCS := $(COMPONENT_SRCS) $(STUB_SRCS) $(TEST_SRCS)
HOST_OBJS := $(patsubst %.cpp,$(HOST_OBJ_DIR)/%.o,$(HOST_SRCS))
HOST_DEPS := $(HOST_OBJS:.o=.d)
HOST_TEST_BIN := $(HOST_BUILD_DIR)/test_home_io_control
# A stamp is a file that holds a list and is rewritten only when the list changes, so what depends on it is remade when
# the list changes and only then. Make alone compares times: a changed flag makes no object newer, and a source or test
# file that leaves a binary's object list (deleted, renamed) makes nothing newer than the binary, so the old binary,
# which still holds the removed tests, would run again. Each stamp names its list in a target-specific STAMP_LIST; this
# one rule writes every stamp. Two per variant:
# - the compile flags: every object depends on it, so a changed flag (another HOST_HELD_LOG_LINES, say) rebuilds the
#   whole tree instead of linking objects built with different values;
# - the objects the test binary links: the binary depends on it, so a changed list relinks it.
%.stamp: FORCE
	@mkdir -p $(dir $@)
	@echo '$(STAMP_LIST)' | cmp -s - $@ || echo '$(STAMP_LIST)' > $@

HOST_FLAGS_STAMP := $(HOST_BUILD_DIR)/cxxflags.stamp
HOST_LINK_STAMP := $(HOST_TEST_BIN).objs.stamp
$(HOST_FLAGS_STAMP): STAMP_LIST := $(HOST_CXXFLAGS) $(HOST_COMPONENT_FLAGS)
$(HOST_LINK_STAMP): STAMP_LIST := $(HOST_OBJS)

$(HOST_OBJ_DIR)/%.o: %.cpp $(HOST_FLAGS_STAMP)
	@mkdir -p $(dir $@)
	g++ $(HOST_CXXFLAGS) $(if $(filter components/%,$<),$(HOST_COMPONENT_FLAGS)) -MMD -MP -c $< -o $@

$(HOST_TEST_BIN): $(HOST_OBJS) $(HOST_LINK_STAMP)
	g++ $(HOST_CXXFLAGS) $(HOST_OBJS) -lgtest -lgtest_main -pthread -o $@

-include $(HOST_DEPS)

FORCE:

# Builds $(HOST_TEST_BIN) for the current HOST_VARIANT and runs it. Shared by every variant
# (invoked as a sub-make with HOST_VARIANT/HOST_EXTRA_FLAGS overridden on the
# command line, which is what makes $(HOST_TEST_BIN) resolve to the right variant tree below).
# The default variant also collects the Bridle traces its stand-ins write (bridle-trace-check lints
# them); the other variants write none.
BRIDLE_TRACE_DIR := $(CURDIR)/build/bridle/traces

host-run: $(HOST_TEST_BIN)
	@echo "Running tests ($(HOST_VARIANT))..."
	@if [ "$(HOST_VARIANT)" = default ]; then rm -rf $(BRIDLE_TRACE_DIR); fi
	@$(if $(filter default,$(HOST_VARIANT)),HIOC_BRIDLE_TRACE_DIR=$(BRIDLE_TRACE_DIR)) UBSAN_OPTIONS=print_stacktrace=1 \
		LSAN_OPTIONS=suppressions=$(CURDIR)/tests/asan/lsan.supp \
		./$(HOST_TEST_BIN)

# Regenerates the session fixtures from the host tests that record them; see the script's docstring
# for when to, and review the diff before committing.
bridle-sessions-regen: unit-test tools
	@$(PY) scripts/regen-bridle-sessions.py

# The session linter (Bridle specification section 12.1) over every trace the default unit-test run wrote:
# a driver that breaks a rule of the spec fails here even when its C++ test passed.
bridle-trace-check: unit-test tools
	@echo "Linting the Bridle traces of the unit tests..."
	@n=0; for f in $(BRIDLE_TRACE_DIR)/*.log; do \
	  [ -e "$$f" ] || { echo "no traces in $(BRIDLE_TRACE_DIR)"; exit 1; }; \
	  $(BRIDLE_TOOLS_BIN)/bridle-session check "$$f" || { echo "^ $$f"; exit 1; }; n=$$((n+1)); \
	done; echo "bridle-trace-check: OK ($$n traces)"

# Symbol-level layering check on the objects of the default host build: no proto_* or radio_* object uses a symbol that
# a device_* object defines out of line (ADR 0158) -- see scripts/check-wire-symbols.py for what it cannot see. Needs
# the built objects, so it ends unit-test instead of running in lint; its own tests run in include-graph.
wire-symbol-check:
	@python3 scripts/check-wire-symbols.py $(HOST_OBJ_DIR)/components/home_io_control

# Public entry point: corpus-gen runs first (ordering!), then a parallel sub-make builds/links.
# Parallelism is scoped to this sub-make (not a global -j) so the docker/esphome targets in
# this Makefile stay serial. A change to HOST_CXXFLAGS rebuilds the variant's objects (HOST_FLAGS_STAMP).
# Three binaries run: the default one (whole suite), the frame-log one (the tests that name IOHOME_FRAME_LOG, under the
# sanitizers; unit-test-framelog below runs it alone) and the no-API one.
unit-test: corpus-gen bridle-gen
	@echo "Building Google Test unit tests for home_io_control (host-only)..."
	@$(MAKE) --no-print-directory -j$(shell nproc) host-run
	@$(MAKE) --no-print-directory -j$(shell nproc) $(FRAME_LOG_VARIANT) host-run
	@$(MAKE) --no-print-directory -j$(shell nproc) $(NOAPI_VARIANT) host-run
	@$(MAKE) --no-print-directory wire-symbol-check

# ASan/UBSan variant: same sources and rules as unit-test, built into a fully separate object
# tree (build/host/asan/) so the two variants never poison each other. Uninstrumented system
# libgtest is fine to link against — ASan intercepts allocation globally.
# The component is built with -O1, so GCC's flow-based warnings (with -Werror) see the shipped code; the tests are not
# optimized, which takes a third to a half less time to compile and runs as fast. -g1 keeps file and line in the
# reports.
ASAN_HOST_FLAGS := -fsanitize=address,undefined -fno-sanitize-recover=all -g1 -fno-omit-frame-pointer
ASAN_COMPONENT_FLAGS := -O1

unit-test-asan: corpus-gen bridle-gen
	@echo "Building Google Test unit tests for home_io_control (ASan/UBSan)..."
	@$(SLOW_RUN) $(MAKE) --no-print-directory -j$(shell nproc) \
		HOST_VARIANT=asan HOST_EXTRA_FLAGS="$(ASAN_HOST_FLAGS)" HOST_COMPONENT_FLAGS="$(ASAN_COMPONENT_FLAGS)" host-run

# Frame-log variant: a co-processor build with `-DIOHOME_FRAME_LOG`, whose hold also takes the frame log's own lines
# (48). Built into its own object tree (build/host/framelog/) from the component and the tests that name the switch, so
# the code that only exists with the frame log on runs under the same sanitizer flags as unit-test-asan. A test joins by
# naming IOHOME_FRAME_LOG (an `#ifdef` block with its expectations); there is no list to keep. A file that joins runs
# whole in this binary. The default variant keeps the frame log off, as an SPI build has it.
FRAME_LOG_TEST_SRCS := $(shell grep -l IOHOME_FRAME_LOG $(TEST_SRCS))
FRAME_LOG_VARIANT := HOST_VARIANT=framelog HOST_HELD_LOG_LINES=48 \
		     HOST_EXTRA_FLAGS="-DIOHOME_FRAME_LOG $(ASAN_HOST_FLAGS)" HOST_COMPONENT_FLAGS="$(ASAN_COMPONENT_FLAGS)" \
		     HOST_SRCS="$(COMPONENT_SRCS) $(STUB_SRCS) $(FRAME_LOG_TEST_SRCS)"

# No-API variant: the whole component built without the native API (USE_API and its three companions undefined, as in a
# configuration without `api:`), with the tests that cover what the link then does. The default variant has the API
# defined, so only this binary shows that the hub and the management operations build without it and that
# native_api_link.cpp compiles to its empty form.
NOAPI_VARIANT := HOST_VARIANT=noapi API_DEFINES= HOST_SRCS="$(COMPONENT_SRCS) $(STUB_SRCS) $(NOAPI_TEST_SRCS)"

unit-test-noapi: corpus-gen bridle-gen
	@echo "Building Google Test unit tests for home_io_control (without the native API)..."
	@$(MAKE) --no-print-directory -j$(shell nproc) $(NOAPI_VARIANT) host-run

unit-test-framelog: corpus-gen bridle-gen
	@echo "Building Google Test unit tests for home_io_control (frame log)..."
	@$(MAKE) --no-print-directory -j$(shell nproc) $(FRAME_LOG_VARIANT) host-run

# CodeQL's build (.github/workflows/codeql.yml): the component's translation units only, compiled in
# parallel with the unit-test flags and not linked. CodeQL analyses what it sees compiled, so leaving out
# the test sources and gtest keeps the scan on the shipped code and its run short.
host-component-objs:
	@$(MAKE) --no-print-directory -j$(shell nproc) $(patsubst %.cpp,$(HOST_OBJ_DIR)/%.o,$(COMPONENT_SRCS))

# === Full-stack tests ===========================================================
# The hub's exchange engine over the real Bridle driver over a simulated co-processor, with an emulated
# 2.4 GHz blind on the simulated air (tests/fullstack/, tests/support/sim_coprocessor.h). The simulator is any
# program that speaks the simulator control channel of the Bridle specification (section 11.1) and has an
# 802.15.4 radio: BRIDLE_SIM names its binary. The suite has its own object tree (build/host/fullstack/), so
# the simulator-dependent sources never reach the unit-test binary. fullstack-build only compiles the suite
# (no simulator needed), which keeps it building in CI.
BRIDLE_SIM ?=
FULLSTACK_VARIANT := HOST_VARIANT=fullstack HOST_SRCS="$(COMPONENT_SRCS) $(STUB_SRCS) $(FULLSTACK_SRCS)"

fullstack-build: corpus-gen bridle-gen
	@echo "Building the full-stack tests..."
	@$(MAKE) --no-print-directory -j$(shell nproc) $(FULLSTACK_VARIANT) fullstack-bin

# The binary of the sub-make's variant: HOST_TEST_BIN expands there, not in the caller.
fullstack-bin: $(HOST_TEST_BIN)

fullstack: fullstack-build
	@test -x "$(BRIDLE_SIM)" || { echo "fullstack: set BRIDLE_SIM= to the binary of a Bridle simulator (Bridle specification section 11.1)"; exit 1; }
	@echo "Running the full-stack tests..."
	@$(MAKE) --no-print-directory $(FULLSTACK_VARIANT) fullstack-run

fullstack-run: $(HOST_TEST_BIN)
	@BRIDLE_SIM=$(abspath $(BRIDLE_SIM)) ./$(HOST_TEST_BIN)

clean-host:
	rm -rf build/host

# Codegen behaviour tests (tests/python/run_tests.py): validators, ID injection, and `esphome config`
# over the accept/reject fixtures in tests/python/fixtures/. Runs inside the ESPHome image because
# the modules import esphome.*; the repo is mounted read-only so the run can never write into it.
py-test:
	@echo "Running codegen tests in the ESPHome container..."
	@docker compose run --rm -v "$(CURDIR):/repo:ro" -w /repo -e PYTHONDONTWRITEBYTECODE=1 \
		--entrypoint python3 esphome tests/python/run_tests.py


# === Documentation =============================================================

DOXYGEN_OUTPUT := docs/doxygen

doxygen:
	@echo "Generating Doxygen documentation..."
	@scripts/generate-doxygen.sh


# === Composite targets =========================================================

# Every sub-target of `lint` is run by a job in .github/workflows/ci.yml, so a local-only check
# cannot drift out of CI coverage; lint-ci-check fails when one is not.
lint: format-check yamllint clang-tidy tuning-sync yaml-emitter-sync include-graph stub-sync board-pinout-sync corpus-validate bridle-check bridle-session-check docs-link-check corpus-citation-check docs-prose-check key-material-scan private-path-check slow-run-check makefile-link-check lint-ci-check
test: unit-test bridle-trace-check unit-test-asan py-test firmware-test
check: lint test doxygen

# Backward compatibility aliases (deprecated, use new names)
test-compile: firmware-test
test-unit: unit-test


# === Phony declarations ========================================================

.PHONY: dashboard \
		format format-check yamllint clang-tidy clang-tidy-default clang-tidy-switches tidy tuning-sync optional-keys-gen corpus-validate corpus-gen \
		docs-link-check corpus-citation-check \
		include-graph wire-symbol-check stub-sync \
		docs-prose-check \
		key-material-scan private-path-check slow-run-check makefile-link-check lint-ci-check \
		fullstack fullstack-build fullstack-bin fullstack-run bridle-sessions-regen \
		fuzz-frame fuzz-soft-phy fuzz-bridle-codec fuzz-io2g4-unwrap bridle-check bridle-session-check bridle-trace-check bridle-gen tools \
		firmware-test firmware-test-run firmware-test-group-1 firmware-test-group-2 firmware-test-group-3 firmware-test-group-4 firmware-test-groups-check firmware-test-minimum \
		unit-test unit-test-asan unit-test-framelog unit-test-noapi py-test host-run host-component-objs clean-host lint test check FORCE \
		test-compile test-unit \
		doxygen clean-docs clean-test-cache
