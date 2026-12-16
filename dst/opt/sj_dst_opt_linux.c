/*
** StarveJIT Linux x86-64 DST Dedicated Server C++ Engine Optimizations
** (Build 765779 — PIE ELF64)
**
** Single-TU unity driver including ordered modular .inc slices under
** dst/opt/linux/. Keeping all slices in one translation unit preserves
** static globals, static inline/always_inline inlining, RIP-relative -fPIC
** addressing, and target("no-sse") XMM purity with bit-identical codegen.
** See dst/opt/README.md for the subsystem / Opt-number index.
*/

#include "opt/linux/01_rvas_765779.inc"
#include "opt/linux/02_patch_infra.inc"
#include "opt/linux/03_unit_kernels_r22_r34.inc"
#include "opt/linux/04_unit_kernels_r19_r21_r29.inc"
#include "opt/linux/05_entity_postupdate_btadj.inc"
#include "opt/linux/06_guid_rm3_vismask.inc"
#include "opt/linux/07_netvar_dirty_bitset.inc"
#include "opt/linux/08_netvar_rbtree_and_events.inc"
#include "opt/linux/09_netvar_dispatch_tiles.inc"
#include "opt/linux/10_db_core_leaves.inc"
#include "opt/linux/11_db_specs_and_index_cache.inc"
#include "opt/linux/12_db_ext_leaves.inc"
#include "opt/linux/13_db_register_and_tvalue.inc"
#include "opt/linux/14_entity_lifecycle_empu.inc"
#include "opt/linux/15_spatial_findentities.inc"
#include "opt/linux/16_luna_proxies_sleep.inc"
#include "opt/linux/17a_wake_pacing.inc"
#include "opt/linux/17b_bt_step_st.inc"
#include "opt/linux/18_bullet_mt_narrowphase.inc"
#include "opt/linux/19a_bullet_mt_solver.inc"
#include "opt/linux/19b_bullet_mt_broadphase.inc"
#include "opt/linux/20a_transform_netvar_nodes.inc"
#include "opt/linux/20b_entity_add_spawn_io.inc"
#include "opt/linux/21_profiler_aba_init.inc"
