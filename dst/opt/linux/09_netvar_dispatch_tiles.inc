#if defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
/* Opt 52: Zero-copy event-name pointer collection (avoids 96B strcpy during
   collect + sort; only copied to stack if an event actually fires!). */
static int sj_ev_collect_nv_ptr(uint8_t *nv, const char *ev_ptrs[32],
                                uint32_t ev_lens[32], size_t *io_ev_count)
{
  uint64_t slen;
  const char *sptr;
  size_t k, cnt = *io_ev_count;
  if (!nv || !(nv[0x08] & 0x01u))
    return 1;
  slen = *(const uint64_t *)(nv + 0x18);
  if (slen == 0)
    return 1;
  if (slen >= 96u)
    return 0; /* overflow -> safe fallback */
  sptr = *(const char *const *)(nv + 0x10);
  for (k = 0; k < cnt; k++) {
    if (ev_lens[k] == (uint32_t)slen &&
        (ev_ptrs[k] == sptr || memcmp(ev_ptrs[k], sptr, (size_t)slen) == 0))
      return 1;
  }
  if (cnt >= 32u)
    return 0; /* overflow -> safe fallback */
  ev_ptrs[cnt] = sptr;
  ev_lens[cnt] = (uint32_t)slen;
  *io_ev_count = cnt + 1u;
  return 1;
}
#endif

static int sj_ev_collect_nv_name(uint8_t *nv, char ev_names[32][96],
                                 size_t *io_ev_count)
{
  uint64_t slen;
  const char *sptr;
  size_t k, cnt = *io_ev_count;
  if (!nv || !(nv[0x08] & 0x01u))
    return 1;
  slen = *(const uint64_t *)(nv + 0x18);
  if (slen == 0)
    return 1;
  if (slen >= 96u)
    return 0; /* overflow */
  sptr = *(const char *const *)(nv + 0x10);
  for (k = 0; k < cnt; k++) {
    if (strcmp(ev_names[k], sptr) == 0)
      return 1;
  }
  if (cnt >= 32u)
    return 0; /* overflow */
  memcpy(ev_names[cnt], sptr, (size_t)slen + 1u);
  *io_ev_count = cnt + 1u;
  return 1;
}

/* Opt 56: Only run the ev_count==0 early Lua probe before collecting dirty
   event pointers when we would otherwise walk a large RB-tree (>16 nodes).
   When use_incremental or use_mask is active, collecting 1-4 dirty pointers
   takes ~15ns whereas the early probe does ~22 Lua hash lookups and returns 0
   on ~100% of creatures/buildings (cutting filter calls in half on F#35!). */
