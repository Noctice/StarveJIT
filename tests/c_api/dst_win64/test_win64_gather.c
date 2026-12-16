/* Run the production Win64 gather through both a synthetic spatial cell and
   a mock native vector. Compare every result, including after rebinding Ents.
 */
#include "lualib.h"
#include "sj_dst_opt_win64_server.c"
#include <assert.h>
#define N 1504
static uint8_t ent[N][0x220], sim[0x100], em[0x240], sh[0x50];
static void *ents[N], *proxy = sim;
static SjMsvcSpatialCell cell;
static void tags(SjMsvcTagSet *t) { memset(t, 0, sizeof(*t)); }
static uint8_t has(const SjMsvcTagSet *t, const SjHashedStr *s) { return 1; }
static void reserve(SjMsvcPtrVec *v, size_t n) {}
static void release(void *p) {}
static void find(void *em, const float *p, float r, const SjMsvcTagSet *a,
                 const SjMsvcTagSet *b, const SjMsvcTagSet *c,
                 SjMsvcPtrVec *v) {
  *v = cell.ents;
}
int main(void) {
  g_srv_tagset_ctor = tags;
  g_srv_tagset_dtor = tags;
  g_srv_tagset_has = has;
  g_srv_vec_reserve = reserve;
  g_srv_klei_free = release;
  g_srv_entmgr_find = find;
  lua_State *L = luaL_newstate();
  luaL_openlibs(L);
  *(void **)(sim + 0x78) = em;
  *(void **)(em + 0x208) = sh;
  *(SjMsvcSpatialCell **)(sh + 8) = &cell;
  *(SjMsvcSpatialCell **)(sh + 16) = &cell + 1;
  *(float *)(sh + 0x38) = 10;
  cell.ents.begin = ents;
  cell.ents.end = cell.ents.cap = ents + N;
  lua_newtable(L);
  for (int i = 0; i < N; ++i) {
    ents[i] = ent[i];
    *(uint32_t *)(ent[i] + 8) = 100000 + i;
    *(float *)(ent[i] + 0x200) = i * .001f;
    lua_newtable(L);
    lua_pushinteger(L, 100000 + i);
    lua_setfield(L, -2, "GUID");
    lua_rawseti(L, -2, 100000 + i);
  }
  lua_setglobal(L, "Ents");
  for (int cached = 0; cached < 3; ++cached)
    for (int fallback = 0; fallback < 2; fallback++) {
      *(void **)(em + 0x208) = fallback ? NULL : sh;
      printf("fallback=%d ", fallback);
      lua_settop(L, 0);
      if (cached)
        sj_srv_warm_lua_caches(L);
      if (cached == 2) {
        lua_newtable(L);
        for (int j = 0; j < N; ++j) {
          lua_newtable(L);
          lua_pushinteger(L, 200000 + j);
          lua_setfield(L, -2, "GUID");
          lua_rawseti(L, -2, 100000 + j);
        }
        lua_setglobal(L, "Ents");
        lua_gc(L, LUA_GCCOLLECT, 0);
      }
      lua_pushnumber(L, 0);
      lua_pushnumber(L, 0);
      lua_pushnumber(L, 0);
      lua_pushnumber(L, 3);
      int rc = sj_srv_sim_find_entities_impl(&proxy, L, 0);
      int count = 0;
      for (int i = 0; i < N; ++i) {
        lua_rawgeti(L, -1, i + 1);
        if (lua_istable(L, -1)) {
          lua_getfield(L, -1, "GUID");
          count += lua_tointeger(L, -1) == (cached == 2 ? 200000 : 100000) + i;
          lua_pop(L, 1);
        }
        lua_pop(L, 1);
      }
      printf("cached=%d rc=%d expected=%d correct=%d\n", cached, rc, N, count);
      assert(rc == 1 && count == N);
    }
  /* Registry replacement must reject the direct CreateEntity path before
     it can touch the native allocator. No game functions in this test. */
  lua_newtable(L);
  lua_setfield(L, LUA_REGISTRYINDEX, "Entity");
  sj_srv_warm_lua_caches(L);
  GCstr *key = sj_binding_key(L, g_srv_entity_hi_ref, "Entity");
  assert(key && sj_binding_matches_mt(L, g_srv_ent_mt_ref, key));
  lua_newtable(L);
  lua_setfield(L, LUA_REGISTRYINDEX, "Entity");
  assert(!sj_binding_matches_mt(L, g_srv_ent_mt_ref, key));
  *(uint32_t *)(em + 8) = 100000;
  assert(!sj_srv_dir_sim_create_entity_r28(&proxy, L));
  lua_close(L);
  puts("WIN_GATHER_OK");
  return 0;
}
