/*
** Round 36 (STARVEJIT-31 Direct-Bridge Lua Re-entry Guards) unit tests for
** Linux server C++ engine opts (Build 765779 ELF64).
** Compiled & run by `make test-dst-opt` with -DSTARVEJIT=1 -DSTARVEJIT_OPT_UNIT_TEST=1
** and linked against sj_dst_opt_linux.c + libstarvejit.a.
*/

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "lj_obj.h"
#include "sj_dst_opt_linux.h"

/* New guard kernels & unit-test shims exported by sj_dst_opt_linux.c */
extern int sj_dir_ent_retire_is_nonreentrant_v2(const void *netcomp,
                                                const void *ch_beg,
                                                const void *ch_end,
                                                const void *fl_beg,
                                                const void *fl_end,
                                                int has_phys_waker);
extern int sj_dir_setpos_is_leaf_safe_v2(int ent_registered, int em_sleep_on,
                                         int has_parent, int has_platform_children,
                                         float dx, float dy, float dz,
                                         int has_phys, int phys_in_bullet,
                                         int phys_want_active, int phys_body_flag0);
extern int sj_dir_setparent_decide_v3(const void *ent,
                                      const void *cur_parent,
                                      const void *new_parent,
                                      uint8_t is_retired,
                                      int has_platform,
                                      int has_platform_children,
                                      uint8_t in_spatial_hash,
                                      int em_sleep_on,
                                      uint8_t can_sleep,
                                      uint8_t is_sleeping,
                                      int has_children,
                                      int same_spawn_tick);
extern int sj_opt_ut_ent_has_phys_waker(const uint8_t *ent);
extern int sj_opt_ut_ent_retire_check(const uint8_t *ent);
extern int sj_opt_ut_ent_setparent_check(const uint8_t *ent,
                                         const void *parent_ent,
                                         int allow_post_flush);
extern int sj_opt_ut_setpos_check_leaf_safe(const uint8_t *tr,
                                            const uint8_t *phys,
                                            float fx, float fy, float fz);
extern int sj_dir_setrot_is_leaf_safe(int has_platform_children,
                                      int has_phys,
                                      int phys_vel_safe);
extern int sj_opt_ut_setrot_check_leaf_safe(const uint8_t *tr);
extern int sj_opt_ut_setfaced_decide_linux(const uint8_t *tr, int faced);
extern int sj_dir_ent_flush_local_dirty_nv_decide(int has_ent,
                                                  int has_netcomp,
                                                  uint8_t has_dirty_nv);
extern int32_t sj_opt_ut_dir_ent_flush_local_dirty_nv(void *proxy);
extern int32_t sj_opt_ut_dir_ent_retire(void *proxy, void (*fn_ent_retire)(void *));
extern int     sj_opt_ut_luna_ent_retire(lua_State *L, void *proxy,
                                         void (*fn_ent_retire)(void *));
extern size_t   sj_opt_ut_pw_ro_batch_cache_len(void);
extern void     sj_opt_ut_pw_ro_setup(lua_State *L, const GCtab *ents,
                                      const void *stock_fn, const void *class_idx);
extern int      sj_opt_ut_pw_ro_comp_safe_cached(const GCtab *ct, int in_batch);
extern uint32_t sj_opt_ut_pw_ro_slot_for_mt(const GCtab *mt, uint8_t *out_state,
                                            uint32_t *out_gen, uint32_t *out_epoch);
extern int      sj_opt_ut_phys_can_skip_wake_ro(const uint8_t *comp, int in_batch);
extern void     sj_opt_ut_flush_batch_invalidate_lua(int empu_v2,
                                                     int *ents_verified_inout,
                                                     uint32_t *pw_epoch_out,
                                                     uint32_t *ew_epoch_out);
extern int      sj_opt_ut_wk_check_comp_ew(lua_State *L, const GCtab *comp,
                                           const void *class_idx, int in_batch,
                                           uint8_t *out_state);
extern int      sj_opt_ut_wk_check_components_shared_api(lua_State *L, int ents_idx,
                                                         uint32_t guid,
                                                         const void *class_idx,
                                                         int clear_first);
extern uint8_t  sj_opt_ut_ew_r12_state_for_mt(const GCtab *mt);
extern int      sj_opt_ut_luna_mt_matches(lua_State *L, const GCstr *cn_str,
                                          const GCtab *mt, int opt75d,
                                          const void *poison_reg_node);
extern int      sj_opt_ut_source_is_stock_script(const char *src, const char *rel);
extern int      sj_opt_ut_pw_check_components_cached(lua_State *L, int ents_idx,
                                                     uint32_t guid, int class_idx,
                                                     int empu_v2, int in_batch);
extern int      sj_opt_ut_try_skip_on_physics_wake(void *phys_comp, int in_batch,
                                                   int *pw_verified_inout,
                                                   int *ents_verified_inout,
                                                   int *ew_verified_inout,
                                                   int *es_verified_inout,
                                                   uint32_t *pw_epoch_out,
                                                   uint32_t *ew_epoch_out);
extern void     sj_opt_ut_bump_pw_lua_ran_seq(void);
extern void     sj_opt_ut_set_batch_ents_verified(int v);
extern void     sj_opt_ut_phys_update_active_hook(void *comp, uint8_t notify_lua,
                                                   void (*mock_orig)(void *, uint8_t),
                                                   int wake_skip_installed,
                                                   int in_defer, int empu_v2,
                                                   int *ents_verified_inout,
                                                   int *ew_verified_inout,
                                                   int *es_verified_inout,
                                                   uint32_t *pw_epoch_out,
                                                   uint32_t *ew_epoch_out);
extern int      sj_opt_ut_try_skip_on_entity_wake(const uint8_t *sim, uint32_t guid,
                                                  int in_batch,
                                                  int *ew_verified_inout,
                                                  int *ew_recheck_inout);
extern int      sj_opt_ut_try_skip_on_entity_sleep(const uint8_t *sim, uint32_t guid,
                                                   int in_batch,
                                                   int *es_verified_inout,
                                                   int *es_recheck_inout);
extern int      sj_opt_ut_batch_is_active(void);
extern int      sj_opt_ut_try_skip_pw_current_batch(void *phys_comp);
extern int      sj_opt_ut_phys_can_skip_sleep_ro_current_batch(const uint8_t *comp,
                                                               const void *ps_stock_fn);
extern int      sj_opt_ut_call_ent_intercept_in_batch(void *ent, int is_sleep,
                                                      void (*mock_lua_cb)(void *),
                                                      int *ents_v_inout,
                                                      int *ew_v_inout,
                                                      int *es_v_inout,
                                                      int *saw_batch_in_lua);
extern int      sj_opt_ut_flush_push_ents(lua_State *L);
extern int      sj_opt_ut_pw_discover_class_index(lua_State *L, int ents_idx, uint32_t guid);
extern void     sj_opt_ut_r5_pw_reset_state(void);
extern int      sj_opt_ut_r5_pw_ensure_state_ro_matches(lua_State *L);
extern void     sj_opt_ut_r5_shared_batch_begin(lua_State *L);
extern void     sj_opt_ut_r5_shared_batch_end(int *ents_v_out, int *pw_v_out,
                                              int *pw_rc_out, int *ew_v_out);
extern int      sj_opt_ut_r5_try_skip_pw_in_shared_batch(void *phys_comp,
                                                         int phase_a_r28,
                                                         int flush_fast,
                                                         int empu_v2);
extern int      sj_opt_ut_r5_try_skip_ew_in_shared_batch(const uint8_t *sim,
                                                         uint32_t guid,
                                                         int empu_v4,
                                                         int reset_wk_keys);
extern int      sj_opt_ut_try_skip_pw_capi_only(void *phys_comp, int in_batch,
                                                int pw_verified, int pw_recheck,
                                                int flush_fast, int empu_v2,
                                                int *pw_verified_out);
extern int      sj_opt_ut_try_skip_on_entity_mode(const uint8_t *sim, uint32_t guid,
                                                  int is_sleep, int in_batch,
                                                  int empu_v4, int empu_v2,
                                                  int reset_pw_class_idx,
                                                  int reset_wk_keys,
                                                  int *out_pw_class_found);

static int g_fail = 0;

#define CHECK(cond, msg) do { \
  if (!(cond)) { \
    fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
    g_fail++; \
  } \
} while (0)

typedef struct LinFakeComp {
  void   **vtbl;
  uint32_t type_id;
} LinFakeComp;

static uint32_t lin_fake_comp_get_tid(void *self)
{
  return ((const LinFakeComp *)self)->type_id;
}

static void test_retire_phys_waker_linux(void)
{
  void *fake_vtbl[10];
  LinFakeComp c_low, c_mid, c_waker, c_hi;
  void *comps[4];
  uint8_t ent[0x240];

  /* Pure kernel v2 */
  CHECK(sj_dir_ent_retire_is_nonreentrant_v2(NULL, NULL, NULL, NULL, NULL, 0) == 1,
        "retire_v2 clean without waker -> 1");
  CHECK(sj_dir_ent_retire_is_nonreentrant_v2(NULL, NULL, NULL, NULL, NULL, 1) == 0,
        "retire_v2 with cPhysicsWaker -> 0");

  /* Real Linux Build 765779 layout: mComponents at ent+0xd0/+0xd8,
     Itanium ABI GetTypeId() at vtable[+0x38] (slot 7), cPhysicsWaker == 0x248c82c7u. */
  memset(fake_vtbl, 0, sizeof(fake_vtbl));
  fake_vtbl[7] = (void *)lin_fake_comp_get_tid;
  c_low.vtbl   = fake_vtbl; c_low.type_id   = 0x10000000u;
  c_mid.vtbl   = fake_vtbl; c_mid.type_id   = 0x248c82c6u;
  c_waker.vtbl = fake_vtbl; c_waker.type_id = 0x248c82c7u;
  c_hi.vtbl    = fake_vtbl; c_hi.type_id    = 0x248c82c8u;

  memset(ent, 0, sizeof(ent));
  CHECK(sj_opt_ut_ent_has_phys_waker(ent) == 0, "empty mComponents -> no waker");
  CHECK(sj_opt_ut_ent_retire_check(ent) == 1, "clean entity safe to retire directly");

  comps[0] = &c_low; comps[1] = &c_mid; comps[2] = &c_hi;
  *(void **)(ent + 0xd0) = &comps[0];
  *(void **)(ent + 0xd8) = &comps[3];
  CHECK(sj_opt_ut_ent_has_phys_waker(ent) == 0, "sorted comps without waker -> 0");
  CHECK(sj_opt_ut_ent_retire_check(ent) == 1, "entity without waker safe to retire");

  /* Single cPhysicsWaker */
  comps[0] = &c_waker;
  *(void **)(ent + 0xd0) = &comps[0];
  *(void **)(ent + 0xd8) = &comps[1];
  CHECK(sj_opt_ut_ent_has_phys_waker(ent) == 1, "single cPhysicsWaker detected");
  CHECK(sj_opt_ut_ent_retire_check(ent) == 0, "Retire with single cPhysicsWaker MUST bail");

  /* cPhysicsWaker at middle/end of sorted vector */
  comps[0] = &c_low; comps[1] = &c_mid; comps[2] = &c_waker; comps[3] = &c_hi;
  *(void **)(ent + 0xd0) = &comps[0];
  *(void **)(ent + 0xd8) = &comps[4];
  CHECK(sj_opt_ut_ent_has_phys_waker(ent) == 1, "mid cPhysicsWaker detected via bsearch");
  CHECK(sj_opt_ut_ent_retire_check(ent) == 0, "Retire with mid cPhysicsWaker MUST bail");

  comps[0] = &c_low; comps[1] = &c_mid; comps[2] = &c_waker;
  *(void **)(ent + 0xd0) = &comps[0];
  *(void **)(ent + 0xd8) = &comps[3];
  CHECK(sj_opt_ut_ent_has_phys_waker(ent) == 1, "end cPhysicsWaker detected");
  CHECK(sj_opt_ut_ent_retire_check(ent) == 0, "Retire with end cPhysicsWaker MUST bail");
}

static void test_setpos_platform_children_linux(void)
{
  uint8_t tr[0x80], ent[0x240], child_ent[0x240], sim[0x100], em[0x240];
  void *plat_kids[2], *ent_kids[2], *grand_kids[2];

  /* Pure kernel v2 */
  CHECK(sj_dir_setpos_is_leaf_safe_v2(0, 0, 0, 1, 0.0f, 0.0f, 0.0f, 0, 0, 1, 0) == 0,
        "setpos_v2 platform children -> 0 even when unregistered & zero delta");
  CHECK(sj_dir_setpos_is_leaf_safe_v2(1, 1, 0, 0, 0.2f, 0.0f, 0.2f, 0, 0, 1, 0) == 1,
        "setpos_v2 no platform children & small delta -> 1");

  /* Real Linux Build 765779 layout:
     mPlatformChildren at ent+0x90/+0x98, mChildren at ent+0x70/+0x78,
     in_spatial_hash at ent[0x1b1], sim at ent+0xc8, em at sim+0xa0, em_sleep at em[0x220]. */
  memset(tr, 0, sizeof(tr));
  memset(ent, 0, sizeof(ent));
  memset(child_ent, 0, sizeof(child_ent));
  memset(sim, 0, sizeof(sim));
  memset(em, 0, sizeof(em));
  *(void **)(tr + 0x18) = ent;
  *(void **)(ent + 0xc8) = sim;
  *(void **)(sim + 0xa0) = em;
  ent[0x1b1] = 1; /* registered */
  em[0x220]  = 0; /* sleep off: platform children STILL trigger OnPhysicsSleep! */
  *(float *)(tr + 0x50) = 5.0f;

  plat_kids[0] = child_ent;
  *(void **)(ent + 0x90) = &plat_kids[0];
  *(void **)(ent + 0x98) = &plat_kids[1];
  CHECK(sj_opt_ut_setpos_check_leaf_safe(tr, NULL, 5.01f, 0.0f, 0.0f) == 0,
        "Linux SetPosition bails when ent+0x90 != ent+0x98 (platform children)");

  /* Clear platform children -> safe */
  *(void **)(ent + 0x98) = *(void **)(ent + 0x90);
  CHECK(sj_opt_ut_setpos_check_leaf_safe(tr, NULL, 5.01f, 0.0f, 0.0f) == 1,
        "Linux SetPosition succeeds when platform children empty");

  /* Normal leaf child -> still fast (1) */
  ent_kids[0] = child_ent;
  *(void **)(ent + 0x70) = &ent_kids[0];
  *(void **)(ent + 0x78) = &ent_kids[1];
  CHECK(sj_opt_ut_setpos_check_leaf_safe(tr, NULL, 5.01f, 0.0f, 0.0f) == 1,
        "Linux SetPosition with leaf child still takes direct path");

  /* Direct child with platform children -> MUST bail (0) */
  *(void **)(child_ent + 0x90) = &plat_kids[0];
  *(void **)(child_ent + 0x98) = &plat_kids[1];
  CHECK(sj_opt_ut_setpos_check_leaf_safe(tr, NULL, 5.01f, 0.0f, 0.0f) == 0,
        "Linux SetPosition bails when direct child has platform children");
  *(void **)(child_ent + 0x98) = *(void **)(child_ent + 0x90);

  /* Direct child with grandchildren -> conservative bail (0) */
  grand_kids[0] = ent;
  *(void **)(child_ent + 0x70) = &grand_kids[0];
  *(void **)(child_ent + 0x78) = &grand_kids[1];
  CHECK(sj_opt_ut_setpos_check_leaf_safe(tr, NULL, 5.01f, 0.0f, 0.0f) == 0,
        "Linux SetPosition bails when child subtree has grandchildren");
}

static void test_setparent_4_misses_linux(void)
{
  uint8_t ent[0x240], parent_ent[0x240], child_ent[0x240], sim[0x100], em[0x240];
  void *plat_kids[2], *ent_kids[2];
  memset(ent, 0, sizeof(ent));
  memset(parent_ent, 0, sizeof(parent_ent));

  /* Pure kernel v3 truth cases */
  CHECK(sj_dir_setparent_decide_v3(NULL, NULL, parent_ent, 0, 0, 0, 0, 1, 0, 0, 0, 0) == 0,
        "setparent_v3 NULL ent -> 0");
  CHECK(sj_dir_setparent_decide_v3(ent, parent_ent, parent_ent, 1, 1, 1, 1, 1, 1, 1, 1, 1) == 0,
        "setparent_v3 identical parent -> 0");
  CHECK(sj_dir_setparent_decide_v3(ent, NULL, ent, 0, 0, 0, 0, 0, 0, 0, 0, 0) == -1,
        "setparent_v3 self-parent -> -1");
  CHECK(sj_dir_setparent_decide_v3(ent, NULL, parent_ent, 1, 0, 0, 0, 0, 0, 0, 0, 0) == -1,
        "setparent_v3 mRetired != 0 -> -1");
  CHECK(sj_dir_setparent_decide_v3(ent, NULL, parent_ent, 0, 1, 0, 0, 0, 0, 0, 0, 0) == -1,
        "setparent_v3 has_platform != 0 -> -1");
  CHECK(sj_dir_setparent_decide_v3(ent, NULL, parent_ent, 0, 0, 1, 0, 0, 0, 0, 0, 0) == -1,
        "setparent_v3 has_platform_children != 0 -> -1");
  CHECK(sj_dir_setparent_decide_v3(ent, NULL, parent_ent, 0, 0, 0, 0, 1, 1, 1, 1, 1) == 1,
        "setparent_v3 unregistered clean -> 1");
  CHECK(sj_dir_setparent_decide_v3(ent, NULL, parent_ent, 0, 0, 0, 1, 0, 1, 1, 0, 1) == 1,
        "setparent_v3 registered em_sleep==0 leaf -> 1");
  CHECK(sj_dir_setparent_decide_v3(ent, NULL, parent_ent, 0, 0, 0, 1, 0, 0, 0, 1, 0) == -1,
        "setparent_v3 registered has_children -> -1");
  CHECK(sj_dir_setparent_decide_v3(ent, NULL, parent_ent, 0, 0, 0, 1, 1, 0, 0, 0, 1) == -1,
        "setparent_v3 same_spawn_tick == 1 -> -1");
  CHECK(sj_dir_setparent_decide_v3(ent, NULL, parent_ent, 0, 0, 0, 1, 1, 0, 0, 0, 0) == 1,
        "setparent_v3 awake leaf, !can_sleep, spawn_tick != current_tick -> 1");

  /* Real Linux Build 765779 struct offsets:
     mParent +0x88, mChildren +0x70/+0x78, mPlatformChildren +0x90/+0x98,
     mPlatform +0xa8, sim +0xc8, em sim+0xa0, em_sleep em+0x220,
     spawn_tick ent+0xfc, sim->current_tick sim+0xa8,
     is_sleeping ent[0x1ac], can_sleep ent[0x1ae], in_spatial_hash ent[0x1b1],
     mRetired ent[0x1f4]. */
  memset(ent, 0, sizeof(ent));
  memset(parent_ent, 0, sizeof(parent_ent));
  memset(child_ent, 0, sizeof(child_ent));
  memset(sim, 0, sizeof(sim));
  memset(em, 0, sizeof(em));
  *(void **)(ent + 0xc8) = sim;
  *(void **)(sim + 0xa0) = em;
  *(uint32_t *)(sim + 0xa8) = 500u; /* current_tick */
  *(uint32_t *)(ent + 0xfc) = 499u; /* spawn_tick != current_tick */
  ent[0x1b1] = 1; /* in_spatial_hash */
  em[0x220]  = 1; /* sleep enabled */

  /* Miss 1: ent+0xa8 != NULL (mPlatform) */
  *(void **)(ent + 0xa8) = child_ent;
  CHECK(sj_opt_ut_ent_setparent_check(ent, parent_ent, 1) == -1,
        "Linux SetParent bails when ent+0xa8 != NULL (mPlatform)");
  *(void **)(ent + 0xa8) = NULL;

  /* Miss 2: ent+0x90 != ent+0x98 (mPlatformChildren) */
  plat_kids[0] = child_ent;
  *(void **)(ent + 0x90) = &plat_kids[0];
  *(void **)(ent + 0x98) = &plat_kids[1];
  CHECK(sj_opt_ut_ent_setparent_check(ent, parent_ent, 1) == -1,
        "Linux SetParent bails when ent+0x90 != ent+0x98 (mPlatformChildren)");
  *(void **)(ent + 0x98) = *(void **)(ent + 0x90);

  /* Miss 3: ent[0x1f4] != 0 (mRetired) — NEVER fast-pathed! */
  ent[0x1f4] = 1;
  CHECK(sj_opt_ut_ent_setparent_check(ent, parent_ent, 1) == -1,
        "Linux SetParent bails when ent[0x1f4] != 0 (mRetired)");
  CHECK(sj_opt_ut_ent_setparent_check(ent, parent_ent, 0) == -1,
        "Linux SetParent (defer_r29=0) also bails when mRetired != 0");
  ent[0x1f4] = 0;

  /* Miss 4: ent+0xfc == sim+0xa8 (spawn_tick == current_tick) */
  *(uint32_t *)(ent + 0xfc) = 500u;
  CHECK(sj_opt_ut_ent_setparent_check(ent, parent_ent, 1) == -1,
        "Linux SetParent bails when spawn_tick (+0xfc) == sim->current_tick (+0xa8)");
  *(uint32_t *)(ent + 0xfc) = 499u;

  /* Children present when registered */
  ent_kids[0] = child_ent;
  *(void **)(ent + 0x70) = &ent_kids[0];
  *(void **)(ent + 0x78) = &ent_kids[1];
  CHECK(sj_opt_ut_ent_setparent_check(ent, parent_ent, 1) == -1,
        "Linux SetParent bails when registered entity has children");
  *(void **)(ent + 0x78) = *(void **)(ent + 0x70);

  /* All guards satisfied -> direct allowed (1) when defer_r29=1, bail (-1) when defer_r29=0 */
  CHECK(sj_opt_ut_ent_setparent_check(ent, parent_ent, 1) == 1,
        "Linux SetParent succeeds when all guards satisfied (defer_r29=1)");
  CHECK(sj_opt_ut_ent_setparent_check(ent, parent_ent, 0) == -1,
        "Linux SetParent bails post-flush when defer_r29=0");

  /* Pre-flush (in_spatial_hash == 0) allowed for both defer_r29=1 and defer_r29=0 */
  ent[0x1b1] = 0;
  CHECK(sj_opt_ut_ent_setparent_check(ent, parent_ent, 1) == 1,
        "Linux SetParent pre-flush allowed (defer_r29=1)");
  CHECK(sj_opt_ut_ent_setparent_check(ent, parent_ent, 0) == 1,
        "Linux SetParent pre-flush allowed (defer_r29=0)");
}

static void test_luaSJ_in_jit_api(void)
{
  lua_State *L = luaL_newstate();
  CHECK(L != NULL, "luaL_newstate for luaSJ_in_jit");
  if (!L) return;
  CHECK(luaSJ_in_jit(L) == 0, "luaSJ_in_jit(L) == 0 outside JIT");
  setmref(G(L)->jit_base, L->base);
  CHECK(luaSJ_in_jit(L) == 1, "luaSJ_in_jit(L) == 1 when jit_base != NULL");
  setmref(G(L)->jit_base, NULL);
  CHECK(luaSJ_in_jit(L) == 0, "luaSJ_in_jit(L) == 0 after clearing jit_base");
  lua_close(L);
}

