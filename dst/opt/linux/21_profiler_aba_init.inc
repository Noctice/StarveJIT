/* =========================================================================
** Track 16B: Env-gated C++ Engine Sub-Zone Profiler (default OFF)
** ========================================================================= */

typedef void (*prof_em_pu_fn)(void *mgr);
typedef void (*prof_em_cs_fn)(void *mgr);
typedef void (*prof_bp_calc_fn)(void *bp, void *dispatcher);
typedef void (*prof_bt_world_dt_fn)(void *world, float dt);
typedef void (*prof_bt_world_fn)(void *world);

static prof_em_pu_fn       g_orig_prof_em_pu = NULL;
static prof_em_cs_fn       g_orig_prof_em_cs = NULL;
static prof_bp_calc_fn     g_orig_prof_bp_calc = NULL;
static prof_bt_world_dt_fn g_orig_prof_bt_pred_c = NULL;
static prof_bt_world_fn    g_orig_prof_bt_calc_isl = NULL;
static prof_bt_world_dt_fn g_orig_prof_bt_integ = NULL;
static prof_bt_world_fn    g_orig_prof_bt_sync_m = NULL;

static void sj_prof_em_post_update_hook(void *mgr)
{
  uint64_t t0, tot;
  memset(&g_prof_empu, 0, sizeof(g_prof_empu));
  g_prof_empu.active = 1;
  t0 = sj_prof_now_ns();
  g_orig_prof_em_pu(mgr);
  tot = sj_prof_now_ns() - t0;
  g_prof_empu.active = 0;
  if (tot >= 400000ULL) {
    uint64_t fl_other = (g_prof_empu.ns_flush >
        (g_prof_empu.ns_postflush + g_prof_empu.ns_add_awake + g_prof_empu.ns_pd_total))
        ? (g_prof_empu.ns_flush -
           (g_prof_empu.ns_postflush + g_prof_empu.ns_add_awake + g_prof_empu.ns_pd_total))
        : 0;
    uint64_t empu_other = (tot > (g_prof_empu.ns_flush + g_prof_empu.ns_pu_comps + g_prof_empu.ns_check_sleep))
        ? (tot - (g_prof_empu.ns_flush + g_prof_empu.ns_pu_comps + g_prof_empu.ns_check_sleep))
        : 0;
    fprintf(stderr,
            "[SJ_PROF_EMPU] tot=%luus flush=%luus(c=%u add=%u rem=%u) puC=%luus(c=%u f=%u top=%x:%luus,%x:%luus) "
            "chkSlp=%luus oth=%luus | "
            "fl_sub: pf=%luus(%u) addAwk=%luus(%u/%u) pd=%luus(k=%u p1=%lu p2=%lu p3=%lu bc=%lu/%u lsr=%lu fr=%lu topFr=%x:%luus) flOth=%luus | "
            "ew(c=%u pre=%u sk=%u def=%u lua=%u skT=%luus) pw(c=%u sk=%u lua=%u skT=%luus)\n",
            (unsigned long)(tot / 1000ULL),
            (unsigned long)(g_prof_empu.ns_flush / 1000ULL),
            g_prof_empu.flush_calls, g_prof_empu.n_add, g_prof_empu.n_rem,
            (unsigned long)(g_prof_empu.ns_pu_comps / 1000ULL),
            g_prof_empu.pu_calls, g_prof_empu.pu_filter_cnt,
            g_prof_empu.pu_top_tid[0], (unsigned long)(g_prof_empu.pu_top_ns[0] / 1000ULL),
            g_prof_empu.pu_top_tid[1], (unsigned long)(g_prof_empu.pu_top_ns[1] / 1000ULL),
            (unsigned long)(g_prof_empu.ns_check_sleep / 1000ULL),
            (unsigned long)(empu_other / 1000ULL),
            (unsigned long)(g_prof_empu.ns_postflush / 1000ULL), g_prof_empu.n_postflush,
            (unsigned long)(g_prof_empu.ns_add_awake / 1000ULL),
            g_prof_empu.n_add_awake_fast, g_prof_empu.n_add_awake,
            (unsigned long)(g_prof_empu.ns_pd_total / 1000ULL),
            g_prof_empu.pd_k,
            (unsigned long)(g_prof_empu.ns_pd_p1 / 1000ULL),
            (unsigned long)(g_prof_empu.ns_pd_p2 / 1000ULL),
            (unsigned long)(g_prof_empu.ns_pd_p3 / 1000ULL),
            (unsigned long)(g_prof_empu.ns_pd_bcast / 1000ULL), g_prof_empu.pd_reps,
            (unsigned long)(g_prof_empu.ns_pd_lsr / 1000ULL),
            (unsigned long)(g_prof_empu.ns_pd_free / 1000ULL),
            g_prof_empu.pd_top_free_tid, (unsigned long)(g_prof_empu.pd_top_free_ns / 1000ULL),
            (unsigned long)(fl_other / 1000ULL),
            g_prof_empu.ew_calls, g_prof_empu.ew_predefer, g_prof_empu.ew_skip,
            g_prof_empu.ew_defer, g_prof_empu.ew_lua,
            (unsigned long)(g_prof_empu.ns_ew_skip / 1000ULL),
            g_prof_empu.pw_calls, g_prof_empu.pw_skip, g_prof_empu.pw_lua,
            (unsigned long)(g_prof_empu.ns_pw_skip / 1000ULL));
  }
}

static void sj_prof_em_check_sleepers_hook(void *mgr)
{
  uint64_t t0 = g_prof_empu.active ? sj_prof_now_ns() : 0;
  g_orig_prof_em_cs(mgr);
  if (t0 != 0)
    g_prof_empu.ns_check_sleep += sj_prof_now_ns() - t0;
}

static void sj_prof_bt_dbvt_calc_pairs_hook(void *bp, void *dispatcher)
{
  uint64_t t0 = g_prof_phys.active ? sj_prof_now_ns() : 0;
  g_orig_prof_bp_calc(bp, dispatcher);
  if (t0 != 0) {
    g_prof_phys.bp_calc_calls++;
    g_prof_phys.ns_bp_calc += sj_prof_now_ns() - t0;
  }
}

static void sj_prof_bt_pred_contacts_hook(void *world, float dt)
{
  uint64_t t0 = g_prof_phys.active ? sj_prof_now_ns() : 0;
  g_orig_prof_bt_pred_c(world, dt);
  if (t0 != 0)
    g_prof_phys.ns_pred_c += sj_prof_now_ns() - t0;
}

static void sj_prof_bt_calc_islands_hook(void *world)
{
  uint64_t t0 = g_prof_phys.active ? sj_prof_now_ns() : 0;
  g_orig_prof_bt_calc_isl(world);
  if (t0 != 0)
    g_prof_phys.ns_calc_isl += sj_prof_now_ns() - t0;
}

static void sj_prof_bt_integ_transforms_hook(void *world, float dt)
{
  uint64_t t0 = g_prof_phys.active ? sj_prof_now_ns() : 0;
  g_orig_prof_bt_integ(world, dt);
  if (t0 != 0)
    g_prof_phys.ns_integ += sj_prof_now_ns() - t0;
}

static void sj_prof_bt_sync_motion_hook(void *world)
{
  uint64_t t0 = g_prof_phys.active ? sj_prof_now_ns() : 0;
  g_orig_prof_bt_sync_m(world);
  if (t0 != 0)
    g_prof_phys.ns_sync_m += sj_prof_now_ns() - t0;
}

static int opt_install_callorig_rel_lea_rsi(uintptr_t rva, const uint8_t *expected,
                                            uintptr_t lea_target_rva,
                                            void *hook_fn, void **out_orig_fn,
                                            const char *name)
{
  /* Exact 13B prologue: endbr64 (4B) + push r14/r15 (2B) + lea disp32(%rip),%rsi (7B) */
  long pagesz = sysconf(_SC_PAGESIZE);
  uint8_t *site = (uint8_t *)(g_opt_pie + rva);
  uintptr_t pstart, pend;
  uint8_t *hook_stub, *orig_stub;
  uintptr_t target = (uintptr_t)hook_fn;
  intptr_t rel_hook, rel_back, rel_lea;
  int32_t rel32_hook, rel32_back, rel32_lea;

  if (!opt_verify_bytes(rva, expected, 13, name))
    return 0;
  hook_stub = opt_tramp_alloc(16);
  orig_stub = opt_tramp_alloc(32);
  if (!hook_stub || !orig_stub) return 0;

  rel_hook = (intptr_t)(hook_stub - (site + 9));
  rel_lea  = (intptr_t)((g_opt_pie + lea_target_rva) - (uintptr_t)(orig_stub + 13));
  rel_back = (intptr_t)((site + 13) - (orig_stub + 18));
  if (rel_hook < INT32_MIN || rel_hook > INT32_MAX ||
      rel_lea  < INT32_MIN || rel_lea  > INT32_MAX ||
      rel_back < INT32_MIN || rel_back > INT32_MAX)
    return 0;

  rel32_hook = (int32_t)rel_hook;
  rel32_lea  = (int32_t)rel_lea;
  rel32_back = (int32_t)rel_back;

  hook_stub[0] = 0xff; hook_stub[1] = 0x25;
  hook_stub[2] = 0x00; hook_stub[3] = 0x00;
  hook_stub[4] = 0x00; hook_stub[5] = 0x00;
  memcpy(hook_stub + 6, &target, sizeof(target));
  hook_stub[14] = 0x90; hook_stub[15] = 0x90;

  memset(orig_stub, 0x90, 32);
  memcpy(orig_stub, expected, 13);
  memcpy(orig_stub + 9, &rel32_lea, sizeof(rel32_lea));
  orig_stub[13] = 0xe9;
  memcpy(orig_stub + 14, &rel32_back, sizeof(rel32_back));

  *out_orig_fn = (void *)orig_stub;

  pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)site + 13) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart,
               PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    return 0;

  site[4] = 0xe9;
  memcpy(site + 5, &rel32_hook, sizeof(rel32_hook));
  site[9] = 0x90; site[10] = 0x90; site[11] = 0x90; site[12] = 0x90;
  mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  return 1;
}

static int install_opt_profile_cpp(void)
{
  static const uint8_t p_empu[13] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56, 0x48,0x8d,0x35,0x0b,0xf4,0x28,0x00
  };
  static const uint8_t p_cs[13] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57, 0x48,0x8d,0x35,0x0e,0x2b,0x29,0x00
  };
  static const uint8_t p_bp[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54
  };
  static const uint8_t p_pred_c[10] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55
  };
  static const uint8_t p_calc_isl[9] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x48,0x89,0xfd,0x53
  };
  static const uint8_t p_integ[11] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x49,0x89,0xff,0x41,0x56
  };
  static const uint8_t p_sync_m[9] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x53,0x48,0x89,0xfb
  };
  void *o_empu = NULL, *o_cs = NULL, *o_bp = NULL;
  void *o_pred_c = NULL, *o_calc_isl = NULL, *o_integ = NULL, *o_sync_m = NULL;
  int ok = 0;

  if (opt_install_callorig_rel_lea_rsi(DST_OFF_EM_POST_UPDATE, p_empu, 0x4497a8UL,
                                       (void *)sj_prof_em_post_update_hook, &o_empu,
                                       "prof_em_pu")) {
    g_orig_prof_em_pu = (prof_em_pu_fn)o_empu;
    ok |= 1;
  }
  if (opt_install_callorig_rel_lea_rsi(DST_OFF_EM_CHECK_SLEEPERS, p_cs, 0x4496bbUL,
                                       (void *)sj_prof_em_check_sleepers_hook, &o_cs,
                                       "prof_em_cs")) {
    g_orig_prof_em_cs = (prof_em_cs_fn)o_cs;
    ok |= 2;
  }
  if (opt_install_callorig(DST_OFF_BT_DBVT_CALC_PAIRS, p_bp, 8,
                           (void *)sj_prof_bt_dbvt_calc_pairs_hook, &o_bp, "prof_bp_calc")) {
    g_orig_prof_bp_calc = (prof_bp_calc_fn)o_bp;
    ok |= 4;
  }
  if (!g_bt_pred_contacts_hooked &&
      opt_install_callorig(DST_OFF_BT_PRED_CONTACTS, p_pred_c, 6,
                           (void *)sj_prof_bt_pred_contacts_hook, &o_pred_c, "prof_bt_pred_c")) {
    g_orig_prof_bt_pred_c = (prof_bt_world_dt_fn)o_pred_c;
    ok |= 8;
  }
  if (opt_install_callorig(DST_OFF_BT_CALC_ISLANDS, p_calc_isl, 5,
                           (void *)sj_prof_bt_calc_islands_hook, &o_calc_isl, "prof_bt_calc_isl")) {
    g_orig_prof_bt_calc_isl = (prof_bt_world_fn)o_calc_isl;
    ok |= 16;
  }
  if (!g_bt_integ_hooked &&
      opt_install_callorig(DST_OFF_BT_INTEG_TRANSFORMS, p_integ, 7,
                           (void *)sj_prof_bt_integ_transforms_hook, &o_integ, "prof_bt_integ")) {
    g_orig_prof_bt_integ = (prof_bt_world_dt_fn)o_integ;
    ok |= 32;
  }
  if (!g_bt_sync_motion_hooked &&
      opt_install_callorig(DST_OFF_BT_SYNC_MOTION, p_sync_m, 5,
                           (void *)sj_prof_bt_sync_motion_hook, &o_sync_m, "prof_bt_sync_m")) {
    g_orig_prof_bt_sync_m = (prof_bt_world_fn)o_sync_m;
    ok |= 64;
  }
  return ok;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
/* Opt 73E unit-testable helper: trailing-nil trim length for toarrayornil (0x1c5460). */
SJ_OPT_API int sj_toarrayornil_trim_len_r30(const uint8_t *is_nil_flags, int top)
{
  int n = top;
  if (!is_nil_flags || n <= 0)
    return 0;
  while (n > 0 && is_nil_flags[n - 1] != 0u)
    n--;
  return n;
}
#endif

/* =========================================================================
** Round 34B Installers: Opt 75A (Padding Ctor Patches), Opt 75C (RM3
** PreSerializeTick Dirty-Only Reset), Opt 75D-2 (KleiMalloc/Free Fast-Tail)
** ========================================================================= */
static void *sj_op_new_fast_r34(size_t sz)
{
  if (__builtin_expect(sj_klei_malloc_can_fast_r34(
          *(const uint8_t *)(g_opt_pie + DST_OFF_KLEI_MEM_TRACK_FLAG)), 1)) {
    void *p = malloc(sz);
    if (__builtin_expect(p != NULL || sz == 0u, 1))
      return p;
  }
  {
    typedef void *(*klei_malloc_fn)(int heap, size_t size, int align, int flags,
                                    int tag, const char *file, int line);
    return ((klei_malloc_fn)(g_opt_pie + DST_OFF_KLEI_MALLOC_FN))(
        0, sz, 8, 0, 11, NULL, 0);
  }
}

