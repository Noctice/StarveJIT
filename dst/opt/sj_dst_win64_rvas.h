/*
** StarveJIT Dual-Profile Win64 DST Engine RVA Tables (Build 765779, PE64/MSVC)
**
** Unifies all Phases 1-4 C++ engine optimization RVAs for BOTH:
**   - dontstarve_dedicated_server_nullrenderer_x64.exe
**       TimeDateStamp 0x6b0f53a4, SizeOfImage 0x006d4000, EntryPoint 0x0043a0ac
**   - dontstarve_steam_x64.exe (client & single-process client-as-host / DSA)
**       TimeDateStamp 0x6b0f537a, SizeOfImage 0x00773000, EntryPoint 0x004acb7c
**
** All 230 per-method Luna<T>::RegType* RVAs are replaced by the 33
** NULL-terminated RegType[] table bases (18 proxy + 15 net_* classes)
** resolved at init time via sj_win64_find_luna_reg_rva().
**
** Verified 100% against both build 765779 EXEs by tools/verify_win64_rvas.py.
**
** Client-vs-Server behavioral differences the unified engine MUST respect:
**   1. NetworkProxy:IsDedicated & GetIsHosting:
**      Server folds both to constant 1 (0x024db0). On client, IsDedicated
**      (0x212050) returns 0 and GetIsHosting (0x212070) reads
**      (*(void **)(g_netmgr + 0x1a58) != NULL). Never bind const_true on client.
**   2. Unified Client Opt 2 / Server Opt 23 hook on rm3.set_vismask:
**      Both target the same function (cli 0x240b70 / srv 0x1f0bc0). Use one
**      hook: pure-client -> short-circuit; host -> ctzll + empty-slot elision.
**   3. RM3 Opt 14 & Opt 31: gate on !sj_is_pure_client() on client.
**   4. Client KLEI_ASSERT-expanded prologues (6 hooked/verified functions):
**      bullet.phys_set_cmask_cpp / direct.fn_phys_set_cmask (cli 0x0a5660),
**      bullet.phys_set_cgroup_cpp / direct.fn_phys_set_cgroup (cli 0x0a5790),
**      spatial.tagset_add_tag (cli 0x3d3760), and direct.fn_pf_add_wall
**      (cli 0x0bafb0) save extra callee-saved regs on client; use
**      profile-matched prologue signatures when detouring.
*/

#ifndef SJ_DST_WIN64_RVAS_H
#define SJ_DST_WIN64_RVAS_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SJ_DST_WIN64_SRV_TS_765779      0x6b0f53a4u
#define SJ_DST_WIN64_CLI_TS_765779      0x6b0f537au
#define SJ_DST_WIN64_LUNA_PROXY_COUNT   18u
#define SJ_DST_WIN64_LUNA_NV_COUNT      15u
#define SJ_DST_WIN64_LUNA_NCLASSES      33u

/* Indices into SjWin64EngineRvas::luna[] */
enum SjWin64LunaClassIdx {
  SJ_WIN64_LUNA_ENTITY       =  0,
  SJ_WIN64_LUNA_TRANSFORM    =  1,
  SJ_WIN64_LUNA_PHYSICS      =  2,
  SJ_WIN64_LUNA_ANIMSTATE    =  3,
  SJ_WIN64_LUNA_NETWORK      =  4,
  SJ_WIN64_LUNA_MAP          =  5,
  SJ_WIN64_LUNA_SIM          =  6,
  SJ_WIN64_LUNA_SOUND        =  7,
  SJ_WIN64_LUNA_LIGHT        =  8,
  SJ_WIN64_LUNA_LIGHTW       =  9,
  SJ_WIN64_LUNA_DYNSHAD      = 10,
  SJ_WIN64_LUNA_MINIMAP      = 11,
  SJ_WIN64_LUNA_FOLLOWER     = 12,
  SJ_WIN64_LUNA_NETPROXY     = 13,
  SJ_WIN64_LUNA_PATHFINDER   = 14,
  SJ_WIN64_LUNA_GCREEP       = 15,
  SJ_WIN64_LUNA_GCREEPENT    = 16,
  SJ_WIN64_LUNA_ROADMGR      = 17,
  SJ_WIN64_LUNA_NV_FLOAT     = 18,
  SJ_WIN64_LUNA_NV_BYTE      = 19,
  SJ_WIN64_LUNA_NV_SHORTINT  = 20,
  SJ_WIN64_LUNA_NV_USHORTINT = 21,
  SJ_WIN64_LUNA_NV_INT       = 22,
  SJ_WIN64_LUNA_NV_UINT      = 23,
  SJ_WIN64_LUNA_NV_BOOL      = 24,
  SJ_WIN64_LUNA_NV_HASH      = 25,
  SJ_WIN64_LUNA_NV_STRING    = 26,
  SJ_WIN64_LUNA_NV_ENTITY    = 27,
  SJ_WIN64_LUNA_NV_BYTEARR   = 28,
  SJ_WIN64_LUNA_NV_TINYBYTE  = 29,
  SJ_WIN64_LUNA_NV_SMALLBYTE = 30,
  SJ_WIN64_LUNA_NV_SMBYTEARR = 31,
  SJ_WIN64_LUNA_NV_USHORTARR = 32,
};

typedef struct SjWin64LunaClassRva {
  const char *class_name;
  uintptr_t   thunk_rva;     /* Luna<T>::thunk (16B universal prologue) */
  uintptr_t   tag_rva;       /* Luna<T>::className tag slot in .data */
  uintptr_t   reg_table_rva; /* NULL-terminated 24B Luna<T>::RegType[] base */
  uintptr_t   vtbl_rva;      /* Concrete NetVar vtable RVA (0 if N/A) */
} SjWin64LunaClassRva;

/* Phase 1 — Opt 11: Mmap ZIP & Reusable LLP64 Zlib 1.2.3 */
typedef struct SjWin64Rvas_Zip {
  uintptr_t kleiloadlua;
  uintptr_t zlib_inflate_reset;
  uintptr_t zlib_inflate_init2;
  uintptr_t zlib_inflate;
  uintptr_t zlib_inflate_end;
} SjWin64Rvas_Zip;

/* Phase 1 — Opt 12: cAnimManager::FindBuild & FindAnim Caches */
typedef struct SjWin64Rvas_Anim {
  uintptr_t find_anim;
  uintptr_t find_build;
  uintptr_t get_facing;
} SjWin64Rvas_Anim;

/* Phase 1 — Opts 2/3/4/5/6/15/28/30/32: Core Loop, StringHash & EntityManager */
typedef struct SjWin64Rvas_Core {
  uintptr_t sim_update_gc;
  uintptr_t mat4_mul;
  uintptr_t mat4_transpose;
  uintptr_t string_hash;
  uintptr_t entmgr_postupdate;
  uintptr_t comp_postupdate_noop;
  uintptr_t vtbl_soundemitter;
  uintptr_t fn_soundemitter_pu;
  uintptr_t vtbl_follower;
  uintptr_t fn_follower_pu;
  uintptr_t entmgr_get_by_guid;
  uintptr_t em_update;
  uintptr_t em_wallupdate;
  uintptr_t em_flush_pending;
} SjWin64Rvas_Core;

/* Phase 2 — Opts 7/8/26/29: SpatialHash, cTagSet & FindEntities v5.5 */
typedef struct SjWin64Rvas_Spatial {
  uintptr_t query_cached;
  uintptr_t query_raw;
  uintptr_t cell_circle;
  uintptr_t vis_cached;
  uintptr_t vis_raw;
  uintptr_t sim_find_entities;
  uintptr_t em_find_entities;
  uintptr_t tagset_ctor;
  uintptr_t tagset_dtor;
  uintptr_t tagset_has_tag;
  uintptr_t tagset_add_tag;
  uintptr_t tagset_rem_tag;
  uintptr_t parse_tag_table;
  uintptr_t vec_reserve;
  uintptr_t vec_insert_n;
  uintptr_t klei_free;
  uintptr_t ent_upd_cached_pos;
  uintptr_t em_upd_ent_pos;
  uintptr_t sh_upd_ent_pos;
} SjWin64Rvas_Spatial;

