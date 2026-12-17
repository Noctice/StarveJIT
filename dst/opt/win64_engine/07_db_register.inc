int sj_dst_opt_win64_server_register_direct(lua_State *L)
{
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  typedef struct SjSrvDbSpec {
    uint8_t     cls_idx;
    const char *method_name;
    void       *native_fn;
    uint8_t     nlua_args;
    uint8_t     nnative_args;
    uint8_t     a0, a1, a2, a3;
    uint8_t     ret_kind;
    uint32_t    flags;
    int         use_strhash;
  } SjSrvDbSpec;

  static const SjSrvDbSpec specs[] = {
    /* Entity (15) */
    { SJ_WIN64_LUNA_ENTITY, "GetGUID",
      (void *)sj_srv_dir_ent_get_guid, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ENTITY, "IsValid",
      (void *)sj_srv_dir_ent_is_valid, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ENTITY, "IsAwake",
      (void *)sj_srv_dir_ent_is_awake, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ENTITY, "IsVisible",
      (void *)sj_srv_dir_ent_is_visible, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ENTITY, "HasTag",
      (void *)sj_srv_dir_ent_has_tag, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 1 },
    { SJ_WIN64_LUNA_ENTITY, "SetInLimbo",
      (void *)sj_srv_dir_ent_set_in_limbo, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_ENTITY, "Show",
      (void *)sj_srv_dir_ent_show, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "Hide",
      (void *)sj_srv_dir_ent_hide, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "SetCanSleep",
      (void *)sj_srv_dir_ent_set_cansleep, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_ENTITY, "SetClickable",
      (void *)sj_srv_dir_ent_set_clickable, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_ENTITY, "SetAABB",
      (void *)sj_srv_dir_ent_set_aabb, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "SetPrefabName",
      (void *)sj_srv_dir_ent_set_prefab, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "SetPristine",
      (void *)sj_srv_dir_ent_set_pristine, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "AddTag",
      (void *)sj_srv_dir_ent_add_tag, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "RemoveTag",
      (void *)sj_srv_dir_ent_remove_tag, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0,
      SJ_DRET_VOID, 0, 1 },

    /* Transform (16) */
    { SJ_WIN64_LUNA_TRANSFORM, "SetPosition",
      (void *)sj_srv_dir_tr_set_pos, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "GetWorldPosition",
      (void *)sj_srv_dir_tr_get_wpos, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM3, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "GetLocalPosition",
      (void *)sj_srv_dir_tr_get_lpos, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM3, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "GetScale",
      (void *)sj_srv_dir_tr_get_scale, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM3, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetScale",
      (void *)sj_srv_dir_tr_set_scale, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "GetRotation",
      (void *)sj_srv_dir_tr_get_rot, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetRotation",
      (void *)sj_srv_dir_tr_set_rot, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "UpdateTransform",
      (void *)sj_srv_dir_tr_update, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "GetFacing",
      (void *)sj_srv_dir_tr_get_facing, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "GetFacingRotation",
      (void *)sj_srv_dir_tr_get_facing_rot, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetNoFaced",
      (void *)sj_srv_dir_tr_set_nofaced, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetTwoFaced",
      (void *)sj_srv_dir_tr_set_twofaced, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetFourFaced",
      (void *)sj_srv_dir_tr_set_fourfaced, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetSixFaced",
      (void *)sj_srv_dir_tr_set_sixfaced, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetEightFaced",
      (void *)sj_srv_dir_tr_set_eightfaced, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "ClearTransformationHistory",
      (void *)sj_srv_dir_tr_clr_hist, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },

    /* Physics (32) */
    { SJ_WIN64_LUNA_PHYSICS, "GetRadius",
      (void *)sj_srv_dir_phys_get_radius, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "GetHeight",
      (void *)sj_srv_dir_phys_get_height, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "GetMass",
      (void *)sj_srv_dir_phys_get_mass, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "IsActive",
      (void *)sj_srv_dir_phys_is_active, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "GetCollisionMask",
      (void *)sj_srv_dir_phys_get_cmask, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "GetCollisionGroup",
      (void *)sj_srv_dir_phys_get_cgroup, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "GetMotorVel",
      (void *)sj_srv_dir_phys_get_motor_vel, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM3, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "GetVelocity",
      (void *)sj_srv_dir_phys_get_vel, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM3, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "GetMotorSpeed",
      (void *)sj_srv_dir_phys_get_motor_speed, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetMotorVel",
      (void *)sj_srv_dir_phys_set_mvel, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetMotorVelOverride",
      (void *)sj_srv_dir_phys_set_mvelovr, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "ClearMotorVelOverride",
      (void *)sj_srv_dir_phys_clr_mvelovr, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetVel",
      (void *)sj_srv_dir_phys_set_vel, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "Stop",
      (void *)sj_srv_dir_phys_stop, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetDamping",
      (void *)sj_srv_dir_phys_set_damping, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "Teleport",
      (void *)sj_srv_dir_phys_teleport, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetCollisionMask",
      (void *)sj_srv_dir_phys_set_cmask1, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "CollidesWith",
      (void *)sj_srv_dir_phys_coll_with, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "ClearCollidesWith",
      (void *)sj_srv_dir_phys_clr_collwith, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "ClearCollisionMask",
      (void *)sj_srv_dir_phys_clr_cmask, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetCollisionGroup",
      (void *)sj_srv_dir_phys_set_cgroup, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetMass",
      (void *)sj_srv_dir_phys_set_mass, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetTempMass0",
      (void *)sj_srv_dir_phys_set_tmass0, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetCollides",
      (void *)sj_srv_dir_phys_set_collides, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetActive",
      (void *)sj_srv_dir_phys_set_active, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetDontRemoveOnSleep",
      (void *)sj_srv_dir_phys_set_dontrem, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetFriction",
      (void *)sj_srv_dir_phys_set_frict, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetRestitution",
      (void *)sj_srv_dir_phys_set_restit, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "ClearTransformationHistory",
      (void *)sj_srv_dir_phys_clr_hist, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetSphere",
      (void *)sj_srv_dir_phys_set_sphere, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetCapsule",
      (void *)sj_srv_dir_phys_set_capsule, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetCylinder",
      (void *)sj_srv_dir_phys_set_cylinder, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0, SJ_DRET_VOID, 0, 0 },

    /* AnimState (48) */
    { SJ_WIN64_LUNA_ANIMSTATE, "IsCurrentAnimation",
      (void *)sj_srv_dir_anim_is_cur, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetCurrentFacing",
      (void *)sj_srv_dir_anim_get_facing, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "AnimDone",
      (void *)sj_srv_dir_anim_done, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetCurrentAnimationLength",
      (void *)sj_srv_dir_anim_get_len, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetCurrentAnimationTime",
      (void *)sj_srv_dir_anim_get_time, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetCurrentAnimationNumFrames",
      (void *)sj_srv_dir_anim_get_nframes, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetCurrentAnimationFrame",
      (void *)sj_srv_dir_anim_get_frame, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetDeltaTimeMultiplier",
      (void *)sj_srv_dir_anim_set_dtmult, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetRayTestOnBB",
      (void *)sj_srv_dir_anim_set_raytest, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_BOOL, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "PlayAnimation",
      (void *)sj_srv_dir_anim_play_r26, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_BOOL, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "PushAnimation",
      (void *)sj_srv_dir_anim_push2, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, SJ_DARG_STRICT_BOOL, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetBuild",
      (void *)sj_srv_dir_anim_set_build, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "BuildHasSymbol",
      (void *)sj_srv_dir_anim_build_has_sym, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetBank",
      (void *)sj_srv_dir_anim_set_bank, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetBankAndPlayAnimation",
      (void *)sj_srv_dir_anim_set_bank_play, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, SJ_DARG_NUM_OR_STRHASH, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetLayer",
      (void *)sj_srv_dir_anim_set_layer, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetLayer",
      (void *)sj_srv_dir_anim_get_layer, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetScale",
      (void *)sj_srv_dir_anim_set_scale, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetDepthTestEnabled",
      (void *)sj_srv_dir_anim_set_dtest, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetDepthWriteEnabled",
      (void *)sj_srv_dir_anim_set_dwrite, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetDepthBias",
      (void *)sj_srv_dir_anim_set_dbias, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "Hide",
      (void *)sj_srv_dir_anim_hide, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "Show",
      (void *)sj_srv_dir_anim_show, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "HideSymbol",
      (void *)sj_srv_dir_anim_hide_sym, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "ShowSymbol",
      (void *)sj_srv_dir_anim_show_sym, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "Pause",
      (void *)sj_srv_dir_anim_pause, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "Resume",
      (void *)sj_srv_dir_anim_resume, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetPercent",
      (void *)sj_srv_dir_anim_set_pct, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, SJ_DARG_NUM, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetHue",
      (void *)sj_srv_dir_anim_set_hue, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetSaturation",
      (void *)sj_srv_dir_anim_set_sat, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetBrightness",
      (void *)sj_srv_dir_anim_set_bri, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetTime",
      (void *)sj_srv_dir_anim_set_time, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetFrame",
      (void *)sj_srv_dir_anim_set_frame, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "ClearAllOverrideSymbols",
      (void *)sj_srv_dir_anim_clr_allsym, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "ClearOverrideSymbol",
      (void *)sj_srv_dir_anim_clr_sym, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetFinalOffset",
      (void *)sj_srv_dir_anim_set_finoff, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetSortOrder",
      (void *)sj_srv_dir_anim_set_sortord, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetSortOrder",
      (void *)sj_srv_dir_anim_get_sortord, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetOrientation",
      (void *)sj_srv_dir_anim_set_orient1, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "ClearBloomEffectHandle",
      (void *)sj_srv_dir_anim_clr_bloom, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetBloomEffectHandle",
      (void *)sj_srv_dir_anim_set_bloom, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetHaunted",
      (void *)sj_srv_dir_anim_set_haunted, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetLightOverride",
      (void *)sj_srv_dir_anim_set_lightovr, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetFloatParams",
      (void *)sj_srv_dir_anim_set_floatp, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "UsePointFiltering",
      (void *)sj_srv_dir_anim_use_ptfilt, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetCurrentAnimationHash",
      (void *)sj_srv_dir_anim_get_curhash, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetBankHash",
      (void *)sj_srv_dir_anim_get_bankhash, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "MakeFacingDirty",
      (void *)sj_srv_dir_anim_make_fdirty, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },

    /* Network (2) */
    { SJ_WIN64_LUNA_NETWORK, "GetNetworkID",
      (void *)sj_srv_dir_net_get_netid, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETWORK, "GetPlayerAge",
      (void *)sj_srv_dir_net_get_age, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    /* Map (3) */
    { SJ_WIN64_LUNA_MAP, "GetTile",
      (void *)sj_srv_dir_map_get_tile_xy, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_INT32, SJ_DARG_INT32, 0,
      SJ_DRET_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_MAP, "GetTileAtPoint",
      (void *)sj_srv_dir_map_get_tile, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_MAP, "IsVisualGroundAtPoint",
      (void *)sj_srv_dir_map_is_vground, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },

    /* Sim (7) */
    { SJ_WIN64_LUNA_SIM, "GetTick",
      (void *)sj_srv_dir_sim_get_tick, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_SIM, "GetStaticTick",
      (void *)sj_srv_dir_sim_get_statick, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_SIM, "GetStep",
      (void *)sj_srv_dir_sim_get_step, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_SIM, "GetTickTime",
      (void *)sj_srv_dir_sim_get_ticktime, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_SIM, "GetNumberOfEntities",
      (void *)sj_srv_dir_sim_get_nents, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_SIM, "GetTimeScale",
      (void *)sj_srv_dir_sim_get_timescale, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_SIM, "GetAmbientColour",
      (void *)sj_srv_dir_sim_get_ambcol, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM3, SJ_DCALL_PURE_READ, 0 },

    /* NetworkProxy / TheNet (9) */
    { SJ_WIN64_LUNA_NETPROXY, "GetIsServer",
      (void *)sj_srv_dir_np_is_server, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "GetIsMasterSimulation",
      (void *)sj_srv_dir_np_is_server, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "GetIsClient",
      (void *)sj_srv_dir_np_is_client, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "IsDedicated",
      (void *)sj_srv_dir_np_const_true, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "GetIsHosting",
      (void *)sj_srv_dir_np_const_true, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "GetPVPEnabled",
      (void *)sj_srv_dir_np_get_pvp, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "GetServerIsDedicated",
      (void *)sj_srv_dir_np_get_srvded, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "GetServerIsClientHosted",
      (void *)sj_srv_dir_np_get_srvclihost, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "GetServerMaxPlayers",
      (void *)sj_srv_dir_np_get_maxplayers, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    /* Light (10) */
    { SJ_WIN64_LUNA_LIGHT, "Enable",
      (void *)sj_srv_dir_light_enable, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_LIGHT, "IsEnabled",
      (void *)sj_srv_dir_light_is_enabled, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHT, "SetRadius",
      (void *)sj_srv_dir_light_set_rad, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_LIGHT, "GetRadius",
      (void *)sj_srv_dir_light_get_rad, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHT, "SetFalloff",
      (void *)sj_srv_dir_light_set_falloff, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_LIGHT, "GetFalloff",
      (void *)sj_srv_dir_light_get_falloff, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHT, "SetIntensity",
      (void *)sj_srv_dir_light_set_intens, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_LIGHT, "GetIntensity",
      (void *)sj_srv_dir_light_get_intens, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHT, "SetColour",
      (void *)sj_srv_dir_light_set_colour, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_LIGHT, "EnableClientModulation",
      (void *)sj_srv_dir_light_en_climod, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },

    /* LightWatcher (4) */
    { SJ_WIN64_LUNA_LIGHTW, "IsInLight",
      (void *)sj_srv_dir_lw_is_in_light, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHTW, "GetTimeInLight",
      (void *)sj_srv_dir_lw_time_in_light, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHTW, "GetTimeInDark",
      (void *)sj_srv_dir_lw_time_in_dark, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHTW, "GetLightValue",
      (void *)sj_srv_dir_light_get_intens, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    /* DynamicShadow (2) */
    { SJ_WIN64_LUNA_DYNSHAD, "SetSize",
      (void *)sj_srv_dir_ds_set_size, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_DYNSHAD, "Enable",
      (void *)sj_srv_dir_ds_enable, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },

    /* MiniMapEntity (3) */
    { SJ_WIN64_LUNA_MINIMAP, "SetIcon",
      (void *)sj_srv_dir_mm_set_icon, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_MINIMAP, "SetPriority",
      (void *)sj_srv_dir_mm_set_prio, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_MINIMAP, "SetEnabled",
      (void *)sj_srv_dir_mm_set_enabled, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },

    /* SoundEmitter (6) */
    { SJ_WIN64_LUNA_SOUND, "KillSound",
      (void *)sj_srv_dir_snd_kill, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_SOUND, "KillAllSounds",
      (void *)sj_srv_dir_snd_killall, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_SOUND, "PlaySound",
      (void *)sj_srv_dir_snd_play_r27, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_OPT_STR_PTR, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_SOUND, "SetVolume",
      (void *)sj_srv_dir_snd_set_vol, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, SJ_DARG_NUM, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_SOUND, "PlayingSound",
      (void *)sj_srv_dir_snd_playing, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 1 },
    { SJ_WIN64_LUNA_SOUND, "SetMute",
      (void *)sj_srv_dir_snd_set_mute, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },

    /* Follower (3) */
    { SJ_WIN64_LUNA_FOLLOWER, "SetOffset",
      (void *)sj_srv_dir_fol_set_offset, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_FOLLOWER, "StopFollowing",
      (void *)sj_srv_dir_fol_stop, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_FOLLOWER, "IsFollowing",
      (void *)sj_srv_dir_fol_is_following, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },

    /* Scalar NetVars: 10 classes x 3 (set_local, set, value) = 30 */
    { SJ_WIN64_LUNA_NV_FLOAT, "set_local",
      (void *)sj_srv_dir_nv_float_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_FLOAT, "set",
      (void *)sj_srv_dir_nv_float_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_FLOAT, "value",
      (void *)sj_srv_dir_nv_float_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_BYTE, "set_local",
      (void *)sj_srv_dir_nv_u8_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_NV_BYTE, "set",
      (void *)sj_srv_dir_nv_u8_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_BYTE, "value",
      (void *)sj_srv_dir_nv_u8_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_SHORTINT, "set_local",
      (void *)sj_srv_dir_nv_u16_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_NV_SHORTINT, "set",
      (void *)sj_srv_dir_nv_u16_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_SHORTINT, "value",
      (void *)sj_srv_dir_nv_s16_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_USHORTINT, "set_local",
      (void *)sj_srv_dir_nv_u16_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_NV_USHORTINT, "set",
      (void *)sj_srv_dir_nv_u16_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_USHORTINT, "value",
      (void *)sj_srv_dir_nv_u16_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_INT, "set_local",
      (void *)sj_srv_dir_nv_u32_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_INT, "set",
      (void *)sj_srv_dir_nv_u32_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_INT, "value",
      (void *)sj_srv_dir_nv_s32_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_UINT, "set_local",
      (void *)sj_srv_dir_nv_u32_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_UINT, "set",
      (void *)sj_srv_dir_nv_u32_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_UINT, "value",
      (void *)sj_srv_dir_nv_u32_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_BOOL, "set_local",
      (void *)sj_srv_dir_nv_bool_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_NV_BOOL, "set",
      (void *)sj_srv_dir_nv_bool_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_BOOL, "value",
      (void *)sj_srv_dir_nv_bool_val, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_HASH, "set_local",
      (void *)sj_srv_dir_nv_hash_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 1 },
    { SJ_WIN64_LUNA_NV_HASH, "set",
      (void *)sj_srv_dir_nv_hash_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_NV_HASH, "value",
      (void *)sj_srv_dir_nv_u32_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_TINYBYTE, "set_local",
      (void *)sj_srv_dir_nv_u8_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_NV_TINYBYTE, "set",
      (void *)sj_srv_dir_nv_u8_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_TINYBYTE, "value",
      (void *)sj_srv_dir_nv_u8_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_SMALLBYTE, "set_local",
      (void *)sj_srv_dir_nv_u8_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_NV_SMALLBYTE, "set",
      (void *)sj_srv_dir_nv_u8_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_SMALLBYTE, "value",
      (void *)sj_srv_dir_nv_u8_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    /* Wave 3 (+26 verified lua=0 leaves -> 216 total: 100% direct-r24 + 17 hot server leaves) */
    { SJ_WIN64_LUNA_LIGHTW, "SetLightThresh",
      (void *)sj_srv_dir_lw_set_lthresh, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_LIGHTW, "SetDarkThresh",
      (void *)sj_srv_dir_lw_set_dthresh, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_LIGHTW, "SetMinLightThresh",
      (void *)sj_srv_dir_lw_set_mthresh, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },

    { SJ_WIN64_LUNA_LIGHT, "GetCalculatedRadius",
      (void *)sj_srv_dir_light_get_calcrad, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHT, "GetColour",
      (void *)sj_srv_dir_light_get_colour, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM3, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHT, "SetDisableOnSceneRemoval",
      (void *)sj_srv_dir_light_set_dissr, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_BOOL, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_LIGHT, "GetDisableOnSceneRemoval",
      (void *)sj_srv_dir_light_get_dissr, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_MINIMAP, "SetCanUseCache",
      (void *)sj_srv_dir_mm_set_canucache, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_BOOL, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_MINIMAP, "SetIsProxy",
      (void *)sj_srv_dir_mm_set_isproxy, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_BOOL, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_MINIMAP, "SetAlwaysOutsideVRS",
      (void *)sj_srv_dir_mm_set_alwoutvrs, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_BOOL, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_MINIMAP, "GetAlwaysOutsideVRS",
      (void *)sj_srv_dir_mm_get_alwoutvrs, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_SOUND, "OverrideVolumeMultiplier",
      (void *)sj_srv_dir_snd_overvolmult, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },

    { SJ_WIN64_LUNA_GCREEP, "OnCreep",
      (void *)sj_srv_dir_gc_on_creep, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ROADMGR, "IsOnRoad",
      (void *)sj_srv_dir_rm_is_on_road, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_PATHFINDER, "HasWall",
      (void *)sj_srv_dir_pf_has_wall, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PATHFINDER, "GetSearchStatus",
      (void *)sj_srv_dir_pf_get_status, 2, 3, SJ_DARG_SELF_THIS, SJ_DARG_INT32, SJ_DARG_OUT3_PTR, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PATHFINDER, "KillSearch",
      (void *)sj_srv_dir_pf_kill_search, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },

    { SJ_WIN64_LUNA_MAP, "IsNotValidGroundAtPoint",
      (void *)sj_srv_dir_map_is_notvalid, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_MAP, "GetNodeIdAtPoint",
      (void *)sj_srv_dir_map_get_nodeid_pt, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_MAP, "GetTileNodeId",
      (void *)sj_srv_dir_map_get_tilenode, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_INT32, SJ_DARG_INT32, 0,
      SJ_DRET_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_MAP, "GetIslandAtPoint",
      (void *)sj_srv_dir_map_get_island, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NETWORK, "GetUserFlags",
      (void *)sj_srv_dir_net_get_uflags, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETWORK, "IsServerAdmin",
      (void *)sj_srv_dir_net_is_admin, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETWORK, "IsConsecutiveMatch",
      (void *)sj_srv_dir_net_is_consec, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETWORK, "IsPlayingWithFriends",
      (void *)sj_srv_dir_net_is_friends, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETWORK, "IsBorrowed",
      (void *)sj_srv_dir_net_is_borrowed, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },

    /* Wave 4 R25+R26 Leaves (+13 -> 229 total) */
    { SJ_WIN64_LUNA_ENTITY, "HasAnyTag",
      (void *)sj_srv_dir_ent_has_any_tag_r26, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_OPT_STR_PTR, SJ_DARG_OPT_STR_PTR,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ENTITY, "HasAllTags",
      (void *)sj_srv_dir_ent_has_all_tags_r26, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_OPT_STR_PTR, SJ_DARG_OPT_STR_PTR,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetIsOnPlatform",
      (void *)sj_srv_dir_tr_set_on_platform, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_BOOL, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "IsPassable",
      (void *)sj_srv_dir_phys_is_passable, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "CheckGridOffset",
      (void *)sj_srv_dir_phys_check_grid, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetInheritsSortKey",
      (void *)sj_srv_dir_anim_get_inh_sort, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetInheritsSortKey",
      (void *)sj_srv_dir_anim_set_inh_sort, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_BOOL, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetHue",
      (void *)sj_srv_dir_anim_get_hue, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetSaturation",
      (void *)sj_srv_dir_anim_get_sat, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetBrightness",
      (void *)sj_srv_dir_anim_get_bri, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "OverrideShade",
      (void *)sj_srv_dir_anim_ovr_shade, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetErosionParams",
      (void *)sj_srv_dir_anim_set_erosion, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetHatOffset",
      (void *)sj_srv_dir_anim_set_hat_off, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0,
      SJ_DRET_VOID, 0, 0 },

    /* Wave 5 R27+R28 Leaves (+7 -> 236 total) */
    { SJ_WIN64_LUNA_SOUND, "SetParameter",
      (void *)sj_srv_dir_snd_set_param_r27, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_STR_PTR, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetClientsideBuildOverride",
      (void *)sj_srv_dir_anim_set_csbo_r27, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_STR_PTR, SJ_DARG_STR_PTR,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "Retire",
      (void *)sj_srv_dir_ent_retire_r27, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "SetParent",
      (void *)sj_srv_dir_ent_set_parent_r28, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_OPT_UDATA_THIS, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_ENTITY, "set",
      (void *)sj_srv_dir_nv_ent_set_nil_r28, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_OPT_STR_PTR, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_ENTITY, "set_local",
      (void *)sj_srv_dir_nv_ent_set_local_nil_r28, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_OPT_STR_PTR, 0, 0,
      SJ_DRET_VOID, 0, 0 },
#ifdef STARVEJIT_HAS_R28_BRIDGE_HELPERS
    { SJ_WIN64_LUNA_SIM, "CreateEntity",
      (void *)sj_srv_dir_sim_create_entity_r28, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_LUA_STATE, 0, 0,
      SJ_DRET_UDATA, 0, 0 },
#endif

    /* Wave 6 R30 Leaves (+7 verified zero-Lua-reentry -> 243 total) */
    { SJ_WIN64_LUNA_MAP, "GetTileCenterPoint",
      (void *)sj_srv_dir_map_get_tile_center_w6, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_OUT3_PTR,
      SJ_DRET_NUM3, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_MAP, "TileVisited",
      (void *)sj_srv_dir_map_tile_visited_w6, 3, 3,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PATHFINDER, "HasStaticHoppablePlatform",
      (void *)sj_srv_dir_pf_has_hoppable_w6, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PATHFINDER, "AddWall",
      (void *)sj_srv_dir_pf_add_wall_w6, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PATHFINDER, "RemoveWall",
      (void *)sj_srv_dir_pf_rem_wall_w6, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "SetSelected",
      (void *)sj_srv_dir_ent_set_selected_w6, 2, 2,
      SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_ENTITY, "CanPredictMovement",
      (void *)sj_srv_dir_ent_can_predict_w6, 1, 1,
      SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },

    /* Wave 7 Opt 24 (Opt 74E-1): +2 SJ_DRET_NUM2 Map pure leaves (243 -> 245 total) */
#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
    { SJ_WIN64_LUNA_MAP, "GetTileCoordsAtPoint",
      (void *)sj_srv_dir_map_get_tile_coords_w7, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_OUT3_PTR,
      SJ_DRET_NUM2, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, 0 },
    { SJ_WIN64_LUNA_MAP, "GetTileXYAtPoint",
      (void *)sj_srv_dir_map_get_tile_xy_w7, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_OUT3_PTR,
      SJ_DRET_NUM2, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, 0 },
#endif

    /* Wave 8 Opt 32 (Wave 12): +6 Direct-Bridge leaves (245 -> 251 total) */
    { SJ_WIN64_LUNA_SIM, "GetRealTime",
      (void *)sj_srv_dir_sim_get_realtime_w8, 1, 1,
      SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_NUM, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "ClearLocalCollisionMask",
      (void *)sj_srv_dir_phys_clr_local_cmask_w8, 1, 1,
      SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NO_TAB_MUT, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetLocalCollisionMask",
      (void *)sj_srv_dir_phys_set_local_cmask_w8, 2, 2,
      SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NO_TAB_MUT, 0 },
#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
    { SJ_WIN64_LUNA_PATHFINDER, "GetPathTileIndexFromPoint",
      (void *)sj_srv_dir_pf_get_tile_idx_w8, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_OUT3_PTR,
      SJ_DRET_NUM2, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, 0 },
    { SJ_WIN64_LUNA_MAP, "GetSize",
      (void *)sj_srv_dir_map_get_size_w8, 1, 2,
      SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM2, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, 0 },
    { SJ_WIN64_LUNA_MAP, "GetWorldSize",
      (void *)sj_srv_dir_map_get_size_w8, 1, 2,
      SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM2, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, 0 },
#endif
  };
  size_t i, n = sizeof(specs) / sizeof(specs[0]);
  size_t total = n;
  int count = 0;

  /* Purge stale Lua/GC caches on every newly created lua_State (ABA safety). */
  sj_srv_purge_lua_caches();

  if (!L || !g_srv_verified || !g_srv_direct_verified)
    return 0;
  if (sj_srv_env_is_disabled("STARVEJIT_DST_ENGINE_OPT") ||
      sj_srv_env_is_disabled("STARVEJIT_DST_DIRECT_BRIDGE"))
    return 0;

  for (i = 0; i < n; i++) {
    const SjSrvDbSpec *sp = &specs[i];
    const SjWin64LunaClassRva *lc = &g_srv_rvas->luna[sp->cls_idx];
    uintptr_t reg_rva;
    void *native_fn = sp->native_fn;
    /* SetParent can trigger sleep/wake callbacks. A trace returning from
       the native leaf was observed with a displaced Lua frame. Keep the
       normal C call boundary for these mutations. */
    if (sp->cls_idx == SJ_WIN64_LUNA_ENTITY && strcmp(sp->method_name, "SetParent") == 0)
      continue;
    reg_rva = sj_win64_find_luna_reg_rva(g_srv_base, lc->reg_table_rva, sp->method_name);
    if (!reg_rva)
      continue;
    /* Client-specific NetworkProxy semantics: NEVER bind const_true on client! */
    if (g_srv_rvas->is_client && sp->cls_idx == SJ_WIN64_LUNA_NETPROXY) {
      if (strcmp(sp->method_name, "IsDedicated") == 0)
        native_fn = (void *)sj_srv_dir_np_const_false;
      else if (strcmp(sp->method_name, "GetIsHosting") == 0)
        native_fn = (void *)sj_srv_dir_np_client_is_hosting;
    }
    SJDirectCFuncDesc d;
    memset(&d, 0, sizeof(d));
    d.lua_cfunc        = (lua_CFunction)(g_srv_base + lc->thunk_rva);
    d.match_uv0_lud    = 1;
    d.expected_uv0_lud = (void *)(g_srv_base + reg_rva);
    d.native_fn        = native_fn;
    d.nlua_args        = sp->nlua_args;
    d.nnative_args     = sp->nnative_args;
    if ((sp->cls_idx == SJ_WIN64_LUNA_ANIMSTATE && strcmp(sp->method_name, "PlayAnimation") == 0) ||
        (sp->cls_idx == SJ_WIN64_LUNA_SOUND && strcmp(sp->method_name, "PlaySound") == 0) ||
        (sp->cls_idx == SJ_WIN64_LUNA_ENTITY &&
         (strcmp(sp->method_name, "HasAnyTag") == 0 || strcmp(sp->method_name, "HasAllTags") == 0)))
      d.min_lua_args = 2;
    else if (sp->cls_idx == SJ_WIN64_LUNA_NV_ENTITY &&
             (strcmp(sp->method_name, "set") == 0 || strcmp(sp->method_name, "set_local") == 0))
      d.min_lua_args = 1;
    d.arg_kinds[0]     = sp->a0;
    d.arg_kinds[1]     = sp->a1;
    d.arg_kinds[2]     = sp->a2;
    d.arg_kinds[3]     = sp->a3;
    if ((sp->cls_idx == SJ_WIN64_LUNA_MAP &&
         (strcmp(sp->method_name, "GetTileCenterPoint") == 0 ||
          strcmp(sp->method_name, "GetTileCoordsAtPoint") == 0 ||
          strcmp(sp->method_name, "GetTileXYAtPoint") == 0)) ||
        (sp->cls_idx == SJ_WIN64_LUNA_PATHFINDER &&
         strcmp(sp->method_name, "GetPathTileIndexFromPoint") == 0)) {
      /* All four ignore pos[1] (y): pass (self=1, x=2, z=4, out3). */
      d.arg_lua_pos[0] = 1;
      d.arg_lua_pos[1] = 2;
      d.arg_lua_pos[2] = 4;
      d.arg_lua_pos[3] = 0;
    }
    d.ret_kind         = sp->ret_kind;
    d.flags            = sp->flags;
    d.ud_mt_name       = lc->class_name;
    d.min_ud_len       = 0x18;
    d.tag_ofs          = 0x08;
    d.this_ofs         = 0x00;
    d.expected_tag     = (void *)(g_srv_base + lc->tag_rva);
    d.str_hash_fn      = sp->use_strhash ? sj_srv_string_hash_len : NULL;
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      count++;
  }
#ifdef STARVEJIT_HAS_DIRECT_TAB_RET
  if (g_srv_direct_findent_ok || g_srv_direct_findent_reg_ok) {
    const SjWin64LunaClassRva *sim_lc = &g_srv_rvas->luna[SJ_WIN64_LUNA_SIM];
    sj_srv_warm_lua_caches(L);
    if (g_srv_direct_findent_ok && sim_lc->thunk_rva && sim_lc->reg_table_rva) {
      total++;
      uintptr_t reg_rva = sj_win64_find_luna_reg_rva(g_srv_base, sim_lc->reg_table_rva, "FindEntities");
      if (reg_rva) {
        SJDirectCFuncDesc d;
        memset(&d, 0, sizeof(d));
        d.lua_cfunc        = (lua_CFunction)(g_srv_base + sim_lc->thunk_rva);
        d.match_uv0_lud    = 1;
        d.expected_uv0_lud = (void *)(g_srv_base + reg_rva);
        d.native_fn        = (void *)sj_srv_dir_sim_find_entities;
        d.nlua_args        = 8;
        d.min_lua_args     = 5;
        d.nnative_args     = 9;
        d.arg_kinds[0] = SJ_DARG_SELF_THIS;   d.arg_lua_pos[0] = 1;
        d.arg_kinds[1] = SJ_DARG_LUA_STATE;   d.arg_lua_pos[1] = 0;
        d.arg_kinds[2] = SJ_DARG_NUM;         d.arg_lua_pos[2] = 2;
        d.arg_kinds[3] = SJ_DARG_NUM;         d.arg_lua_pos[3] = 3;
        d.arg_kinds[4] = SJ_DARG_NUM;         d.arg_lua_pos[4] = 4;
        d.arg_kinds[5] = SJ_DARG_NUM;         d.arg_lua_pos[5] = 5;
        d.arg_kinds[6] = SJ_DARG_OPT_TAB_PTR; d.arg_lua_pos[6] = 6;
        d.arg_kinds[7] = SJ_DARG_OPT_TAB_PTR; d.arg_lua_pos[7] = 7;
        d.arg_kinds[8] = SJ_DARG_OPT_TAB_PTR; d.arg_lua_pos[8] = 8;
        d.ret_kind         = SJ_DRET_TAB;
        d.flags            = SJ_DCALL_NO_TAB_MUT;
        d.ud_mt_name       = sim_lc->class_name;
        d.min_ud_len       = 0x18;
        d.tag_ofs          = 0x08;
        d.this_ofs         = 0x00;
        d.expected_tag     = (void *)(g_srv_base + sim_lc->tag_rva);
        if (starvejit_register_direct_cfunc(L, &d) == 0)
          count++;
      }
    }
    if (g_srv_direct_findent_reg_ok && sim_lc->thunk_rva && sim_lc->reg_table_rva) {
      total++;
      uintptr_t reg_rva = sj_win64_find_luna_reg_rva(g_srv_base, sim_lc->reg_table_rva, "FindEntities_Registered");
      if (reg_rva) {
        SJDirectCFuncDesc d;
        memset(&d, 0, sizeof(d));
        d.lua_cfunc        = (lua_CFunction)(g_srv_base + sim_lc->thunk_rva);
        d.match_uv0_lud    = 1;
        d.expected_uv0_lud = (void *)(g_srv_base + reg_rva);
        d.native_fn        = (void *)sj_srv_dir_sim_find_entities_reg;
        d.nlua_args        = 6;
        d.min_lua_args     = 6;
        d.nnative_args     = 7;
        d.arg_kinds[0] = SJ_DARG_SELF_THIS; d.arg_lua_pos[0] = 1;
        d.arg_kinds[1] = SJ_DARG_LUA_STATE; d.arg_lua_pos[1] = 0;
        d.arg_kinds[2] = SJ_DARG_NUM;       d.arg_lua_pos[2] = 2;
        d.arg_kinds[3] = SJ_DARG_NUM;       d.arg_lua_pos[3] = 3;
        d.arg_kinds[4] = SJ_DARG_NUM;       d.arg_lua_pos[4] = 4;
        d.arg_kinds[5] = SJ_DARG_NUM;       d.arg_lua_pos[5] = 5;
        d.arg_kinds[6] = SJ_DARG_NUM;       d.arg_lua_pos[6] = 6;
        d.ret_kind         = SJ_DRET_TAB;
        d.flags            = SJ_DCALL_NO_TAB_MUT;
        d.ud_mt_name       = sim_lc->class_name;
        d.min_ud_len       = 0x18;
        d.tag_ofs          = 0x08;
        d.this_ofs         = 0x00;
        d.expected_tag     = (void *)(g_srv_base + sim_lc->tag_rva);
        if (starvejit_register_direct_cfunc(L, &d) == 0)
          count++;
      }
    }
  }
#endif
  if (count > 0 && !g_srv_direct_logged && g_srv_log) {
    g_srv_direct_logged = 1;
    g_srv_log("%s Direct-Bridge (Win64): registered %d/%zu verified C++ leaf intrinsics (Opt 64A guarded)",
              g_srv_rvas->is_client ? "Client" : "Server", count, total);
  }
  return count;
#else
  (void)L;
  return 0;
#endif
}