static void test_v117_setrot_and_setfaced_linux(void)
{
  uint8_t tr[0x200], ent[0x240], child_ent[0x240], phys[0x100], waker[0x80];
  void *plat_kids[2];

  /* Pure kernel truth table */
  CHECK(sj_dir_setrot_is_leaf_safe(0, 0, 1) == 1, "setrot kernel: safe no-phys -> 1");
  CHECK(sj_dir_setrot_is_leaf_safe(0, 1, 1) == 1, "setrot kernel: safe phys -> 1");
  CHECK(sj_dir_setrot_is_leaf_safe(1, 0, 1) == 0, "setrot kernel: platform children -> 0");
  CHECK(sj_dir_setrot_is_leaf_safe(0, 1, 0) == 0, "setrot kernel: enabled phys waker -> 0");
  CHECK(sj_dir_setrot_is_leaf_safe(1, 1, 0) == 0, "setrot kernel: both hazards -> 0");

  /* Real Linux Build 765779 struct layout:
     tr+0x18 ent, tr+0x28 phys, tr+0x194 facing_model,
     ent+0x90/+0x98 mPlatformChildren, phys+0x20 waker, waker[0x68] enabled. */
  memset(tr, 0, sizeof(tr));
  memset(ent, 0, sizeof(ent));
  memset(child_ent, 0, sizeof(child_ent));
  memset(phys, 0, sizeof(phys));
  memset(waker, 0, sizeof(waker));
  *(void **)(tr + 0x18) = ent;

  CHECK(sj_opt_ut_setrot_check_leaf_safe(tr) == 1,
        "Linux SetRotation safe entity (no phys) -> 1");

  *(void **)(tr + 0x28) = phys;
  CHECK(sj_opt_ut_setrot_check_leaf_safe(tr) == 1,
        "Linux SetRotation safe entity (phys, NULL waker) -> 1");

  *(void **)(phys + 0x20) = waker;
  waker[0x68] = 0u;
  CHECK(sj_opt_ut_setrot_check_leaf_safe(tr) == 1,
        "Linux SetRotation safe entity (phys, disabled waker) -> 1");

  waker[0x68] = 1u;
  CHECK(sj_opt_ut_setrot_check_leaf_safe(tr) == 0,
        "Linux SetRotation with enabled cPhysicsWaker (waker[0x68]!=0) -> 0");
  waker[0x68] = 0u;

  plat_kids[0] = child_ent;
  *(void **)(ent + 0x90) = &plat_kids[0];
  *(void **)(ent + 0x98) = &plat_kids[1];
  CHECK(sj_opt_ut_setrot_check_leaf_safe(tr) == 0,
        "Linux SetRotation with mPlatformChildren (ent+0x90!=ent+0x98) -> 0");
  *(void **)(ent + 0x98) = *(void **)(ent + 0x90);

  *(void **)(tr + 0x18) = NULL;
  CHECK(sj_opt_ut_setrot_check_leaf_safe(tr) == 0,
        "Linux SetRotation NULL ent -> 0");
  *(void **)(tr + 0x18) = ent;

  /* SetFacingModel: unchanged (+0x194 == faced) -> 0 no-op even with hazards;
     changed checks SetRotation leaf safety (1 = safe, -1 = bail). */
  *(int32_t *)(tr + 0x194) = 1; /* FourFaced */
  *(void **)(ent + 0x90) = &plat_kids[0];
  *(void **)(ent + 0x98) = &plat_kids[1];
  waker[0x68] = 1u;
  CHECK(sj_opt_ut_setfaced_decide_linux(tr, 1) == 0,
        "Linux SetFacingModel unchanged mode -> 0 no-op even with hazards");

  waker[0x68] = 0u;
  CHECK(sj_opt_ut_setfaced_decide_linux(tr, 3) == -1,
        "Linux SetFacingModel changed mode with mPlatformChildren -> -1");
  *(void **)(ent + 0x98) = *(void **)(ent + 0x90);

  waker[0x68] = 1u;
  CHECK(sj_opt_ut_setfaced_decide_linux(tr, 3) == -1,
        "Linux SetFacingModel changed mode with enabled cPhysicsWaker -> -1");
  waker[0x68] = 0u;

  CHECK(sj_opt_ut_setfaced_decide_linux(tr, 3) == 1,
        "Linux SetFacingModel changed mode on safe entity -> 1");
}

static void test_v117_flush_local_dirty_nv_linux(void)
{
  uint8_t proxy[0x20], ent[0x240], sim[0x100], netcomp[0x40];

  /* Pure kernel truth table */
  CHECK(sj_dir_ent_flush_local_dirty_nv_decide(0, 0, 0) == 0, "flush_nv: no ent -> 0");
  CHECK(sj_dir_ent_flush_local_dirty_nv_decide(0, 1, 1) == 0, "flush_nv: no ent -> 0");
  CHECK(sj_dir_ent_flush_local_dirty_nv_decide(1, 0, 1) == 0, "flush_nv: no netcomp -> 0");
  CHECK(sj_dir_ent_flush_local_dirty_nv_decide(1, 1, 0) == 0, "flush_nv: clean nv -> 0");
  CHECK(sj_dir_ent_flush_local_dirty_nv_decide(1, 1, 1) == -1, "flush_nv: dirty nv -> -1 bailout");

  /* Real Linux Build 765779 EntityProxy + cEntity layout:
     proxy+0x00 ent, proxy+0x08 sim, proxy+0x10 guid, proxy+0x14 step;
     sim+0xa8 step; ent+0x08 guid, ent+0x1b8 netcomp, ent[0x1b3] has_dirty_nv. */
  memset(proxy, 0, sizeof(proxy));
  memset(ent, 0, sizeof(ent));
  memset(sim, 0, sizeof(sim));
  memset(netcomp, 0, sizeof(netcomp));
  *(void **)(proxy + 0x00) = ent;
  *(void **)(proxy + 0x08) = sim;
  *(uint32_t *)(proxy + 0x10) = 77u;
  *(uint32_t *)(proxy + 0x14) = 10u;
  *(uint32_t *)(sim + 0xa8)   = 10u;
  *(uint32_t *)(ent + 0x08)   = 77u;

  /* No netcomp -> fast leaf no-op (0) even if dirty flag set */
  ent[0x1b3] = 1u;
  CHECK(sj_opt_ut_dir_ent_flush_local_dirty_nv(proxy) == 0,
        "Linux FlushLocalDirtyNetVars without netcomp -> 0 no-op");

  /* Netcomp present, clean -> fast leaf no-op (0) */
  *(void **)(ent + 0x1b8) = netcomp;
  ent[0x1b3] = 0u;
  CHECK(sj_opt_ut_dir_ent_flush_local_dirty_nv(proxy) == 0,
        "Linux FlushLocalDirtyNetVars clean entity -> 0 no-op");

  /* Netcomp present AND dirty -> MUST bail (-1) so stock 0x1afc00 -> 0x1ae2e0 runs outside JIT! */
  ent[0x1b3] = 1u;
  CHECK(sj_opt_ut_dir_ent_flush_local_dirty_nv(proxy) == -1,
        "Linux FlushLocalDirtyNetVars dirty entity -> -1 bailout");

  /* Invalid/NULL proxy entity -> 0 no-op */
  *(void **)(proxy + 0x00) = NULL;
  CHECK(sj_opt_ut_dir_ent_flush_local_dirty_nv(proxy) == 0,
        "Linux FlushLocalDirtyNetVars NULL ent -> 0 no-op");
}

static int        g_w12_lin_retire_calls = 0;
static void      *g_w12_lin_retire_last_ent = NULL;
static lua_State *g_w12_lin_grow_L = NULL;
static int        g_w12_lin_saw_self_rooted = 0;

static void w12_lin_mock_ent_retire(void *ent)
{
  g_w12_lin_retire_calls++;
  g_w12_lin_retire_last_ent = ent;
  if (g_w12_lin_grow_L) {
    if (lua_gettop(g_w12_lin_grow_L) >= 1 && lua_isuserdata(g_w12_lin_grow_L, 1))
      g_w12_lin_saw_self_rooted = 1;
    (void)lua_checkstack(g_w12_lin_grow_L, 2000);
  }
}

static int w12_lin_luna_retire_cfunc(lua_State *L)
{
  void *proxy = lua_touserdata(L, lua_upvalueindex(1));
  return sj_opt_ut_luna_ent_retire(L, proxy, w12_lin_mock_ent_retire);
}

static void test_wave12_starvejit_2r_and_setpos_linux(void)
{
  uint8_t proxy[0x20], ent[0x240], sim[0x100], gs[0x60];
  uint8_t tr[0x100], em[0x260];

  /* 1. Verify Linux sj_setpos_safe uses mWorldPos (+0x50..0x58), NOT mLocalPos (+0x38..0x40) */
  memset(tr, 0, sizeof(tr));
  memset(ent, 0, sizeof(ent));
  memset(sim, 0, sizeof(sim));
  memset(em, 0, sizeof(em));
  *(void **)(tr + 0x18) = ent;
  *(void **)(ent + 0xc8) = sim;
  *(void **)(sim + 0xa0) = em;
  ent[0x1b1] = 1u; /* registered */
  em[0x220]  = 1u; /* sleep enabled */
  *(float *)(tr + 0x38) = 10.0f;  *(float *)(tr + 0x40) = 20.0f;
  *(float *)(tr + 0x50) = 100.0f; *(float *)(tr + 0x58) = 200.0f;
  CHECK(sj_opt_ut_setpos_check_leaf_safe(tr, NULL, 10.1f, 0.0f, 20.1f) == 0,
        "Linux setpos_safe rejects dsq_local<=1 when dsq_world>1");
  CHECK(sj_opt_ut_setpos_check_leaf_safe(tr, NULL, 100.1f, 0.0f, 200.1f) == 1,
        "Linux setpos_safe accepts dsq_world<=1 regardless of mLocalPos");

  /* 2. Direct-Bridge Linux Entity:Retire same-tick stale-proxy guard (STARVEJIT-2R) */
  memset(proxy, 0, sizeof(proxy));
  memset(ent, 0, sizeof(ent));
  memset(sim, 0, sizeof(sim));
  memset(gs, 0, sizeof(gs));
  *(void **)(sim + 0xe0) = gs;
  *(uint32_t *)(gs + 0x38) = 1u;
  *(uint32_t *)(sim + 0xa8) = 50u; /* same tick as proxy->cached_step (+0x14) */
  *(void **)(proxy + 0x00) = ent;
  *(void **)(proxy + 0x08) = sim;
  *(uint32_t *)(proxy + 0x10) = 42u;
  *(uint32_t *)(proxy + 0x14) = 50u;

  /* Same-tick freed entity (mGUID == 0xffffffff) -> blocked & proxy nulled */
  *(uint32_t *)(ent + 0x08) = 0xffffffffu;
  g_w12_lin_retire_calls = 0; g_w12_lin_grow_L = NULL;
  CHECK(sj_opt_ut_dir_ent_retire(proxy, w12_lin_mock_ent_retire) == 0 &&
        g_w12_lin_retire_calls == 0 && *(void **)(proxy + 0x00) == NULL,
        "Linux DB Retire: same-tick freed entity (mGUID=-1) blocked & proxy nulled");

  /* Same-tick slot-reused entity (mGUID == 99 != 42) -> blocked & proxy nulled */
  *(void **)(proxy + 0x00) = ent;
  *(uint32_t *)(ent + 0x08) = 99u;
  CHECK(sj_opt_ut_dir_ent_retire(proxy, w12_lin_mock_ent_retire) == 0 &&
        g_w12_lin_retire_calls == 0 && *(void **)(proxy + 0x00) == NULL,
        "Linux DB Retire: same-tick slot-reuse mismatch blocked & proxy nulled");

  /* Same-tick live entity (mGUID == 42) -> succeeds */
  *(void **)(proxy + 0x00) = ent;
  *(uint32_t *)(ent + 0x08) = 42u;
  CHECK(sj_opt_ut_dir_ent_retire(proxy, w12_lin_mock_ent_retire) == 0 &&
        g_w12_lin_retire_calls == 1 && g_w12_lin_retire_last_ent == (void *)ent,
        "Linux DB Retire: live entity succeeds");

  /* A-06: Direct-Bridge Entity:Retire skips when sim->mGameState (+0xe0)->+0x38 == 2 */
  *(uint32_t *)(gs + 0x38) = 2u;
  CHECK(sj_opt_ut_dir_ent_retire(proxy, w12_lin_mock_ent_retire) == 0 &&
        g_w12_lin_retire_calls == 1,
        "A-06 Linux DB Retire: skips cleanly when game state == 2");
  *(uint32_t *)(gs + 0x38) = 1u;

  /* 3. Luna-thunk Linux Entity:Retire (stale, extra args, state==2 skip, stack growth) */
  {
    lua_State *L = luaL_newstate();
    CHECK(L != NULL, "luaL_newstate for Linux Luna Retire test");
    if (L) {
      lua_pushlightuserdata(L, proxy);
      lua_pushcclosure(L, w12_lin_luna_retire_cfunc, 1);
      lua_setglobal(L, "lin_retire");
      (void)lua_newuserdata(L, 0x18u);
      lua_setglobal(L, "lin_self");

      /* Freed same-tick -> blocked & nulled */
      *(void **)(proxy + 0x00) = ent;
      *(uint32_t *)(ent + 0x08) = 0xffffffffu;
      g_w12_lin_retire_calls = 0; g_w12_lin_grow_L = NULL;
      lua_getglobal(L, "lin_retire");
      lua_getglobal(L, "lin_self");
      lua_call(L, 1, 0);
      CHECK(g_w12_lin_retire_calls == 0 && *(void **)(proxy + 0x00) == NULL &&
            lua_gettop(L) == 0,
            "Linux Luna Retire: same-tick freed entity blocked & proxy nulled");

      /* Slot-reuse mismatch WITH extra args -> blocked & nulled */
      *(void **)(proxy + 0x00) = ent;
      *(uint32_t *)(ent + 0x08) = 99u;
      lua_getglobal(L, "lin_retire");
      lua_getglobal(L, "lin_self");
      lua_pushinteger(L, 123);
      lua_pushliteral(L, "extra");
      lua_call(L, 3, 0);
      CHECK(g_w12_lin_retire_calls == 0 && *(void **)(proxy + 0x00) == NULL &&
            lua_gettop(L) == 0,
            "Linux Luna Retire: extra-arg slot-reuse mismatch blocked & proxy nulled");

      /* state == 2 -> skipped cleanly */
      *(void **)(proxy + 0x00) = ent;
      *(uint32_t *)(ent + 0x08) = 42u;
      *(uint32_t *)(gs + 0x38) = 2u;
      lua_getglobal(L, "lin_retire");
      lua_getglobal(L, "lin_self");
      lua_call(L, 1, 0);
      CHECK(g_w12_lin_retire_calls == 0 && lua_gettop(L) == 0,
            "Linux Luna Retire: skips when game state == 2");
      *(uint32_t *)(gs + 0x38) = 1u;

      /* Live entity WITH extra args + stack reallocation inside fn_ent_retire! */
      g_w12_lin_grow_L = L; g_w12_lin_saw_self_rooted = 0;
      lua_getglobal(L, "lin_retire");
      lua_getglobal(L, "lin_self");
      lua_pushinteger(L, 7);
      lua_call(L, 2, 0);
      g_w12_lin_grow_L = NULL;
      CHECK(g_w12_lin_retire_calls == 1 && g_w12_lin_retire_last_ent == (void *)ent &&
            g_w12_lin_saw_self_rooted == 1 && lua_gettop(L) == 0,
            "Linux Luna Retire: live extra-arg call roots self & survives stack growth");

      lua_close(L);
    }
  }
}

