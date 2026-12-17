ROOT ?= $(abspath ..)
VM_INC := $(ROOT)/vm/src
LIB_DIR := $(ROOT)/lib
BUILD_DIR := $(ROOT)/build/dst
LINUX_DIR := $(BUILD_DIR)/linux
WIN64_DIR := $(BUILD_DIR)/win64
DST_INC := -I. -Iopt -Iinject -Iplugins -Itelemetry -Ioracle
SJ_VERSION := $(shell awk -F'"' '/^version = / {print $$2; exit}' $(ROOT)/workshop/modinfo.lua)

VERSION_FLAGS := -DSJ_ENGINE_VERSION=\"$(SJ_VERSION)\"
CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -fPIC -DSTARVEJIT=1 -I$(VM_INC)
DEPFLAGS := -MMD -MP
LDFLAGS := -shared -L$(LIB_DIR) -lstarvejit -ldl -Wl,-rpath,'$$ORIGIN'

WIN64_CC ?= x86_64-w64-mingw32-gcc
WIN64_CFLAGS ?= -O2 -Wall -Wextra -DSTARVEJIT=1 -I$(VM_INC)
WIN64_LIB_A := $(LIB_DIR)/libstarvejit_win64.a
LINUX_BINDINGS_A := $(LINUX_DIR)/libstarvejit_dst_bindings.a
LINUX_SO := $(LINUX_DIR)/libstarvejit_dst.so
WIN64_DLL := $(WIN64_DIR)/dbghelp.dll

LINUX_OBJS := $(LINUX_DIR)/sj_dst_bindings.o $(LINUX_DIR)/sj_dst_plugins.o \
	$(LINUX_DIR)/sj_dst_opt_linux.o $(LINUX_DIR)/sj_dst_inject.o
WIN64_C_OBJS := $(WIN64_DIR)/sj_dst_bindings_win64.o $(WIN64_DIR)/sj_dst_plugins_win64.o \
	$(WIN64_DIR)/sj_dst_inject_win64.o \
	$(WIN64_DIR)/sj_dst_opt_win64.o $(WIN64_DIR)/sj_dst_opt_win64_server.o
DEPS := $(LINUX_OBJS:.o=.d) $(WIN64_C_OBJS:.o=.d)

.PHONY: all win64 clean dst-oracle dst-oracle-win64 dst-trace dst-trace-win64

all: $(LINUX_BINDINGS_A) $(LINUX_SO) reporter-linux

$(LINUX_DIR) $(WIN64_DIR):
	@mkdir -p $@

$(LINUX_DIR)/sj_dst_bindings.o: inject/sj_dst_bindings.c inject/sj_dst_bindings.h | $(LINUX_DIR)
	$(CC) $(CFLAGS) $(DST_INC) $(DEPFLAGS) -c -o $@ $<

$(LINUX_DIR)/sj_dst_plugins.o: plugins/sj_dst_plugins.c plugins/sj_dst_plugins.h $(ROOT)/workshop/modinfo.lua | $(LINUX_DIR)
	$(CC) $(CFLAGS) $(DST_INC) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

$(LINUX_DIR)/sj_dst_opt_linux.o: opt/sj_dst_opt_linux.c opt/sj_dst_opt_linux.h inject/sj_dst_guid.h | $(LINUX_DIR)
	$(CC) $(CFLAGS) $(DST_INC) $(DEPFLAGS) -c -o $@ $<

$(LINUX_DIR)/sj_dst_inject.o: inject/sj_dst_inject.c inject/sj_dst_bindings.h plugins/sj_dst_plugins.h opt/sj_dst_opt_linux.h telemetry/sj_reporter_linux.h telemetry/sj_linux_crash.h telemetry/sj_telemetry_vm.h telemetry/sj_telemetry.h $(ROOT)/workshop/modinfo.lua | $(LINUX_DIR)
	$(CC) $(CFLAGS) $(DST_INC) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