static void sj_op_del_fast_r34(void *p)
{
  if (!p) return;
  if (__builtin_expect(sj_klei_malloc_can_fast_r34(
          *(const uint8_t *)(g_opt_pie + DST_OFF_KLEI_MEM_TRACK_FLAG)), 1)) {
    free(p);
    return;
  }
  {
    typedef void (*klei_free_fn)(int heap, void *ptr);
    ((klei_free_fn)(g_opt_pie + DST_OFF_KLEI_FREE_FN))(0, p);
  }
}

static int install_opt_75a_r34(void)
{
  /* 0x1a9c1d: mov DWORD PTR [rbx+0x1f8],0 (10B); pop rbx (1B); ret (1B); 7B nop
     -> mov QWORD PTR [rbx+0x1f8],0 (11B); pop rbx (1B); ret (1B); 6B nop */
  static const uint8_t p_ent_tail[19] = {
    0xc7,0x83,0xf8,0x01,0x00,0x00,0x00,0x00,0x00,0x00, 0x5b, 0xc3,
    0x0f,0x1f,0x80,0x00,0x00,0x00,0x00
  };
  static const uint8_t r_ent_tail[19] = {
    0x48,0xc7,0x83,0xf8,0x01,0x00,0x00,0x00,0x00,0x00,0x00, 0x5b, 0xc3,
    0x66,0x0f,0x1f,0x44,0x00,0x00
  };
  /* 0x30c57a: mov DWORD PTR [rbx+0x188],-1 (10B); pop rbx (1B); ret (1B); 10B nop
     -> mov DWORD PTR [rbx+0x188],-1 (10B); mov DWORD PTR [rbx+0x18c],0 (10B); pop rbx; ret */
  static const uint8_t p_rm3_tail[22] = {
    0xc7,0x83,0x88,0x01,0x00,0x00,0xff,0xff,0xff,0xff, 0x5b, 0xc3,
    0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00
  };
  static const uint8_t r_rm3_tail[22] = {
    0xc7,0x83,0x88,0x01,0x00,0x00,0xff,0xff,0xff,0xff,
    0xc7,0x83,0x8c,0x01,0x00,0x00,0x00,0x00,0x00,0x00,
    0x5b, 0xc3
  };
  int ok = 0;
  if (opt_patch_code_bytes(DST_OFF_ENT_CTOR_TAIL_R34, p_ent_tail, sizeof(p_ent_tail),
                           r_ent_tail, sizeof(r_ent_tail), "ent_ctor_pad_75a")) {
    g_ent_pad_idx_ok_r34 = 1;
    ok |= 1;
  }
  if (opt_patch_code_bytes(DST_OFF_RM3_CTOR_TAIL_R34, p_rm3_tail, sizeof(p_rm3_tail),
                           r_rm3_tail, sizeof(r_rm3_tail), "rm3_ctor_pad_75a")) {
    g_rm3_pad_gen_ok_r34 = 1;
    ok |= 2;
  }
  return ok;
}

static int install_opt_75c_r34(void)
{
  /* 0x27e05a..0x27e08b (50B): ReplicaManager3::Update::OnUserReplicaPreSerializeTick
     clear loop. Stack is 16B aligned right after call 0x34aee0 at 0x27e055. */
  static const uint8_t p_preser[50] = {
    0x45,0x8b,0x7c,0x24,0x18, 0x31,0xc0, 0x45,0x85,0xff, 0x74,0x26,
    0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,
    0x49,0x8b,0x54,0x24,0x10, 0x89,0xc1, 0x83,0xc0,0x01, 0x48,0x8b,0x14,0xca,
    0xc6,0x82,0x78,0x01,0x00,0x00,0x00, 0x41,0x3b,0x44,0x24,0x18, 0x72,0xe4
  };
  uint8_t r_preser[50];
  uintptr_t fn_addr = (uintptr_t)&sj_rm3_clear_preser_r34;
  if (!g_rm3_send_ser_hooked_r34 || !g_rm3_deref_hooked)
    return 0;
  memset(r_preser, 0x90, sizeof(r_preser));
  r_preser[0] = 0x4c; r_preser[1] = 0x89; r_preser[2] = 0xe7; /* mov rdi, r12 */
  r_preser[3] = 0x48; r_preser[4] = 0xb8;                     /* movabs rax, imm64 */
  memcpy(r_preser + 5, &fn_addr, sizeof(fn_addr));
  r_preser[13] = 0xff; r_preser[14] = 0xd0;                   /* call rax */
  r_preser[15] = 0x45; r_preser[16] = 0x8b; r_preser[17] = 0x7c;
  r_preser[18] = 0x24; r_preser[19] = 0x18;                   /* mov r15d, [r12+0x18] */
  r_preser[20] = 0xeb; r_preser[21] = 0x1c;                   /* jmp +0x1c -> 0x27e08c */
  if (opt_patch_code_bytes(DST_OFF_RM3_PRESER_LOOP_R34, p_preser, sizeof(p_preser),
                           r_preser, sizeof(r_preser), "rm3_preser_loop_75c")) {
    g_rm3_preser_patched_r34 = 1;
    return 1;
  }
  return 0;
}

static int install_opt_75d2_r34(void)
{
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  static const uint8_t p_op_new[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x83,0xec,0x10, 0x48,0x89,0xfe, 0x45,0x31,0xc9, 0x41,0xb8
  };
  static const uint8_t p_op_del[14] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x89,0xfe, 0x31,0xff, 0xe9,0x42,0xfd,0xff,0xff
  };
  int ok = 0;
  if (!opt_verify_bytes(DST_OFF_KLEI_MALLOC_FN, endbr64, 4, "klei_malloc_75d") ||
      !opt_verify_bytes(DST_OFF_KLEI_FREE_FN, endbr64, 4, "klei_free_75d"))
    return 0;
  if (opt_install_dropin(DST_OFF_OP_NEW, p_op_new, sizeof(p_op_new),
                         (void *)sj_op_new_fast_r34, "op_new_fast_75d"))
    ok |= 1;
  if (opt_install_dropin(DST_OFF_OP_DELETE, p_op_del, sizeof(p_op_del),
                         (void *)sj_op_del_fast_r34, "op_del_fast_75d"))
    ok |= 2;
  if (ok == 3)
    g_kleimalloc_fast_ok_r34 = 1;
  return ok;
}

/* =========================================================================
** Critical lua_close() -> lua_newstate() Pointer-Reuse ABA Invalidation Hook
** ========================================================================= */
static uint32_t g_lua_close_reset_count = 0;

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API uint32_t sj_dst_opt_lua_close_reset_count(void)
{
  return g_lua_close_reset_count;
}

SJ_OPT_API size_t sj_opt_ut_pw_ro_batch_cache_len(void)
{
  return sizeof(g_pw_ro_batch_mt_ptrs) / sizeof(g_pw_ro_batch_mt_ptrs[0]);
}

SJ_OPT_API void sj_opt_ut_pw_ro_setup(lua_State *L, const GCtab *ents,
                                      const void *stock_fn, const void *class_idx)
{
  if (!L) {
    g_pw_ro_L = NULL;
    g_pw_ro_ents = NULL;
    g_pw_ro_str_ents = NULL;
    g_pw_ro_str_onpw = NULL;
    g_ps_ro_str_onps = NULL;
    g_pw_ro_str_comps = NULL;
    g_pw_ro_str_index = NULL;
    g_pw_ro_str_under = NULL;
    g_pw_ro_str_metatable = NULL;
    g_pw_ro_stock_fn = NULL;
    g_ps_ro_stock_fn = NULL;
    g_pw_ro_class_idx = NULL;
    sj_pw_mt_cache_invalidate_global();
    return;
  }
  lua_pushliteral(L, "Ents");
  g_pw_ro_str_ents = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "OnPhysicsWake");
  g_pw_ro_str_onpw = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "OnPhysicsSleep");
  g_ps_ro_str_onps = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "components");
  g_pw_ro_str_comps = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "__index");
  g_pw_ro_str_index = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "_");
  g_pw_ro_str_under = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "__metatable");
  g_pw_ro_str_metatable = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  g_pw_ro_L = L;
  g_pw_ro_ents = ents;
  g_pw_ro_stock_fn = stock_fn;
  g_pw_ro_class_idx = class_idx;
  sj_pw_mt_cache_invalidate_global();
}

SJ_OPT_API int sj_opt_ut_pw_ro_comp_safe_cached(const GCtab *ct, int in_batch)
{
  if (in_batch) {
    return sj_pw_ro_comp_safe_cached(ct, g_pw_ro_str_onpw,
                                     g_pw_ro_batch_mt_ptrs,
                                     g_pw_ro_batch_mt_states,
                                     g_pw_ro_batch_mt_gen,
                                     g_pw_ro_batch_mt_epoch);
  }
  return sj_pw_ro_comp_safe_key(ct, g_pw_ro_str_onpw);
}

SJ_OPT_API uint32_t sj_opt_ut_pw_ro_slot_for_mt(const GCtab *mt,
                                                uint8_t *out_state,
                                                uint32_t *out_gen,
                                                uint32_t *out_epoch)
{
  uint32_t slot = (uint32_t)((((uintptr_t)mt >> 4) * 2654435761u) & (SJ_PS_RO_MT_CACHE_SIZE - 1u));
  if (out_state) *out_state = g_pw_ro_batch_mt_states[slot];
  if (out_gen)   *out_gen   = g_pw_ro_batch_mt_gen[slot];
  if (out_epoch) *out_epoch = g_pw_ro_batch_mt_epoch;
  return slot;
}

SJ_OPT_API int sj_opt_ut_phys_can_skip_wake_ro(const uint8_t *comp, int in_batch)
{
  return sj_phys_can_skip_cb_readonly(comp, g_pw_ro_str_onpw, g_pw_ro_stock_fn,
                                      0,
                                      in_batch ? g_pw_ro_batch_mt_ptrs : NULL,
                                      in_batch ? g_pw_ro_batch_mt_states : NULL,
                                      in_batch ? g_pw_ro_batch_mt_gen : NULL,
                                      g_pw_ro_batch_mt_epoch);
}

SJ_OPT_API void sj_opt_ut_flush_batch_invalidate_lua(int empu_v2,
                                                     int *ents_verified_inout,
                                                     uint32_t *pw_epoch_out,
                                                     uint32_t *ew_epoch_out)
{
  SjFlushWakeBatch batch;
  SjFlushWakeBatch *saved_b = g_flush_wake_batch;
  int saved_v2 = g_opt_empu_v2;
  memset(&batch, 0, sizeof(batch));
  batch.ents_verified = ents_verified_inout ? *ents_verified_inout : 1;
  g_flush_wake_batch = &batch;
  g_opt_empu_v2 = empu_v2;
  sj_flush_batch_invalidate_lua();
  g_flush_wake_batch = saved_b;
  g_opt_empu_v2 = saved_v2;
  if (ents_verified_inout) *ents_verified_inout = batch.ents_verified;
  if (pw_epoch_out) *pw_epoch_out = g_pw_ro_batch_mt_epoch;
  if (ew_epoch_out) *ew_epoch_out = g_ew_r12_mt_epoch;
}

SJ_OPT_API int sj_opt_ut_wk_check_comp_ew(lua_State *L, const GCtab *comp,
                                          const void *class_idx, int in_batch,
                                          uint8_t *out_state)
{
  int rc;
  const GCtab *mt;
  sj_wk_keys_ensure(L);
  rc = sj_wk_check_comp_no_method_gctab(
      comp, g_wk_key_gstrs[SJ_WKK_ON_WAKE], class_idx,
      in_batch ? g_ew_r12_mt_ptrs : NULL,
      in_batch ? g_ew_r12_mt_states : NULL,
      in_batch ? g_ew_r12_mt_gen : NULL,
      g_ew_r12_mt_epoch);
  if (out_state) {
    mt = tabref(comp->metatable);
    if (mt) {
      uint32_t slot = (uint32_t)((((uintptr_t)mt >> 4) ^ ((uintptr_t)mt >> 12)) &
                                 (SJ_PW_MT_CACHE_SIZE - 1u));
      *out_state = (g_ew_r12_mt_ptrs[slot] == (const void *)mt &&
                    g_ew_r12_mt_gen[slot] == g_ew_r12_mt_epoch)
                       ? g_ew_r12_mt_states[slot] : 0u;
    } else {
      *out_state = 0u;
    }
  }
  return rc;
}

SJ_OPT_API int sj_opt_ut_wk_check_components_shared_api(lua_State *L, int ents_idx,
                                                        uint32_t guid,
                                                        const void *class_idx,
                                                        int clear_first)
{
  if (clear_first) {
    memset(g_ew_r12_mt_ptrs, 0, sizeof(g_ew_r12_mt_ptrs));
    memset(g_ew_r12_mt_states, 0, sizeof(g_ew_r12_mt_states));
    memset(g_ew_r12_mt_gen, 0, sizeof(g_ew_r12_mt_gen));
    g_ew_r12_api_last_epoch = g_r12_api_mt_epoch;
  } else {
    /* 2A-10: Share production lazy epoch sync helper with unit tests. */
    sj_r12_api_mt_sync_epoch(g_ew_r12_mt_states, sizeof(g_ew_r12_mt_states),
                             &g_ew_r12_api_last_epoch);
  }
  return starvejit_check_components_no_field(
      L, ents_idx, guid, "OnEntityWake", 12u,
      class_idx, g_ew_r12_mt_ptrs, g_ew_r12_mt_states,
      SJ_PW_MT_CACHE_SIZE - 1u);
}

SJ_OPT_API uint8_t sj_opt_ut_ew_r12_state_for_mt(const GCtab *mt)
{
  uint32_t slot;
  if (!mt) return 0u;
  slot = (uint32_t)((((uintptr_t)mt >> 4) ^ ((uintptr_t)mt >> 12)) &
                    (SJ_PW_MT_CACHE_SIZE - 1u));
  if (g_ew_r12_mt_ptrs[slot] != (const void *)mt)
    return 0u;
  /* 2A-10: Generation-aware inspection (distinguish stale post-invalidation entries). */
  if (g_ew_r12_mt_gen[slot] != g_ew_r12_mt_epoch &&
      g_ew_r12_api_last_epoch != g_r12_api_mt_epoch)
    return 0u;
  return g_ew_r12_mt_states[slot];
}