/* =========================================================================
** Wave 15 Linux P0/P1/P2 Regression Tests:
**   - DST P0-1: RO batch MT cache sized to 256 (slots 64..255 safe)
**   - DST P0-2: LunaThunk cached registry Node UAF on lj_tab_resize (opt75d=0 & 1)
**   - DST P0-3: Canonical component-MT encoding 1=SAFE / 2=UNSAFE / 3=PROP parity
**   - A-01/A-02/A-03/A-05/A-16: batch scope, O(1) epoch invalidation, ents_verified
**     reset, Ents metatable on missing GUID, normalized mainfunctions.lua, comp._ bail
** ========================================================================= */
static void test_wave15_p0_and_soundness_linux(void)
{
  /* 1. DST P0-1: Batch MT cache size == 256 and slots 64..255 work cleanly */
  CHECK(sj_opt_ut_pw_ro_batch_cache_len() == 256u,
        "P0-1: g_pw_ro_batch_mt_ptrs has 256 slots (matching SJ_PS_RO_MT_CACHE_SIZE)");

  {
    lua_State *L = luaL_newstate();
    CHECK(L != NULL, "luaL_newstate for Wave 15 Linux tests");
    if (L) {
      const GCtab *ents_t;
      const void *stock_pw_fn;
      const void *class_idx_fn;
      int i, high_slots_hit = 0;

      luaL_openlibs(L);

      CHECK(luaL_dostring(L,
          "Ents = {}\n"
          "function OnPhysicsWake(guid) end\n"
          "function ClassIndex(t, k) local p = rawget(t, '_')[k]; if p ~= nil then return p[1] end return getmetatable(t)[k] end\n"
          "ALL_COMPS = {}\n"
          "for i = 1, 320 do\n"
          "  local mt = {}; mt.__index = mt\n"
          "  local c = setmetatable({}, mt)\n"
          "  ALL_COMPS[i] = { c = c, mt = mt }\n"
          "end\n") == 0,
          "P0-1: build 320 component classes");

      lua_getglobal(L, "Ents");
      ents_t = tabV(L->top - 1);
      lua_pop(L, 1);
      lua_getglobal(L, "OnPhysicsWake");
      stock_pw_fn = (const void *)funcV(L->top - 1);
      lua_pop(L, 1);
      lua_getglobal(L, "ClassIndex");
      class_idx_fn = (const void *)funcV(L->top - 1);
      lua_pop(L, 1);

      sj_opt_ut_pw_ro_setup(L, ents_t, stock_pw_fn, class_idx_fn);

      lua_getglobal(L, "ALL_COMPS");
      for (i = 1; i <= 320; i++) {
        const GCtab *ct, *mt;
        uint8_t st = 0u;
        uint32_t gen = 0u, ep = 0u, slot;
        lua_rawgeti(L, -1, i);
        lua_getfield(L, -1, "c");
        ct = tabV(L->top - 1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "mt");
        mt = tabV(L->top - 1);
        lua_pop(L, 2);
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(ct, 1) == 1,
              "P0-1: plain safe component returns 1 in batch");
        slot = sj_opt_ut_pw_ro_slot_for_mt(mt, &st, &gen, &ep);
        CHECK(slot < 256u && st == 1u && gen == ep,
              "P0-1: slot < 256 populated with SAFE(1) & current epoch");
        if (slot >= 64u)
          high_slots_hit++;
      }
      lua_pop(L, 1);
      CHECK(high_slots_hit >= 100,
            "P0-1: exercised >= 100 cache writes into indices 64..255 cleanly");

      /* 2. A-01 & A-02: Outside-batch NULL vs inside-batch O(1) epoch invalidation */
      CHECK(luaL_dostring(L,
          "MT_MUT = {}; MT_MUT.__index = MT_MUT\n"
          "C_MUT = setmetatable({}, MT_MUT)\n") == 0,
          "A-01: build mutable component MT");
      {
        const GCtab *c_mut, *mt_mut;
        uint32_t ep_pw0 = 0u, ep_ew0 = 0u, ep_pw1 = 0u, ep_ew1 = 0u;
        uint8_t st = 0u;
        int ents_v = 1;

        lua_getglobal(L, "C_MUT");
        c_mut = tabV(L->top - 1);
        lua_pop(L, 1);
        lua_getglobal(L, "MT_MUT");
        mt_mut = tabV(L->top - 1);
        lua_pop(L, 1);

        /* Warm batch cache as SAFE (1) for both PW RO and EW WK */
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_mut, 1) == 1,
              "A-01: PW RO caches MT_MUT as SAFE inside batch");
        (void)sj_opt_ut_pw_ro_slot_for_mt(mt_mut, &st, NULL, &ep_pw0);
        CHECK(st == 1u, "A-01: PW RO state == 1 (SAFE)");
        CHECK(sj_opt_ut_wk_check_comp_ew(L, c_mut, class_idx_fn, 1, &st) == 1 && st == 1u,
              "A-01: EW WK caches MT_MUT as SAFE(1) inside batch");

        /* Lua adds OnPhysicsWake & OnEntityWake to MT_MUT */
        CHECK(luaL_dostring(L,
            "MT_MUT.OnPhysicsWake = function() end\n"
            "MT_MUT.OnEntityWake  = function() end\n") == 0,
            "A-01: mutate MT_MUT in Lua");

        /* Outside batch (in_batch=0 -> NULL cache): MUST immediately return 0! */
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_mut, 0) == 0,
              "A-01: outside-batch PW RO ignores stale batch cache and observes mutation");
        CHECK(sj_opt_ut_wk_check_comp_ew(L, c_mut, class_idx_fn, 0, NULL) == 0,
              "A-01: outside-batch EW WK ignores stale batch cache and observes mutation");

        /* Inside batch after sj_flush_batch_invalidate_lua(empu_v2=1):
           A-02 clears ents_verified=0, A-01 bumps epochs O(1) without memset! */
        sj_opt_ut_flush_batch_invalidate_lua(1, &ents_v, &ep_pw1, &ep_ew1);
        CHECK(ents_v == 0, "A-02: sj_flush_batch_invalidate_lua(empu_v2=1) clears ents_verified=0");
        CHECK(ep_pw1 != ep_pw0, "A-01: PW RO batch epoch bumped O(1)");
        CHECK(ep_ew1 > 1u || ep_ew1 != ep_ew0, "A-01: EW R12 batch epoch bumped O(1)");
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_mut, 1) == 0,
              "A-01: in-batch PW RO immediately observes OnPhysicsWake after epoch bump");
        CHECK(sj_opt_ut_wk_check_comp_ew(L, c_mut, class_idx_fn, 1, &st) == 0 && st == 2u,
              "A-01/P0-3: in-batch EW WK immediately observes OnEntityWake & stores UNSAFE(2)");
      }

      /* 3. P0-3 & A-16: Canonical 1=SAFE / 2=UNSAFE / 3=PROP parity + comp._ bail */
      CHECK(luaL_dostring(L,
          "MT_UNSAFE = { OnPhysicsWake = function() end, OnEntityWake = function() end }\n"
          "MT_UNSAFE.__index = MT_UNSAFE\n"
          "C_UNSAFE = setmetatable({}, MT_UNSAFE)\n"
          "MT_PROP = { __index = ClassIndex }\n"
          "C_PROP_OK     = setmetatable({ _ = {} }, MT_PROP)\n"
          "C_PROP_HAS    = setmetatable({ _ = { OnPhysicsWake = { function() end }, OnEntityWake = { function() end } } }, MT_PROP)\n"
          "C_PROP_NIL_U  = setmetatable({}, MT_PROP)\n"
          "C_PROP_NUM_U  = setmetatable({ _ = 42 }, MT_PROP)\n"
          "Ents[701] = { components = { u = C_UNSAFE } }\n"
          "Ents[702] = { components = { p = C_PROP_OK } }\n"
          "Ents[703] = { components = { p = C_PROP_HAS } }\n") == 0,
          "P0-3/A-16: build unsafe & Class(props) components");
      {
        const GCtab *c_unsafe, *c_prop_ok, *c_prop_has, *c_prop_nil, *c_prop_num;
        uint8_t st = 0u;
        int ents_idx;

        lua_getglobal(L, "C_UNSAFE");    c_unsafe   = tabV(L->top - 1); lua_pop(L, 1);
        lua_getglobal(L, "C_PROP_OK");   c_prop_ok  = tabV(L->top - 1); lua_pop(L, 1);
        lua_getglobal(L, "C_PROP_HAS");  c_prop_has = tabV(L->top - 1); lua_pop(L, 1);
        lua_getglobal(L, "C_PROP_NIL_U");c_prop_nil = tabV(L->top - 1); lua_pop(L, 1);
        lua_getglobal(L, "C_PROP_NUM_U");c_prop_num = tabV(L->top - 1); lua_pop(L, 1);

        /* P0-3: UNSAFE -> 2u, PROP -> 3u in BOTH PW RO and EW WK */
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_unsafe, 1) == 0,
              "P0-3: PW RO rejects C_UNSAFE");
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_prop_ok, 1) == 1,
              "P0-3: PW RO accepts C_PROP_OK (comp._ = {})");
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_prop_has, 1) == 0,
              "P0-3: PW RO rejects C_PROP_HAS (comp._.OnPhysicsWake != nil)");

        /* A-16: Missing or non-table comp._ MUST bail (return 0) in cached AND uncached paths! */
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_prop_nil, 1) == 0,
              "A-16: PW RO cached bails on Class(props) with missing comp._");
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_prop_nil, 0) == 0,
              "A-16: PW RO uncached bails on Class(props) with missing comp._");
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_prop_num, 1) == 0,
              "A-16: PW RO cached bails on Class(props) with non-table comp._");
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_prop_num, 0) == 0,
              "A-16: PW RO uncached bails on Class(props) with non-table comp._");

        CHECK(sj_opt_ut_wk_check_comp_ew(L, c_unsafe, class_idx_fn, 1, &st) == 0 && st == 2u,
              "P0-3: EW WK caches C_UNSAFE as 2u (UNSAFE)");
        CHECK(sj_opt_ut_wk_check_comp_ew(L, c_prop_ok, class_idx_fn, 1, &st) == 1 && st == 3u,
              "P0-3: EW WK caches C_PROP_OK as 3u (PROP)");
        CHECK(sj_opt_ut_wk_check_comp_ew(L, c_prop_has, class_idx_fn, 1, &st) == 0 && st == 3u,
              "P0-3: EW WK rejects C_PROP_HAS via state 3u (PROP)");
        CHECK(sj_opt_ut_wk_check_comp_ew(L, c_prop_nil, class_idx_fn, 1, NULL) == 0 &&
              sj_opt_ut_wk_check_comp_ew(L, c_prop_nil, class_idx_fn, 0, NULL) == 0 &&
              sj_opt_ut_wk_check_comp_ew(L, c_prop_num, class_idx_fn, 1, NULL) == 0,
              "A-16: EW WK cached & uncached bail when comp._ is nil or non-table");

        /* P0-3 Cross-check: starvejit_check_components_no_field reading the EXACT cache
           populated by sj_wk_check_comp_no_method_gctab (and vice versa!) */
        lua_getglobal(L, "Ents");
        ents_idx = lua_gettop(L);
        CHECK(sj_opt_ut_wk_check_components_shared_api(L, ents_idx, 701u, class_idx_fn, 0) == 0,
              "P0-3 parity: VM API reads state 2u (UNSAFE) written by Linux WK and returns 0");
        CHECK(sj_opt_ut_wk_check_components_shared_api(L, ents_idx, 702u, class_idx_fn, 0) == 1,
              "P0-3 parity: VM API reads state 3u (PROP) written by Linux WK and returns 1");
        CHECK(sj_opt_ut_wk_check_components_shared_api(L, ents_idx, 703u, class_idx_fn, 0) == 0,
              "P0-3 parity: VM API reads state 3u (PROP) with comp._.OnEntityWake and returns 0");
        /* Reverse direction: VM API writes fresh cache -> assert exact raw state bytes! */
        CHECK(sj_opt_ut_wk_check_components_shared_api(L, ents_idx, 701u, class_idx_fn, 1) == 0,
              "P0-3 reverse: VM API writes UNSAFE(2) cleanly");
        CHECK(sj_opt_ut_ew_r12_state_for_mt(tabref(c_unsafe->metatable)) == 2u,
              "P0-3 reverse: VM API stored exact canonical 2u (UNSAFE) in g_ew_r12_mt_states");
        CHECK(sj_opt_ut_wk_check_components_shared_api(L, ents_idx, 702u, class_idx_fn, 0) == 1,
              "P0-3 reverse: VM API writes PROP(3) cleanly");
        CHECK(sj_opt_ut_ew_r12_state_for_mt(tabref(c_prop_ok->metatable)) == 3u,
              "P0-3 reverse: VM API stored exact canonical 3u (PROP) in g_ew_r12_mt_states");
        CHECK(sj_opt_ut_wk_check_comp_ew(L, c_unsafe, class_idx_fn, 1, &st) == 0 && st == 2u,
              "P0-3 reverse: Linux WK observes UNSAFE(2) cleanly");
        CHECK(sj_opt_ut_wk_check_comp_ew(L, c_prop_ok, class_idx_fn, 1, &st) == 1 && st == 3u,
              "P0-3 reverse: Linux WK observes PROP(3) cleanly");
        lua_pop(L, 1);
      }

      /* 4. A-03: Ents metatable check inside cold missing-GUID branch */
      {
        uint8_t fake_sim[0x100], fake_ent[0x100], fake_comp[0x40];
        memset(fake_sim, 0, sizeof(fake_sim));
        memset(fake_ent, 0, sizeof(fake_ent));
        memset(fake_comp, 0, sizeof(fake_comp));
        *(lua_State **)(fake_sim + 0xd8) = L;
        *(uint32_t *)(fake_ent + 0x08) = 999999u; /* Missing GUID in Ents */
        *(void **)(fake_ent + 0xc8) = fake_sim;
        *(void **)(fake_comp + 0x18) = fake_ent;

        CHECK(sj_opt_ut_phys_can_skip_wake_ro(fake_comp, 0) == 1,
              "A-03: missing GUID skips when Ents has no metatable");
        CHECK(luaL_dostring(L, "setmetatable(Ents, { __index = function() return nil end })") == 0,
              "A-03: attach metatable to Ents");
        CHECK(sj_opt_ut_phys_can_skip_wake_ro(fake_comp, 0) == 0,
              "A-03: missing GUID bails to Lua when Ents has a metatable");
        CHECK(luaL_dostring(L, "setmetatable(Ents, nil)") == 0,
              "A-03: clear Ents metatable");
      }

      /* 5. DST P0-2: Linux LunaThunk cached registry Node UAF safety (opt75d=1 AND opt75d=0) */
      {
        const GCstr *cn_str;
        const GCtab *ent_mt, *other_mt;
        int opt_mode;

        luaL_newmetatable(L, "Entity");
        ent_mt = tabV(L->top - 1);
        lua_pop(L, 1);
        lua_pushliteral(L, "Entity");
        cn_str = strV(L->top - 1);
        (void)luaL_ref(L, LUA_REGISTRYINDEX);

        for (opt_mode = 0; opt_mode <= 1; opt_mode++) {
          (void)sj_opt_ut_luna_mt_matches(L, NULL, NULL, opt_mode, NULL); /* reset */
          CHECK(sj_opt_ut_luna_mt_matches(L, cn_str, ent_mt, opt_mode, NULL) == 1,
                "P0-2 Linux: cold Luna MT match succeeds");
          CHECK(sj_opt_ut_luna_mt_matches(L, cn_str, ent_mt, opt_mode, NULL) == 1,
                "P0-2 Linux: warm Luna MT match succeeds");
          /* Poison cached_reg_node to unmapped 0xdeadbeef while hmask matches! */
          CHECK(sj_opt_ut_luna_mt_matches(L, cn_str, ent_mt, opt_mode,
                                          (const void *)(uintptr_t)0xdeadbeefULL) == 1,
                "P0-2 Linux: poisoned cached_reg_node safely re-probes without UAF");
          /* Force real lj_tab_resize on LUA_REGISTRYINDEX */
          for (i = 0; i < 600; i++) {
            char kbuf[40];
            snprintf(kbuf, sizeof(kbuf), "w15_lin_reg_%d_%d", opt_mode, i);
            lua_pushinteger(L, i);
            lua_setfield(L, LUA_REGISTRYINDEX, kbuf);
          }
          CHECK(sj_opt_ut_luna_mt_matches(L, cn_str, ent_mt, opt_mode, NULL) == 1,
                "P0-2 Linux: survives 600-key lj_tab_resize on registry");
        }
        /* Replace registry["Entity"] -> rejects old MT, accepts new MT */
        lua_newtable(L);
        other_mt = tabV(L->top - 1);
        lua_setfield(L, LUA_REGISTRYINDEX, "Entity");
        CHECK(sj_opt_ut_luna_mt_matches(L, cn_str, ent_mt, 1, NULL) == 0 &&
              sj_opt_ut_luna_mt_matches(L, cn_str, ent_mt, 0, NULL) == 0 &&
              sj_opt_ut_luna_mt_matches(L, cn_str, other_mt, 1, NULL) == 1,
              "P0-2 Linux: rejects stale MT and accepts replaced registry MT");
      }

      /* 6. A-05: Exact normalized scripts/mainfunctions.lua check */
      CHECK(sj_opt_ut_source_is_stock_script("scripts/mainfunctions.lua", "scripts/mainfunctions.lua") == 1 &&
            sj_opt_ut_source_is_stock_script("@scripts/mainfunctions.lua", "scripts/mainfunctions.lua") == 1 &&
            sj_opt_ut_source_is_stock_script("@scripts\\mainfunctions.lua", "scripts/mainfunctions.lua") == 1 &&
            sj_opt_ut_source_is_stock_script("@../data/scripts/mainfunctions.lua", "scripts/mainfunctions.lua") == 1 &&
            sj_opt_ut_source_is_stock_script("@../mods/workshop-123/scripts/mainfunctions.lua", "scripts/mainfunctions.lua") == 0 &&
            sj_opt_ut_source_is_stock_script("@scripts/mainfunctions.lua.bak", "scripts/mainfunctions.lua") == 0 &&
            sj_opt_ut_source_is_stock_script("mainfunctions.lua", "scripts/mainfunctions.lua") == 0,
            "A-05 Linux: normalized stock script check accepts stock and rejects mod paths");

      sj_opt_ut_pw_ro_setup(NULL, NULL, NULL, NULL);
      sj_dst_opt_on_lua_close(L);
      lua_close(L);
    }
  }
}

/* =========================================================================
** Round-2 Codex Track-2A Linux Regression Tests:
**   - 2A-01: Legacy g_opt_empu_v2==0 out-of-batch MT cache scope
**   - 2A-02: Physics sleep/wake & early-bail batch-cache invalidation
**   - 2A-03: Cold missing raw inst.components inherited check
**   - 2A-04: Self-indexing component metatable secondary __index check
**   - 2A-05: EntityScript method monkey-patch invalidation (in-batch & out-of-batch)
**   - 2A-06: Cyclic rawset(comp, "_", comp) terminates cleanly without stack overflow
**   - 2A-10: Shared lazy epoch sync & generation-aware test state accessor
** ========================================================================= */
static int g_r2_phys_orig_calls = 0;
static uint8_t g_r2_phys_orig_last_notify = 0u;
static int g_r2_phys_mock_sim_lua_wake = 0;
static int g_r2_phys_mock_repopulate_ents = 0;

static void r2_mock_orig_phys_update_active(void *comp, uint8_t notify_lua)
{
  (void)comp;
  g_r2_phys_orig_calls++;
  g_r2_phys_orig_last_notify = notify_lua;
  if (g_r2_phys_mock_sim_lua_wake)
    sj_opt_ut_bump_pw_lua_ran_seq();
  if (g_r2_phys_mock_repopulate_ents)
    sj_opt_ut_set_batch_ents_verified(1);
}

static int r2_load_chunk_named(lua_State *L, const char *src, const char *name)
{
  if (luaL_loadbuffer(L, src, strlen(src), name) != 0)
    return 0;
  return lua_pcall(L, 0, 0, 0) == 0;
}

