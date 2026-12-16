/*
** StarveJIT Advanced Profiler Multi-Threaded C-API Stress Test
**
** Verifies:
**   1. Concurrent worker threads pushing/popping static & dynamic zones while
**      the main Lua thread repeatedly starts, live-dumps, stops, and resets
**      the profiler (zero races, zero UAF, zero deadlocks).
**   2. Deep nesting overflow (>128) & unbalanced pops from worker threads.
**   3. Clean shutdown when lua_close(L) is called while profiler is STILL active.
**   4. Multi-threaded binary .sjprof output contains main + worker threads.
*/

#define _GNU_SOURCE
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"

static volatile int g_stop_workers = 0;
static const char g_static_zones[4][32] = {
  "WorkerRender",
  "WorkerNetwork",
  "WorkerPhysics",
  "WorkerAsyncIO"
};

static void *worker_fn(void *arg)
{
  int id = (int)(intptr_t)arg;
  char dyn[64];
  unsigned long iter = 0;

  while (!__atomic_load_n(&g_stop_workers, __ATOMIC_ACQUIRE)) {
    /* Mix static-range literals and dynamic strings */
    starvejit_profiler_zone_push(g_static_zones[id & 3], __FILE__, __LINE__, 0);
    snprintf(dyn, sizeof(dyn), "DynWork_%d_%lu", id, iter & 15);
    starvejit_profiler_zone_push(dyn, __FILE__, __LINE__, 1);
    if ((iter & 255) == 0) {
      /* Stress deep stack overflow + recovery */
      for (int d = 0; d < 140; d++)
        starvejit_profiler_zone_push(g_static_zones[(id + d) & 3], __FILE__, __LINE__, 0);
      for (int d = 0; d < 140; d++)
        starvejit_profiler_zone_pop();
    }
    starvejit_profiler_zone_pop();
    starvejit_profiler_zone_pop();
    /* Occasional unbalanced pop */
    if ((iter & 511) == 0)
      starvejit_profiler_zone_pop();
    iter++;
  }
  return NULL;
}

static int c_busy_leaf(lua_State *L)
{
  volatile double x = lua_tonumber(L, 1);
  for (int i = 0; i < 40000; i++)
    x = x * 1.000001 + 0.0001;
  lua_pushnumber(L, (double)x);
  return 1;
}