/* Phase 2 — Opts 1A-1E & 17-22/25: Bullet Physics & Transform Sync */
typedef struct SjWin64Rvas_Bullet {
  uintptr_t cache_vtable;
  uintptr_t cache_dtor;
  uintptr_t cache_add;
  uintptr_t cache_remove;
  uintptr_t cache_rm_contain;
  uintptr_t cache_clean_pair;
  uintptr_t cache_clean_proxy;
  uintptr_t cache_find_pair;
  uintptr_t g_overlapping;
  uintptr_t dbvt_ctor_defer;
  uintptr_t dbvt_reset_defer;
  uintptr_t phys_deser_typo;
  uintptr_t ddw_vtable;
  uintptr_t step_sim;
  uintptr_t aligned_alloc_ptr;
  uintptr_t aligned_free_ptr;
  uintptr_t aligned_alloc_def;
  uintptr_t aligned_free_def;
  uintptr_t apply_damping;
  uintptr_t predict_integrated;
  uintptr_t create_pred_cont;
  uintptr_t uf_sort_islands;
  uintptr_t integ_transforms;
  uintptr_t proceed_to_tr;
  uintptr_t update_inertia;
  uintptr_t update_act_state;
  uintptr_t disable_deact_b;
  uintptr_t deact_time_f32;
  uintptr_t phys_setshape_dup;
  uintptr_t comp_shape_vtbl;
  uintptr_t comp_get_aabb;
  uintptr_t comp_calc_iner;
  uintptr_t comp_get_margin;
  uintptr_t pred_uncon;
  uintptr_t dbvt_clean_site;
  uintptr_t dbvt_clean_end;
  uintptr_t phys_set_cmask_cpp;
  uintptr_t phys_set_collides_cpp;
  uintptr_t phys_set_cgroup_cpp;
  uintptr_t phys_add_to_world;
  uintptr_t phys_rem_from_world;
  uintptr_t phys_update_active;
  uintptr_t dbvt_bp_vtbl;
  uintptr_t sync_motion_states;
  uintptr_t sync_single_motion;
  uintptr_t phys_motion_vtbl;
  uintptr_t phys_threaded_flag;
  uintptr_t tr_setpos_inner;
  uintptr_t tr_set_listener;
} SjWin64Rvas_Bullet;

/* Phase 3 — Opt 16: Fast Scalar & net_string Lua set/set_local */
typedef struct SjWin64Rvas_Nv {
  uintptr_t set_local_thunk;
  uintptr_t set_thunk;
  uintptr_t mark_dirty;
  uintptr_t nm_get_ent_by_netid;
} SjWin64Rvas_Nv;

/* Phase 3 — Opt 13: Fast C++ Proxy Hot Paths */
typedef struct SjWin64Rvas_Proxies {
  uintptr_t ent_has_any_tag;
  uintptr_t ent_has_all_tags;
  uintptr_t phys_set_cmask_proxy;
  uintptr_t ent_set_parent_proxy;
  uintptr_t ent_set_parent_cpp;
  uintptr_t pf_is_clear_proxy;
  uintptr_t pf_world_to_tile;
  uintptr_t pf_is_clear_cpp;
  uintptr_t sim_find_ents_reg;
  uintptr_t em_find_ents_reg;
  uintptr_t map_get_tcoords_proxy;
  uintptr_t map_get_txy_proxy;
  uintptr_t lua_toarrayornil;
  uintptr_t lual_checkinteger;
} SjWin64Rvas_Proxies;

/* Phase 3 — Opts 10/24/32: Direct-Bridge C++ Leaf Callees & Constants */
typedef struct SjWin64Rvas_Direct {
  uintptr_t fn_hs_intern;
  uintptr_t fn_hs_ctor;
  uintptr_t fn_color4_ctor;
  uintptr_t fn_ent_set_vis;
  uintptr_t fn_ent_set_aabb;
  uintptr_t fn_ent_set_prefab;
  uintptr_t fn_ent_add_tag;
  uintptr_t fn_ent_remove_tag;
  uintptr_t fn_ent_set_pristine;
  uintptr_t fn_ent_retire;
  uintptr_t fn_ent_can_pred_mvmt;
  uintptr_t fn_ent_on_spawned;
  uintptr_t fn_tr_set_pos;
  uintptr_t fn_tr_set_rot;
  uintptr_t fn_tr_set_scale;
  uintptr_t fn_tr_get_facingrot;
  uintptr_t fn_tr_set_facingmodel;
  uintptr_t fn_tr_clr_hist;
  uintptr_t fn_tr_update;
  uintptr_t fn_tr_set_on_plat;
  uintptr_t fn_phys_set_pos;
  uintptr_t fn_phys_set_vel;
  uintptr_t fn_phys_set_mvel;
  uintptr_t fn_phys_set_mvelovr;
  uintptr_t fn_phys_clr_mvelovr;
  uintptr_t fn_phys_stop;
  uintptr_t fn_phys_set_damp;
  uintptr_t fn_phys_set_cmask;
  uintptr_t fn_phys_set_cgroup;
  uintptr_t fn_phys_set_mass;
  uintptr_t fn_phys_set_tmass0;
  uintptr_t fn_phys_set_collides;
  uintptr_t fn_phys_set_active;
  uintptr_t fn_phys_set_dontrem;
  uintptr_t fn_phys_set_frict;
  uintptr_t fn_phys_set_restit;
  uintptr_t fn_phys_clr_hist;
  uintptr_t fn_phys_set_shape;
  uintptr_t fn_phys_get_vel;
  uintptr_t fn_phys_get_mspeed;
  uintptr_t fn_anim_play;
  uintptr_t fn_anim_push;
  uintptr_t fn_anim_set_build;
  uintptr_t fn_anim_buildhassym;
  uintptr_t fn_anim_set_bank;
  uintptr_t fn_anim_set_bankplay;
  uintptr_t fn_anim_set_layer;
  uintptr_t fn_anim_set_scale;
  uintptr_t fn_anim_set_dtest;
  uintptr_t fn_anim_set_dwrite;
  uintptr_t fn_anim_set_dbias;
  uintptr_t fn_anim_done;
  uintptr_t fn_anim_hide;
  uintptr_t fn_anim_show;
  uintptr_t fn_anim_hide_sym;
  uintptr_t fn_anim_show_sym;
  uintptr_t fn_anim_set_paused;
  uintptr_t fn_anim_set_pct;
  uintptr_t fn_anim_set_hue;
  uintptr_t fn_anim_set_sat;
  uintptr_t fn_anim_set_bri;
  uintptr_t fn_anim_set_time;
  uintptr_t fn_anim_set_frame;
  uintptr_t fn_anim_set_dtmult;
  uintptr_t fn_anim_set_raytest;
  uintptr_t fn_anim_clr_allsym;
  uintptr_t fn_anim_clr_sym;
  uintptr_t fn_anim_set_finoff;
  uintptr_t fn_anim_set_sortord;
  uintptr_t fn_anim_set_orient;
  uintptr_t fn_anim_set_bloom;
  uintptr_t fn_anim_set_haunted;
  uintptr_t fn_anim_set_lightovr;
  uintptr_t fn_anim_set_floatp;
  uintptr_t fn_anim_use_ptfilt;
  uintptr_t fn_anim_make_fdirty;
  uintptr_t fn_anim_get_len;
  uintptr_t fn_anim_get_time;
  uintptr_t fn_anim_get_nframes;
  uintptr_t fn_anim_get_frame;
  uintptr_t fn_anim_ovr_shade;
  uintptr_t fn_anim_set_erosion;
  uintptr_t fn_anim_set_hat_off;
  uintptr_t fn_anim_set_csbo;
  uintptr_t fn_anim_set_addcol;
  uintptr_t fn_anim_set_multcol;
  uintptr_t fn_anim_ovr_multcol;
  uintptr_t fn_net_get_client;
  uintptr_t fn_netmgr_listing;
  uintptr_t fn_map_get_tile_xy;
  uintptr_t fn_map_get_tile;
  uintptr_t fn_map_is_vground;
  uintptr_t fn_map_is_notvalid;
  uintptr_t fn_map_get_nodeid_pt;
  uintptr_t fn_map_get_tilenode;
  uintptr_t fn_map_get_tcenter3;
  uintptr_t fn_map_tile_visited;
  uintptr_t fn_map_get_tcoords;
  uintptr_t fn_map_get_txy;
  uintptr_t fn_light_enable;
  uintptr_t fn_light_set_rad;
  uintptr_t fn_light_set_falloff;
  uintptr_t fn_light_set_intens;
  uintptr_t fn_light_set_colour;
  uintptr_t fn_light_en_climod;
  uintptr_t fn_lw_time_in_light;
  uintptr_t fn_lw_time_in_dark;
  uintptr_t fn_lw_set_lthresh;
  uintptr_t fn_lw_set_mthresh;
  uintptr_t fn_lw_set_dthresh;
  uintptr_t fn_gc_on_creep;
  uintptr_t fn_rm_is_on_road;
  uintptr_t fn_pf_has_wall;
  uintptr_t fn_pf_get_status;
  uintptr_t fn_pf_kill_search;
  uintptr_t fn_pf_pos_to_cell;
  uintptr_t fn_pf_has_hoppable;
  uintptr_t fn_pf_add_wall;
  uintptr_t fn_pf_rem_wall;
  uintptr_t fn_ds_set_size;
  uintptr_t fn_ds_enable;
  uintptr_t fn_mm_set_icon;
  uintptr_t fn_mm_set_prio;
  uintptr_t fn_mm_set_enabled;
  uintptr_t fn_snd_kill;
  uintptr_t fn_snd_killall;
  uintptr_t fn_snd_play1;
  uintptr_t fn_snd_play2;
  uintptr_t fn_snd_set_vol;
  uintptr_t fn_snd_playing;
  uintptr_t fn_snd_set_mute;
  uintptr_t fn_snd_setparam;
  uintptr_t fn_fol_set_offset;
  uintptr_t fn_fol_stop;
  uintptr_t fn_fol_is_following;
  uintptr_t fn_em_create_ent;
  uintptr_t fn_klei_alloc;
  uintptr_t fn_ent_proxy_ctor;
  uintptr_t ent_proxy_ctr;
  uintptr_t fn_nm_reference;
  uintptr_t fn_sim_call_lua;
  uintptr_t const_deg2rad;
  uintptr_t const_ticktime;
  uintptr_t const_anim_noframe;
  uintptr_t g_empty_debug_str;
  uintptr_t iat_clock;
} SjWin64Rvas_Direct;

