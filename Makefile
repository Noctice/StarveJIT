# StarveJIT top-level Makefile

ROOT := $(CURDIR)
VM_DIR := $(ROOT)/vm/src
BIN_DIR := $(ROOT)/bin
LIB_DIR := $(ROOT)/lib
DST_DIR := $(ROOT)/dst

STARVEJIT_BIN := $(BIN_DIR)/starvejit
STARVEJIT_A := $(LIB_DIR)/libstarvejit.a
STARVEJIT_SO := $(LIB_DIR)/libstarvejit.so
STARVEJIT_DST_SO := $(LIB_DIR)/libstarvejit_dst.so

STARVEJIT_WIN64_EXE := $(BIN_DIR)/starvejit.exe
STARVEJIT_WIN64_A := $(LIB_DIR)/libstarvejit_win64.a
STARVEJIT_WIN64_DLL := $(LIB_DIR)/win64/dbghelp.dll

VM_XCFLAGS ?= -DSTARVEJIT=1
VERIFIER_DIR := $(ROOT)/build/verifier
VERIFIER_BIN := $(VERIFIER_DIR)/starvejit
VERIFIER_A := $(VERIFIER_DIR)/libstarvejit.a
VERIFIER_XCFLAGS ?= -DLUAJIT_USE_SYSMALLOC -DSTARVEJIT=1 -DLUA_USE_ASSERT -DSJ_VERIFIER=1 -g
SAN_DIR := $(ROOT)/build/san
SAN_BIN := $(SAN_DIR)/starvejit
SAN_A := $(SAN_DIR)/libstarvejit.a
SAN_VM_XCFLAGS ?= -DLUAJIT_USE_SYSMALLOC -DSTARVEJIT=1 -DLUA_USE_ASSERT -g
SAN_VM_CFLAGS ?= -fsanitize=address,undefined -fno-sanitize=alignment,null,shift-base -fno-sanitize-recover=undefined -fno-omit-frame-pointer
SAN_C_CFLAGS ?= -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined
SAN_LDFLAGS ?= -fsanitize=address,undefined
FUZZ_COUNT ?= 500
FUZZ_SEED ?= 1
WIN64_CROSS ?= x86_64-w64-mingw32-
MAKE_JOBS ?= $(shell nproc 2>/dev/null || echo 4)

.PHONY: all vm dst vm-win64 dst-win64 dst-oracle dst-oracle-win64 dst-trace dst-trace-win64 clean test test-win64 diff-test test-upstream bench package-release package-workshop verify-rvas test-reporter test-invariants test-dst-opt verify-vm-build verify-vm verify-san-build verify-san fuzz-diff verify-bin-cfg

define atomic_install
	@cp -f $(1) $(2).tmp.$$$$ && mv -f $(2).tmp.$$$$ $(2) || { rm -f $(2).tmp.$$$$; exit 1; }
endef

define atomic_install_exec
	@cp -f $(1) $(2).tmp.$$$$ && chmod +x $(2).tmp.$$$$ && mv -f $(2).tmp.$$$$ $(2) || { rm -f $(2).tmp.$$$$; exit 1; }
endef

all: vm

.PHONY: reporter-linux reporter-win64
reporter-linux reporter-win64:
	$(MAKE) -C $(DST_DIR) ROOT=$(ROOT) WIN64_CXX=$(WIN64_CROSS)g++ $@

vm:
	@if [ -f $(VM_DIR)/.target ] && [ "$$(cat $(VM_DIR)/.target)" != "linux" ]; then \
		$(MAKE) -C $(VM_DIR) clean; \
	fi
	@echo linux > $(VM_DIR)/.target
	$(MAKE) -C $(VM_DIR) -j$(MAKE_JOBS) BUILDMODE=mixed TARGET_SONAME=libstarvejit.so XCFLAGS="$(VM_XCFLAGS)"
	@mkdir -p $(BIN_DIR) $(LIB_DIR)
	$(call atomic_install_exec,$(VM_DIR)/luajit,$(STARVEJIT_BIN))
	$(call atomic_install,$(VM_DIR)/libluajit.a,$(STARVEJIT_A))
	$(call atomic_install,$(VM_DIR)/libluajit.so,$(STARVEJIT_SO))
	$(call atomic_install_exec,$(ROOT)/tools/starvejit-prof,$(BIN_DIR)/starvejit-prof)
	@echo "Built $(STARVEJIT_BIN), $(STARVEJIT_A), $(STARVEJIT_SO)"

