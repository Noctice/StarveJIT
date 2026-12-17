/*
** StarveJIT Win64 DST Dedicated Server Optimization Unit Tests
**
** Cross-compiled with x86_64-w64-mingw32-gcc and executed under Proton Wine,
** linking directly against lib/libstarvejit_win64.a and sj_dst_opt_win64_server.c
** (compiled with -DSTARVEJIT_WIN64_SRV_UNIT_TEST).
*/

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "lj_obj.h"
#include "sj_dst_opt_win64_server.h"


#include "server/01_harness_and_core.inc"
#include "server/02_rm3_bullet_and_spatial.inc"
#include "server/03_waves6_8_direct_and_spatial.inc"
#include "server/04_stream_b_sjshape_and_s31.inc"
#include "server/05_v117_waves12_15_and_r2.inc"

int main(void)
{
  printf("=== StarveJIT Win64 Dedicated Server Opt Wave 1–8 Unit Tests ===\n");
  test_msvc_layouts();
  test_bullet_adj();
  test_bullet_substeps_and_slab();
  test_mat4_sse2();
  test_string_hash();
  test_bsearch_kernels();
  test_win32_zip_index();
  test_live_win64_direct_bridge_jit();
  test_opt64a_leaf_guards();
  test_anim_manager_caches();
  test_multitag_and_pf_flags();
  test_rm3_clean_kernels();
  test_netvar_fast_kernels();
  test_rm3_v3_kernels();
  test_bullet_step_fast_kernels();
  test_bt_integ_fast_kernels();
  test_phys_setshape_fast_kernels();
  test_find_ent_sse2_tag_matcher();
  test_wave5_luna_and_db_guards();
  test_rm3_v4_full_pipeline_kernels();
  test_bt_phys_w5_kernels();
  test_opt21_phys_mask_inplace();
  test_opt22_bt_sync_motion_fast();
  test_opt23_rm3_vismask_fast();
  test_opt7_v2_and_opt8_v5_spatial_radix();
  test_wave6_direct_and_tvalue_kernels();
  test_opt24_map_num2_direct_bridge();
  test_opt25_classified_child_passthrough();
  test_opt26_findents_v5_bloom_and_cell_snap();
  test_opt28_rehash_and_idle_prefault();
  test_opt29_findents_v55_monotonic_and_pos_epoch();
  test_opt30_postupdate_entity_driven();
  test_opt31_rm3_preser_dirty_reset();
  test_opt32_wave12_hash_rgba_and_jit();
  test_stream_b_follower_abi_and_phys_opt64a();
  test_sjshape_opt64a_and_table_helpers();
  test_starvejit_n_fol_stop_and_starvejit_31_guards();
  test_v117_verifier3_abi_and_reentry_fixes();
  test_wave12_setpos_mworldpos_and_retire_uaf();
  test_wave15_p0_and_soundness_fixes();
  test_round2_track2a_win64();
  test_round3_dst_engine_win64();
  test_round6_dst_engine_win64();

  printf("\n=== Summary: %d/%d assertions passed (%d failed) ===\n",
         g_tests_run - g_tests_failed, g_tests_run, g_tests_failed);
  return g_tests_failed ? 1 : 0;
}