$(LINUX_BINDINGS_A): $(LINUX_DIR)/sj_dst_bindings.o
	ar rcs $@ $^

$(LINUX_SO): $(LINUX_DIR)/sj_dst_inject.o $(LINUX_DIR)/sj_dst_bindings.o $(LINUX_DIR)/sj_dst_plugins.o $(LINUX_DIR)/sj_dst_opt_linux.o
	$(CC) -o $@ $^ $(LDFLAGS)

win64: $(WIN64_DLL) reporter-win64

$(WIN64_DIR)/sj_dst_bindings_win64.o: inject/sj_dst_bindings.c inject/sj_dst_bindings.h | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_INC) $(DEPFLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_dst_plugins_win64.o: plugins/sj_dst_plugins.c plugins/sj_dst_plugins.h $(ROOT)/workshop/modinfo.lua | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_INC) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_dst_inject_win64.o: inject/sj_dst_inject_win64.c inject/sj_dst_bindings.h plugins/sj_dst_plugins.h opt/sj_dst_opt_win64.h opt/sj_dst_opt_win64_server.h opt/sj_dst_win64_rvas.h inject/dbghelp_proxy.h telemetry/sj_reporter_win64.h telemetry/sj_win_crash.h telemetry/sj_telemetry_vm.h telemetry/sj_telemetry.h $(ROOT)/workshop/modinfo.lua | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_INC) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_dst_opt_win64.o: opt/sj_dst_opt_win64.c opt/sj_dst_opt_win64.h opt/sj_dst_opt_win64_server.h \
		$(wildcard opt/win64_client/*.inc opt/win64_client/*.h) | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_INC) $(DEPFLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_dst_opt_win64_server.o: opt/sj_dst_opt_win64_server.c opt/sj_dst_opt_win64_server.h opt/sj_dst_win64_rvas.h inject/sj_dst_guid.h | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_INC) $(DEPFLAGS) -c -o $@ $<

$(WIN64_DIR)/dbghelp_proxy_win64.o: inject/dbghelp_proxy.S | $(WIN64_DIR)
	$(WIN64_CC) -c -o $@ $<

$(WIN64_DLL): Makefile $(WIN64_DIR)/sj_dst_inject_win64.o $(WIN64_DIR)/sj_dst_opt_win64.o $(WIN64_DIR)/sj_dst_opt_win64_server.o $(WIN64_DIR)/sj_dst_bindings_win64.o $(WIN64_DIR)/sj_dst_plugins_win64.o $(WIN64_DIR)/dbghelp_proxy_win64.o inject/dbghelp.def $(WIN64_LIB_A)
	$(WIN64_CC) -shared -o $@ \
		$(WIN64_DIR)/sj_dst_inject_win64.o \
		$(WIN64_DIR)/sj_dst_opt_win64.o \
		$(WIN64_DIR)/sj_dst_opt_win64_server.o \
		$(WIN64_DIR)/sj_dst_bindings_win64.o \
		$(WIN64_DIR)/sj_dst_plugins_win64.o \
		$(WIN64_DIR)/dbghelp_proxy_win64.o \
		inject/dbghelp.def \
		$(WIN64_LIB_A) \
		-static -static-libgcc -Wl,--enable-stdcall-fixup,--build-id -lshell32 -lm

clean:
	rm -f $(REPORT_DIR)/starvejit-reporter $(REPORT_DIR)/StarveJITReporter.exe
	rm -f $(addprefix $(LIB_DIR)/StarveJIT/,starvejit-reporter dsn.txt reporter.version)
	rm -f $(addprefix $(LIB_DIR)/win64/StarveJIT/,StarveJITReporter.exe dsn.txt reporter.version)
	rm -f $(addprefix $(ROOT)/bin/,starvejit-reporter dsn.txt reporter.version)
	rm -rf $(BUILD_DIR) win64_out
	rm -rf $(ROOT)/build/oracle $(ROOT)/build/trace $(ROOT)/build/trace_win64 $(ROOT)/build/win64
	rm -f $(ROOT)/build/libdst_oracle.so $(ROOT)/build/libstarvejit_dst_trace.so

# --- Isolated Real-DST Oracle & Trace Builds (zero production impact) -----

ORACLE_DIR := $(ROOT)/build/oracle
TRACE_DIR := $(ROOT)/build/trace
TRACE_WIN64_DIR := $(ROOT)/build/trace_win64
WIN64_BUILD_DIR := $(ROOT)/build/win64

ORACLE_STRICT_CFLAGS := -O2 -Wall -Wextra -Werror -fPIC $(DST_INC)
ORACLE_WIN64_STRICT_CFLAGS := -O2 -Wall -Wextra -Werror $(DST_INC)

dst-oracle: $(ROOT)/build/libdst_oracle.so

$(ROOT)/build/libdst_oracle.so: oracle/sj_dst_oracle_linux.c oracle/sj_dst_oracle_trace.h
	@mkdir -p $(ORACLE_DIR)
	$(CC) $(ORACLE_STRICT_CFLAGS) -c -o $(ORACLE_DIR)/sj_dst_oracle_linux.o oracle/sj_dst_oracle_linux.c
	$(CC) -shared -o $@ $(ORACLE_DIR)/sj_dst_oracle_linux.o -ldl -lpthread -lm

dst-oracle-win64: $(WIN64_BUILD_DIR)/dbghelp_oracle.dll

$(WIN64_BUILD_DIR)/dbghelp_oracle.dll: oracle/sj_dst_oracle_win64.c oracle/sj_dst_oracle_trace.h inject/dbghelp_proxy.h inject/dbghelp_proxy.S inject/dbghelp.def
	@mkdir -p $(ORACLE_DIR) $(WIN64_BUILD_DIR)
	$(WIN64_CC) $(ORACLE_WIN64_STRICT_CFLAGS) -c -o $(ORACLE_DIR)/sj_dst_oracle_win64.o oracle/sj_dst_oracle_win64.c
	$(WIN64_CC) -c -o $(ORACLE_DIR)/dbghelp_proxy_oracle.o inject/dbghelp_proxy.S
	$(WIN64_CC) -shared -o $@ \
		$(ORACLE_DIR)/sj_dst_oracle_win64.o \
		$(ORACLE_DIR)/dbghelp_proxy_oracle.o \
		inject/dbghelp.def \
		-static -static-libgcc -Wl,--enable-stdcall-fixup,--build-id -lm

dst-trace: $(ROOT)/build/libstarvejit_dst_trace.so

$(TRACE_DIR)/sj_dst_inject_trace.o: inject/sj_dst_inject.c oracle/sj_dst_oracle_sj.h oracle/sj_dst_oracle_trace.h $(ROOT)/workshop/modinfo.lua
	@mkdir -p $(TRACE_DIR)
	$(CC) $(CFLAGS) $(DST_INC) $(DEPFLAGS) -Werror -DSTARVEJIT_ORACLE_TRACE=1 $(VERSION_FLAGS) -c -o $@ $<

$(ROOT)/build/libstarvejit_dst_trace.so: $(TRACE_DIR)/sj_dst_inject_trace.o $(LINUX_DIR)/sj_dst_bindings.o $(LINUX_DIR)/sj_dst_plugins.o $(LINUX_DIR)/sj_dst_opt_linux.o
	$(CC) -shared -o $@ $^ \
		-L$(LIB_DIR) -lstarvejit -ldl -lpthread -lm -Wl,-rpath,'$$ORIGIN/../lib' -Wl,-rpath,'$(LIB_DIR)'

dst-trace-win64: $(WIN64_BUILD_DIR)/dbghelp_trace.dll

$(TRACE_WIN64_DIR)/sj_dst_inject_win64_trace.o: inject/sj_dst_inject_win64.c oracle/sj_dst_oracle_sj.h oracle/sj_dst_oracle_trace.h $(ROOT)/workshop/modinfo.lua
	@mkdir -p $(TRACE_WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_INC) $(DEPFLAGS) -Werror -DSTARVEJIT_ORACLE_TRACE=1 $(VERSION_FLAGS) -c -o $@ $<

$(WIN64_BUILD_DIR)/dbghelp_trace.dll: $(TRACE_WIN64_DIR)/sj_dst_inject_win64_trace.o \
		$(WIN64_DIR)/sj_dst_opt_win64.o $(WIN64_DIR)/sj_dst_opt_win64_server.o \
		$(WIN64_DIR)/sj_dst_bindings_win64.o $(WIN64_DIR)/sj_dst_plugins_win64.o \
		$(WIN64_DIR)/dbghelp_proxy_win64.o inject/dbghelp.def $(WIN64_LIB_A)
	@mkdir -p $(WIN64_BUILD_DIR)
	$(WIN64_CC) -shared -o $@ \
		$(TRACE_WIN64_DIR)/sj_dst_inject_win64_trace.o \
		$(WIN64_DIR)/sj_dst_opt_win64.o \
		$(WIN64_DIR)/sj_dst_opt_win64_server.o \
		$(WIN64_DIR)/sj_dst_bindings_win64.o \
		$(WIN64_DIR)/sj_dst_plugins_win64.o \
		$(WIN64_DIR)/dbghelp_proxy_win64.o \
		inject/dbghelp.def \
		$(WIN64_LIB_A) \
		-static -static-libgcc -Wl,--enable-stdcall-fixup,--build-id -lshell32 -lm

CXX ?= g++
WIN64_CXX ?= x86_64-w64-mingw32-g++
REPORT_DIR := $(ROOT)/build/reporter
REPORT_COMMON := reporter/monitor.cpp reporter/report.cpp reporter/log.cpp reporter/transport.cpp
REPORT_DEPS := reporter/report.hpp reporter/monitor.hpp reporter/transport.hpp telemetry/sj_telemetry.h $(ROOT)/workshop/modinfo.lua
REPORT_FLAGS := -std=c++17 -O2 -Wall -Wextra -DSJ_RELEASE=\"$(SJ_VERSION)\"
REPORT_WIN_FLAGS := -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN -static -static-libgcc -static-libstdc++
REPORT_WIN_LIBS := -lwinhttp -lole32 -lpsapi -luser32 -ladvapi32

.PHONY: reporter-linux reporter-win64
$(REPORT_DIR)/starvejit-reporter: $(REPORT_COMMON) reporter/monitor_linux.cpp $(REPORT_DEPS)
	@mkdir -p $(@D)
	$(CXX) $(REPORT_FLAGS) $(filter %.cpp,$^) -o $@ -ldl -lpthread

$(REPORT_DIR)/StarveJITReporter.exe: $(REPORT_COMMON) reporter/monitor_win.cpp $(REPORT_DEPS)
	@mkdir -p $(@D)
	$(WIN64_CXX) $(REPORT_FLAGS) $(REPORT_WIN_FLAGS) -municode $(filter %.cpp,$^) -o $@ $(REPORT_WIN_LIBS)

define stage_helper
	@mkdir -p $(1)
	install -m 755 $< $(1)/
	install -m 644 reporter/dsn.txt $(1)/
	@printf '%s\n' "$(SJ_VERSION)" > $(1)/reporter.version
endef

reporter-linux: $(REPORT_DIR)/starvejit-reporter
	$(call stage_helper,$(LIB_DIR)/StarveJIT)
	$(call stage_helper,$(ROOT)/bin)

reporter-win64: $(REPORT_DIR)/StarveJITReporter.exe
	$(call stage_helper,$(LIB_DIR)/win64/StarveJIT)

DEPS += $(TRACE_DIR)/sj_dst_inject_trace.d $(TRACE_WIN64_DIR)/sj_dst_inject_win64_trace.d
-include $(DEPS)
