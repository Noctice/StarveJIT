ROOT ?= $(abspath ..)
VM_INC := $(ROOT)/vm/src
LIB_DIR := $(ROOT)/lib

CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -fPIC -DSTARVEJIT=1 -I$(VM_INC) -I.
LDFLAGS := -shared -L$(LIB_DIR) -lstarvejit -ldl -Wl,-rpath,'$$ORIGIN'

WIN64_CC ?= x86_64-w64-mingw32-gcc
WIN64_CFLAGS ?= -O2 -Wall -Wextra -DSTARVEJIT=1 -I$(VM_INC) -I.
WIN64_LIB_A := $(LIB_DIR)/libstarvejit_win64.a
WIN64_DIR := win64_out
WIN64_DLL := $(WIN64_DIR)/dbghelp.dll

.PHONY: all win64 clean

all: libstarvejit_dst_bindings.a libstarvejit_dst.so

sj_dst_bindings.o: sj_dst_bindings.c sj_dst_bindings.h
	$(CC) $(CFLAGS) -c -o $@ $<

sj_dst_opt_linux.o: sj_dst_opt_linux.c sj_dst_opt_linux.h sj_dst_guid.h
	$(CC) $(CFLAGS) -c -o $@ $<

sj_dst_inject.o: sj_dst_inject.c sj_dst_bindings.h sj_dst_opt_linux.h
	$(CC) $(CFLAGS) -c -o $@ $<

libstarvejit_dst_bindings.a: sj_dst_bindings.o
	ar rcs $@ $^

libstarvejit_dst.so: sj_dst_inject.o sj_dst_bindings.o sj_dst_opt_linux.o
	$(CC) -o $@ $^ $(LDFLAGS)

win64: $(WIN64_DLL)

$(WIN64_DIR):
	@mkdir -p $(WIN64_DIR)

$(WIN64_DIR)/sj_dst_bindings_win64.o: sj_dst_bindings.c sj_dst_bindings.h | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_dst_inject_win64.o: sj_dst_inject_win64.c sj_dst_bindings.h sj_dst_opt_win64.h sj_dst_opt_win64_server.h dbghelp_proxy.h sj_reporter_win64.h | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_dst_opt_win64.o: sj_dst_opt_win64.c sj_dst_opt_win64.h | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_dst_opt_win64_server.o: sj_dst_opt_win64_server.c sj_dst_opt_win64_server.h sj_dst_guid.h | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) -c -o $@ $<

$(WIN64_DIR)/dbghelp_proxy_win64.o: dbghelp_proxy.S | $(WIN64_DIR)
	$(WIN64_CC) -c -o $@ $<

$(WIN64_DLL): $(WIN64_DIR)/sj_dst_inject_win64.o $(WIN64_DIR)/sj_dst_opt_win64.o $(WIN64_DIR)/sj_dst_opt_win64_server.o $(WIN64_DIR)/sj_dst_bindings_win64.o $(WIN64_DIR)/dbghelp_proxy_win64.o dbghelp.def $(WIN64_LIB_A)
	$(WIN64_CC) -shared -o $@ \
		$(WIN64_DIR)/sj_dst_inject_win64.o \
		$(WIN64_DIR)/sj_dst_opt_win64.o \
		$(WIN64_DIR)/sj_dst_opt_win64_server.o \
		$(WIN64_DIR)/sj_dst_bindings_win64.o \
		$(WIN64_DIR)/dbghelp_proxy_win64.o \
		dbghelp.def \
		$(WIN64_LIB_A) \
		-static-libgcc -Wl,--enable-stdcall-fixup,--build-id -lshell32 -lm

clean:
	rm -f sj_dst_bindings.o sj_dst_inject.o sj_dst_opt_linux.o libstarvejit_dst_bindings.a libstarvejit_dst.so
	rm -rf $(WIN64_DIR)