SJ_OPT_API int sj_emwu_should_early_probe(int use_incremental, int use_mask,
                                          uint64_t node_count,
                                          int net_wall_fast)
{
  if (!net_wall_fast)
    return 1;
  if (use_incremental || use_mask)
    return 0;
  return (node_count > 16u) ? 1 : 0;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
static void         **g_ut_dirty_nv_beg = NULL;
static void         **g_ut_dirty_nv_end = NULL;
static uint8_t       *g_ut_nm_ptr = NULL;
static sim_push_ev_fn g_ut_sim_push_ev = NULL;
static void (*g_ut_bs_write_bits)(void *, const void *, uint32_t, uint8_t) = NULL;
#endif

#if defined(STARVEJIT_HAS_R12_TABLE_HELPERS) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
__attribute__((noinline))
static void sj_ent_fire_dirty_events_cold(void *sim, uint32_t guid,
                                          SjEvBatchCtx *batch,
                                          const char *const *ev_ptrs,
                                          const uint32_t *ev_lens,
                                          const uint8_t *skip_mask,
                                          size_t zc_count)
{
#ifdef STARVEJIT_OPT_UNIT_TEST
  sim_push_ev_fn push_ev = g_ut_sim_push_ev
      ? g_ut_sim_push_ev
      : (sim_push_ev_fn)(g_opt_pie + DST_OFF_SIM_PUSH_EVENT);
#else
  sim_push_ev_fn push_ev = (sim_push_ev_fn)(g_opt_pie + DST_OFF_SIM_PUSH_EVENT);
#endif
  char ev_names[32][96];
  size_t i, fi = 0;

  /* Copy surviving event strings to stack BEFORE invoking Lua PushEvent
     so entity destruction inside listener 0 cannot dangle ev_ptrs[1..]. */
  for (i = 0; i < zc_count; i++) {
    if (!skip_mask[i]) {
      memcpy(ev_names[fi], ev_ptrs[i], (size_t)ev_lens[i] + 1u);
      fi++;
    }
  }
  sj_ev_batch_release(batch);
  if (__builtin_expect(g_opt_profile_cpp, 0)) {
    uint64_t t0 = sj_prof_now_ns();
    g_prof_emwu.n_to_fire_ents++;
    g_prof_emwu.n_push_ev += (uint32_t)fi;
    for (i = 0; i < fi; i++)
      push_ev(sim, ev_names[i], guid);
    g_prof_emwu.ns_fire += sj_prof_now_ns() - t0;
    return;
  }
  for (i = 0; i < fi; i++)
    push_ev(sim, ev_names[i], guid);
}
#endif

static void sj_ent_push_dirty_events_impl(void *ent, SjEntNetCache *c_hint,
                                          SjEvBatchCtx *batch)
{
  uint8_t *e = (uint8_t *)ent;
  SjEntNetCache *c = c_hint ? c_hint : sj_ent_cache_get(e, 0);
  uint64_t node_count;
  void *sim;
  uint32_t guid;
#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
  int has_any_override = -1;
  int inst_idx = 0;
  int saved_inst_top = -1;
#endif
  int use_incremental = 0;
  int use_mask = 0;
  char ev_names[32][96];
  size_t ev_count = 0;
  int overflow = 0;

  if (c) c->in_wall_queue = 0;

  node_count = *(const uint64_t *)(e + 0x1a0);
  if (node_count == 0)
    return;

  if (g_opt_netvar_evfast) {
    /* Fast O(1) zero-work skip when no NetVar on this entity was ever dirtied. */
    if (!c && ((e[0x1a9] | e[0x1a8]) & 0x02u) == 0)
      return;

    if (c && !c->ev_dirty_overflow) {
      if (!c->layout_dirty && !c->has_unknown_dirty &&
          c->count == (uint16_t)node_count && c->vars) {
        uint32_t w, nw = c->mask_words;
        uint64_t any_ev = 0;
        if (nw > SJ_NV_MASK_WORDS) nw = SJ_NV_MASK_WORDS;
        for (w = 0; w < nw; w++)
          any_ev |= c->event_mask[w];
        if (any_ev == 0 && c->ev_dirty_cnt == 0)
          return;
        use_mask = 1;
      } else if (c->ev_dirty_cnt == 0) {
        /* layout_dirty or has_unknown_dirty, but ZERO dirty-event netvars! */
        return;
      } else if (c->ev_dirty_list != NULL) {
        use_incremental = 1;
      }
    }
  } else {
    /* Legacy Opt 10 path (when STARVEJIT_DST_OPT_NETVAR_EVFAST=0). */
    if (!c && node_count <= SJ_NV_MAX_VARS)
      c = sj_ent_cache_get(e, 1);
    if (!c || node_count > SJ_NV_MAX_VARS) {
      sj_ev_batch_release(batch);
      g_orig_ent_push_dirty_ev(ent);
      return;
    }
    if (c->layout_dirty || c->has_unknown_dirty ||
        c->count != (uint16_t)node_count) {
      if (!sj_ent_cache_rebuild(e, c)) {
        sj_ev_batch_release(batch);
        g_orig_ent_push_dirty_ev(ent);
        return;
      }
    }
    use_mask = 1;
  }

  sim = *(void **)(e + 0xc8);
  guid = *(const uint32_t *)(e + 0x08);

#if defined(STARVEJIT_HAS_R12_TABLE_HELPERS) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
  /* Opt 52 + Opt 56: Single-probe zero-stack GCtab* dirty-event filter +
     fast 1-event inline path + zero-copy collection + cold fire helper. */
  if (g_opt_emwu_fast) {
    const char *ev_ptrs[32];
    uint32_t ev_lens[32];
    size_t zc_count = 0;
    int zc_overflow = 0;

    if (g_opt_netvar_evfast && g_opt_event_wake_skip && sim &&
        sj_emwu_should_early_probe(use_incremental, use_mask, node_count,
                                   g_opt_net_wall_fast) &&
        sj_ev_batch_ensure(batch, sim)) {
      uint64_t pt0 = __builtin_expect(g_opt_profile_cpp, 0) ? sj_prof_now_ns() : 0;
      int early_rc = starvejit_filter_dirty_events_ex(
          batch->L, batch->ents_idx, guid,
          g_opt_netvar_evfast_sg ? batch->sg_brain_ok : 0,
          g_ev_stock_sg_mt, g_ev_stock_sg_islist_fn, g_ev_stock_brain_push_fn,
          batch->brain_mt_cache, batch->brain_mt_state,
          SJ_EV_BRAIN_MT_CACHE_MASK, NULL, NULL, 0, NULL, g_ev_stock_es_mt);
      if (__builtin_expect(pt0 != 0, 0))
        g_prof_emwu.ns_filter += sj_prof_now_ns() - pt0;
      if (early_rc == 1) {
        if (__builtin_expect(g_opt_profile_cpp, 0))
          g_prof_emwu.n_early_skip++;
        sj_ent_clear_all_event_bits_direct(e, c, node_count);
        return;
      }
    }

    {
      uint64_t col_t0 = __builtin_expect(g_opt_profile_cpp, 0) ? sj_prof_now_ns() : 0;
    if (use_incremental) {
      if (g_opt_net_wall_fast && c->ev_dirty_cnt == 1u) {
        if (__builtin_expect(g_opt_profile_cpp, 0)) g_prof_emwu.n_inc1++;
        /* Ultra-fast 1-event path (>90% of spawned entities: actioncomponentsdirty). */
        uint8_t *nv = c->ev_dirty_list[0];
        if (nv && (nv[0x08] & 0x01u)) {
          uint64_t slen = *(const uint64_t *)(nv + 0x18);
          if (slen > 0) {
            if (slen >= 96u) {
              sj_ent_cache_clear_ev_dirty(c);
              memset(c->event_mask, 0, sizeof(c->event_mask));
              sj_ev_batch_release(batch);
              g_orig_ent_push_dirty_ev(ent);
              return;
            }
            ev_ptrs[0] = *(const char *const *)(nv + 0x10);
            ev_lens[0] = (uint32_t)slen;
            zc_count = 1u;
          }
          nv[0x08] &= (uint8_t)~0x01u;
        }
        sj_ent_cache_clear_ev_dirty(c);
      } else {
        if (__builtin_expect(g_opt_profile_cpp, 0)) g_prof_emwu.n_incN++;
        uint8_t i;
        for (i = 0; i < c->ev_dirty_cnt; i++) {
          if (!sj_ev_collect_nv_ptr(c->ev_dirty_list[i], ev_ptrs, ev_lens, &zc_count)) {
            zc_overflow = 1;
            break;
          }
        }
        if (zc_overflow) {
          sj_ent_cache_clear_ev_dirty(c);
          memset(c->event_mask, 0, sizeof(c->event_mask));
          sj_ev_batch_release(batch);
          g_orig_ent_push_dirty_ev(ent);
          return;
        }
        {
          uint8_t *snap[SJ_NV_EV_DIRTY_MAX];
          uint8_t cnt = c->ev_dirty_cnt;
          memcpy(snap, c->ev_dirty_list, (size_t)cnt * sizeof(uint8_t *));
          sj_ent_cache_clear_ev_dirty(c);
          for (i = 0; i < cnt; i++) {
            if (snap[i]) snap[i][0x08] &= (uint8_t)~0x01u;
          }
        }
      }
    } else if (use_mask) {
      if (__builtin_expect(g_opt_profile_cpp, 0)) g_prof_emwu.n_mask++;
      uint32_t w, nw = c->mask_words;
      if (nw > SJ_NV_MASK_WORDS) nw = SJ_NV_MASK_WORDS;
      for (w = 0; w < nw && !zc_overflow; w++) {
        uint64_t bits = c->event_mask[w];
        while (bits != 0) {
          uint32_t b = (uint32_t)__builtin_ctzll(bits);
          bits &= bits - 1;
          if (!sj_ev_collect_nv_ptr(c->vars[(w << 6) + b], ev_ptrs, ev_lens, &zc_count)) {
            zc_overflow = 1;
            break;
          }
        }
      }
      if (!zc_overflow && c->ev_dirty_cnt > 0 && c->ev_dirty_list) {
        uint8_t i;
        for (i = 0; i < c->ev_dirty_cnt; i++) {
          if (!sj_ev_collect_nv_ptr(c->ev_dirty_list[i], ev_ptrs, ev_lens, &zc_count)) {
            zc_overflow = 1;
            break;
          }
        }
      }
      if (zc_overflow) {
        memset(c->event_mask, 0, nw * sizeof(uint64_t));
        sj_ent_cache_clear_ev_dirty(c);
        sj_ev_batch_release(batch);
        g_orig_ent_push_dirty_ev(ent);
        return;
      }
      for (w = 0; w < nw; w++) {
        uint64_t bits = c->event_mask[w];
        if (!bits) continue;
        c->event_mask[w] = 0;
        while (bits != 0) {
          uint32_t b = (uint32_t)__builtin_ctzll(bits);
          bits &= bits - 1;
          c->vars[(w << 6) + b][0x08] &= (uint8_t)~0x01u;
        }
      }
      if (c->ev_dirty_cnt > 0 && c->ev_dirty_list) {
        uint8_t i;
        for (i = 0; i < c->ev_dirty_cnt; i++) {
          if (c->ev_dirty_list[i])
            c->ev_dirty_list[i][0x08] &= (uint8_t)~0x01u;
        }
      }
      sj_ent_cache_clear_ev_dirty(c);
    } else {
      if (__builtin_expect(g_opt_profile_cpp, 0)) g_prof_emwu.n_rbtree++;
      const SjRbNode *header = (const SjRbNode *)(e + 0x180);
      const SjRbNode *node = *(const SjRbNode *const *)(e + 0x190);
      uint64_t visited = 0;
      while (node && node != header && visited < node_count) {
        if (!sj_ev_collect_nv_ptr(node->val, ev_ptrs, ev_lens, &zc_count)) {
          zc_overflow = 1;
          break;
        }
        node = sj_rb_next(node);
        visited++;
      }
      if (zc_overflow) {
        if (c) {
          sj_ent_cache_clear_ev_dirty(c);
          memset(c->event_mask, 0, sizeof(c->event_mask));
        }
        sj_ev_batch_release(batch);
        g_orig_ent_push_dirty_ev(ent);
        return;
      }
      sj_ent_clear_all_event_bits_direct(e, c, node_count);
    }
    if (__builtin_expect(col_t0 != 0, 0))
      g_prof_emwu.ns_collect += sj_prof_now_ns() - col_t0;
    }

    if (zc_count == 0 || !sim)
      return;

    if (__builtin_expect(g_opt_profile_cpp, 0)) {
      if (g_prof_emwu.sample_ev[0] == '\0') {
        size_t sl = ev_lens[0] < 47u ? ev_lens[0] : 47u;
        memcpy(g_prof_emwu.sample_ev, ev_ptrs[0], sl);
        g_prof_emwu.sample_ev[sl] = '\0';
        g_prof_emwu.sample_ev_cnt = 1u;
      } else if (strcmp(g_prof_emwu.sample_ev, ev_ptrs[0]) == 0) {
        g_prof_emwu.sample_ev_cnt++;
      }
    }

    /* Pointer insertion-sort preserving exact std::set<std::string> order. */
    if (zc_count > 1) {
      size_t i, j;
      for (i = 1; i < zc_count; i++) {
        const char *tp = ev_ptrs[i];
        uint32_t tl = ev_lens[i];
        j = i;
        while (j > 0 && strcmp(ev_ptrs[j - 1], tp) > 0) {
          ev_ptrs[j] = ev_ptrs[j - 1];
          ev_lens[j] = ev_lens[j - 1];
          j--;
        }
        ev_ptrs[j] = tp;
        ev_lens[j] = tl;
      }
    }

    {
      uint8_t skip_mask[32];
      size_t i, to_fire = 0;
      memset(skip_mask, 0, zc_count);
      if (g_opt_event_wake_skip && sj_ev_batch_ensure(batch, sim)) {
        uint64_t ft0 = __builtin_expect(g_opt_profile_cpp, 0) ? sj_prof_now_ns() : 0;
        int frc = -1;
        if (g_opt_emwu_v2) {
          frc = sj_emwu_filter_gctab_fast(
              batch, guid, g_opt_netvar_evfast_sg ? batch->sg_brain_ok : 0,
              ev_ptrs, ev_lens, zc_count, skip_mask);
          if (__builtin_expect(ft0 != 0, 0)) {
            if (frc >= 0) g_prof_emwu.n_gctab_hit++;
            else g_prof_emwu.n_gctab_fb++;
          }
        }
        if (frc < 0) {
          frc = starvejit_filter_dirty_events_ex(
              batch->L, batch->ents_idx, guid,
              g_opt_netvar_evfast_sg ? batch->sg_brain_ok : 0,
              g_ev_stock_sg_mt, g_ev_stock_sg_islist_fn, g_ev_stock_brain_push_fn,
              batch->brain_mt_cache, batch->brain_mt_state,
              SJ_EV_BRAIN_MT_CACHE_MASK, ev_ptrs, ev_lens, zc_count, skip_mask,
              g_ev_stock_es_mt);
        }
        if (__builtin_expect(ft0 != 0, 0)) {
          g_prof_emwu.ns_filter += sj_prof_now_ns() - ft0;
          g_prof_emwu.n_filter_calls++;
          if (frc == 1) g_prof_emwu.n_filter_rc1++;
          else if (frc == 0) g_prof_emwu.n_filter_rc0++;
          else g_prof_emwu.n_filter_rcm1++;
        }
      }
      for (i = 0; i < zc_count; i++) {
        if (!skip_mask[i]) to_fire++;
      }
      if (to_fire > 0) {
        sj_ent_fire_dirty_events_cold(sim, guid, batch, ev_ptrs, ev_lens,
                                      skip_mask, zc_count);
      }
    }
    return;
  }
#endif

#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
  /* Opt 31B + Opt 37 + Opt 47C: Single Ents[guid] lookup reused across the early
     no-listener skip AND per-event SG/Brain filter (eliminating 3 redundant
     Ents[guid] lookups and repeated string interning). */
  if (g_opt_netvar_evfast && g_opt_event_wake_skip && sim &&
      sj_ev_batch_ensure(batch, sim)) {
    if (g_opt_netvar_evfast_sg) {
      lua_State *L = batch->L;
      int base_top = lua_gettop(L);
      if (!sj_ev_keys_ensure(L))
        goto skip_legacy_early;
      lua_rawgeti(L, batch->ents_idx, (int)guid);
      if (lua_istable(L, -1)) {
        const GCtab *inst_t = (const GCtab *)lua_topointer(L, -1);
        int has_pe, has_pe_int, has_sg, has_br;
        inst_idx = lua_gettop(L);
        saved_inst_top = base_top;
        if (!inst_t || !g_ev_stock_es_mt ||
            (const void *)tabref(inst_t->metatable) != g_ev_stock_es_mt) {
          has_any_override = 1;
        } else {
          sj_ev_push_key(L, SJ_EVK_PUSH_EVENT);
          lua_rawget(L, inst_idx);
          has_pe = !lua_isnil(L, -1);
          lua_pop(L, 1);

          has_pe_int = 0;
          if (!has_pe) {
            sj_ev_push_key(L, SJ_EVK_PUSH_EVENT_INT);
            lua_rawget(L, inst_idx);
            has_pe_int = !lua_isnil(L, -1);
            lua_pop(L, 1);
          }
          has_any_override = (has_pe || has_pe_int) ? 1 : 0;
        }

        if (has_any_override == 0) {
          sj_ev_push_key(L, SJ_EVK_SG);
          lua_rawget(L, inst_idx);
          has_sg = lua_toboolean(L, -1) ? 1 : 0;
          lua_pop(L, 1);

          has_br = 0;
          if (!has_sg) {
            sj_ev_push_key(L, SJ_EVK_BRAIN);
            lua_rawget(L, inst_idx);
            has_br = lua_toboolean(L, -1) ? 1 : 0;
            lua_pop(L, 1);
          }

          if (!has_sg && !has_br) {
            int listeners_empty = 0;
            sj_ev_push_key(L, SJ_EVK_EVENT_LISTENERS);
            lua_rawget(L, inst_idx);
            if (lua_isnil(L, -1) || !lua_toboolean(L, -1)) {
              listeners_empty = 1;
            } else if (lua_istable(L, -1)) {
              if (!lua_getmetatable(L, -1)) {
                lua_pushnil(L);
                if (lua_next(L, -2) == 0) {
                  listeners_empty = 1;
                } else {
                  lua_pop(L, 2);
                }
              } else {
                lua_pop(L, 1);
              }
            }
            lua_pop(L, 1);
            if (sj_push_all_events_skip_decide(1, 0, listeners_empty)) {
              lua_settop(L, saved_inst_top);
              sj_ent_clear_all_event_bits_direct(e, c, node_count);
              return;
            }
          }
        }
      } else {
        lua_settop(L, base_top);
      }
    } else {
      static const char *const k_pe_fields[4] = {
        "sg", "brain", "PushEvent", "PushEvent_Internal"
      };
      cTValue *itv = batch->ents_tab
          ? sj_lj_tab_getu32_fastmod(batch->ents_tab, guid, batch->ents_inv, batch->ents_hmod)
          : NULL;
      if (!itv || !tvistab(itv) || !g_ev_stock_es_mt ||
          (const void *)tabref(tabV(itv)->metatable) != g_ev_stock_es_mt) {
        has_any_override = 1;
      } else {
        has_any_override = starvejit_table_has_any_nonzero_field(
            batch->L, batch->ents_idx, guid, k_pe_fields, 4);
      }
      if (has_any_override == 0) {
        int listeners_empty = starvejit_table_subtable_empty(
            batch->L, batch->ents_idx, guid, "event_listeners");
        if (sj_push_all_events_skip_decide(1, has_any_override, listeners_empty)) {
          sj_ent_clear_all_event_bits_direct(e, c, node_count);
          return;
        }
      }
    }
  skip_legacy_early:;
  }
#endif

  /* Collect unique non-empty event names into stack buffer (up to 32) BEFORE
     clearing flags so any overflow cleanly falls back to g_orig_ent_push_dirty_ev. */
  if (use_incremental) {
    uint8_t i;
    for (i = 0; i < c->ev_dirty_cnt; i++) {
      if (!sj_ev_collect_nv_name(c->ev_dirty_list[i], ev_names, &ev_count)) {
        overflow = 1;
        break;
      }
    }
    if (overflow) {
      sj_ent_cache_clear_ev_dirty(c);
      memset(c->event_mask, 0, sizeof(c->event_mask));
      sj_ev_batch_release(batch);
      g_orig_ent_push_dirty_ev(ent);
      return;
    }
    /* Snapshot and clear BEFORE invoking Lua PushEvent so re-entrant writes
       inside listeners queue cleanly for next tick. */
    {
      uint8_t *snap[SJ_NV_EV_DIRTY_MAX];
      uint8_t cnt = c->ev_dirty_cnt;
      memcpy(snap, c->ev_dirty_list, (size_t)cnt * sizeof(uint8_t *));
      sj_ent_cache_clear_ev_dirty(c);
      for (i = 0; i < cnt; i++) {
        if (snap[i]) snap[i][0x08] &= (uint8_t)~0x01u;
      }
    }
  } else if (use_mask) {
    uint32_t w, nw = c->mask_words;
    if (nw > SJ_NV_MASK_WORDS) nw = SJ_NV_MASK_WORDS;
    for (w = 0; w < nw && !overflow; w++) {
      uint64_t bits = c->event_mask[w];
      while (bits != 0) {
        uint32_t b = (uint32_t)__builtin_ctzll(bits);
        bits &= bits - 1;
        if (!sj_ev_collect_nv_name(c->vars[(w << 6) + b], ev_names, &ev_count)) {
          overflow = 1;
          break;
        }
      }
    }
    if (!overflow && c->ev_dirty_cnt > 0 && c->ev_dirty_list) {
      uint8_t i;
      for (i = 0; i < c->ev_dirty_cnt; i++) {
        if (!sj_ev_collect_nv_name(c->ev_dirty_list[i], ev_names, &ev_count)) {
          overflow = 1;
          break;
        }
      }
    }
    if (overflow) {
      memset(c->event_mask, 0, nw * sizeof(uint64_t));
      sj_ent_cache_clear_ev_dirty(c);
      sj_ev_batch_release(batch);
      g_orig_ent_push_dirty_ev(ent);
      return;
    }
    for (w = 0; w < nw; w++) {
      uint64_t bits = c->event_mask[w];
      if (!bits) continue;
      c->event_mask[w] = 0;
      while (bits != 0) {
        uint32_t b = (uint32_t)__builtin_ctzll(bits);
        bits &= bits - 1;
        c->vars[(w << 6) + b][0x08] &= (uint8_t)~0x01u;
      }
    }
    if (c->ev_dirty_cnt > 0 && c->ev_dirty_list) {
      uint8_t i;
      for (i = 0; i < c->ev_dirty_cnt; i++) {
        if (c->ev_dirty_list[i])
          c->ev_dirty_list[i][0x08] &= (uint8_t)~0x01u;
      }
    }
    sj_ent_cache_clear_ev_dirty(c);
  } else {
    /* Overflow or uncached entity: single RB-tree walk WITHOUT rebuilding
       SjEntNetCache (no malloc, no stamping). */
    const SjRbNode *header = (const SjRbNode *)(e + 0x180);
    const SjRbNode *node = *(const SjRbNode *const *)(e + 0x190);
    uint64_t visited = 0;
    while (node && node != header && visited < node_count) {
      if (!sj_ev_collect_nv_name(node->val, ev_names, &ev_count)) {
        overflow = 1;
        break;
      }
      node = sj_rb_next(node);
      visited++;
    }
    if (overflow) {
      if (c) {
        sj_ent_cache_clear_ev_dirty(c);
        memset(c->event_mask, 0, sizeof(c->event_mask));
      }
      sj_ev_batch_release(batch);
      g_orig_ent_push_dirty_ev(ent);
      return;
    }
    sj_ent_clear_all_event_bits_direct(e, c, node_count);
  }

  if (ev_count == 0) {
#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
    if (saved_inst_top >= 0)
      lua_settop(batch->L, saved_inst_top);
#endif
    return;
  }

  /* Insertion-sort to preserve exact std::set<std::string> lexicographical order. */
  if (ev_count > 1) {
    size_t i, j;
    for (i = 1; i < ev_count; i++) {
      char tmp[96];
      memcpy(tmp, ev_names[i], sizeof(tmp));
      j = i;
      while (j > 0 && strcmp(ev_names[j - 1], tmp) > 0) {
        memcpy(ev_names[j], ev_names[j - 1], sizeof(tmp));
        j--;
      }
      memcpy(ev_names[j], tmp, sizeof(tmp));
    }
  }

  if (sim) {
#ifdef STARVEJIT_OPT_UNIT_TEST
    sim_push_ev_fn push_ev = g_ut_sim_push_ev
        ? g_ut_sim_push_ev
        : (sim_push_ev_fn)(g_opt_pie + DST_OFF_SIM_PUSH_EVENT);
#else
    sim_push_ev_fn push_ev = (sim_push_ev_fn)(g_opt_pie + DST_OFF_SIM_PUSH_EVENT);
#endif
    uint8_t skip_mask[32];
    size_t i, to_fire = 0;
    memset(skip_mask, 0, sizeof(skip_mask));
#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
    if (g_opt_event_wake_skip && sj_ev_batch_ensure(batch, sim)) {
      if (g_opt_netvar_evfast_sg) {
        if (inst_idx > 0) {
          if (has_any_override == 0) {
            sj_ev_filter_with_sg_brain_inst(batch->L, inst_idx,
                                            batch->sg_brain_ok, ev_names,
                                            ev_count, skip_mask);
          }
        } else {
          if (has_any_override < 0) {
            static const char *const k_pe_methods[2] = {
              "PushEvent", "PushEvent_Internal"
            };
            cTValue *itv = batch->ents_tab
                ? sj_lj_tab_getu32_fastmod(batch->ents_tab, guid, batch->ents_inv, batch->ents_hmod)
                : NULL;
            if (!itv || !tvistab(itv) || !g_ev_stock_es_mt ||
                (const void *)tabref(tabV(itv)->metatable) != g_ev_stock_es_mt) {
              has_any_override = 1;
            } else {
              has_any_override = starvejit_table_has_any_nonzero_field(
                  batch->L, batch->ents_idx, guid, k_pe_methods, 2);
            }
          }
          if (has_any_override == 0) {
            sj_ev_filter_with_sg_brain(batch->L, batch->ents_idx, guid,
                                       batch->sg_brain_ok, ev_names, ev_count,
                                       skip_mask);
          }
        }
      } else {
        if (has_any_override < 0) {
          static const char *const k_pe_fields[4] = {
            "sg", "brain", "PushEvent", "PushEvent_Internal"
          };
          cTValue *itv = batch->ents_tab
              ? sj_lj_tab_getu32_fastmod(batch->ents_tab, guid, batch->ents_inv, batch->ents_hmod)
              : NULL;
          if (!itv || !tvistab(itv) || !g_ev_stock_es_mt ||
              (const void *)tabref(tabV(itv)->metatable) != g_ev_stock_es_mt) {
            has_any_override = 1;
          } else {
            has_any_override = starvejit_table_has_any_nonzero_field(
                batch->L, batch->ents_idx, guid, k_pe_fields, 4);
          }
        }
        if (has_any_override == 0) {
          for (i = 0; i < ev_count; i++) {
            int has_l = starvejit_table_nested_has_key(
                batch->L, batch->ents_idx, guid, "event_listeners", ev_names[i]);
            if (sj_push_event_skip_decide(1, has_any_override, has_l))
              skip_mask[i] = 1;
          }
        }
      }
    }
#endif
    for (i = 0; i < ev_count; i++) {
      if (!skip_mask[i]) to_fire++;
    }
    if (to_fire > 0) {
      /* Release cached Lua stack frame BEFORE calling into Lua PushEvent. */
      sj_ev_batch_release(batch);
      for (i = 0; i < ev_count; i++) {
        if (!skip_mask[i])
          push_ev(sim, ev_names[i], guid);
      }
    } else {
#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
      if (saved_inst_top >= 0)
        lua_settop(batch->L, saved_inst_top);
#endif
    }
  } else {
#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
    if (saved_inst_top >= 0)
      lua_settop(batch->L, saved_inst_top);
#endif
  }
}

static void sj_ent_push_dirty_events_hook(void *ent)
{
  SjEvBatchCtx local_batch;
  memset(&local_batch, 0, sizeof(local_batch));
  sj_ent_push_dirty_events_impl(ent, NULL, &local_batch);
  sj_ev_batch_release(&local_batch);
}

static void sj_net_comp_wall_update_hook(void)
{
#ifdef STARVEJIT_OPT_UNIT_TEST
  void ***q_beg = g_ut_nm_ptr ? &g_ut_dirty_nv_beg : (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
  void ***q_end = g_ut_nm_ptr ? &g_ut_dirty_nv_end : (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_END);
#else
  void ***q_beg = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
  void ***q_end = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_END);
#endif
  void **beg = *q_beg;
  void **end = *q_end;
  size_t raw_n;

  if (beg == end)
    return;

#ifdef STARVEJIT_OPT_UNIT_TEST
  uint8_t *nm = g_ut_nm_ptr ? g_ut_nm_ptr : *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
#else
  uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
#endif
  if (!nm || nm[0x2d1] == 0) {
    void **p;
    for (p = beg; p < end; p++) {
      if (*p) {
        SjEntNetCache *c = sj_ent_cache_get(*p, 0);
        if (c) c->in_wall_queue = 0;
      }
    }
    *q_end = beg;
    return;
  }

  raw_n = (size_t)(end - beg);
  void *stack_buf[1024];
  SjEntNetCache *stack_c[1024];
  void **scratch = stack_buf;
  SjEntNetCache **scratch_c = stack_c;
  int heap_buf = 0;
  if (raw_n > 1024) {
    scratch = (void **)malloc(raw_n * sizeof(void *));
    scratch_c = (SjEntNetCache **)malloc(raw_n * sizeof(SjEntNetCache *));
    if (!scratch || !scratch_c) {
      free(scratch == stack_buf ? NULL : scratch);
      free(scratch_c == stack_c ? NULL : scratch_c);
      /* OOM fallback: process in-place after resetting queue chunk-by-chunk */
      scratch = stack_buf;
      scratch_c = stack_c;
      raw_n = 1024;
    } else {
      heap_buf = 1;
    }
  }

  size_t count = 0;
  void **p;
  uint64_t wall_t0 = 0;
  if (__builtin_expect(g_opt_profile_cpp, 0)) {
    memset(&g_prof_emwu, 0, sizeof(g_prof_emwu));
    g_prof_emwu.raw_n = (uint32_t)raw_n;
    wall_t0 = sj_prof_now_ns();
  }
  for (p = beg; p < end && count < raw_n; p++) {
    void *ent = *p;
    if (g_opt_emwu_v2) {
      if (p + 8 < end && *(p + 8)) {
        sj_ent_cache_prefetch(*(p + 8));
        __builtin_prefetch(*(p + 8), 0, 1);
      }
      if (p + 4 < end && *(p + 4)) {
        sj_ent_cache_prefetch_val(*(p + 4));
      }
    }
    if (!ent) continue;
    SjEntNetCache *c = sj_ent_cache_get(ent, 0);
    if (c) {
      if (!c->in_wall_queue) {
        if (__builtin_expect(wall_t0 != 0, 0)) g_prof_emwu.skip_notinq++;
        continue;
      }
      c->in_wall_queue = 0;
      /* Opt 47B: O(1) skip entities with zero pending events (no Lua touch!). */
      if (!sj_ent_cache_has_pending_events(
              c, *(const uint64_t *)((const uint8_t *)ent + 0x1a0),
              g_opt_netvar_evfast)) {
        if (__builtin_expect(wall_t0 != 0, 0)) g_prof_emwu.skip_nopend++;
        continue;
      }
    }
    scratch[count] = ent;
    scratch_c[count] = c;
    count++;
  }
  if (__builtin_expect(wall_t0 != 0, 0)) {
    g_prof_emwu.count = (uint32_t)count;
    g_prof_emwu.ns_scan = sj_prof_now_ns() - wall_t0;
  }

  /* Reset vector before invoking Lua PushEvent handlers so re-entrant writes
     append cleanly for the next wall update. */
  if (p < end) {
    /* Only possible on extreme OOM with >1024 entries: preserve remainder */
    size_t rem = (size_t)(end - p);
    memmove(beg, p, rem * sizeof(void *));
    *q_end = beg + rem;
  } else {
    *q_end = beg;
  }

  {
    SjEvBatchCtx batch;
    size_t i;
    memset(&batch, 0, sizeof(batch));
#if defined(STARVEJIT_HAS_R12_TABLE_HELPERS) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
    /* Opt 59D-4: Batched 2-pass MLP pipeline for incremental dirty-event entities
       (zero 3KB per-entity stack frame, fastmod Ents[guid], 8-ahead prefetch of
       Ents buckets + inst GCtab* + inst->node, cached (cs,sev)/(sgdef,sev)!). */
    if (g_opt_emwu_v2 && g_opt_net_wall_fast && g_opt_emwu_fast &&
        g_opt_netvar_evfast && g_opt_event_wake_skip && count >= 4u) {
      void *sim0 = NULL;
      for (i = 0; i < count; i++) {
        uint8_t *e = (uint8_t *)scratch[i];
        if (e[0x1f4] == 0 && *(void **)(e + 0xc8) != NULL) {
          sim0 = *(void **)(e + 0xc8);
          break;
        }
      }
      if (sim0 && sj_ev_batch_ensure(&batch, sim0) && batch.ents_tab) {
        const GCtab *ents_tab = batch.ents_tab;
        uint64_t ents_inv = batch.ents_inv;
        uint32_t ents_hmod = batch.ents_hmod;
        int sg_br_ok = g_opt_netvar_evfast_sg ? batch.sg_brain_ok : 0;
        uint32_t gen0 = batch.release_gen;
        const GCtab *stack_insts[1024];
        const GCtab **insts = stack_insts;
        int insts_heap = 0;
        typedef struct SjEmwuSub {
          const GCtab *sg;
          const GCtab *br;
          const GCtab *el;
          uint8_t      st; /* 0 = provably no listeners, 1 = filter, 2 = bail */
        } SjEmwuSub;
        SjEmwuSub stack_subs[1024];
        SjEmwuSub *subs = stack_subs;
        int subs_heap = 0;
        if (count > 1024u) {
          insts = (const GCtab **)malloc(count * sizeof(const GCtab *));
          subs  = (SjEmwuSub *)malloc(count * sizeof(SjEmwuSub));
          if (!insts || !subs) {
            free(insts == stack_insts ? NULL : insts);
            free(subs  == stack_subs  ? NULL : subs);
            insts = stack_insts;
            subs = stack_subs;
          } else {
            insts_heap = 1;
            subs_heap = 1;
          }
        }
        if ((insts != stack_insts && subs != stack_subs) || count <= 1024u) {
          uint64_t pt_col = __builtin_expect(wall_t0 != 0, 0) ? sj_prof_now_ns() : 0;
          const GCstr *s_pe     = g_ev_key_gstrs[SJ_EVK_PUSH_EVENT];
          const GCstr *s_pe_int = g_ev_key_gstrs[SJ_EVK_PUSH_EVENT_INT];
          const GCstr *s_sg     = g_ev_key_gstrs[SJ_EVK_SG];
          const GCstr *s_br     = g_ev_key_gstrs[SJ_EVK_BRAIN];
          const GCstr *s_el     = g_ev_key_gstrs[SJ_EVK_EVENT_LISTENERS];
          /* Pass 1: Resolve Ents[guid] for all entities with 8-ahead bucket prefetch! */
          for (i = 0; i < count; i++) {
            if (i + 8u < count) {
              const uint8_t *e8 = (const uint8_t *)scratch[i + 8u];
              sj_lj_tab_prefetch_u32_fastmod(ents_tab, *(const uint32_t *)(e8 + 0x08),
                                             ents_inv, ents_hmod);
            }
            {
              const uint8_t *e = (const uint8_t *)scratch[i];
              cTValue *tv = sj_lj_tab_getu32_fastmod(
                  ents_tab, *(const uint32_t *)(e + 0x08), ents_inv, ents_hmod);
              const GCtab *it = (tv && tvistab(tv)) ? tabV(tv) : NULL;
              insts[i] = it;
              if (it) __builtin_prefetch(it, 0, 1);
            }
          }
          /* Pass 1.5: Extract (sg, br, el) from inst with 6-ahead inst->node prefetch,
             and immediately prefetch sg/br/el + their node arrays! */
          for (i = 0; i < count; i++) {
            const GCtab *inst = insts[i];
            SjEmwuSub *sb = &subs[i];
            if (i + 6u < count) {
              const GCtab *i6 = insts[i + 6u];
              if (i6) __builtin_prefetch(noderef(i6->node), 0, 1);
            }
            sb->sg = NULL; sb->br = NULL; sb->el = NULL; sb->st = 2u;
            if (inst && g_ev_stock_es_mt != NULL &&
                (const void *)tabref(inst->metatable) == g_ev_stock_es_mt &&
                s_pe && s_pe_int && s_sg && s_br && s_el) {
              cTValue *tv;
              tv = sj_lj_tab_getstr_fast(inst, s_pe);
              if (tv && !tvisnil(tv)) continue;
              tv = sj_lj_tab_getstr_fast(inst, s_pe_int);
              if (tv && !tvisnil(tv)) continue;
              tv = sj_lj_tab_getstr_fast(inst, s_sg);
              if (tv && tvistruecond(tv)) {
                if (!sg_br_ok || !tvistab(tv)) continue;
                sb->sg = tabV(tv);
                __builtin_prefetch(sb->sg, 0, 1);
              }
              tv = sj_lj_tab_getstr_fast(inst, s_br);
              if (tv && tvistruecond(tv)) {
                if (!sg_br_ok || !tvistab(tv)) continue;
                sb->br = tabV(tv);
                __builtin_prefetch(sb->br, 0, 1);
              }
              tv = sj_lj_tab_getstr_fast(inst, s_el);
              if (tv && tvistruecond(tv)) {
                if (!tvistab(tv) || tabref(tabV(tv)->metatable) != NULL) continue;
                sb->el = tabV(tv);
                __builtin_prefetch(sb->el, 0, 1);
              }
              sb->st = (sb->sg || sb->br || sb->el) ? 1u : 0u;
            }
          }
          if (__builtin_expect(pt_col != 0, 0)) {
            uint64_t t_now = sj_prof_now_ns();
            g_prof_emwu.ns_collect += t_now - pt_col;
            pt_col = t_now;
          }
          /* Pass 2: Filter & clear dirty bits with 4-ahead sg/br/el->node + nv prefetch! */
          for (i = 0; i < count; i++) {
            uint8_t *e;
            SjEntNetCache *c;
            const SjEmwuSub *sb;
            uint64_t node_count;
            if (batch.release_gen != gen0) {
              if (count - i >= 4u && sj_ev_batch_ensure(&batch, sim0) &&
                  batch.ents_tab) {
                size_t j;
                ents_tab = batch.ents_tab;
                ents_inv = batch.ents_inv;
                ents_hmod = batch.ents_hmod;
                sg_br_ok = g_opt_netvar_evfast_sg ? batch.sg_brain_ok : 0;
                gen0 = batch.release_gen;
                s_pe     = g_ev_key_gstrs[SJ_EVK_PUSH_EVENT];
                s_pe_int = g_ev_key_gstrs[SJ_EVK_PUSH_EVENT_INT];
                s_sg     = g_ev_key_gstrs[SJ_EVK_SG];
                s_br     = g_ev_key_gstrs[SJ_EVK_BRAIN];
                s_el     = g_ev_key_gstrs[SJ_EVK_EVENT_LISTENERS];
                for (j = i; j < count; j++) {
                  uint8_t *ej = (uint8_t *)scratch[j];
                  scratch_c[j] = (ej[0x1f4] == 0) ? sj_ent_cache_get(ej, 0) : NULL;
                  if (ej[0x1f4] != 0) {
                    insts[j] = NULL;
                  } else {
                    cTValue *tv = sj_lj_tab_getu32_fastmod(
                        ents_tab, *(const uint32_t *)(ej + 0x08), ents_inv, ents_hmod);
                    insts[j] = (tv && tvistab(tv)) ? tabV(tv) : NULL;
                  }
                }
                for (j = i; j < count; j++) {
                  const GCtab *inst = insts[j];
                  SjEmwuSub *sbj = &subs[j];
                  sbj->sg = NULL; sbj->br = NULL; sbj->el = NULL; sbj->st = 2u;
                  if (inst && g_ev_stock_es_mt != NULL &&
                      (const void *)tabref(inst->metatable) == g_ev_stock_es_mt &&
                      s_pe && s_pe_int && s_sg && s_br && s_el) {
                    cTValue *tv;
                    tv = sj_lj_tab_getstr_fast(inst, s_pe);
                    if (tv && !tvisnil(tv)) continue;
                    tv = sj_lj_tab_getstr_fast(inst, s_pe_int);
                    if (tv && !tvisnil(tv)) continue;
                    tv = sj_lj_tab_getstr_fast(inst, s_sg);
                    if (tv && tvistruecond(tv)) {
                      if (!sg_br_ok || !tvistab(tv)) continue;
                      sbj->sg = tabV(tv);
                    }
                    tv = sj_lj_tab_getstr_fast(inst, s_br);
                    if (tv && tvistruecond(tv)) {
                      if (!sg_br_ok || !tvistab(tv)) continue;
                      sbj->br = tabV(tv);
                    }
                    tv = sj_lj_tab_getstr_fast(inst, s_el);
                    if (tv && tvistruecond(tv)) {
                      if (!tvistab(tv) || tabref(tabV(tv)->metatable) != NULL) continue;
                      sbj->el = tabV(tv);
                    }
                    sbj->st = (sbj->sg || sbj->br || sbj->el) ? 1u : 0u;
                  }
                }
              } else {
                for (; i < count; i++) {
                  uint8_t *er = (uint8_t *)scratch[i];
                  if (er[0x1f4] == 0)
                    sj_ent_push_dirty_events_impl(er, NULL, &batch);
                }
                break;
              }
            }
            e = (uint8_t *)scratch[i];
            c = scratch_c[i];
            sb = &subs[i];
            if (i + 4u < count) {
              const SjEmwuSub *sb4 = &subs[i + 4u];
              if (sb4->st == 1u) {
                if (sb4->sg) __builtin_prefetch(noderef(sb4->sg->node), 0, 1);
                if (sb4->br) __builtin_prefetch(noderef(sb4->br->node), 0, 1);
                if (sb4->el) __builtin_prefetch(noderef(sb4->el->node), 0, 1);
              }
              if (scratch_c[i + 4u] && scratch_c[i + 4u]->ev_dirty_cnt > 0 &&
                  scratch_c[i + 4u]->ev_dirty_list &&
                  scratch_c[i + 4u]->ev_dirty_list[0]) {
                __builtin_prefetch(scratch_c[i + 4u]->ev_dirty_list[0], 1, 1);
              }
            }
            if (e[0x1f4] != 0)
              continue;
            node_count = *(const uint64_t *)(e + 0x1a0);
            if (node_count == 0) {
              if (c) c->in_wall_queue = 0;
              continue;
            }
            if (sb->st <= 1u && *(void **)(e + 0xc8) == sim0 && c &&
                !c->ev_dirty_overflow && c->ev_dirty_list && c->ev_dirty_cnt > 0 &&
                (c->layout_dirty || c->has_unknown_dirty ||
                 c->count != (uint16_t)node_count || !c->vars)) {
              c->in_wall_queue = 0;
              /* Instant O(1) clear when entity has no sg, no brain, no event_listeners! */
              if (sb->st == 0u) {
                uint8_t k, cnt_d = c->ev_dirty_cnt;
                for (k = 0; k < cnt_d; k++) {
                  if (c->ev_dirty_list[k])
                    c->ev_dirty_list[k][0x08] &= (uint8_t)~0x01u;
                }
                sj_ent_cache_clear_ev_dirty(c);
                if (__builtin_expect(wall_t0 != 0, 0)) {
                  if (cnt_d == 1u) g_prof_emwu.n_inc1++;
                  else g_prof_emwu.n_incN++;
                  g_prof_emwu.n_filter_calls++;
                  g_prof_emwu.n_filter_rc1++;
                  g_prof_emwu.n_gctab_hit++;
                  g_prof_emwu.n_batch_fast++;
                }
                continue;
              }
              /* Opt 72B-4 + Opt 73C-4: Ultra-fast no-sg/no-brain inline el-only path.
                 R29 handled ev_dirty_cnt == 1; R30 extends to ev_dirty_cnt >= 1 so
                 newly spawned entities (2..8 dirty netvars, no sg/br) skip stack
                 copy, strcmp sort, and full filter whenever no event is listened! */
              if (((g_opt_empu_emwu_r30 && c->ev_dirty_cnt >= 1u) ||
                   (g_opt_empu_flush_r29 && c->ev_dirty_cnt == 1u)) &&
                  sb->sg == NULL && sb->br == NULL && sb->el != NULL) {
                uint8_t k, cnt_d = c->ev_dirty_cnt;
                int all_unheard = 1;
                for (k = 0; k < cnt_d; k++) {
                  uint8_t *nv = c->ev_dirty_list[k];
                  if (nv && (nv[0x08] & 0x01u)) {
                    uint64_t slen = *(const uint64_t *)(nv + 0x18);
                    if (slen > 0u && slen < 96u) {
                      const char *ep = *(const char *const *)(nv + 0x10);
                      const GCstr *sev = sj_emwu_resolve_ev_ptr_r29(&batch, ep, (uint32_t)slen);
                      if (!sev) { all_unheard = 0; break; }
                      if (sev != SJ_EV_GSTR_ABSENT) {
                        cTValue *v = sj_lj_tab_getstr_fast(sb->el, sev);
                        if (v && tvistruecond(v)) { all_unheard = 0; break; }
                      }
                    } else if (slen >= 96u) {
                      all_unheard = 0;
                      break;
                    }
                  }
                }
                if (all_unheard) {
                  for (k = 0; k < cnt_d; k++) {
                    if (c->ev_dirty_list[k])
                      c->ev_dirty_list[k][0x08] &= (uint8_t)~0x01u;
                  }
                  sj_ent_cache_clear_ev_dirty(c);
                  if (__builtin_expect(wall_t0 != 0, 0)) {
                    if (cnt_d == 1u) g_prof_emwu.n_inc1++;
                    else g_prof_emwu.n_incN++;
                    g_prof_emwu.n_filter_calls++;
                    g_prof_emwu.n_filter_rc1++;
                    g_prof_emwu.n_gctab_hit++;
                    g_prof_emwu.n_batch_fast++;
                  }
                  continue;
                }
              }
              {
                const char *ev_ptrs[32];
                uint32_t ev_lens[32];
                size_t zc_count = 0;
                int ovf = 0;
                if (c->ev_dirty_cnt == 1u) {
                  uint8_t *nv = c->ev_dirty_list[0];
                  if (nv && (nv[0x08] & 0x01u)) {
                    uint64_t slen = *(const uint64_t *)(nv + 0x18);
                    if (slen >= 96u) {
                      ovf = 1;
                    } else if (slen > 0) {
                      ev_ptrs[0] = *(const char *const *)(nv + 0x10);
                      ev_lens[0] = (uint32_t)slen;
                      zc_count = 1u;
                    }
                    if (!ovf)
                      nv[0x08] &= (uint8_t)~0x01u;
                  }
                  if (!ovf) {
                    sj_ent_cache_clear_ev_dirty(c);
                    if (__builtin_expect(wall_t0 != 0, 0)) g_prof_emwu.n_inc1++;
                  }
                } else {
                  uint8_t k, cnt_d = c->ev_dirty_cnt;
                  for (k = 0; k < cnt_d; k++) {
                    if (!sj_ev_collect_nv_ptr(c->ev_dirty_list[k], ev_ptrs, ev_lens, &zc_count)) {
                      ovf = 1;
                      break;
                    }
                  }
                  if (!ovf) {
                    for (k = 0; k < cnt_d; k++) {
                      if (c->ev_dirty_list[k])
                        c->ev_dirty_list[k][0x08] &= (uint8_t)~0x01u;
                    }
                    sj_ent_cache_clear_ev_dirty(c);
                    if (__builtin_expect(wall_t0 != 0, 0)) g_prof_emwu.n_incN++;
                  }
                }
                if (ovf) {
                  sj_ent_push_dirty_events_impl(e, c, &batch);
                  continue;
                }
                if (zc_count == 0)
                  continue;
                if (!g_opt_empu_emwu_r30 && zc_count > 1u) {
                  size_t a, b2;
                  for (a = 1; a < zc_count; a++) {
                    const char *tp = ev_ptrs[a];
                    uint32_t tl = ev_lens[a];
                    b2 = a;
                    while (b2 > 0 && strcmp(ev_ptrs[b2 - 1], tp) > 0) {
                      ev_ptrs[b2] = ev_ptrs[b2 - 1];
                      ev_lens[b2] = ev_lens[b2 - 1];
                      b2--;
                    }
                    ev_ptrs[b2] = tp;
                    ev_lens[b2] = tl;
                  }
                }
                {
                  uint8_t skip_mask[32];
                  size_t k, to_fire = 0;
                  int frc;
                  uint32_t guid = *(const uint32_t *)(e + 0x08);
                  memset(skip_mask, 0, zc_count);
                  frc = sj_emwu_filter_preextracted_fast(
                      &batch, sb->sg, sb->br, sb->el, sg_br_ok,
                      ev_ptrs, ev_lens, zc_count, skip_mask);
                  if (frc < 0) {
                    if (__builtin_expect(wall_t0 != 0, 0)) g_prof_emwu.n_gctab_fb++;
                    frc = starvejit_filter_dirty_events_ex(
                        batch.L, batch.ents_idx, guid, sg_br_ok,
                        g_ev_stock_sg_mt, g_ev_stock_sg_islist_fn, g_ev_stock_brain_push_fn,
                        batch.brain_mt_cache, batch.brain_mt_state,
                        SJ_EV_BRAIN_MT_CACHE_MASK, ev_ptrs, ev_lens, zc_count, skip_mask,
                        g_ev_stock_es_mt);
                  } else if (__builtin_expect(wall_t0 != 0, 0)) {
                    g_prof_emwu.n_gctab_hit++;
                    g_prof_emwu.n_batch_fast++;
                  }
                  if (__builtin_expect(wall_t0 != 0, 0)) {
                    g_prof_emwu.n_filter_calls++;
                    if (frc == 1) g_prof_emwu.n_filter_rc1++;
                    else if (frc == 0) g_prof_emwu.n_filter_rc0++;
                    else g_prof_emwu.n_filter_rcm1++;
                  }
                  for (k = 0; k < zc_count; k++) {
                    if (!skip_mask[k]) to_fire++;
                  }
                  if (to_fire > 0) {
                    if (g_opt_empu_emwu_r30 && to_fire >= 2u) {
                      /* Opt 73C-4: Sort ONLY surviving events by strcmp! */
                      const char *f_ptrs[32];
                      uint32_t f_lens[32];
                      uint8_t f_skip[32];
                      size_t fn = 0, a, b2;
                      for (k = 0; k < zc_count; k++) {
                        if (!skip_mask[k]) {
                          f_ptrs[fn] = ev_ptrs[k];
                          f_lens[fn] = ev_lens[k];
                          f_skip[fn] = 0u;
                          fn++;
                        }
                      }
                      for (a = 1; a < fn; a++) {
                        const char *tp = f_ptrs[a];
                        uint32_t tl = f_lens[a];
                        b2 = a;
                        while (b2 > 0 && strcmp(f_ptrs[b2 - 1], tp) > 0) {
                          f_ptrs[b2] = f_ptrs[b2 - 1];
                          f_lens[b2] = f_lens[b2 - 1];
                          b2--;
                        }
                        f_ptrs[b2] = tp;
                        f_lens[b2] = tl;
                      }
                      sj_ent_fire_dirty_events_cold(sim0, guid, &batch, f_ptrs, f_lens,
                                                    f_skip, fn);
                    } else {
                      sj_ent_fire_dirty_events_cold(sim0, guid, &batch, ev_ptrs, ev_lens,
                                                    skip_mask, zc_count);
                    }
                  }
                }
              }
              continue;
            }
            /* Opt 74A: Pre-flush c == NULL unified fast path reusing Pass 1.5
               subs[i] + g_preflush_ev_buf side-buffer (0 extra Ents probes,
               0 RB-tree walks on newly spawned entities!). */
            if (g_opt_emwu_preflush_r31 && c == NULL && sb->st <= 1u &&
                *(void **)(e + 0xc8) == sim0) {
              int32_t pf_head = sj_preflush_buf_find_head_r31(&g_preflush_ev_buf, e);
              if (pf_head == -1) {
                /* Tracked in side-buffer with zero event-bearing netvars! */
                if (__builtin_expect(wall_t0 != 0, 0)) {
                  g_prof_emwu.n_filter_calls++;
                  g_prof_emwu.n_filter_rc1++;
                  g_prof_emwu.n_gctab_hit++;
                  g_prof_emwu.n_batch_fast++;
                }
                continue;
              }
              if (pf_head >= 0) {
                if (sb->st == 0u) {
                  int32_t idx = pf_head;
                  while (idx >= 0) {
                    uint8_t *nv = g_preflush_ev_buf.nodes[idx].nv;
                    if (nv && (nv[0x08] & 0x01u))
                      nv[0x08] &= (uint8_t)~0x01u;
                    idx = g_preflush_ev_buf.nodes[idx].next;
                  }
                  if (__builtin_expect(wall_t0 != 0, 0)) {
                    g_prof_emwu.n_incN++;
                    g_prof_emwu.n_filter_calls++;
                    g_prof_emwu.n_filter_rc1++;
                    g_prof_emwu.n_gctab_hit++;
                    g_prof_emwu.n_batch_fast++;
                  }
                  continue;
                }
                if (sb->sg == NULL && sb->br == NULL && sb->el != NULL) {
                  int32_t idx = pf_head;
                  int all_unheard = 1;
                  while (idx >= 0) {
                    uint8_t *nv = g_preflush_ev_buf.nodes[idx].nv;
                    if (nv && (nv[0x08] & 0x01u)) {
                      uint64_t slen = *(const uint64_t *)(nv + 0x18);
                      if (slen > 0u && slen < 96u) {
                        const char *ep = *(const char *const *)(nv + 0x10);
                        const GCstr *sev = sj_emwu_resolve_ev_ptr_r29(&batch, ep, (uint32_t)slen);
                        if (!sev) { all_unheard = 0; break; }
                        if (sev != SJ_EV_GSTR_ABSENT) {
                          cTValue *v = sj_lj_tab_getstr_fast(sb->el, sev);
                          if (v && tvistruecond(v)) { all_unheard = 0; break; }
                        }
                      } else if (slen >= 96u) {
                        all_unheard = 0;
                        break;
                      }
                    }
                    idx = g_preflush_ev_buf.nodes[idx].next;
                  }
                  if (all_unheard) {
                    idx = pf_head;
                    while (idx >= 0) {
                      uint8_t *nv = g_preflush_ev_buf.nodes[idx].nv;
                      if (nv && (nv[0x08] & 0x01u))
                        nv[0x08] &= (uint8_t)~0x01u;
                      idx = g_preflush_ev_buf.nodes[idx].next;
                    }
                    if (__builtin_expect(wall_t0 != 0, 0)) {
                      g_prof_emwu.n_incN++;
                      g_prof_emwu.n_filter_calls++;
                      g_prof_emwu.n_filter_rc1++;
                      g_prof_emwu.n_gctab_hit++;
                      g_prof_emwu.n_batch_fast++;
                    }
                    continue;
                  }
                }
                {
                  const char *ev_ptrs[32];
                  uint32_t ev_lens[32];
                  uint8_t *seen_nv[32];
                  size_t zc_count = 0u, n_seen = 0u;
                  int ovf = 0;
                  int32_t idx = pf_head;
                  while (idx >= 0) {
                    uint8_t *nv = g_preflush_ev_buf.nodes[idx].nv;
                    idx = g_preflush_ev_buf.nodes[idx].next;
                    if (!nv || !(nv[0x08] & 0x01u))
                      continue;
                    {
                      size_t s;
                      int dup = 0;
                      for (s = 0u; s < n_seen; s++) {
                        if (seen_nv[s] == nv) { dup = 1; break; }
                      }
                      if (dup) continue;
                      if (n_seen >= 32u) { ovf = 1; break; }
                      seen_nv[n_seen++] = nv;
                    }
                    if (!sj_ev_collect_nv_ptr(nv, ev_ptrs, ev_lens, &zc_count)) {
                      ovf = 1;
                      break;
                    }
                  }
                  if (!ovf) {
                    size_t s;
                    for (s = 0u; s < n_seen; s++)
                      seen_nv[s][0x08] &= (uint8_t)~0x01u;
                    if (__builtin_expect(wall_t0 != 0, 0)) g_prof_emwu.n_incN++;
                    if (zc_count == 0u)
                      continue;
                    {
                      uint8_t skip_mask[32];
                      size_t k, to_fire = 0u;
                      int frc;
                      uint32_t guid = *(const uint32_t *)(e + 0x08);
                      memset(skip_mask, 0, zc_count);
                      frc = sj_emwu_filter_preextracted_fast(
                          &batch, sb->sg, sb->br, sb->el, sg_br_ok,
                          ev_ptrs, ev_lens, zc_count, skip_mask);
                      if (frc < 0) {
                        if (__builtin_expect(wall_t0 != 0, 0)) g_prof_emwu.n_gctab_fb++;
                        frc = starvejit_filter_dirty_events_ex(
                            batch.L, batch.ents_idx, guid, sg_br_ok,
                            g_ev_stock_sg_mt, g_ev_stock_sg_islist_fn, g_ev_stock_brain_push_fn,
                            batch.brain_mt_cache, batch.brain_mt_state,
                            SJ_EV_BRAIN_MT_CACHE_MASK, ev_ptrs, ev_lens, zc_count, skip_mask,
                            g_ev_stock_es_mt);
                      } else if (__builtin_expect(wall_t0 != 0, 0)) {
                        g_prof_emwu.n_gctab_hit++;
                        g_prof_emwu.n_batch_fast++;
                      }
                      if (__builtin_expect(wall_t0 != 0, 0)) {
                        g_prof_emwu.n_filter_calls++;
                        if (frc == 1) g_prof_emwu.n_filter_rc1++;
                        else if (frc == 0) g_prof_emwu.n_filter_rc0++;
                        else g_prof_emwu.n_filter_rcm1++;
                      }
                      for (k = 0u; k < zc_count; k++) {
                        if (!skip_mask[k]) to_fire++;
                      }
                      if (to_fire > 0u) {
                        if (to_fire >= 2u) {
                          const char *f_ptrs[32];
                          uint32_t f_lens[32];
                          uint8_t f_skip[32];
                          size_t fn = 0u, a, b2;
                          for (k = 0u; k < zc_count; k++) {
                            if (!skip_mask[k]) {
                              f_ptrs[fn] = ev_ptrs[k];
                              f_lens[fn] = ev_lens[k];
                              f_skip[fn] = 0u;
                              fn++;
                            }
                          }
                          for (a = 1u; a < fn; a++) {
                            const char *tp = f_ptrs[a];
                            uint32_t tl = f_lens[a];
                            b2 = a;
                            while (b2 > 0u && strcmp(f_ptrs[b2 - 1u], tp) > 0) {
                              f_ptrs[b2] = f_ptrs[b2 - 1u];
                              f_lens[b2] = f_lens[b2 - 1u];
                              b2--;
                            }
                            f_ptrs[b2] = tp;
                            f_lens[b2] = tl;
                          }
                          sj_ent_fire_dirty_events_cold(sim0, guid, &batch, f_ptrs, f_lens,
                                                        f_skip, fn);
                        } else {
                          sj_ent_fire_dirty_events_cold(sim0, guid, &batch, ev_ptrs, ev_lens,
                                                        skip_mask, zc_count);
                        }
                      }
                    }
                    continue;
                  }
                }
              } else if (sb->st == 0u) {
                /* Side-buffer overflow or unhooked dirty path with zero listeners:
                   single-pass RB-tree clear (no 2nd walk, no Lua C-API!). */
                sj_ent_clear_all_event_bits_direct(e, NULL, node_count);
                if (__builtin_expect(wall_t0 != 0, 0)) {
                  g_prof_emwu.n_early_skip++;
                  g_prof_emwu.n_filter_calls++;
                  g_prof_emwu.n_filter_rc1++;
                  g_prof_emwu.n_gctab_hit++;
                  g_prof_emwu.n_batch_fast++;
                }
                continue;
              }
            }
            sj_ent_push_dirty_events_impl(e, c, &batch);
          }
          if (__builtin_expect(pt_col != 0, 0)) {
            g_prof_emwu.ns_filter += sj_prof_now_ns() - pt_col;
            g_prof_emwu.ev_cache_cnt = batch.ev_cache.cnt;
          }
          if (insts_heap) free(insts);
          if (subs_heap)  free(subs);
          goto emwu_batch_done;
        }
      }
    }
#endif
    for (i = 0; i < count; i++) {
      uint8_t *e = (uint8_t *)scratch[i];
      if (g_opt_net_wall_fast) {
        if (i + 4u < count) {
          __builtin_prefetch(scratch[i + 4u], 0, 1);
          if (scratch_c[i + 4u])
            __builtin_prefetch(scratch_c[i + 4u], 1, 1);
        }
      }
      if (e[0x1f4] == 0)
        sj_ent_push_dirty_events_impl(
            e, (g_opt_net_wall_fast && batch.release_gen == 0u) ? scratch_c[i] : NULL, &batch);
    }
#if defined(STARVEJIT_HAS_R12_TABLE_HELPERS) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
emwu_batch_done:
#endif
    sj_ev_batch_release(&batch);
  }

  /* Opt 74A: O(1) reset of pre-flush side-buffer when no re-entrant entries queued. */
  if (g_opt_emwu_preflush_r31 && g_preflush_ev_buf.ent_cnt > 0u && *q_beg == *q_end)
    sj_preflush_buf_reset_r31(&g_preflush_ev_buf);

  if (heap_buf) {
    free(scratch);
    free(scratch_c);
  }
  if (__builtin_expect(wall_t0 != 0, 0)) {
    uint64_t tot = sj_prof_now_ns() - wall_t0;
    if (tot >= 100000ULL) {
      fprintf(stderr,
              "[SJ_PROF_EMWU] tot=%luus scan=%luus col=%luus flt=%luus fire=%luus | "
              "raw=%u cnt=%u noq=%u nopend=%u | inc1=%u incN=%u mask=%u rbt=%u early=%u | "
              "flt_calls=%u rc1=%u rc0=%u rcm1=%u gcHit=%u gcFb=%u bFast=%u evC=%u | "
              "fire_ents=%u push_ev=%u | ev0=%s(%u)\n",
              (unsigned long)(tot / 1000ULL),
              (unsigned long)(g_prof_emwu.ns_scan / 1000ULL),
              (unsigned long)(g_prof_emwu.ns_collect / 1000ULL),
              (unsigned long)(g_prof_emwu.ns_filter / 1000ULL),
              (unsigned long)(g_prof_emwu.ns_fire / 1000ULL),
              g_prof_emwu.raw_n, g_prof_emwu.count,
              g_prof_emwu.skip_notinq, g_prof_emwu.skip_nopend,
              g_prof_emwu.n_inc1, g_prof_emwu.n_incN, g_prof_emwu.n_mask,
              g_prof_emwu.n_rbtree, g_prof_emwu.n_early_skip,
              g_prof_emwu.n_filter_calls, g_prof_emwu.n_filter_rc1,
              g_prof_emwu.n_filter_rc0, g_prof_emwu.n_filter_rcm1,
              g_prof_emwu.n_gctab_hit, g_prof_emwu.n_gctab_fb,
              g_prof_emwu.n_batch_fast, g_prof_emwu.ev_cache_cnt,
              g_prof_emwu.n_to_fire_ents, g_prof_emwu.n_push_ev,
              g_prof_emwu.sample_ev, g_prof_emwu.sample_ev_cnt);
    }
  }
}

static void sj_nv_clear_dirty_queue_hook(void *ent)
{
  void **p = *(void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
  void **end = *(void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_END);
  for (; p < end; p++) {
    if (*p == ent) *p = NULL;
  }
  sj_ent_cache_remove(ent);
}

static void sj_ent_dtor_hook(void *ent)
{
  sj_guid_mru_invalidate(ent);
  sj_ent_cache_remove(ent);
  g_orig_ent_dtor(ent);
  sj_guid_mru_invalidate(ent);
  sj_ent_cache_remove(ent);
}

static int install_opt_netvar(void)
{
  typedef struct SjNvVtblSpec {
    const char *name;
    uintptr_t vtbl_rva;
    uintptr_t sl_rva;
    uintptr_t set_rva;
    nv_lua_fn hook_sl;
    nv_lua_fn hook_set;
  } SjNvVtblSpec;

  static const SjNvVtblSpec specs[SJ_NV_NUM_TYPES] = {
    { "net_float",          DST_OFF_NV_VTBL_FLOAT,          DST_OFF_NV_SL_FLOAT,          DST_OFF_NV_SET_FLOAT,          sj_nv_sl_0,  sj_nv_set_0  },
    { "net_byte",           DST_OFF_NV_VTBL_BYTE,           DST_OFF_NV_SL_BYTE,           DST_OFF_NV_SET_BYTE,           sj_nv_sl_1,  sj_nv_set_1  },
    { "net_shortint",       DST_OFF_NV_VTBL_SHORTINT,       DST_OFF_NV_SL_SHORTINT,       DST_OFF_NV_SET_SHORTINT,       sj_nv_sl_2,  sj_nv_set_2  },
    { "net_ushortint",      DST_OFF_NV_VTBL_USHORTINT,      DST_OFF_NV_SL_USHORTINT,      DST_OFF_NV_SET_USHORTINT,      sj_nv_sl_3,  sj_nv_set_3  },
    { "net_int",            DST_OFF_NV_VTBL_INT,            DST_OFF_NV_SL_INT,            DST_OFF_NV_SET_INT,            sj_nv_sl_4,  sj_nv_set_4  },
    { "net_uint",           DST_OFF_NV_VTBL_UINT,           DST_OFF_NV_SL_UINT,           DST_OFF_NV_SET_UINT,           sj_nv_sl_5,  sj_nv_set_5  },
    { "net_bool",           DST_OFF_NV_VTBL_BOOL,           DST_OFF_NV_SL_BOOL,           DST_OFF_NV_SET_BOOL,           sj_nv_sl_6,  sj_nv_set_6  },
    { "net_hash",           DST_OFF_NV_VTBL_HASH,           DST_OFF_NV_SL_HASH,           DST_OFF_NV_SET_HASH,           sj_nv_sl_7,  sj_nv_set_7  },
    { "net_string",         DST_OFF_NV_VTBL_STRING,         DST_OFF_NV_SL_STRING,         DST_OFF_NV_SET_STRING,         sj_nv_sl_8,  sj_nv_set_8  },
    { "net_entity",         DST_OFF_NV_VTBL_ENTITY,         DST_OFF_NV_SL_ENTITY,         DST_OFF_NV_SET_ENTITY,         sj_nv_sl_9,  sj_nv_set_9  },
    { "net_tinybyte",       DST_OFF_NV_VTBL_TINYBYTE,       DST_OFF_NV_SL_TINYBYTE,       DST_OFF_NV_SET_TINYBYTE,       sj_nv_sl_10, sj_nv_set_10 },
    { "net_smallbyte",      DST_OFF_NV_VTBL_SMALLBYTE,      DST_OFF_NV_SL_SMALLBYTE,      DST_OFF_NV_SET_SMALLBYTE,      sj_nv_sl_11, sj_nv_set_11 },
    { "net_bytearray",      DST_OFF_NV_VTBL_BYTEARRAY,      DST_OFF_NV_SL_BYTEARRAY,      DST_OFF_NV_SET_BYTEARRAY,      sj_nv_sl_12, sj_nv_set_12 },
    { "net_ushortarray",    DST_OFF_NV_VTBL_USHORTARRAY,    DST_OFF_NV_SL_USHORTARRAY,    DST_OFF_NV_SET_USHORTARRAY,    sj_nv_sl_13, sj_nv_set_13 },
    { "net_smallbytearray", DST_OFF_NV_VTBL_SMALLBYTEARRAY, DST_OFF_NV_SL_SMALLBYTEARRAY, DST_OFF_NV_SET_SMALLBYTEARRAY, sj_nv_sl_14, sj_nv_set_14 },
  };

  /* Verified Build-765779 exact prologues and stolen-byte boundaries. */
  static const uint8_t p_ser[10] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54
  };
  static const uint8_t p_ser_lua[10] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55
  };
  static const uint8_t p_post_ser[9] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55
  };
  static const uint8_t p_pristine[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x48,0x89,0xfd,0x53,0x48,0x83,0xec,0x08,0x48,0x8b,0x15
  };
  static const uint8_t p_mark_all[15] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x53,0x48,0x8b,0xaf,0x90,0x01,0x00,0x00
  };
  static const uint8_t p_reg_nv[15] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x4c,0x8d,0xb7,0x80,0x01,0x00,0x00
  };
  static const uint8_t p_push_ev[10] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55
  };
  static const uint8_t p_wall_upd[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0xb9,0x07,0x03,0x00,0x00,0x48,0x8d,0x15,0x36,0xdb
  };
  static const uint8_t p_dtor[11] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x53,0x48,0x89,0xfb
  };
  static const uint8_t p_clr_q[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8b,0x15,0xdd,0x9e,0x3e,0x00,0x48,0x8b,0x05,0xce,0x9e
  };
  /* Confirm ClearNetVarOwners (0x1a99b0) still unconditionally tail-jumps to 0x196db0. */
  static const uint8_t p_clr_own_tail[5] = {
    0xe9,0xb9,0xd3,0xfe,0xff
  };

  int i;
  for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
    if (!opt_verify_vtable_slot(specs[i].vtbl_rva + 0x38, specs[i].sl_rva, specs[i].name) ||
        !opt_verify_vtable_slot(specs[i].vtbl_rva + 0x40, specs[i].set_rva, specs[i].name))
      return 0;
  }

  if (!opt_verify_bytes(DST_OFF_ENT_SERIALIZE, p_ser, sizeof(p_ser), "ent_serialize") ||
      !opt_verify_bytes(DST_OFF_ENT_SERIALIZE_LUA, p_ser_lua, sizeof(p_ser_lua), "ent_serialize_lua") ||
      !opt_verify_bytes(DST_OFF_ENT_POST_SERIALIZE, p_post_ser, sizeof(p_post_ser), "ent_post_serialize") ||
      !opt_verify_bytes(DST_OFF_ENT_SET_PRISTINE, p_pristine, sizeof(p_pristine), "ent_set_pristine") ||
      !opt_verify_bytes(DST_OFF_ENT_MARK_ALL_DIRTY, p_mark_all, sizeof(p_mark_all), "ent_mark_all_dirty") ||
      !opt_verify_bytes(DST_OFF_ENT_REGISTER_NV, p_reg_nv, sizeof(p_reg_nv), "ent_register_nv") ||
      !opt_verify_bytes(DST_OFF_ENT_PUSH_DIRTY_EV, p_push_ev, sizeof(p_push_ev), "ent_push_dirty_ev") ||
      !opt_verify_bytes(DST_OFF_NET_COMP_WALL_UPDATE, p_wall_upd, sizeof(p_wall_upd), "net_comp_wall_update") ||
      !opt_verify_bytes(DST_OFF_ENT_DTOR, p_dtor, sizeof(p_dtor), "ent_dtor") ||
      !opt_verify_bytes(DST_OFF_NV_CLEAR_DIRTY_QUEUE, p_clr_q, sizeof(p_clr_q), "nv_clear_dirty_queue") ||
      !opt_verify_bytes(DST_OFF_ENT_CLEAR_NV_OWNERS + 0x42, p_clr_own_tail, sizeof(p_clr_own_tail), "ent_clear_nv_owners_tail"))
    return 0;

  void *o_ser = NULL, *o_ser_lua = NULL, *o_post = NULL, *o_prist = NULL;
  void *o_mark = NULL, *o_reg = NULL, *o_push = NULL, *o_dtor = NULL;

  if (!opt_install_callorig(DST_OFF_ENT_SERIALIZE, p_ser, 6, (void *)sj_ent_serialize_hook, &o_ser, "ent_serialize") ||
      !opt_install_callorig(DST_OFF_ENT_SERIALIZE_LUA, p_ser_lua, 6, (void *)sj_ent_serialize_lua_hook, &o_ser_lua, "ent_serialize_lua") ||
      !opt_install_callorig(DST_OFF_ENT_POST_SERIALIZE, p_post_ser, 5, (void *)sj_ent_post_serialize_hook, &o_post, "ent_post_serialize") ||
      !opt_install_callorig(DST_OFF_ENT_SET_PRISTINE, p_pristine, 5, (void *)sj_ent_set_pristine_hook, &o_prist, "ent_set_pristine") ||
      !opt_install_callorig(DST_OFF_ENT_MARK_ALL_DIRTY, p_mark_all, 11, (void *)sj_ent_mark_all_dirty_hook, &o_mark, "ent_mark_all_dirty") ||
      !opt_install_callorig(DST_OFF_ENT_REGISTER_NV, p_reg_nv, 11, (void *)sj_ent_register_nv_hook, &o_reg, "ent_register_nv") ||
      !opt_install_callorig(DST_OFF_ENT_PUSH_DIRTY_EV, p_push_ev, 6, (void *)sj_ent_push_dirty_events_hook, &o_push, "ent_push_dirty_ev") ||
      !opt_install_callorig(DST_OFF_ENT_DTOR, p_dtor, 7, (void *)sj_ent_dtor_hook, &o_dtor, "ent_dtor") ||
      !opt_install_dropin(DST_OFF_NET_COMP_WALL_UPDATE, p_wall_upd, sizeof(p_wall_upd), (void *)sj_net_comp_wall_update_hook, "net_comp_wall_update") ||
      !opt_install_dropin(DST_OFF_NV_CLEAR_DIRTY_QUEUE, p_clr_q, sizeof(p_clr_q), (void *)sj_nv_clear_dirty_queue_hook, "nv_clear_dirty_queue"))
    return 0;

  g_orig_ent_serialize      = (ent_ser_fn)o_ser;
  g_orig_ent_serialize_lua  = (ent_ser_lua_fn)o_ser_lua;
  g_orig_ent_post_serialize = (ent_void_fn)o_post;
  g_orig_ent_set_pristine   = (ent_void_fn)o_prist;
  g_orig_ent_mark_all_dirty = (ent_void_fn)o_mark;
  g_orig_ent_register_nv    = (ent_reg_nv_fn)o_reg;
  g_ent_register_nv_hooked  = 1;
  g_orig_ent_push_dirty_ev  = (ent_void_fn)o_push;
  g_orig_ent_dtor           = (ent_void_fn)o_dtor;
  g_opt_ent_dtor_hooked     = 1;

  for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
    void *old_sl = NULL, *old_set = NULL;
    if (!opt_patch_vtable_slot(specs[i].vtbl_rva + 0x38, specs[i].sl_rva,
                               (void *)specs[i].hook_sl, &old_sl, specs[i].name) ||
        !opt_patch_vtable_slot(specs[i].vtbl_rva + 0x40, specs[i].set_rva,
                               (void *)specs[i].hook_set, &old_set, specs[i].name))
      return 0;
    g_orig_nv_set_local[i] = (nv_lua_fn)old_sl;
    g_orig_nv_set[i]       = (nv_lua_fn)old_set;
  }

  return 1;
}

