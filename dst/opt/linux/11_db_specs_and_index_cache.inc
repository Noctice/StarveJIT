#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
typedef struct SjDirectSpec {
  const char *class_name;
  const char *method_name;
  uintptr_t thunk_rva;
  uintptr_t cn_rva;
  uintptr_t reg_rva;
  uintptr_t expected_mfunc; /* PIE-relative RVA or virtual ptr-to-member (0x41/0x49) */
  int mfunc_is_rva;         /* 1 if mfunc is PIE+RVA, 0 if raw vtable offset+1 */
  void *native_fn;
  uint8_t nlua_args;
  uint8_t nnative_args;
  uint8_t arg_kinds[SJ_DIRECT_MAX_NATIVE_ARGS];
  uint8_t ret_kind;
  uint32_t flags;
  uint32_t (*str_hash_fn)(const char *s, size_t len);
} SjDirectSpec;

static const SjDirectSpec g_dst_direct_specs[] = {
  /* Transform (4) */
  { "Transform", "GetWorldPosition", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_GETWPOS, DST_OFF_DB_TRANSFORM_GETWPOS_M, 1,
    (void *)sj_dir_transform_get_world_pos, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_NUM3, SJ_DCALL_PURE_READ, NULL },
  { "Transform", "SetPosition", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SETPOS, DST_OFF_DB_TRANSFORM_SETPOS_M, 1,
    (void *)sj_dir_transform_set_pos, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Transform", "GetRotation", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_GETROT, DST_OFF_DB_TRANSFORM_GETROT_M, 1,
    (void *)sj_dir_transform_get_rot, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Transform", "SetRotation", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SETROT, DST_OFF_DB_TRANSFORM_SETROT_M, 1,
    (void *)sj_dir_transform_set_rot, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  /* Entity (7) */
  { "Entity", "HasTag", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_HASTAG, DST_OFF_DB_ENTITY_HASTAG_M, 1,
    (void *)sj_dir_ent_has_tag, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH }, SJ_DRET_BOOL,
    SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, sj_dst_string_hash },
  { "Entity", "AddTag", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_ADDTAG, DST_OFF_DB_ENTITY_ADDTAG_M, 1,
    (void *)sj_dir_ent_add_tag, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "Entity", "RemoveTag", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_REMOVETAG, DST_OFF_DB_ENTITY_REMOVETAG_M, 1,
    (void *)sj_dir_ent_remove_tag, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH }, SJ_DRET_VOID,
    SJ_DCALL_NOFPRCLOBBER, sj_dst_string_hash },
  { "Entity", "IsValid", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_ISVALID, DST_OFF_DB_ENTITY_ISVALID_M, 1,
    (void *)sj_dir_ent_is_valid, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL,
    SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, NULL },
  { "Entity", "IsVisible", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_ISVISIBLE, DST_OFF_DB_ENTITY_ISVISIBLE_M, 1,
    (void *)sj_dir_ent_is_visible, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_OPT_BOOL,
    SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, NULL },
  { "Entity", "IsAwake", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_ISAWAKE, DST_OFF_DB_ENTITY_ISAWAKE_M, 1,
    (void *)sj_dir_ent_is_awake, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL,
    SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, NULL },
  { "Entity", "GetGUID", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_GETGUID, DST_OFF_DB_ENTITY_GETGUID_M, 1,
    (void *)sj_dir_ent_get_guid, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Entity", "Show", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SHOW, DST_OFF_DB_ENTITY_SHOW_M, 1,
    (void *)sj_dir_ent_show, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },
  { "Entity", "Hide", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_HIDE, DST_OFF_DB_ENTITY_HIDE_M, 1,
    (void *)sj_dir_ent_hide, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },
  { "Entity", "SetPristine", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SETPRISTINE, DST_OFF_DB_ENTITY_SETPRISTINE_M, 1,
    (void *)sj_dir_ent_set_pristine, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },

  /* TheSim (3) */
  { "Sim", "GetTick", DST_OFF_DB_SIM_THUNK, DST_OFF_DB_SIM_CN,
    DST_OFF_DB_SIM_GETTICK, DST_OFF_DB_SIM_GETTICK_M, 1,
    (void *)sj_dir_sim_get_tick, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Sim", "GetStep", DST_OFF_DB_SIM_THUNK, DST_OFF_DB_SIM_CN,
    DST_OFF_DB_SIM_GETSTEP, DST_OFF_DB_SIM_GETSTEP_M, 1,
    (void *)sj_dir_sim_get_step, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Sim", "GetTickTime", DST_OFF_DB_SIM_THUNK, DST_OFF_DB_SIM_CN,
    DST_OFF_DB_SIM_GETTICKTIME, DST_OFF_DB_SIM_GETTICKTIME_M, 1,
    (void *)sj_dir_sim_get_tick_time, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },

  /* Physics (10) */
  { "Physics", "SetMotorVel", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETMVEL, DST_OFF_DB_PHYSICS_SETMVEL_M, 1,
    (void *)sj_dir_phys_set_motor_vel, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "GetMotorSpeed", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETMSPD, DST_OFF_DB_PHYSICS_GETMSPD_M, 1,
    (void *)sj_dir_phys_get_motor_speed, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "SetCollisionMask", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETCMASK, DST_OFF_DB_PHYSICS_SETCMASK_M, 1,
    (void *)sj_dir_phys_set_coll_mask, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "CollidesWith", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_COLLWITH, DST_OFF_DB_PHYSICS_COLLWITH_M, 1,
    (void *)sj_dir_phys_collides_with, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "ClearCollidesWith", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_CLRCOLLWITH, DST_OFF_DB_PHYSICS_CLRCOLLWITH_M, 1,
    (void *)sj_dir_phys_clear_collides_with, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "ClearCollisionMask", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_CLRCMASK, DST_OFF_DB_PHYSICS_CLRCMASK_M, 1,
    (void *)sj_dir_phys_clear_coll_mask, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "Stop", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_STOP, DST_OFF_DB_PHYSICS_STOP_M, 1,
    (void *)sj_dir_phys_stop, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetMotorVelOverride", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETMVELOVR, DST_OFF_DB_PHYSICS_SETMVELOVR_M, 1,
    (void *)sj_dir_phys_set_motor_vel_override, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "ClearMotorVelOverride", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_CLRMVELOVR, DST_OFF_DB_PHYSICS_CLRMVELOVR_M, 1,
    (void *)sj_dir_phys_clear_motor_vel_override, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "Teleport", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_TELEPORT, DST_OFF_DB_PHYSICS_TELEPORT_M, 1,
    (void *)sj_dir_phys_teleport, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  /* AnimState (2) */
  { "AnimState", "IsCurrentAnimation", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_ISCURANIM, DST_OFF_DB_ANIM_ISCURANIM_M, 1,
    (void *)sj_dir_anim_is_current_animation, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH }, SJ_DRET_BOOL,
    SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, sj_dst_string_hash },
  { "AnimState", "AnimDone", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_ANIMDONE, DST_OFF_DB_ANIM_ANIMDONE_M, 1,
    (void *)sj_dir_anim_done, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_PURE_READ, NULL },

  /* Map (2) */
  { "Map", "GetTileAtPoint", DST_OFF_DB_MAP_THUNK, DST_OFF_DB_MAP_CN,
    DST_OFF_DB_MAP_GETTILEATPT, DST_OFF_DB_MAP_GETTILEATPT_M, 1,
    (void *)sj_dir_map_get_tile_at_point, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM },
    SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Map", "IsVisualGroundAtPoint", DST_OFF_DB_MAP_THUNK, DST_OFF_DB_MAP_CN,
    DST_OFF_DB_MAP_ISVISGNDATPT, DST_OFF_DB_MAP_ISVISGNDATPT_M, 1,
    (void *)sj_dir_map_is_visual_ground_at_point, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM },
    SJ_DRET_BOOL, SJ_DCALL_PURE_READ, NULL },

  /* Scalar net_* value() & set() (20) */
  { "net_float", "value", DST_OFF_DB_NV_FLOAT_THUNK, DST_OFF_DB_NV_FLOAT_CN,
    DST_OFF_DB_NV_FLOAT_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_float_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_float", "set", DST_OFF_DB_NV_FLOAT_THUNK, DST_OFF_DB_NV_FLOAT_CN,
    DST_OFF_DB_NV_FLOAT_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_float_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  { "net_byte", "value", DST_OFF_DB_NV_BYTE_THUNK, DST_OFF_DB_NV_BYTE_CN,
    DST_OFF_DB_NV_BYTE_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_u8_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_byte", "set", DST_OFF_DB_NV_BYTE_THUNK, DST_OFF_DB_NV_BYTE_CN,
    DST_OFF_DB_NV_BYTE_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_byte_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  { "net_shortint", "value", DST_OFF_DB_NV_SHORT_THUNK, DST_OFF_DB_NV_SHORT_CN,
    DST_OFF_DB_NV_SHORT_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_shortint_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_shortint", "set", DST_OFF_DB_NV_SHORT_THUNK, DST_OFF_DB_NV_SHORT_CN,
    DST_OFF_DB_NV_SHORT_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_shortint_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  { "net_ushortint", "value", DST_OFF_DB_NV_USHORT_THUNK, DST_OFF_DB_NV_USHORT_CN,
    DST_OFF_DB_NV_USHORT_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_ushortint_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_ushortint", "set", DST_OFF_DB_NV_USHORT_THUNK, DST_OFF_DB_NV_USHORT_CN,
    DST_OFF_DB_NV_USHORT_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_ushortint_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  { "net_int", "value", DST_OFF_DB_NV_INT_THUNK, DST_OFF_DB_NV_INT_CN,
    DST_OFF_DB_NV_INT_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_int_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_int", "set", DST_OFF_DB_NV_INT_THUNK, DST_OFF_DB_NV_INT_CN,
    DST_OFF_DB_NV_INT_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_int_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  { "net_uint", "value", DST_OFF_DB_NV_UINT_THUNK, DST_OFF_DB_NV_UINT_CN,
    DST_OFF_DB_NV_UINT_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_u32_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_uint", "set", DST_OFF_DB_NV_UINT_THUNK, DST_OFF_DB_NV_UINT_CN,
    DST_OFF_DB_NV_UINT_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_uint_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  { "net_bool", "value", DST_OFF_DB_NV_BOOL_THUNK, DST_OFF_DB_NV_BOOL_CN,
    DST_OFF_DB_NV_BOOL_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_bool_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL,
    SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, NULL },
  { "net_bool", "set", DST_OFF_DB_NV_BOOL_THUNK, DST_OFF_DB_NV_BOOL_CN,
    DST_OFF_DB_NV_BOOL_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_bool_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },

  { "net_hash", "value", DST_OFF_DB_NV_HASH_THUNK, DST_OFF_DB_NV_HASH_CN,
    DST_OFF_DB_NV_HASH_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_u32_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_hash", "set", DST_OFF_DB_NV_HASH_THUNK, DST_OFF_DB_NV_HASH_CN,
    DST_OFF_DB_NV_HASH_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_hash_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH }, SJ_DRET_VOID, 0, sj_dst_string_hash },

  { "net_tinybyte", "value", DST_OFF_DB_NV_TINYBYTE_THUNK, DST_OFF_DB_NV_TINYBYTE_CN,
    DST_OFF_DB_NV_TINYBYTE_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_u8_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_tinybyte", "set", DST_OFF_DB_NV_TINYBYTE_THUNK, DST_OFF_DB_NV_TINYBYTE_CN,
    DST_OFF_DB_NV_TINYBYTE_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_tinybyte_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  { "net_smallbyte", "value", DST_OFF_DB_NV_SMBYTE_THUNK, DST_OFF_DB_NV_SMBYTE_CN,
    DST_OFF_DB_NV_SMBYTE_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_u8_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_smallbyte", "set", DST_OFF_DB_NV_SMBYTE_THUNK, DST_OFF_DB_NV_SMBYTE_CN,
    DST_OFF_DB_NV_SMBYTE_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_smallbyte_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  /* Opt 27 Round 2: Transform (+6) */
  { "Transform", "SetScale", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SETSCALE, DST_OFF_DB_TRANSFORM_SETSCALE_M, 1,
    (void *)sj_dir_transform_set_scale, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Transform", "SetNoFaced", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SETNOFACED, DST_OFF_DB_TRANSFORM_SETNOF_M, 1,
    (void *)sj_dir_transform_set_nofaced, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Transform", "SetTwoFaced", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SET2FACED, DST_OFF_DB_TRANSFORM_SET2F_M, 1,
    (void *)sj_dir_transform_set_twofaced, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Transform", "SetFourFaced", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SET4FACED, DST_OFF_DB_TRANSFORM_SET4F_M, 1,
    (void *)sj_dir_transform_set_fourfaced, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Transform", "SetSixFaced", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SET6FACED, DST_OFF_DB_TRANSFORM_SET6F_M, 1,
    (void *)sj_dir_transform_set_sixfaced, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Transform", "SetEightFaced", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SET8FACED, DST_OFF_DB_TRANSFORM_SET8F_M, 1,
    (void *)sj_dir_transform_set_eightfaced, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },

  /* Opt 27 Round 2: Physics (+6) */
  { "Physics", "GetRadius", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETRADIUS, DST_OFF_DB_PHYSICS_GETRADIUS_M, 1,
    (void *)sj_dir_phys_get_radius, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "SetMass", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETMASS, DST_OFF_DB_PHYSICS_SETMASS_M, 1,
    (void *)sj_dir_phys_set_mass, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetCollisionGroup", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETCGROUP, DST_OFF_DB_PHYSICS_SETCGROUP_M, 1,
    (void *)sj_dir_phys_set_cgroup, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetFriction", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETFRIC, DST_OFF_DB_PHYSICS_SETFRIC_M, 1,
    (void *)sj_dir_phys_set_friction, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetRestitution", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETREST, DST_OFF_DB_PHYSICS_SETREST_M, 1,
    (void *)sj_dir_phys_set_restitution, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetDamping", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETDAMP, DST_OFF_DB_PHYSICS_SETDAMP_M, 1,
    (void *)sj_dir_phys_set_damping, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  /* Opt 27 Round 2: AnimState (+18) */
  { "AnimState", "PlayAnimation", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_PLAYANIM, DST_OFF_DB_ANIM_PLAYANIM_M, 1,
    (void *)sj_dir_anim_play_anim1, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH }, SJ_DRET_VOID, 0, sj_dst_string_hash },
  { "AnimState", "PushAnimation", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_PUSHANIM, DST_OFF_DB_ANIM_PUSHANIM_M, 1,
    (void *)sj_dir_anim_push_anim2, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, SJ_DARG_STRICT_BOOL },
    SJ_DRET_VOID, 0, sj_dst_string_hash },
  { "AnimState", "SetBuild", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETBUILD, DST_OFF_DB_ANIM_SETBUILD_M, 1,
    (void *)sj_dir_anim_set_build, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH }, SJ_DRET_VOID, 0, sj_dst_string_hash },
  { "AnimState", "SetBank", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETBANK, DST_OFF_DB_ANIM_SETBANK_M, 1,
    (void *)sj_dir_anim_set_bank, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH }, SJ_DRET_VOID, 0, sj_dst_string_hash },
  { "AnimState", "SetLayer", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETLAYER, DST_OFF_DB_ANIM_SETLAYER_M, 1,
    (void *)sj_dir_anim_set_layer, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "Pause", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_PAUSE, DST_OFF_DB_ANIM_PAUSE_M, 1,
    (void *)sj_dir_anim_pause, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "Resume", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_RESUME, DST_OFF_DB_ANIM_RESUME_M, 1,
    (void *)sj_dir_anim_resume, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetPercent", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETPERCENT, DST_OFF_DB_ANIM_SETPERCENT_M, 1,
    (void *)sj_dir_anim_set_percent, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetTime", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETTIME, DST_OFF_DB_ANIM_SETTIME_M, 1,
    (void *)sj_dir_anim_set_time, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetDeltaTimeMultiplier", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETDTMUL, DST_OFF_DB_ANIM_SETDTMUL_M, 1,
    (void *)sj_dir_anim_set_dt_mult, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "OverrideSymbol", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_OVRSYM, DST_OFF_DB_ANIM_OVRSYM_M, 1,
    (void *)sj_dir_anim_override_symbol, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_STR_PTR, SJ_DARG_STR_PTR },
    SJ_DRET_VOID, 0, NULL },
  { "AnimState", "ClearOverrideSymbol", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_CLROVRSYM, DST_OFF_DB_ANIM_CLROVRSYM_M, 1,
    (void *)sj_dir_anim_clear_override_symbol, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetFinalOffset", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETFINOFS, DST_OFF_DB_ANIM_SETFINOFS_M, 1,
    (void *)sj_dir_anim_set_final_offset, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetSortOrder", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETSORTORD, DST_OFF_DB_ANIM_SETSORTORD_M, 1,
    (void *)sj_dir_anim_set_sort_order, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetOrientation", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETORIENT, DST_OFF_DB_ANIM_SETORIENT_M, 1,
    (void *)sj_dir_anim_set_orientation1, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "ClearBloomEffectHandle", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_CLRBLOOM, DST_OFF_DB_ANIM_CLRBLOOM_M, 1,
    (void *)sj_dir_anim_clear_bloom, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetBloomEffectHandle", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETBLOOM, DST_OFF_DB_ANIM_SETBLOOM_M, 1,
    (void *)sj_dir_anim_set_bloom, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetHaunted", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETHAUNT, DST_OFF_DB_ANIM_SETHAUNT_M, 1,
    (void *)sj_dir_anim_set_haunted, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },

  /* Opt 27 Round 2: SoundEmitter (+3) */
  { "SoundEmitter", "PlaySound", DST_OFF_DB_SOUND_THUNK, DST_OFF_DB_SOUND_CN,
    DST_OFF_DB_SOUND_PLAY, DST_OFF_DB_SOUND_PLAY_M, 1,
    (void *)sj_dir_sound_play1, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "SoundEmitter", "KillSound", DST_OFF_DB_SOUND_THUNK, DST_OFF_DB_SOUND_CN,
    DST_OFF_DB_SOUND_KILL, DST_OFF_DB_SOUND_KILL_M, 1,
    (void *)sj_dir_sound_kill, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "SoundEmitter", "KillAllSounds", DST_OFF_DB_SOUND_THUNK, DST_OFF_DB_SOUND_CN,
    DST_OFF_DB_SOUND_KILLALL, DST_OFF_DB_SOUND_KILLALL_M, 1,
    (void *)sj_dir_sound_kill_all, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },

  /* Opt 27 Round 2: DynamicShadow (+2) */
  { "DynamicShadow", "SetSize", DST_OFF_DB_DYNSHAD_THUNK, DST_OFF_DB_DYNSHAD_CN,
    DST_OFF_DB_DYNSHAD_SETSIZE, DST_OFF_DB_DYNSHAD_SETSIZE_M, 1,
    (void *)sj_dir_dynshadow_set_size, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "DynamicShadow", "Enable", DST_OFF_DB_DYNSHAD_THUNK, DST_OFF_DB_DYNSHAD_CN,
    DST_OFF_DB_DYNSHAD_ENABLE, DST_OFF_DB_DYNSHAD_ENABLE_M, 1,
    (void *)sj_dir_dynshadow_enable, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },

  /* Opt 27 Round 2: Light (+5) */
  { "Light", "Enable", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_ENABLE, DST_OFF_DB_LIGHT_ENABLE_M, 1,
    (void *)sj_dir_light_enable, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "Light", "SetRadius", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_SETRADIUS, DST_OFF_DB_LIGHT_SETRADIUS_M, 1,
    (void *)sj_dir_light_set_radius, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Light", "SetFalloff", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_SETFALLOFF, DST_OFF_DB_LIGHT_SETFALLOFF_M, 1,
    (void *)sj_dir_light_set_falloff, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Light", "SetIntensity", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_SETINTENS, DST_OFF_DB_LIGHT_SETINTENS_M, 1,
    (void *)sj_dir_light_set_intensity, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Light", "SetColour", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_SETCOLOUR, DST_OFF_DB_LIGHT_SETCOLOUR_M, 1,
    (void *)sj_dir_light_set_colour, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  /* Opt 27 Round 2: MiniMapEntity (+2) */
  { "MiniMapEntity", "SetIcon", DST_OFF_DB_MINIMAP_THUNK, DST_OFF_DB_MINIMAP_CN,
    DST_OFF_DB_MINIMAP_SETICON, DST_OFF_DB_MINIMAP_SETICON_M, 1,
    (void *)sj_dir_minimap_set_icon, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "MiniMapEntity", "SetPriority", DST_OFF_DB_MINIMAP_THUNK, DST_OFF_DB_MINIMAP_CN,
    DST_OFF_DB_MINIMAP_SETPRIO, DST_OFF_DB_MINIMAP_SETPRIO_M, 1,
    (void *)sj_dir_minimap_set_priority, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },

  /* Opt 35 Round 3: Entity (+5) */
  { "Entity", "SetCanSleep", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SETCANSLEEP, DST_OFF_DB_ENTITY_SETCANSLEEP_M, 1,
    (void *)sj_dir_ent_set_can_sleep, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },
  { "Entity", "SetInLimbo", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SETINLIMBO, DST_OFF_DB_ENTITY_SETINLIMBO_M, 1,
    (void *)sj_dir_ent_set_in_limbo, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },
  { "Entity", "SetClickable", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SETCLICKABLE, DST_OFF_DB_ENTITY_SETCLICKABLE_M, 1,
    (void *)sj_dir_ent_set_clickable, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },
  { "Entity", "SetPrefabName", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SETPREFAB, DST_OFF_DB_ENTITY_SETPREFAB_M, 1,
    (void *)sj_dir_ent_set_prefab_name, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "Entity", "SetAABB", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SETAABB, DST_OFF_DB_ENTITY_SETAABB_M, 1,
    (void *)sj_dir_ent_set_aabb, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  /* Opt 35 Round 3: Transform (+5) */
  { "Transform", "GetFacing", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_GETFACING, DST_OFF_DB_TRANSFORM_GETFACING_M, 1,
    (void *)sj_dir_transform_get_facing, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Transform", "GetFacingRotation", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_GETFROT, DST_OFF_DB_TRANSFORM_GETFROT_M, 1,
    (void *)sj_dir_transform_get_facing_rot, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Transform", "GetScale", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_GETSCALE, DST_OFF_DB_TRANSFORM_GETSCALE_M, 1,
    (void *)sj_dir_transform_get_scale, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_NUM3, SJ_DCALL_PURE_READ, NULL },
  { "Transform", "UpdateTransform", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_UPDATE, DST_OFF_DB_TRANSFORM_UPDATE_M, 1,
    (void *)sj_dir_transform_update, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Transform", "ClearTransformationHistory", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_CLRHIST, DST_OFF_DB_TRANSFORM_CLRHIST_M, 1,
    (void *)sj_dir_transform_clear_hist, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },

  /* Opt 35 Round 3: Physics (+10) */
  { "Physics", "IsActive", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_ISACTIVE, DST_OFF_DB_PHYSICS_ISACTIVE_M, 1,
    (void *)sj_dir_phys_is_active, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, NULL },
  { "Physics", "GetMass", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETMASS, DST_OFF_DB_PHYSICS_GETMASS_M, 1,
    (void *)sj_dir_phys_get_mass, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "GetHeight", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETHEIGHT, DST_OFF_DB_PHYSICS_GETHEIGHT_M, 1,
    (void *)sj_dir_phys_get_height, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "GetCollisionMask", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETCMASK, DST_OFF_DB_PHYSICS_GETCMASK_M, 1,
    (void *)sj_dir_phys_get_coll_mask, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "GetCollisionGroup", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETCGROUP, DST_OFF_DB_PHYSICS_GETCGROUP_M, 1,
    (void *)sj_dir_phys_get_coll_group, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "GetVelocity", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETVEL, DST_OFF_DB_PHYSICS_GETVEL_M, 1,
    (void *)sj_dir_phys_get_velocity, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_NUM3, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "GetMotorVel", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETMVEL, DST_OFF_DB_PHYSICS_GETMVEL_M, 1,
    (void *)sj_dir_phys_get_motor_vel, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_NUM3, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "SetCollides", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETCOLL, DST_OFF_DB_PHYSICS_SETCOLL_M, 1,
    (void *)sj_dir_phys_set_collides, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetTempMass0", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETTEMPM0, DST_OFF_DB_PHYSICS_SETTEMPM0_M, 1,
    (void *)sj_dir_phys_set_temp_mass0, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "ClearTransformationHistory", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_CLRHIST, DST_OFF_DB_PHYSICS_CLRHIST_M, 1,
    (void *)sj_dir_phys_clear_hist, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },

  /* Opt 35 Round 3: AnimState (+10) */
  { "AnimState", "Hide", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_HIDE, DST_OFF_DB_ANIM_HIDE_M, 1,
    (void *)sj_dir_anim_hide, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "Show", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SHOW, DST_OFF_DB_ANIM_SHOW_M, 1,
    (void *)sj_dir_anim_show_legacy, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "HideSymbol", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_HIDESYM, DST_OFF_DB_ANIM_HIDESYM_M, 1,
    (void *)sj_dir_anim_hide_sym, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "ShowSymbol", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SHOWSYM, DST_OFF_DB_ANIM_SHOWSYM_M, 1,
    (void *)sj_dir_anim_show_sym, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetHue", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETHUE, DST_OFF_DB_ANIM_SETHUE_M, 1,
    (void *)sj_dir_anim_set_hue, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetSaturation", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETSAT, DST_OFF_DB_ANIM_SETSAT_M, 1,
    (void *)sj_dir_anim_set_saturation, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetBrightness", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETBRIGHT, DST_OFF_DB_ANIM_SETBRIGHT_M, 1,
    (void *)sj_dir_anim_set_brightness, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetFrame", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETFRAME, DST_OFF_DB_ANIM_SETFRAME_M, 1,
    (void *)sj_dir_anim_set_frame, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "GetLayer", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_GETLAYER, DST_OFF_DB_ANIM_GETLAYER_M, 1,
    (void *)sj_dir_anim_get_layer, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "AnimState", "ClearAllOverrideSymbols", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_CLRALLOVR, DST_OFF_DB_ANIM_CLRALLOVR_M, 1,
    (void *)sj_dir_anim_clear_all_override_symbols, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },

  /* Opt 35 Round 3: Light (+5) */
  { "Light", "IsEnabled", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_ISENABLED, DST_OFF_DB_LIGHT_ISENABLED_M, 1,
    (void *)sj_dir_light_is_enabled, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, NULL },
  { "Light", "GetRadius", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_GETRADIUS, DST_OFF_DB_LIGHT_GETRADIUS_M, 1,
    (void *)sj_dir_light_get_radius, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Light", "GetFalloff", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_GETFALLOFF, DST_OFF_DB_LIGHT_GETFALLOFF_M, 1,
    (void *)sj_dir_light_get_falloff, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Light", "GetIntensity", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_GETINTENS, DST_OFF_DB_LIGHT_GETINTENS_M, 1,
    (void *)sj_dir_light_get_intensity, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Light", "EnableClientModulation", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_ENCLIMOD, DST_OFF_DB_LIGHT_ENCLIMOD_M, 1,
    (void *)sj_dir_light_enable_client_mod, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },

  /* Opt 35 Round 3: SoundEmitter (+1) */
  { "SoundEmitter", "PlayingSound", DST_OFF_DB_SOUND_THUNK, DST_OFF_DB_SOUND_CN,
    DST_OFF_DB_SOUND_PLAYING, DST_OFF_DB_SOUND_PLAYING_M, 1,
    (void *)sj_dir_sound_playing, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_BOOL, SJ_DCALL_PURE_READ, NULL },

  /* Opt 35 Round 3: Network (+1) */
  { "Network", "GetNetworkID", DST_OFF_DB_NETWORK_THUNK, DST_OFF_DB_NETWORK_CN,
    DST_OFF_DB_NETWORK_GETNETID, DST_OFF_DB_NETWORK_GETNETID_M, 1,
    (void *)sj_dir_network_get_netid, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },

  /* Opt 39B Round 4: Scalar net_*:set_local(v) (+10) */
  { "net_float", "set_local", DST_OFF_DB_NV_FLOAT_THUNK, DST_OFF_DB_NV_FLOAT_CN,
    DST_OFF_DB_NV_FLOAT_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_float_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "net_byte", "set_local", DST_OFF_DB_NV_BYTE_THUNK, DST_OFF_DB_NV_BYTE_CN,
    DST_OFF_DB_NV_BYTE_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_byte_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "net_shortint", "set_local", DST_OFF_DB_NV_SHORT_THUNK, DST_OFF_DB_NV_SHORT_CN,
    DST_OFF_DB_NV_SHORT_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_shortint_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "net_ushortint", "set_local", DST_OFF_DB_NV_USHORT_THUNK, DST_OFF_DB_NV_USHORT_CN,
    DST_OFF_DB_NV_USHORT_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_ushortint_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "net_int", "set_local", DST_OFF_DB_NV_INT_THUNK, DST_OFF_DB_NV_INT_CN,
    DST_OFF_DB_NV_INT_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_int_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "net_uint", "set_local", DST_OFF_DB_NV_UINT_THUNK, DST_OFF_DB_NV_UINT_CN,
    DST_OFF_DB_NV_UINT_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_uint_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "net_bool", "set_local", DST_OFF_DB_NV_BOOL_THUNK, DST_OFF_DB_NV_BOOL_CN,
    DST_OFF_DB_NV_BOOL_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_bool_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "net_hash", "set_local", DST_OFF_DB_NV_HASH_THUNK, DST_OFF_DB_NV_HASH_CN,
    DST_OFF_DB_NV_HASH_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_hash_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH }, SJ_DRET_VOID, 0, sj_dst_string_hash },
  { "net_tinybyte", "set_local", DST_OFF_DB_NV_TINYBYTE_THUNK, DST_OFF_DB_NV_TINYBYTE_CN,
    DST_OFF_DB_NV_TINYBYTE_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_tinybyte_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "net_smallbyte", "set_local", DST_OFF_DB_NV_SMBYTE_THUNK, DST_OFF_DB_NV_SMBYTE_CN,
    DST_OFF_DB_NV_SMBYTE_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_smallbyte_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
};

static const size_t k_direct_bridge_r7_count = 93u;
static const size_t k_direct_bridge_r8_count = 130u;

static int g_opt_postspawn_fast = 0;

static SjAnimRgbaMru g_anim_add_mru = { NULL, 0, 0, 0, 0, 0, 0 };
static SjAnimRgbaMru g_anim_mult_mru = { NULL, 0, 0, 0, 0, 0, 0 };

/* Opt 41: Fast cEntity::PostSpawn (0x1a9d00) skipping 30+ noop PostSpawn vtables
   and redundant virtual GetComponentTypeID scans on dedicated server. */
static void sj_ent_post_spawn_fast(uint8_t *ent)
{
  if (!g_opt_postspawn_fast) {
    ((ent_void_fn)(g_opt_pie + DST_OFF_ENT_POST_SPAWN_FN))(ent);
    return;
  }
  {
    typedef void (*comp_void_fn)(void *comp);
    void *ps_noop = (void *)(g_opt_pie + DST_OFF_COMP_POSTSPAWN_NOOP);
    void **it = *(void ***)(ent + 0xd0);
    uint8_t can_sleep = ent[0x1b3];
    uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);

    while (it < *(void ***)(ent + 0xd8)) {
      void *comp = *it;
      void *const *vt = *(void *const *const *)comp;
      void *ps_fn = vt[0x40 / sizeof(void *)];
      if (ps_fn != ps_noop)
        ((comp_void_fn)ps_fn)(comp);
      it++;
    }
    /* Match 0x1a9d32..0x1a9d73: if entity has cNetworkComponent, clear bit; then
       OR with nm[0x2d1] (server=1) and AND into ent[0x1ae]. */
    if (*(void *const *)(ent + 0x1b8) != NULL)
      can_sleep = 0u;
    if (nm)
      can_sleep |= nm[0x2d1];
    ent[0x1ae] &= can_sleep;
    ent[0x1b3] = can_sleep;
  }
}

#if SJ_DIRECT_MAX_NATIVE_ARGS >= 5
static int32_t sj_dir_anim_set_add_colour5(void *proxy, double r, double g, double b, double a)
{
  typedef void (*anim_setcol_fn)(void *comp, const uint32_t *rgba);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint32_t cur, rgba;
  if (!comp) return -1;
  cur = *(const uint32_t *)(comp + 0xac);
  if (g_opt_anim_rgba_dedup) {
    if (sj_anim_rgba_mru_hit(&g_anim_add_mru, comp, cur, r, g, b, a))
      return 0;
    if (sj_anim_rgba_dedup_raw(cur, r, g, b, a, &rgba)) {
      sj_anim_rgba_mru_store(&g_anim_add_mru, comp, r, g, b, a, rgba);
      return 0;
    }
  } else {
    rgba = sj_anim_pack_rgba(r, g, b, a);
  }
  ((anim_setcol_fn)(g_opt_pie + DST_OFF_ANIM_SETADDCOL_FN))(comp, &rgba);
  if (g_opt_anim_rgba_dedup)
    sj_anim_rgba_mru_store(&g_anim_add_mru, comp, r, g, b, a, rgba);
  return 0;
}

static int32_t sj_dir_anim_set_mult_colour5(void *proxy, double r, double g, double b, double a)
{
  typedef void (*anim_setcol_fn)(void *comp, const uint32_t *rgba);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint32_t cur, rgba;
  if (!comp) return -1;
  cur = *(const uint32_t *)(comp + 0xb0);
  if (g_opt_anim_rgba_dedup) {
    if (sj_anim_rgba_mru_hit(&g_anim_mult_mru, comp, cur, r, g, b, a))
      return 0;
    if (sj_anim_rgba_dedup_raw(cur, r, g, b, a, &rgba)) {
      sj_anim_rgba_mru_store(&g_anim_mult_mru, comp, r, g, b, a, rgba);
      return 0;
    }
  } else {
    rgba = sj_anim_pack_rgba(r, g, b, a);
  }
  ((anim_setcol_fn)(g_opt_pie + DST_OFF_ANIM_SETMULTCOL_FN))(comp, &rgba);
  if (g_opt_anim_rgba_dedup)
    sj_anim_rgba_mru_store(&g_anim_mult_mru, comp, r, g, b, a, rgba);
  return 0;
}
#endif

/* Opt 35: Fast AnimState:SetAddColour (0xd8ae0) & SetMultColour (0xd8840) hooks
   with identical-colour early exit (eliminates 8,733+ redundant frozen UpdateTint calls). */
typedef int (*anim_lua_method_fn)(void *proxy, lua_State *L);
static anim_lua_method_fn g_orig_anim_set_add_colour  = NULL;
static anim_lua_method_fn g_orig_anim_set_mult_colour = NULL;

static int sj_anim_set_add_colour_hook(void *proxy, lua_State *L)
{
  typedef void (*anim_setcol_fn)(void *comp, const uint32_t *rgba);
  uint8_t *comp;
  comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (comp &&
      lua_type(L, 1) == LUA_TNUMBER &&
      lua_type(L, 2) == LUA_TNUMBER &&
      lua_type(L, 3) == LUA_TNUMBER &&
      lua_type(L, 4) == LUA_TNUMBER) {
    double r = lua_tonumber(L, 1), g = lua_tonumber(L, 2);
    double b = lua_tonumber(L, 3), a = lua_tonumber(L, 4);
    uint32_t cur = *(const uint32_t *)(comp + 0xac);
    uint32_t rgba;
    if (g_opt_anim_rgba_dedup) {
      if (sj_anim_rgba_mru_hit(&g_anim_add_mru, comp, cur, r, g, b, a))
        return 0;
      if (sj_anim_rgba_dedup_raw(cur, r, g, b, a, &rgba)) {
        sj_anim_rgba_mru_store(&g_anim_add_mru, comp, r, g, b, a, rgba);
        return 0;
      }
    } else {
      rgba = sj_anim_pack_rgba(r, g, b, a);
    }
    ((anim_setcol_fn)(g_opt_pie + DST_OFF_ANIM_SETADDCOL_FN))(comp, &rgba);
    if (g_opt_anim_rgba_dedup)
      sj_anim_rgba_mru_store(&g_anim_add_mru, comp, r, g, b, a, rgba);
    return 0;
  }
  return g_orig_anim_set_add_colour(proxy, L);
}

static int sj_anim_set_mult_colour_hook(void *proxy, lua_State *L)
{
  typedef void (*anim_setcol_fn)(void *comp, const uint32_t *rgba);
  uint8_t *comp;
  comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (comp &&
      lua_type(L, 1) == LUA_TNUMBER &&
      lua_type(L, 2) == LUA_TNUMBER &&
      lua_type(L, 3) == LUA_TNUMBER &&
      lua_type(L, 4) == LUA_TNUMBER) {
    double r = lua_tonumber(L, 1), g = lua_tonumber(L, 2);
    double b = lua_tonumber(L, 3), a = lua_tonumber(L, 4);
    uint32_t cur = *(const uint32_t *)(comp + 0xb0);
    uint32_t rgba;
    if (g_opt_anim_rgba_dedup) {
      if (sj_anim_rgba_mru_hit(&g_anim_mult_mru, comp, cur, r, g, b, a))
        return 0;
      if (sj_anim_rgba_dedup_raw(cur, r, g, b, a, &rgba)) {
        sj_anim_rgba_mru_store(&g_anim_mult_mru, comp, r, g, b, a, rgba);
        return 0;
      }
    } else {
      rgba = sj_anim_pack_rgba(r, g, b, a);
    }
    ((anim_setcol_fn)(g_opt_pie + DST_OFF_ANIM_SETMULTCOL_FN))(comp, &rgba);
    if (g_opt_anim_rgba_dedup)
      sj_anim_rgba_mru_store(&g_anim_mult_mru, comp, r, g, b, a, rgba);
    return 0;
  }
  return g_orig_anim_set_mult_colour(proxy, L);
}

static int install_opt_anim_colour_fast(void)
{
  /* 0xd8ae0 & 0xd8840: endbr64; push r12 (2B); push rbp (1B); push rbx (1B);
     mov rbx, rdi (3B) -> 7B stolen after endbr64 */
  static const uint8_t p_col[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x53, 0x48,0x89,0xfb, 0x48,0x81,0xec,0xb0,0x00
  };
  static const uint8_t p_add_fn[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x8b,0x06, 0x39,0x87,0xac,0x00,0x00,0x00, 0x75,0x02,0xc3,0x90
  };
  static const uint8_t p_mult_fn[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x8b,0x06, 0x39,0x87,0xb0,0x00,0x00,0x00, 0x75,0x02,0xc3,0x90
  };
  void *o_add = NULL, *o_mult = NULL;
  int ok = 0;

  if (opt_verify_bytes(DST_OFF_ANIM_SETADDCOL_FN, p_add_fn, sizeof(p_add_fn), "canim_setaddcol") &&
      opt_install_callorig(DST_OFF_ANIM_SETADDCOL_M, p_col, 7,
                           (void *)sj_anim_set_add_colour_hook, &o_add,
                           "anim_setaddcol")) {
    g_orig_anim_set_add_colour = (anim_lua_method_fn)o_add;
    ok = 1;
  }
  if (opt_verify_bytes(DST_OFF_ANIM_SETMULTCOL_FN, p_mult_fn, sizeof(p_mult_fn), "canim_setmultcol") &&
      opt_install_callorig(DST_OFF_ANIM_SETMULTCOL_M, p_col, 7,
                           (void *)sj_anim_set_mult_colour_hook, &o_mult,
                           "anim_setmultcol")) {
    g_orig_anim_set_mult_colour = (anim_lua_method_fn)o_mult;
    ok = 1;
  }
  return ok;
}

static int g_direct_bridge_r9_on = 1;
static int g_direct_bridge_r11_raytest_ok = 0;
static int g_direct_bridge_r17_ok = 0;
static int g_direct_bridge_r18_ok = 0;
static int g_direct_bridge_r19_ok = 0;
static int g_direct_bridge_r20_ok = 0;
static int g_direct_bridge_r21_ok = 0;
static int g_direct_bridge_r24_ok = 0;
static int g_direct_bridge_r25_ok = 0;
static int g_direct_bridge_r26_ok = 0;
static int g_direct_bridge_r27_ok = 0;
#ifdef STARVEJIT_HAS_DIRECT_CFUNC_R12
static int sj_verify_r12_nv_direct(void);
static int sj_register_r12_nv_direct(struct lua_State *L);
#ifdef STARVEJIT_HAS_R28_BRIDGE_HELPERS
static int sj_verify_r28_71a_direct(void);
static int sj_register_r28_71a_direct(struct lua_State *L);
#endif
#ifdef STARVEJIT_HAS_DIRECT_TAB_RET
static int g_direct_bridge_findent_ok = 0;
static int g_direct_bridge_findent_reg_ok = 0;
static int sj_verify_findents_direct(void);
static int sj_register_findents_direct(struct lua_State *L);
#endif
#endif

#endif /* !STARVEJIT_OPT_UNIT_TEST && STARVEJIT_HAS_DIRECT_CFUNC (pause for RO helpers) */

#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_DIRECT_CFUNC)
/* Opt 61B + Opt 62A: Pinned read-only GC pointers populated outside Direct-Bridge
   (in sj_try_skip_on_physics_wake) so Direct-Bridge Physics helpers can prove
   OnPhysicsWake is a no-op with ZERO Lua C-API calls and ZERO writes to L! */
static lua_State   *g_pw_ro_L = NULL;
static const GCtab *g_pw_ro_ents = NULL;
static const GCstr *g_pw_ro_str_ents = NULL;
static const GCstr *g_pw_ro_str_onpw = NULL;
static const GCstr *g_ps_ro_str_onps = NULL;
static const GCstr *g_pw_ro_str_comps = NULL;
static const GCstr *g_pw_ro_str_index = NULL;
static const GCstr *g_pw_ro_str_under = NULL;
static const GCstr *g_pw_ro_str_metatable = NULL;
static const void  *g_pw_ro_stock_fn = NULL;
static const void  *g_ps_ro_stock_fn = NULL;
static const void  *g_pw_ro_class_idx = NULL;
static int          g_pw_ro_ents_ref = LUA_NOREF;
static int          g_pw_ro_s_ents_ref = LUA_NOREF;
static int          g_pw_ro_s_onpw_ref = LUA_NOREF;
static int          g_ps_ro_s_onps_ref = LUA_NOREF;
static int          g_pw_ro_s_comps_ref = LUA_NOREF;
static int          g_pw_ro_s_index_ref = LUA_NOREF;
static int          g_pw_ro_s_under_ref = LUA_NOREF;
static int          g_pw_ro_s_metatable_ref = LUA_NOREF;
/* Opt 64A-Fix + A-01: Per-FlushPendingEntities batch O(1) epoch-tagged MT cache
   for OnPhysicsSleep (256 slots, O(1) epoch-invalidated on every Lua call & L switch). */
static const void  *g_ps_ro_mt_ptrs[SJ_PS_RO_MT_CACHE_SIZE];
static uint8_t      g_ps_ro_mt_states[SJ_PS_RO_MT_CACHE_SIZE];
static uint32_t     g_ps_ro_mt_gen[SJ_PS_RO_MT_CACHE_SIZE];
static uint32_t     g_ps_ro_mt_epoch = 1u;

static inline int sj_pw_ro_tab_has_onpw(const GCtab *t, const GCstr *s_onpw)
{
  cTValue *tv = sj_lj_tab_getstr_fast(t, s_onpw);
  return (tv != NULL && !tvisnil(tv)) ? 1 : 0;
}

/* Opt 62A: Exact bounded read-only __index chain walker matching LuaJIT's
   lj_meta_tget + scripts/class.lua:__index. Handles EntityScript (whose Class
   metatable has {__call=...} and NO __index!), Class(Base) inheritance chains,
   and Class(props) property-setter components. Returns 1 ONLY when proven
   that t["OnPhysicsWake"] == nil! */
static int sj_pw_ro_chain_lacks_key(const GCtab *t, const GCstr *key, int max_depth)
{
  const GCtab *cur = t;
  int depth;
  if (!cur)
    return 1;
  for (depth = 0; depth < max_depth; depth++) {
    int has_key = sj_pw_ro_tab_has_onpw(cur, key);
    const GCtab *mt = tabref(cur->metatable);
    cTValue *idx_tv = NULL;
    int idx_kind = 0;
    int step;
    if (mt) {
      if (!g_pw_ro_str_index)
        return 0;
      idx_tv = sj_lj_tab_getstr_fast(mt, g_pw_ro_str_index);
      if (!idx_tv || tvisnil(idx_tv))
        idx_kind = 0;
      else if (tvistab(idx_tv))
        idx_kind = 1;
      else if (tvisfunc(idx_tv) && g_pw_ro_class_idx != NULL &&
               (const void *)funcV(idx_tv) == g_pw_ro_class_idx)
        idx_kind = 2;
      else
        idx_kind = 3;
    }
    step = sj_pw_ro_chain_decide_step(has_key, mt != NULL, idx_kind, depth, max_depth);
    if (step == 1)
      return 1;
    if (step == 0)
      return 0;
    if (step == 2) {
      cur = tabV(idx_tv);
    } else { /* step == 3: Class(props) __index closure: check "_" then getmetatable(cur) */
      if (!g_pw_ro_str_under || !g_pw_ro_str_metatable ||
          sj_pw_ro_tab_has_onpw(mt, g_pw_ro_str_metatable))
        return 0;
      {
        cTValue *utv = sj_lj_tab_getstr_fast(cur, g_pw_ro_str_under);
        const GCtab *ut;
        /* A-16 + 2A-06: Missing/non-table comp._ would error in class.lua __index -> bail;
           plain-table check avoids infinite recursion on cyclic rawset(comp, "_", comp). */
        if (!utv || !tvistab(utv))
          return 0;
        ut = tabV(utv);
        if (tabref(ut->metatable) != NULL || sj_pw_ro_tab_has_onpw(ut, key))
          return 0;
      }
      cur = mt;
    }
  }
  return 0;
}

static int sj_pw_ro_comp_safe_key(const GCtab *ct, const GCstr *key)
{
  if (g_opt_phys_wake_ro_v2)
    return sj_pw_ro_chain_lacks_key(ct, key, 6);
  {
    const GCtab *mt;
    if (sj_pw_ro_tab_has_onpw(ct, key))
      return 0;
    mt = tabref(ct->metatable);
    if (!mt)
      return 1;
    if (g_pw_ro_str_index) {
      cTValue *idx_tv = sj_lj_tab_getstr_fast(mt, g_pw_ro_str_index);
      if (!idx_tv || tvisnil(idx_tv))
        return 1;
      if (tvistab(idx_tv)) {
        const GCtab *it = tabV(idx_tv);
        if (tabref(it->metatable) != NULL)
          return 0;
        return !sj_pw_ro_tab_has_onpw(it, key);
      }
      if (tvisfunc(idx_tv) && g_pw_ro_class_idx != NULL &&
          (const void *)funcV(idx_tv) == g_pw_ro_class_idx) {
        const GCtab *mtmt;
        if (!g_pw_ro_str_metatable || sj_pw_ro_tab_has_onpw(mt, g_pw_ro_str_metatable))
          return 0;
        if (sj_pw_ro_tab_has_onpw(mt, key))
          return 0;
        mtmt = tabref(mt->metatable);
        if (mtmt) {
          cTValue *midx = sj_lj_tab_getstr_fast(mtmt, g_pw_ro_str_index);
          if (midx && !tvisnil(midx))
            return 0;
        }
        if (!g_pw_ro_str_under)
          return 0;
        {
          cTValue *utv = sj_lj_tab_getstr_fast(ct, g_pw_ro_str_under);
          const GCtab *ut;
          if (!utv || !tvistab(utv))
            return 0;
          ut = tabV(utv);
          if (tabref(ut->metatable) != NULL || sj_pw_ro_tab_has_onpw(ut, key))
            return 0;
        }
        return 1;
      }
      return 0;
    }
    return 0;
  }
}

/* Opt 64A-Fix + P0-1/P0-3/A-01/A-16: O(1) epoch-tagged batch-MT-cached read-only
   component check (only used when mt_ptrs/mt_states/mt_gen are non-NULL inside
   FlushPendingEntities, invalidated in O(1) on every Lua callback via epoch bump).
   Canonical states: 0=empty, 1=SAFE, 2=UNSAFE, 3=PROP (Class(props)). */
static int sj_pw_ro_comp_safe_cached(const GCtab *ct, const GCstr *key,
                                     const void **mt_ptrs, uint8_t *mt_states,
                                     uint32_t *mt_gen, uint32_t epoch)
{
  const GCtab *mt;
  uint32_t slot;
  uint8_t st;

  if (sj_pw_ro_tab_has_onpw(ct, key))
    return 0;
  mt = tabref(ct->metatable);
  if (!mt)
    return 1;

  slot = (uint32_t)((((uintptr_t)mt >> 4) * 2654435761u) & (SJ_PS_RO_MT_CACHE_SIZE - 1u));
  if (mt_gen[slot] == epoch && mt_ptrs[slot] == (const void *)mt && mt_states[slot] != 0u) {
    st = mt_states[slot];
    if (st == SJ_COMP_MT_SAFE)
      return 1;
    if (st == SJ_COMP_MT_UNSAFE)
      return 0;
    /* st == SJ_COMP_MT_PROP: Class(props) -> verify ct["_"] is a plain table and lacks key. */
    if (!g_pw_ro_str_under)
      return 0;
    {
      cTValue *utv = sj_lj_tab_getstr_fast(ct, g_pw_ro_str_under);
      const GCtab *ut;
      if (!utv || !tvistab(utv))
        return 0;
      ut = tabV(utv);
      if (tabref(ut->metatable) != NULL || sj_pw_ro_tab_has_onpw(ut, key))
        return 0;
    }
    return 1;
  }

  /* Cache miss: inspect mt chain once and classify into SAFE/UNSAFE/PROP. */
  if (!g_pw_ro_str_index)
    return 0;
  {
    cTValue *idx_tv = sj_lj_tab_getstr_fast(mt, g_pw_ro_str_index);
    if (!idx_tv || tvisnil(idx_tv)) {
      mt_ptrs[slot] = (const void *)mt;
      mt_states[slot] = SJ_COMP_MT_SAFE;
      mt_gen[slot] = epoch;
      return 1;
    }
    if (tvistab(idx_tv)) {
      if (sj_pw_ro_chain_lacks_key(tabV(idx_tv), key, 5)) {
        mt_ptrs[slot] = (const void *)mt;
        mt_states[slot] = SJ_COMP_MT_SAFE;
        mt_gen[slot] = epoch;
        return 1;
      }
      mt_ptrs[slot] = (const void *)mt;
      mt_states[slot] = SJ_COMP_MT_UNSAFE;
      mt_gen[slot] = epoch;
      return 0;
    }
    if (tvisfunc(idx_tv) && g_pw_ro_class_idx != NULL &&
        (const void *)funcV(idx_tv) == g_pw_ro_class_idx) {
      if (!g_pw_ro_str_metatable || sj_pw_ro_tab_has_onpw(mt, g_pw_ro_str_metatable) ||
          !sj_pw_ro_chain_lacks_key(mt, key, 5)) {
        mt_ptrs[slot] = (const void *)mt;
        mt_states[slot] = SJ_COMP_MT_UNSAFE;
        mt_gen[slot] = epoch;
        return 0;
      }
      mt_ptrs[slot] = (const void *)mt;
      mt_states[slot] = SJ_COMP_MT_PROP;
      mt_gen[slot] = epoch;
      if (!g_pw_ro_str_under)
        return 0;
      {
        cTValue *utv = sj_lj_tab_getstr_fast(ct, g_pw_ro_str_under);
        const GCtab *ut;
        if (!utv || !tvistab(utv))
          return 0;
        ut = tabV(utv);
        if (tabref(ut->metatable) != NULL || sj_pw_ro_tab_has_onpw(ut, key))
          return 0;
      }
      return 1;
    }
    mt_ptrs[slot] = (const void *)mt;
    mt_states[slot] = SJ_COMP_MT_UNSAFE;
    mt_gen[slot] = epoch;
    return 0;
  }
}

/* 100% READ-ONLY proof that mainfunctions.lua:OnPhysicsWake/OnPhysicsSleep(guid) is a no-op.
   Zero Lua API calls, zero stack/GC writes, 100% mod-safe fallback (returns 0).
   Opt 64A-Fix: Single-pass inst.components scan (no double-scan!), plus optional
   empty_only fast-bail and batch-scoped O(1) epoch-tagged component-MT cache. */
static int sj_phys_can_skip_cb_readonly(const uint8_t *comp,
                                        const GCstr *cb_key,
                                        const void *stock_fn,
                                        int empty_only,
                                        const void **mt_ptrs,
                                        uint8_t *mt_states,
                                        uint32_t *mt_gen,
                                        uint32_t epoch)
{
  const uint8_t *ent = *(const uint8_t *const *)(comp + 0x18);
  const uint8_t *sim;
  lua_State *L;
  uint32_t guid;
  const GCtab *env, *inst, *comps;
  cTValue *tv;
  int use_mt_cache = (mt_ptrs != NULL && mt_states != NULL && mt_gen != NULL);

  if (!ent || !g_pw_ro_L || !g_pw_ro_ents || !cb_key ||
      !g_pw_ro_str_comps || !stock_fn)
    return 0;
  sim = *(const uint8_t *const *)(ent + 0xc8);
  if (!sim) return 0;
  L = *(lua_State *const *)(sim + 0xd8);
  if (L != g_pw_ro_L)
    return 0;

  /* Dynamically re-verify _G[cb_key] == stock closure (1 bloom+slot check). */
  env = tabref(L->env);
  if (!env) return 0;
  tv = sj_lj_tab_getstr_fast(env, cb_key);
  if (!tv || !tvisfunc(tv) || (const void *)funcV(tv) != stock_fn ||
      tabref(funcV(tv)->c.env) != env)
    return 0;
  /* Opt 62A: Also dynamically re-verify _G.Ents == g_pw_ro_ents (100% mod-safe). */
  if (g_pw_ro_str_ents) {
    cTValue *etv = sj_lj_tab_getstr_fast(env, g_pw_ro_str_ents);
    if (!etv || !tvistab(etv) || tabV(etv) != g_pw_ro_ents)
      return 0;
  }

  guid = *(const uint32_t *)(ent + 0x08);
  tv = sj_lj_tab_getu32_fast(g_pw_ro_ents, guid);
  if (!tv || tvisnil(tv)) {
    /* A-03: Check Ents metatable inside cold missing-GUID branch (zero hot-path cost). */
    if (tabref(g_pw_ro_ents->metatable) != NULL)
      return 0;
    return 1; /* Ents[guid] == nil -> callback is a no-op! */
  }
  if (!tvistab(tv))
    return 0;
  inst = tabV(tv);
  if (g_opt_phys_wake_ro_v2) {
    if (!sj_pw_ro_chain_lacks_key(inst, cb_key, 6))
      return 0;
  } else {
    const GCtab *mt;
    if (sj_pw_ro_tab_has_onpw(inst, cb_key))
      return 0;
    mt = tabref(inst->metatable);
    if (mt) {
      cTValue *idx_tv;
      if (!g_pw_ro_str_index)
        return 0;
      idx_tv = sj_lj_tab_getstr_fast(mt, g_pw_ro_str_index);
      if (idx_tv && !tvisnil(idx_tv)) {
        if (!tvistab(idx_tv))
          return 0;
        if (tabref(tabV(idx_tv)->metatable) != NULL)
          return 0;
        if (sj_pw_ro_tab_has_onpw(tabV(idx_tv), cb_key))
          return 0;
      }
    }
  }

  tv = sj_lj_tab_getstr_fast(inst, g_pw_ro_str_comps);
  if (!tv || !tvistab(tv))
    return 0;
  comps = tabV(tv);
  if (tabref(comps->metatable) != NULL)
    return 0;

  /* Single-pass scan over inst.components (no redundant sj_lj_tab_is_empty_fast). */
  {
    uint32_t i;
#if defined(STARVEJIT) && LJ_GC64
    if (sj_tab_is_shaped(comps)) {
      const SJShape *sh = sj_tab_shape(comps);
      const TValue *slots = tvref(comps->array);
      uint32_t nk = (uint32_t)sh->nkeys;
      for (i = 0; i < nk; i++) {
        if (!tvisnil(&slots[i])) {
          if (empty_only || !tvistab(&slots[i]))
            return 0;
          if (use_mt_cache) {
            if (!sj_pw_ro_comp_safe_cached(tabV(&slots[i]), cb_key, mt_ptrs, mt_states, mt_gen, epoch))
              return 0;
          } else if (!sj_pw_ro_comp_safe_key(tabV(&slots[i]), cb_key)) {
            return 0;
          }
        }
      }
    } else
#endif
    {
      uint32_t asz = comps->asize, hm = comps->hmask;
      if (asz > 0) {
        const TValue *arr = tvref(comps->array);
        for (i = 0; i < asz; i++) {
          if (!tvisnil(&arr[i])) {
            if (empty_only || !tvistab(&arr[i]))
              return 0;
            if (use_mt_cache) {
              if (!sj_pw_ro_comp_safe_cached(tabV(&arr[i]), cb_key, mt_ptrs, mt_states, mt_gen, epoch))
                return 0;
            } else if (!sj_pw_ro_comp_safe_key(tabV(&arr[i]), cb_key)) {
              return 0;
            }
          }
        }
      }
      if (hm > 0) {
        const Node *nd = noderef(comps->node);
        for (i = 0; i <= hm; i++) {
          if (!tvisnil(&nd[i].val)) {
            if (empty_only || !tvistab(&nd[i].val))
              return 0;
            if (use_mt_cache) {
              if (!sj_pw_ro_comp_safe_cached(tabV(&nd[i].val), cb_key, mt_ptrs, mt_states, mt_gen, epoch))
                return 0;
            } else if (!sj_pw_ro_comp_safe_key(tabV(&nd[i].val), cb_key)) {
              return 0;
            }
          }
        }
      } else {
        const Node *nd = noderef(comps->node);
        if (!tvisnil(&nd[0].val)) {
          if (empty_only || !tvistab(&nd[0].val))
            return 0;
          if (use_mt_cache) {
            if (!sj_pw_ro_comp_safe_cached(tabV(&nd[0].val), cb_key, mt_ptrs, mt_states, mt_gen, epoch))
              return 0;
          } else if (!sj_pw_ro_comp_safe_key(tabV(&nd[0].val), cb_key)) {
            return 0;
          }
        }
      }
    }
  }
  return 1;
}

#if defined(STARVEJIT_HAS_DIRECT_CFUNC) && !defined(STARVEJIT_OPT_UNIT_TEST)
static int sj_phys_can_skip_wake_readonly(const uint8_t *comp)
{
  return sj_phys_can_skip_cb_readonly(comp, g_pw_ro_str_onpw, g_pw_ro_stock_fn,
                                      0, NULL, NULL, NULL, 0u);
}
#endif

static int sj_phys_can_skip_sleep_readonly(const uint8_t *comp)
{
  /* Opt 64A-Fix: Inside FlushPendingEntities batch (g_flush_wake_batch != NULL),
     use the O(1) epoch-tagged batch MT cache (invalidated on every Lua call). Outside batch
     (e.g. Lua Wall Update SetPosition), skip ONLY when inst.components is empty
     so we never spend 2.5ms walking 25-component chains uncached in C! */
  int in_batch = (g_flush_wake_batch != NULL) ? 1 : 0;
  return sj_phys_can_skip_cb_readonly(comp, g_ps_ro_str_onps, g_ps_ro_stock_fn,
                                      in_batch ? 0 : 1,
                                      in_batch ? g_ps_ro_mt_ptrs : NULL,
                                      in_batch ? g_ps_ro_mt_states : NULL,
                                      in_batch ? g_ps_ro_mt_gen : NULL,
                                      g_ps_ro_mt_epoch);
}
#endif /* STARVEJIT_OPT_UNIT_TEST || STARVEJIT_HAS_DIRECT_CFUNC */