dst: vm
	$(MAKE) -C $(DST_DIR) ROOT=$(ROOT)
	@mkdir -p $(BIN_DIR) $(LIB_DIR)
	$(call atomic_install,$(ROOT)/build/dst/linux/libstarvejit_dst.so,$(STARVEJIT_DST_SO))
	$(call atomic_install,$(ROOT)/build/dst/linux/libstarvejit_dst_bindings.a,$(LIB_DIR)/libstarvejit_dst_bindings.a)
	$(call atomic_install_exec,$(ROOT)/tools/install.sh,$(BIN_DIR)/install_linux.sh)
	$(call atomic_install_exec,$(DST_DIR)/scripts/starvejit-dst-launch,$(BIN_DIR)/starvejit-dst-launch)
	@echo "Built $(STARVEJIT_DST_SO), $(LIB_DIR)/libstarvejit_dst_bindings.a, $(BIN_DIR)/starvejit-dst-launch"

vm-win64:
	@if [ ! -f $(VM_DIR)/.target ] || [ "$$(cat $(VM_DIR)/.target)" != "win64" ]; then \
		$(MAKE) -C $(VM_DIR) clean; \
	fi
	@echo win64 > $(VM_DIR)/.target
	$(MAKE) -C $(VM_DIR) -j$(MAKE_JOBS) \
		TARGET_SYS=Windows CROSS=$(WIN64_CROSS) HOST_CC=gcc \
		BUILDMODE=static \
		XCFLAGS="$(VM_XCFLAGS)" \
		TARGET_LDFLAGS="-static -static-libgcc"
	@mkdir -p $(BIN_DIR) $(LIB_DIR)
	$(call atomic_install,$(VM_DIR)/luajit.exe,$(STARVEJIT_WIN64_EXE))
	$(call atomic_install,$(VM_DIR)/libluajit.a,$(STARVEJIT_WIN64_A))
	@WIN64_OBJDUMP="$(WIN64_CROSS)objdump" bash -c 'source "$(ROOT)/tools/release/stage_reporter.sh" && check_windows_imports "$(STARVEJIT_WIN64_EXE)"'
	@echo "Built $(STARVEJIT_WIN64_EXE), $(STARVEJIT_WIN64_A)"

dst-win64: vm-win64
	$(MAKE) -C $(DST_DIR) ROOT=$(ROOT) WIN64_CC=$(WIN64_CROSS)gcc WIN64_CXX=$(WIN64_CROSS)g++ win64
	@mkdir -p $(BIN_DIR) $(LIB_DIR)/win64
	$(call atomic_install,$(ROOT)/build/dst/win64/dbghelp.dll,$(STARVEJIT_WIN64_DLL))
	$(call atomic_install_exec,$(ROOT)/tools/install.sh,$(BIN_DIR)/install_linux.sh)
	$(call atomic_install_exec,$(DST_DIR)/scripts/starvejit-dst-win64-install,$(BIN_DIR)/starvejit-dst-win64-install)
	$(call atomic_install_exec,$(DST_DIR)/scripts/starvejit-dst-win64-uninstall,$(BIN_DIR)/starvejit-dst-win64-uninstall)
	@WIN64_OBJDUMP="$(WIN64_CROSS)objdump" bash -c 'source "$(ROOT)/tools/release/stage_reporter.sh" && check_windows_imports "$(STARVEJIT_WIN64_DLL)" && check_windows_imports "$(LIB_DIR)/win64/StarveJIT/StarveJITReporter.exe"'
	@echo "Built $(STARVEJIT_WIN64_DLL), $(BIN_DIR)/starvejit-dst-win64-install, $(BIN_DIR)/starvejit-dst-win64-uninstall"