/* Phase 4 — Opts 14/23/31 (+ Unified Client Opt 2): Replication & RM3 */
typedef struct SjWin64Rvas_Rm3 {
  uintptr_t send_ser_if_chg;
  uintptr_t netcomp_serialize;
  uintptr_t netcomp_postser;
  uintptr_t ent_serialize_fn;
  uintptr_t ent_postser_fn;
  uintptr_t ent_serialize_tags;
  uintptr_t bs_write_bits;
  uintptr_t bs_reset;
  uintptr_t bs_add_bits_realloc;
  uintptr_t bs_write_bs;
  uintptr_t bs_netorder_guard;
  uintptr_t bs_netorder_flag;
  uintptr_t ssic_bsw_1;
  uintptr_t ssic_bsw_2;
  uintptr_t ssic_bsw_3;
  uintptr_t ssic_bsw_4;
  uintptr_t vtbl_netcomp_rm3;
  uintptr_t comp_getnet_this;
  uintptr_t comp_getnet_null;
  uintptr_t comp_uses32_false;
  uintptr_t comp_uses32_true;
  uintptr_t vtbl_comp_dynshadow;
  uintptr_t vtbl_comp_dynshadow2;
  uintptr_t vtbl_comp_follower;
  uintptr_t vtbl_comp_light;
  uintptr_t vtbl_comp_minimap;
  uintptr_t vtbl_comp_transform;
  uintptr_t vtbl_comp_soundemit;
  uintptr_t vtbl_comp_animstate;
  uintptr_t vtbl_comp_physics;
  uintptr_t vtbl_comp_shardcli;
  uintptr_t vtbl_comp_lightwatch;
  uintptr_t vtbl_comp_mapexpl;
  uintptr_t set_vismask;
  uintptr_t remove_all_maps;
  uintptr_t vis_remove;
  uintptr_t vis_insert;
  uintptr_t update_preser;
  uintptr_t dereference;
  uintptr_t dereference_list;
} SjWin64Rvas_Rm3;

/* Klei Native Lua 5.1 Stdlib & VFS Entrypoints (used by sj_dst_inject_win64.c) */
typedef struct SjWin64Rvas_Stdlib {
  uintptr_t luaopen_io;
  uintptr_t luaopen_os;
  uintptr_t luaopen_package;
  uintptr_t db_errorfb;
  uintptr_t lua_geterror;
  uintptr_t lual_loadfile;
} SjWin64Rvas_Stdlib;

typedef struct SjWin64EngineRvas {
  uint32_t            timestamp;
  uint32_t            size_of_image;
  uintptr_t           entry_point;
  int                 is_client;
  uintptr_t           island_anchor;
  uintptr_t           g_netmgr;
  uintptr_t           np_is_dedicated;   /* srv: const 1; cli: const 0 */
  uintptr_t           np_get_is_hosting; /* srv: const 1; cli: [nm+0x1a58]!=0 */
  uintptr_t           np_is_hosting_off; /* 0 on srv, 0x1a58 on cli */
  SjWin64Rvas_Zip        zip;
  SjWin64Rvas_Anim       anim;
  SjWin64Rvas_Core       core;
  SjWin64Rvas_Spatial    spatial;
  SjWin64Rvas_Bullet     bullet;
  SjWin64Rvas_Nv         nv;
  SjWin64Rvas_Proxies    proxies;
  SjWin64Rvas_Direct     direct;
  SjWin64Rvas_Rm3        rm3;
  SjWin64Rvas_Stdlib     stdlib;
  SjWin64LunaClassRva luna[SJ_DST_WIN64_LUNA_NCLASSES];
} SjWin64EngineRvas;