static void test_round2_track2a_linux(void)
{
  /* 1. 2A-02: sj_phys_update_active_hook sleep & post-wake invalidation */
  {
    uint8_t comp[0x100], body[0x100], ent[0x240];
    int ents_v, ew_v, es_v;
    uint32_t ep_pw0 = 0u, ep_ew0 = 0u, ep_pw1 = 0u, ep_ew1 = 0u;

    memset(comp, 0, sizeof(comp));
    memset(body, 0, sizeof(body));
    memset(ent, 0, sizeof(ent));
    *(void **)(comp + 0x18) = ent;
    *(void **)(comp + 0x78) = body;

    /* Baseline epochs */
    sj_opt_ut_flush_batch_invalidate_lua(1, NULL, &ep_pw0, &ep_ew0);

    /* (a) Sleep (want==0, in_bullet==1, notify_lua==0): skipped sleep -> ZERO invalidation */
    comp[0xa4] = 0u; /* want = 0 */
    *(void **)(body + 0xc0) = (void *)(uintptr_t)0x1234; /* in_bullet = 1 */
    ents_v = 1; ew_v = 1; es_v = 1;
    g_r2_phys_orig_calls = 0;
    g_r2_phys_mock_sim_lua_wake = 0;
    g_r2_phys_mock_repopulate_ents = 0;
    sj_opt_ut_phys_update_active_hook(comp, 0u, r2_mock_orig_phys_update_active,
                                      1, 0, 1, &ents_v, &ew_v, &es_v, &ep_pw1, &ep_ew1);
    CHECK(g_r2_phys_orig_calls == 1 && ents_v == 1 && ew_v == 1 && es_v == 1 &&
          ep_pw1 == ep_pw0 && ep_ew1 == ep_ew0,
          "2A-02: skipped OnPhysicsSleep (notify_lua=0) leaves batch caches untouched");

    /* (b) Sleep (want==0, in_bullet==1, notify_lua==1) WITH recursive repopulation during Lua! */
    ents_v = 1; ew_v = 1; es_v = 1;
    g_r2_phys_orig_calls = 0;
    g_r2_phys_mock_repopulate_ents = 1; /* simulates recursive wake during OnPhysicsSleep */
    sj_opt_ut_phys_update_active_hook(comp, 1u, r2_mock_orig_phys_update_active,
                                      1, 0, 1, &ents_v, &ew_v, &es_v, &ep_pw1, &ep_ew1);
    CHECK(g_r2_phys_orig_calls == 1 && ents_v == 0 && ew_v == 0 && es_v == 0 &&
          ep_pw1 != ep_pw0 && ep_ew1 != ep_ew0,
          "2A-02: OnPhysicsSleep (in_bullet, notify_lua=1) invalidates batch AFTER return");
    ep_pw0 = ep_pw1; ep_ew0 = ep_ew1;

    /* (c) Sleep (want==0, in_defer==1, notify_lua==1 vs 0) */
    *(void **)(body + 0xc0) = NULL; /* in_bullet = 0 */
    ents_v = 1; ew_v = 1; es_v = 1;
    g_r2_phys_mock_repopulate_ents = 0;
    sj_opt_ut_phys_update_active_hook(comp, 0u, r2_mock_orig_phys_update_active,
                                      1, 1, 1, &ents_v, &ew_v, &es_v, &ep_pw1, &ep_ew1);
    CHECK(ents_v == 1 && ew_v == 1 && es_v == 1 && ep_pw1 == ep_pw0 && ep_ew1 == ep_ew0,
          "2A-02: skipped deferred OnPhysicsSleep (notify_lua=0) leaves batch untouched");

    ents_v = 1; ew_v = 1; es_v = 1;
    sj_opt_ut_phys_update_active_hook(comp, 1u, r2_mock_orig_phys_update_active,
                                      1, 1, 1, &ents_v, &ew_v, &es_v, &ep_pw1, &ep_ew1);
    CHECK(ents_v == 0 && ew_v == 0 && es_v == 0 && ep_pw1 != ep_pw0 && ep_ew1 != ep_ew0,
          "2A-02: deferred OnPhysicsSleep (notify_lua=1) invalidates batch");
    ep_pw0 = ep_pw1; ep_ew0 = ep_ew1;

    /* (d) Wake (want==1, wake_skip_installed==1): skipped wake leaves batch hot! */
    comp[0xa4] = 1u; /* want = 1 */
    *(void **)(body + 0xc0) = NULL; /* !in_bullet && !in_defer */
    ents_v = 1; ew_v = 1; es_v = 1;
    g_r2_phys_orig_calls = 0;
    g_r2_phys_mock_sim_lua_wake = 0;
    g_r2_phys_mock_repopulate_ents = 0;
    sj_opt_ut_phys_update_active_hook(comp, 1u, r2_mock_orig_phys_update_active,
                                      1, 0, 1, &ents_v, &ew_v, &es_v, &ep_pw1, &ep_ew1);
    CHECK(g_r2_phys_orig_calls == 1 && ents_v == 1 && ew_v == 1 && es_v == 1 &&
          ep_pw1 == ep_pw0 && ep_ew1 == ep_ew0,
          "2A-02: skipped OnPhysicsWake leaves batch caches untouched");

    /* (e) Wake (want==1, wake_skip_installed==1): Lua wake ran + repopulated -> post-call invalidation! */
    ents_v = 1; ew_v = 1; es_v = 1;
    g_r2_phys_mock_sim_lua_wake = 1;
    g_r2_phys_mock_repopulate_ents = 1;
    sj_opt_ut_phys_update_active_hook(comp, 1u, r2_mock_orig_phys_update_active,
                                      1, 0, 1, &ents_v, &ew_v, &es_v, &ep_pw1, &ep_ew1);
    CHECK(ents_v == 0 && ew_v == 0 && es_v == 0 && ep_pw1 != ep_pw0 && ep_ew1 != ep_ew0,
          "2A-02: non-skipped OnPhysicsWake invalidates batch AFTER return (even with recursive wake)");
    ep_pw0 = ep_pw1; ep_ew0 = ep_ew1;

    /* (f) Wake (want==1, wake_skip_installed==0, notify_lua==1): invalidates cleanly */
    ents_v = 1; ew_v = 1; es_v = 1;
    g_r2_phys_mock_sim_lua_wake = 0;
    g_r2_phys_mock_repopulate_ents = 1;
    sj_opt_ut_phys_update_active_hook(comp, 1u, r2_mock_orig_phys_update_active,
                                      0, 0, 1, &ents_v, &ew_v, &es_v, &ep_pw1, &ep_ew1);
    CHECK(ents_v == 0 && ew_v == 0 && es_v == 0 && ep_pw1 != ep_pw0 && ep_ew1 != ep_ew0,
          "2A-02: OnPhysicsWake with wake_skip_installed=0 invalidates batch");
  }

  /* 2. 2A-01, 2A-02 (early-bail), 2A-03, 2A-04, 2A-05, 2A-06, 2A-10 in live Lua VM */
  {
    lua_State *L = luaL_newstate();
    CHECK(L != NULL, "luaL_newstate for Round-2 Track-2A Linux tests");
    if (L) {
      const GCtab *ents_t;
      const void *stock_pw_fn, *class_idx_fn;
      uint8_t fake_sim[0x100], fake_ent[0x100], fake_comp[0x40];

      luaL_openlibs(L);
      CHECK(r2_load_chunk_named(L,
          "Ents = {}\n"
          "function OnPhysicsWake(guid) end\n"
          "function OnPhysicsSleep(guid) end\n"
          "function OnEntityWake(guid) end\n"
          "function OnEntitySleep(guid) end\n",
          "@scripts/mainfunctions.lua"),
          "R2: load stock mainfunctions.lua callbacks");
      CHECK(r2_load_chunk_named(L,
          "EntityScript = {}\n"
          "EntityScript.__index = EntityScript\n"
          "setmetatable(EntityScript, { __call = function() end })\n"
          "function EntityScript:PushEvent(ev, data) end\n"
          "function EntityScript:PushEvent_Internal(ev, data) end\n"
          "function EntityScript:_EnableBrain_Internal() end\n"
          "function EntityScript:_DisableBrain_Internal() end\n"
          "function EntityScript:IsInLimbo() return false end\n",
          "@scripts/entityscript.lua"),
          "R2: load stock entityscript.lua methods");
      CHECK(luaL_dostring(L,
          "function ClassIndex(t, k) local p = rawget(t, '_')[k]; if p ~= nil then return p[1] end return getmetatable(t)[k] end\n") == 0,
          "R2: define ClassIndex");

      lua_getglobal(L, "Ents"); ents_t = tabV(L->top - 1); lua_pop(L, 1);
      lua_getglobal(L, "OnPhysicsWake"); stock_pw_fn = (const void *)funcV(L->top - 1); lua_pop(L, 1);
      lua_getglobal(L, "ClassIndex"); class_idx_fn = (const void *)funcV(L->top - 1); lua_pop(L, 1);

      memset(fake_sim, 0, sizeof(fake_sim));
      memset(fake_ent, 0, sizeof(fake_ent));
      memset(fake_comp, 0, sizeof(fake_comp));
      *(lua_State **)(fake_sim + 0xd8) = L;
      *(void **)(fake_ent + 0xc8) = fake_sim;
      *(void **)(fake_comp + 0x18) = fake_ent;

      sj_opt_ut_pw_ro_setup(L, ents_t, stock_pw_fn, class_idx_fn);

      /* --- 2A-02: early-bail return 0 exits in sj_try_skip_on_physics_wake invalidate batch! --- */
      {
        int pw_v = -1, ents_v = 1, ew_v = 1, es_v = 1;
        uint32_t ep_pw0 = 0u, ep_ew0 = 0u, ep_pw1 = 0u, ep_ew1 = 0u;
        sj_opt_ut_flush_batch_invalidate_lua(1, NULL, &ep_pw0, &ep_ew0);

        *(uint32_t *)(fake_ent + 0x08) = 1001u;
        /* (a) pw_verified < 0 early bail (line 29047) */
        CHECK(sj_opt_ut_try_skip_on_physics_wake(fake_comp, 1, &pw_v, &ents_v, &ew_v, &es_v,
                                                 &ep_pw1, &ep_ew1) == 0,
              "2A-02: pw_verified < 0 returns 0");
        CHECK(ents_v == 0 && ew_v == 0 && es_v == 0 && ep_pw1 != ep_pw0 && ep_ew1 != ep_ew0,
              "2A-02: pw_verified < 0 early bail invalidates batch caches");
        ep_pw0 = ep_pw1; ep_ew0 = ep_ew1;

        /* (b) luaSJ_in_jit early bail (line 29006) */
        pw_v = 0; ents_v = 1; ew_v = 1; es_v = 1;
        setmref(G(L)->jit_base, L->base);
        CHECK(sj_opt_ut_try_skip_on_physics_wake(fake_comp, 1, &pw_v, &ents_v, &ew_v, &es_v,
                                                 &ep_pw1, &ep_ew1) == 0,
              "2A-02: luaSJ_in_jit returns 0");
        setmref(G(L)->jit_base, NULL);
        CHECK(ents_v == 0 && ew_v == 0 && es_v == 0 && ep_pw1 != ep_pw0 && ep_ew1 != ep_ew0,
              "2A-02: luaSJ_in_jit early bail invalidates batch caches");
        ep_pw0 = ep_pw1; ep_ew0 = ep_ew1;

        /* (c) Non-table _G.Ents early bail (line 29095) */
        CHECK(luaL_dostring(L, "SavedEnts = Ents; Ents = nil") == 0, "2A-02: nil Ents");
        pw_v = 0; ents_v = 1; ew_v = 1; es_v = 1;
        CHECK(sj_opt_ut_try_skip_on_physics_wake(fake_comp, 1, &pw_v, &ents_v, &ew_v, &es_v,
                                                 &ep_pw1, &ep_ew1) == 0,
              "2A-02: nil _G.Ents returns 0");
        CHECK(ents_v == 0 && ew_v == 0 && es_v == 0 && ep_pw1 != ep_pw0 && ep_ew1 != ep_ew0,
              "2A-02: nil _G.Ents early bail invalidates batch caches");
        CHECK(luaL_dostring(L, "Ents = SavedEnts; SavedEnts = nil") == 0, "2A-02: restore Ents");
      }

      /* --- 2A-01: Legacy g_opt_empu_v2==0 out-of-batch cache does NOT persist across mutations --- */
      CHECK(luaL_dostring(L,
          "MT_LEG = {}; MT_LEG.__index = MT_LEG\n"
          "Ents[2001] = { components = { c = setmetatable({}, MT_LEG) } }\n") == 0,
          "2A-01: build legacy test entity");
      {
        int ents_idx;
        lua_getglobal(L, "Ents");
        ents_idx = lua_gettop(L);
        /* Out-of-batch (in_batch=0, empu_v2=0): SAFE initially */
        CHECK(sj_opt_ut_pw_check_components_cached(L, ents_idx, 2001u, 0, 0, 0) == 1,
              "2A-01: legacy out-of-batch safe component returns 1");
        /* Mutate MT_LEG in Lua without batch invalidation */
        CHECK(luaL_dostring(L, "MT_LEG.OnPhysicsWake = function() end") == 0,
              "2A-01: mutate MT_LEG.OnPhysicsWake");
        /* Out-of-batch MUST immediately observe mutation (returns 0, NOT stale cached 1)! */
        CHECK(sj_opt_ut_pw_check_components_cached(L, ents_idx, 2001u, 0, 0, 0) == 0,
              "2A-01: legacy out-of-batch immediately sees MT_LEG.OnPhysicsWake without invalidation");
        lua_pop(L, 1);
      }

      /* --- 2A-03: Cold missing raw inst.components inherited via metatable --- */
      CHECK(luaL_dostring(L,
          "MT_INH_COMPS = { components = { c = { OnPhysicsWake = function() end } } }\n"
          "MT_INH_COMPS.__index = MT_INH_COMPS\n"
          "Ents[2002] = setmetatable({}, MT_INH_COMPS)\n"
          "Ents[2003] = {}\n") == 0,
          "2A-03: build entities with missing raw components");
      {
        int ents_idx;
        lua_getglobal(L, "Ents");
        ents_idx = lua_gettop(L);
        CHECK(sj_opt_ut_pw_check_components_cached(L, ents_idx, 2002u, 0, 0, 0) == -1,
              "2A-03: legacy probe bails (-1) when raw inst.components is nil and inst has metatable");
        CHECK(sj_opt_ut_pw_check_components_cached(L, ents_idx, 2003u, 0, 0, 0) == 1,
              "2A-03: legacy probe accepts (1) when raw inst.components is nil and inst has NO metatable");
        lua_pop(L, 1);
      }
      /* Direct EntityWake / EntitySleep probes with missing raw inst.components on EntityScript */
      CHECK(luaL_dostring(L,
          "EntityScript.components = { c = { OnEntityWake = function() end, OnEntitySleep = function() end } }\n"
          "Ents[2004] = setmetatable({}, EntityScript)\n" /* NO raw .components! */
          "Ents[2005] = setmetatable({ components = {} }, EntityScript)\n") == 0,
          "2A-03: build EntityScript instances with inherited vs raw empty components");
      {
        int ew_v = 0, ew_rc = 0, es_v = 0, es_rc = 0;
        CHECK(sj_opt_ut_try_skip_on_entity_wake(fake_sim, 2005u, 1, &ew_v, &ew_rc) == 1,
              "2A-03: raw empty components skips OnEntityWake");
        CHECK(sj_opt_ut_try_skip_on_entity_sleep(fake_sim, 2005u, 1, &es_v, &es_rc) == 1,
              "2A-03: raw empty components skips OnEntitySleep");
        CHECK(sj_opt_ut_try_skip_on_entity_wake(fake_sim, 2004u, 1, &ew_v, &ew_rc) == 0,
              "2A-03: missing raw inst.components on EntityScript bails OnEntityWake to Lua");
        CHECK(sj_opt_ut_try_skip_on_entity_sleep(fake_sim, 2004u, 1, &es_v, &es_rc) == 0,
              "2A-03: missing raw inst.components on EntityScript bails OnEntitySleep to Lua");
        CHECK(luaL_dostring(L, "EntityScript.components = nil") == 0,
              "2A-03: clean up EntityScript.components");
      }

      /* --- 2A-04: Self-indexing component metatable with secondary __index inheritance --- */
      /* Re-pin RO globals (2A-02's sj_try_skip_on_physics_wake initialized g_pw_L and cleared RO refs). */
      sj_opt_ut_pw_ro_setup(L, ents_t, stock_pw_fn, class_idx_fn);
      CHECK(luaL_dostring(L,
          "OOP_BASE = { OnEntityWake = function() end, OnPhysicsWake = function() end }\n"
          "OOP_MT = {}; OOP_MT.__index = OOP_MT\n"
          "setmetatable(OOP_MT, { __index = OOP_BASE })\n"
          "C_OOP = setmetatable({}, OOP_MT)\n"
          "STOCK_MT = {}; STOCK_MT.__index = STOCK_MT\n"
          "setmetatable(STOCK_MT, { __call = function() end })\n"
          "C_STOCK = setmetatable({}, STOCK_MT)\n"
          "OOP_PROP_MT = { __index = ClassIndex }\n"
          "setmetatable(OOP_PROP_MT, { __index = OOP_BASE })\n"
          "C_OOP_PROP = setmetatable({ _ = {} }, OOP_PROP_MT)\n"
          "Ents[2006] = { components = { oop = C_OOP } }\n"
          "Ents[2007] = { components = { st = C_STOCK } }\n"
          "Ents[2008] = { components = { op = C_OOP_PROP } }\n") == 0,
          "2A-04: build self-indexing mod OOP & stock Class() component metatables");
      {
        const GCtab *c_oop, *c_stock, *c_oop_prop;
        uint8_t st = 0u;
        int ents_idx, cidx_idx;
        lua_getglobal(L, "C_OOP");      c_oop      = tabV(L->top - 1); lua_pop(L, 1);
        lua_getglobal(L, "C_STOCK");    c_stock    = tabV(L->top - 1); lua_pop(L, 1);
        lua_getglobal(L, "C_OOP_PROP"); c_oop_prop = tabV(L->top - 1); lua_pop(L, 1);

        CHECK(sj_opt_ut_wk_check_comp_ew(L, c_oop, class_idx_fn, 1, &st) == 0 && st == 2u,
              "2A-04: WK classifies self-indexing mod OOP metatable as UNSAFE(2)");
        CHECK(sj_opt_ut_wk_check_comp_ew(L, c_oop_prop, class_idx_fn, 1, &st) == 0 && st == 2u,
              "2A-04: WK classifies Class(props) metatable with secondary __index as UNSAFE(2)");
        CHECK(sj_opt_ut_wk_check_comp_ew(L, c_stock, class_idx_fn, 1, &st) == 1 && st == 1u,
              "2A-04: WK still classifies stock Class() ({__call=...}, no __index) as SAFE(1)");
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_oop, 1) == 0 &&
              sj_opt_ut_pw_ro_comp_safe_cached(c_oop, 0) == 0,
              "2A-04: PW RO rejects self-indexing mod OOP metatable");

        lua_getglobal(L, "Ents"); ents_idx = lua_gettop(L);
        lua_getglobal(L, "ClassIndex"); cidx_idx = lua_gettop(L);
        CHECK(sj_opt_ut_pw_check_components_cached(L, ents_idx, 2006u, cidx_idx, 0, 0) == 0,
              "2A-04: legacy PW rejects self-indexing mod OOP metatable");
        CHECK(sj_opt_ut_pw_check_components_cached(L, ents_idx, 2008u, cidx_idx, 0, 0) == 0,
              "2A-04: legacy PW rejects Class(props) with secondary __index");
        CHECK(sj_opt_ut_pw_check_components_cached(L, ents_idx, 2007u, cidx_idx, 0, 0) == 1,
              "2A-04: legacy PW accepts stock Class() metatable");
        lua_pop(L, 2);
      }

      /* --- 2A-05: EntityScript.PushEvent monkey-patch caught in-batch & out-of-batch --- */
      {
        int ew_v = 0, ew_rc = 0, es_v = 0, es_rc = 0;
        /* Warm both in-batch and out-of-batch verification with stock EntityScript */
        CHECK(sj_opt_ut_try_skip_on_entity_wake(fake_sim, 2005u, 1, &ew_v, &ew_rc) == 1 && ew_v == 1,
              "2A-05: initial in-batch OnEntityWake skip succeeds");
        CHECK(sj_opt_ut_try_skip_on_entity_sleep(fake_sim, 2005u, 1, &es_v, &es_rc) == 1 && es_v == 1,
              "2A-05: initial in-batch OnEntitySleep skip succeeds");
        CHECK(sj_opt_ut_try_skip_on_entity_sleep(fake_sim, 2005u, 0, NULL, NULL) == 1,
              "2A-05: initial out-of-batch OnEntitySleep skip succeeds");

        /* Mod monkey-patches EntityScript.PushEvent while keeping _G.OnEntityWake/Sleep UNCHANGED! */
        CHECK(luaL_dostring(L,
            "SavedPushEvent = EntityScript.PushEvent\n"
            "EntityScript.PushEvent = function(self, ev, data) end\n") == 0,
            "2A-05: monkey-patch EntityScript.PushEvent");

        /* Out-of-batch OnEntitySleep MUST catch patch immediately even WITHOUT flush invalidation! */
        CHECK(sj_opt_ut_try_skip_on_entity_sleep(fake_sim, 2005u, 0, NULL, NULL) == 0,
              "2A-05: out-of-batch OnEntitySleep immediately detects patched EntityScript.PushEvent");

        /* In-batch with ew_recheck=1 / es_recheck=1 MUST also detect patch! */
        ew_v = 1; ew_rc = 1; es_v = 1; es_rc = 1;
        CHECK(sj_opt_ut_try_skip_on_entity_wake(fake_sim, 2005u, 1, &ew_v, &ew_rc) == 0 && ew_v == -1,
              "2A-05: in-batch OnEntityWake recheck detects patched EntityScript.PushEvent");
        CHECK(sj_opt_ut_try_skip_on_entity_sleep(fake_sim, 2005u, 1, &es_v, &es_rc) == 0 && es_v == -1,
              "2A-05: in-batch OnEntitySleep recheck detects patched EntityScript.PushEvent");

        /* After sj_flush_batch_invalidate_lua(empu_v2=1), batch ew_verified/es_verified reset to 0 */
        sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
        ew_v = 0; ew_rc = 0; es_v = 0; es_rc = 0;
        CHECK(sj_opt_ut_try_skip_on_entity_wake(fake_sim, 2005u, 1, &ew_v, &ew_rc) == 0,
              "2A-05: post-invalidation OnEntityWake rejects patched EntityScript.PushEvent");
        CHECK(sj_opt_ut_try_skip_on_entity_sleep(fake_sim, 2005u, 1, &es_v, &es_rc) == 0,
              "2A-05: post-invalidation OnEntitySleep rejects patched EntityScript.PushEvent");

        /* Restore original EntityScript.PushEvent -> works again after invalidation */
        CHECK(luaL_dostring(L, "EntityScript.PushEvent = SavedPushEvent; SavedPushEvent = nil") == 0,
              "2A-05: restore EntityScript.PushEvent");
        sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
        CHECK(sj_opt_ut_try_skip_on_entity_sleep(fake_sim, 2005u, 0, NULL, NULL) == 1,
              "2A-05: post-invalidation out-of-batch OnEntitySleep recovers after PushEvent restored");
      }

      /* --- 2A-06: Cyclic rawset(comp, "_", comp) terminates cleanly returning 0 --- */
      CHECK(luaL_dostring(L,
          "MT_CYC = { __index = ClassIndex }\n"
          "C_CYC = setmetatable({}, MT_CYC)\n"
          "rawset(C_CYC, '_', C_CYC)\n"
          "C_CYC_VALID = setmetatable({ _ = {} }, MT_CYC)\n") == 0,
          "2A-06: build cyclic and valid Class(props) components");
      {
        const GCtab *c_cyc, *c_cyc_valid;
        lua_getglobal(L, "C_CYC");       c_cyc       = tabV(L->top - 1); lua_pop(L, 1);
        lua_getglobal(L, "C_CYC_VALID"); c_cyc_valid = tabV(L->top - 1); lua_pop(L, 1);
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_cyc_valid, 0) == 1 &&
              sj_opt_ut_pw_ro_comp_safe_cached(c_cyc_valid, 1) == 1,
              "2A-06: valid Class(props) with plain comp._ = {} returns 1 (proves ClassIndex active)");
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_cyc, 0) == 0,
              "2A-06: Linux uncached PW RO handles cyclic rawset(comp, '_', comp) without recursion");
        CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_cyc, 1) == 0,
              "2A-06: Linux cached PW RO handles cyclic rawset(comp, '_', comp) without recursion");
      }

      /* --- 2A-10: Shared lazy epoch sync & generation-aware state accessor --- */
      CHECK(luaL_dostring(L,
          "MT_EP = {}; MT_EP.__index = MT_EP\n"
          "C_EP = setmetatable({}, MT_EP)\n"
          "Ents[2010] = { components = { e = C_EP } }\n") == 0,
          "2A-10: build epoch-sync test component");
      {
        const GCtab *c_ep, *mt_ep;
        int ents_idx;
        uint8_t st = 0u;
        lua_getglobal(L, "C_EP");  c_ep  = tabV(L->top - 1); lua_pop(L, 1);
        lua_getglobal(L, "MT_EP"); mt_ep = tabV(L->top - 1); lua_pop(L, 1);
        lua_getglobal(L, "Ents");  ents_idx = lua_gettop(L);

        CHECK(sj_opt_ut_wk_check_comp_ew(L, c_ep, class_idx_fn, 1, &st) == 1 && st == 1u,
              "2A-10: populate SAFE(1) in g_ew_r12_mt");
        CHECK(sj_opt_ut_ew_r12_state_for_mt(mt_ep) == 1u,
              "2A-10: live state accessor returns SAFE(1)");
        sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
        CHECK(sj_opt_ut_ew_r12_state_for_mt(mt_ep) == 0u,
              "2A-10: generation-aware accessor returns 0u after invalidation");
        CHECK(luaL_dostring(L, "MT_EP.OnEntityWake = function() end") == 0,
              "2A-10: mutate MT_EP.OnEntityWake");
        CHECK(sj_opt_ut_wk_check_components_shared_api(L, ents_idx, 2010u, class_idx_fn, 0) == 0,
              "2A-10: shared API helper syncs epoch and observes mutation (returns 0)");
        CHECK(sj_opt_ut_ew_r12_state_for_mt(mt_ep) == 2u,
              "2A-10: accessor observes freshly written UNSAFE(2) from VM API");
        lua_pop(L, 1);
      }

      sj_opt_ut_pw_ro_setup(NULL, NULL, NULL, NULL);
      sj_dst_opt_on_lua_close(L);
      lua_close(L);
    }
  }
}

/* =========================================================================
** Round-3 Codex DST Engine Regression Tests (Linux):
**   - P1-5: Re-entrant nested Lua callbacks inside FlushPendingEntities
**           (OnPhysicsWake, OnPhysicsSleep, OnEntityWake, OnEntitySleep)
**           suspend g_flush_wake_batch == NULL during Lua so B->mutate->C
**           never hits a stale SAFE batch MT cache, then restore & invalidate.
**   - P1-6 + P2-13: Zero metamethod invocation (lua_rawget) in
**           sj_flush_push_ents, sj_pw_discover_class_index, & stock verifiers.
**   - P1-7: EntityScript.__index != EntityScript & parent metatable __index
**           rejected in both OnEntityWake and OnEntitySleep verifiers.
**   - P2-14: Class(props) metatable with raw __metatable rejected cleanly.
** ========================================================================= */
typedef struct R3NestedState {
  lua_State  *L;
  void       *comp_b;
  void       *comp_c;
  const void *ps_stock_fn;
  const void *class_idx_fn;
  int         is_wake_mode;
  int         saw_batch_active_in_lua;
  int         b_skip_rc;
  int         c_skip_rc;
  int         c_sleep_ro_rc;
  int         lua_cb_ran;
} R3NestedState;

static R3NestedState g_r3_nested;

static void r3_mock_orig_phys_reentrant(void *comp_a, uint8_t notify_lua)
{
  R3NestedState *st = &g_r3_nested;
  (void)notify_lua;
  if (st->is_wake_mode) {
    /* Simulate UpdateActiveState reaching DST_OFF_PHYS_WAKE_SITE for comp_a:
       sj_try_skip_on_physics_wake MUST return 0, invalidate AND suspend batch! */
    int skip_a = sj_opt_ut_try_skip_pw_current_batch(comp_a);
    if (skip_a != 0)
      return;
  }
  st->lua_cb_ran++;
  st->saw_batch_active_in_lua = sj_opt_ut_batch_is_active();
  /* Re-entrant transition B sharing MT_R3 (initially SAFE). */
  if (st->is_wake_mode) {
    st->b_skip_rc = sj_opt_ut_try_skip_pw_current_batch(st->comp_b);
    (void)luaL_dostring(st->L,
        "MT_R3.OnPhysicsWake  = function() end\n"
        "MT_R3.OnPhysicsSleep = function() end\n");
    /* Re-entrant transition C sharing MT_R3 MUST observe mutation (return 0)! */
    st->c_skip_rc = sj_opt_ut_try_skip_pw_current_batch(st->comp_c);
    st->c_sleep_ro_rc = sj_opt_ut_phys_can_skip_sleep_ro_current_batch(
        (const uint8_t *)st->comp_c, st->ps_stock_fn);
  } else {
    st->b_skip_rc = sj_opt_ut_phys_can_skip_sleep_ro_current_batch(
        (const uint8_t *)st->comp_b, st->ps_stock_fn);
    (void)luaL_dostring(st->L, "MT_R3_SL.OnPhysicsSleep = function() end\n");
    st->c_skip_rc = sj_opt_ut_phys_can_skip_sleep_ro_current_batch(
        (const uint8_t *)st->comp_c, st->ps_stock_fn);
  }
}

static void r3_mock_ent_lua_cb(void *ent)
{
  R3NestedState *st = &g_r3_nested;
  const GCtab *c_ent;
  (void)ent;
  st->lua_cb_ran++;
  st->saw_batch_active_in_lua = sj_opt_ut_batch_is_active();
  lua_getglobal(st->L, "C_R3_ENT");
  c_ent = tabV(st->L->top - 1);
  lua_pop(st->L, 1);
  /* Nested check B while g_flush_wake_batch is suspended (in_batch == 0). */
  st->b_skip_rc = sj_opt_ut_wk_check_comp_ew(st->L, c_ent, st->class_idx_fn,
                                             sj_opt_ut_batch_is_active(), NULL);
  (void)luaL_dostring(st->L,
      "MT_R3_ENT.OnEntityWake  = function() end\n"
      "MT_R3_ENT.OnEntitySleep = function() end\n");
  /* Nested check C sharing MT_R3_ENT MUST observe mutation (return 0)! */
  st->c_skip_rc = sj_opt_ut_wk_check_comp_ew(st->L, c_ent, st->class_idx_fn,
                                             sj_opt_ut_batch_is_active(), NULL);
}

static int g_r3_mm_calls = 0;

static int r3_counting_index_mm(lua_State *L)
{
  (void)L;
  g_r3_mm_calls++;
  return luaL_error(L, "unexpected __index metamethod in raw probe");
}

