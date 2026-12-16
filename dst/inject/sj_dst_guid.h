/* Numeric Ents keys follow the VM's positive array range and number hash.
** Never hold a result pointer across Lua calls or a table resize. */
#ifndef SJ_DST_GUID_H
#define SJ_DST_GUID_H

#include <stdint.h>
#include <string.h>

static inline uint32_t sj_guid_remainder(uint32_t n, uint64_t inv, uint32_t divisor)
{
  uint64_t low = inv * n;
  return (uint32_t)(((__uint128_t)low * divisor) >> 64);
}

#ifndef STARVEJIT_OPT_UNIT_TEST
#include "lj_tab.h"

/* lua_createtable may run a finalizer that rebinds Ents or resizes it.
** Root the selected source until allocation completes. The caller can
** then read its current slots without calling Lua during the gather. */
static inline void sj_guid_new_result(lua_State *L, const GCtab *source, int n)
{
  settabV(L, L->top, (GCtab *)source);
  L->top++;
  lua_createtable(L, n, 0);
  L->top[-2] = L->top[-1];
  L->top--;
}

static inline const Node *sj_guid_hash(const GCtab *t, const TValue *key,
                                       uint64_t inv, uint32_t divisor)
{
  /* The cached reciprocal belongs to a specific hash size. A callback may
  ** resize the table in the middle of a batch, including shrinking it. */
  if (divisor == (t->hmask | 1u)) {
    uint32_t slot = sj_guid_remainder(key->u32.lo + key->u32.hi, inv, divisor);
    return &noderef(t->node)[slot];
  }
  return hashnum(t, key);
}

static inline cTValue *sj_lj_tab_getu32_fastmod(const GCtab *t, uint32_t k,
                                                uint64_t inv, uint32_t divisor)
{
  TValue key;
  const Node *n;
  if (!t) return NULL;
  if (inarray(t, k)) return arrayslot(t, k);
  key.n = (lua_Number)k;
  n = sj_guid_hash(t, &key, inv, divisor);
  do {
    if (tvisnum(&n->key) && n->key.n == key.n)
      return &n->val;
  } while ((n = nextnode(n)));
  return NULL;
}

static inline cTValue *sj_lj_tab_getu32_fast(const GCtab *t, uint32_t k)
{
  return sj_lj_tab_getu32_fastmod(t, k, 0, 0);
}

/* A mod can replace Ents, the registry metatable, or even an integer
** registry slot while the old object is still alive. Direct calls cannot
** allocate or invoke __index. Only cache references to the interned keys,
** then resolve and validate the current values before the first mutation. */
static inline GCstr *sj_binding_key(lua_State *L, int ref, const char *name)
{
  cTValue *key;
  size_t len;
  if (ref <= 0 || !name || !tvistab(registry(L))) return NULL;
  key = sj_lj_tab_getu32_fast(tabV(registry(L)), (uint32_t)ref);
  if (!key || !tvisstr(key)) return NULL;
  len = strlen(name);
  return strV(key)->len == len && memcmp(strVdata(key), name, len) == 0
      ? strV(key) : NULL;
}

static inline cTValue *sj_binding_raw(const GCtab *t, const GCstr *key)
{
  const Node *n;
  if (!t || !key || !t->hmask) return NULL;
  n = hashstr(t, key);
  do {
    if (tvisstr(&n->key) && strV(&n->key) == key) return &n->val;
    n = nextnode(n);
  } while (n);
  return NULL;
}

static inline GCtab *sj_current_plain_ents(lua_State *L, int ents_key_ref)
{
  cTValue *v = sj_binding_raw(tabref(L->env), sj_binding_key(L, ents_key_ref, "Ents"));
  return v && tvistab(v) && !tabref(tabV(v)->metatable) ? tabV(v) : NULL;
}

static inline int sj_binding_matches_mt(lua_State *L, int ref, const GCstr *key)
{
  cTValue *actual, *cached;
  if (ref <= 0 || !key || !tvistab(registry(L))) return 0;
  actual = sj_binding_raw(tabV(registry(L)), key);
  cached = sj_lj_tab_getu32_fast(tabV(registry(L)), (uint32_t)ref);
  return actual && tvistab(actual) && cached && actual->u64 == cached->u64;
}

#endif
#endif