SJ_OPT_API int sj_opt_ut_pw_check_components_cached(lua_State *L, int ents_idx,
                                                    uint32_t guid, int class_idx,
                                                    int empu_v2, int in_batch)
{
  SjFlushWakeBatch batch;
  SjFlushWakeBatch *saved_b = g_flush_wake_batch;
  int saved_v2 = g_opt_empu_v2;
  int rc;
  memset(&batch, 0, sizeof(batch));
  batch.L = (void *)L;
  g_flush_wake_batch = in_batch ? &batch : NULL;
  g_opt_empu_v2 = empu_v2;
  rc = sj_pw_check_components_cached(L, ents_idx, guid, class_idx);
  g_flush_wake_batch = saved_b;
  g_opt_empu_v2 = saved_v2;
  return rc;
}

SJ_OPT_API int sj_opt_ut_try_skip_on_physics_wake(void *phys_comp, int in_batch,
                                                  int *pw_verified_inout,
                                                  int *ents_verified_inout,
                                                  int *ew_verified_inout,
                                                  int *es_verified_inout,
                                                  uint32_t *pw_epoch_out,
                                                  uint32_t *ew_epoch_out)
{
  SjFlushWakeBatch batch;
  SjFlushWakeBatch *saved_b = g_flush_wake_batch;
  const uint8_t *p = (const uint8_t *)phys_comp;
  const uint8_t *ent = p ? *(const uint8_t *const *)(p + 0x18) : NULL;
  const uint8_t *sim = ent ? *(const uint8_t *const *)(ent + 0xc8) : NULL;
  lua_State *L = sim ? *(lua_State *const *)(sim + 0xd8) : NULL;
  int rc;
  memset(&batch, 0, sizeof(batch));
  batch.L = (void *)L;
  batch.pw_verified = pw_verified_inout ? *pw_verified_inout : 0;
  batch.ents_verified = ents_verified_inout ? *ents_verified_inout : 0;
  batch.ew_verified = ew_verified_inout ? *ew_verified_inout : 0;
  batch.es_verified = es_verified_inout ? *es_verified_inout : 0;
  g_flush_wake_batch = in_batch ? &batch : NULL;
  rc = sj_try_skip_on_physics_wake(phys_comp);
  g_flush_wake_batch = saved_b;
  if (pw_verified_inout) *pw_verified_inout = batch.pw_verified;
  if (ents_verified_inout) *ents_verified_inout = batch.ents_verified;
  if (ew_verified_inout) *ew_verified_inout = batch.ew_verified;
  if (es_verified_inout) *es_verified_inout = batch.es_verified;
  if (pw_epoch_out) *pw_epoch_out = g_pw_ro_batch_mt_epoch;
  if (ew_epoch_out) *ew_epoch_out = g_ew_r12_mt_epoch;
  return rc;
}

SJ_OPT_API void sj_opt_ut_bump_pw_lua_ran_seq(void)
{
  g_pw_lua_ran_seq++;
}

SJ_OPT_API void sj_opt_ut_set_batch_ents_verified(int v)
{
  if (g_flush_wake_batch)
    g_flush_wake_batch->ents_verified = v;
}

SJ_OPT_API void sj_opt_ut_phys_update_active_hook(void *comp, uint8_t notify_lua,
                                                  void (*mock_orig)(void *, uint8_t),
                                                  int wake_skip_installed,
                                                  int in_defer, int empu_v2,
                                                  int *ents_verified_inout,
                                                  int *ew_verified_inout,
                                                  int *es_verified_inout,
                                                  uint32_t *pw_epoch_out,
                                                  uint32_t *ew_epoch_out)
{
  SjFlushWakeBatch batch;
  SjFlushWakeBatch *saved_b = g_flush_wake_batch;
  phys_update_active_fn saved_orig = g_orig_phys_update_active;
  int saved_skip_inst = g_phys_wake_skip_installed;
  int saved_v2 = g_opt_empu_v2;
  memset(&batch, 0, sizeof(batch));
  batch.ents_verified = ents_verified_inout ? *ents_verified_inout : 1;
  batch.ew_verified = ew_verified_inout ? *ew_verified_inout : 1;
  batch.es_verified = es_verified_inout ? *es_verified_inout : 1;
  g_flush_wake_batch = &batch;
  g_orig_phys_update_active = mock_orig;
  g_phys_wake_skip_installed = wake_skip_installed;
  g_opt_empu_v2 = empu_v2;
  if (in_defer)
    sj_phys_defer_add(&g_phys_defer, comp);
  sj_phys_update_active_hook(comp, notify_lua);
  if (in_defer)
    sj_phys_defer_remove(&g_phys_defer, comp);
  g_flush_wake_batch = saved_b;
  g_orig_phys_update_active = saved_orig;
  g_phys_wake_skip_installed = saved_skip_inst;
  g_opt_empu_v2 = saved_v2;
  if (ents_verified_inout) *ents_verified_inout = batch.ents_verified;
  if (ew_verified_inout) *ew_verified_inout = batch.ew_verified;
  if (es_verified_inout) *es_verified_inout = batch.es_verified;
  if (pw_epoch_out) *pw_epoch_out = g_pw_ro_batch_mt_epoch;
  if (ew_epoch_out) *ew_epoch_out = g_ew_r12_mt_epoch;
}

SJ_OPT_API int sj_opt_ut_try_skip_on_entity_wake(const uint8_t *sim, uint32_t guid,
                                                 int in_batch,
                                                 int *ew_verified_inout,
                                                 int *ew_recheck_inout)
{
  SjFlushWakeBatch batch;
  SjFlushWakeBatch *saved_b = g_flush_wake_batch;
  lua_State *L = sim ? *(lua_State *const *)(sim + 0xd8) : NULL;
  int rc;
  memset(&batch, 0, sizeof(batch));
  batch.L = (void *)L;
  batch.ew_verified = ew_verified_inout ? *ew_verified_inout : 0;
  batch.ew_recheck = ew_recheck_inout ? *ew_recheck_inout : 0;
  g_flush_wake_batch = in_batch ? &batch : NULL;
  rc = sj_try_skip_on_entity_wake(sim, guid);
  g_flush_wake_batch = saved_b;
  if (ew_verified_inout) *ew_verified_inout = batch.ew_verified;
  if (ew_recheck_inout) *ew_recheck_inout = batch.ew_recheck;
  return rc;
}

SJ_OPT_API int sj_opt_ut_try_skip_on_entity_sleep(const uint8_t *sim, uint32_t guid,
                                                  int in_batch,
                                                  int *es_verified_inout,
                                                  int *es_recheck_inout)
{
  SjFlushWakeBatch batch;
  SjFlushWakeBatch *saved_b = g_flush_wake_batch;
  lua_State *L = sim ? *(lua_State *const *)(sim + 0xd8) : NULL;
  int rc;
  memset(&batch, 0, sizeof(batch));
  batch.L = (void *)L;
  batch.es_verified = es_verified_inout ? *es_verified_inout : 0;
  batch.es_recheck = es_recheck_inout ? *es_recheck_inout : 0;
  g_flush_wake_batch = in_batch ? &batch : NULL;
  rc = sj_try_skip_on_entity_sleep(sim, guid);
  g_flush_wake_batch = saved_b;
  if (es_verified_inout) *es_verified_inout = batch.es_verified;
  if (es_recheck_inout) *es_recheck_inout = batch.es_recheck;
  return rc;
}

static SjLunaThunkSlot g_ut_luna_slot;

SJ_OPT_API int sj_opt_ut_luna_mt_matches(lua_State *L, const GCstr *cn_str,
                                         const GCtab *mt, int opt75d,
                                         const void *poison_reg_node)
{
  int saved_opt75d = g_opt_opt75d_r34;
  int rc;
  if (!cn_str) {
    memset(&g_ut_luna_slot, 0, sizeof(g_ut_luna_slot));
    g_ut_luna_slot.cn_ref = LUA_NOREF;
    return 0;
  }
  g_ut_luna_slot.cn_str = cn_str;
  if (poison_reg_node)
    g_ut_luna_slot.cached_reg_node = (const Node *)poison_reg_node;
  g_opt_opt75d_r34 = opt75d;
  rc = sj_luna_mt_matches(L, &g_ut_luna_slot, mt);
  g_opt_opt75d_r34 = saved_opt75d;
  return rc;
}

SJ_OPT_API int sj_opt_ut_source_is_stock_script(const char *src, const char *rel)
{
  return sj_source_is_stock_script(src, rel);
}

SJ_OPT_API int sj_opt_ut_batch_is_active(void)
{
  return g_flush_wake_batch != NULL ? 1 : 0;
}

SJ_OPT_API int sj_opt_ut_try_skip_pw_current_batch(void *phys_comp)
{
  return sj_try_skip_on_physics_wake(phys_comp);
}

SJ_OPT_API int sj_opt_ut_phys_can_skip_sleep_ro_current_batch(const uint8_t *comp,
                                                              const void *ps_stock_fn)
{
  const void *saved_fn = g_ps_ro_stock_fn;
  int rc;
  if (ps_stock_fn)
    g_ps_ro_stock_fn = ps_stock_fn;
  rc = sj_phys_can_skip_sleep_readonly(comp);
  g_ps_ro_stock_fn = saved_fn;
  return rc;
}

SJ_OPT_API int sj_opt_ut_call_ent_intercept_in_batch(void *ent, int is_sleep,
                                                     void (*mock_lua_cb)(void *),
                                                     int *ents_v_inout,
                                                     int *ew_v_inout,
                                                     int *es_v_inout,
                                                     int *saw_batch_in_lua)
{
  SjFlushWakeBatch batch;
  SjFlushWakeBatch *saved_b = g_flush_wake_batch;
  int saved_ev_skip = g_opt_event_wake_skip;
  int saved_sp2 = g_opt_spawn_entity_v2;
  int saved_wb = g_wake_branch_hooked;
  int saved_sb = g_sleep_branch_hooked;
  uint32_t seq0;
  int skipped;

  const uint8_t *e_p = (const uint8_t *)ent;
  const uint8_t *s_p = e_p ? *(const uint8_t *const *)(e_p + 0xc8) : NULL;
  lua_State *L = s_p ? *(lua_State *const *)(s_p + 0xd8) : NULL;
  memset(&batch, 0, sizeof(batch));
  batch.ents_verified = ents_v_inout ? *ents_v_inout : 1;
  batch.ew_verified = ew_v_inout ? *ew_v_inout : 1;
  batch.es_verified = es_v_inout ? *es_v_inout : 1;
  if (L && (batch.ew_verified > 0 || batch.es_verified > 0))
    sj_wk_keys_ensure(L);
  g_flush_wake_batch = &batch;
  g_opt_event_wake_skip = 1;
  g_opt_spawn_entity_v2 = 1;
  g_wake_branch_hooked = 1;
  g_sleep_branch_hooked = 1;

  {
    SjFlushWakeBatch *bracket_b = g_flush_wake_batch;
    seq0 = g_ew_es_lua_ran_seq;
    skipped = is_sleep ? sj_on_entity_sleep_intercept(ent)
                       : sj_on_entity_wake_intercept(ent);
    if (!skipped) {
      if (saw_batch_in_lua)
        *saw_batch_in_lua = (g_flush_wake_batch != NULL) ? 1 : 0;
      if (mock_lua_cb)
        mock_lua_cb(ent);
    }
    if (g_ew_es_lua_ran_seq != seq0) {
      g_flush_wake_batch = bracket_b;
      sj_flush_batch_invalidate_lua();
    }
  }

  g_flush_wake_batch = saved_b;
  g_opt_event_wake_skip = saved_ev_skip;
  g_opt_spawn_entity_v2 = saved_sp2;
  g_wake_branch_hooked = saved_wb;
  g_sleep_branch_hooked = saved_sb;
  if (ents_v_inout) *ents_v_inout = batch.ents_verified;
  if (ew_v_inout) *ew_v_inout = batch.ew_verified;
  if (es_v_inout) *es_v_inout = batch.es_verified;
  return skipped;
}

SJ_OPT_API int sj_opt_ut_flush_push_ents(lua_State *L)
{
  int ok = sj_flush_push_ents(L);
  if (ok)
    lua_pop(L, 1);
  return ok;
}

SJ_OPT_API int sj_opt_ut_pw_discover_class_index(lua_State *L, int ents_idx, uint32_t guid)
{
  g_pw_class_idx_found = 0;
  sj_pw_discover_class_index(L, ents_idx, guid);
  return g_pw_class_idx_found;
}

static SjFlushWakeBatch g_ut_r5_shared_batch;
static SjFlushWakeBatch *g_ut_r5_saved_batch = NULL;

SJ_OPT_API void sj_opt_ut_r5_pw_reset_state(void)
{
  sj_pw_reset_state();
}

SJ_OPT_API int sj_opt_ut_r5_pw_ensure_state_ro_matches(lua_State *L)
{
  sj_pw_ensure_state(L);
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  return (g_pw_ro_L != NULL && g_pw_ro_L == L) ? 1 : 0;
#else
  return 0;
#endif
}

SJ_OPT_API void sj_opt_ut_r5_shared_batch_begin(lua_State *L)
{
  g_ut_r5_saved_batch = g_flush_wake_batch;
  memset(&g_ut_r5_shared_batch, 0, sizeof(g_ut_r5_shared_batch));
  g_ut_r5_shared_batch.L = (void *)L;
  g_flush_wake_batch = &g_ut_r5_shared_batch;
  sj_pw_mt_cache_invalidate_global();
}

SJ_OPT_API void sj_opt_ut_r5_shared_batch_end(int *ents_v_out, int *pw_v_out,
                                              int *pw_rc_out, int *ew_v_out)
{
  if (ents_v_out) *ents_v_out = g_ut_r5_shared_batch.ents_verified;
  if (pw_v_out)   *pw_v_out   = g_ut_r5_shared_batch.pw_verified;
  if (pw_rc_out)  *pw_rc_out  = g_ut_r5_shared_batch.pw_recheck;
  if (ew_v_out)   *ew_v_out   = g_ut_r5_shared_batch.ew_verified;
  g_flush_wake_batch = g_ut_r5_saved_batch;
  g_ut_r5_saved_batch = NULL;
}

SJ_OPT_API int sj_opt_ut_r5_try_skip_pw_in_shared_batch(void *phys_comp,
                                                        int phase_a_r28,
                                                        int flush_fast,
                                                        int empu_v2)
{
  int saved_r28 = g_opt_empu_phase_a_r28;
  int saved_ff = g_opt_flush_fast;
  int saved_v2 = g_opt_empu_v2;
  SjFlushWakeBatch *cur_b = g_flush_wake_batch;
  int rc;
  g_opt_empu_phase_a_r28 = phase_a_r28;
  g_opt_flush_fast = flush_fast;
  g_opt_empu_v2 = empu_v2;
  rc = sj_try_skip_on_physics_wake(phys_comp);
  if (!rc && cur_b == &g_ut_r5_shared_batch) {
    g_flush_wake_batch = cur_b;
    sj_flush_batch_invalidate_lua();
  }
  g_opt_empu_phase_a_r28 = saved_r28;
  g_opt_flush_fast = saved_ff;
  g_opt_empu_v2 = saved_v2;
  return rc;
}