static void test_round3_dst_engine_linux(void)
{
  lua_State *L = luaL_newstate();
  CHECK(L != NULL, "luaL_newstate for Round-3 Linux DST engine tests");
  if (!L) return;

  luaL_openlibs(L);
  CHECK(r2_load_chunk_named(L,
      "Ents = {}\n"
      "function OnPhysicsWake(guid) end\n"
      "function OnPhysicsSleep(guid) end\n"
      "function OnEntityWake(guid) end\n"
      "function OnEntitySleep(guid) end\n",
      "@scripts/mainfunctions.lua"),
      "R3: load stock mainfunctions.lua callbacks");
  CHECK(r2_load_chunk_named(L,
      "EntityScript = {}\n"
      "EntityScript.__index = EntityScript\n"
      "setmetatable(EntityScript, { __call = function() end })\n"
      "function EntityScript:PushEvent(ev, data) end\n"
      "function EntityScript:PushEvent_Internal(ev, data) end\n"
      "function EntityScript:_EnableBrain_Internal() end\n"
      "function EntityScript:_DisableBrain_Internal() end\n"
      "function EntityScript:IsInLimbo() return false end\n",
      "@scripts/entityscript.lua"),
      "R3: load stock entityscript.lua methods");
  CHECK(luaL_dostring(L,
      "function ClassIndex(t, k) local p = rawget(t, '_')[k]; if p ~= nil then return p[1] end return getmetatable(t)[k] end\n") == 0,
      "R3: define ClassIndex");

  {
    const GCtab *ents_t;
    const void *stock_pw_fn, *stock_ps_fn, *class_idx_fn;
    uint8_t sim[0x100];
    uint8_t ent_a[0x240], ent_b[0x240], ent_c[0x240];
    uint8_t comp_a[0x100], comp_b[0x100], comp_c[0x100];
    uint8_t body_a[0x100];

    lua_getglobal(L, "Ents");          ents_t      = tabV(L->top - 1); lua_pop(L, 1);
    lua_getglobal(L, "OnPhysicsWake"); stock_pw_fn = (const void *)funcV(L->top - 1); lua_pop(L, 1);
    lua_getglobal(L, "OnPhysicsSleep");stock_ps_fn = (const void *)funcV(L->top - 1); lua_pop(L, 1);
    lua_getglobal(L, "ClassIndex");    class_idx_fn= (const void *)funcV(L->top - 1); lua_pop(L, 1);

    memset(sim, 0, sizeof(sim));
    memset(ent_a, 0, sizeof(ent_a));
    memset(ent_b, 0, sizeof(ent_b));
    memset(ent_c, 0, sizeof(ent_c));
    memset(comp_a, 0, sizeof(comp_a));
    memset(comp_b, 0, sizeof(comp_b));
    memset(comp_c, 0, sizeof(comp_c));
    memset(body_a, 0, sizeof(body_a));
    *(lua_State **)(sim + 0xd8) = L;
    *(void **)(ent_a + 0xc8) = sim; *(uint32_t *)(ent_a + 0x08) = 3001u;
    *(void **)(ent_b + 0xc8) = sim; *(uint32_t *)(ent_b + 0x08) = 3002u;
    *(void **)(ent_c + 0xc8) = sim; *(uint32_t *)(ent_c + 0x08) = 3003u;
    *(void **)(comp_a + 0x18) = ent_a; *(void **)(comp_a + 0x78) = body_a;
    *(void **)(comp_b + 0x18) = ent_b;
    *(void **)(comp_c + 0x18) = ent_c;

    /* --- P1-5(a): Re-entrant OnPhysicsWake B -> mutate MT -> C never hits stale batch cache --- */
    CHECK(luaL_dostring(L,
        "MT_R3 = {}; MT_R3.__index = MT_R3\n"
        "C_R3_B = setmetatable({}, MT_R3)\n"
        "C_R3_C = setmetatable({}, MT_R3)\n"
        "Ents[3001] = setmetatable({ OnPhysicsWake = function() end, components = {} }, EntityScript)\n"
        "Ents[3002] = setmetatable({ components = { x = C_R3_B } }, EntityScript)\n"
        "Ents[3003] = setmetatable({ components = { x = C_R3_C } }, EntityScript)\n") == 0,
        "P1-5(a): setup re-entrant OnPhysicsWake entities");
    sj_opt_ut_pw_ro_setup(L, ents_t, stock_pw_fn, class_idx_fn);
    {
      const GCtab *c_b;
      int ents_v = 1, ew_v = 1, es_v = 1;
      uint32_t ep_pw0 = 0u, ep_ew0 = 0u, ep_pw1 = 0u, ep_ew1 = 0u;
      lua_getglobal(L, "C_R3_B"); c_b = tabV(L->top - 1); lua_pop(L, 1);
      /* Warm MT_R3 as SAFE in RO batch cache BEFORE A's wake */
      CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_b, 1) == 1,
            "P1-5(a): warm MT_R3 as SAFE in RO batch cache");
      sj_opt_ut_flush_batch_invalidate_lua(1, NULL, &ep_pw0, &ep_ew0);
      CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_b, 1) == 1,
            "P1-5(a): re-warm MT_R3 at current epoch");

      memset(&g_r3_nested, 0, sizeof(g_r3_nested));
      g_r3_nested.L = L;
      g_r3_nested.comp_b = comp_b;
      g_r3_nested.comp_c = comp_c;
      g_r3_nested.ps_stock_fn = stock_ps_fn;
      g_r3_nested.class_idx_fn = class_idx_fn;
      g_r3_nested.is_wake_mode = 1;
      g_r3_nested.saw_batch_active_in_lua = -1;
      comp_a[0xa4] = 1u; /* want = 1 */
      *(void **)(body_a + 0xc0) = NULL; /* !in_bullet */

      sj_opt_ut_phys_update_active_hook(comp_a, 1u, r3_mock_orig_phys_reentrant,
                                        1, 0, 1, &ents_v, &ew_v, &es_v, &ep_pw1, &ep_ew1);
      CHECK(g_r3_nested.lua_cb_ran == 1,
            "P1-5(a): non-skipped OnPhysicsWake A entered Lua");
      CHECK(g_r3_nested.saw_batch_active_in_lua == 0,
            "P1-5(a): g_flush_wake_batch suspended (NULL) BEFORE OnPhysicsWake Lua ran");
      CHECK(g_r3_nested.b_skip_rc == 1 && g_r3_nested.c_skip_rc == 0 && g_r3_nested.c_sleep_ro_rc == 0,
            "P1-5(a): nested B->mutate->C sees MT_R3.OnPhysicsWake/Sleep (never hits stale SAFE cache)");
      CHECK(ents_v == 0 && ew_v == 0 && es_v == 0 && ep_pw1 != ep_pw0 && ep_ew1 != ep_ew0,
            "P1-5(a): outer batch restored and invalidated after OnPhysicsWake return");
    }

    /* --- P1-5(b): Re-entrant OnPhysicsSleep (in_bullet=1, notify_lua=1) suspends batch --- */
    CHECK(luaL_dostring(L,
        "MT_R3_SL = {}; MT_R3_SL.__index = MT_R3_SL\n"
        "C_R3_SL_B = setmetatable({}, MT_R3_SL)\n"
        "C_R3_SL_C = setmetatable({}, MT_R3_SL)\n"
        "Ents[3002] = setmetatable({ components = { x = C_R3_SL_B } }, EntityScript)\n"
        "Ents[3003] = setmetatable({ components = { x = C_R3_SL_C } }, EntityScript)\n") == 0,
        "P1-5(b): setup re-entrant OnPhysicsSleep entities");
    sj_opt_ut_pw_ro_setup(L, ents_t, stock_pw_fn, class_idx_fn);
    {
      int ents_v = 1, ew_v = 1, es_v = 1;
      uint32_t ep_pw0 = 0u, ep_ew0 = 0u, ep_pw1 = 0u, ep_ew1 = 0u;
      sj_opt_ut_flush_batch_invalidate_lua(1, NULL, &ep_pw0, &ep_ew0);

      memset(&g_r3_nested, 0, sizeof(g_r3_nested));
      g_r3_nested.L = L;
      g_r3_nested.comp_b = comp_b;
      g_r3_nested.comp_c = comp_c;
      g_r3_nested.ps_stock_fn = stock_ps_fn;
      g_r3_nested.class_idx_fn = class_idx_fn;
      g_r3_nested.is_wake_mode = 0;
      g_r3_nested.saw_batch_active_in_lua = -1;
      comp_a[0xa4] = 0u; /* want = 0 */
      *(void **)(body_a + 0xc0) = (void *)(uintptr_t)0x1234; /* in_bullet = 1 */

      sj_opt_ut_phys_update_active_hook(comp_a, 1u, r3_mock_orig_phys_reentrant,
                                        1, 0, 1, &ents_v, &ew_v, &es_v, &ep_pw1, &ep_ew1);
      CHECK(g_r3_nested.lua_cb_ran == 1 && g_r3_nested.saw_batch_active_in_lua == 0,
            "P1-5(b): OnPhysicsSleep suspends g_flush_wake_batch (NULL) during Lua");
      CHECK(g_r3_nested.c_skip_rc == 0,
            "P1-5(b): nested sleep check C sees mutated MT_R3_SL.OnPhysicsSleep");
      CHECK(ents_v == 0 && ew_v == 0 && es_v == 0 && ep_pw1 != ep_pw0 && ep_ew1 != ep_ew0,
            "P1-5(b): outer batch restored and invalidated after OnPhysicsSleep return");
    }

    /* --- P1-5(c): Re-entrant OnEntityWake & OnEntitySleep intercept bracket --- */
    CHECK(luaL_dostring(L,
        "MT_R3_ENT = {}; MT_R3_ENT.__index = MT_R3_ENT\n"
        "C_R3_ENT = setmetatable({}, MT_R3_ENT)\n"
        "Ents[3004] = setmetatable({ OnEntityWake = function() end, OnEntitySleep = function() end, components = {} }, EntityScript)\n"
        "Ents[3005] = setmetatable({ components = {} }, EntityScript)\n") == 0,
        "P1-5(c): setup OnEntityWake/OnEntitySleep intercept test entities");
    {
      uint8_t ent_run[0x240], ent_skip[0x240];
      int ents_v, ew_v, es_v, saw_b, skipped;
      memset(ent_run, 0, sizeof(ent_run));
      memset(ent_skip, 0, sizeof(ent_skip));
      *(void **)(ent_run + 0xc8) = sim;  *(uint32_t *)(ent_run + 0x08) = 3004u;
      *(void **)(ent_skip + 0xc8) = sim; *(uint32_t *)(ent_skip + 0x08) = 3005u;

      /* Skipped wake/sleep leaves batch hot (zero invalidations) */
      ents_v = 1; ew_v = 1; es_v = 1; saw_b = -1;
      skipped = sj_opt_ut_call_ent_intercept_in_batch(ent_skip, 0, r3_mock_ent_lua_cb,
                                                      &ents_v, &ew_v, &es_v, &saw_b);
      CHECK(skipped == 1 && ents_v == 1 && ew_v == 1 && es_v == 1 && saw_b == -1,
            "P1-5(c): skipped OnEntityWake leaves batch untouched");
      skipped = sj_opt_ut_call_ent_intercept_in_batch(ent_skip, 1, r3_mock_ent_lua_cb,
                                                      &ents_v, &ew_v, &es_v, &saw_b);
      CHECK(skipped == 1 && ents_v == 1 && ew_v == 1 && es_v == 1 && saw_b == -1,
            "P1-5(c): skipped OnEntitySleep leaves batch untouched");

      /* Non-skipped OnEntityWake: suspends batch during Lua, nested B->mutate->C sees mutation */
      memset(&g_r3_nested, 0, sizeof(g_r3_nested));
      g_r3_nested.L = L;
      g_r3_nested.class_idx_fn = class_idx_fn;
      g_r3_nested.saw_batch_active_in_lua = -1;
      ents_v = 1; ew_v = 1; es_v = 1; saw_b = -1;
      skipped = sj_opt_ut_call_ent_intercept_in_batch(ent_run, 0, r3_mock_ent_lua_cb,
                                                      &ents_v, &ew_v, &es_v, &saw_b);
      CHECK(skipped == 0 && saw_b == 0 && g_r3_nested.saw_batch_active_in_lua == 0 &&
            g_r3_nested.b_skip_rc == 1 && g_r3_nested.c_skip_rc == 0 &&
            ents_v == 0 && ew_v == 0 && es_v == 0,
            "P1-5(c): non-skipped OnEntityWake suspends batch during Lua, catches B->mutate->C, and invalidates on return");

      /* Reset MT_R3_ENT and test non-skipped OnEntitySleep */
      CHECK(luaL_dostring(L, "MT_R3_ENT.OnEntityWake = nil; MT_R3_ENT.OnEntitySleep = nil") == 0,
            "P1-5(c): reset MT_R3_ENT");
      memset(&g_r3_nested, 0, sizeof(g_r3_nested));
      g_r3_nested.L = L;
      g_r3_nested.class_idx_fn = class_idx_fn;
      g_r3_nested.saw_batch_active_in_lua = -1;
      ents_v = 1; ew_v = 1; es_v = 1; saw_b = -1;
      skipped = sj_opt_ut_call_ent_intercept_in_batch(ent_run, 1, r3_mock_ent_lua_cb,
                                                      &ents_v, &ew_v, &es_v, &saw_b);
      CHECK(skipped == 0 && saw_b == 0 && g_r3_nested.saw_batch_active_in_lua == 0 &&
            g_r3_nested.b_skip_rc == 1 && g_r3_nested.c_skip_rc == 0 &&
            ents_v == 0 && ew_v == 0 && es_v == 0,
            "P1-5(c): non-skipped OnEntitySleep suspends batch during Lua, catches B->mutate->C, and invalidates on return");
    }

    /* --- P1-6 + P2-13: Raw lookups never invoke __index metamethods on _G, inst, or mt --- */
    {
      int ents_idx, ew_v = 0, ew_rc = 0, es_v = 0, es_rc = 0;
      lua_pushcfunction(L, r3_counting_index_mm);
      lua_setglobal(L, "R3_THROW_MM");
      CHECK(luaL_dostring(L,
          "MT_THROW = { __index = R3_THROW_MM }\n"
          "Ents[3010] = setmetatable({}, MT_THROW)\n" /* no raw components */
          "COMP_MT_META = {}\n"
          "setmetatable(COMP_MT_META, MT_THROW)\n" /* no raw __index on comp mt */
          "Ents[3011] = { components = { c = setmetatable({}, COMP_MT_META) } }\n") == 0,
          "P1-6: setup metamethod traps on inst and component metatable");

      lua_getglobal(L, "Ents");
      ents_idx = lua_gettop(L);
      g_r3_mm_calls = 0;
      CHECK(sj_opt_ut_pw_discover_class_index(L, ents_idx, 3010u) == 0 && g_r3_mm_calls == 0,
            "P1-6: sj_pw_discover_class_index uses rawget on inst.components (0 metamethod calls)");
      CHECK(sj_opt_ut_pw_discover_class_index(L, ents_idx, 3011u) == 0 && g_r3_mm_calls == 0,
            "P1-6: sj_pw_discover_class_index uses rawget on mt.__index (0 metamethod calls)");
      lua_pop(L, 1);

      /* Attach throwing __index to _G while raw _G.Ents / OnEntityWake / OnEntitySleep are nil */
      CHECK(luaL_dostring(L,
          "R3_SAVED_ENTS = Ents; rawset(_G, 'Ents', nil)\n"
          "R3_SAVED_OEW = OnEntityWake; rawset(_G, 'OnEntityWake', nil)\n"
          "R3_SAVED_OES = OnEntitySleep; rawset(_G, 'OnEntitySleep', nil)\n"
          "setmetatable(_G, MT_THROW)\n") == 0,
          "P1-6: install throwing _G.__index with nil raw globals");
      g_r3_mm_calls = 0;
      CHECK(sj_opt_ut_flush_push_ents(L) == 0 && g_r3_mm_calls == 0,
            "P1-6: sj_flush_push_ents uses rawget on _G.Ents (0 metamethod calls)");
      CHECK(sj_opt_ut_try_skip_on_entity_wake(sim, 3005u, 0, &ew_v, &ew_rc) == 0 && g_r3_mm_calls == 0,
            "P1-6/P2-13: sj_verify_stock_entity_wake uses rawget on _G (0 metamethod calls)");
      CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 3005u, 0, &es_v, &es_rc) == 0 && g_r3_mm_calls == 0,
            "P1-6/P2-13: sj_verify_stock_entity_sleep uses rawget on _G (0 metamethod calls)");

      CHECK(luaL_dostring(L,
          "setmetatable(_G, nil)\n"
          "Ents = R3_SAVED_ENTS; R3_SAVED_ENTS = nil\n"
          "OnEntityWake = R3_SAVED_OEW; R3_SAVED_OEW = nil\n"
          "OnEntitySleep = R3_SAVED_OES; R3_SAVED_OES = nil\n") == 0,
          "P1-6: restore _G");
    }

    /* --- P1-7: Redirected EntityScript.__index & parent metatable __index rejected --- */
    {
      int ew_v = 0, ew_rc = 0, es_v = 0, es_rc = 0;
      sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
      /* Baseline: stock EntityScript skips cleanly */
      CHECK(sj_opt_ut_try_skip_on_entity_wake(sim, 3005u, 1, &ew_v, &ew_rc) == 1 && ew_v == 1,
            "P1-7: baseline stock EntityScript skips OnEntityWake");
      CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 3005u, 1, &es_v, &es_rc) == 1 && es_v == 1,
            "P1-7: baseline stock EntityScript skips OnEntitySleep");
      CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 3005u, 0, NULL, NULL) == 1,
            "P1-7: baseline out-of-batch OnEntitySleep skips");

      /* (1) Mod redirects EntityScript.__index = proxy table with OnEntityWake/Sleep */
      CHECK(luaL_dostring(L,
          "EntityScript.__index = setmetatable({ OnEntityWake = function() end, OnEntitySleep = function() end }, { __index = EntityScript })\n") == 0,
          "P1-7: redirect EntityScript.__index");
      /* Out-of-batch fast check MUST reject immediately without invalidation! */
      CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 3005u, 0, NULL, NULL) == 0,
            "P1-7: out-of-batch OnEntitySleep rejects redirected EntityScript.__index");
      sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
      ew_v = 0; ew_rc = 0; es_v = 0; es_rc = 0;
      CHECK(sj_opt_ut_try_skip_on_entity_wake(sim, 3005u, 1, &ew_v, &ew_rc) == 0,
            "P1-7: OnEntityWake rejects redirected EntityScript.__index");
      CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 3005u, 1, &es_v, &es_rc) == 0,
            "P1-7: OnEntitySleep rejects redirected EntityScript.__index");

      /* (2) Mod restores EntityScript.__index = EntityScript, adds parent metatable __index */
      CHECK(luaL_dostring(L,
          "EntityScript.__index = EntityScript\n"
          "setmetatable(EntityScript, { __call = function() end, __index = { OnEntityWake = function() end, OnEntitySleep = function() end } })\n") == 0,
          "P1-7: attach parent metatable __index to EntityScript");
      sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
      ew_v = 0; ew_rc = 0; es_v = 0; es_rc = 0;
      CHECK(sj_opt_ut_try_skip_on_entity_wake(sim, 3005u, 1, &ew_v, &ew_rc) == 0,
            "P1-7: OnEntityWake rejects EntityScript parent metatable __index");
      CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 3005u, 1, &es_v, &es_rc) == 0,
            "P1-7: OnEntitySleep rejects EntityScript parent metatable __index");

      /* Restore stock EntityScript -> recovers cleanly */
      CHECK(luaL_dostring(L, "setmetatable(EntityScript, { __call = function() end })") == 0,
            "P1-7: restore stock EntityScript metatable");
      sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
      ew_v = 0; ew_rc = 0; es_v = 0; es_rc = 0;
      CHECK(sj_opt_ut_try_skip_on_entity_wake(sim, 3005u, 1, &ew_v, &ew_rc) == 1 &&
            sj_opt_ut_try_skip_on_entity_sleep(sim, 3005u, 1, &es_v, &es_rc) == 1,
            "P1-7: stock EntityScript recovers cleanly after restore");
    }

    /* --- P2-14: Class(props) metatable with raw __metatable rejected cleanly --- */
    CHECK(luaL_dostring(L,
        "MT_PROP_HID = { __index = ClassIndex, __metatable = { OnPhysicsWake = function() end, OnEntityWake = function() end } }\n"
        "C_PROP_HID = setmetatable({ _ = {} }, MT_PROP_HID)\n"
        "Ents[3020] = { components = { h = C_PROP_HID } }\n") == 0,
        "P2-14: setup Class(props) component with __metatable");
    sj_opt_ut_pw_ro_setup(L, ents_t, stock_pw_fn, class_idx_fn);
    {
      const GCtab *c_hid;
      uint8_t st = 0u;
      int ents_idx, cidx_idx;
      lua_getglobal(L, "C_PROP_HID"); c_hid = tabV(L->top - 1); lua_pop(L, 1);
      CHECK(sj_opt_ut_pw_ro_comp_safe_cached(c_hid, 0) == 0 &&
            sj_opt_ut_pw_ro_comp_safe_cached(c_hid, 1) == 0,
            "P2-14: Linux PW RO rejects Class(props) with raw __metatable");
      CHECK(sj_opt_ut_wk_check_comp_ew(L, c_hid, class_idx_fn, 1, &st) == 0 && st == 2u,
            "P2-14: Linux WK rejects Class(props) with raw __metatable as UNSAFE(2)");
      lua_getglobal(L, "Ents");       ents_idx = lua_gettop(L);
      lua_getglobal(L, "ClassIndex"); cidx_idx = lua_gettop(L);
      CHECK(sj_opt_ut_pw_check_components_cached(L, ents_idx, 3020u, cidx_idx, 0, 0) == 0,
            "P2-14: legacy PW rejects Class(props) with raw __metatable");
      lua_pop(L, 2);
    }

    sj_opt_ut_pw_ro_setup(NULL, NULL, NULL, NULL);
    sj_dst_opt_on_lua_close(L);
    lua_close(L);
  }
}

/* =========================================================================
** Round-4 Codex Convergence Regression Tests (Linux DST):
**   - P0-1: Cold Class(props) discovery (and Ents lookup) in entity wake/sleep
**           and physics wake runs with ZERO lj_gc_check(L) while raw GCtab*
**           pointers (inst, comps) or g_flush_wake_batch are active; cold
**           sj_wk_keys_ensure suspends g_flush_wake_batch == NULL across GC.
**   - P1-1: Custom inst metatable, nil inst metatable, and non-nil
**           EntityScript.__newindex rejected on BOTH V4 and !V4 fallbacks.
**   - P1-2: VM Class(props) helpers (starvejit_check_components_no_field &
**           starvejit_has_child_field_ex) reject raw mt.__metatable != nil.
**   - P1-3: Out-of-batch OnEntitySleep cache (g_es_g_tab) and C-API wake/sleep
**           verifiers enforce L->env & func->c.env (setfenv + freed g_es_g_tab).
** ========================================================================= */
static int      g_r4_gc_ran = 0;
static int      g_r4_gc_saw_batch = -1;
static uint32_t g_r4_gc_target_guid = 0u;

static int r4_gc_finalizer_c(lua_State *L)
{
  g_r4_gc_ran++;
  g_r4_gc_saw_batch = sj_opt_ut_batch_is_active();
  if (g_r4_gc_target_guid != 0u) {
    lua_getglobal(L, "Ents");
    if (lua_istable(L, -1)) {
      lua_pushnil(L);
      lua_rawseti(L, -2, (int)g_r4_gc_target_guid);
    }
    lua_pop(L, 1);
  }
  return 0;
}

static void r4_arm_hair_trigger_gc(lua_State *L, uint32_t target_guid)
{
  g_r4_gc_ran = 0;
  g_r4_gc_saw_batch = -1;
  g_r4_gc_target_guid = target_guid;
  lua_pushcfunction(L, r4_gc_finalizer_c);
  lua_setglobal(L, "R4_GC_FIN");
  CHECK(luaL_dostring(L,
      "do\n"
      "  local u = newproxy(true)\n"
      "  getmetatable(u).__gc = R4_GC_FIN\n"
      "end\n") == 0,
      "R4: create unreachable newproxy(true) with __gc");
  G(L)->gc.stepmul = 0u;   /* lim = LJ_MAX_MEM: 1 step completes cycle & runs __gc */
  G(L)->gc.threshold = 0u; /* force G(L)->gc.total >= G(L)->gc.threshold */
}

static void r4_disarm_gc(lua_State *L)
{
  G(L)->gc.stepmul = 200u;
  lua_gc(L, LUA_GCCOLLECT, 0);
  g_r4_gc_target_guid = 0u;
}

static int g_r4_newindex_calls = 0;

static int r4_es_newindex_c(lua_State *L)
{
  (void)L;
  g_r4_newindex_calls++;
  return 0;
}