static const SjWin64EngineRvas g_sj_win64_rvas_srv_765779 = {
  0x6b0f53a4u,
  0x006d4000u,
  0x43a0acUL,
  0,
  0x220000UL,
  0x564400UL,
  0x024db0UL,
  0x024db0UL,
  0x000000UL,
  /* zip: Phase 1 — Opt 11: Mmap ZIP & Reusable LLP64 Zlib 1.2.3 */
  {
    0x11d060UL, /* kleiloadlua */
    0x26f470UL, /* zlib_inflate_reset */
    0x26f4e0UL, /* zlib_inflate_init2 */
    0x26f720UL, /* zlib_inflate */
    0x271140UL, /* zlib_inflate_end */
  },
  /* anim: Phase 1 — Opt 12: cAnimManager::FindBuild & FindAnim Caches */
  {
    0x13f0a0UL, /* find_anim */
    0x13f260UL, /* find_build */
    0x13e6d0UL, /* get_facing */
  },
  /* core: Phase 1 — Opts 2/3/4/5/6/15/28/30/32: Core Loop, StringHash & EntityManager */
  {
    0x0f3f60UL, /* sim_update_gc */
    0x00bc80UL, /* mat4_mul */
    0x31a460UL, /* mat4_transpose */
    0x362540UL, /* string_hash */
    0x10e160UL, /* entmgr_postupdate */
    0x3bc890UL, /* comp_postupdate_noop */
    0x454390UL, /* vtbl_soundemitter */
    0x08f350UL, /* fn_soundemitter_pu */
    0x456aa0UL, /* vtbl_follower */
    0x0aaaa0UL, /* fn_follower_pu */
    0x10f250UL, /* entmgr_get_by_guid */
    0x114280UL, /* em_update */
    0x10e2b0UL, /* em_wallupdate */
    0x1129a0UL, /* em_flush_pending */
  },
  /* spatial: Phase 2 — Opts 7/8/26/29: SpatialHash, cTagSet & FindEntities v5.5 */
  {
    0x1136a0UL, /* query_cached */
    0x1133c0UL, /* query_raw */
    0x10c8f0UL, /* cell_circle */
    0x112e00UL, /* vis_cached */
    0x112cd0UL, /* vis_raw */
    0x1268a0UL, /* sim_find_entities */
    0x115a60UL, /* em_find_entities */
    0x36be70UL, /* tagset_ctor */
    0x36be90UL, /* tagset_dtor */
    0x36c4b0UL, /* tagset_has_tag */
    0x36c130UL, /* tagset_add_tag */
    0x36c0d0UL, /* tagset_rem_tag */
    0x11e8e0UL, /* parse_tag_table */
    0x147180UL, /* vec_reserve */
    0x1f0930UL, /* vec_insert_n */
    0x145290UL, /* klei_free */
    0x0ffcd0UL, /* ent_upd_cached_pos */
    0x117810UL, /* em_upd_ent_pos */
    0x116880UL, /* sh_upd_ent_pos */
  },
  /* bullet: Phase 2 — Opts 1A-1E & 17-22/25: Bullet Physics & Transform Sync */
  {
    0x4ba770UL, /* cache_vtable */
    0x396d90UL, /* cache_dtor */
    0x396c10UL, /* cache_add */
    0x396040UL, /* cache_remove */
    0x395f40UL, /* cache_rm_contain */
    0x395ea0UL, /* cache_clean_pair */
    0x396350UL, /* cache_clean_proxy */
    0x395f70UL, /* cache_find_pair */
    0x5f6930UL, /* g_overlapping */
    0x38fdc4UL, /* dbvt_ctor_defer */
    0x38fcf9UL, /* dbvt_reset_defer */
    0x09c4fbUL, /* phys_deser_typo */
    0x4b9470UL, /* ddw_vtable */
    0x376280UL, /* step_sim */
    0x563248UL, /* aligned_alloc_ptr */
    0x563250UL, /* aligned_free_ptr */
    0x370780UL, /* aligned_alloc_def */
    0x370730UL, /* aligned_free_def */
    0x373500UL, /* apply_damping */
    0x374670UL, /* predict_integrated */
    0x37a930UL, /* create_pred_cont */
    0x3c1b00UL, /* uf_sort_islands */
    0x376740UL, /* integ_transforms */
    0x375390UL, /* proceed_to_tr */
    0x374720UL, /* update_inertia */
    0x376500UL, /* update_act_state */
    0x5f64b4UL, /* disable_deact_b */
    0x5632a8UL, /* deact_time_f32 */
    0x09bc0bUL, /* phys_setshape_dup */
    0x4b9710UL, /* comp_shape_vtbl */
    0x37d5b0UL, /* comp_get_aabb */
    0x37d960UL, /* comp_calc_iner */
    0x37e150UL, /* comp_get_margin */
    0x376c90UL, /* pred_uncon */
    0x391c88UL, /* dbvt_clean_site */
    0x391d17UL, /* dbvt_clean_end */
    0x099ed0UL, /* phys_set_cmask_cpp */
    0x099f50UL, /* phys_set_collides_cpp */
    0x099fc0UL, /* phys_set_cgroup_cpp */
    0x099720UL, /* phys_add_to_world */
    0x099790UL, /* phys_rem_from_world */
    0x09a040UL, /* phys_update_active */
    0x4ba310UL, /* dbvt_bp_vtbl */
    0x3761c0UL, /* sync_motion_states */
    0x376130UL, /* sync_single_motion */
    0x454d98UL, /* phys_motion_vtbl */
    0x564142UL, /* phys_threaded_flag */
    0x0896b0UL, /* tr_setpos_inner */
    0x0324b0UL, /* tr_set_listener */
  },
  /* nv: Phase 3 — Opt 16: Fast Scalar & net_string Lua set/set_local */
  {
    0x1056a0UL, /* set_local_thunk */
    0x1056c0UL, /* set_thunk */
    0x103230UL, /* mark_dirty */
    0x16ee60UL, /* nm_get_ent_by_netid */
  },
  /* proxies: Phase 3 — Opt 13: Fast C++ Proxy Hot Paths */
  {
    0x119560UL, /* ent_has_any_tag */
    0x119690UL, /* ent_has_all_tags */
    0x077480UL, /* phys_set_cmask_proxy */
    0x11a190UL, /* ent_set_parent_proxy */
    0x103c60UL, /* ent_set_parent_cpp */
    0x06c5c0UL, /* pf_is_clear_proxy */
    0x0ad190UL, /* pf_world_to_tile */
    0x0af0a0UL, /* pf_is_clear_cpp */
    0x1266b0UL, /* sim_find_ents_reg */
    0x115bb0UL, /* em_find_ents_reg */
    0x06de50UL, /* map_get_tcoords_proxy */
    0x06dfa0UL, /* map_get_txy_proxy */
    0x11cda0UL, /* lua_toarrayornil */
    0x41e580UL, /* lual_checkinteger */
  },
  /* direct: Phase 3 — Opts 10/24/32: Direct-Bridge C++ Leaf Callees & Constants */
  {
    0x361a80UL, /* fn_hs_intern */
    0x361370UL, /* fn_hs_ctor */
    0x01bf80UL, /* fn_color4_ctor */
    0x100390UL, /* fn_ent_set_vis */
    0x0ffa50UL, /* fn_ent_set_aabb */
    0x0ff880UL, /* fn_ent_set_prefab */
    0x0383b0UL, /* fn_ent_add_tag */
    0x0381d0UL, /* fn_ent_remove_tag */
    0x102040UL, /* fn_ent_set_pristine */
    0x101b10UL, /* fn_ent_retire */
    0x0ffea0UL, /* fn_ent_can_pred_mvmt */
    0x100990UL, /* fn_ent_on_spawned */
    0x089780UL, /* fn_tr_set_pos */
    0x089930UL, /* fn_tr_set_rot */
    0x089890UL, /* fn_tr_set_scale */
    0x0876f0UL, /* fn_tr_get_facingrot */
    0x08a140UL, /* fn_tr_set_facingmodel */
    0x0878e0UL, /* fn_tr_clr_hist */
    0x088dc0UL, /* fn_tr_update */
    0x087980UL, /* fn_tr_set_on_plat */
    0x09a890UL, /* fn_phys_set_pos */
    0x09aeb0UL, /* fn_phys_set_vel */
    0x09af40UL, /* fn_phys_set_mvel */
    0x09afe0UL, /* fn_phys_set_mvelovr */
    0x09b010UL, /* fn_phys_clr_mvelovr */
    0x09bde0UL, /* fn_phys_stop */
    0x09bda0UL, /* fn_phys_set_damp */
    0x099ed0UL, /* fn_phys_set_cmask */
    0x099fc0UL, /* fn_phys_set_cgroup */
    0x099d30UL, /* fn_phys_set_mass */
    0x099db0UL, /* fn_phys_set_tmass0 */
    0x09a510UL, /* fn_phys_set_collides */
    0x09a480UL, /* fn_phys_set_active */
    0x09a4b0UL, /* fn_phys_set_dontrem */
    0x099e90UL, /* fn_phys_set_frict */
    0x099e50UL, /* fn_phys_set_restit */
    0x099680UL, /* fn_phys_clr_hist */
    0x09b610UL, /* fn_phys_set_shape */
    0x09a5d0UL, /* fn_phys_get_vel */
    0x09bdb0UL, /* fn_phys_get_mspeed */
    0x097490UL, /* fn_anim_play */
    0x098030UL, /* fn_anim_push */
    0x0941f0UL, /* fn_anim_set_build */
    0x091060UL, /* fn_anim_buildhassym */
    0x0937b0UL, /* fn_anim_set_bank */
    0x097550UL, /* fn_anim_set_bankplay */
    0x091030UL, /* fn_anim_set_layer */
    0x094020UL, /* fn_anim_set_scale */
    0x091740UL, /* fn_anim_set_dtest */
    0x091770UL, /* fn_anim_set_dwrite */
    0x0917a0UL, /* fn_anim_set_dbias */
    0x0911f0UL, /* fn_anim_done */
    0x097d10UL, /* fn_anim_hide */
    0x0971b0UL, /* fn_anim_show */
    0x091230UL, /* fn_anim_hide_sym */
    0x091270UL, /* fn_anim_show_sym */
    0x091700UL, /* fn_anim_set_paused */
    0x093a00UL, /* fn_anim_set_pct */
    0x092c30UL, /* fn_anim_set_hue */
    0x093a40UL, /* fn_anim_set_sat */
    0x093ae0UL, /* fn_anim_set_bri */
    0x093920UL, /* fn_anim_set_time */
    0x093950UL, /* fn_anim_set_frame */
    0x091920UL, /* fn_anim_set_dtmult */
    0x091900UL, /* fn_anim_set_raytest */
    0x090ee0UL, /* fn_anim_clr_allsym */
    0x090ea0UL, /* fn_anim_clr_sym */
    0x091350UL, /* fn_anim_set_finoff */
    0x0917d0UL, /* fn_anim_set_sortord */
    0x091870UL, /* fn_anim_set_orient */
    0x097280UL, /* fn_anim_set_bloom */
    0x091820UL, /* fn_anim_set_haunted */
    0x093f30UL, /* fn_anim_set_lightovr */
    0x091950UL, /* fn_anim_set_floatp */
    0x090f80UL, /* fn_anim_use_ptfilt */
    0x091050UL, /* fn_anim_make_fdirty */
    0x091a70UL, /* fn_anim_get_len */
    0x091a90UL, /* fn_anim_get_time */
    0x0918e0UL, /* fn_anim_get_nframes */
    0x0918b0UL, /* fn_anim_get_frame */
    0x093d20UL, /* fn_anim_ovr_shade */
    0x092f50UL, /* fn_anim_set_erosion */
    0x0908c0UL, /* fn_anim_set_hat_off */
    0x099130UL, /* fn_anim_set_csbo */
    0x092bb0UL, /* fn_anim_set_addcol */
    0x092c00UL, /* fn_anim_set_multcol */
    0x092d30UL, /* fn_anim_ovr_multcol */
    0x09d090UL, /* fn_net_get_client */
    0x16e220UL, /* fn_netmgr_listing */
    0x0c0350UL, /* fn_map_get_tile_xy */
    0x0c0460UL, /* fn_map_get_tile */
    0x0c0af0UL, /* fn_map_is_vground */
    0x0c11d0UL, /* fn_map_is_notvalid */
    0x0bfa10UL, /* fn_map_get_nodeid_pt */
    0x0bfb00UL, /* fn_map_get_tilenode */
    0x0bfb40UL, /* fn_map_get_tcenter3 */
    0x0c05c0UL, /* fn_map_tile_visited */
    0x0c03d0UL, /* fn_map_get_tcoords */
    0x0bf990UL, /* fn_map_get_txy */
    0x038460UL, /* fn_light_enable */
    0x038500UL, /* fn_light_set_rad */
    0x038530UL, /* fn_light_set_falloff */
    0x038560UL, /* fn_light_set_intens */
    0x037fd0UL, /* fn_light_set_colour */
    0x037fb0UL, /* fn_light_en_climod */
    0x0a2450UL, /* fn_lw_time_in_light */
    0x0a2480UL, /* fn_lw_time_in_dark */
    0x0a23f0UL, /* fn_lw_set_lthresh */
    0x0a2410UL, /* fn_lw_set_mthresh */
    0x0a2430UL, /* fn_lw_set_dthresh */
    0x084990UL, /* fn_gc_on_creep */
    0x050da0UL, /* fn_rm_is_on_road */
    0x0ae380UL, /* fn_pf_has_wall */
    0x0ae270UL, /* fn_pf_get_status */
    0x0b3000UL, /* fn_pf_kill_search */
    0x0ad190UL, /* fn_pf_pos_to_cell */
    0x0ae4c0UL, /* fn_pf_has_hoppable */
    0x0aff40UL, /* fn_pf_add_wall */
    0x0b0020UL, /* fn_pf_rem_wall */
    0x083a70UL, /* fn_ds_set_size */
    0x083aa0UL, /* fn_ds_enable */
    0x0388c0UL, /* fn_mm_set_icon */
    0x0388b0UL, /* fn_mm_set_prio */
    0x038940UL, /* fn_mm_set_enabled */
    0x08f910UL, /* fn_snd_kill */
    0x08f770UL, /* fn_snd_killall */
    0x08fb80UL, /* fn_snd_play1 */
    0x08fe00UL, /* fn_snd_play2 */
    0x0900c0UL, /* fn_snd_set_vol */
    0x08ce00UL, /* fn_snd_playing */
    0x0904a0UL, /* fn_snd_set_mute */
    0x090230UL, /* fn_snd_setparam */
    0x0aa180UL, /* fn_fol_set_offset */
    0x0aa4b0UL, /* fn_fol_stop */
    0x0a9f10UL, /* fn_fol_is_following */
    0x1127e0UL, /* fn_em_create_ent */
    0x145580UL, /* fn_klei_alloc */
    0x118870UL, /* fn_ent_proxy_ctor */
    0x5e82b0UL, /* ent_proxy_ctr */
    0x16ddc0UL, /* fn_nm_reference */
    0x0f8d40UL, /* fn_sim_call_lua */
    0x519640UL, /* const_deg2rad */
    0x45a8c0UL, /* const_ticktime */
    0x462b58UL, /* const_anim_noframe */
    0x562fb0UL, /* g_empty_debug_str */
    0x447e18UL, /* iat_clock */
  },
  /* rm3: Phase 4 — Opts 14/23/31 (+ Unified Client Opt 2): Replication & RM3 */
  {
    0x328df0UL, /* send_ser_if_chg */
    0x09d620UL, /* netcomp_serialize */
    0x09d150UL, /* netcomp_postser */
    0x101ea0UL, /* ent_serialize_fn */
    0x1025f0UL, /* ent_postser_fn */
    0x101240UL, /* ent_serialize_tags */
    0x326740UL, /* bs_write_bits */
    0x325bc0UL, /* bs_reset */
    0x326080UL, /* bs_add_bits_realloc */
    0x326910UL, /* bs_write_bs */
    0x58d5e0UL, /* bs_netorder_guard */
    0x58d5dcUL, /* bs_netorder_flag */
    0x328fb1UL, /* ssic_bsw_1 */
    0x329048UL, /* ssic_bsw_2 */
    0x3290cbUL, /* ssic_bsw_3 */
    0x329133UL, /* ssic_bsw_4 */
    0x455010UL, /* vtbl_netcomp_rm3 */
    0x22b070UL, /* comp_getnet_this */
    0x30e690UL, /* comp_getnet_null */
    0x033b90UL, /* comp_uses32_false */
    0x37b600UL, /* comp_uses32_true */
    0x44d8f0UL, /* vtbl_comp_dynshadow */
    0x44d9b0UL, /* vtbl_comp_dynshadow2 */
    0x44db30UL, /* vtbl_comp_follower */
    0x44e7a0UL, /* vtbl_comp_light */
    0x44e970UL, /* vtbl_comp_minimap */
    0x453eb0UL, /* vtbl_comp_transform */
    0x454390UL, /* vtbl_comp_soundemit */
    0x454930UL, /* vtbl_comp_animstate */
    0x454db0UL, /* vtbl_comp_physics */
    0x455780UL, /* vtbl_comp_shardcli */
    0x455c00UL, /* vtbl_comp_lightwatch */
    0x457410UL, /* vtbl_comp_mapexpl */
    0x1f0bc0UL, /* set_vismask */
    0x1f05d0UL, /* remove_all_maps */
    0x1f04e0UL, /* vis_remove */
    0x1f0640UL, /* vis_insert */
    0x1f0e10UL, /* update_preser */
    0x32bb90UL, /* dereference */
    0x3285a0UL, /* dereference_list */
  },
  /* stdlib: Klei Native Lua 5.1 Stdlib & VFS Entrypoints */
  {
    0x436ba0UL, /* luaopen_io */
    0x42e780UL, /* luaopen_os */
    0x433c80UL, /* luaopen_package */
    0x42f4f0UL, /* db_errorfb */
    0x422570UL, /* lua_geterror */
    0x41de40UL, /* lual_loadfile */
  },
  /* luna[33]: 18 proxy + 15 net_* classes */
  {
    { "Entity", 0x119b70UL, 0x51a618UL, 0x51a620UL, 0x000000UL },
    { "Transform", 0x080f50UL, 0x519368UL, 0x519370UL, 0x000000UL },
    { "Physics", 0x0761f0UL, 0x517f08UL, 0x517f10UL, 0x000000UL },
    { "AnimState", 0x078150UL, 0x5183a8UL, 0x5183b0UL, 0x000000UL },
    { "Network", 0x07f8f0UL, 0x519168UL, 0x519170UL, 0x000000UL },
    { "Map", 0x06e360UL, 0x517288UL, 0x517290UL, 0x000000UL },
    { "Sim", 0x123850UL, 0x51ab78UL, 0x51ab80UL, 0x000000UL },
    { "SoundEmitter", 0x07c4e0UL, 0x518e40UL, 0x518e50UL, 0x000000UL },
    { "Light", 0x075390UL, 0x517d70UL, 0x517d80UL, 0x000000UL },
    { "LightWatcher", 0x069b50UL, 0x516df0UL, 0x516e00UL, 0x000000UL },
    { "DynamicShadow", 0x0685d0UL, 0x516d88UL, 0x516d90UL, 0x000000UL },
    { "MiniMapEntity", 0x0668a0UL, 0x516ba8UL, 0x516bb0UL, 0x000000UL },
    { "Follower", 0x060710UL, 0x5162d0UL, 0x5162e0UL, 0x000000UL },
    { "NetworkProxy", 0x1c89c0UL, 0x51e4b8UL, 0x51e4c0UL, 0x000000UL },
    { "Pathfinder", 0x06cd60UL, 0x517110UL, 0x517120UL, 0x000000UL },
    { "GroundCreep", 0x04d6a0UL, 0x514f40UL, 0x514f50UL, 0x000000UL },
    { "GroundCreepEntity", 0x04d970UL, 0x514f48UL, 0x515040UL, 0x000000UL },
    { "RoadManager", 0x050630UL, 0x515160UL, 0x515170UL, 0x000000UL },
    { "net_float", 0x105e90UL, 0x519f00UL, 0x519f10UL, 0x45b9c0UL },
    { "net_byte", 0x106020UL, 0x519f70UL, 0x519f80UL, 0x45ba10UL },
    { "net_shortint", 0x1061b0UL, 0x519fe0UL, 0x519ff0UL, 0x45ba60UL },
    { "net_ushortint", 0x106340UL, 0x51a050UL, 0x51a060UL, 0x45bab0UL },
    { "net_int", 0x1064d0UL, 0x51a0c0UL, 0x51a0d0UL, 0x45bb00UL },
    { "net_uint", 0x106660UL, 0x51a130UL, 0x51a140UL, 0x45bb50UL },
    { "net_bool", 0x105850UL, 0x51a1a0UL, 0x51a1b0UL, 0x45bba0UL },
    { "net_hash", 0x1059e0UL, 0x51a210UL, 0x51a220UL, 0x45bbf0UL },
    { "net_string", 0x105b70UL, 0x51a280UL, 0x51a290UL, 0x45bc40UL },
    { "net_entity", 0x105d00UL, 0x51a2f0UL, 0x51a300UL, 0x45bc90UL },
    { "net_bytearray", 0x1067f0UL, 0x51a360UL, 0x51a370UL, 0x000000UL },
    { "net_tinybyte", 0x106980UL, 0x51a3d0UL, 0x51a3e0UL, 0x45bce0UL },
    { "net_smallbyte", 0x106b10UL, 0x51a440UL, 0x51a450UL, 0x45bd30UL },
    { "net_smallbytearray", 0x106ca0UL, 0x51a4b0UL, 0x51a4c0UL, 0x000000UL },
    { "net_ushortarray", 0x106e30UL, 0x51a520UL, 0x51a530UL, 0x000000UL },
  }
};