/* =========================================================================
** Opt 11: cNetworkTileChunk::Serialize Unchanged Chunk Fast-Path
** ========================================================================= */

typedef int (*tc_serialize_fn)(void *chunk, void *sp);
static tc_serialize_fn g_orig_tilechunk_serialize = NULL;

/* Out-of-band SendConstruction cache-invalidation set (replaces cached[0] ^= 1u
   so construction-only serialization never collides with a valid uint16_t tile). */
#define SJ_TC_INVALID_SLOTS 4096u
#define SJ_TC_INVALID_MASK  (SJ_TC_INVALID_SLOTS - 1u)
static uintptr_t g_tc_invalid_slots[SJ_TC_INVALID_SLOTS];
static uint32_t  g_tc_invalid_cnt = 0u;
static uint8_t   g_tc_invalid_all = 0u;

static void sj_tc_invalid_clear_all(void)
{
  if (g_tc_invalid_cnt != 0u || g_tc_invalid_all != 0u) {
    memset(g_tc_invalid_slots, 0, sizeof(g_tc_invalid_slots));
    g_tc_invalid_cnt = 0u;
    g_tc_invalid_all = 0u;
  }
}

static inline uint32_t sj_tc_invalid_hash(uintptr_t k)
{
  return (uint32_t)(((k >> 5) ^ (k >> 14)) & SJ_TC_INVALID_MASK);
}