static void test_round4_dst_engine_linux(void)
{
  lua_State *L = luaL_newstate();
  CHECK(L != NULL, "luaL_newstate for Round-4 Linux DST tests");
  if (!L)
    return;
  luaL_openlibs(L);

  CHECK(r2_load_chunk_named(L,
      "Ents = {}\n"
      "function OnPhysicsWake(guid) end\n"
      "function OnPhysicsSleep(guid) end\n"
      "function OnEntityWake(guid) end\n"
      "function OnEntitySleep(guid) end\n",
      "@scripts/mainfunctions.lua"),
      "R4: load stock mainfunctions.lua");
  CHECK(r2_load_chunk_named(L,
      "EntityScript = {}\n"
      "EntityScript.__index = EntityScript\n"
      "setmetatable(EntityScript, { __call = function() end })\n"
      "function EntityScript:PushEvent(ev, data) end\n"
      "function EntityScript:PushEvent_Internal(ev, data) end\n"
      "function EntityScript:_EnableBrain_Internal() end\n"
      "function EntityScript:_DisableBrain_Internal() end\n"
      "function EntityScript:IsInLimbo() return false end\n",
      "@scripts/entityscript.lua"),
      "R4: load stock entityscript.lua");
  /* Stock scripts/class.lua Class(props) __index closure at exact line 28. */
  CHECK(r2_load_chunk_named(L,
      "\n\n\n\n\n\n\n\n\n\n"
      "\n\n\n\n\n\n\n\n\n\n"
      "\n\n\n\n\n\n\n"
      "function R4StockClassIndex(t, k)\n"
      "  local p = rawget(t, '_')[k]\n"
      "  if p ~= nil then return p[1] end\n"
      "  return getmetatable(t)[k]\n"
      "end\n",
      "@scripts/class.lua"),
      "R4: load stock scripts/class.lua line-28 __index");
  CHECK(luaL_dostring(L,
      "assert(debug.getinfo(R4StockClassIndex, 'S').linedefined == 28)\n") == 0,
      "R4: verify R4StockClassIndex is at exact line 28");

  {
    uint8_t sim[0x100], ent_p[0x240], comp_p[0x100];
    int found = 0, rc;

    memset(sim, 0, sizeof(sim));
    memset(ent_p, 0, sizeof(ent_p));
    memset(comp_p, 0, sizeof(comp_p));
    *(lua_State **)(sim + 0xd8) = L;
    *(void **)(ent_p + 0xc8) = sim;
    *(void **)(comp_p + 0x18) = ent_p;

    /* =====================================================================
    ** [R4-DST P0-1] Cold Class(props) discovery & cold key interning GC safety
    ** ===================================================================== */
    CHECK(luaL_dostring(L,
        "MT_R4_PLAIN = {}; MT_R4_PLAIN.__index = MT_R4_PLAIN\n"
        "MT_R4_PROP_SAFE = { __index = R4StockClassIndex }\n"
        "MT_R4_PROP_UNSAFE = { __index = R4StockClassIndex, OnEntityWake = function() end, OnEntitySleep = function() end }\n"
        "Ents[4001] = setmetatable({ sleepstatepending = true, components = { c = setmetatable({}, MT_R4_PLAIN) } }, EntityScript)\n"
        "Ents[4002] = setmetatable({ sleepstatepending = true, components = { p = setmetatable({ _ = {} }, MT_R4_PROP_SAFE) } }, EntityScript)\n"
        "Ents[4003] = setmetatable({ sleepstatepending = true, components = { p = setmetatable({ _ = {} }, MT_R4_PROP_UNSAFE) } }, EntityScript)\n"
        "Ents[4004] = setmetatable({ sleepstatepending = true, components = { p = setmetatable({ _ = { OnEntityWake = { true }, OnEntitySleep = { true } } }, MT_R4_PROP_SAFE) } }, EntityScript)\n") == 0,
        "R4 P0-1: setup entities for cold Class(props) discovery");

    /* (a) Cold reset_wk_keys=1 in-batch with hair-trigger __gc: sj_wk_keys_ensure
           MUST suspend g_flush_wake_batch == NULL if lua_pushstring steps GC! */
    r4_arm_hair_trigger_gc(L, 0u);
    rc = sj_opt_ut_try_skip_on_entity_mode(sim, 4001u, 0, 1, 1, 1, 1, 1, &found);
    CHECK(g_r4_gc_ran == 1 && g_r4_gc_saw_batch == 0,
          "R4 P0-1(a): cold sj_wk_keys_ensure suspends g_flush_wake_batch (NULL) across GC finalizer");
    CHECK(rc == 1 && found == 0,
          "R4 P0-1(a): world with NO Class(props) components yet still skips cleanly");
    r4_disarm_gc(L);

    /* (b) Warm wk_keys, cold Class(props) discovery (g_pw_class_idx_found == 0) on
           OnEntityWake with hair-trigger __gc aimed at Ents[4002]: ZERO lj_gc_check! */
    CHECK(luaL_dostring(L, "Ents[4002].sleepstatepending = true") == 0, "re-arm 4002 pending");
    r4_arm_hair_trigger_gc(L, 4002u);
    rc = sj_opt_ut_try_skip_on_entity_mode(sim, 4002u, 0, 1, 1, 1, 1, 0, &found);
    CHECK(g_r4_gc_ran == 0,
          "R4 P0-1(b): V4 OnEntityWake cold Class(props) discovery executes ZERO lj_gc_check");
    CHECK(rc == 1 && found == 1,
          "R4 P0-1(b): V4 OnEntityWake discovers line-28 Class(props) and skips safe entity");
    /* Prove the hair-trigger __gc really WAS armed and fires on the next lua_pushliteral! */
    lua_pushliteral(L, "r4_trigger_proof_wake");
    lua_pop(L, 1);
    CHECK(g_r4_gc_ran == 1,
          "R4 P0-1(b): hair-trigger __gc fires immediately on control lua_pushliteral");
    r4_disarm_gc(L);
    /* Restore Ents[4002] wiped by control finalizer and check sleepstatepending clear on Sleep! */
    CHECK(luaL_dostring(L,
        "Ents[4002] = setmetatable({ sleepstatepending = true, components = { p = setmetatable({ _ = {} }, MT_R4_PROP_SAFE) } }, EntityScript)\n") == 0,
        "R4 P0-1(c): recreate Ents[4002]");

    /* (c) Cold Class(props) discovery on OnEntitySleep with hair-trigger __gc: ZERO lj_gc_check! */
    r4_arm_hair_trigger_gc(L, 4002u);
    rc = sj_opt_ut_try_skip_on_entity_mode(sim, 4002u, 1, 1, 1, 1, 1, 0, &found);
    CHECK(g_r4_gc_ran == 0 && rc == 1 && found == 1,
          "R4 P0-1(c): V4 OnEntitySleep cold Class(props) discovery executes ZERO lj_gc_check and skips");
    lua_getglobal(L, "Ents");
    lua_rawgeti(L, -1, 4002);
    lua_getfield(L, -1, "sleepstatepending");
    CHECK(lua_isnil(L, -1), "R4 P0-1(c): V4 OnEntitySleep cleared sleepstatepending on live inst");
    lua_pop(L, 3);
    lua_pushliteral(L, "r4_trigger_proof_sleep");
    lua_pop(L, 1);
    CHECK(g_r4_gc_ran == 1,
          "R4 P0-1(c): hair-trigger __gc fires immediately on control lua_pushliteral");
    r4_disarm_gc(L);
    CHECK(luaL_dostring(L,
        "Ents[4002] = setmetatable({ components = { p = setmetatable({ _ = {} }, MT_R4_PROP_SAFE) } }, EntityScript)\n") == 0,
        "R4 P0-1: restore Ents[4002]");

    /* Unsafe Class(props) components (method on mt or in comp._) MUST NOT skip */
    CHECK(sj_opt_ut_try_skip_on_entity_mode(sim, 4003u, 0, 1, 1, 1, 0, 0, NULL) == 0 &&
          sj_opt_ut_try_skip_on_entity_mode(sim, 4003u, 1, 1, 1, 1, 0, 0, NULL) == 0,
          "R4 P0-1: discovered Class(props) rejects method on class metatable");
    CHECK(sj_opt_ut_try_skip_on_entity_mode(sim, 4004u, 0, 1, 1, 1, 0, 0, NULL) == 0 &&
          sj_opt_ut_try_skip_on_entity_mode(sim, 4004u, 1, 1, 1, 1, 0, 0, NULL) == 0,
          "R4 P0-1: discovered Class(props) rejects property entry in comp._");

    /* (d) sj_flush_push_ents & sj_pw_discover_class_index also execute ZERO lj_gc_check */
    {
      int ents_idx;
      r4_arm_hair_trigger_gc(L, 0u);
      CHECK(sj_opt_ut_flush_push_ents(L) == 1 && g_r4_gc_ran == 0,
            "R4 P0-1(d): sj_flush_push_ents executes ZERO lj_gc_check");
      r4_disarm_gc(L);

      lua_getglobal(L, "Ents");
      ents_idx = lua_gettop(L);
      r4_arm_hair_trigger_gc(L, 0u);
      CHECK(sj_opt_ut_pw_discover_class_index(L, ents_idx, 4002u) == 1 && g_r4_gc_ran == 0,
            "R4 P0-1(d): sj_pw_discover_class_index executes ZERO lj_gc_check");
      r4_disarm_gc(L);
      lua_pop(L, 1);
    }

    /* =====================================================================
    ** [R4-DST P1-1] Custom inst metatable, nil inst metatable, & EntityScript.__newindex
    ** ===================================================================== */
    CHECK(luaL_dostring(L,
        "MT_CUSTOM_ENT = setmetatable({\n"
        "  OnEntityWake = function(self) end,\n"
        "  OnEntitySleep = function(self) end,\n"
        "}, { __index = EntityScript })\n"
        "MT_CUSTOM_ENT.__index = MT_CUSTOM_ENT\n"
        "MT_CUSTOM_SG = { __index = function(t, k)\n"
        "  if k == 'sg' then return { GoToState = function() end } end\n"
        "  return EntityScript[k]\n"
        "end }\n"
        "Ents[4010] = setmetatable({ components = {} }, MT_CUSTOM_ENT)\n"
        "Ents[4011] = setmetatable({ components = {} }, MT_CUSTOM_SG)\n"
        "Ents[4012] = { components = {} }\n" /* plain table: metatable == NULL */
        "Ents[4013] = setmetatable({ components = {} }, EntityScript)\n") == 0,
        "R4 P1-1: setup custom-MT, nil-MT, and stock-MT entities");

    /* Baseline stock EntityScript skips on both V4 and !V4 */
    sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
    CHECK(sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 0, 1, 1, 1, 0, 0, NULL) == 1 &&
          sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 1, 1, 1, 1, 0, 0, NULL) == 1 &&
          sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 0, 1, 0, 1, 0, 0, NULL) == 1 &&
          sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 0, 1, 0, 0, 0, 0, NULL) == 1 &&
          sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 1, 1, 0, 1, 0, 0, NULL) == 1,
          "R4 P1-1: stock EntityScript entity skips on V4 and !V4");

    /* (a) Custom subclass & function-__index entity metatables MUST return 0 on V4 and !V4 */
    {
      uint32_t g;
      for (g = 4010u; g <= 4012u; g++) {
        CHECK(sj_opt_ut_try_skip_on_entity_mode(sim, g, 0, 1, 1, 1, 0, 0, NULL) == 0 &&
              sj_opt_ut_try_skip_on_entity_mode(sim, g, 1, 1, 1, 1, 0, 0, NULL) == 0 &&
              sj_opt_ut_try_skip_on_entity_mode(sim, g, 1, 0, 1, 1, 0, 0, NULL) == 0 &&
              sj_opt_ut_try_skip_on_entity_mode(sim, g, 0, 1, 0, 1, 0, 0, NULL) == 0 &&
              sj_opt_ut_try_skip_on_entity_mode(sim, g, 0, 1, 0, 0, 0, 0, NULL) == 0 &&
              sj_opt_ut_try_skip_on_entity_mode(sim, g, 1, 1, 0, 1, 0, 0, NULL) == 0,
              "R4 P1-1(a/b): non-EntityScript or nil-metatable inst NEVER skips on V4 or !V4");
      }
    }

    /* (b) EntityScript.__newindex ~= nil MUST reject verification (ok = 0) on ALL paths */
    lua_pushcfunction(L, r4_es_newindex_c);
    lua_setglobal(L, "R4_ES_NEWINDEX");
    /* Warm out-of-batch sleep cache before installing EntityScript.__newindex */
    CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 4013u, 0, NULL, NULL) == 1,
          "R4 P1-1(c): warm out-of-batch sleep before __newindex");
    CHECK(luaL_dostring(L, "EntityScript.__newindex = R4_ES_NEWINDEX") == 0,
          "R4 P1-1(c): install EntityScript.__newindex");
    /* Out-of-batch fast sleep check MUST immediately reject without prior invalidation */
    CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 4013u, 0, NULL, NULL) == 0,
          "R4 P1-1(c): out-of-batch sleep immediately rejects EntityScript.__newindex");
    sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
    CHECK(sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 0, 1, 1, 1, 0, 0, NULL) == 0 &&
          sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 1, 1, 1, 1, 0, 0, NULL) == 0 &&
          sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 0, 1, 0, 1, 0, 0, NULL) == 0 &&
          sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 0, 1, 0, 0, 0, 0, NULL) == 0 &&
          sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 1, 1, 0, 1, 0, 0, NULL) == 0,
          "R4 P1-1(c): EntityScript.__newindex rejected on V4 and !V4 wake/sleep");
    CHECK(luaL_dostring(L, "EntityScript.__newindex = nil") == 0,
          "R4 P1-1(c): remove EntityScript.__newindex");
    sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
    CHECK(sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 0, 1, 1, 1, 0, 0, NULL) == 1 &&
          sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 1, 1, 0, 1, 0, 0, NULL) == 1,
          "R4 P1-1(c): skipping recovers after EntityScript.__newindex cleared");

    /* =====================================================================
    ** [R4-DST P1-2] VM Class(props) helpers (__metatable guard in lj_api.c)
    ** ===================================================================== */
    CHECK(luaL_dostring(L,
        "MT_R4_P12_TAB = {\n"
        "  __index = R4StockClassIndex,\n"
        "  __metatable = {\n"
        "    OnPhysicsWake = function() end,\n"
        "    OnEntityWake = function() end,\n"
        "    OnEntitySleep = function() end,\n"
        "  },\n"
        "}\n"
        "MT_R4_P12_FALSE = { __index = R4StockClassIndex, __metatable = false }\n"
        "Ents[4020] = setmetatable({ components = { h = setmetatable({ _ = {} }, MT_R4_P12_TAB) } }, EntityScript)\n"
        "Ents[4021] = setmetatable({ components = { h = setmetatable({ _ = {} }, MT_R4_P12_FALSE) } }, EntityScript)\n") == 0,
        "R4 P1-2: setup Class(props) components with __metatable table and false");
    sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
    {
      int ents_idx, cidx_idx, pw_v = 0;
      lua_getglobal(L, "Ents");              ents_idx = lua_gettop(L);
      lua_getglobal(L, "R4StockClassIndex"); cidx_idx = lua_gettop(L);

      /* Ensure g_pw_class_idx_ptr is discovered from Ents[4002] */
      CHECK(sj_opt_ut_pw_discover_class_index(L, ents_idx, 4002u) == 1,
            "R4 P1-2: discover R4StockClassIndex");

      /* 1. starvejit_check_components_no_field via sj_pw_check_components_cached (empu_v2=1) */
      CHECK(sj_opt_ut_pw_check_components_cached(L, ents_idx, 4002u, cidx_idx, 1, 1) == 1,
            "R4 P1-2: clean Class(props) accepted by starvejit_check_components_no_field");
      CHECK(sj_opt_ut_pw_check_components_cached(L, ents_idx, 4020u, cidx_idx, 1, 1) == 0 &&
            sj_opt_ut_pw_check_components_cached(L, ents_idx, 4021u, cidx_idx, 1, 1) == 0,
            "R4 P1-2: starvejit_check_components_no_field rejects Class(props) with __metatable");
      lua_pop(L, 2);

      /* 2. starvejit_has_child_field_ex via sj_try_skip_on_physics_wake C-API (flush_fast=0) */
      *(uint32_t *)(ent_p + 0x08) = 4002u;
      CHECK(sj_opt_ut_try_skip_pw_capi_only(comp_p, 1, 0, 0, 0, 1, &pw_v) == 1,
            "R4 P1-2: clean Class(props) accepted by starvejit_has_child_field_ex");
      *(uint32_t *)(ent_p + 0x08) = 4020u;
      CHECK(sj_opt_ut_try_skip_pw_capi_only(comp_p, 1, 1, 0, 0, 1, &pw_v) == 0,
            "R4 P1-2: starvejit_has_child_field_ex rejects Class(props) with __metatable table");
      *(uint32_t *)(ent_p + 0x08) = 4021u;
      CHECK(sj_opt_ut_try_skip_pw_capi_only(comp_p, 1, 1, 0, 0, 1, &pw_v) == 0,
            "R4 P1-2: starvejit_has_child_field_ex rejects Class(props) with __metatable=false");

      /* 3. !g_opt_empu_v4 entity wake & sleep fallbacks (starvejit_check_components_no_field) */
      CHECK(sj_opt_ut_try_skip_on_entity_mode(sim, 4002u, 0, 1, 0, 1, 0, 0, NULL) == 1 &&
            sj_opt_ut_try_skip_on_entity_mode(sim, 4002u, 1, 1, 0, 1, 0, 0, NULL) == 1,
            "R4 P1-2: !V4 entity wake/sleep accepts clean Class(props)");
      CHECK(sj_opt_ut_try_skip_on_entity_mode(sim, 4020u, 0, 1, 0, 1, 0, 0, NULL) == 0 &&
            sj_opt_ut_try_skip_on_entity_mode(sim, 4020u, 1, 1, 0, 1, 0, 0, NULL) == 0 &&
            sj_opt_ut_try_skip_on_entity_mode(sim, 4021u, 0, 1, 0, 1, 0, 0, NULL) == 0 &&
            sj_opt_ut_try_skip_on_entity_mode(sim, 4021u, 1, 1, 0, 1, 0, 0, NULL) == 0,
            "R4 P1-2: !V4 entity wake/sleep rejects Class(props) with __metatable");
    }

    /* =====================================================================
    ** [R4-DST P1-3] L->env & func->c.env (setfenv) + freed g_es_g_tab UAF guard
    ** ===================================================================== */
    sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
    CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 4013u, 0, NULL, NULL) == 1,
          "R4 P1-3: warm out-of-batch OnEntitySleep cache in _G");

    /* (a) setfenv(OnEntitySleep, custom_env) while L->env stays _G */
    {
      int orig_g_ref;
      lua_pushvalue(L, LUA_GLOBALSINDEX);
      orig_g_ref = luaL_ref(L, LUA_REGISTRYINDEX);

      CHECK(luaL_dostring(L,
          "R4_ORIG_G = _G\n"
          "setfenv(OnEntitySleep, { Ents = {} })\n") == 0,
          "R4 P1-3(a): rebind OnEntitySleep closure env");
      CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 4013u, 0, NULL, NULL) == 0,
            "R4 P1-3(a): out-of-batch sleep catches setfenv(OnEntitySleep, custom_env) without invalidation");
      sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
      CHECK(sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 1, 1, 1, 1, 0, 0, NULL) == 0,
            "R4 P1-3(a): in-batch sleep verifier rejects setfenv(OnEntitySleep, custom_env)");
      CHECK(luaL_dostring(L, "setfenv(OnEntitySleep, R4_ORIG_G)") == 0,
            "R4 P1-3(a): restore OnEntitySleep env");
      sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
      CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 4013u, 0, NULL, NULL) == 1,
            "R4 P1-3(a): out-of-batch sleep recovers after OnEntitySleep env restored");

      /* (b) setfenv(0, rep_custom) with custom OnEntitySleep */
      CHECK(luaL_dostring(L,
          "local rep_custom = {\n"
          "  Ents = Ents, EntityScript = EntityScript,\n"
          "  OnEntitySleep = function(guid) end,\n"
          "}\n"
          "setfenv(0, rep_custom)\n") == 0,
          "R4 P1-3(b): setfenv(0, rep_custom)");
      CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 4013u, 0, NULL, NULL) == 0,
            "R4 P1-3(b): out-of-batch sleep catches setfenv(0, rep_custom) without invalidation");
      lua_rawgeti(L, LUA_REGISTRYINDEX, orig_g_ref);
      lua_replace(L, LUA_GLOBALSINDEX);
      sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
      CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 4013u, 0, NULL, NULL) == 1,
            "R4 P1-3(b): re-warm out-of-batch sleep in _G");

      /* (c) Stock OnEntitySleep/OnEntityWake copied into new thread env while bound to R4_ORIG_G */
      CHECK(luaL_dostring(L,
          "local rep_mis = {\n"
          "  Ents = { [4013] = setmetatable({ components = {} }, EntityScript) },\n"
          "  EntityScript = EntityScript,\n"
          "  OnEntitySleep = OnEntitySleep,\n"
          "  OnEntityWake = OnEntityWake,\n"
          "  OnPhysicsWake = OnPhysicsWake,\n"
          "}\n"
          "setfenv(0, rep_mis)\n") == 0,
          "R4 P1-3(c): setfenv(0, rep_mis) with stock closures bound to R4_ORIG_G");
      CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 4013u, 0, NULL, NULL) == 0,
            "R4 P1-3(c): out-of-batch sleep rejects stock OnEntitySleep when func->c.env != L->env");
      sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
      CHECK(sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 0, 1, 1, 1, 0, 0, NULL) == 0 &&
            sj_opt_ut_try_skip_on_entity_mode(sim, 4013u, 1, 1, 1, 1, 0, 0, NULL) == 0,
            "R4 P1-3(c): cold wake/sleep verifiers reject stock closures when func->c.env != L->env");
      *(uint32_t *)(ent_p + 0x08) = 4013u;
      {
        int pw_v = 0;
        CHECK(sj_opt_ut_try_skip_pw_capi_only(comp_p, 1, 0, 0, 1, 1, &pw_v) == 0 && pw_v == -1,
              "R4 P1-3(c): C-API OnPhysicsWake rejects stock closure when func->c.env != L->env");
      }
      lua_rawgeti(L, LUA_REGISTRYINDEX, orig_g_ref);
      lua_replace(L, LUA_GLOBALSINDEX);

      /* (d) Freed/collected g_es_g_tab UAF test: warm g_es_g_tab on temp_env, restore _G,
             GC-collect temp_env, then call out-of-batch sleep WITHOUT invalidation! */
      CHECK(luaL_dostring(L,
          "do\n"
          "  local temp_env = {\n"
          "    Ents = Ents, EntityScript = EntityScript,\n"
          "    OnEntitySleep = OnEntitySleep,\n"
          "  }\n"
          "  setfenv(OnEntitySleep, temp_env)\n"
          "  setfenv(0, temp_env)\n"
          "end\n") == 0,
          "R4 P1-3(d): switch thread & OnEntitySleep to temp_env");
      sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
      CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 4013u, 0, NULL, NULL) == 1,
            "R4 P1-3(d): warm g_es_g_tab = temp_env");
      lua_rawgeti(L, LUA_REGISTRYINDEX, orig_g_ref);
      lua_pushvalue(L, -1);
      lua_replace(L, LUA_GLOBALSINDEX);
      lua_getfield(L, -1, "OnEntitySleep");
      lua_pushvalue(L, -2);
      CHECK(lua_setfenv(L, -2) == 1, "R4 P1-3(d): restore OnEntitySleep env to R4_ORIG_G");
      lua_pop(L, 2); /* OnEntitySleep, R4_ORIG_G */
      luaL_unref(L, LUA_REGISTRYINDEX, orig_g_ref);
      /* Collect temp_env completely (2 full GC cycles) WITHOUT calling batch invalidation! */
      lua_gc(L, LUA_GCCOLLECT, 0);
      lua_gc(L, LUA_GCCOLLECT, 0);
      CHECK(sj_opt_ut_try_skip_on_entity_sleep(sim, 4013u, 0, NULL, NULL) == 1,
            "R4 P1-3(d): out-of-batch sleep checks g_es_g_tab == tabref(L->env) BEFORE deref and re-verifies _G");
    }

    /* (e) OnEntityWake & C-API OnPhysicsWake setfenv(fn, custom_env) checks (cold + recheck) */
    {
      int ew_v = 1, ew_rc = 1, pw_v = 0;
      CHECK(luaL_dostring(L,
          "setfenv(OnEntityWake, { Ents = {} })\n"
          "setfenv(OnPhysicsWake, { Ents = {} })\n") == 0,
          "R4 P1-3(e): rebind OnEntityWake & OnPhysicsWake envs");
      CHECK(sj_opt_ut_try_skip_on_entity_wake(sim, 4013u, 1, &ew_v, &ew_rc) == 0 && ew_v == -1,
            "R4 P1-3(e): OnEntityWake recheck rejects setfenv(OnEntityWake, custom_env)");
      *(uint32_t *)(ent_p + 0x08) = 4013u;
      CHECK(sj_opt_ut_try_skip_pw_capi_only(comp_p, 1, 0, 0, 1, 1, &pw_v) == 0 && pw_v == -1,
            "R4 P1-3(e): C-API OnPhysicsWake cold check rejects setfenv(OnPhysicsWake, custom_env)");
      CHECK(sj_opt_ut_try_skip_pw_capi_only(comp_p, 1, 1, 1, 1, 1, &pw_v) == 0 && pw_v == -1,
            "R4 P1-3(e): C-API OnPhysicsWake pw_recheck rejects setfenv(OnPhysicsWake, custom_env)");

      CHECK(luaL_dostring(L,
          "setfenv(OnEntityWake, _G)\n"
          "setfenv(OnPhysicsWake, _G)\n"
          "R4_ORIG_G = nil\n") == 0,
          "R4 P1-3(e): restore OnEntityWake & OnPhysicsWake envs");
      sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
      ew_v = 0; ew_rc = 0;
      CHECK(sj_opt_ut_try_skip_on_entity_wake(sim, 4013u, 1, &ew_v, &ew_rc) == 1 && ew_v == 1 &&
            sj_opt_ut_try_skip_pw_capi_only(comp_p, 1, 0, 0, 1, 1, &pw_v) == 1 && pw_v == 1,
            "R4 P1-3(e): OnEntityWake & C-API OnPhysicsWake recover after env restored");
    }
  }

  sj_opt_ut_pw_ro_setup(NULL, NULL, NULL, NULL);
  sj_dst_opt_on_lua_close(L);
  lua_close(L);
}

/* =========================================================================
** Round-5 Convergence Regression Tests (Linux DST):
**   1. [R5-DST-1] sj_try_skip_on_physics_wake, sj_pw_ensure_str_refs, and
**      sj_pw_ensure_state:
**      - Cold sj_pw_ensure_str_refs suspends g_flush_wake_batch == NULL across
**        string interning and invalidates batch on restore so pure-Lua __gc
**        mutations to _G.Ents / _G.OnPhysicsWake / component MTs are observed.
**      - Warm sj_try_skip_on_physics_wake executes ZERO lj_gc_check across
**        first-of-batch (!b->pw_verified), Opt 61B g_pw_ro_* pinning,
**        b->pw_recheck, and !g_opt_empu_v2 sj_pw_check_components_cached.
**      - sj_pw_ensure_state unifies G(L) + g_pw_ro_L reset.
**   2. [R5-DST-2] sj_wk_keys_ensure unconditional batch invalidation on
**      pure-Lua __gc mutations + sj_wk_check_comp_no_method_gctab depth == 0
**      guard when Class(props) __index is reached via table __index chain.
** ========================================================================= */
static int g_r5_gc_mode = 0;