static const SjWin64EngineRvas g_sj_win64_rvas_cli_765779 = {
  0x6b0f537au,
  0x00773000u,
  0x4acb7cUL,
  1,
  0x280000UL,
  0x5faaf0UL,
  0x212050UL,
  0x212070UL,
  0x001a58UL,
  /* zip: Phase 1 — Opt 11: Mmap ZIP & Reusable LLP64 Zlib 1.2.3 */
  {
    0x12a120UL, /* kleiloadlua */
    0x2c4b00UL, /* zlib_inflate_reset */
    0x2c4b70UL, /* zlib_inflate_init2 */
    0x2c4db0UL, /* zlib_inflate */
    0x2c67d0UL, /* zlib_inflate_end */
  },
  /* anim: Phase 1 — Opt 12: cAnimManager::FindBuild & FindAnim Caches */
  {
    0x16f1f0UL, /* find_anim */
    0x16f3b0UL, /* find_build */
    0x16e750UL, /* get_facing */
  },
  /* core: Phase 1 — Opts 2/3/4/5/6/15/28/30/32: Core Loop, StringHash & EntityManager */
  {
    0x1017e0UL, /* sim_update_gc */
    0x00bda0UL, /* mat4_mul */
    0x37c900UL, /* mat4_transpose */
    0x3c8f70UL, /* string_hash */
    0x11aee0UL, /* entmgr_postupdate */
    0x3d8900UL, /* comp_postupdate_noop */
    0x4cad50UL, /* vtbl_soundemitter */
    0x09a700UL, /* fn_soundemitter_pu */
    0x4cd7b0UL, /* vtbl_follower */
    0x0b6110UL, /* fn_follower_pu */
    0x11c030UL, /* entmgr_get_by_guid */
    0x1211f0UL, /* em_update */
    0x11b060UL, /* em_wallupdate */
    0x11f8e0UL, /* em_flush_pending */
  },
  /* spatial: Phase 2 — Opts 7/8/26/29: SpatialHash, cTagSet & FindEntities v5.5 */
  {
    0x120610UL, /* query_cached */
    0x120330UL, /* query_raw */
    0x119690UL, /* cell_circle */
    0x11fd40UL, /* vis_cached */
    0x11fc10UL, /* vis_raw */
    0x136c80UL, /* sim_find_entities */
    0x122a00UL, /* em_find_entities */
    0x3d3470UL, /* tagset_ctor */
    0x3d3490UL, /* tagset_dtor */
    0x3d3b60UL, /* tagset_has_tag */
    0x3d3760UL, /* tagset_add_tag */
    0x3d3700UL, /* tagset_rem_tag */
    0x12b9a0UL, /* parse_tag_table */
    0x135a80UL, /* vec_reserve */
    0x021230UL, /* vec_insert_n */
    0x185880UL, /* klei_free */
    0x10ca90UL, /* ent_upd_cached_pos */
    0x1248b0UL, /* em_upd_ent_pos */
    0x1238e0UL, /* sh_upd_ent_pos */
  },
  /* bullet: Phase 2 — Opts 1A-1E & 17-22/25: Bullet Physics & Transform Sync */
  {
    0x546ac0UL, /* cache_vtable */
    0x3fea40UL, /* cache_dtor */
    0x3fe8c0UL, /* cache_add */
    0x3fdd00UL, /* cache_remove */
    0x3fdc00UL, /* cache_rm_contain */
    0x3fdb60UL, /* cache_clean_pair */
    0x3fe010UL, /* cache_clean_proxy */
    0x3fdc30UL, /* cache_find_pair */
    0x68c990UL, /* g_overlapping */
    0x3f7af4UL, /* dbvt_ctor_defer */
    0x3f7a29UL, /* dbvt_reset_defer */
    0x0a7e6bUL, /* phys_deser_typo */
    0x545830UL, /* ddw_vtable */
    0x3ddfe0UL, /* step_sim */
    0x5f9928UL, /* aligned_alloc_ptr */
    0x5f9930UL, /* aligned_free_ptr */
    0x3d84e0UL, /* aligned_alloc_def */
    0x3d8490UL, /* aligned_free_def */
    0x3db2a0UL, /* apply_damping */
    0x3dc410UL, /* predict_integrated */
    0x3e26d0UL, /* create_pred_cont */
    0x4297d0UL, /* uf_sort_islands */
    0x3de4d0UL, /* integ_transforms */
    0x3dd130UL, /* proceed_to_tr */
    0x3dc4c0UL, /* update_inertia */
    0x3de260UL, /* update_act_state */
    0x68c514UL, /* disable_deact_b */
    0x5f9988UL, /* deact_time_f32 */
    0x0a7578UL, /* phys_setshape_dup */
    0x545ad0UL, /* comp_shape_vtbl */
    0x3e5310UL, /* comp_get_aabb */
    0x3e56c0UL, /* comp_calc_iner */
    0x3e5ea0UL, /* comp_get_margin */
    0x3dea20UL, /* pred_uncon */
    0x3f99b8UL, /* dbvt_clean_site */
    0x3f9a47UL, /* dbvt_clean_end */
    0x0a5660UL, /* phys_set_cmask_cpp */
    0x0a5720UL, /* phys_set_collides_cpp */
    0x0a5790UL, /* phys_set_cgroup_cpp */
    0x0a4e90UL, /* phys_add_to_world */
    0x0a4f00UL, /* phys_rem_from_world */
    0x0a5850UL, /* phys_update_active */
    0x546680UL, /* dbvt_bp_vtbl */
    0x3ddf20UL, /* sync_motion_states */
    0x3dde90UL, /* sync_single_motion */
    0x4cb7f8UL, /* phys_motion_vtbl */
    0x5fa822UL, /* phys_threaded_flag */
    0x094aa0UL, /* tr_setpos_inner */
    0x038b80UL, /* tr_set_listener */
  },
  /* nv: Phase 3 — Opt 16: Fast Scalar & net_string Lua set/set_local */
  {
    0x112470UL, /* set_local_thunk */
    0x112490UL, /* set_thunk */
    0x110030UL, /* mark_dirty */
    0x1b7970UL, /* nm_get_ent_by_netid */
  },
  /* proxies: Phase 3 — Opt 13: Fast C++ Proxy Hot Paths */
  {
    0x1268c0UL, /* ent_has_any_tag */
    0x1269f0UL, /* ent_has_all_tags */
    0x0823b0UL, /* phys_set_cmask_proxy */
    0x1274f0UL, /* ent_set_parent_proxy */
    0x110a60UL, /* ent_set_parent_cpp */
    0x077590UL, /* pf_is_clear_proxy */
    0x0b80a0UL, /* pf_world_to_tile */
    0x0ba1c0UL, /* pf_is_clear_cpp */
    0x136a90UL, /* sim_find_ents_reg */
    0x122b50UL, /* em_find_ents_reg */
    0x078e40UL, /* map_get_tcoords_proxy */
    0x078f90UL, /* map_get_txy_proxy */
    0x129e60UL, /* lua_toarrayornil */
    0x485400UL, /* lual_checkinteger */
  },
  /* direct: Phase 3 — Opts 10/24/32: Direct-Bridge C++ Leaf Callees & Constants */
  {
    0x3c8320UL, /* fn_hs_intern */
    0x3c7ae0UL, /* fn_hs_ctor */
    0x01f5c0UL, /* fn_color4_ctor */
    0x10d160UL, /* fn_ent_set_vis */
    0x10c810UL, /* fn_ent_set_aabb */
    0x10c5f0UL, /* fn_ent_set_prefab */
    0x03e690UL, /* fn_ent_add_tag */
    0x03e390UL, /* fn_ent_remove_tag */
    0x10ee30UL, /* fn_ent_set_pristine */
    0x10e900UL, /* fn_ent_retire */
    0x10cc60UL, /* fn_ent_can_pred_mvmt */
    0x10dc00UL, /* fn_ent_on_spawned */
    0x094b70UL, /* fn_tr_set_pos */
    0x094de0UL, /* fn_tr_set_rot */
    0x094c80UL, /* fn_tr_set_scale */
    0x092a30UL, /* fn_tr_get_facingrot */
    0x095590UL, /* fn_tr_set_facingmodel */
    0x092c20UL, /* fn_tr_clr_hist */
    0x0941b0UL, /* fn_tr_update */
    0x092cc0UL, /* fn_tr_set_on_plat */
    0x0a61b0UL, /* fn_phys_set_pos */
    0x0a67d0UL, /* fn_phys_set_vel */
    0x0a6860UL, /* fn_phys_set_mvel */
    0x0a6900UL, /* fn_phys_set_mvelovr */
    0x0a6930UL, /* fn_phys_clr_mvelovr */
    0x0a7750UL, /* fn_phys_stop */
    0x0a7710UL, /* fn_phys_set_damp */
    0x0a5660UL, /* fn_phys_set_cmask */
    0x0a5790UL, /* fn_phys_set_cgroup */
    0x0a54c0UL, /* fn_phys_set_mass */
    0x0a5540UL, /* fn_phys_set_tmass0 */
    0x0a5d90UL, /* fn_phys_set_collides */
    0x0a5cc0UL, /* fn_phys_set_active */
    0x0a5cf0UL, /* fn_phys_set_dontrem */
    0x0a5620UL, /* fn_phys_set_frict */
    0x0a55e0UL, /* fn_phys_set_restit */
    0x0a4df0UL, /* fn_phys_clr_hist */
    0x0a6f50UL, /* fn_phys_set_shape */
    0x0a5e50UL, /* fn_phys_get_vel */
    0x0a7720UL, /* fn_phys_get_mspeed */
    0x0a2be0UL, /* fn_anim_play */
    0x0a3780UL, /* fn_anim_push */
    0x09f5c0UL, /* fn_anim_set_build */
    0x09c410UL, /* fn_anim_buildhassym */
    0x09eb20UL, /* fn_anim_set_bank */
    0x0a2ca0UL, /* fn_anim_set_bankplay */
    0x09c3e0UL, /* fn_anim_set_layer */
    0x09f390UL, /* fn_anim_set_scale */
    0x09caf0UL, /* fn_anim_set_dtest */
    0x09cb20UL, /* fn_anim_set_dwrite */
    0x09cb50UL, /* fn_anim_set_dbias */
    0x09c5a0UL, /* fn_anim_done */
    0x0a3460UL, /* fn_anim_hide */
    0x0a2900UL, /* fn_anim_show */
    0x09c5e0UL, /* fn_anim_hide_sym */
    0x09c620UL, /* fn_anim_show_sym */
    0x09cab0UL, /* fn_anim_set_paused */
    0x09ed70UL, /* fn_anim_set_pct */
    0x09dfe0UL, /* fn_anim_set_hue */
    0x09edb0UL, /* fn_anim_set_sat */
    0x09ee50UL, /* fn_anim_set_bri */
    0x09ec90UL, /* fn_anim_set_time */
    0x09ecc0UL, /* fn_anim_set_frame */
    0x09ccd0UL, /* fn_anim_set_dtmult */
    0x09ccb0UL, /* fn_anim_set_raytest */
    0x09c290UL, /* fn_anim_clr_allsym */
    0x09c250UL, /* fn_anim_clr_sym */
    0x09c700UL, /* fn_anim_set_finoff */
    0x09cb80UL, /* fn_anim_set_sortord */
    0x09cc20UL, /* fn_anim_set_orient */
    0x0a29d0UL, /* fn_anim_set_bloom */
    0x09cbd0UL, /* fn_anim_set_haunted */
    0x09f2a0UL, /* fn_anim_set_lightovr */
    0x09cd00UL, /* fn_anim_set_floatp */
    0x09c330UL, /* fn_anim_use_ptfilt */
    0x09c400UL, /* fn_anim_make_fdirty */
    0x09ce20UL, /* fn_anim_get_len */
    0x09ce40UL, /* fn_anim_get_time */
    0x09cc90UL, /* fn_anim_get_nframes */
    0x09cc60UL, /* fn_anim_get_frame */
    0x09f090UL, /* fn_anim_ovr_shade */
    0x09e300UL, /* fn_anim_set_erosion */
    0x09bc70UL, /* fn_anim_set_hat_off */
    0x0a4880UL, /* fn_anim_set_csbo */
    0x09df60UL, /* fn_anim_set_addcol */
    0x09dfb0UL, /* fn_anim_set_multcol */
    0x09e0e0UL, /* fn_anim_ovr_multcol */
    0x0a8620UL, /* fn_net_get_client */
    0x1b6cb0UL, /* fn_netmgr_listing */
    0x0caec0UL, /* fn_map_get_tile_xy */
    0x0cafd0UL, /* fn_map_get_tile */
    0x0cb660UL, /* fn_map_is_vground */
    0x0cbd40UL, /* fn_map_is_notvalid */
    0x0ca4c0UL, /* fn_map_get_nodeid_pt */
    0x0ca5b0UL, /* fn_map_get_tilenode */
    0x0ca5f0UL, /* fn_map_get_tcenter3 */
    0x0cb130UL, /* fn_map_tile_visited */
    0x0caf40UL, /* fn_map_get_tcoords */
    0x0ca440UL, /* fn_map_get_txy */
    0x03e740UL, /* fn_light_enable */
    0x03e7e0UL, /* fn_light_set_rad */
    0x03e810UL, /* fn_light_set_falloff */
    0x03e840UL, /* fn_light_set_intens */
    0x03e180UL, /* fn_light_set_colour */
    0x03e160UL, /* fn_light_en_climod */
    0x0adaa0UL, /* fn_lw_time_in_light */
    0x0adad0UL, /* fn_lw_time_in_dark */
    0x0ada40UL, /* fn_lw_set_lthresh */
    0x0ada60UL, /* fn_lw_set_mthresh */
    0x0ada80UL, /* fn_lw_set_dthresh */
    0x08feb0UL, /* fn_gc_on_creep */
    0x05b750UL, /* fn_rm_is_on_road */
    0x0b9480UL, /* fn_pf_has_wall */
    0x0b9370UL, /* fn_pf_get_status */
    0x0be1d0UL, /* fn_pf_kill_search */
    0x0b80a0UL, /* fn_pf_pos_to_cell */
    0x0b95c0UL, /* fn_pf_has_hoppable */
    0x0bafb0UL, /* fn_pf_add_wall */
    0x0bb140UL, /* fn_pf_rem_wall */
    0x08ef80UL, /* fn_ds_set_size */
    0x08efb0UL, /* fn_ds_enable */
    0x03eba0UL, /* fn_mm_set_icon */
    0x03eb90UL, /* fn_mm_set_prio */
    0x03ec20UL, /* fn_mm_set_enabled */
    0x09acc0UL, /* fn_snd_kill */
    0x09ab20UL, /* fn_snd_killall */
    0x09af30UL, /* fn_snd_play1 */
    0x09b1b0UL, /* fn_snd_play2 */
    0x09b470UL, /* fn_snd_set_vol */
    0x098200UL, /* fn_snd_playing */
    0x09b850UL, /* fn_snd_set_mute */
    0x09b5e0UL, /* fn_snd_setparam */
    0x0b57f0UL, /* fn_fol_set_offset */
    0x0b5b20UL, /* fn_fol_stop */
    0x0b5580UL, /* fn_fol_is_following */
    0x11f720UL, /* fn_em_create_ent */
    0x185bd0UL, /* fn_klei_alloc */
    0x125bd0UL, /* fn_ent_proxy_ctor */
    0x67e1a0UL, /* ent_proxy_ctr */
    0x1b67a0UL, /* fn_nm_reference */
    0x105b00UL, /* fn_sim_call_lua */
    0x5af650UL, /* const_deg2rad */
    0x4d2310UL, /* const_ticktime */
    0x4e8148UL, /* const_anim_noframe */
    0x5f9690UL, /* g_empty_debug_str */
    0x4baa50UL, /* iat_clock */
  },
  /* rm3: Phase 4 — Opts 14/23/31 (+ Unified Client Opt 2): Replication & RM3 */
  {
    0x38f590UL, /* send_ser_if_chg */
    0x0a8c70UL, /* netcomp_serialize */
    0x0a86e0UL, /* netcomp_postser */
    0x10ec90UL, /* ent_serialize_fn */
    0x10f3e0UL, /* ent_postser_fn */
    0x10e170UL, /* ent_serialize_tags */
    0x38d100UL, /* bs_write_bits */
    0x38c540UL, /* bs_reset */
    0x38ca10UL, /* bs_add_bits_realloc */
    0x38d290UL, /* bs_write_bs */
    0x6234d0UL, /* bs_netorder_guard */
    0x6234ccUL, /* bs_netorder_flag */
    0x38f751UL, /* ssic_bsw_1 */
    0x38f7e8UL, /* ssic_bsw_2 */
    0x38f86bUL, /* ssic_bsw_3 */
    0x38f8d3UL, /* ssic_bsw_4 */
    0x4cbb60UL, /* vtbl_netcomp_rm3 */
    0x281a20UL, /* comp_getnet_this */
    0x25bca0UL, /* comp_getnet_null */
    0x36f470UL, /* comp_uses32_false */
    0x092fc0UL, /* comp_uses32_true */
    0x4c1550UL, /* vtbl_comp_dynshadow */
    0x4c1610UL, /* vtbl_comp_dynshadow2 */
    0x4c1790UL, /* vtbl_comp_follower */
    0x4c2750UL, /* vtbl_comp_light */
    0x4c2920UL, /* vtbl_comp_minimap */
    0x4c8830UL, /* vtbl_comp_transform */
    0x4cad50UL, /* vtbl_comp_soundemit */
    0x4cb390UL, /* vtbl_comp_animstate */
    0x4cb810UL, /* vtbl_comp_physics */
    0x4cc360UL, /* vtbl_comp_shardcli */
    0x4cc810UL, /* vtbl_comp_lightwatch */
    0x4ce090UL, /* vtbl_comp_mapexpl */
    0x240b70UL, /* set_vismask */
    0x240810UL, /* remove_all_maps */
    0x240720UL, /* vis_remove */
    0x240880UL, /* vis_insert */
    0x240dc0UL, /* update_preser */
    0x392330UL, /* dereference */
    0x38ed40UL, /* dereference_list */
  },
  /* stdlib: Klei Native Lua 5.1 Stdlib & VFS Entrypoints */
  {
    0x49da10UL, /* luaopen_io */
    0x4955f0UL, /* luaopen_os */
    0x49aaf0UL, /* luaopen_package */
    0x496360UL, /* db_errorfb */
    0x4893e0UL, /* lua_geterror */
    0x484cc0UL, /* lual_loadfile */
  },
  /* luna[33]: 18 proxy + 15 net_* classes */
  {
    { "Entity", 0x126ed0UL, 0x5b0648UL, 0x5b0650UL, 0x000000UL },
    { "Transform", 0x08c490UL, 0x5af378UL, 0x5af380UL, 0x000000UL },
    { "Physics", 0x0810f0UL, 0x5adf18UL, 0x5adf20UL, 0x000000UL },
    { "AnimState", 0x083070UL, 0x5ae3b8UL, 0x5ae3c0UL, 0x000000UL },
    { "Network", 0x08add0UL, 0x5af178UL, 0x5af180UL, 0x000000UL },
    { "Map", 0x079350UL, 0x5ad298UL, 0x5ad2a0UL, 0x000000UL },
    { "Sim", 0x132620UL, 0x5b0ba8UL, 0x5b0bb0UL, 0x000000UL },
    { "SoundEmitter", 0x087420UL, 0x5aee50UL, 0x5aee60UL, 0x000000UL },
    { "Light", 0x0802c0UL, 0x5add80UL, 0x5add90UL, 0x000000UL },
    { "LightWatcher", 0x074ac0UL, 0x5ace00UL, 0x5ace10UL, 0x000000UL },
    { "DynamicShadow", 0x0734e0UL, 0x5acd98UL, 0x5acda0UL, 0x000000UL },
    { "MiniMapEntity", 0x071770UL, 0x5acbb8UL, 0x5acbc0UL, 0x000000UL },
    { "Follower", 0x06b500UL, 0x5ac2e0UL, 0x5ac2f0UL, 0x000000UL },
    { "NetworkProxy", 0x2170e0UL, 0x5b4a68UL, 0x5b4a70UL, 0x000000UL },
    { "Pathfinder", 0x077d30UL, 0x5ad120UL, 0x5ad130UL, 0x000000UL },
    { "GroundCreep", 0x057fa0UL, 0x5aaf50UL, 0x5aaf60UL, 0x000000UL },
    { "GroundCreepEntity", 0x058270UL, 0x5aaf58UL, 0x5ab050UL, 0x000000UL },
    { "RoadManager", 0x05afb0UL, 0x5ab170UL, 0x5ab180UL, 0x000000UL },
    { "net_float", 0x112c60UL, 0x5aff30UL, 0x5aff40UL, 0x4d3410UL },
    { "net_byte", 0x112df0UL, 0x5affa0UL, 0x5affb0UL, 0x4d3460UL },
    { "net_shortint", 0x112f80UL, 0x5b0010UL, 0x5b0020UL, 0x4d34b0UL },
    { "net_ushortint", 0x113110UL, 0x5b0080UL, 0x5b0090UL, 0x4d3500UL },
    { "net_int", 0x1132a0UL, 0x5b00f0UL, 0x5b0100UL, 0x4d3550UL },
    { "net_uint", 0x113430UL, 0x5b0160UL, 0x5b0170UL, 0x4d35a0UL },
    { "net_bool", 0x112620UL, 0x5b01d0UL, 0x5b01e0UL, 0x4d35f0UL },
    { "net_hash", 0x1127b0UL, 0x5b0240UL, 0x5b0250UL, 0x4d3640UL },
    { "net_string", 0x112940UL, 0x5b02b0UL, 0x5b02c0UL, 0x4d3690UL },
    { "net_entity", 0x112ad0UL, 0x5b0320UL, 0x5b0330UL, 0x4d36e0UL },
    { "net_bytearray", 0x1135c0UL, 0x5b0390UL, 0x5b03a0UL, 0x000000UL },
    { "net_tinybyte", 0x113750UL, 0x5b0400UL, 0x5b0410UL, 0x4d3730UL },
    { "net_smallbyte", 0x1138e0UL, 0x5b0470UL, 0x5b0480UL, 0x4d3780UL },
    { "net_smallbytearray", 0x113a70UL, 0x5b04e0UL, 0x5b04f0UL, 0x000000UL },
    { "net_ushortarray", 0x113c00UL, 0x5b0550UL, 0x5b0560UL, 0x000000UL },
  }
};

