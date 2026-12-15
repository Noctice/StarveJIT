ROOT ?= $(abspath ..)
VM_INC := $(ROOT)/vm/src
LIB_DIR := $(ROOT)/lib
SJ_VERSION := $(shell awk -F'"' '/^version = / {print $$2; exit}' $(ROOT)/workshop/modinfo.lua)

VERSION_FLAGS := -DSJ_ENGINE_VERSION=\"$(SJ_VERSION)\"
CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -fPIC -DSTARVEJIT=1 -I$(VM_INC) -I.
DEPFLAGS := -MMD -MP
LDFLAGS := -shared -L$(LIB_DIR) -lstarvejit -ldl -Wl,-rpath,'$$ORIGIN'

WIN64_CC ?= x86_64-w64-mingw32-gcc
WIN64_CFLAGS ?= -O2 -Wall -Wextra -DSTARVEJIT=1 -I$(VM_INC) -I.
WIN64_LIB_A := $(LIB_DIR)/libstarvejit_win64.a
WIN64_DIR := win64_out
WIN64_DLL := $(WIN64_DIR)/dbghelp.dll

LINUX_OBJS := sj_dst_bindings.o sj_dst_plugins.o sj_dst_opt_linux.o sj_dst_inject.o
WIN64_C_OBJS := $(WIN64_DIR)/sj_dst_bindings_win64.o $(WIN64_DIR)/sj_dst_plugins_win64.o \
	$(WIN64_DIR)/sj_dst_inject_win64.o \
	$(WIN64_DIR)/sj_dst_opt_win64.o $(WIN64_DIR)/sj_dst_opt_win64_server.o
DEPS := $(LINUX_OBJS:.o=.d) $(WIN64_C_OBJS:.o=.d)

.PHONY: all win64 clean

all: libstarvejit_dst_bindings.a libstarvejit_dst.so reporter-linux

sj_dst_bindings.o: sj_dst_bindings.c sj_dst_bindings.h
	$(CC) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<

sj_dst_plugins.o: sj_dst_plugins.c sj_dst_plugins.h $(ROOT)/workshop/modinfo.lua
	$(CC) $(CFLAGS) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

sj_dst_opt_linux.o: sj_dst_opt_linux.c sj_dst_opt_linux.h sj_dst_guid.h
	$(CC) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<

sj_dst_inject.o: sj_dst_inject.c sj_dst_bindings.h sj_dst_plugins.h sj_dst_opt_linux.h sj_reporter_linux.h sj_linux_crash.h sj_telemetry_vm.h sj_telemetry.h $(ROOT)/workshop/modinfo.lua
	$(CC) $(CFLAGS) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

libstarvejit_dst_bindings.a: sj_dst_bindings.o
	ar rcs $@ $^

libstarvejit_dst.so: sj_dst_inject.o sj_dst_bindings.o sj_dst_plugins.o sj_dst_opt_linux.o
	$(CC) -o $@ $^ $(LDFLAGS)

win64: $(WIN64_DLL) reporter-win64

$(WIN64_DIR):
	@mkdir -p $(WIN64_DIR)

$(WIN64_DIR)/sj_dst_bindings_win64.o: sj_dst_bindings.c sj_dst_bindings.h | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DEPFLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_dst_plugins_win64.o: sj_dst_plugins.c sj_dst_plugins.h $(ROOT)/workshop/modinfo.lua | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_dst_inject_win64.o: sj_dst_inject_win64.c sj_dst_bindings.h sj_dst_plugins.h sj_dst_opt_win64.h sj_dst_opt_win64_server.h sj_dst_win64_rvas.h dbghelp_proxy.h sj_reporter_win64.h sj_win_crash.h sj_telemetry_vm.h sj_telemetry.h $(ROOT)/workshop/modinfo.lua | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_dst_opt_win64.o: sj_dst_opt_win64.c sj_dst_opt_win64.h sj_dst_opt_win64_server.h | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DEPFLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_dst_opt_win64_server.o: sj_dst_opt_win64_server.c sj_dst_opt_win64_server.h sj_dst_win64_rvas.h sj_dst_guid.h | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DEPFLAGS) -c -o $@ $<

$(WIN64_DIR)/dbghelp_proxy_win64.o: dbghelp_proxy.S | $(WIN64_DIR)
	$(WIN64_CC) -c -o $@ $<

$(WIN64_DLL): Makefile $(WIN64_DIR)/sj_dst_inject_win64.o $(WIN64_DIR)/sj_dst_opt_win64.o $(WIN64_DIR)/sj_dst_opt_win64_server.o $(WIN64_DIR)/sj_dst_bindings_win64.o $(WIN64_DIR)/sj_dst_plugins_win64.o $(WIN64_DIR)/dbghelp_proxy_win64.o dbghelp.def $(WIN64_LIB_A)
	$(WIN64_CC) -shared -o $@ \
		$(WIN64_DIR)/sj_dst_inject_win64.o \
		$(WIN64_DIR)/sj_dst_opt_win64.o \
		$(WIN64_DIR)/sj_dst_opt_win64_server.o \
		$(WIN64_DIR)/sj_dst_bindings_win64.o \
		$(WIN64_DIR)/sj_dst_plugins_win64.o \
		$(WIN64_DIR)/dbghelp_proxy_win64.o \
		dbghelp.def \
		$(WIN64_LIB_A) \
		-static -static-libgcc -Wl,--enable-stdcall-fixup,--build-id -lshell32 -lm

clean:
	rm -f $(REPORT_DIR)/starvejit-reporter $(REPORT_DIR)/StarveJITReporter.exe
	rm -f $(addprefix $(LIB_DIR)/StarveJIT/,starvejit-reporter dsn.txt reporter.version)
	rm -f $(addprefix $(LIB_DIR)/win64/StarveJIT/,StarveJITReporter.exe dsn.txt reporter.version)
	rm -f $(addprefix $(ROOT)/bin/,starvejit-reporter dsn.txt reporter.version)
	rm -f $(LINUX_OBJS) $(LINUX_OBJS:.o=.d) libstarvejit_dst_bindings.a libstarvejit_dst.so
	rm -rf $(WIN64_DIR)

CXX ?= g++
WIN64_CXX ?= x86_64-w64-mingw32-g++
REPORT_DIR := $(ROOT)/build/reporter
REPORT_COMMON := reporter/monitor.cpp reporter/report.cpp reporter/log.cpp reporter/transport.cpp
REPORT_DEPS := reporter/report.hpp reporter/monitor.hpp reporter/transport.hpp sj_telemetry.h $(ROOT)/workshop/modinfo.lua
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

-include $(DEPS)