static int r5_gc_finalizer_c(lua_State *L)
{
  g_r4_gc_ran++;
  g_r4_gc_saw_batch = sj_opt_ut_batch_is_active();
  if (g_r5_gc_mode == 1) {
    (void)luaL_dostring(L,
      "MT_R5_COMP.OnEntityWake = function() end\n"
      "Ents = {\n"
      "  [5001] = Ents[5001],\n"
      "  [5002] = setmetatable({ sleepstatepending = true, OnPhysicsWake = function() end, components = { c = setmetatable({}, MT_R5_COMP) } }, EntityScript),\n"
      "  [5003] = setmetatable({ sleepstatepending = true, components = { c = setmetatable({}, MT_R5_COMP) } }, EntityScript),\n"
      "}\n");
  } else if (g_r5_gc_mode == 2) {
    (void)luaL_dostring(L,
      "Ents = {\n"
      "  [5010] = setmetatable({ sleepstatepending = true, OnEntityWake = function() end, components = {} }, EntityScript),\n"
      "  [5011] = setmetatable({ sleepstatepending = true, OnPhysicsWake = function() end, components = {} }, EntityScript),\n"
      "}\n"
      "R5_SAVED_ONPW = OnPhysicsWake\n"
      "OnPhysicsWake = function(guid) end\n");
  }
  return 0;
}

static void r5_arm_hair_trigger_gc(lua_State *L, int mode)
{
  g_r4_gc_ran = 0;
  g_r4_gc_saw_batch = -1;
  g_r5_gc_mode = mode;
  lua_pushcfunction(L, r5_gc_finalizer_c);
  lua_setglobal(L, "R5_GC_FIN");
  CHECK(luaL_dostring(L,
      "do\n"
      "  local u = newproxy(true)\n"
      "  getmetatable(u).__gc = R5_GC_FIN\n"
      "end\n") == 0,
      "R5: create unreachable newproxy(true) with __gc");
  G(L)->gc.stepmul = 0u;
  G(L)->gc.threshold = 0u;
}

static void test_round5_dst_engine_linux(void)
{
  lua_State *L = luaL_newstate();
  CHECK(L != NULL, "luaL_newstate for Round-5 Linux DST tests");
  if (!L)
    return;
  luaL_openlibs(L);

  CHECK(r2_load_chunk_named(L,
      "Ents = {}\n"
      "function OnPhysicsWake(guid) end\n"
      "function OnPhysicsSleep(guid) end\n"
      "function OnEntityWake(guid) end\n"
      "function OnEntitySleep(guid) end\n",
      "@scripts/mainfunctions.lua"),
      "R5: load stock mainfunctions.lua");
  CHECK(r2_load_chunk_named(L,
      "EntityScript = {}\n"
      "EntityScript.__index = EntityScript\n"
      "setmetatable(EntityScript, { __call = function() end })\n"
      "function EntityScript:PushEvent(ev, data) end\n"
      "function EntityScript:PushEvent_Internal(ev, data) end\n"
      "function EntityScript:_EnableBrain_Internal() end\n"
      "function EntityScript:_DisableBrain_Internal() end\n"
      "function EntityScript:IsInLimbo() return false end\n",
      "@scripts/entityscript.lua"),
      "R5: load stock entityscript.lua");
  CHECK(r2_load_chunk_named(L,
      "\n\n\n\n\n\n\n\n\n\n"
      "\n\n\n\n\n\n\n\n\n\n"
      "\n\n\n\n\n\n\n"
      "function R5StockClassIndex(t, k)\n"
      "  local p = rawget(t, '_')[k]\n"
      "  if p ~= nil then return p[1] end\n"
      "  return getmetatable(t)[k]\n"
      "end\n",
      "@scripts/class.lua"),
      "R5: load stock scripts/class.lua line-28 __index");

  {
    uint8_t sim[0x100], ent_p[0x240], comp_p[0x100];
    memset(sim, 0, sizeof(sim));
    memset(ent_p, 0, sizeof(ent_p));
    memset(comp_p, 0, sizeof(comp_p));
    *(lua_State **)(sim + 0xd8) = L;
    *(void **)(ent_p + 0xc8) = sim;
    *(void **)(comp_p + 0x18) = ent_p;

    /* [R5-DST-1] Cold sj_pw_ensure_str_refs + warm ZERO lj_gc_check + sj_pw_ensure_state */
    CHECK(luaL_dostring(L,
        "MT_R5_COMP = {}; MT_R5_COMP.__index = MT_R5_COMP\n"
        "Ents[5001] = setmetatable({ sleepstatepending = true, components = { c = setmetatable({}, MT_R5_COMP) } }, EntityScript)\n"
        "Ents[5002] = setmetatable({ sleepstatepending = true, components = { c = setmetatable({}, MT_R5_COMP) } }, EntityScript)\n"
        "Ents[5003] = setmetatable({ sleepstatepending = true, components = { c = setmetatable({}, MT_R5_COMP) } }, EntityScript)\n") == 0,
        "R5-DST-1: setup entities 5001..5003");

    CHECK(sj_opt_ut_try_skip_on_entity_mode(sim, 5001u, 0, 0, 1, 1, 0, 1, NULL) == 1,
          "R5-DST-1(a): warm wk_keys outside batch");
    CHECK(luaL_dostring(L, "Ents[5001].sleepstatepending = true") == 0, "re-arm 5001");

    sj_opt_ut_r5_shared_batch_begin(L);
    CHECK(sj_opt_ut_r5_try_skip_ew_in_shared_batch(sim, 5001u, 1, 0) == 1,
          "R5-DST-1(a): populate batch.ents_verified/ew_verified & MT_R5_COMP SAFE cache on 5001");
    sj_opt_ut_r5_pw_reset_state();
    r5_arm_hair_trigger_gc(L, 1);
    *(uint32_t *)(ent_p + 0x08) = 5002u;
    CHECK(sj_opt_ut_r5_try_skip_pw_in_shared_batch(comp_p, 1, 1, 1) == 0,
          "R5-DST-1(a): cold PW sees __gc-replaced Ents[5002].OnPhysicsWake and does NOT skip");
    CHECK(g_r4_gc_ran == 1 && g_r4_gc_saw_batch == 0,
          "R5-DST-1(a): cold sj_pw_ensure_str_refs ran __gc with g_flush_wake_batch == NULL");
    CHECK(sj_opt_ut_r5_try_skip_ew_in_shared_batch(sim, 5003u, 1, 0) == 0,
          "R5-DST-1(a): invalidated batch & MT epoch observe __gc-installed MT_R5_COMP.OnEntityWake");
    sj_opt_ut_r5_shared_batch_end(NULL, NULL, NULL, NULL);
    r4_disarm_gc(L);

    CHECK(luaL_dostring(L,
        "MT_R5_COMP.OnEntityWake = nil\n"
        "Ents[5002].OnPhysicsWake = nil\n") == 0,
        "R5-DST-1(b): clear 5002 OnPhysicsWake");
    sj_opt_ut_pw_ro_setup(NULL, NULL, NULL, NULL);
    r5_arm_hair_trigger_gc(L, 0);
    sj_opt_ut_r5_shared_batch_begin(L);
    *(uint32_t *)(ent_p + 0x08) = 5002u;
    CHECK(sj_opt_ut_r5_try_skip_pw_in_shared_batch(comp_p, 0, 1, 1) == 1 && g_r4_gc_ran == 0,
          "R5-DST-1(b): warm first-of-batch (!pw_verified) + Opt 61B pinning executes ZERO lj_gc_check");
    sj_opt_ut_r5_shared_batch_end(NULL, NULL, NULL, NULL);

    {
      int pw_v = 0;
      CHECK(sj_opt_ut_try_skip_pw_capi_only(comp_p, 1, 1, 1, 1, 1, &pw_v) == 1 &&
            pw_v == 1 && g_r4_gc_ran == 0,
            "R5-DST-1(b): warm b->pw_recheck executes ZERO lj_gc_check");
      CHECK(sj_opt_ut_try_skip_pw_capi_only(comp_p, 1, 0, 0, 1, 0, &pw_v) == 1 &&
            pw_v == 1 && g_r4_gc_ran == 0,
            "R5-DST-1(b): warm !empu_v2 sj_pw_check_components_cached executes ZERO lj_gc_check");
      lua_pushliteral(L, "__r5_dst1_gc_control__");
      lua_pop(L, 1);
      CHECK(g_r4_gc_ran == 1, "R5-DST-1(b): control lua_pushliteral confirms hair-trigger __gc was armed");
    }
    r4_disarm_gc(L);

    CHECK(sj_opt_ut_r5_pw_ensure_state_ro_matches(L) == 1,
          "R5-DST-1(c): g_pw_ro_L == L after Opt 61B pinning");
    {
      lua_State *co = lua_newthread(L);
      CHECK(sj_opt_ut_r5_pw_ensure_state_ro_matches(co) == 0,
            "R5-DST-1(c): sj_pw_ensure_state(co) resets g_pw_ro_L so g_pw_L and g_pw_ro_L never desync");
      lua_pop(L, 1);
    }

    /* [R5-DST-2(a)] sj_wk_keys_ensure unconditional batch invalidation */
    CHECK(luaL_dostring(L,
        "Ents = {\n"
        "  [5010] = setmetatable({ sleepstatepending = true, components = {} }, EntityScript),\n"
        "  [5011] = setmetatable({ sleepstatepending = true, components = {} }, EntityScript),\n"
        "}\n") == 0,
        "R5-DST-2(a): setup initial clean Ents[5010..5011]");
    sj_opt_ut_r5_shared_batch_begin(L);
    *(uint32_t *)(ent_p + 0x08) = 5011u;
    CHECK(sj_opt_ut_r5_try_skip_pw_in_shared_batch(comp_p, 0, 1, 1) == 1,
          "R5-DST-2(a): physics wake caches initial Ents & pw_verified=1 in batch");
    r5_arm_hair_trigger_gc(L, 2);
    CHECK(sj_opt_ut_r5_try_skip_ew_in_shared_batch(sim, 5010u, 1, 1) == 0,
          "R5-DST-2(a): cold sj_wk_keys_ensure invalidates batch so new Ents[5010].OnEntityWake is NOT skipped");
    CHECK(g_r4_gc_ran == 1 && g_r4_gc_saw_batch == 0,
          "R5-DST-2(a): cold sj_wk_keys_ensure ran __gc with g_flush_wake_batch == NULL");
    CHECK(sj_opt_ut_r5_try_skip_pw_in_shared_batch(comp_p, 0, 1, 1) == 0,
          "R5-DST-2(a): subsequent physics wake in same batch catches __gc-replaced OnPhysicsWake/Ents");
    sj_opt_ut_r5_shared_batch_end(NULL, NULL, NULL, NULL);
    r4_disarm_gc(L);
    CHECK(luaL_dostring(L, "OnPhysicsWake = R5_SAVED_ONPW; R5_SAVED_ONPW = nil") == 0,
          "R5-DST-2(a): restore stock OnPhysicsWake");

    /* [R5-DST-2(b)] sj_wk_check_comp_no_method_gctab depth == 0 guard */
    CHECK(luaL_dostring(L,
        "MT_R5_PROP = { __index = R5StockClassIndex }\n"
        "R5_PROXY_TARGET = setmetatable({\n"
        "  _ = {\n"
        "    OnEntityWake = { function() return 'woke_via_target' end },\n"
        "    OnEntitySleep = { function() return 'slept_via_target' end },\n"
        "  }\n"
        "}, MT_R5_PROP)\n"
        "MT_R5_CHAIN = { __index = R5_PROXY_TARGET }\n"
        "R5_CHAIN_COMP = setmetatable({ _ = {} }, MT_R5_CHAIN)\n"
        "assert(type(R5_CHAIN_COMP.OnEntityWake) == 'function')\n"
        "assert(type(R5_CHAIN_COMP.OnEntitySleep) == 'function')\n"
        "Ents[5020] = setmetatable({ sleepstatepending = true, components = { p = setmetatable({ _ = {} }, MT_R5_PROP) } }, EntityScript)\n"
        "Ents[5021] = setmetatable({ sleepstatepending = true, components = { c = R5_CHAIN_COMP } }, EntityScript)\n") == 0,
        "R5-DST-2(b): setup depth-1 table __index -> Class(props) component");
    sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
    {
      const GCtab *chain_comp;
      const void *class_idx_fn;
      uint8_t st1 = 0u, st2 = 0u;
      lua_getglobal(L, "R5_CHAIN_COMP");     chain_comp = tabV(L->top - 1); lua_pop(L, 1);
      lua_getglobal(L, "R5StockClassIndex"); class_idx_fn = lua_topointer(L, -1); lua_pop(L, 1);

      CHECK(sj_opt_ut_wk_check_comp_ew(L, chain_comp, class_idx_fn, 1, &st1) == 0 && st1 == 2u,
            "R5-DST-2(b): sj_wk_check_comp_no_method_gctab rejects depth>0 Class(props) as UNSAFE(2) on miss");
      CHECK(sj_opt_ut_wk_check_comp_ew(L, chain_comp, class_idx_fn, 1, &st2) == 0 && st2 == 2u,
            "R5-DST-2(b): sj_wk_check_comp_no_method_gctab rejects depth>0 Class(props) on cache hit");

      CHECK(sj_opt_ut_try_skip_on_entity_mode(sim, 5020u, 0, 1, 1, 1, 1, 0, NULL) == 1,
            "R5-DST-2(b): depth-0 clean Class(props) entity 5020 skips OnEntityWake");
      CHECK(sj_opt_ut_try_skip_on_entity_mode(sim, 5021u, 0, 1, 1, 1, 0, 0, NULL) == 0 &&
            sj_opt_ut_try_skip_on_entity_mode(sim, 5021u, 1, 1, 1, 1, 0, 0, NULL) == 0 &&
            sj_opt_ut_try_skip_on_entity_mode(sim, 5021u, 0, 1, 0, 1, 0, 0, NULL) == 0 &&
            sj_opt_ut_try_skip_on_entity_mode(sim, 5021u, 1, 1, 0, 1, 0, 0, NULL) == 0,
            "R5-DST-2(b): depth-1 chained Class(props) entity 5021 never skips wake/sleep on V4 or !V4");
    }
  }

  sj_opt_ut_pw_ro_setup(NULL, NULL, NULL, NULL);
  sj_dst_opt_on_lua_close(L);
  lua_close(L);
}

/* Round-6 Complete Non-VM Audit Regression Tests (Linux DST):
**   [DST-R6-P0-1], [Codex-a2b-P0-01], [DST-R6-P1-2], and 4 Round-6 Shards. */
typedef struct R6DbvtNode {
  float mins[4], maxs[4];
  struct R6DbvtNode *parent, *child0, *child1;
} R6DbvtNode;
typedef struct R6DbvtPair { const R6DbvtNode *a, *b; } R6DbvtPair;

extern size_t sj_bt_expand_dbvt_frontier(R6DbvtPair cur_q[512], size_t n_cur, size_t target);
extern void   sj_opt_ut_r6_run_wall_update(void **ents, size_t n_ents, int emwu_fast, int evfast_sg,
                                           void (*mock_push_ev)(void *, const char *, uint32_t));
extern SjEntNetCache *sj_opt_ut_r6_ent_cache_get(void *ent, int create);
extern void   sj_opt_ut_r6_ent_cache_remove(void *ent);
extern int    sj_opt_ut_r6_verify_stock_push_event(lua_State *L, const uint8_t *sim, int *out_sg_brain_ok);
extern int    sj_opt_ut_r6_test_ev_ptr_release_clear(const uint8_t *sim, const char *ep, uint32_t elen);
extern int    sj_opt_ut_r6_call_tilechunk_serialize(void *chunk, void *sp, int (*orig_fn)(void *, void *),
                                                    void (*bs_write_fn)(void *, const void *, uint32_t, uint8_t));
extern uint32_t sj_opt_ut_r6_tc_invalid_count(void);
extern void   sj_opt_ut_r6_nv_hash_store_probe(const GCstr *gs, uint32_t *out_h);
extern int    sj_opt_ut_r6_nv_hash_cache_is_zero(void);

typedef struct R6BoundedAlloc { size_t used, cap; int fail_countdown; } R6BoundedAlloc;

static void *r6_bounded_alloc_fn(void *ud, void *ptr, size_t osize, size_t nsize)
{
  R6BoundedAlloc *a = (R6BoundedAlloc *)ud;
  size_t old_sz = ptr ? osize : 0u;
  void *np;
  if (nsize == 0u) {
    a->used = (a->used >= old_sz) ? (a->used - old_sz) : 0u;
    free(ptr);
    return NULL;
  }
  if (a->fail_countdown > 0 && --a->fail_countdown == 0) return NULL;
  if (nsize > old_sz && a->used + (nsize - old_sz) > a->cap) return NULL;
  np = realloc(ptr, nsize);
  if (!np) return NULL;
  a->used = a->used - old_sz + nsize;
  return np;
}

typedef struct R6RbNode {
  uint32_t color, pad0;
  struct R6RbNode *parent, *left, *right;
  uint32_t key, pad1;
  uint8_t *val;
} R6RbNode;

static void r6_init_1nv_ent(uint8_t *ent, R6RbNode *nd, uint8_t *nv,
                            void *sim, uint32_t guid, const char *ev_name)
{
  size_t slen = ev_name ? strlen(ev_name) : 0u;
  R6RbNode *hdr = (R6RbNode *)(ent + 0x180);
  memset(ent, 0, 0x240); memset(nd, 0, sizeof(*nd)); memset(nv, 0, 0x40);
  *(uint32_t *)(ent + 0x08) = guid;
  *(void **)(ent + 0xc8) = sim;
  *(uint64_t *)(ent + 0x1a0) = 1ULL;
  ent[0x1a9] = 0x02u;
  nv[0x08] = 0x03u;
  *(const char **)(nv + 0x10) = ev_name;
  *(uint64_t *)(nv + 0x18) = (uint64_t)slen;
  *(void **)(nv + 0x30) = ent;
  nd->parent = hdr; nd->val = nv;
  hdr->parent = nd; hdr->left = nd; hdr->right = nd;
}

static lua_State *g_r6_L = NULL;
static int        g_r6_fired_cnt = 0, g_r6_mutate_mode = 0;
static uint32_t   g_r6_fired_guids[32];
static char       g_r6_fired_names[32][64];

static void r6_mock_push_ev(void *sim, const char *name, uint32_t guid)
{
  (void)sim;
  if (g_r6_fired_cnt < 32) {
    g_r6_fired_guids[g_r6_fired_cnt] = guid;
    snprintf(g_r6_fired_names[g_r6_fired_cnt], 64, "%s", name ? name : "");
    g_r6_fired_cnt++;
  }
  if (g_r6_mutate_mode == 1 && guid == 6100u && g_r6_L) {
    (void)luaL_dostring(g_r6_L,
      "local ne = {}; for k = 1, 200 do ne[70000 + k] = true end\n"
      "for k, v in pairs(Ents) do ne[k] = v end\n"
      "ne[6105].event_listeners = { r6_newly_listened = { [ne[6105]] = { function() end } } }\n"
      "Ents = ne\n");
  } else if (g_r6_mutate_mode == 2 && guid == 6100u && g_r6_L) {
    (void)luaL_dostring(g_r6_L, "EntityScript.PushEvent = function(self, ev) end\n");
  }
}

static int g_r6_tc_orig_calls = 0, g_r6_tc_bs_writes = 0;
static uint32_t g_r6_tc_last_bits = 0u;

static int r6_mock_tc_orig_serialize(void *chunk, void *sp)
{
  uint8_t *c = (uint8_t *)chunk, *s = (uint8_t *)sp;
  uint8_t *grid = *(uint8_t **)(c + 0x1a8), *sp_last = *(uint8_t **)(s + 0x120);
  uint16_t *cached = *(uint16_t **)(c + 0x1b8);
  const uint16_t *tiles = *(const uint16_t *const *)(grid + 0x18);
  int32_t r, w = *(const int32_t *)(grid + 0x08), h = *(const int32_t *)(grid + 0x0c);
  int32_t grid_w = *(const int32_t *)(grid + 0x10);
  g_r6_tc_orig_calls++;
  for (r = 0; r < h; r++)
    memcpy(cached + r * w, tiles + r * grid_w, (size_t)w * sizeof(uint16_t));
  if (sp_last == c + 0x50) *(uint32_t *)(c + 0x50) = 32u;
  return 0;
}

static void r6_mock_bs_write_bits(void *bs, const void *in, uint32_t nbits, uint8_t ra)
{
  (void)bs; (void)in; (void)ra;
  g_r6_tc_bs_writes++; g_r6_tc_last_bits = nbits;
}

static void r6_collect_dbvt_leaf_pairs(const R6DbvtNode *a, const R6DbvtNode *b,
                                       uint8_t seen[32][32], int *dups)
{
  if (a == b) {
    if (a->child1) {
      r6_collect_dbvt_leaf_pairs(a->child0, a->child0, seen, dups);
      r6_collect_dbvt_leaf_pairs(a->child1, a->child1, seen, dups);
      r6_collect_dbvt_leaf_pairs(a->child0, a->child1, seen, dups);
    }
    return;
  }
  if (a->child1) {
    if (b->child1) {
      r6_collect_dbvt_leaf_pairs(a->child0, b->child0, seen, dups);
      r6_collect_dbvt_leaf_pairs(a->child1, b->child0, seen, dups);
      r6_collect_dbvt_leaf_pairs(a->child0, b->child1, seen, dups);
      r6_collect_dbvt_leaf_pairs(a->child1, b->child1, seen, dups);
    } else {
      r6_collect_dbvt_leaf_pairs(a->child0, b, seen, dups);
      r6_collect_dbvt_leaf_pairs(a->child1, b, seen, dups);
    }
  } else if (b->child1) {
    r6_collect_dbvt_leaf_pairs(a, b->child0, seen, dups);
    r6_collect_dbvt_leaf_pairs(a, b->child1, seen, dups);
  } else {
    uintptr_t ia = (uintptr_t)a->child0 - 1u, ib = (uintptr_t)b->child0 - 1u;
    if (ia < 32u && ib < 32u) {
      if (seen[ia][ib]) (*dups)++;
      seen[ia][ib] = 1u;
    }
  }
}