/* Resolve a Luna<T>::RegType entry RVA by method name from a table base.
   Each MSVC Luna<T>::RegType entry is 24 bytes: { const char *name, mfunc, sfunc },
   terminated by a NULL name pointer. Returns 0 if not found. */
static inline uintptr_t sj_win64_find_luna_reg_rva(uintptr_t exe_base,
                                                   uintptr_t reg_table_rva,
                                                   const char *method_name)
{
  size_t i;
  if (!exe_base || !reg_table_rva || !method_name)
    return 0;
  for (i = 0; i < 512u; i++) {
    uintptr_t entry_rva = reg_table_rva + i * 24u;
    const char *const *name_slot = (const char *const *)(exe_base + entry_rva);
    const char *nm = *name_slot;
    if (!nm)
      break;
    if (strcmp(nm, method_name) == 0)
      return entry_rva;
  }
  return 0;
}

static inline const SjWin64EngineRvas *sj_dst_win64_rvas_for_timestamp(
    uint32_t timestamp, int is_client)
{
  if (!is_client && timestamp == g_sj_win64_rvas_srv_765779.timestamp)
    return &g_sj_win64_rvas_srv_765779;
  if (is_client && timestamp == g_sj_win64_rvas_cli_765779.timestamp)
    return &g_sj_win64_rvas_cli_765779;
  return NULL;
}

#endif /* SJ_DST_WIN64_RVAS_H */