#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
SJ_OPT_API int sj_opt_ut_r5_try_skip_ew_in_shared_batch(const uint8_t *sim,
                                                        uint32_t guid,
                                                        int empu_v4,
                                                        int reset_wk_keys)
{
  int saved_v4 = g_opt_empu_v4;
  int rc;
  if (reset_wk_keys) {
    g_wk_keys_L = NULL;
    g_wk_keys_g = NULL;
    g_wk_keys_ready = 0;
    g_es_verified_ok = 0;
    g_ew_verified_ok = 0;
  }
  g_opt_empu_v4 = empu_v4;
  rc = sj_try_skip_on_entity_wake(sim, guid);
  g_opt_empu_v4 = saved_v4;
  return rc;
}

SJ_OPT_API void sj_opt_ut_r6_run_wall_update(void **ents, size_t n_ents,
                                             int emwu_fast, int evfast_sg,
                                             void (*mock_push_ev)(void *, const char *, uint32_t))
{
  uint8_t fake_nm[0x300];
  int saved_skip = g_opt_event_wake_skip;
  int saved_fast = g_opt_emwu_fast;
  int saved_sg   = g_opt_netvar_evfast_sg;
  int saved_wfast = g_opt_net_wall_fast;
  size_t i;

  memset(fake_nm, 0, sizeof(fake_nm));
  fake_nm[0x2d1] = 1u;
  for (i = 0; i < n_ents; i++) {
    if (ents[i]) {
      SjEntNetCache *c = sj_ent_cache_get(ents[i], 0);
      if (c)
        c->in_wall_queue = 1u;
    }
  }
  g_ut_dirty_nv_beg = ents;
  g_ut_dirty_nv_end = ents + n_ents;
  g_ut_nm_ptr = fake_nm;
  g_ut_sim_push_ev = mock_push_ev;
  g_opt_event_wake_skip = 1;
  g_opt_emwu_fast = emwu_fast;
  g_opt_netvar_evfast_sg = evfast_sg;
  g_opt_net_wall_fast = 1;
  sj_net_comp_wall_update_hook();
  g_opt_event_wake_skip = saved_skip;
  g_opt_emwu_fast = saved_fast;
  g_opt_netvar_evfast_sg = saved_sg;
  g_opt_net_wall_fast = saved_wfast;
  g_ut_dirty_nv_beg = NULL;
  g_ut_dirty_nv_end = NULL;
  g_ut_nm_ptr = NULL;
  g_ut_sim_push_ev = NULL;
}

SJ_OPT_API SjEntNetCache *sj_opt_ut_r6_ent_cache_get(void *ent, int create)
{
  return sj_ent_cache_get(ent, create);
}

SJ_OPT_API void sj_opt_ut_r6_ent_cache_remove(void *ent)
{
  sj_ent_cache_remove(ent);
}

SJ_OPT_API int sj_opt_ut_r6_verify_stock_push_event(lua_State *L, const uint8_t *sim,
                                                    int *out_sg_brain_ok)
{
  return sj_verify_stock_push_event(L, sim, out_sg_brain_ok);
}

SJ_OPT_API int sj_opt_ut_r6_test_ev_ptr_release_clear(const uint8_t *sim,
                                                      const char *ep,
                                                      uint32_t elen)
{
  SjEvBatchCtx b;
  int saved_skip = g_opt_event_wake_skip;
  int ok = 0, k;
  memset(&b, 0, sizeof(b));
  g_opt_event_wake_skip = 1;
  if (sj_ev_batch_ensure(&b, sim)) {
    const GCstr *gs = sj_emwu_resolve_ev_ptr_r29(&b, ep, elen);
    int had_slot = 0;
    for (k = 0; k < 16; k++) {
      if (b.ev_ptr_k[k] == ep && b.ev_ptr_v[k] == gs && gs != NULL)
        had_slot = 1;
    }
    sj_ev_batch_release(&b);
    if (had_slot) {
      ok = 1;
      for (k = 0; k < 16; k++) {
        if (b.ev_ptr_k[k] != NULL || b.ev_ptr_v[k] != NULL)
          ok = 0;
      }
    }
  }
  g_opt_event_wake_skip = saved_skip;
  return ok;
}

SJ_OPT_API int sj_opt_ut_r6_call_tilechunk_serialize(
    void *chunk, void *sp,
    int (*orig_fn)(void *, void *),
    void (*bs_write_fn)(void *, const void *, uint32_t, uint8_t))
{
  int rc;
  tc_serialize_fn saved_orig = g_orig_tilechunk_serialize;
  g_orig_tilechunk_serialize = orig_fn;
  g_ut_bs_write_bits = bs_write_fn;
  rc = sj_tilechunk_serialize_hook(chunk, sp);
  g_orig_tilechunk_serialize = saved_orig;
  g_ut_bs_write_bits = NULL;
  return rc;
}

SJ_OPT_API uint32_t sj_opt_ut_r6_tc_invalid_count(void)
{
  return g_tc_invalid_cnt;
}

SJ_OPT_API void sj_opt_ut_r6_nv_hash_store_probe(const GCstr *gs, uint32_t *out_h)
{
  *out_h = sj_nv_hash_gcstr_fast(gs);
}

SJ_OPT_API int sj_opt_ut_r6_nv_hash_cache_is_zero(void)
{
  size_t k;
  const uint8_t *p = (const uint8_t *)g_nv_str_hash_cache;
  for (k = 0; k < sizeof(g_nv_str_hash_cache); k++) {
    if (p[k] != 0u)
      return 0;
  }
  return 1;
}
#endif
#endif

void sj_dst_opt_on_lua_close(struct lua_State *L)
{
  size_t i;
  (void)L;
  g_lua_close_reset_count++;

#ifndef STARVEJIT_OPT_UNIT_TEST
  /* Always clear pointer-indexed C-string caches (GCstr payload ptrs will be freed). */
  memset(g_cstr_hash_cache, 0, sizeof(g_cstr_hash_cache));
  memset(g_gcstr_hash_cache_r34, 0, sizeof(g_gcstr_hash_cache_r34));
  sj_rm3_preser_on_rm_reset_r34();
  /* 1. Event-skip & event-name ref caches */
#ifdef STARVEJIT_HAS_ENTITY_SKIP_PROBES
  sj_ev_reset_stock_state();
  g_ev_keys_inited = 0;
#endif

  /* 2. Direct-Bridge caches (tag-add cache + PhysicsWake RO cache) */
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  memset(g_tag_add_cache, 0, sizeof(g_tag_add_cache));
  g_flush_client_snap.valid = 0;
  g_pw_ro_L = NULL;
  g_pw_ro_ents = NULL;
  g_pw_ro_str_ents = NULL;
  g_pw_ro_str_onpw = NULL;
  g_ps_ro_str_onps = NULL;
  g_pw_ro_str_comps = NULL;
  g_pw_ro_str_index = NULL;
  g_pw_ro_str_under = NULL;
  g_pw_ro_str_metatable = NULL;
  g_pw_ro_stock_fn = NULL;
  g_ps_ro_stock_fn = NULL;
  g_pw_ro_class_idx = NULL;
  g_pw_ro_ents_ref = LUA_NOREF;
  g_pw_ro_s_ents_ref = LUA_NOREF;
  g_pw_ro_s_onpw_ref = LUA_NOREF;
  g_ps_ro_s_onps_ref = LUA_NOREF;
  g_pw_ro_s_comps_ref = LUA_NOREF;
  g_pw_ro_s_index_ref = LUA_NOREF;
  g_pw_ro_s_under_ref = LUA_NOREF;
  g_pw_ro_s_metatable_ref = LUA_NOREF;
  sj_pw_mt_cache_invalidate_global();

  /* 3. 33-class Luna thunk pinned className GCstr/ref + cached registry Node + tag hash cache */
  for (i = 0; i < SJ_LUNA_THUNK_COUNT; i++) {
    g_luna_slots[i].g = NULL;
    g_luna_slots[i].cn_str = NULL;
    g_luna_slots[i].cn_ref = LUA_NOREF;
    g_luna_slots[i].cached_reg_tab = NULL;
    g_luna_slots[i].cached_reg_node = NULL;
    g_luna_slots[i].cached_reg_hmask = 0u;
    g_luna_slots[i].cached_node_idx = 0u;
    g_luna_slots[i].cached_mt = NULL;
  }
  memset(g_luna_tag_str_cache, 0, sizeof(g_luna_tag_str_cache));
  g_nv_ent_key_g = NULL;
  g_nv_ent_key_str = NULL;
  g_nv_ent_key_ref = LUA_NOREF;
  g_net_key_g_r34 = NULL;
  g_net_key_str_r34 = NULL;
  g_net_key_ref_r34 = LUA_NOREF;
#endif

  /* 5. FindEntities Ents & tag/GCstr caches */
  g_fe_ents_g = NULL;
  g_fe_ents_ref = LUA_NOREF;
  g_fe_ents_tab = NULL;
  g_fe_ents_hmask = 0u;
  g_fe_ents_hmod = 0u;
  g_fe_ents_inv = 0ULL;
  memset(&g_fe_tag_tab_cache, 0, sizeof(g_fe_tag_tab_cache));
  memset(&g_fe_tag_tab_ht64, 0, sizeof(g_fe_tag_tab_ht64));
  memset(g_fe_str_hash_cache, 0, sizeof(g_fe_str_hash_cache));
  memset(g_nv_str_hash_cache, 0, sizeof(g_nv_str_hash_cache));
  memset(g_fe_tag_hash_cache, 0, sizeof(g_fe_tag_hash_cache));
  sj_tc_invalid_clear_all();
  sj_fe_cell_snap_clear_r31(1);
  sj_preflush_buf_reset_global_r31();
  g_sh_rb_hint_sh_r31 = NULL;
  g_sh_rb_hint_node_r31 = NULL;
  g_prefault_frame_ctr_r33 = 0u;
  g_prefault_init_done_r33 = 0;

  /* 6. PhysicsWake / FlushEnts caches */
#ifdef STARVEJIT_HAS_TABLE_HELPERS
  sj_pw_reset_state();
  g_flush_ents_L = NULL;
  g_flush_ents_g = NULL;
  g_flush_ents_ptr = NULL;
  g_flush_ents_ref = LUA_NOREF;
  g_flush_str_ents = NULL;
  g_flush_str_ents_ref = LUA_NOREF;
#endif

  /* 7. EntityWake / EntitySleep verification & GCstr key caches */
#ifdef STARVEJIT_HAS_ENTITY_SKIP_PROBES
  g_wk_keys_L = NULL;
  g_wk_keys_ready = 0;
  for (i = 0; i < SJ_WKK_COUNT; i++) {
    g_wk_key_refs[i] = LUA_NOREF;
    g_wk_key_gstrs[i] = NULL;
  }
  g_es_stock_L = NULL;
  g_es_stock_g = NULL;
  g_es_stock_sleep_fn = NULL;
  g_es_stock_push_ev_fn = NULL;
  g_es_stock_push_ev_int_fn = NULL;
  g_es_stock_disable_brain_fn = NULL;
  g_es_stock_es_mt = NULL;
  g_es_verified_ok = 0;
  g_es_g_tab = NULL;
  g_es_on_sleep_str = NULL;
  g_es_on_sleep_ref = LUA_NOREF;

  g_ew_stock_L = NULL;
  g_ew_stock_wake_fn = NULL;
  g_ew_stock_push_ev_fn = NULL;
  g_ew_stock_push_ev_int_fn = NULL;
  g_ew_stock_enable_brain_fn = NULL;
  g_ew_stock_is_in_limbo_fn = NULL;
  g_ew_stock_es_mt = NULL;
  g_ew_verified_ok = 0;
#endif

  /* 8. NetVar MT ref cache */
  g_nv_mt_L = NULL;
  g_nv_mt_g = NULL;
  for (i = 0; i < SJ_NV_NUM_TYPES; i++)
    g_nv_mt_refs[i] = LUA_NOREF;
  sj_guid_mru_clear();

  /* 9. AddComponent and CreateEntity caches */
  g_addcomp_ref_g = NULL;
  g_ents_key_ref = LUA_NOREF;
  for (i = 0; i < SJ_ADDCOMP_NUM_SLOTS; i++) {
    g_addcomp_mt_refs[i] = LUA_NOREF;
    g_addcomp_name_refs[i] = LUA_NOREF;
  }

  g_ce_g = NULL;
  g_ce_mt_ref = LUA_NOREF;
  g_ce_ent_str_ref = LUA_NOREF;
#else
  memset(g_nv_str_hash_cache, 0, sizeof(g_nv_str_hash_cache));
  sj_tc_invalid_clear_all();
#ifdef STARVEJIT_HAS_ENTITY_SKIP_PROBES
  sj_ev_reset_stock_state();
  g_ev_keys_inited = 0;
#endif
#ifdef STARVEJIT_HAS_TABLE_HELPERS
  sj_pw_reset_state();
  g_flush_ents_L = NULL;
  g_flush_ents_g = NULL;
  g_flush_ents_ptr = NULL;
  g_flush_ents_ref = LUA_NOREF;
  g_flush_str_ents = NULL;
  g_flush_str_ents_ref = LUA_NOREF;
#endif
#ifdef STARVEJIT_HAS_ENTITY_SKIP_PROBES
  g_wk_keys_L = NULL;
  g_wk_keys_ready = 0;
  for (i = 0; i < SJ_WKK_COUNT; i++) {
    g_wk_key_refs[i] = LUA_NOREF;
    g_wk_key_gstrs[i] = NULL;
  }
  g_es_stock_L = NULL;
  g_es_stock_g = NULL;
  g_es_stock_sleep_fn = NULL;
  g_es_stock_push_ev_fn = NULL;
  g_es_stock_push_ev_int_fn = NULL;
  g_es_stock_disable_brain_fn = NULL;
  g_es_stock_es_mt = NULL;
  g_es_verified_ok = 0;
  g_es_g_tab = NULL;
  g_es_on_sleep_str = NULL;
  g_es_on_sleep_ref = LUA_NOREF;

  g_ew_stock_L = NULL;
  g_ew_stock_wake_fn = NULL;
  g_ew_stock_push_ev_fn = NULL;
  g_ew_stock_push_ev_int_fn = NULL;
  g_ew_stock_enable_brain_fn = NULL;
  g_ew_stock_is_in_limbo_fn = NULL;
  g_ew_stock_es_mt = NULL;
  g_ew_verified_ok = 0;
#else
  (void)i;
#endif
  sj_pw_mt_cache_invalidate_global();
#endif
}