static void test_round6_dst_audit_linux(void)
{
  R6BoundedAlloc actx = { 0u, 8u * 1024u * 1024u, 0 }; /* 8 MiB <= 16 MiB */
  lua_State *L = lua_newstate(r6_bounded_alloc_fn, &actx);
  uint8_t sim[0x240];
  int push_ref, sg_br_ok = 0;

  CHECK(L != NULL, "R6: lua_newstate with <=16 MiB bounded allocator succeeded");
  if (!L) return;
  luaL_openlibs(L);
  g_r6_L = L;

  CHECK(r2_load_chunk_named(L,
      "Ents = {}\nfunction PushEntityEvent(guid, ev, data) end\n"
      "function OnEntityWake(guid) end\nfunction OnEntitySleep(guid) end\n",
      "@scripts/mainfunctions.lua"), "R6: load stock mainfunctions.lua");
  CHECK(r2_load_chunk_named(L,
      "EntityScript = {}; EntityScript.__index = EntityScript\n"
      "setmetatable(EntityScript, { __call = function() end })\n"
      "function EntityScript:PushEvent(ev, data) end\n"
      "function EntityScript:PushEvent_Internal(ev, data) end\n"
      "function EntityScript:_EnableBrain_Internal() end\n"
      "function EntityScript:_DisableBrain_Internal() end\n"
      "function EntityScript:IsInLimbo() return false end\n",
      "@scripts/entityscript.lua"), "R6: load stock entityscript.lua");
  CHECK(r2_load_chunk_named(L,
      "StateGraphInstance = {}; StateGraphInstance.__index = StateGraphInstance\n"
      "function StateGraphInstance:IsListeningForEvent(ev) return false end\n",
      "@scripts/stategraph.lua"), "R6: load stock stategraph.lua");
  CHECK(r2_load_chunk_named(L,
      "Brain = {}; Brain.__index = Brain\nfunction Brain:PushEvent(ev, data) end\n",
      "@scripts/brain.lua"), "R6: load stock brain.lua");

  lua_getglobal(L, "PushEntityEvent");
  push_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  memset(sim, 0, sizeof(sim));
  *(lua_State **)(sim + 0xd8) = L;
  *(int *)(sim + 0x200) = push_ref;

  /* [DST-R6-P1-2(a)] OOM mid-interning in cold sj_ev_keys_ensure (no pcall frame on L!) */
  {
    size_t saved_cap = actx.cap;
    actx.cap = actx.used;
    CHECK(sj_opt_ut_r6_verify_stock_push_event(L, sim, &sg_br_ok) == 0,
          "R6-P1-2(a): cold sj_ev_keys_ensure catches OOM cleanly via lua_cpcall (0 lua_atpanic)");
    actx.cap = saved_cap;
  }
  CHECK(sj_opt_ut_r6_verify_stock_push_event(L, sim, &sg_br_ok) == 1 && sg_br_ok == 1,
        "R6-P1-2(a): sj_ev_keys_ensure resumes & succeeds after OOM clears");

  /* [DST-R6-P1-2(b)] strict.lua _G.__index throwing error on undeclared globals */
  CHECK(luaL_dostring(L,
      "R6_SAVED_SGI = StateGraphInstance; StateGraphInstance = nil\n"
      "R6_SAVED_BR = Brain; Brain = nil\n"
      "setmetatable(_G, { __index = function(t, k) error('strict undeclared: '..tostring(k)) end })\n") == 0,
      "R6-P1-2(b): install strict.lua throwing _G.__index");
  CHECK(sj_opt_ut_r6_verify_stock_push_event(L, sim, &sg_br_ok) == 1 && sg_br_ok == 0,
        "R6-P1-2(b): verify_stock_push_event uses rawget (0 _G.__index throws under strict.lua)");
  CHECK(luaL_dostring(L,
      "setmetatable(_G, nil); StateGraphInstance = R6_SAVED_SGI; Brain = R6_SAVED_BR\n"
      "R6_SAVED_SGI = nil; R6_SAVED_BR = nil\n") == 0, "R6-P1-2(b): restore SGI/Brain");
  CHECK(sj_opt_ut_r6_verify_stock_push_event(L, sim, &sg_br_ok) == 1 && sg_br_ok == 1,
        "R6-P1-2(b): sg_brain_ok recovers to 1");

  /* [DST-R6-P1-2(c)] setfenv(PushEntityEvent), EntityScript.__newindex & class-level fields */
  CHECK(luaL_dostring(L, "setfenv(PushEntityEvent, { Ents = {} })") == 0, "R6: setfenv PushEntityEvent");
  CHECK(sj_opt_ut_r6_verify_stock_push_event(L, sim, &sg_br_ok) == 0,
        "R6-P1-2(c): rejects setfenv(PushEntityEvent, custom_env)");
  CHECK(luaL_dostring(L, "setfenv(PushEntityEvent, _G); EntityScript.__newindex = function() end") == 0,
        "R6: restore env & set ES.__newindex");
  CHECK(sj_opt_ut_r6_verify_stock_push_event(L, sim, &sg_br_ok) == 0,
        "R6-P1-2(c): rejects non-nil EntityScript.__newindex");
  CHECK(luaL_dostring(L, "EntityScript.__newindex = nil; EntityScript.event_listeners = {}") == 0,
        "R6: set ES.event_listeners");
  CHECK(sj_opt_ut_r6_verify_stock_push_event(L, sim, &sg_br_ok) == 0,
        "R6-P1-2(c): rejects class-level EntityScript.event_listeners");
  CHECK(luaL_dostring(L, "EntityScript.event_listeners = nil") == 0, "R6: clear ES.event_listeners");
  CHECK(sj_opt_ut_r6_verify_stock_push_event(L, sim, &sg_br_ok) == 1,
        "R6-P1-2(c): verify_stock_push_event recovers when EntityScript restored");

  /* [Codex-a2b-P0-01] sj_ev_batch_release zeroes ev_ptr_k & ev_ptr_v */
  {
    const char *unint_ev = "__r6_release_clear_uninterned_probe__";
    CHECK(sj_opt_ut_r6_test_ev_ptr_release_clear(sim, unint_ev, (uint32_t)strlen(unint_ev)) == 1,
          "Codex-a2b-P0-01: sj_ev_batch_release clears ev_ptr_k and ev_ptr_v completely");
    CHECK(starvejit_find_interned_str_pin(L, unint_ev, strlen(unint_ev)) == NULL,
          "R6-P0-1: absent-sentinel lookup did NOT intern unint_ev in G(L)->str.tab");
  }

  /* [DST-R6-P0-1] + [DST-R6-P1-2(d)] Batched WallUpdate (count>=4) & count<4 */
  {
    uint8_t ents_mem[8][0x240], nvs[8][0x40];
    R6RbNode nodes[8];
    void *ptrs[8];
    const char *ev_unint_a = "__r6_wall_uninterned_alpha__";
    const char *ev_unint_b = "__r6_wall_uninterned_beta__";
    int i, top0;

    CHECK(luaL_dostring(L,
        "R6_SUB_ES = setmetatable({ PushEvent = function(self, ev) end }, { __index = EntityScript })\n"
        "R6_SUB_ES.__index = R6_SUB_ES\n"
        "R6_SG_PLAIN = setmetatable({ currentstate = { events = {} }, sg = { events = {} } }, StateGraphInstance)\n"
        "R6_SG_BAD_CS = setmetatable({ currentstate = { events = setmetatable({}, { __index = function() return true end }) }, sg = { events = {} } }, StateGraphInstance)\n"
        "R6_BR_PLAIN = setmetatable({ events = {} }, Brain)\n"
        "Ents = {\n"
        "  [6000] = setmetatable({}, EntityScript),\n"
        "  [6001] = setmetatable({ event_listeners = { r6_other_interned = { fn = true } } }, EntityScript),\n"
        "  [6002] = setmetatable({ sg = R6_SG_PLAIN, brain = R6_BR_PLAIN, event_listeners = {} }, EntityScript),\n"
        "  [6003] = setmetatable({ event_listeners = { r6_interned_listened = { fn = true } } }, EntityScript),\n"
        "  [6004] = setmetatable({}, R6_SUB_ES),\n"
        "  [6005] = setmetatable({ sg = R6_SG_BAD_CS }, EntityScript),\n"
        "}\n") == 0, "R6-P0-1: setup 6 test entities in Ents");

    r6_init_1nv_ent(ents_mem[0], &nodes[0], nvs[0], sim, 6000u, ev_unint_a);
    r6_init_1nv_ent(ents_mem[1], &nodes[1], nvs[1], sim, 6001u, ev_unint_a);
    r6_init_1nv_ent(ents_mem[2], &nodes[2], nvs[2], sim, 6002u, ev_unint_b);
    r6_init_1nv_ent(ents_mem[3], &nodes[3], nvs[3], sim, 6003u, "r6_interned_listened");
    r6_init_1nv_ent(ents_mem[4], &nodes[4], nvs[4], sim, 6004u, "r6_other_interned");
    r6_init_1nv_ent(ents_mem[5], &nodes[5], nvs[5], sim, 6005u, ev_unint_b);
    for (i = 0; i < 6; i++) {
      sj_ent_cache_on_set(sj_opt_ut_r6_ent_cache_get(ents_mem[i], 1), nvs[i]);
      ptrs[i] = ents_mem[i];
    }

    r5_arm_hair_trigger_gc(L, 0);
    g_r6_fired_cnt = 0; top0 = lua_gettop(L);
    nvs[3][0x08] = 0x03u;
    *(const char **)(nvs[3] + 0x10) = ev_unint_b;
    *(uint64_t *)(nvs[3] + 0x18) = strlen(ev_unint_b);
    sj_opt_ut_r6_run_wall_update(ptrs, 4u, 1, 1, r6_mock_push_ev);
    CHECK(g_r4_gc_ran == 0 && g_r6_fired_cnt == 0 && lua_gettop(L) == top0,
          "R6-P0-1: batched Pass-2 WallUpdate executes ZERO lj_gc_check/__gc and restores stack top");
    CHECK(starvejit_find_interned_str_pin(L, ev_unint_a, strlen(ev_unint_a)) == NULL &&
          starvejit_find_interned_str_pin(L, ev_unint_b, strlen(ev_unint_b)) == NULL,
          "R6-P0-1: Pass-2 never interns unlistened NetVar event names");
    r4_disarm_gc(L);

    *(const char **)(nvs[3] + 0x10) = "r6_interned_listened";
    *(uint64_t *)(nvs[3] + 0x18) = strlen("r6_interned_listened");
    for (i = 0; i < 6; i++) {
      nvs[i][0x08] = 0x03u;
      sj_ent_cache_on_set(sj_opt_ut_r6_ent_cache_get(ents_mem[i], 1), nvs[i]);
    }
    g_r6_fired_cnt = 0;
    sj_opt_ut_r6_run_wall_update(ptrs, 6u, 1, 1, r6_mock_push_ev);
    CHECK(g_r6_fired_cnt == 3 && g_r6_fired_guids[0] == 6003u &&
          g_r6_fired_guids[1] == 6004u && g_r6_fired_guids[2] == 6005u,
          "R6-P1-2: skips 6000..6002, fires listened 6003, custom-MT 6004, and custom-cs.events-MT 6005");

    for (i = 1; i <= 4; i += 3) {
      nvs[i][0x08] = 0x03u;
      sj_ent_cache_on_set(sj_opt_ut_r6_ent_cache_get(ents_mem[i], 1), nvs[i]);
    }
    {
      void *pair2[2] = { ents_mem[1], ents_mem[4] };
      g_r6_fired_cnt = 0;
      sj_opt_ut_r6_run_wall_update(pair2, 2u, 1, 1, r6_mock_push_ev);
      CHECK(g_r6_fired_cnt == 1 && g_r6_fired_guids[0] == 6004u,
            "R6-P1-2: count<4 sj_emwu_filter_inst_gctab_fast skips 6001 & fires custom-MT 6004");
    }
    nvs[0][0x08] = 0x03u;
    sj_ent_cache_on_set(sj_opt_ut_r6_ent_cache_get(ents_mem[0], 1), nvs[0]);
    CHECK(luaL_dostring(L, "setmetatable(Ents, { __index = function() return nil end })") == 0,
          "R6: install metatable on Ents");
    g_r6_fired_cnt = 0;
    sj_opt_ut_r6_run_wall_update(ptrs, 1u, 1, 1, r6_mock_push_ev);
    CHECK(g_r6_fired_cnt == 1 && g_r6_fired_guids[0] == 6000u,
          "R6-P1-2: non-NULL Ents->metatable disables skip and dispatches stock PushEntityEvent");
    CHECK(luaL_dostring(L, "setmetatable(Ents, nil)") == 0, "R6: clear Ents metatable");
    for (i = 0; i < 6; i++) sj_opt_ut_r6_ent_cache_remove(ents_mem[i]);

    /* Pass-2 release_gen mid-batch Ents rehash + new listener + mid-batch PushEvent hook */
    CHECK(luaL_dostring(L,
        "Ents = {}; for k = 0, 7 do Ents[6100 + k] = setmetatable({}, EntityScript) end\n"
        "Ents[6100].event_listeners = { r6_fire_0 = { fn = true } }\n") == 0,
        "R6-P0-1: setup 8 entities 6100..6107 for release_gen mid-batch mutation");
    for (i = 0; i < 8; i++) {
      r6_init_1nv_ent(ents_mem[i], &nodes[i], nvs[i], sim, (uint32_t)(6100 + i),
                      (i == 0) ? "r6_fire_0" : "r6_newly_listened");
      sj_ent_cache_on_set(sj_opt_ut_r6_ent_cache_get(ents_mem[i], 1), nvs[i]);
      ptrs[i] = ents_mem[i];
    }
    g_r6_fired_cnt = 0; g_r6_mutate_mode = 1;
    sj_opt_ut_r6_run_wall_update(ptrs, 8u, 1, 1, r6_mock_push_ev);
    g_r6_mutate_mode = 0;
    CHECK(g_r6_fired_cnt == 2 && g_r6_fired_guids[0] == 6100u && g_r6_fired_guids[1] == 6105u,
          "R6-P0-1: Pass-2 release_gen refreshes rehashed Ents & sees newly added listener on 6105");

    for (i = 0; i < 8; i++) {
      nvs[i][0x08] = 0x03u;
      sj_ent_cache_on_set(sj_opt_ut_r6_ent_cache_get(ents_mem[i], 1), nvs[i]);
    }
    g_r6_fired_cnt = 0; g_r6_mutate_mode = 2;
    sj_opt_ut_r6_run_wall_update(ptrs, 8u, 1, 1, r6_mock_push_ev);
    g_r6_mutate_mode = 0;
    CHECK(g_r6_fired_cnt == 8,
          "R6-P0-1: Pass-2 release_gen re-verifies PushEvent and fires all remaining entities on mid-batch hook");
    for (i = 0; i < 8; i++) sj_opt_ut_r6_ent_cache_remove(ents_mem[i]);
  }

  /* 2. [Shard Fix 1] 17a_wake_pacing.inc: EntityScript nil class-level fields */
  {
    static const char *const k_es_cls_fields[6] = {
      "event_listeners", "sg", "brain", "brainfn", "_braindisabled", "emitter"
    };
    int f, ew_v = 0, ew_rc = 0, es_v = 0, es_rc = 0;
    CHECK(r2_load_chunk_named(L, "function EntityScript:PushEvent(ev, data) end\n",
          "@scripts/entityscript.lua"), "R6: restore stock EntityScript:PushEvent");
    CHECK(luaL_dostring(L,
          "Ents[6200] = setmetatable({ sleepstatepending = true, components = {} }, EntityScript)\n") == 0,
          "R6: create clean wake/sleep entity 6200");
    CHECK(sj_opt_ut_try_skip_on_entity_wake(sim, 6200u, 1, &ew_v, &ew_rc) == 1 &&
          sj_opt_ut_try_skip_on_entity_sleep(sim, 6200u, 0, &es_v, &es_rc) == 1,
          "R6-Shard1: baseline wake & sleep skip succeed on clean EntityScript");
    for (f = 0; f < 6; f++) {
      char buf[128];
      snprintf(buf, sizeof(buf), "EntityScript.%s = {}", k_es_cls_fields[f]);
      CHECK(luaL_dostring(L, buf) == 0, "R6-Shard1: set class-level field on EntityScript");
      ew_v = 1; ew_rc = 1;
      CHECK(sj_opt_ut_try_skip_on_entity_wake(sim, 6200u, 1, &ew_v, &ew_rc) == 0 &&
            sj_opt_ut_try_skip_on_entity_sleep(sim, 6200u, 0, NULL, NULL) == 0,
            "R6-Shard1: wake & out-of-batch sleep reject non-nil class-level EntityScript field");
      snprintf(buf, sizeof(buf), "EntityScript.%s = nil", k_es_cls_fields[f]);
      CHECK(luaL_dostring(L, buf) == 0, "R6-Shard1: clear class-level field on EntityScript");
      sj_opt_ut_flush_batch_invalidate_lua(1, NULL, NULL, NULL);
    }
    ew_v = 0; ew_rc = 0;
    CHECK(sj_opt_ut_try_skip_on_entity_wake(sim, 6200u, 1, &ew_v, &ew_rc) == 1 &&
          sj_opt_ut_try_skip_on_entity_sleep(sim, 6200u, 0, NULL, NULL) == 1,
          "R6-Shard1: wake & sleep skip recover when class-level fields cleared");
  }

  /* 3. [Shard Fix 2] 08_netvar_rbtree_and_events.inc: mark_all_dirty sets layout_dirty = 1 */
  {
    uint8_t ent_m[0x240], nv_m[0x40];
    R6RbNode nd_m;
    SjEntNetCache c_m;
    memset(&c_m, 0, sizeof(c_m));
    r6_init_1nv_ent(ent_m, &nd_m, nv_m, sim, 6300u, "r6_dirty_ev");
    nv_m[0x08] = 0u;
    CHECK(sj_ent_cache_rebuild(ent_m, &c_m) == 1 && c_m.layout_dirty == 0,
          "R6-Shard2: sj_ent_cache_rebuild establishes clean layout");
    sj_ent_cache_on_mark_all_dirty(&c_m);
    CHECK(c_m.layout_dirty == 1 && c_m.has_unknown_dirty == 1 && c_m.ev_dirty_overflow == 1,
          "R6-Shard2: sj_ent_cache_on_mark_all_dirty sets layout_dirty=1 alongside has_unknown_dirty=1");
    sj_ent_cache_clear_ev_dirty(&c_m);
    nv_m[0x08] = 0x03u;
    sj_ent_cache_on_set(&c_m, nv_m);
    CHECK(c_m.ev_dirty_cnt == 1u && sj_ent_cache_has_pending_events(&c_m, 1ULL, 1) == 1,
          "R6-Shard2: subsequent indexed NetVar write agrees with sj_ent_cache_has_pending_events");
    sj_ent_cache_free_vars(&c_m);
  }

  /* 4. [Shard Fix 3] 09_netvar_dispatch_tiles.inc: out-of-band tilechunk construction invalidation */
  {
    uint8_t chunk[0x200], sp_tick[0x160], sp_cons[0x160], grid[0x30], dummy_bs[8];
    uint16_t live_tiles[4] = { 10u, 20u, 30u, 40u }, cached_tiles[4] = { 10u, 20u, 30u, 40u };
    memset(chunk, 0, sizeof(chunk)); memset(sp_tick, 0, sizeof(sp_tick));
    memset(sp_cons, 0, sizeof(sp_cons)); memset(grid, 0, sizeof(grid));
    memset(dummy_bs, 0xAB, sizeof(dummy_bs));
    *(int32_t *)(grid + 0x08) = 2; *(int32_t *)(grid + 0x0c) = 2; *(int32_t *)(grid + 0x10) = 2;
    *(uint16_t **)(grid + 0x18) = live_tiles;
    *(uint8_t **)(chunk + 0x1a8) = grid; *(uint16_t **)(chunk + 0x1b8) = cached_tiles;
    *(uint32_t *)(chunk + 0x50) = 32u; *(void **)(chunk + 0x60) = dummy_bs;
    *(uint8_t **)(sp_tick + 0x120) = chunk + 0x50;
    *(uint8_t **)(sp_cons + 0x120) = sp_cons + 0x40;

    live_tiles[0] = 14u;
    g_r6_tc_orig_calls = 0; g_r6_tc_bs_writes = 0;
    CHECK(sj_opt_ut_r6_call_tilechunk_serialize(chunk, sp_cons,
              r6_mock_tc_orig_serialize, r6_mock_bs_write_bits) == 0 &&
          g_r6_tc_orig_calls == 1 && cached_tiles[0] == 14u && sj_opt_ut_r6_tc_invalid_count() == 1u,
          "R6-Shard3: SendConstruction marks chunk out-of-band invalid without mutating cached[0]");
    live_tiles[0] = 15u; /* 14 ^ 1 exact XOR-1 collision! */
    *(uint32_t *)(sp_tick + 0x50) = 0u;
    CHECK(sj_opt_ut_r6_call_tilechunk_serialize(chunk, sp_tick,
              r6_mock_tc_orig_serialize, r6_mock_bs_write_bits) == 0 &&
          g_r6_tc_orig_calls == 2 && cached_tiles[0] == 15u && sj_opt_ut_r6_tc_invalid_count() == 0u,
          "R6-Shard3: SerializeOnTick broadcasts XOR-1 tile collision and clears out-of-band invalid flag");
    CHECK(sj_opt_ut_r6_call_tilechunk_serialize(chunk, sp_tick,
              r6_mock_tc_orig_serialize, r6_mock_bs_write_bits) == 5 && g_r6_tc_orig_calls == 2,
          "R6-Shard3: unchanged SerializeOnTick returns RM3SR_DO_NOT_SERIALIZE (5)");
  }

  /* 5. [Shard Fix 4] 19b_bullet_mt_broadphase.inc: 512-item frontier cap preserves all subtrees */
  {
    R6DbvtNode treeA[64], treeB[64];
    R6DbvtPair q[512];
    uint8_t seen[32][32];
    int idx, r, c, covered = 0, dups = 0;
    size_t n_out = 0, k;
    memset(treeA, 0, sizeof(treeA)); memset(treeB, 0, sizeof(treeB));
    for (idx = 1; idx <= 63; idx++) {
      treeA[idx].maxs[0] = 9.0f; treeA[idx].maxs[1] = 9.0f; treeA[idx].maxs[2] = 9.0f;
      treeB[idx] = treeA[idx];
      if (idx < 32) {
        treeA[idx].child0 = &treeA[idx * 2]; treeA[idx].child1 = &treeA[idx * 2 + 1];
        treeB[idx].child0 = &treeB[idx * 2]; treeB[idx].child1 = &treeB[idx * 2 + 1];
      } else {
        treeA[idx].child0 = (R6DbvtNode *)(uintptr_t)(idx - 31);
        treeB[idx].child0 = (R6DbvtNode *)(uintptr_t)(idx - 31);
      }
    }
    for (r = 0; r < 16 && n_out < 200u; r++)
      for (c = 0; c < 16 && n_out < 200u; c++) {
        q[n_out].a = &treeA[16 + r]; q[n_out].b = &treeB[16 + c]; n_out++;
      }
    n_out = sj_bt_expand_dbvt_frontier(q, 200u, 256u);
    CHECK(n_out > 200u && n_out <= 512u, "R6-Shard4: frontier expansion stays within <=512 cap");
    memset(seen, 0, sizeof(seen));
    for (k = 0; k < n_out; k++) r6_collect_dbvt_leaf_pairs(q[k].a, q[k].b, seen, &dups);
    for (r = 0; r < 32; r++)
      for (c = 0; c < 32; c++)
        if (seen[r][c]) covered++;
    CHECK(covered == 800 && dups == 0,
          "R6-Shard4: 100% of 800 leaf pairs preserved across 512-cap boundary (0 dropped, 0 dups)");
  }

  /* 6. [P2 Hygiene] g_nv_str_hash_cache zeroed on sj_dst_opt_on_lua_close */
  {
    uint32_t h = 0u;
    lua_pushliteral(L, "r6_nv_hash_probe_key");
    sj_opt_ut_r6_nv_hash_store_probe(strV(L->top - 1), &h);
    lua_pop(L, 1);
    CHECK(h != 0u && sj_opt_ut_r6_nv_hash_cache_is_zero() == 0,
          "R6-ABA: g_nv_str_hash_cache populated before lua_close");
    sj_dst_opt_on_lua_close(L);
    CHECK(sj_opt_ut_r6_nv_hash_cache_is_zero() == 1,
          "R6-ABA: sj_dst_opt_on_lua_close zeroes g_nv_str_hash_cache completely");
  }

  lua_close(L);
  g_r6_L = NULL;
  CHECK(actx.used == 0u, "R6: bounded <=16 MiB lua_Alloc freed 100% of VM bytes on lua_close");
}

int main(void)
{
  test_retire_phys_waker_linux();
  test_setpos_platform_children_linux();
  test_setparent_4_misses_linux();
  test_luaSJ_in_jit_api();
  test_v117_setrot_and_setfaced_linux();
  test_v117_flush_local_dirty_nv_linux();
  test_wave12_starvejit_2r_and_setpos_linux();
  test_wave15_p0_and_soundness_linux();
  test_round2_track2a_linux();
  test_round3_dst_engine_linux();
  test_round4_dst_engine_linux();
  test_round5_dst_engine_linux();
  test_round6_dst_audit_linux();
  if (g_fail) {
    fprintf(stderr, "FAILED: %d assertion(s)\n", g_fail);
    return 1;
  }
  printf("[PASS] test_dst_opt_linux_r36 (STARVEJIT-31 Direct-Bridge guards + luaSJ_in_jit)\n");
  return 0;
}