dst-oracle:
	$(MAKE) -C $(DST_DIR) ROOT=$(ROOT) dst-oracle
	@echo "Built $(ROOT)/build/libdst_oracle.so"

dst-oracle-win64:
	$(MAKE) -C $(DST_DIR) ROOT=$(ROOT) WIN64_CC=$(WIN64_CROSS)gcc dst-oracle-win64
	@WIN64_OBJDUMP="$(WIN64_CROSS)objdump" bash -c 'source "$(ROOT)/tools/release/stage_reporter.sh" && check_windows_imports "$(ROOT)/build/win64/dbghelp_oracle.dll"'
	@echo "Built $(ROOT)/build/win64/dbghelp_oracle.dll"

dst-trace: vm
	$(MAKE) -C $(DST_DIR) ROOT=$(ROOT) dst-trace
	@echo "Built $(ROOT)/build/libstarvejit_dst_trace.so"

dst-trace-win64: vm-win64
	$(MAKE) -C $(DST_DIR) ROOT=$(ROOT) WIN64_CC=$(WIN64_CROSS)gcc dst-trace-win64
	@WIN64_OBJDUMP="$(WIN64_CROSS)objdump" bash -c 'source "$(ROOT)/tools/release/stage_reporter.sh" && check_windows_imports "$(ROOT)/build/win64/dbghelp_trace.dll"'
	@echo "Built $(ROOT)/build/win64/dbghelp_trace.dll"

test-invariants:
	@python3 $(ROOT)/tools/check_repo_invariants.py

verify-rvas:
	@python3 $(ROOT)/tools/verify_win64_rvas.py
	@python3 $(ROOT)/tests/dst/test_win64_rvas.py

verify-vm-build:
	@bash -euo pipefail -c ' \
		need=0; \
		if [ ! -x "$(VERIFIER_BIN)" ] || [ ! -f "$(VERIFIER_A)" ]; then \
			need=1; \
		elif [ -n "$$(find "$(VM_DIR)" "$(ROOT)/vm/dynasm" -maxdepth 3 \( -name "*.c" -o -name "*.h" -o -name "*.inc" -o -name "*.dasc" -o -name "*.lua" -o -name "Makefile" -o -name "Makefile.dep" \) -newer "$(VERIFIER_BIN)" -print -quit)" ]; then \
			need=1; \
		fi; \
		if [ "$$need" -eq 0 ]; then exit 0; fi; \
		rm -rf "$(VERIFIER_DIR)/vm"; \
		mkdir -p "$(VERIFIER_DIR)/vm/src"; \
		ln -sfn "$(ROOT)/vm/dynasm" "$(VERIFIER_DIR)/vm/dynasm"; \
		tar -C "$(VM_DIR)" \
			--exclude="*.o" --exclude="*.a" --exclude="*.so" --exclude="*.so.*" \
			--exclude="luajit" --exclude="luajit.exe" --exclude=".target" \
			--exclude="host/buildvm" --exclude="host/minilua" --exclude="host/buildvm_arch.h" \
			--exclude="lj_bcdef.h" --exclude="lj_ffdef.h" --exclude="lj_libdef.h" \
			--exclude="lj_recdef.h" --exclude="lj_folddef.h" --exclude="lj_vm.S" --exclude="lj_vm.s" \
			--exclude="luajit.h" --exclude="luajit_relver.txt" \
			-cf - . | tar -C "$(VERIFIER_DIR)/vm/src" -xf -; \
		if git -C "$(ROOT)" rev-parse --is-inside-work-tree >/dev/null 2>&1; then \
			git -C "$(ROOT)" log -1 --format=%ct > "$(VERIFIER_DIR)/vm/src/luajit_relver.txt" 2>/dev/null || true; \
		fi; \
		$(MAKE) -C "$(VERIFIER_DIR)/vm/src" -j"$(MAKE_JOBS)" \
			HOST_CC=gcc BUILDMODE=static TARGET_STRIP="@:" \
			XCFLAGS="$(VERIFIER_XCFLAGS)" libluajit.a luajit; \
		cp -f "$(VERIFIER_DIR)/vm/src/luajit" "$(VERIFIER_BIN).tmp.$$$$" && chmod +x "$(VERIFIER_BIN).tmp.$$$$" && mv -f "$(VERIFIER_BIN).tmp.$$$$" "$(VERIFIER_BIN)"; \
		cp -f "$(VERIFIER_DIR)/vm/src/libluajit.a" "$(VERIFIER_A).tmp.$$$$" && mv -f "$(VERIFIER_A).tmp.$$$$" "$(VERIFIER_A)"; \
		echo "Built isolated verifier VM: $(VERIFIER_BIN), $(VERIFIER_A)"; \
	'