/* =========================================================================
** Entrypoint
** ========================================================================= */

static char g_opt_summary[3072] = "not initialized";

const char *sj_dst_opt_linux_summary(uintptr_t *trampoline, size_t *used)
{
  *trampoline = (uintptr_t)g_opt_tramp;
  *used = g_opt_tramp_used;
  return g_opt_summary;
}

void sj_dst_opt_linux_init(uintptr_t pie_base)
{
  int en_qt, en_mat4, en_contact, en_pu, en_bullet, en_sh, en_guid, en_vismask;
  int en_netvar, en_tilechunk, en_anim, en_direct, en_direct_r8;
  int en_fixed_pace, en_ref_int, en_awake, en_find_ent, en_phys_defer;
  int en_phys_wake_skip, en_wake_pace, en_bullet_narrow, en_transform_mat;
  int en_tag_bs, en_comp_res;
  int en_netvar_pool, en_event_wake_skip, en_spawn_bullet;
  int en_cnode_idx, en_netid_mgr, en_netvar_evfast, en_fast_scenenode;
  int en_wake_heavy_defer, en_fast_addnet, en_fast_spawn_sim;
  int en_evfast_sg, en_empu_headless, en_netvar_slab_db, en_anim_tag_addcomp;
  int en_postspawn_fast;
  int en_bullet_mt, en_checksleepers, en_autoconstruct;
  int en_flush_fast, en_bullet_mt_v2, en_addtag_fast, en_spawn_c_direct;
  int en_empu_v2, en_emwu_fast, en_nv_direct_v2, en_spawn_entity_v2, en_bullet_mt_v3;
  int en_net_wall_fast, en_empu_v3, en_anim_rgba_dedup, en_bullet_solver_mt;
  int en_emwu_v2, en_empu_v4, en_bullet_v4;
  int en_find_ent_v2, en_bullet_v5, en_empu_v5, en_direct_r17, en_loadlua_fast;
  int en_spawn_r18, en_direct_r18, en_phys_empu_r18, en_find_ent_v3;
  int en_phys_wake_ro_v2, en_direct_r19, en_em_update_r19, en_rm3_serialize_fast;
  int en_loadlua_v2, en_nv_lua_set_fast, en_direct_r20, en_rm3_ser_v2;
  int en_phys_sleep_skip, en_multitag_fast, en_direct_r21, en_nv_slab_32k;
  int en_anim_lookup_cache, en_phys_setmask_fast, en_findents_reg_fast, en_pf_isclear_fast;
  int en_bt_aligned_slab, en_luna_thunk_fast, en_ent_spawn_r23;
  int en_rm3_ser_v3, en_bt_step_fast, en_luna_thunk_r24, en_direct_r24;
  int en_addcomp_v2, en_addtag_v2, en_phys_setshape_fast, en_direct_r25;
  int en_direct_r26, en_bt_integ_fast, en_empu_v6, en_sleep_findents_r26, en_spawn_r26;
  int en_bt_phys_r27, en_empu_v7, en_nv_spawn_r27, en_luna_thunk_v2, en_direct_r27;
  int en_empu_phase_a_r28, en_bt_bulk_r28, en_nv_evstr_slab_r28, en_rm3_full_r28, en_misc_r28, en_r28_71a;
  int en_bt_phys_r29, en_empu_flush_r29, en_spawnprefab_r29, en_setparent_defer_r29;
  int en_phys_mask_inplace_r30, en_findents_v4_r30, en_empu_emwu_r30, en_bt_barrier_r30, en_direct_r30;
  int en_emwu_preflush_r31, en_bt_sync_slab_r31, en_empu_pd_rm3_r31, en_findents_v5_r31, en_empu_rm3_r31;
  int en_opt74e_r33, en_prefault_idle_r33;
  int en_opt75a_r34, en_opt75b_r34, en_opt75c_r34, en_opt75d_r34;
  int wake_budget, bt_iters, wake_heavy_ms, wake_drain_cap_ms;
  int bt_mt_threads, bt_mt_min_pairs, bt_max_substeps;
  int ok_qt = 0, ok_mat4 = 0, ok_contact = 0, ok_pu = 0;
  int ok_bullet = 0, ok_bullet_def = 0, ok_sh = 0, ok_guid = 0;
  int ok_vismask = 0;
  int ok_netvar = 0, ok_tilechunk = 0, ok_anim = 0, ok_direct = 0, ok_anim_col = 0;
  int ok_fixed_pace = 0, ok_ref_int = 0, ok_awake = 0, ok_find_ent = 0, ok_phys_defer = 0;
  int ok_phys_wake_skip = 0, ok_wake_pace = 0, ok_bullet_narrow = 0;
  int ok_transform_mat = 0, ok_tag_bs = 0, ok_comp_res = 0;
  int ok_netvar_pool = 0, ok_event_wake_skip = 0, ok_spawn_bullet = 0;
  int ok_cnode_idx = 0, ok_netid_mgr = 0, ok_fast_scenenode = 0;
  int ok_wake_heavy_defer = 0, ok_fast_addnet = 0, ok_fast_spawn_sim = 0;
  int ok_empu_headless = 0, ok_netvar_slab_db = 0, ok_anim_tag_addcomp = 0, ok_postspawn = 0;
  int ok_bullet_mt = 0, ok_checksleepers = 0, ok_autoconstruct = 0;
  int ok_flush_fast = 0, ok_bt_subcap = 0;
  int ok_rm3_deref = 0, ok_spawn_entity_v2 = 0;
  int ok_find_ent_v2 = 0, ok_bullet_v5 = 0, ok_loadlua_fast = 0;
  int ok_sim_get_light = 0, ok_em_update_r19 = 0, ok_rm3_ser_fast = 0;
  int ok_multitag_fast = 0;
  int ok_anim_lookup_cache = 0, ok_phys_setmask = 0;
  int ok_findents_reg = 0, ok_pf_isclear = 0;
  int ok_bt_aligned_slab = 0, ok_luna_thunk = 0, ok_ent_setparent = 0;
  int ok_bt_step_fast = 0, ok_phys_setshape = 0;
  int ok_bt_integ_fast = 0, ok_empu_v6 = 0, ok_setparent_noop = 0, ok_spawn_r26 = 0;
  int ok_bt_phys_r27 = 0, ok_empu_v7 = 0;
  int ok_empu_phase_a_r28 = 0;
  int ok_empu_flush_r29 = 0;
  int ok_phys_mask_inplace_r30 = 0, ok_direct_hooks_r30 = 0;
  int ok_empu_pd_rm3_r31 = 0, ok_findents_v5_r31 = 0, ok_empu_rm3_r31 = 0;
  int ok_prefault_idle_r33 = 0;
  int ok_opt75a_r34 = 0, ok_opt75c_r34 = 0, ok_opt75d2_r34 = 0;
  char summary[sizeof(g_opt_summary)];
  size_t pos = 0;

  if (!pie_base) return;
  if (!env_enabled_default_on("STARVEJIT_DST_ENGINE_OPT")) {
    strcpy(g_opt_summary, "disabled via STARVEJIT_DST_ENGINE_OPT=0");
    fprintf(stderr, "[StarveJIT] Engine opts (Linux Server): disabled via STARVEJIT_DST_ENGINE_OPT=0\n");
    return;
  }

  g_opt_pie = pie_base;
#ifndef STARVEJIT_OPT_UNIT_TEST
  g_opt_main_tid = pthread_self();
  g_opt_main_tid_valid = 1;
#endif
  g_opt_tramp = opt_alloc_near_trampoline(pie_base + 0x200000UL, 32768);
  if (!g_opt_tramp) {
    strcpy(g_opt_summary, "skipped: failed to mmap near trampoline");
    fprintf(stderr, "[StarveJIT] Engine opts skipped: failed to mmap near trampoline\n");
    return;
  }

  en_qt               = env_enabled_default_on("STARVEJIT_DST_QUADTREE_OPT");
  en_mat4             = env_enabled_default_on("STARVEJIT_DST_MAT4_OPT");
  en_contact          = env_enabled_default_on("STARVEJIT_DST_CONTACT_OPT");
  en_pu               = env_enabled_default_on("STARVEJIT_DST_POSTUPDATE_OPT");
  en_bullet           = env_enabled_default_on("STARVEJIT_DST_BULLET_OPT");
  en_sh               = env_enabled_default_on("STARVEJIT_DST_SPATIALHASH_OPT");
  en_guid             = env_enabled_default_on("STARVEJIT_DST_GUID_OPT");
  en_vismask          = env_enabled_default_on("STARVEJIT_DST_VISMASK_OPT");
  en_netvar           = env_enabled_default_on("STARVEJIT_DST_NETVAR_OPT");
  en_tilechunk        = env_enabled_default_on("STARVEJIT_DST_TILECHUNK_OPT");
  en_anim             = env_enabled_default_on("STARVEJIT_DST_ANIM_OPT");
  en_direct           = env_enabled_default_on("STARVEJIT_DST_DIRECT_BRIDGE");
  en_direct_r8        = env_enabled_default_on("STARVEJIT_DST_OPT_DIRECT_BRIDGE_R8");
  en_fixed_pace       = env_enabled_default_on("STARVEJIT_DST_OPT_FIXEDUPDATE_PACE");
  en_ref_int          = env_enabled_default_on("STARVEJIT_DST_OPT_REF_INTERNAL");
  en_awake            = env_enabled_default_on("STARVEJIT_DST_OPT_AWAKE_INDEX");
  en_find_ent         = env_enabled_default_on("STARVEJIT_DST_OPT_FIND_ENTITIES");
  en_phys_defer       = env_enabled_default_on("STARVEJIT_DST_OPT_PHYS_DEFER");
  en_phys_wake_skip   = env_enabled_default_on("STARVEJIT_DST_OPT_PHYS_WAKE_SKIP");
  en_wake_pace        = env_enabled_default_on("STARVEJIT_DST_OPT_WAKE_PACE");
  en_bullet_narrow    = env_enabled_default_on("STARVEJIT_DST_OPT_BULLET_NARROW");
  en_transform_mat    = env_enabled_default_on("STARVEJIT_DST_OPT_TRANSFORM_MAT");
  en_tag_bs           = env_enabled_default_on("STARVEJIT_DST_OPT_TAG_BITSTREAM");
  en_comp_res         = env_enabled_default_on("STARVEJIT_DST_OPT_COMP_RESERVE");
  en_netvar_pool      = env_enabled_default_on("STARVEJIT_DST_OPT_NETVAR_POOL");
  en_event_wake_skip  = env_enabled_default_on("STARVEJIT_DST_OPT_EVENT_WAKE_SKIP");
  en_spawn_bullet     = env_enabled_default_on("STARVEJIT_DST_OPT_SPAWN_BULLET");
  en_cnode_idx        = env_enabled_default_on("STARVEJIT_DST_OPT_CNODE_INDEX");
  en_netid_mgr        = env_enabled_default_on("STARVEJIT_DST_OPT_NETID_MGR");
  en_netvar_evfast    = env_enabled_default_on("STARVEJIT_DST_OPT_NETVAR_EVFAST");
  en_fast_scenenode   = env_enabled_default_on("STARVEJIT_DST_OPT_FAST_SCENENODE");
  en_wake_heavy_defer = env_enabled_default_on("STARVEJIT_DST_OPT_WAKE_HEAVY_DEFER");
  en_fast_addnet      = env_enabled_default_on("STARVEJIT_DST_OPT_FAST_ADDNET");
  en_fast_spawn_sim   = env_enabled_default_on("STARVEJIT_DST_OPT_FAST_SPAWN_SIM");
  en_evfast_sg        = env_opt_enabled("STARVEJIT_DST_OPT_NETVAR_EVFAST_SG", "STARVEJIT_NO_OPT37");
  en_empu_headless    = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_HEADLESS",    "STARVEJIT_NO_OPT38");
  en_netvar_slab_db   = env_opt_enabled("STARVEJIT_DST_OPT_NETVAR_SLAB_DB",   "STARVEJIT_NO_OPT39");
  en_anim_tag_addcomp = env_opt_enabled("STARVEJIT_DST_OPT_ANIM_TAG_ADDCOMP", "STARVEJIT_NO_OPT40");
  en_postspawn_fast   = env_opt_enabled("STARVEJIT_DST_OPT_POSTSPAWN_FAST",   "STARVEJIT_NO_OPT41");
  /* Round 10 (Opts 42-45) */
  en_bullet_mt        = env_opt_enabled("STARVEJIT_DST_OPT_BULLET_MT",        "STARVEJIT_NO_OPT42");
  en_checksleepers    = env_opt_enabled("STARVEJIT_DST_OPT_CHECKSLEEPERS",    "STARVEJIT_NO_OPT44");
  en_autoconstruct    = env_opt_enabled("STARVEJIT_DST_OPT_AUTOCONSTRUCT",    "STARVEJIT_NO_OPT45");
  /* Round 11 (Opts 46-50) */
  en_flush_fast       = env_opt_enabled("STARVEJIT_DST_OPT_FLUSH_FAST",       "STARVEJIT_NO_OPT46");
  en_bullet_mt_v2     = env_opt_enabled("STARVEJIT_DST_OPT_BULLET_MT_V2",     "STARVEJIT_NO_OPT48");
  en_addtag_fast      = env_opt_enabled("STARVEJIT_DST_OPT_ADDTAG_FAST",      "STARVEJIT_NO_OPT49");
  en_spawn_c_direct   = env_opt_enabled("STARVEJIT_DST_OPT_SPAWN_C_DIRECT",   "STARVEJIT_NO_OPT50");
  /* Round 12 (Opts 51-55) */
  en_empu_v2          = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_V2",          "STARVEJIT_NO_OPT51");
  en_emwu_fast        = env_opt_enabled("STARVEJIT_DST_OPT_EMWU_FAST",        "STARVEJIT_NO_OPT52");
  en_nv_direct_v2     = env_opt_enabled("STARVEJIT_DST_OPT_NV_DIRECT_V2",     "STARVEJIT_NO_OPT53");
  en_spawn_entity_v2  = env_opt_enabled("STARVEJIT_DST_OPT_SPAWN_ENTITY_V2",  "STARVEJIT_NO_OPT54");
  en_bullet_mt_v3     = env_opt_enabled("STARVEJIT_DST_OPT_BULLET_MT_V3",     "STARVEJIT_NO_OPT55");
  /* Round 13 (Opts 56, 57, 58, 55D) */
  en_net_wall_fast    = env_opt_enabled("STARVEJIT_DST_OPT_NET_WALL_FAST",    "STARVEJIT_NO_OPT56");
  en_empu_v3          = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_V3",          "STARVEJIT_NO_OPT57");
  en_anim_rgba_dedup  = env_opt_enabled("STARVEJIT_DST_OPT_ANIM_RGBA_DEDUP",  "STARVEJIT_NO_OPT58");
  en_bullet_solver_mt = env_opt_enabled("STARVEJIT_DST_OPT_BULLET_SOLVER_MT", "STARVEJIT_NO_OPT55D");
  /* Round 16 (Opts 59A, 59B, 59C) */
  en_emwu_v2          = env_opt_enabled("STARVEJIT_DST_OPT_EMWU_V2",          "STARVEJIT_NO_OPT59A");
  en_empu_v4          = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_V4",          "STARVEJIT_NO_OPT59B");
  en_bullet_v4        = env_opt_enabled("STARVEJIT_DST_OPT_BULLET_V4",        "STARVEJIT_NO_OPT59C");
  /* Round 17 (Opts 60A, 60B, 60C, 60D, 60E) */
  en_find_ent_v2      = env_opt_enabled("STARVEJIT_DST_OPT_FIND_ENTITIES_V2", "STARVEJIT_NO_OPT60A");
  en_bullet_v5        = env_opt_enabled("STARVEJIT_DST_OPT_BULLET_V5",        "STARVEJIT_NO_OPT60B");
  en_empu_v5          = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_V5",          "STARVEJIT_NO_OPT60C");
  en_direct_r17       = env_opt_enabled("STARVEJIT_DST_OPT_DIRECT_BRIDGE_R17","STARVEJIT_NO_OPT60D");
  en_loadlua_fast     = env_opt_enabled("STARVEJIT_DST_OPT_LOADLUA_FAST",     "STARVEJIT_NO_OPT60E");
  /* Round 18 (Opts 61A, 61B, 61C, 61D) */
  en_spawn_r18        = env_opt_enabled("STARVEJIT_DST_OPT_SPAWN_R18",        "STARVEJIT_NO_OPT61A");
  en_direct_r18       = env_opt_enabled("STARVEJIT_DST_OPT_DIRECT_BRIDGE_R18","STARVEJIT_NO_OPT61B");
  en_phys_empu_r18    = env_opt_enabled("STARVEJIT_DST_OPT_PHYS_EMPU_R18",    "STARVEJIT_NO_OPT61C");
  en_find_ent_v3      = env_opt_enabled("STARVEJIT_DST_OPT_FIND_ENTITIES_V3", "STARVEJIT_NO_OPT61D");
  /* Round 19 (Opts 62A, 62B, 62C, 62D) */
  en_phys_wake_ro_v2    = env_opt_enabled("STARVEJIT_DST_OPT_PHYS_WAKE_RO_V2",  "STARVEJIT_NO_OPT62A");
  en_direct_r19         = env_opt_enabled("STARVEJIT_DST_OPT_DIRECT_BRIDGE_R19","STARVEJIT_NO_OPT62B");
  en_em_update_r19      = env_opt_enabled("STARVEJIT_DST_OPT_EM_UPDATE_R19",    "STARVEJIT_NO_OPT62C");
  en_rm3_serialize_fast = env_opt_enabled("STARVEJIT_DST_OPT_RM3_SERIALIZE_FAST","STARVEJIT_NO_OPT62D");
  /* Round 20 (Opts 63A, 63B, 63C, 63D) */
  en_loadlua_v2         = env_opt_enabled("STARVEJIT_DST_OPT_LOADLUA_V2",       "STARVEJIT_NO_OPT63A");
  en_nv_lua_set_fast    = env_opt_enabled("STARVEJIT_DST_OPT_NV_LUA_SET_FAST",  "STARVEJIT_NO_OPT63B");
  en_direct_r20         = env_opt_enabled("STARVEJIT_DST_OPT_DIRECT_BRIDGE_R20","STARVEJIT_NO_OPT63C");
  en_rm3_ser_v2         = env_opt_enabled("STARVEJIT_DST_OPT_RM3_SER_V2",       "STARVEJIT_NO_OPT63D");
  /* Round 21 (Opts 64A, 64B, 64C, 64D) */
  en_phys_sleep_skip    = env_opt_enabled("STARVEJIT_DST_OPT_PHYS_SLEEP_SKIP",  "STARVEJIT_NO_OPT64A");
  en_multitag_fast      = env_opt_enabled("STARVEJIT_DST_OPT_MULTITAG_FAST",    "STARVEJIT_NO_OPT64B");
  en_direct_r21         = env_opt_enabled("STARVEJIT_DST_OPT_DIRECT_BRIDGE_R21","STARVEJIT_NO_OPT64C");
  en_nv_slab_32k        = env_opt_enabled("STARVEJIT_DST_OPT_NV_SLAB_32K",      "STARVEJIT_NO_OPT64D");
  /* Round 22 (Opts 65A, 65B, 65C, 65D) */
  en_anim_lookup_cache  = env_opt_enabled("STARVEJIT_DST_OPT_ANIM_LOOKUP_CACHE","STARVEJIT_NO_OPT65A");
  en_phys_setmask_fast  = env_opt_enabled("STARVEJIT_DST_OPT_PHYS_SETMASK_FAST","STARVEJIT_NO_OPT65B");
  en_findents_reg_fast  = env_opt_enabled("STARVEJIT_DST_OPT_FINDENTS_REG_FAST","STARVEJIT_NO_OPT65C");
  en_pf_isclear_fast    = env_opt_enabled("STARVEJIT_DST_OPT_PATHFINDER_ISCLEAR","STARVEJIT_NO_OPT65D");
  /* Round 23 (Opts 66A, 66B, 66C) */
  en_bt_aligned_slab    = env_opt_enabled("STARVEJIT_DST_OPT_BT_ALIGNED_SLAB",  "STARVEJIT_NO_OPT66A");
  en_luna_thunk_fast    = env_opt_enabled("STARVEJIT_DST_OPT_LUNA_THUNK_FAST",  "STARVEJIT_NO_OPT66B");
  en_ent_spawn_r23      = env_opt_enabled("STARVEJIT_DST_OPT_ENT_SPAWN_R23",    "STARVEJIT_NO_OPT66C");
  /* Round 24 (Opts 67A, 67B, 67C, 67D) */
  en_rm3_ser_v3         = env_opt_enabled("STARVEJIT_DST_OPT_RM3_SER_V3",       "STARVEJIT_NO_OPT67A");
  en_bt_step_fast       = env_opt_enabled("STARVEJIT_DST_OPT_BT_STEP_FAST",     "STARVEJIT_NO_OPT67B");
  en_luna_thunk_r24     = env_opt_enabled("STARVEJIT_DST_OPT_LUNA_THUNK_R24",   "STARVEJIT_NO_OPT67C");
  en_direct_r24         = env_opt_enabled("STARVEJIT_DST_OPT_DIRECT_BRIDGE_R24","STARVEJIT_NO_OPT67D");
  /* Round 25 (Opts 68A, 68B, 68C, 68D) */
  en_addcomp_v2         = env_opt_enabled("STARVEJIT_DST_OPT_ADDCOMP_V2",       "STARVEJIT_NO_OPT68A");
  en_addtag_v2          = env_opt_enabled("STARVEJIT_DST_OPT_ADDTAG_V2",        "STARVEJIT_NO_OPT68B");
  en_phys_setshape_fast = env_opt_enabled("STARVEJIT_DST_OPT_PHYS_SETSHAPE_FAST","STARVEJIT_NO_OPT68C");
  en_direct_r25         = env_opt_enabled("STARVEJIT_DST_OPT_DIRECT_BRIDGE_R25","STARVEJIT_NO_OPT68D");
  /* Round 26 (Opts 69A, 69B, 69C, 69D, 69E) */
  en_direct_r26         = env_opt_enabled("STARVEJIT_DST_OPT_DIRECT_BRIDGE_R26","STARVEJIT_NO_OPT69A");
  en_bt_integ_fast      = env_opt_enabled("STARVEJIT_DST_OPT_BT_INTEG_FAST",    "STARVEJIT_NO_OPT69B");
  en_empu_v6            = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_V6",          "STARVEJIT_NO_OPT69C");
  en_sleep_findents_r26 = env_opt_enabled("STARVEJIT_DST_OPT_SLEEP_FINDENTS_R26","STARVEJIT_NO_OPT69D");
  en_spawn_r26          = env_opt_enabled("STARVEJIT_DST_OPT_SPAWN_R26",        "STARVEJIT_NO_OPT69E");
  /* Round 27 (Opts 70A, 70B, 70C, 70D, 70E) */
  en_bt_phys_r27        = env_opt_enabled("STARVEJIT_DST_OPT_BT_PHYS_R27",      "STARVEJIT_NO_OPT70A");
  en_empu_v7            = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_V7",          "STARVEJIT_NO_OPT70B");
  en_nv_spawn_r27       = env_opt_enabled("STARVEJIT_DST_OPT_NV_SPAWN_R27",     "STARVEJIT_NO_OPT70C");
  en_luna_thunk_v2      = env_opt_enabled("STARVEJIT_DST_OPT_LUNA_THUNK_V2",    "STARVEJIT_NO_OPT70D");
  en_direct_r27         = env_opt_enabled("STARVEJIT_DST_OPT_DIRECT_BRIDGE_R27","STARVEJIT_NO_OPT70E");
  /* Round 28 (Opts 71A-71F) */
  en_r28_71a            = (env_opt_enabled("STARVEJIT_DST_OPT_SPAWN_DIRECT_R28", "STARVEJIT_NO_OPT71A") &&
                           env_int_default("STARVEJIT_DST_OPT_R28_71A", 1) != 0);
  en_empu_phase_a_r28   = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_PHASE_A_R28", "STARVEJIT_NO_OPT71B");
  en_bt_bulk_r28        = env_opt_enabled("STARVEJIT_DST_OPT_BT_BULK_R28",      "STARVEJIT_NO_OPT71C");
  en_nv_evstr_slab_r28  = env_opt_enabled("STARVEJIT_DST_OPT_NV_EVSTR_SLAB_R28","STARVEJIT_NO_OPT71D");
  en_rm3_full_r28       = env_opt_enabled("STARVEJIT_DST_OPT_RM3_FULL_R28",     "STARVEJIT_NO_OPT71E");
  en_misc_r28           = env_opt_enabled("STARVEJIT_DST_OPT_MISC_R28",         "STARVEJIT_NO_OPT71F");
  /* Round 29 (Opts 72A-72D) */
  en_bt_phys_r29        = env_opt_enabled("STARVEJIT_DST_OPT_BT_PHYS_R29",      "STARVEJIT_NO_OPT72A");
  en_empu_flush_r29     = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_FLUSH_R29",   "STARVEJIT_NO_OPT72B");
  en_spawnprefab_r29    = env_opt_enabled("STARVEJIT_DST_OPT_SPAWNPREFAB_R29",  "STARVEJIT_NO_OPT72C");
  en_setparent_defer_r29 = env_opt_enabled("STARVEJIT_DST_OPT_SETPARENT_DEFER_R29", "STARVEJIT_NO_OPT72D");
  /* Round 30 (Opts 73A-73E) */
  en_phys_mask_inplace_r30 = env_opt_enabled("STARVEJIT_DST_OPT_PHYS_MASK_INPLACE_R30", "STARVEJIT_NO_OPT73A");
  en_findents_v4_r30       = env_opt_enabled("STARVEJIT_DST_OPT_FINDENTS_V4_R30",       "STARVEJIT_NO_OPT73B");
  en_empu_emwu_r30         = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_EMWU_R30",         "STARVEJIT_NO_OPT73C");
  en_bt_barrier_r30        = env_opt_enabled("STARVEJIT_DST_OPT_BT_BARRIER_R30",        "STARVEJIT_NO_OPT73D");
  en_direct_r30            = env_opt_enabled("STARVEJIT_DST_OPT_DIRECT_R30",            "STARVEJIT_NO_OPT73E");
  /* Round 31 (Opts 74A, 74B, 74C, 74D, 74F) */
  en_emwu_preflush_r31     = env_opt_enabled("STARVEJIT_DST_OPT_EMWU_PREFLUSH_R31",     "STARVEJIT_NO_OPT74A");
  en_bt_sync_slab_r31      = env_opt_enabled("STARVEJIT_DST_OPT_BT_SYNC_SLAB_R31",      "STARVEJIT_NO_OPT74B");
  en_empu_pd_rm3_r31       = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_PD_RM3_R31",       "STARVEJIT_NO_OPT74C");
  en_findents_v5_r31       = env_opt_enabled("STARVEJIT_DST_OPT_FINDENTS_V5_R31",       "STARVEJIT_NO_OPT74D");
  en_empu_rm3_r31          = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_RM3_R31",          "STARVEJIT_NO_OPT74F");
  /* Round 33 (Opt 74E + Idle-Frame Pre-Fault Reserve Refill) */
  en_opt74e_r33            = env_opt_enabled("STARVEJIT_DST_OPT_OPT74E_R33",            "STARVEJIT_NO_OPT74E");
  en_prefault_idle_r33     = env_opt_enabled("STARVEJIT_DST_OPT_PREFAULT_IDLE_R33",     "STARVEJIT_NO_PREFAULT_IDLE");
  /* Round 34B (Opts 75A..D) */
  en_opt75a_r34            = env_opt_enabled("STARVEJIT_DST_OPT_OPT75A_R34",            "STARVEJIT_NO_OPT75A");
  en_opt75b_r34            = env_opt_enabled("STARVEJIT_DST_OPT_OPT75B_R34",            "STARVEJIT_NO_OPT75B");
  en_opt75c_r34            = env_opt_enabled("STARVEJIT_DST_OPT_OPT75C_R34",            "STARVEJIT_NO_OPT75C");
  en_opt75d_r34            = env_opt_enabled("STARVEJIT_DST_OPT_OPT75D_R34",            "STARVEJIT_NO_OPT75D");
  wake_budget         = env_int_default("STARVEJIT_DST_OPT_WAKE_BUDGET", SJ_WAKE_BUDGET_DEFAULT);
  /* Opt 42A: default 0 keeps stock DST m_numIterations = 4 (was 6). */
  bt_iters            = env_int_default("STARVEJIT_DST_OPT_BT_ITERS", 0);
  bt_mt_threads       = env_int_default("STARVEJIT_DST_OPT_BULLET_THREADS", 4);
  bt_mt_min_pairs     = env_int_default("STARVEJIT_DST_OPT_BULLET_MT_MIN_PAIRS",
                                        en_bullet_mt_v2 ? 64 : 192);
  bt_max_substeps     = env_int_default("STARVEJIT_DST_OPT_BT_MAX_SUBSTEPS",
                                        en_bullet_mt_v2 ? 1 : 0);
  wake_heavy_ms       = env_int_default("STARVEJIT_DST_OPT_WAKE_HEAVY_MS", SJ_WAKE_HEAVY_MS_DEFAULT);
  wake_drain_cap_ms   = env_int_default("STARVEJIT_DST_OPT_WAKE_DRAIN_CAP_MS", SJ_WAKE_DRAIN_CAP_MS_DEFAULT);

  g_opt_netvar_evfast = en_netvar_evfast;
  g_opt_netvar_evfast_sg = en_evfast_sg;
  g_opt_flush_fast = en_flush_fast;
  g_opt_addtag_fast = en_addtag_fast;
  g_opt_spawn_c_direct = en_spawn_c_direct;
  g_opt_empu_v2 = en_empu_v2;
  g_opt_emwu_fast = en_emwu_fast;
  g_opt_nv_direct_v2 = en_nv_direct_v2;
  g_opt_spawn_entity_v2 = en_spawn_entity_v2;
  g_opt_bullet_mt_v3 = en_bullet_mt_v3;
  g_opt_net_wall_fast = en_net_wall_fast;
  g_opt_empu_v3 = en_empu_v3;
  g_opt_anim_rgba_dedup = en_anim_rgba_dedup;
  g_opt_bullet_solver_mt = en_bullet_solver_mt;
  g_opt_emwu_v2 = en_emwu_v2;
  g_opt_empu_v4 = en_empu_v4;
  g_opt_bullet_v4 = en_bullet_v4;
  g_opt_find_ent_v2 = en_find_ent_v2;
  g_opt_bullet_v5 = en_bullet_v5;
  g_opt_empu_v5 = en_empu_v5;
  g_opt_direct_r17 = en_direct_r17;
  g_opt_loadlua_fast = en_loadlua_fast;
  g_opt_spawn_r18 = en_spawn_r18;
  g_opt_direct_r18 = en_direct_r18;
  g_opt_phys_empu_r18 = en_phys_empu_r18;
  g_opt_find_ent_v3 = en_find_ent_v3;
  g_opt_phys_wake_ro_v2 = en_phys_wake_ro_v2;
  g_opt_direct_r19 = en_direct_r19;
  g_opt_em_update_r19 = en_em_update_r19;
  g_opt_rm3_serialize_fast = en_rm3_serialize_fast;
  g_opt_loadlua_v2 = en_loadlua_v2;
  g_opt_nv_lua_set_fast = en_nv_lua_set_fast;
  g_opt_direct_r20 = en_direct_r20;
  g_opt_rm3_ser_v2 = en_rm3_ser_v2;
  g_opt_phys_sleep_skip = en_phys_sleep_skip;
  g_opt_multitag_fast = en_multitag_fast;
  g_opt_direct_r21 = en_direct_r21;
  g_opt_nv_slab_32k = en_nv_slab_32k;
  g_opt_anim_lookup_cache = en_anim_lookup_cache;
  g_opt_phys_setmask_fast = en_phys_setmask_fast;
  g_opt_findents_reg_fast = en_findents_reg_fast;
  g_opt_pf_isclear_fast = en_pf_isclear_fast;
  g_opt_bt_aligned_slab = en_bt_aligned_slab;
  g_opt_luna_thunk_fast = en_luna_thunk_fast;
  g_opt_ent_spawn_r23 = en_ent_spawn_r23;
  g_opt_rm3_ser_v3 = en_rm3_ser_v3;
  g_opt_bt_step_fast = en_bt_step_fast;
  g_opt_luna_thunk_r24 = en_luna_thunk_r24;
  g_opt_direct_r24 = en_direct_r24;
  g_opt_addcomp_v2 = en_addcomp_v2;
  g_opt_addtag_v2 = en_addtag_v2;
  g_opt_phys_setshape_fast = en_phys_setshape_fast;
  g_opt_direct_r25 = en_direct_r25;
  g_opt_direct_r26 = en_direct_r26;
  g_opt_bt_integ_fast = en_bt_integ_fast;
  g_opt_empu_v6 = en_empu_v6;
  g_opt_sleep_findents_r26 = en_sleep_findents_r26;
  g_opt_spawn_r26 = en_spawn_r26;
  g_opt_bt_phys_r27 = en_bt_phys_r27;
  g_opt_empu_v7 = en_empu_v7;
  g_opt_nv_spawn_r27 = en_nv_spawn_r27;
  g_opt_luna_thunk_v2 = en_luna_thunk_v2;
  g_opt_direct_r27 = en_direct_r27;
  g_opt_r28_71a = en_r28_71a;
  g_opt_empu_phase_a_r28 = en_empu_phase_a_r28;
  g_opt_bt_bulk_r28 = en_bt_bulk_r28;
  g_opt_nv_evstr_slab_r28 = en_nv_evstr_slab_r28;
  g_opt_rm3_full_r28 = en_rm3_full_r28;
  g_opt_misc_r28 = en_misc_r28;
  g_opt_bt_phys_r29 = en_bt_phys_r29;
  g_opt_empu_flush_r29 = en_empu_flush_r29;
  g_opt_spawnprefab_r29 = en_spawnprefab_r29;
  g_opt_setparent_defer_r29 = en_setparent_defer_r29;
  g_opt_phys_mask_inplace_r30 = en_phys_mask_inplace_r30;
  g_opt_findents_v4_r30 = en_findents_v4_r30;
  g_opt_empu_emwu_r30 = en_empu_emwu_r30;
  g_opt_bt_barrier_r30 = en_bt_barrier_r30;
  g_opt_direct_r30 = en_direct_r30;
  g_opt_emwu_preflush_r31 = en_emwu_preflush_r31;
  g_opt_bt_sync_slab_r31 = en_bt_sync_slab_r31;
  g_opt_empu_pd_rm3_r31 = en_empu_pd_rm3_r31;
  g_opt_findents_v5_r31 = en_findents_v5_r31;
  g_opt_empu_rm3_r31 = en_empu_rm3_r31;
  g_opt_opt74e_r33 = en_opt74e_r33;
  g_opt_prefault_idle_r33 = en_prefault_idle_r33;
  g_opt_opt75a_r34 = en_opt75a_r34;
  g_opt_opt75b_r34 = en_opt75b_r34;
  g_opt_opt75c_r34 = en_opt75c_r34;
  g_opt_opt75d_r34 = en_opt75d_r34;
  g_opt_profile_cpp = (env_int_default("STARVEJIT_DST_OPT_PROFILE_CPP", 0) != 0) ? 1 : 0;
  g_direct_bridge_r8_on = en_direct_r8;
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
  g_direct_bridge_r9_on = (en_netvar_slab_db || en_anim_tag_addcomp ||
                           en_postspawn_fast) ? 1 : 0;
#endif

  if (en_qt)               ok_qt               = install_opt_quadtree();
  if (en_mat4)             ok_mat4             = install_opt_mat4();
  if (en_contact)          ok_contact          = install_opt_contact();
  if (en_pu)               ok_pu               = install_opt_postupdate();
  if (en_empu_headless)    ok_empu_headless    = install_opt_empu_headless(ok_pu);
  if (en_bullet)           ok_bullet           = install_opt_bullet(&ok_bullet_def);
  if (en_sh)               ok_sh               = install_opt_spatialhash();
  if (en_guid)             ok_guid             = install_opt_guid();
  if (en_vismask)
    ok_vismask = install_opt_vismask();
  if (en_autoconstruct)    ok_autoconstruct    = install_opt_autoconstruct();
  if (en_netvar)           ok_netvar           = install_opt_netvar();
  g_opt_netvar_on = ok_netvar;
  if (en_tilechunk)        ok_tilechunk        = install_opt_tilechunk();
  if (en_anim)             ok_anim             = install_opt_anim();
  if (en_fixed_pace)       ok_fixed_pace       = install_opt_fixed_update();
  if (en_ref_int)          ok_ref_int          = install_opt_ref_internal();
  if (en_awake)            ok_awake            = install_opt_awake_index();
  if (en_flush_fast)       ok_flush_fast       = install_opt_flush_fast();
  if (en_empu_v2 || en_empu_v3) ok_rm3_deref = install_opt_rm3_deref();
  if (en_find_ent)         ok_find_ent         = install_opt_find_entities();
  if (en_find_ent_v2)      ok_find_ent_v2      = install_opt_find_entities_v2();
  if (en_checksleepers)    ok_checksleepers    = install_opt_checksleepers();
  if (en_phys_defer)       ok_phys_defer       = install_opt_phys_defer();
  if (en_bullet_v5)        ok_bullet_v5        = install_opt_bullet_v5();
  if (en_phys_wake_skip)   ok_phys_wake_skip   = install_opt_phys_wake_skip();
  if (en_wake_pace)        ok_wake_pace        = install_opt_wake_pace(wake_budget);
  if (en_bullet_narrow)    ok_bullet_narrow    = install_opt_bullet_narrow();
  if (en_bullet_mt)        ok_bullet_mt        = install_opt_bullet_mt(ok_bullet_narrow, bt_mt_threads, bt_mt_min_pairs);
  if (en_bullet_mt_v2)     ok_bt_subcap        = install_opt_bullet_substep_cap(bt_max_substeps);
  if (en_transform_mat)    ok_transform_mat    = install_opt_transform_mat();
  if (en_tag_bs)           ok_tag_bs           = install_opt_tag_bitstream();
  if (en_comp_res)         ok_comp_res         = install_opt_comp_reserve();
  if (en_netvar_pool)      ok_netvar_pool      = install_opt_netvar_pool();
  if (en_netvar_slab_db)   ok_netvar_slab_db   = install_opt_netvar_slab_db(ok_netvar);
  if (en_event_wake_skip)  ok_event_wake_skip  = install_opt_event_wake_skip();
  if (en_spawn_bullet)     ok_spawn_bullet     = install_opt_spawn_bullet(ok_bullet_narrow, bt_iters);
  if (en_cnode_idx)        ok_cnode_idx        = install_opt_cnode_index();
  if (en_netid_mgr)        ok_netid_mgr        = install_opt_netid_mgr();
  if (en_fast_scenenode)   ok_fast_scenenode   = install_opt_fast_scenenode();
  if (en_wake_heavy_defer) ok_wake_heavy_defer = install_opt_wake_heavy_defer(ok_wake_pace, wake_heavy_ms, wake_drain_cap_ms);
  if (en_fast_addnet)      ok_fast_addnet      = install_opt_fast_addnet(ok_vismask, ok_netvar);
  if (en_anim_tag_addcomp) ok_anim_tag_addcomp = install_opt_anim_tag_addcomp();
  if (en_fast_spawn_sim)   ok_fast_spawn_sim   = install_opt_fast_spawn_sim();
  if (en_spawn_entity_v2)  ok_spawn_entity_v2  = install_opt_spawn_entity_v2();
  if (en_postspawn_fast)
    ok_postspawn = install_opt_postspawn(ok_fast_spawn_sim);
  if (en_loadlua_fast)     ok_loadlua_fast     = install_opt_loadlua_fast();
  if (en_direct_r19)       ok_sim_get_light    = install_opt_sim_get_light_fast();
  if (en_em_update_r19)    ok_em_update_r19    = install_opt_em_update_r19();
  if (en_rm3_serialize_fast) ok_rm3_ser_fast   = install_opt_rm3_serialize_fast();
  if (en_multitag_fast)      ok_multitag_fast  = install_opt_multitag_fast();
  if (en_anim_lookup_cache)  ok_anim_lookup_cache = install_opt_anim_lookup_cache();
  if (en_phys_setmask_fast)  ok_phys_setmask   = install_opt_phys_setmask_fast();
  if (en_findents_reg_fast)  ok_findents_reg   = install_opt_findents_reg_fast();
  if (en_pf_isclear_fast)    ok_pf_isclear     = install_opt_pf_isclear_fast();
  if (en_bt_aligned_slab)    ok_bt_aligned_slab = install_opt_bt_aligned_slab();
  if (en_bt_step_fast)       ok_bt_step_fast    = install_opt_bt_step_fast();
  if (en_phys_setshape_fast) ok_phys_setshape   = install_opt_phys_setshape_fast();
  if (en_bt_integ_fast)      ok_bt_integ_fast   = install_opt_bt_integ_fast();
  if (en_bt_phys_r27)        ok_bt_phys_r27     = install_opt_bt_phys_r27();
  if (en_empu_v6)            ok_empu_v6         = install_opt_empu_v6(ok_flush_fast);
  g_opt_empu_v6_phase_b_ok = ((ok_empu_v6 & 1) != 0) ? 1 : 0;
  if (en_empu_v7)            ok_empu_v7         = install_opt_empu_v7();
  if (en_empu_phase_a_r28)   ok_empu_phase_a_r28 = install_opt_empu_phase_a_r28();
  if (en_empu_flush_r29)     ok_empu_flush_r29   = install_opt_empu_flush_r29();
  if (en_phys_mask_inplace_r30) ok_phys_mask_inplace_r30 = install_opt_phys_mask_inplace_r30();
  if (en_direct_r30)         ok_direct_hooks_r30 = install_opt_direct_hooks_r30();
  if (en_empu_pd_rm3_r31)    ok_empu_pd_rm3_r31  = install_opt_empu_pd_rm3_r31();
  if (en_findents_v5_r31)    ok_findents_v5_r31  = install_opt_findents_v5_r31();
  if (en_empu_rm3_r31)       ok_empu_rm3_r31     = install_opt_empu_rm3_r31();
  if (en_prefault_idle_r33)  ok_prefault_idle_r33 = ensure_sim_update_clock_hooked();
  if (en_opt75a_r34)         ok_opt75a_r34      = install_opt_75a_r34();
  if (en_opt75c_r34)         ok_opt75c_r34      = install_opt_75c_r34();
  if (en_opt75d_r34)         ok_opt75d2_r34     = install_opt_75d2_r34();
  if (en_sleep_findents_r26) ok_setparent_noop  = install_opt_setparent_noop_skip();
  if (en_spawn_r26)          ok_spawn_r26       = install_opt_spawn_r26();
  if (en_luna_thunk_fast)    ok_luna_thunk      = install_opt_luna_thunk_fast();
  if (en_ent_spawn_r23)      ok_ent_setparent  = install_opt_ent_setparent_fast();
  if (en_direct && en_direct_r8) ok_anim_col   = install_opt_anim_colour_fast();
  if (en_direct)           ok_direct           = verify_opt_direct_bridge(en_direct_r8,
                                                     (en_netvar_slab_db || en_anim_tag_addcomp ||
                                                      en_postspawn_fast) ? 1 : 0);
  g_direct_bridge_ready = (ok_direct > 0) ? 1 : 0;
  g_direct_bridge_count = ok_direct;
  if (g_opt_profile_cpp)
    (void)install_opt_profile_cpp();

  /* Seal trampoline island as strictly RX (W^X). */
  mprotect(g_opt_tramp, g_opt_tramp_cap, PROT_READ | PROT_EXEC);

  summary[0] = '\0';
#define APPEND_OPT(cond, label) do { \
    if ((cond) && pos + 32 < sizeof(summary)) { \
      pos += (size_t)snprintf(summary + pos, sizeof(summary) - pos, \
                              "%s%s", pos ? " " : "", (label)); \
    } \
  } while (0)

  APPEND_OPT(ok_qt, "quadtree");
  APPEND_OPT(ok_mat4, "mat4-sse2");
  APPEND_OPT(ok_contact, "contact-flag");
  APPEND_OPT(ok_pu, "postupdate");
  APPEND_OPT(ok_empu_headless, "empu-headless");
  APPEND_OPT(ok_bullet && ok_bullet_def, "bullet+defer");
  APPEND_OPT(ok_bullet && !ok_bullet_def, "bullet");
  APPEND_OPT(ok_sh, "spatialhash");
  APPEND_OPT(ok_guid, "guid-interp");
  APPEND_OPT(ok_vismask, "vismask-lazy");
  APPEND_OPT(ok_autoconstruct, "autoconstruct-fast");
  APPEND_OPT(ok_netvar && en_netvar_evfast && en_evfast_sg, "netvar-evfast+sg");
  APPEND_OPT(ok_netvar && en_netvar_evfast && !en_evfast_sg, "netvar-evfast");
  APPEND_OPT(ok_netvar && !en_netvar_evfast, "netvar-bitset");
  APPEND_OPT(ok_tilechunk, "tilechunk");
  APPEND_OPT(ok_anim, "anim-noop");
  APPEND_OPT(ok_fixed_pace, "fixedupd-pace");
  APPEND_OPT(ok_ref_int, "rm3-ref-o1");
  APPEND_OPT(ok_awake, "awake-o1");
  APPEND_OPT(ok_flush_fast, "flush-fast");
  APPEND_OPT(en_empu_v2 && ok_rm3_deref, "empu-v2+rm3-deref");
  APPEND_OPT(en_empu_v2 && !ok_rm3_deref, "empu-v2");
  APPEND_OPT(en_emwu_fast && ok_netvar, "emwu-fast");
  APPEND_OPT(en_nv_direct_v2 && ok_netvar_slab_db, "nv-direct-v2");
  APPEND_OPT(ok_spawn_entity_v2, "spawn-ent-v2");
  APPEND_OPT(en_bullet_mt_v3 && (ok_bullet_mt & 4), "bullet-mt-v3");
  APPEND_OPT(en_net_wall_fast && ok_netvar, "net-wall-fast");
  APPEND_OPT(en_empu_v3 && ok_flush_fast && g_rm3_bcast_hooked, "empu-v3+rm3-bcast");
  APPEND_OPT(en_empu_v3 && ok_flush_fast && !g_rm3_bcast_hooked, "empu-v3");
  APPEND_OPT(en_anim_rgba_dedup && ok_anim_col, "anim-rgba-dedup");
  APPEND_OPT(en_bullet_solver_mt && (ok_bullet_mt & 8), "bullet-solver-mt");
  APPEND_OPT(en_emwu_v2 && ok_netvar, "emwu-v2");
  APPEND_OPT(en_empu_v4 && ok_flush_fast, "empu-v4");
  APPEND_OPT(en_bullet_v4 && ok_bullet, "bullet-v4");
  APPEND_OPT(ok_find_ent_v2, "findent-v2");
  APPEND_OPT(ok_bullet_v5, "bullet-v5");
  APPEND_OPT(en_empu_v5 && (ok_sh || ok_flush_fast), "empu-v5");
  APPEND_OPT(en_direct_r17 && ok_direct > 0, "direct-r17");
  APPEND_OPT(ok_loadlua_fast != 0, "loadlua-fast");
  APPEND_OPT(en_spawn_r18 && (ok_netvar_slab_db || ok_anim_tag_addcomp), "spawn-r18");
  APPEND_OPT(en_direct_r18 && ok_direct > 0, "direct-r18");
  APPEND_OPT(en_phys_empu_r18 && (ok_bullet_v5 || ok_sh), "phys-empu-r18");
  APPEND_OPT(en_find_ent_v3 && ok_find_ent_v2, "findent-v3");
  APPEND_OPT(en_phys_wake_ro_v2 && ok_phys_wake_skip, "phys-wake-ro-v2");
  APPEND_OPT(en_direct_r19 && (ok_direct > 0 || ok_sim_get_light), "direct-r19");
  APPEND_OPT(ok_em_update_r19 != 0, "em-update-r19");
  APPEND_OPT(ok_rm3_ser_fast != 0, "rm3-ser-fast");
  APPEND_OPT((ok_loadlua_fast & 16) != 0, "loadlua-v2");
  APPEND_OPT(en_nv_lua_set_fast && ok_netvar, "nv-lua-set-fast");
  APPEND_OPT(en_direct_r20 && ok_direct > 0, "direct-r20");
  APPEND_OPT((ok_rm3_ser_fast & 2) != 0, "rm3-ser-v2");
  APPEND_OPT(ok_direct > 0, "phys-leaf-guard");
  APPEND_OPT(en_phys_sleep_skip && ok_phys_defer, "phys-sleep-skip-v2");
  APPEND_OPT(ok_multitag_fast == 3, "ent-multitag-fast");
  APPEND_OPT(en_direct_r21 && ok_direct > 0, "direct-r21");
  APPEND_OPT(en_nv_slab_32k && ok_netvar_slab_db, "nv-slab-32k");
  APPEND_OPT(ok_anim_lookup_cache == 3, "anim-lookup-cache");
  APPEND_OPT(ok_phys_setmask != 0, "phys-setmask-fast");
  APPEND_OPT(ok_findents_reg != 0, "findents-reg-fast");
  APPEND_OPT(ok_pf_isclear != 0, "pf-isclear-fast");
  APPEND_OPT(ok_bt_aligned_slab != 0, "bt-aligned-slab");
  if (ok_luna_thunk > 0 && pos + 32 < sizeof(summary)) {
    pos += (size_t)snprintf(summary + pos, sizeof(summary) - pos,
                            "%sluna-thunk=%d", pos ? " " : "",
                            ok_luna_thunk);
  }
  APPEND_OPT(ok_ent_setparent != 0, "ent-spawn-r23");
  APPEND_OPT((ok_rm3_ser_fast & 4) != 0, "rm3-ser-v3");
  APPEND_OPT(ok_bt_step_fast == 15, "bullet-step-fast");
  APPEND_OPT(en_direct_r24 && ok_direct > 0, "direct-r24");
  APPEND_OPT(en_addcomp_v2 && ok_fast_addnet, "addcomp-v2");
  APPEND_OPT(en_addtag_v2 && en_addtag_fast && ok_direct > 0, "addtag-v2");
  APPEND_OPT(ok_phys_setshape == 3, "phys-setshape-fast");
  APPEND_OPT(en_direct_r25 && ok_direct > 0, "direct-r25");
  APPEND_OPT(en_direct_r26 && ok_direct > 0, "direct-r26");
  APPEND_OPT(ok_bt_integ_fast == 7, "bt-integ-fast");
  APPEND_OPT(ok_empu_v6 == 3, "empu-v6");
  APPEND_OPT(en_sleep_findents_r26 && ok_setparent_noop == 3, "sleep-findents-r26");
  APPEND_OPT(ok_spawn_r26 == 7, "spawn-r26");
  APPEND_OPT(ok_bt_phys_r27 == 7, "bt-phys-r27");
  APPEND_OPT(ok_empu_v7 == 3, "empu-v7");
  APPEND_OPT(en_nv_spawn_r27 && ok_netvar, "nv-spawn-r27");
  APPEND_OPT(en_luna_thunk_v2 && ok_luna_thunk > 0, "luna-thunk-v2");
  APPEND_OPT(en_direct_r27 && ok_direct > 0, "direct-r27");
  APPEND_OPT(en_r28_71a && g_direct_bridge_r28_71a_ok != 0, "spawn-direct-r28");
  APPEND_OPT(ok_empu_phase_a_r28 == 3, "empu-phase-a-r28");
  APPEND_OPT(en_bt_bulk_r28 && ok_phys_defer && ok_bullet_mt != 0, "bt-bulk-r28");
  APPEND_OPT(g_slab_nv_evstr_active != 0, "nv-evstr-slab-r28");
  APPEND_OPT((ok_rm3_ser_fast & 24) == 24, "rm3-full-r28");
  APPEND_OPT(en_misc_r28 && g_direct_bridge_r28_ok != 0, "misc-r28");
  APPEND_OPT(en_bt_phys_r29 && ok_bullet_mt != 0, "bt-phys-r29");
  APPEND_OPT(ok_empu_flush_r29 != 0, "empu-flush-r29");
  APPEND_OPT(en_spawnprefab_r29 && ok_luna_thunk > 0, "spawnprefab-r29");
  APPEND_OPT(en_setparent_defer_r29 && (ok_bullet_mt != 0 || g_direct_bridge_r28_71a_ok != 0), "setparent-defer-r29");
  APPEND_OPT(ok_phys_mask_inplace_r30 == 7, "phys-mask-inplace-r30");
  APPEND_OPT(en_findents_v4_r30 && ok_find_ent_v2, "findents-v4-r30");
  APPEND_OPT(en_empu_emwu_r30 && (ok_empu_phase_a_r28 || ok_flush_fast || ok_netvar), "empu-emwu-r30");
  APPEND_OPT(en_bt_barrier_r30 && ok_bullet_mt != 0, "bt-barrier-r30");
  APPEND_OPT(en_direct_r30 && (g_direct_bridge_r30_ok != 0 || ok_direct_hooks_r30 == 7), "direct-r30");
  APPEND_OPT(en_emwu_preflush_r31 && ok_netvar, "emwu-preflush-r31");
  APPEND_OPT(en_bt_sync_slab_r31 && (ok_bt_aligned_slab != 0 || ok_bullet_mt != 0 || ok_bt_phys_r27 != 0), "bt-sync-slab-r31");
  APPEND_OPT(ok_empu_pd_rm3_r31 != 0 && (ok_flush_fast || ok_empu_v7), "empu-pd-rm3-r31");
  APPEND_OPT(ok_findents_v5_r31 != 0 && (ok_find_ent_v2 || ok_luna_thunk > 0), "findents-v5-r31");
  APPEND_OPT(en_empu_rm3_r31 && (ok_empu_rm3_r31 != 0 || ok_sh), "empu-rm3-r31");
  APPEND_OPT(en_opt74e_r33 && (g_direct_bridge_r33_ok != 0 || g_direct_bridge_r28_71a_ok != 0), "opt74e-r33");
  APPEND_OPT(en_prefault_idle_r33 && ok_prefault_idle_r33 != 0, "prefault-idle-r33");
  APPEND_OPT(en_opt75a_r34 && ok_opt75a_r34 == 3, "opt75a-r34");
  APPEND_OPT(en_opt75b_r34 && (ok_findents_v5_r31 != 0 || ok_pu != 0), "opt75b-r34");
  APPEND_OPT(en_opt75c_r34 && ok_opt75c_r34 != 0, "opt75c-r34");
  APPEND_OPT(en_opt75d_r34 && (g_direct_bridge_r34_ok != 0 || ok_opt75d2_r34 == 3), "opt75d-r34");
  APPEND_OPT(g_opt_profile_cpp, "profile-cpp");
  APPEND_OPT(ok_find_ent, "findent-gather");
  APPEND_OPT(ok_checksleepers, "checksleepers-fast");
  APPEND_OPT(ok_phys_defer, "phys-defer");
  APPEND_OPT(ok_phys_wake_skip, "phys-wakeskip");
  APPEND_OPT(ok_wake_pace, "wake-pace");
  APPEND_OPT(ok_bullet_narrow, "bullet-narrow");
  if (ok_bullet_mt && pos + 32 < sizeof(summary)) {
    pos += (size_t)snprintf(summary + pos, sizeof(summary) - pos,
                            "%sbullet-mt=%d", pos ? " " : "",
                            sj_bt_pool_num_threads(g_bt_mt_pool));
  }
  if (ok_bt_subcap && pos + 32 < sizeof(summary)) {
    pos += (size_t)snprintf(summary + pos, sizeof(summary) - pos,
                            "%sbt-subcap=%d", pos ? " " : "",
                            g_opt_bt_max_substeps);
  }
  APPEND_OPT(en_addtag_fast && ok_direct > 0, "addtag-fast");
  APPEND_OPT(en_spawn_c_direct && ok_direct > 0, "spawn-c-direct");
  APPEND_OPT(ok_transform_mat, "transform-trs");
  APPEND_OPT(ok_tag_bs, "tag+bitstream");
  APPEND_OPT(ok_comp_res, "comp-res8");
  APPEND_OPT(ok_netvar_pool, "netvar-fast");
  APPEND_OPT(ok_netvar_slab_db, "netvar-slab-db");
  APPEND_OPT(ok_event_wake_skip, "evwake-skip");
  APPEND_OPT(ok_spawn_bullet, "spawn-bullet");
  APPEND_OPT(ok_cnode_idx, "cnode-o1");
  APPEND_OPT(ok_netid_mgr, "netid-o1");
  APPEND_OPT(ok_fast_scenenode, "scenenode-fast");
  APPEND_OPT(ok_wake_heavy_defer, "wake-heavy-defer");
  APPEND_OPT(ok_fast_addnet, "addnet-fast");
  APPEND_OPT(ok_anim_tag_addcomp, "anim-tag-addcomp");
  APPEND_OPT(ok_fast_spawn_sim, "spawn-sim-fast");
  APPEND_OPT(ok_postspawn, "postspawn-fast");
  APPEND_OPT(ok_anim_col, "anim-col-fast");
  if (pos + 32 < sizeof(summary)) {
    pos += (size_t)snprintf(summary + pos, sizeof(summary) - pos,
                            "%sdirect-bridge=%d", pos ? " " : "",
                            ok_direct);
  }
#undef APPEND_OPT

  snprintf(g_opt_summary, sizeof(g_opt_summary), "%s", pos ? summary : "none");
  fprintf(stderr, "[StarveJIT] Engine opts (Linux Server 765779): %s\n", g_opt_summary);
}
