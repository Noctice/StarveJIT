/*
** StarveJIT Win64 DST Client C++ Engine Optimizations (Build 765779)
** (dontstarve_steam_x64.exe — client-only NetPace, BloomCull, GLES2 hooks)
**
** Single-TU unity driver including ordered modular .inc slices under
** dst/opt/win64_client/. Relative include paths resolve against dst/ whether
** compiled directly or #included from tests/c_api/test_dst_opt_win64_*.c.
** See dst/opt/README.md for the subsystem / Opt-number index.
*/

#include "opt/win64_client/01_host_kernels.inc"
#include "opt/win64_client/02_client_hooks_base.inc"
#include "opt/win64_client/03_opt3_netpace.inc"
#include "opt/win64_client/04_opt7_8_bloom_gles2_init.inc"