verify-vm: verify-vm-build
	@bash -euo pipefail -c ' \
		export STARVEJIT_REPORTS=0 SJ_MCODE_VERIFY=1 SJ_GC_VERIFY=1 SJ_IR_VERIFY=1 SJ_BC_VERIFY=1 SJ_FORCE_HIGH_VA=1; \
		cnt1=0; \
		while IFS= read -r f; do \
			STARVEJIT_MJIT=1 "$(VERIFIER_BIN)" "$$f" >/dev/null; \
			cnt1=$$((cnt1+1)); \
		done < <(find "$(ROOT)/tests/conformance" -name 'test_*.lua' | sort); \
		cnt0=0; \
		while IFS= read -r f; do \
			case "$$(basename "$$f")" in test_mjit_rearm.lua) continue ;; esac; \
			STARVEJIT_MJIT=0 "$(VERIFIER_BIN)" "$$f" >/dev/null; \
			cnt0=$$((cnt0+1)); \
		done < <(find "$(ROOT)/tests/conformance" -name 'test_*.lua' | sort); \
		echo "[OK] verify-vm conformance: MJIT=1 ($$cnt1/$$cnt1) + MJIT=0 ($$cnt0/$$cnt0) passed (MCode+GC+IR+BC verifiers ON)"; \
		python3 "$(ROOT)/tests/fuzz/test_malformed_bc.py" --sj "$(VERIFIER_BIN)"; \
		td=$$(mktemp -d "$${TMPDIR:-/tmp}/sj_ver_capi_XXXXXX"); \
		trap "rm -rf \"$$td\"" EXIT; \
		gcc -O2 -g -Wall -Wextra -Werror -DSTARVEJIT=1 -DSJ_VERIFIER=1 -I"$(VERIFIER_DIR)/vm/src" -I"$(VM_DIR)" \
			"$(ROOT)/tests/c_api/vm/test_verifiers_c.c" "$(VERIFIER_A)" -lm -ldl -o "$$td/test_verifiers_c"; \
		"$$td/test_verifiers_c" >/dev/null; \
		echo "[OK] verify-vm test_verifiers_c (Verifiers #5/#6/#7 0%-FP + 100%-recall self-test) passed"; \
		gcc -O2 -g -I"$(VERIFIER_DIR)/vm/src" -I"$(VM_DIR)" "$(ROOT)/tests/c_api/vm/test_vm_direct_reentry.c" "$(VERIFIER_A)" -lm -ldl -o "$$td/test_vm_direct_reentry"; \
		STARVEJIT_MJIT=1 "$$td/test_vm_direct_reentry" >/dev/null; \
		STARVEJIT_MJIT=0 "$$td/test_vm_direct_reentry" >/dev/null; \
		echo "[OK] verify-vm test_vm_direct_reentry (MJIT=1,0) passed"; \
		gcc -O2 -g -Wall -Wextra -Werror -I"$(VERIFIER_DIR)/vm/src" -I"$(VM_DIR)" "$(ROOT)/tests/c_api/vm/test_vm_r6_audit.c" "$(VERIFIER_A)" -lm -ldl -o "$$td/test_vm_r6_audit"; \
		STARVEJIT_MJIT=1 "$$td/test_vm_r6_audit" >/dev/null; \
		STARVEJIT_MJIT=0 "$$td/test_vm_r6_audit" >/dev/null; \
		echo "[OK] verify-vm test_vm_r6_audit (MJIT=1,0) passed"; \
		gcc -O2 -g -DSTARVEJIT=1 -I"$(VERIFIER_DIR)/vm/src" -I"$(VM_DIR)" -I"$(DST_DIR)/plugins" \
			"$(DST_DIR)/plugins/sj_dst_plugins.c" "$(ROOT)/tests/c_api/plugins/test_dst_plugins.c" "$(VERIFIER_A)" -lm -ldl -o "$$td/test_dst_plugins"; \
		STARVEJIT_MJIT=1 "$$td/test_dst_plugins" >/dev/null; \
		STARVEJIT_MJIT=0 "$$td/test_dst_plugins" >/dev/null; \
		echo "[OK] verify-vm test_dst_plugins (MJIT=1,0) passed"; \
	'

