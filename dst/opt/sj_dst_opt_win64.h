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
**   RenderbufferRelease: let DST retire primary depth/stencil buffers through its resource manager
**   AnimMeshCache: local-space mesh baking in place of FastAnim (default on)
**
** Call sj_dst_opt_win64_engine_init() FIRST, then sj_dst_opt_win64_install().
**
** Environment toggles:
**   STARVEJIT_DST_ENGINE_OPT=0            Disable all Win64 engine hooks
**   STARVEJIT_DST_CLIENT_NET_BUDGET_MS=N  Opt 3 budget in ms (default 5.0; 0 disables)
**   STARVEJIT_DST_OPT_BLOOM_CULL=0        Disable Opt 7 (Bloom occluder culling)
**   STARVEJIT_DST_OPT_UNIFORM_CACHE=0     Disable Opt 8 (Shader uniform cache)
**   STARVEJIT_DST_OPT_RENDERBUFFER_RELEASE=0  Disable the primary framebuffer release fix
**   STARVEJIT_DST_OPT_ANIM_MESH_CACHE=0  Disable frame mesh caching and restore FastAnim
**   STARVEJIT_DST_ANIM_MESH_ENTRIES=N    Frame cache slots (512, 4096, default 8192)
**   STARVEJIT_DST_ANIM_MESH_PAGES=N      Pages per draw (2-5, default 5)
**   STARVEJIT_DST_ANIM_CHILDREN=0        Disable parent ranges and child mesh caching
**   STARVEJIT_DST_ANIM_SIBLINGS=0        Disable grouping at a single attachment point
**   STARVEJIT_DST_ANIM_CHILD_ADVANCE=0   Prepare grouped siblings individually
**   STARVEJIT_DST_ANIM_SYMBOL_EFFECTS=0  Use native draws for symbol lighting, bloom and colour
**   STARVEJIT_DST_ANIM_STENCIL=0    Restore native stencil writes for faded frames
**   STARVEJIT_DST_ANIM_COMPOSITE=0  Restore per-element opacity for faded frames
**   STARVEJIT_DST_ANIM_SKIP_TRANSPARENT=0  Restore fully transparent second colour passes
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

/* Restore DrawAnimFrame and its recursive child call before plugin dispatch.
   This lets dst_animation_tween verify the original 10-byte prologue and
   receive child draws. Subsequent calls leave the plugin's patches intact. */
void sj_dst_opt_win64_yield_draw_anim_frame(void);

#endif /* SJ_DST_OPT_WIN64_H */
