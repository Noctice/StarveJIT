# StarveJIT DST Integration (`dst/`)

Build rules in `dst/Makefile` emit all intermediate `.o`/`.d` files and staged
libraries into `../build/dst/{linux,win64}/` (keeping `dst/` free of in-tree
build clutter), while top-level `Makefile` installs final outputs to `../lib/`
and `../bin/`.

## Directory Map

| Path | Contents |
|---|---|
| `Makefile` | Linux (`libstarvejit_dst.so`), Win64 (`dbghelp.dll`), oracle/trace, and crash reporter build rules |
| `inject/` | Entry injectors (`sj_dst_inject.c`, `sj_dst_inject_win64.c`), DST Lua bindings (`sj_dst_bindings.{c,h}`), GUID lookup (`sj_dst_guid.h`), and Win64 `dbghelp` proxy (`dbghelp.def`, `dbghelp_proxy.{h,S}`) |
| `opt/` | DST C++ engine optimizers: thin single-TU unity drivers (`sj_dst_opt_{linux,win64,win64_server}.{c,h}`), Build 765779 RVAs (`sj_dst_win64_rvas.h`), and ordered `.inc` slices under `linux/`, `win64_engine/`, `win64_client/` (see `opt/README.md`) |
| `plugins/` | DST Lua Plugin Host (`sj_dst_plugins.h`, thin unity driver `sj_dst_plugins.c`, and 5 ordered `.inc` slices: `01_fs_discovery.inc`, `02_json.inc`, `03_io2.inc`, `04_sandbox.inc`, `05_loader.inc`) |
| `telemetry/` | Shared telemetry page (`sj_telemetry.h`, `sj_telemetry_vm.h`), async-safe crash recorders (`sj_{linux,win}_crash.h`), and reporter launchers (`sj_reporter_{linux,win64}.h`) |
| `reporter/` | Out-of-process C++17 crash & hang reporter (`starvejit-reporter` / `StarveJITReporter.exe`) |
| `oracle/` | Vanilla DST passthrough oracle & StarveJIT trace hooks (`sj_dst_oracle_*.{c,h}`) for 2/3-way differential bisecting |
| `scripts/` | Launch/install/diagnose scripts (`starvejit-dst-launch`, Proton `starvejit-dst-win64-{install,uninstall}`, Windows `.bat` installers and `starvejit-dst-win64-diagnose.bat`) |