verify-san-build:
	@bash -euo pipefail -c ' \
		need=0; \
		if [ ! -x "$(SAN_BIN)" ] || [ ! -f "$(SAN_A)" ]; then \
			need=1; \
		elif [ -n "$$(find "$(VM_DIR)" "$(ROOT)/vm/dynasm" -maxdepth 3 \( -name "*.c" -o -name "*.h" -o -name "*.inc" -o -name "*.dasc" -o -name "*.lua" -o -name "Makefile" -o -name "Makefile.dep" \) -newer "$(SAN_BIN)" -print -quit)" ]; then \
			need=1; \
		fi; \
		if [ "$$need" -eq 0 ]; then exit 0; fi; \
		rm -rf "$(SAN_DIR)/vm"; \
		mkdir -p "$(SAN_DIR)/vm/src"; \
		ln -sfn "$(ROOT)/vm/dynasm" "$(SAN_DIR)/vm/dynasm"; \
		tar -C "$(VM_DIR)" \
			--exclude="*.o" --exclude="*.a" --exclude="*.so" --exclude="*.so.*" \
			--exclude="luajit" --exclude="luajit.exe" --exclude=".target" \
			--exclude="host/buildvm" --exclude="host/minilua" --exclude="host/buildvm_arch.h" \
			--exclude="lj_bcdef.h" --exclude="lj_ffdef.h" --exclude="lj_libdef.h" \
			--exclude="lj_recdef.h" --exclude="lj_folddef.h" --exclude="lj_vm.S" --exclude="lj_vm.s" \
			--exclude="luajit.h" --exclude="luajit_relver.txt" \
			-cf - . | tar -C "$(SAN_DIR)/vm/src" -xf -; \
		if git -C "$(ROOT)" rev-parse --is-inside-work-tree >/dev/null 2>&1; then \
			git -C "$(ROOT)" log -1 --format=%ct > "$(SAN_DIR)/vm/src/luajit_relver.txt" 2>/dev/null || true; \
		fi; \
		$(MAKE) -C "$(SAN_DIR)/vm/src" -j"$(MAKE_JOBS)" \
			HOST_CC=gcc BUILDMODE=static TARGET_STRIP="@:" \
			CCOPT="-O1 -fno-omit-frame-pointer" \
			XCFLAGS="$(SAN_VM_XCFLAGS)" \
			TARGET_CFLAGS="$(SAN_VM_CFLAGS)" \
			TARGET_LDFLAGS="$(SAN_LDFLAGS)" \
			libluajit.a luajit; \
		cp -f "$(SAN_DIR)/vm/src/luajit" "$(SAN_BIN).tmp.$$$$" && chmod +x "$(SAN_BIN).tmp.$$$$" && mv -f "$(SAN_BIN).tmp.$$$$" "$(SAN_BIN)"; \
		cp -f "$(SAN_DIR)/vm/src/libluajit.a" "$(SAN_A).tmp.$$$$" && mv -f "$(SAN_A).tmp.$$$$" "$(SAN_A)"; \
		echo "Built isolated ASan+UBSan VM: $(SAN_BIN), $(SAN_A)"; \
	'