static int sj_tc_invalid_contains(const void *chunk)
{
  uintptr_t k = (uintptr_t)chunk;
  uint32_t idx, n;
  if (g_tc_invalid_all)
    return 1;
  if (k <= 1u || g_tc_invalid_cnt == 0u)
    return 0;
  idx = sj_tc_invalid_hash(k);
  for (n = 0u; n < SJ_TC_INVALID_SLOTS; n++) {
    uintptr_t s = g_tc_invalid_slots[idx];
    if (s == k)
      return 1;
    if (s == 0u)
      return 0;
    idx = (idx + 1u) & SJ_TC_INVALID_MASK;
  }
  return 0;
}

static void sj_tc_invalid_add(const void *chunk)
{
  uintptr_t k = (uintptr_t)chunk;
  uint32_t idx, n, tomb = SJ_TC_INVALID_SLOTS;
  if (k <= 1u || g_tc_invalid_all)
    return;
  idx = sj_tc_invalid_hash(k);
  for (n = 0u; n < SJ_TC_INVALID_SLOTS; n++) {
    uintptr_t s = g_tc_invalid_slots[idx];
    if (s == k)
      return;
    if (s == 1u) {
      if (tomb == SJ_TC_INVALID_SLOTS)
        tomb = idx;
    } else if (s == 0u) {
      if (g_tc_invalid_cnt >= (SJ_TC_INVALID_SLOTS * 3u) / 4u) {
        g_tc_invalid_all = 1u;
        return;
      }
      if (tomb != SJ_TC_INVALID_SLOTS)
        g_tc_invalid_slots[tomb] = k;
      else
        g_tc_invalid_slots[idx] = k;
      g_tc_invalid_cnt++;
      return;
    }
    idx = (idx + 1u) & SJ_TC_INVALID_MASK;
  }
  g_tc_invalid_all = 1u;
}

