/*
** StarveJIT Win64 DST Client-Only Render & Network Optimizations (build 765779)
**
** Shared simulation, Bullet physics, SpatialHash/FindEntities, Luna thunk,
** Direct-Bridge, mmap ZIP/zlib, AnimCache, NetVar, and RM3 optimizations are
** unified in sj_dst_opt_win64_server.c (sj_dst_opt_win64_engine_init).
**
** This module installs ONLY client-exclusive hooks into
** dontstarve_steam_x64.exe (build 765779, ImageBase 0x140000000):
**
**   Opt 3: Client strictly-FIFO frame-budgeted OnFramePacket pacing (atomic
**          CONSTRUCT..SERIALIZE per packet + packet-boundary pacing + PhysDefer)
**   Opt 7: 100%-bit-identical Bloom Occluder Culling
**   Opt 8: Shader Uniform Cache + FastAnim Bone Trim
**
** Call sj_dst_opt_win64_engine_init() FIRST, then sj_dst_opt_win64_install().
**
** Environment toggles:
**   STARVEJIT_DST_ENGINE_OPT=0            Disable all Win64 engine hooks
**   STARVEJIT_DST_CLIENT_NET_BUDGET_MS=N  Opt 3 budget in ms (default 5.0; 0 disables)
**   STARVEJIT_DST_OPT_BLOOM_CULL=0        Disable Opt 7 (Bloom occluder culling)
**   STARVEJIT_DST_OPT_UNIFORM_CACHE=0     Disable Opt 8 (Shader uniform cache)
*/

#ifndef SJ_DST_OPT_WIN64_H
#define SJ_DST_OPT_WIN64_H

#include <stdint.h>

struct lua_State;

typedef void (*sj_dst_opt_log_fn)(const char *fmt, ...);

/* Install verified Win64 DST Client engine optimizations.
   No-ops cleanly when !is_client or STARVEJIT_DST_ENGINE_OPT=0. */
void sj_dst_opt_win64_install(uintptr_t exe_base, int is_client,
                              sj_dst_opt_log_fn log_fn);

/* Clear cached Lua/cSimulation pointers and abort any active paced RM3 packet
   when a Lua state closes (prevents UAF across StartNextInstance / shard switches). */
void sj_dst_opt_win64_on_lua_close(struct lua_State *L);

/* Restore DrawAnimFrame (0x0f30e0) 5-byte prologue before loading native client
   animation-interpolation FFI plugins (e.g. workshop-3844633071 dst_animation_tween)
   that verify DrawAnimFrame's untouched 10-byte prologue at initialization. */
void sj_dst_opt_win64_yield_draw_anim_frame(void);

#endif /* SJ_DST_OPT_WIN64_H */