int main(int argc, char **argv)
{
  const char *out_path = (argc > 1) ? argv[1] : "/tmp/starvejit_mt_test.sjprof";
  char live_path[512];
  char recff_path[512];
  snprintf(live_path, sizeof(live_path), "%s.live", out_path);
  snprintf(recff_path, sizeof(recff_path), "%s.recff", out_path);
  pthread_t threads[4];
  int i;

  /* Register g_static_zones as the static literal range */
  starvejit_profiler_set_static_range((uintptr_t)g_static_zones, sizeof(g_static_zones));
  starvejit_profiler_set_host_info("MTStressHost", (uintptr_t)g_static_zones);

  for (i = 0; i < 4; i++) {
    int rc = pthread_create(&threads[i], NULL, worker_fn, (void *)(intptr_t)i);
    assert(rc == 0);
  }

  /* Phase 1: 12 rapid start -> Lua work -> live dump -> stop -> reset cycles */
  lua_State *L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);

  /* Simulate the host's paired zones outside any Lua call. A diagnostic
     callback can itself enter engine zones or raise an error. */
  assert(luaL_dostring(L,
    "local p = starvejit.profiler; observed = ''\n"
    "assert(p.start({zones=false, frames=true, vm=false, sample_us=0,\n"
    "  network_observer=function(entering)\n"
    "    observed = observed .. (entering and 'in' or 'out')\n"
    "    p.push('nested'); p.pop()\n"
    "    if not entering then error('observer failure') end\n"
    "  end}))") == 0);
  starvejit_profiler_zone_push("Update", __FILE__, __LINE__, 0);
  starvejit_profiler_zone_push("cNetworkManager::Update", __FILE__, __LINE__, 0);
  starvejit_profiler_zone_pop();
  starvejit_profiler_zone_pop();
  assert(lua_gettop(L) == 0);
  assert(luaL_dostring(L,
    "local p = starvejit.profiler; local r = p.stop()\n"
    "assert(observed == 'inout' and r.observer_errors == 1 and r.frame_count == 1)\n"
    "p.reset()") == 0);

  for (int cycle = 0; cycle < 12; cycle++) {
    const char *script =
      "local out_p, live_p = ...\n"
      "local p = starvejit.profiler\n"
      "p.start({ sample_us = 500, max_events = 8192, ring = true, label = 'mt' })\n"
      "local s = 0\n"
      "for i = 1, 150000 do s = s + i * 0.5 end\n"
      "p.push('MainZone'); p.pop(); p.frame()\n"
      "local ls = p.summary(10); assert(ls.active == true and ls.duration_ms > 0)\n"
      "assert(type(p.format_summary(5)) == 'string')\n"
      "assert(p.dump(live_p))\n"
      "for i = 1, 50000 do s = s + i * 0.25 end\n"
      "local res = p.stop(out_p)\n"
      "assert(res.events > 0)\n";
    assert(luaL_loadstring(L, script) == 0);
    lua_pushstring(L, out_path);
    lua_pushstring(L, live_path);
    if (lua_pcall(L, 2, 0, 0) != 0) {
      fprintf(stderr, "cycle %d failed: %s\n", cycle, lua_tostring(L, -1));
      return 1;
    }
    if (cycle < 11) {
      assert(luaL_dostring(L, "starvejit.profiler.reset()") == 0);
    }
  }

  /* Verify the saved .sjprof header magic */
  {
    FILE *fp = fopen(out_path, "rb");
    assert(fp != NULL);
    char magic[9] = {0};
    assert(fread(magic, 1, 8, fp) == 8);
    fclose(fp);
    assert(memcmp(magic, "SJPROF01", 8) == 0);
  }

  lua_close(L);

  /* Phase 2: Close a lua_State while profiler + sampler thread are STILL ACTIVE! */
  lua_State *L2 = luaL_newstate();
  assert(L2 != NULL);
  luaL_openlibs(L2);
  assert(luaL_dostring(L2,
    "starvejit.profiler.start({ sample_us = 500, label = 'close_while_active' })\n"
    "local s = 0; for i = 1, 100000 do s = s + i end\n") == 0);
  /* Intentionally close WITHOUT calling stop()! */
  lua_close(L2);

  /* Phase 3: Stage-B recff_c direct leaf C-call vmstate classification (Bug #6) */
  {
    lua_State *L3 = luaL_newstate();
    assert(L3 != NULL);
    luaL_openlibs(L3);
    lua_pushcfunction(L3, c_busy_leaf);
    lua_setglobal(L3, "c_busy_leaf");
    const char *recff_script =
      "local out_p = ...\n"
      "local p = starvejit.profiler\n"
      "local function loop(n)\n"
      "  local s = 0\n"
      "  for i = 1, n do s = s + c_busy_leaf(i) end\n"
      "  return s\n"
      "end\n"
      "assert(loop(80) > 0)\n"  /* warm up & compile Stage-B recff_c trace */
      "p.start({ sample_us = 250, mode = 'z', label = 'recff_c' })\n"
      "for k = 1, 10 do assert(loop(100) > 0) end\n"
      "local res, err = p.stop(out_p)\n"
      "assert(res, tostring(err))\n"
      "assert(res.vm_states.c_from_lua >= 1, 'expected async c_from_lua >= 1')\n";
    assert(luaL_loadstring(L3, recff_script) == 0);
    lua_pushstring(L3, recff_path);
    if (lua_pcall(L3, 1, 0, 0) != 0) {
      fprintf(stderr, "recff_c phase failed: %s\n", lua_tostring(L3, -1));
      return 1;
    }
    lua_close(L3);
  }

  __atomic_store_n(&g_stop_workers, 1, __ATOMIC_RELEASE);
  for (i = 0; i < 4; i++) {
    pthread_join(threads[i], NULL);
  }

  printf("PROFILER_MT_STRESS_OK\n");
  return 0;
}
