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

int main(void)
{
  test_retire_phys_waker_linux();
  test_setpos_platform_children_linux();
  test_setparent_4_misses_linux();
  test_luaSJ_in_jit_api();
  test_v117_setrot_and_setfaced_linux();
  test_v117_flush_local_dirty_nv_linux();
  test_wave12_starvejit_2r_and_setpos_linux();
  if (g_fail) {
    fprintf(stderr, "FAILED: %d assertion(s)\n", g_fail);
    return 1;
  }
  printf("[PASS] test_dst_opt_linux_r36 (STARVEJIT-31 Direct-Bridge guards + luaSJ_in_jit)\n");
  return 0;
}