static void sj_tc_invalid_remove(const void *chunk)
{
  uintptr_t k = (uintptr_t)chunk;
  uint32_t idx, n;
  if (k <= 1u || g_tc_invalid_all || g_tc_invalid_cnt == 0u)
    return;
  idx = sj_tc_invalid_hash(k);
  for (n = 0u; n < SJ_TC_INVALID_SLOTS; n++) {
    uintptr_t s = g_tc_invalid_slots[idx];
    if (s == k) {
      g_tc_invalid_slots[idx] = 1u;
      g_tc_invalid_cnt--;
      if (g_tc_invalid_cnt == 0u)
        memset(g_tc_invalid_slots, 0, sizeof(g_tc_invalid_slots));
      return;
    }
    if (s == 0u)
      return;
    idx = (idx + 1u) & SJ_TC_INVALID_MASK;
  }
}

static int sj_tilechunk_serialize_hook(void *chunk, void *sp)
{
  typedef void (*bs_write_bits_fn)(void *bs, const void *in,
                                   uint32_t nbits, uint8_t right_aligned);
  uint8_t *c = (uint8_t *)chunk;
  uint8_t *s = (uint8_t *)sp;
  uint8_t *grid = *(uint8_t **)(c + 0x1a8);
  uint16_t *cached = *(uint16_t **)(c + 0x1b8);
  uint8_t *sp_last = *(uint8_t **)(s + 0x120);
  uint8_t *chunk_last = c + 0x50;
  int cache_valid = 1;

  if (!grid || !cached)
    return g_orig_tilechunk_serialize(chunk, sp);

  int32_t w = *(const int32_t *)(grid + 0x08);
  int32_t h = *(const int32_t *)(grid + 0x0c);
  int32_t grid_w = *(const int32_t *)(grid + 0x10);
  const uint16_t *tiles = *(const uint16_t *const *)(grid + 0x18);
  if (!tiles || w <= 0 || h <= 0 || grid_w <= 0)
    return g_orig_tilechunk_serialize(chunk, sp);

  if (__builtin_expect(g_tc_invalid_cnt != 0u || g_tc_invalid_all != 0u, 0)) {
    if (sj_tc_invalid_contains(chunk))
      cache_valid = 0;
  }

  int32_t cx = *(const int32_t *)(c + 0x19c);
  int32_t cy = *(const int32_t *)(c + 0x1a0);
  int64_t off = (int64_t)(cy * grid_w * h) + (int64_t)(cx * w);
  const uint16_t *src = tiles + off;
  const uint16_t *dst = cached;
  size_t row_bytes = (size_t)w * sizeof(uint16_t);
  int32_t r;
  int same = cache_valid;

  if (same) {
    for (r = 0; r < h; r++) {
      if (memcmp(dst, src, row_bytes) != 0) {
        same = 0;
        break;
      }
      dst += w;
      src += grid_w;
    }
  }

  if (!same) {
    int rc = g_orig_tilechunk_serialize(chunk, sp);
    /* Race guard: if SendConstruction (sp_last != chunk_last) serialized a
       modified chunk before SerializeOnTick updated chunk+0x50, mark chunk's
       cache out-of-band invalid so the next SerializeOnTick broadcasts cleanly
       without mutating cached[0] or colliding with any uint16_t tile value. */
    if (sp_last != chunk_last) {
      if (*(const uint32_t *)chunk_last > 0u || !cache_valid)
        sj_tc_invalid_add(chunk);
    } else if (__builtin_expect(!cache_valid, 0)) {
      sj_tc_invalid_remove(chunk);
    }
    return rc;
  }

  if (sp_last && *(const uint32_t *)sp_last > 0)
    return 5; /* RM3SR_DO_NOT_SERIALIZE */

  uint32_t cached_bits = *(const uint32_t *)chunk_last;
  if (cached_bits > 0) {
    const void *cached_data = *(const void *const *)(chunk_last + 0x10);
    if (cached_data) {
#ifdef STARVEJIT_OPT_UNIT_TEST
      bs_write_bits_fn wfn = g_ut_bs_write_bits
          ? g_ut_bs_write_bits
          : (bs_write_bits_fn)(g_opt_pie + DST_OFF_BS_WRITE_BITS);
#else
      bs_write_bits_fn wfn = (bs_write_bits_fn)(g_opt_pie + DST_OFF_BS_WRITE_BITS);
#endif
      *(uint32_t *)(s + 0x134) = 3u;
      *(uint32_t *)(s + 0x13c) = 0u;
      wfn(sp, cached_data, cached_bits, 0);
      return 0; /* RM3SR_BROADCAST_IDENTICALLY */
    }
  }

  return g_orig_tilechunk_serialize(chunk, sp);
}