verify-san: verify-san-build
	@bash -euo pipefail -c ' \
		export STARVEJIT_REPORTS=0; \
		export ASAN_OPTIONS="$${ASAN_OPTIONS:-detect_leaks=1:abort_on_error=1:quarantine_size_mb=2}"; \
		export UBSAN_OPTIONS="$${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}"; \
		cnt=0; \
		for f in core/test_edge_cases.lua core/test_encrypted_mod_quirks.lua core/test_lua51_core.lua \
		         core/test_dst_quirks.lua core/test_dst_engine_quirks.lua gc/test_gc_track_a.lua \
		         gc/test_gc_generational.lua rounds/test_r34_vm_opt.lua; do \
			"$(SAN_BIN)" -joff "$(ROOT)/tests/conformance/$$f" >/dev/null; \
			cnt=$$((cnt+1)); \
		done; \
		echo "[OK] verify-san -joff conformance ($$cnt/$$cnt) passed"; \
		python3 "$(ROOT)/tests/fuzz/test_malformed_bc.py" --sj "$(SAN_BIN)" --joff; \
		td=$$(mktemp -d "$${TMPDIR:-/tmp}/sj_san_capi_XXXXXX"); \
		trap "rm -rf \"$$td\"" EXIT; \
		gcc $(SAN_C_CFLAGS) -Wall -Wextra -DSTARVEJIT=1 -I"$(SAN_DIR)/vm/src" -I"$(VM_DIR)" -I"$(DST_DIR)/plugins" \
			"$(DST_DIR)/plugins/sj_dst_plugins.c" "$(ROOT)/tests/c_api/plugins/test_dst_plugins.c" "$(SAN_A)" -lm -ldl -o "$$td/test_dst_plugins"; \
		STARVEJIT_MJIT=1 "$$td/test_dst_plugins" >/dev/null; \
		STARVEJIT_MJIT=0 "$$td/test_dst_plugins" >/dev/null; \
		echo "[OK] verify-san test_dst_plugins (MJIT=1,0; strict ASan+UBSan+LSan) passed"; \
		printf "local s=0; for i=1,10 do s=s+i end; return s\n" > "$$td/sum10.lua"; \
		luac5.1 -o "$$td/sum10.luac" "$$td/sum10.lua"; \
		gcc $(SAN_C_CFLAGS) -I"$(SAN_DIR)/vm/src" -I"$(VM_DIR)" \
			"$(ROOT)/tests/c_api/vm/test_embed.c" "$(SAN_A)" -lm -ldl -o "$$td/test_embed"; \
		"$$td/test_embed" "$$td/sum10.luac" >/dev/null; \
		c_cnt=1; \
		for ctest in test_gc_track_a_c test_r1_vm_c test_r13_core_fast_c test_vm_direct_reentry test_vm_r6_audit test_r28_bridge_c test_r32_vm_c; do \
			gcc $(SAN_C_CFLAGS) -DSTARVEJIT=1 -I"$(SAN_DIR)/vm/src" -I"$(VM_DIR)" \
				"$(ROOT)/tests/c_api/vm/$$ctest.c" "$(SAN_A)" -lm -ldl -o "$$td/$$ctest"; \
			"$$td/$$ctest" >/dev/null; \
			c_cnt=$$((c_cnt+1)); \
		done; \
		echo "[OK] verify-san C-API suites ($$c_cnt/$$c_cnt; strict ASan+UBSan+LSan) passed"; \
	'

fuzz-diff: verify-vm-build
	@STARVEJIT_REPORTS=0 python3 $(ROOT)/tests/fuzz/diff_fuzz.py \
		--sj "$(VERIFIER_BIN)" --count "$(FUZZ_COUNT)" --seed-start "$(FUZZ_SEED)"

verify-bin-cfg:
	@python3 $(ROOT)/tools/verify_bin_cfg.py --strict

