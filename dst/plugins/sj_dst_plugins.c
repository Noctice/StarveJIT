/*
** StarveJIT DST Lua Plugin Host (Layer 2: DontStarveLuaJIT2 3.6.x Compat)
**
** Single-TU unity driver including ordered modular .inc slices under
** dst/plugins/. Keeps all internal static helpers private with zero symbol
** export churn and bit-identical codegen.
** See sj_dst_plugins.h for contract and safety guarantees.
*/

#include "01_fs_discovery.inc"
#include "02_json.inc"
#include "03_io2.inc"
#include "04_sandbox.inc"
#include "05_loader.inc"