static int install_opt_tilechunk(void)
{
  static const uint8_t p_tc[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x49,0x89,0xf6,0x41,0x55,0x41,0x54,0x55
  };
  void *old_fn = NULL;

  if (!opt_verify_vtable_slot(DST_OFF_TC_SERIALIZE_SLOT, DST_OFF_TC_SERIALIZE_FN, "tilechunk_serialize") ||
      !opt_verify_bytes(DST_OFF_TC_SERIALIZE_FN, p_tc, sizeof(p_tc), "tilechunk_serialize"))
    return 0;

  if (!opt_patch_vtable_slot(DST_OFF_TC_SERIALIZE_SLOT, DST_OFF_TC_SERIALIZE_FN,
                             (void *)sj_tilechunk_serialize_hook, &old_fn,
                             "tilechunk_serialize"))
    return 0;

  g_orig_tilechunk_serialize = (tc_serialize_fn)old_fn;
  return 1;
}

/* =========================================================================
** Opt 12: Safe Headless AnimState Micro-Nops
** ========================================================================= */

static int install_opt_anim(void)
{
  static const uint8_t p_haunt[16] = {
    0xf3,0x0f,0x1e,0xfa, 0xf3,0x0f,0x10,0x8f,0xe8,0x00,0x00,0x00, 0x0f,0x28,0xd0,0xf3
  };
  static const uint8_t p_cs_build[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x45,0x31,0xc0,0x55,0x53,0x48, 0x83,0xec,0x20,0x64
  };
  static const uint8_t patch_ret[5] = {
    0xf3,0x0f,0x1e,0xfa, 0xc3
  };
  static const uint8_t patch_ret0[7] = {
    0xf3,0x0f,0x1e,0xfa, 0x31,0xc0,0xc3
  };

  if (!opt_verify_bytes(DST_OFF_ANIM_UPDATE_HAUNT, p_haunt, sizeof(p_haunt), "anim_update_haunt") ||
      !opt_verify_bytes(DST_OFF_ANIM_CHECK_CS_BUILD, p_cs_build, sizeof(p_cs_build), "anim_check_cs_build"))
    return 0;

  return opt_patch_code_bytes(DST_OFF_ANIM_UPDATE_HAUNT, p_haunt, sizeof(p_haunt),
                              patch_ret, sizeof(patch_ret), "anim_update_haunt") &&
         opt_patch_code_bytes(DST_OFF_ANIM_CHECK_CS_BUILD, p_cs_build, sizeof(p_cs_build),
                              patch_ret0, sizeof(patch_ret0), "anim_check_cs_build");
}