test-reporter:
	cmake -S $(DST_DIR)/reporter -B $(ROOT)/build/reporter-tests -DSJ_REPORTER_TESTS=ON -DCMAKE_BUILD_TYPE=RelWithDebInfo
	cmake --build $(ROOT)/build/reporter-tests --parallel $(MAKE_JOBS)
	@STARVEJIT_REPORTS=0 python3 $(ROOT)/tests/reporter/test_reporter.py

test-dst-opt: vm
	@bash -euo pipefail -c ' \
		td=$$(mktemp -d "$${TMPDIR:-/tmp}/sj_dst_opt_test_XXXXXX"); \
		trap "rm -rf \"$$td\"" EXIT; \
		gcc -O2 -fno-strict-aliasing -DSTARVEJIT=1 -DSTARVEJIT_OPT_UNIT_TEST=1 \
			-I"$(VM_DIR)" -I"$(DST_DIR)/opt" -I"$(DST_DIR)/inject" -c "$(DST_DIR)/opt/sj_dst_opt_linux.c" -o "$$td/opt_linux.o"; \
		gcc -O2 -I"$(VM_DIR)" -I"$(DST_DIR)/opt" -I"$(DST_DIR)/inject" "$(ROOT)/tests/c_api/dst_win64/test_dst_opt_win64_r12.c" -lm -o "$$td/test_win64_r12"; \
		STARVEJIT_REPORTS=0 "$$td/test_win64_r12"; \
		cnt=1; \
		for src in "$(ROOT)"/tests/c_api/dst_linux/test_dst_opt_linux_r*.c; do \
			base=$$(basename "$$src" .c); \
			gcc -O2 -fno-strict-aliasing -DSTARVEJIT=1 -DSTARVEJIT_OPT_UNIT_TEST=1 \
				-I"$(VM_DIR)" -I"$(DST_DIR)/opt" -I"$(DST_DIR)/inject" "$$src" "$$td/opt_linux.o" "$(STARVEJIT_A)" -lm -ldl -o "$$td/$$base"; \
			STARVEJIT_REPORTS=0 "$$td/$$base" >/dev/null; \
			cnt=$$((cnt+1)); \
		done; \
		echo "[OK] Passed $$cnt dst-opt C unit suites"; \
	'

test: vm dst
	@python3 $(ROOT)/tools/check_repo_invariants.py
	@python3 $(ROOT)/tests/dst/test_linux_setup.py
	@STARVEJIT_REPORTS=0 python3 $(ROOT)/tests/run_tests.py

test-win64: dst-win64
	@STARVEJIT_REPORTS=0 python3 $(ROOT)/tests/run_tests_win64.py

diff-test: vm
	@python3 $(ROOT)/tests/run_diff.py

test-upstream: vm
	@python3 $(ROOT)/tests/run_upstream.py

bench: vm
	@python3 $(ROOT)/benchmarks/run_bench.py

package-release:
	@$(ROOT)/tools/release/package_release.sh $(VERSION)

package-workshop:
	@$(ROOT)/tools/release/package_workshop.sh

clean:
	$(MAKE) -C $(VM_DIR) clean
	@rm -f $(VM_DIR)/.target
	@if [ -f $(DST_DIR)/Makefile ]; then $(MAKE) -C $(DST_DIR) clean; fi
	@rm -f $(STARVEJIT_BIN) $(STARVEJIT_A) $(STARVEJIT_SO) $(STARVEJIT_DST_SO) \
		$(LIB_DIR)/libstarvejit_dst_bindings.a $(BIN_DIR)/starvejit-dst-launch \
		$(BIN_DIR)/starvejit-prof \
		$(STARVEJIT_WIN64_EXE) $(STARVEJIT_WIN64_A) $(STARVEJIT_WIN64_DLL) \
		$(BIN_DIR)/install_linux.sh $(BIN_DIR)/starvejit-dst-win64-install $(BIN_DIR)/starvejit-dst-win64-uninstall
	@rm -rf $(VERIFIER_DIR) $(SAN_DIR)
	@rmdir $(LIB_DIR)/win64 2>/dev/null || true
