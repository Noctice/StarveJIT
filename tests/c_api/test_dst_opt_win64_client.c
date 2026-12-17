/*
** StarveJIT Win64 DST Client Opt 3 (NetPace + PhysDefer) Unit Test Suite
**
** Cross-compiled with x86_64-w64-mingw32-gcc and executed natively on Win64
** (linking directly against lib/libstarvejit_win64.a and #including
** dst/sj_dst_opt_win64.c under -DSTARVEJIT_WIN64_CLI_UNIT_TEST).
**
** Verifies:
**   1. STARVEJIT-10 / STARVEJIT-14 regression proof: CONSTRUCT -> POST_CONSTRUCT
**      -> DESTRUCT -> SERIALIZE ALWAYS execute atomically within one frame even
**      when CONSTRUCT alone exceeds the 5.0ms budget (zero StaticScheduler
**      tick-0 interleaving before ReplicateEntity / InitializeSlots).
**   2. Frame-budgeted SJ_PHASE_PHYSICS_WAKE (PhysDefer) drains deferred Bullet
**      rigid bodies in 16-body slices across frames at real world transforms.
**   3. Mid-PHYSICS_WAKE explicit AddRigidBody, RemoveRigidBody, ~PhysicsComponent,
**      sleeping/parented skip, and mid-SERIALIZE dynamic AddRigidBody.
**   4. Strictly-FIFO packet-boundary pacing across queued multi-packet bursts
**      (construct_count > 16 with deferred_cnt == 0).
**   5. Cumulative per-frame budget across medium (1..16) and large (>16)
**      construction packets; non-construction packets (construct_count == 0)
**      never stall.
**   6. Zero starvation without UpdateGC (10ms stale-yield safety cap).
**   7. Initial join, host mode, DoneLoadingMap==0, and ThePlayer==nil
**      (Celestial Portal / c_despawn) exemptions & synchronous flush.
**   8. Teardown safety: OnClosedConn, ~RM3, on_lua_close, and re-entrant
**      teardown mid-CONSTRUCT.
**   9. Truncated packet, RM3 flow-control PushBackPacket, and secondary RakPeer
**      isolation.
**  10. Budget=0 disable and PhysDefer=0 fallback.
*/

#define STARVEJIT_WIN64_CLI_UNIT_TEST 1

#include "../../dst/sj_dst_opt_win64.c"
#include "lauxlib.h"
#include "lualib.h"

/* Stub unified-server callbacks referenced by sj_dst_opt_win64.c */
static int g_stub_srv_rm3_dtor_calls = 0;
void sj_dst_opt_win64_server_on_rm3_dtor(void) { g_stub_srv_rm3_dtor_calls++; }
int  sj_dst_opt_win64_server_rm3_deref_hooks_active(void) { return 0; }
void sj_dst_opt_win64_server_set_sim_gc_cb(sj_dst_opt_sim_gc_cb_fn cb) { (void)cb; }

/* =========================================================================
** Assertion / Test Harness Macros
** ========================================================================= */

static int g_tests_run = 0;
static int g_assertions = 0;
static int g_failures = 0;

#define CHECK(cond) do { \
  g_assertions++; \
  if (!(cond)) { \
    fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond); \
    g_failures++; \
  } \
} while (0)

#define CHECK_EQ(a, b) do { \
  long long _va = (long long)(a), _vb = (long long)(b); \
  g_assertions++; \
  if (_va != _vb) { \
    fprintf(stderr, "FAIL [%s:%d]: %s == %lld (expected %lld)\n", \
            __FILE__, __LINE__, #a, _va, _vb); \
    g_failures++; \
  } \
} while (0)

#define RUN_TEST(fn) do { \
  g_tests_run++; \
  fn(); \
  printf("  [PASS] %s\n", #fn); \
} while (0)

/* =========================================================================
** Mock QPC Clock (10 MHz => 10,000 ticks/ms)
** ========================================================================= */

#define MOCK_QPC_FREQ 10000000LL
#define MS_TO_TICKS(ms) ((int64_t)((ms) * 10000.0))

static void mock_clock_reset(int64_t ticks)
{
  g_qpc_freq = MOCK_QPC_FREQ;
  g_sj_test_qpc_override = 1;
  g_sj_test_qpc_now = ticks;
}

static void mock_clock_advance_ms(double ms)
{
  g_sj_test_qpc_now += MS_TO_TICKS(ms);
}

/* =========================================================================
** Mock BitStream Encoder & Decoder (exact 1-bit / N-bit / u32 / u64 / BS)
** ========================================================================= */

typedef struct MockBitWriter {
  uint8_t *buf;
  uint32_t cap_bytes;
  uint32_t bit_pos;
} MockBitWriter;

static void mbw_init(MockBitWriter *w, uint8_t *buf, uint32_t cap_bytes)
{
  memset(buf, 0, cap_bytes);
  w->buf = buf;
  w->cap_bytes = cap_bytes;
  w->bit_pos = 0;
}

static void mbw_write_bit(MockBitWriter *w, uint8_t bit)
{
  uint32_t byte_idx = w->bit_pos >> 3;
  uint32_t bit_idx = w->bit_pos & 7U;
  if (byte_idx < w->cap_bytes) {
    if (bit)
      w->buf[byte_idx] |= (uint8_t)(1U << bit_idx);
  }
  w->bit_pos++;
}

static void mbw_write_bits_u64(MockBitWriter *w, uint64_t val, uint32_t nbits)
{
  uint32_t i;
  for (i = 0; i < nbits; i++)
    mbw_write_bit(w, (uint8_t)((val >> i) & 1ULL));
}

static void mbw_write_range_u32(MockBitWriter *w, uint32_t val)
{
  if (val < 1024U) {
    mbw_write_bit(w, 0);
    mbw_write_bits_u64(w, val, 10);
  } else {
    mbw_write_bit(w, 1);
    mbw_write_bits_u64(w, val, 32);
  }
}

static void mock_bs_init_default(SjRakBitStream *bs)
{
  memset(bs, 0, sizeof(*bs));
  bs->number_of_bits_allocated = (uint32_t)sizeof(bs->stack_data) * 8U;
  bs->data = bs->stack_data;
  bs->copy_data = 0;
}

static void mock_bs_init_buf(SjRakBitStream *bs, uint8_t *data,
                             uint32_t len_bytes, uint8_t copy_data)
{
  memset(bs, 0, sizeof(*bs));
  bs->number_of_bits_used = len_bytes * 8U;
  bs->number_of_bits_allocated = len_bytes * 8U;
  bs->read_offset = 0;
  bs->copy_data = copy_data;
  if (copy_data) {
    bs->data = (uint8_t *)malloc(len_bytes ? len_bytes : 1U);
    if (len_bytes)
      memcpy(bs->data, data, len_bytes);
  } else {
    bs->data = data;
  }
}

static void mock_bs_dtor(SjRakBitStream *bs)
{
  if (bs->copy_data && bs->data && bs->data != bs->stack_data)
    free(bs->data);
  bs->data = NULL;
  bs->copy_data = 0;
}

static void mock_bs_reset(SjRakBitStream *bs)
{
  bs->number_of_bits_used = 0;
  bs->read_offset = 0;
}

static uint32_t mock_bs_unread_bits(const SjRakBitStream *bs)
{
  if (bs->read_offset >= bs->number_of_bits_used)
    return 0;
  return bs->number_of_bits_used - bs->read_offset;
}

static uint8_t mock_bs_read_bit(SjRakBitStream *bs)
{
  uint32_t byte_idx, bit_idx;
  uint8_t bit;
  if (bs->read_offset >= bs->number_of_bits_used)
    return 0;
  byte_idx = bs->read_offset >> 3;
  bit_idx = bs->read_offset & 7U;
  bit = (uint8_t)((bs->data[byte_idx] >> bit_idx) & 1U);
  bs->read_offset++;
  return bit;
}

static uint8_t mock_bs_read_bits(SjRakBitStream *bs, uint8_t *out,
                                 uint32_t num_bits, uint8_t align_right)
{
  uint32_t i, nbytes;
  (void)align_right;
  if (mock_bs_unread_bits(bs) < num_bits)
    return 0;
  nbytes = (num_bits + 7U) >> 3;
  memset(out, 0, nbytes);
  for (i = 0; i < num_bits; i++) {
    uint8_t b = mock_bs_read_bit(bs);
    if (b)
      out[i >> 3] |= (uint8_t)(1U << (i & 7U));
  }
  return 1;
}

static void mock_bs_ignore_bits(SjRakBitStream *bs, uint32_t num_bits)
{
  bs->read_offset += num_bits;
  if (bs->read_offset > bs->number_of_bits_used)
    bs->read_offset = bs->number_of_bits_used;
}

static void mock_bs_ignore_bytes(SjRakBitStream *bs, uint32_t num_bytes)
{
  mock_bs_ignore_bits(bs, num_bytes * 8U);
}

static uint8_t mock_bs_read_bs(SjRakBitStream *src, SjRakBitStream *dst,
                               uint32_t num_bits)
{
  uint32_t i, nbytes;
  if (mock_bs_unread_bits(src) < num_bits)
    return 0;
  nbytes = (num_bits + 7U) >> 3;
  if (nbytes > sizeof(dst->stack_data)) {
    if (dst->copy_data && dst->data && dst->data != dst->stack_data)
      free(dst->data);
    dst->data = (uint8_t *)calloc(1, nbytes);
    dst->copy_data = 1;
    dst->number_of_bits_allocated = nbytes * 8U;
  } else {
    memset(dst->stack_data, 0, sizeof(dst->stack_data));
    dst->data = dst->stack_data;
  }
  dst->number_of_bits_used = num_bits;
  dst->read_offset = 0;
  for (i = 0; i < num_bits; i++) {
    if (mock_bs_read_bit(src))
      dst->data[i >> 3] |= (uint8_t)(1U << (i & 7U));
  }
  return 1;
}

static uint8_t mock_bs_read_u32(SjRakBitStream *bs, uint32_t *out)
{
  *out = 0;
  return mock_bs_read_bits(bs, (uint8_t *)out, 32, 1);
}

static uint8_t mock_bs_read_u64(SjRakBitStream *bs, uint64_t *out)
{
  *out = 0;
  return mock_bs_read_bits(bs, (uint8_t *)out, 64, 1);
}

static void mock_raknet_guid_init(SjRakNetGUID *out)
{
  memset(out, 0, sizeof(*out));
  out->g = 0x1122334455667788ULL;
  out->system_index = 0xffffU;
}

/* =========================================================================
** Mock DST Entities, Physics, Transform, Replica, RakPeer, StaticScheduler
** ========================================================================= */

#define MAX_MOCK_ENTITIES 256
#define MAX_MOCK_PKTS     32

enum {
  ENT_KIND_PLAIN = 0,
  ENT_KIND_CONTAINER_CLASSIFIED = 1, /* STARVEJIT-10 / STARVEJIT-14 exact repro */
  ENT_KIND_STATIC_PHYS = 2,          /* Stays in deferred_phys -> PHYSICS_WAKE */
  ENT_KIND_DYNAMIC_PHYS = 3,         /* Physics::Deserialize adds during SERIALIZE */
  ENT_KIND_UNTELEPORTED_PHYS = 4     /* Transform updated without Teleport -> tests sync */
};

typedef struct MockBtBody {
  uint8_t raw[0x100]; /* +0x10: rot3x4(12 floats), +0x40: pos[3], +0xc8: broadphaseHandle */
} MockBtBody;

typedef struct MockMotionState {
  uint8_t raw[0x80]; /* +0x40: pos[3] */
} MockMotionState;

typedef struct MockTransform {
  uint8_t raw[0x80]; /* +0x38: pos[3] */
} MockTransform;

typedef struct MockPhysWorld {
  uint8_t raw[0x40]; /* +0x30: btDynamicsWorld* (non-NULL) */
} MockPhysWorld;

typedef struct MockEntity {
  uint8_t raw[0x200]; /* +0xa0: parent ptr, +0x1c4: is_sleeping */
} MockEntity;

typedef struct MockPhysics {
  uint8_t raw[0xc0]; /* +0x18: ent, +0x28: trans, +0x40: pw, +0x78: body, +0x98: motion,
                        +0xa4: m_active, +0xa5: dontRemoveOnSleep, +0xa6: uint16 forceActive */
  uint32_t ent_idx;
} MockPhysics;

typedef struct MockReplica {
  void **vt;                /* +0x00 */
  uint8_t pad08[0x20];      /* +0x08..+0x27 */
  uint64_t creating_guid;   /* +0x28 */
  uint16_t creating_sys;    /* +0x30 */
  uint8_t pad32[6];         /* +0x32..+0x37 */
  uint64_t destruct_data;   /* +0x38 */
  uint8_t pad40[8];         /* +0x40..+0x47 */
  void *rm;                 /* +0x48 */
  /* Test metadata */
  uint64_t net_id;
  uint32_t ent_kind;
  int alive;
  int constructed;
  int post_constructed;
  int serialized;
  int replicated;
  int destructed;
  int slottasks_scheduled;
  int slottasks_initialized; /* Set by StaticScheduler tick-0 RegisterNetListeners */
  int slottasks_assert_failed;
  int added_to_bullet_count;
  int added_at_origin_bug;
  int sync_xform_calls;
  float target_pos[3];
  MockEntity ent;
  MockTransform trans;
  MockPhysics phys;
  MockBtBody body;
  MockMotionState motion;
} MockReplica;

typedef struct MockPacket {
  int id;
  int is_rm3;
  uint8_t has_construction;
  uint8_t ignore_bytes;
  uint8_t world_id;
  uint64_t timestamp;
  uint8_t *data;
  uint32_t length;
  int deallocated;
  int pushed_back;
  int delivered_to_netmgr;
  double orig_handler_ms; /* Cost when handled by g_orig_on_frame_packet */
  int orig_handler_ret;
} MockPacket;

typedef struct MockPlugin {
  void **vt;
  int update_calls;
} MockPlugin;

typedef struct MockRakPeer {
  void **vt;
  uint8_t pad08[0x340];
  void **plugin_list1;   /* +0x348 */
  uint32_t plugin_cnt1;  /* +0x350 */
  uint32_t pad354;
  void **plugin_list2;   /* +0x358 */
  uint32_t plugin_cnt2;  /* +0x360 */
  uint32_t pad364;
  /* Test state */
  uint8_t active;
  MockPacket *queue[MAX_MOCK_PKTS];
  uint32_t q_head;
  uint32_t q_tail;
  int receive_calls;
  int dealloc_calls;
  int pushback_calls;
} MockRakPeer;

typedef struct MockConn {
  void **vt;
  uint8_t pad08[0x18];
  SjRakNetGUID guid;     /* +0x20 */
  uint8_t pad30[0x10];
  void **query_items;    /* +0x40 */
  uint32_t query_size;   /* +0x48 */
  uint32_t pad4c;
  int add_constr_calls;
  int set_constr_calls;
  int add_query_calls;
} MockConn;

typedef struct MockRM3 {
  void **vt;
  void *peer;            /* +0x08 */
  uint8_t pad10[0x68];
  void *dealloc_cur;     /* +0x78 */
  uint8_t pad80[8];
  SjRM3World *worlds[4]; /* +0x88 */
} MockRM3;

/* Global mock test environment */
static uint8_t      *g_fake_exe_base = NULL;
static uint8_t       g_fake_net_mgr[0x600];
static uint8_t       g_fake_sim[0x100];
static lua_State    *g_test_L = NULL;
static MockPhysWorld g_mock_pw;
static MockRakPeer   g_mock_peer;
static MockRakPeer   g_mock_peer2;
static MockPlugin    g_mock_plugin;
static void         *g_mock_plugin_arr[1];
static MockRM3       g_mock_rm;
static SjRM3World    g_mock_world;
static MockConn      g_mock_conn;
static void         *g_mock_conn_arr[1];
static uint32_t      g_mock_destruct_min_bits = 88U;
static MockReplica   g_mock_reps[MAX_MOCK_ENTITIES];
static uint32_t      g_mock_rep_cnt = 0;

/* Configurable mock timings / behaviors */
static double g_cost_construct_ms = 0.0;
static double g_cost_serialize_ms = 0.0;
static double g_cost_phys_add_ms  = 0.0;
static uint8_t g_mock_flow_ok     = 1;
static int g_reentrant_close_at_construct_idx = -1;
static int g_clear_player_at_construct_idx    = -1;
static int g_total_orig_on_frame_calls        = 0;
static int g_total_phys_added                 = 0;
static int g_total_bt_sync_calls              = 0;
static int g_total_static_sched_runs          = 0;
static int g_delivered_order[64];
static int g_delivered_order_cnt              = 0;
static int g_pkt_exec_order[64];
static int g_pkt_exec_order_cnt               = 0;

/* Tick-0 StaticScheduler queue (simulates inst:DoStaticTaskInTime(0, RegisterNetListeners)) */
static MockReplica *g_static_sched_q[MAX_MOCK_ENTITIES];
static uint32_t     g_static_sched_cnt = 0;

static void mock_static_sched_push(MockReplica *r)
{
  if (g_static_sched_cnt < MAX_MOCK_ENTITIES) {
    r->slottasks_scheduled = 1;
    g_static_sched_q[g_static_sched_cnt++] = r;
  }
}

static void mock_static_sched_tick(void)
{
  uint32_t i;
  g_total_static_sched_runs++;
  for (i = 0; i < g_static_sched_cnt; i++) {
    MockReplica *r = g_static_sched_q[i];
    if (r && r->alive) {
      /* Exact mirror of container_classified.lua:1099 RegisterNetListeners:
         sets inst._slottasks = {} on tick 0! */
      r->slottasks_initialized = 1;
    }
  }
  g_static_sched_cnt = 0;
}

static void mock_set_lua_the_player(lua_State *L, int present)
{
  if (!L)
    return;
  if (present)
    lua_newtable(L);
  else
    lua_pushnil(L);
  lua_setglobal(L, "ThePlayer");
}

/* =========================================================================
** Mock VTables & Engine Callbacks
** ========================================================================= */

static void mock_bt_set_com_xform(void *body_p, const float *xform16)
{
  uint8_t *body = (uint8_t *)body_p;
  memcpy(body + 0x10, xform16, 12 * sizeof(float));
  memcpy(body + 0x40, xform16 + 12, 3 * sizeof(float));
  g_total_bt_sync_calls++;
}

static void mock_orig_phys_add_body(void *phys_p)
{
  MockPhysics *mp = (MockPhysics *)phys_p;
  MockReplica *r = &g_mock_reps[mp->ent_idx];
  uint8_t *body = *(uint8_t **)(mp->raw + 0x78);
  const float *bpos = (const float *)(body + 0x40);
  const float *tpos = (const float *)(r->trans.raw + 0x38);

  if (g_cost_phys_add_ms > 0.0)
    mock_clock_advance_ms(g_cost_phys_add_ms);

  /* Verify rigid body is NEVER inserted into Bullet while stacked at (0,0,0)! */
  if (bpos[0] == 0.0f && bpos[1] == 0.0f && bpos[2] == 0.0f)
    r->added_at_origin_bug++;
  if (bpos[0] != tpos[0] || bpos[1] != tpos[1] || bpos[2] != tpos[2])
    r->added_at_origin_bug++;

  *(void **)(body + 0xc8) = (void *)(uintptr_t)0xBEEF0001ULL; /* m_broadphaseHandle */
  r->added_to_bullet_count++;
  g_total_phys_added++;
}

static void mock_orig_phys_remove_body(void *phys_p)
{
  uint8_t *phys = (uint8_t *)phys_p;
  uint8_t *body = *(uint8_t **)(phys + 0x78);
  if (body)
    *(void **)(body + 0xc8) = NULL;
}

static void mock_orig_phys_dtor(void *phys_p)
{
  mock_orig_phys_remove_body(phys_p);
}

/* Replica virtual methods */
static void mock_rep_set_netid_mgr(void *rep, void *mgr) { (void)rep; (void)mgr; }
static void mock_rep_set_netid(void *rep, uint64_t nid) { ((MockReplica *)rep)->net_id = nid; }
static void *mock_rep_get_parent(void *rep) { (void)rep; return NULL; }
static uint8_t mock_rep_query_constr(void *rep, void *conn) { (void)rep; (void)conn; return 1; }
static uint8_t mock_rep_query_relay_destr(void *rep, void *conn) { (void)rep; (void)conn; return 0; }
static uint8_t mock_rep_deser_constr(void *rep, SjRakBitStream *bs, void *conn)
{
  (void)rep; (void)bs; (void)conn;
  return 1;
}
static void mock_rep_deser_exist(void *rep, SjRakBitStream *bs, void *conn)
{
  (void)rep; (void)bs; (void)conn;
}
static void mock_rep_dealloc(void *rep, void *conn)
{
  MockReplica *r = (MockReplica *)rep;
  (void)conn;
  if (r->ent_kind == ENT_KIND_STATIC_PHYS ||
      r->ent_kind == ENT_KIND_DYNAMIC_PHYS ||
      r->ent_kind == ENT_KIND_UNTELEPORTED_PHYS) {
    sj_phys_dtor_hook(&r->phys);
  }
  r->alive = 0;
  r->destructed = 1;
}
static void mock_rep_pre_destr(void *rep, void *conn) { (void)rep; (void)conn; }

static void *g_mock_rep_vt[32];

static void *mock_netid_get_obj(void *net_id_mgr, uint64_t id)
{
  uint32_t i;
  (void)net_id_mgr;
  for (i = 0; i < g_mock_rep_cnt; i++) {
    if (g_mock_reps[i].alive && g_mock_reps[i].net_id == id)
      return &g_mock_reps[i];
  }
  return NULL;
}

static MockReplica *mock_find_rep_by_netid(uint64_t id)
{
  return (MockReplica *)mock_netid_get_obj(NULL, id);
}

static void *mock_conn_alloc_rep(void *conn, SjRakBitStream *bs, void *rm)
{
  uint32_t ent_kind = 0;
  uint32_t idx;
  MockReplica *r;
  (void)conn; (void)rm;

  mock_bs_read_u32(bs, &ent_kind);

  if (g_cost_construct_ms > 0.0)
    mock_clock_advance_ms(g_cost_construct_ms);

  idx = g_mock_rep_cnt;
  if (g_reentrant_close_at_construct_idx >= 0 &&
      (int)idx == g_reentrant_close_at_construct_idx) {
    sj_dst_opt_win64_on_lua_close(g_test_L);
    return NULL;
  }
  if (g_clear_player_at_construct_idx >= 0 &&
      (int)idx == g_clear_player_at_construct_idx) {
    mock_set_lua_the_player(g_test_L, 0);
  }

  if (g_mock_rep_cnt >= MAX_MOCK_ENTITIES)
    return NULL;
  r = &g_mock_reps[g_mock_rep_cnt++];
  memset(r, 0, sizeof(*r));
  r->vt = g_mock_rep_vt;
  r->ent_kind = ent_kind;
  r->alive = 1;
  r->constructed = 1;
  r->target_pos[0] = 100.0f + (float)idx;
  r->target_pos[1] = 0.0f;
  r->target_pos[2] = 200.0f + (float)idx;

  /* Wire PhysicsComponent + TransformComponent + btRigidBody at (0,0,0) */
  r->phys.ent_idx = idx;
  *(void **)(r->phys.raw + 0x18) = &r->ent;
  *(void **)(r->phys.raw + 0x28) = &r->trans;
  *(void **)(r->phys.raw + 0x40) = &g_mock_pw;
  *(void **)(r->phys.raw + 0x78) = &r->body;
  *(void **)(r->phys.raw + 0x98) = &r->motion;
  r->phys.raw[0xa4] = 1; /* m_active = true */
  r->phys.raw[0xa5] = 0;
  *(uint16_t *)(r->phys.raw + 0xa6) = 0;

  if (ent_kind == ENT_KIND_CONTAINER_CLASSIFIED) {
    /* Exact mirror of container_classified.lua:1099:
       inst._slottasks = nil; inst:DoStaticTaskInTime(0, RegisterNetListeners) */
    mock_static_sched_push(r);
  } else if (ent_kind == ENT_KIND_STATIC_PHYS ||
             ent_kind == ENT_KIND_DYNAMIC_PHYS ||
             ent_kind == ENT_KIND_UNTELEPORTED_PHYS) {
    /* Prefab ctor calls MakeObstaclePhysics -> AddRigidBody at (0,0,0) */
    sj_phys_add_rigid_body_hook(&r->phys);
  }

  return r;
}

static int mock_conn_qcm(void *conn) { (void)conn; return 2; }
static void *g_mock_conn_vt[16];

static uint8_t mock_rm3_check_flow(void *rm, uint8_t arg1)
{
  (void)rm; (void)arg1;
  return g_mock_flow_ok;
}
static void mock_conn_set_constr(void *conn, void *rep, void *rm)
{
  (void)rep; (void)rm;
  ((MockConn *)conn)->set_constr_calls++;
}
static int32_t mock_rm3_ref_internal(void *rm, void *rep, uint8_t wid)
{
  (void)rm; (void)rep; (void)wid;
  return 0;
}
static void mock_conn_add_constr(void *conn, void *rep, void *rm)
{
  (void)rm;
  ((MockConn *)conn)->add_constr_calls++;
  ((MockReplica *)rep)->post_constructed = 1;
}
static void mock_conn_add_query(void *conn, void *rep, void *rm)
{
  (void)rep; (void)rm;
  ((MockConn *)conn)->add_query_calls++;
}
static void mock_rm3_bcast_destr(void *rm, SjPtrList1 *list,
                                 const SjRakNetGUID *excl, uint8_t wid)
{
  (void)rm; (void)list; (void)excl; (void)wid;
}
static void mock_rm3_deref(void *rm, void *rep, uint8_t wid)
{
  (void)rm; (void)rep; (void)wid;
}

/* Mock RM3::OnSerialize: reads 40 bits (24-bit net_id + 16-bit flags) per record,
   runs Transform::Deserialize, Physics::Deserialize, and ReplicateEntity ->
   container_classified:OnEntityReplicated -> InitializeSlots assert(_slottasks == nil)! */
static void mock_rm3_on_serialize(void *rm, SjRakBitStream *bs, void *conn,
                                  SjRM3World *world, uint64_t timestamp)
{
  uint64_t nid = 0;
  uint32_t flags = 0;
  MockReplica *r;
  (void)rm; (void)conn; (void)world; (void)timestamp;

  if (mock_bs_unread_bits(bs) < 40U)
    return;
  if (!mock_bs_read_bits(bs, (uint8_t *)&nid, 24, 1))
    return;
  if (!mock_bs_read_bits(bs, (uint8_t *)&flags, 16, 1))
    return;

  if (g_cost_serialize_ms > 0.0)
    mock_clock_advance_ms(g_cost_serialize_ms);

  r = mock_find_rep_by_netid(nid);
  if (!r)
    return;

  r->serialized = 1;

  /* 1. Transform::Deserialize updates trans+0x38 (and Physics::Teleport updates body+0x40
        except for ENT_KIND_UNTELEPORTED_PHYS which tests sj_phys_sync_transform_if_needed). */
  memcpy(r->trans.raw + 0x38, r->target_pos, sizeof(r->target_pos));
  if (r->ent_kind != ENT_KIND_UNTELEPORTED_PHYS) {
    memcpy(r->body.raw + 0x40, r->target_pos, sizeof(r->target_pos));
    memcpy(r->motion.raw + 0x40, r->target_pos, sizeof(r->target_pos));
  }

  /* 2. PhysicsComponent::Deserialize: dynamic entities trigger AddRigidBody (si & 1). */
  if (r->ent_kind == ENT_KIND_DYNAMIC_PHYS) {
    sj_phys_add_rigid_body_hook(&r->phys);
  }

  /* 3. cEntity::Deserialize -> ReplicateEntity(guid) -> container_classified:OnEntityReplicated
        -> InitializeSlots -> assert(inst._slottasks == nil) (container_classified.lua:10)! */
  if (r->ent_kind == ENT_KIND_CONTAINER_CLASSIFIED) {
    if (r->slottasks_initialized != 0)
      r->slottasks_assert_failed = 1;
  }
  r->replicated = 1;
}

/* Mock Plugin, RakPeer vtable, and orig OnFramePacket / orig RakPeer::Receive */
static void mock_plugin_update(void *plug) { ((MockPlugin *)plug)->update_calls++; }
static void *g_mock_plugin_vt[8];

static uint8_t mock_peer_is_active(void *peer) { return ((MockRakPeer *)peer)->active; }
static void mock_peer_dealloc(void *peer, void *pkt_p)
{
  MockRakPeer *p = (MockRakPeer *)peer;
  MockPacket *pkt = (MockPacket *)pkt_p;
  p->dealloc_calls++;
  if (pkt)
    pkt->deallocated++;
}
static void mock_peer_pushback(void *peer, void *pkt_p, uint8_t at_head)
{
  MockRakPeer *p = (MockRakPeer *)peer;
  MockPacket *pkt = (MockPacket *)pkt_p;
  (void)at_head;
  p->pushback_calls++;
  if (pkt)
    pkt->pushed_back++;
}
static void *g_mock_peer_vt[80];

static int mock_orig_on_frame_packet(void *rm, void *pkt_p, uint8_t *data,
                                     uint32_t length, const SjRakNetGUID *guid,
                                     uint8_t ignore_bytes, uint8_t world_id,
                                     uint64_t timestamp, uint8_t has_construction)
{
  MockPacket *pkt = (MockPacket *)pkt_p;
  (void)rm; (void)data; (void)length; (void)guid;
  (void)ignore_bytes; (void)world_id; (void)timestamp; (void)has_construction;
  g_total_orig_on_frame_calls++;
  if (pkt && pkt->orig_handler_ms > 0.0)
    mock_clock_advance_ms(pkt->orig_handler_ms);
  return (pkt && pkt->orig_handler_ret != 0) ? pkt->orig_handler_ret : 1;
}

static void mock_orig_on_closed_conn(void *rm, const void *sys_addr,
                                     const SjRakNetGUID *guid, int reason)
{
  (void)rm; (void)sys_addr; (void)guid; (void)reason;
}

static void mock_orig_rm3_dtor(void *rm) { (void)rm; }

/* Exact mirror of disassembled RakPeer::Receive (0x14039cbd0):
   runs plugin->Update(), pops next FIFO packet, invokes RM3::OnFramePacket
   hook if RM3 packet, handles 0/1/2/3 return codes identically. */
static void *mock_orig_rakpeer_receive(void *peer_p)
{
  MockRakPeer *p = (MockRakPeer *)peer_p;
  p->receive_calls++;
  if (!p->active)
    return NULL;
  sj_rakpeer_run_plugin_updates(peer_p);

  while (p->q_head < p->q_tail) {
    MockPacket *pkt = p->queue[p->q_head++];
    if (!pkt)
      continue;
    if (pkt->is_rm3) {
      int rc;
      if (g_pkt_exec_order_cnt < 64)
        g_pkt_exec_order[g_pkt_exec_order_cnt++] = pkt->id;
      rc = sj_on_frame_packet_impl(&g_mock_rm, pkt, pkt->data, pkt->length,
                                   &g_mock_conn.guid, pkt->ignore_bytes,
                                   pkt->world_id, pkt->timestamp,
                                   pkt->has_construction);
      if (rc == 0) {
        mock_peer_dealloc(p, pkt);
        continue;
      }
      if (rc == 2)
        continue;
      if (rc == 3)
        return NULL;
      /* rc == 1 (RR_CONTINUE_PROCESSING): return pkt to cNetworkManager::Update */
      return pkt;
    }
    if (g_pkt_exec_order_cnt < 64)
      g_pkt_exec_order[g_pkt_exec_order_cnt++] = pkt->id;
    return pkt;
  }
  return NULL;
}

static void mock_peer_enqueue(MockRakPeer *p, MockPacket *pkt)
{
  CHECK(p->q_tail < MAX_MOCK_PKTS);
  p->queue[p->q_tail++] = pkt;
}

/* =========================================================================
** Packet Builder Helper (builds valid RM3 OnFramePacket bitstreams)
** ========================================================================= */

typedef struct PacketBuf {
  MockPacket pkt;
  uint8_t bytes[16384];
} PacketBuf;

static void build_rm3_packet(PacketBuf *pb, int id,
                             uint32_t construct_count, const uint32_t *ent_kinds,
                             uint64_t base_nid,
                             uint32_t destruct_count, const uint64_t *destr_nids,
                             int include_serialize,
                             int truncate_after_construct_idx)
{
  MockBitWriter w;
  uint32_t i;

  memset(pb, 0, sizeof(*pb));
  mbw_init(&w, pb->bytes, sizeof(pb->bytes));

  /* 1-byte ignore header */
  mbw_write_bits_u64(&w, 0x87U, 8);

  /* has_construct_list bit + range u32 */
  if (construct_count > 0) {
    mbw_write_bit(&w, 1);
    mbw_write_range_u32(&w, construct_count);
  } else {
    mbw_write_bit(&w, 0);
  }

  /* has_destruct_list bit + range u32 */
  if (destruct_count > 0) {
    mbw_write_bit(&w, 1);
    mbw_write_range_u32(&w, destruct_count);
  } else {
    mbw_write_bit(&w, 0);
  }

  /* Construction records: 24-bit nid, 1-bit is_new=1, range payload_bits=96,
     payload = 64-bit creating_guid + 32-bit ent_kind */
  for (i = 0; i < construct_count; i++) {
    uint32_t kind = ent_kinds ? ent_kinds[i] : ENT_KIND_PLAIN;
    if (truncate_after_construct_idx >= 0 && (int)i == truncate_after_construct_idx) {
      /* Emit a bogus payload_bits larger than remaining buffer to trigger truncation path */
      mbw_write_bits_u64(&w, base_nid + i, 24);
      mbw_write_bit(&w, 1);
      mbw_write_range_u32(&w, 999999U);
      break;
    }
    mbw_write_bits_u64(&w, base_nid + i, 24);
    mbw_write_bit(&w, 1);
    mbw_write_range_u32(&w, 96U);
    mbw_write_bits_u64(&w, 0xCAFEBABE00000001ULL, 64);
    mbw_write_bits_u64(&w, kind, 32);
  }

  /* Destruction records: 24-bit nid + 64-bit destruct_data = 88 bits */
  if (truncate_after_construct_idx < 0) {
    for (i = 0; i < destruct_count; i++) {
      mbw_write_bits_u64(&w, destr_nids[i], 24);
      mbw_write_bits_u64(&w, 0xDEAD0000ULL + i, 64);
    }

    /* Serialize records: 40 bits each (24-bit nid + 16-bit flags) */
    if (include_serialize) {
      for (i = 0; i < construct_count; i++) {
        mbw_write_bits_u64(&w, base_nid + i, 24);
        mbw_write_bits_u64(&w, 0x0001U, 16);
      }
    }
  } else {
    /* Pad enough trailing bits so header minimum-bit check passes and we reach
       the in-loop truncation handler inside SJ_PHASE_CONSTRUCT! */
    uint32_t pad_bits = construct_count * 40U + 64U;
    for (i = 0; i < pad_bits; i++)
      mbw_write_bit(&w, 0);
  }

  pb->pkt.id = id;
  pb->pkt.is_rm3 = 1;
  pb->pkt.has_construction = 1;
  pb->pkt.ignore_bytes = 1;
  pb->pkt.world_id = 0;
  pb->pkt.timestamp = 123456ULL;
  pb->pkt.data = pb->bytes;
  pb->pkt.length = (w.bit_pos + 7U) >> 3;
  pb->pkt.orig_handler_ret = 1;
}

/* =========================================================================
** Environment Setup / Reset + Client Frame Driver
** ========================================================================= */

static void env_reset(int join_complete)
{
  if (!g_fake_exe_base)
    g_fake_exe_base = (uint8_t *)calloc(1, 0x600000);
  if (!g_test_L) {
    g_test_L = luaL_newstate();
    CHECK(g_test_L != NULL);
  }

  /* Release any leftover pending frame cleanly before wiping globals */
  if (g_pending.active)
    sj_pending_release(0);
  memset(&g_pending, 0, sizeof(g_pending));
  sj_pace_clear_sim_ref();
  sj_pace_reset_join_state();

  memset(g_fake_net_mgr, 0, sizeof(g_fake_net_mgr));
  g_fake_net_mgr[0x309] = 0; /* pure client */
  g_fake_net_mgr[0x500] = 1; /* m_doneLoadingMap = 1 */
  *(uint8_t **)(g_fake_exe_base + 0x5faaf0UL) = g_fake_net_mgr;
  g_opt_exe_base = (uintptr_t)g_fake_exe_base;

  memset(g_fake_sim, 0, sizeof(g_fake_sim));
  *(lua_State **)(g_fake_sim + 0xb0) = g_test_L;
  mock_set_lua_the_player(g_test_L, 1);

  memset(&g_mock_pw, 0, sizeof(g_mock_pw));
  *(void **)(g_mock_pw.raw + 0x30) = (void *)(uintptr_t)0xD00D0001ULL;

  /* Wire vtables */
  memset(g_mock_rep_vt, 0, sizeof(g_mock_rep_vt));
  g_mock_rep_vt[0x08 / 8] = (void *)mock_rep_set_netid_mgr;
  g_mock_rep_vt[0x20 / 8] = (void *)mock_rep_set_netid;
  g_mock_rep_vt[0x30 / 8] = (void *)mock_rep_get_parent;
  g_mock_rep_vt[0x50 / 8] = (void *)mock_rep_query_constr;
  g_mock_rep_vt[0x58 / 8] = (void *)mock_rep_query_relay_destr;
  g_mock_rep_vt[0x68 / 8] = (void *)mock_rep_deser_constr;
  g_mock_rep_vt[0x78 / 8] = (void *)mock_rep_deser_exist;
  g_mock_rep_vt[0x90 / 8] = (void *)mock_rep_dealloc;
  g_mock_rep_vt[0xc0 / 8] = (void *)mock_rep_pre_destr;

  memset(g_mock_conn_vt, 0, sizeof(g_mock_conn_vt));
  g_mock_conn_vt[0x08 / 8] = (void *)mock_conn_alloc_rep;
  g_mock_conn_vt[0x48 / 8] = (void *)mock_conn_qcm;

  memset(g_mock_plugin_vt, 0, sizeof(g_mock_plugin_vt));
  g_mock_plugin_vt[0x18 / 8] = (void *)mock_plugin_update;

  memset(g_mock_peer_vt, 0, sizeof(g_mock_peer_vt));
  g_mock_peer_vt[0x78 / 8] = (void *)mock_peer_is_active;
  g_mock_peer_vt[0xc0 / 8] = (void *)mock_peer_dealloc;
  g_mock_peer_vt[0x240 / 8] = (void *)mock_peer_pushback;

  memset(&g_mock_plugin, 0, sizeof(g_mock_plugin));
  g_mock_plugin.vt = g_mock_plugin_vt;
  g_mock_plugin_arr[0] = &g_mock_plugin;

  memset(&g_mock_peer, 0, sizeof(g_mock_peer));
  g_mock_peer.vt = g_mock_peer_vt;
  g_mock_peer.plugin_list1 = g_mock_plugin_arr;
  g_mock_peer.plugin_cnt1 = 1;
  g_mock_peer.active = 1;

  memset(&g_mock_peer2, 0, sizeof(g_mock_peer2));
  g_mock_peer2.vt = g_mock_peer_vt;
  g_mock_peer2.active = 1;

  memset(&g_mock_conn, 0, sizeof(g_mock_conn));
  g_mock_conn.vt = g_mock_conn_vt;
  g_mock_conn.guid.g = 0xAABBCCDDEEFF0011ULL;
  g_mock_conn_arr[0] = &g_mock_conn;

  memset(&g_mock_world, 0, sizeof(g_mock_world));
  g_mock_world.conn_items = g_mock_conn_arr;
  g_mock_world.conn_size = 1;
  g_mock_world.conn_cap = 1;
  g_mock_world.world_id = 0;
  g_mock_world.net_id_mgr = (void *)(uintptr_t)0x12345678ULL;

  memset(&g_mock_rm, 0, sizeof(g_mock_rm));
  g_mock_rm.peer = &g_mock_peer;
  g_mock_rm.worlds[0] = &g_mock_world;

  /* Wire all sj_dst_opt_win64.c function pointers */
  g_orig_on_frame_packet  = mock_orig_on_frame_packet;
  g_orig_rakpeer_receive  = mock_orig_rakpeer_receive;
  g_orig_on_closed_conn   = mock_orig_on_closed_conn;
  g_orig_rm3_dtor         = mock_orig_rm3_dtor;
  g_rm3_check_flow        = mock_rm3_check_flow;
  g_raknet_guid_init      = mock_raknet_guid_init;
  g_bs_init_default       = mock_bs_init_default;
  g_bs_init_buf           = mock_bs_init_buf;
  g_bs_dtor               = mock_bs_dtor;
  g_bs_reset              = mock_bs_reset;
  g_bs_read_bit           = mock_bs_read_bit;
  g_bs_read_bits          = mock_bs_read_bits;
  g_bs_ignore_bits        = mock_bs_ignore_bits;
  g_bs_ignore_bytes       = mock_bs_ignore_bytes;
  g_bs_read_bs            = mock_bs_read_bs;
  g_bs_unread_bits        = mock_bs_unread_bits;
  g_bs_read_u32           = mock_bs_read_u32;
  g_bs_read_u64           = mock_bs_read_u64;
  g_netid_get_obj         = mock_netid_get_obj;
  g_conn_set_constr       = mock_conn_set_constr;
  g_rm3_ref_internal      = mock_rm3_ref_internal;
  g_conn_add_constr       = mock_conn_add_constr;
  g_conn_add_query        = mock_conn_add_query;
  g_rm3_bcast_destr       = mock_rm3_bcast_destr;
  g_rm3_deref             = mock_rm3_deref;
  g_rm3_on_serialize      = mock_rm3_on_serialize;
  g_destruct_min_bits_ptr = &g_mock_destruct_min_bits;
  g_orig_phys_add_body    = mock_orig_phys_add_body;
  g_orig_phys_remove_body = mock_orig_phys_remove_body;
  g_orig_phys_dtor        = mock_orig_phys_dtor;
  g_bt_set_com_xform      = mock_bt_set_com_xform;

  g_opt3_ready = 1;
  g_opt3_phys_defer = 1;
  g_client_net_budget_ms = 5.0;
  g_in_paced_construct = 0;
  g_in_paced_serialize = 0;

  memset(g_mock_reps, 0, sizeof(g_mock_reps));
  g_mock_rep_cnt = 0;
  g_static_sched_cnt = 0;

  g_cost_construct_ms = 0.0;
  g_cost_serialize_ms = 0.0;
  g_cost_phys_add_ms = 0.0;
  g_mock_flow_ok = 1;
  g_reentrant_close_at_construct_idx = -1;
  g_clear_player_at_construct_idx = -1;
  g_total_orig_on_frame_calls = 0;
  g_total_phys_added = 0;
  g_total_bt_sync_calls = 0;
  g_total_static_sched_runs = 0;
  g_delivered_order_cnt = 0;
  g_pkt_exec_order_cnt = 0;
  g_stub_srv_rm3_dtor_calls = 0;

  mock_clock_reset(MS_TO_TICKS(10000.0)); /* Start at t = 10s */
  sj_client_on_sim_update_gc(g_fake_sim, g_test_L);

  if (join_complete) {
    g_pace_conn_seen = &g_mock_conn;
    g_pace_join_complete = 1;
    g_pace_map_done_qpc = MS_TO_TICKS(1000.0);
  }
}

/* Simulate one full DST client engine frame:
   1. cNetworkManager::Update receive loop: while ((pkt = peer->Receive()) != NULL) dealloc(pkt);
   2. StaticScheduler tick-0 tasks (RegisterNetListeners!)
   3. cSimulation::UpdateGC callback */
static int run_client_frame(int run_update_gc)
{
  int delivered = 0;
  MockPacket *pkt;
  while ((pkt = (MockPacket *)sj_rakpeer_receive_hook(&g_mock_peer)) != NULL) {
    pkt->delivered_to_netmgr++;
    if (g_delivered_order_cnt < 64)
      g_delivered_order[g_delivered_order_cnt++] = pkt->id;
    mock_peer_dealloc(&g_mock_peer, pkt);
    delivered++;
  }
  mock_static_sched_tick();
  if (run_update_gc)
    sj_client_on_sim_update_gc(g_fake_sim, g_test_L);
  return delivered;
}

/* =========================================================================
** Test 1: STARVEJIT-10 / STARVEJIT-14 Regression Proof
**         (Atomic CONSTRUCT..SERIALIZE even under 4x budget overrun!)
** ========================================================================= */
static void test_atomic_construct_serialize_starvejit10(void)
{
  static PacketBuf pb;
  uint32_t kinds[40];
  uint64_t destr_nids[4];
  uint32_t i;

  env_reset(1);

  /* Pre-populate 4 existing entities to be destroyed in the same packet */
  for (i = 0; i < 4; i++) {
    MockReplica *r = &g_mock_reps[g_mock_rep_cnt++];
    memset(r, 0, sizeof(*r));
    r->vt = g_mock_rep_vt;
    r->net_id = 500 + i;
    r->alive = 1;
    destr_nids[i] = 500 + i;
  }

  /* 40 newly constructed entities: 10 container_classified + 30 plain */
  for (i = 0; i < 40; i++)
    kinds[i] = (i % 4 == 0) ? ENT_KIND_CONTAINER_CLASSIFIED : ENT_KIND_PLAIN;

  /* 40 * 0.5ms = 20.0ms in CONSTRUCT + 40 * 0.1ms = 4.0ms in SERIALIZE
     (4.8x over the 5.0ms budget!). Previously this split between CONSTRUCT
     and SERIALIZE, causing container_classified.lua:10 assert failure! */
  g_cost_construct_ms = 0.5;
  g_cost_serialize_ms = 0.1;

  build_rm3_packet(&pb, 101, 40, kinds, 1000, 4, destr_nids, 1, -1);
  mock_peer_enqueue(&g_mock_peer, &pb.pkt);

  /* Run Frame 1 */
  CHECK_EQ(run_client_frame(1), 1);

  /* Packet completed atomically (no deferred physics bodies -> SJ_PHASE_DONE) */
  CHECK_EQ(g_pending.active, 0);
  CHECK_EQ(pb.pkt.deallocated, 1);
  CHECK_EQ(g_mock_conn.add_constr_calls, 40);

  /* All 4 pre-existing entities were destroyed */
  for (i = 0; i < 4; i++) {
    CHECK_EQ(g_mock_reps[i].alive, 0);
    CHECK_EQ(g_mock_reps[i].destructed, 1);
  }

  /* ALL 40 new entities completed CONSTRUCT + POST_CONSTRUCT + SERIALIZE
     BEFORE StaticScheduler ran! Zero container_classified assert failures! */
  for (i = 4; i < 44; i++) {
    MockReplica *r = &g_mock_reps[i];
    CHECK_EQ(r->constructed, 1);
    CHECK_EQ(r->post_constructed, 1);
    CHECK_EQ(r->serialized, 1);
    CHECK_EQ(r->replicated, 1);
    CHECK_EQ(r->slottasks_assert_failed, 0);
    if (r->ent_kind == ENT_KIND_CONTAINER_CLASSIFIED) {
      /* StaticScheduler DID run after Frame 1 receive loop */
      CHECK_EQ(r->slottasks_scheduled, 1);
      CHECK_EQ(r->slottasks_initialized, 1);
    }
  }
}

/* =========================================================================
** Test 2: Frame-Budgeted SJ_PHASE_PHYSICS_WAKE (PhysDefer) + Strict FIFO
** ========================================================================= */
static void test_phys_defer_budgeted_wake_and_fifo(void)
{
  static PacketBuf pb1, pb2;
  uint32_t kinds1[48];
  uint32_t kinds2[20];
  uint32_t i;

  env_reset(1);

  /* Mix static phys + unteleported phys (tests sj_phys_sync_transform_if_needed) */
  for (i = 0; i < 48; i++)
    kinds1[i] = (i % 3 == 0) ? ENT_KIND_UNTELEPORTED_PHYS : ENT_KIND_STATIC_PHYS;
  for (i = 0; i < 20; i++)
    kinds2[i] = ENT_KIND_CONTAINER_CLASSIFIED;

  /* CONSTRUCT+SERIALIZE takes 48*0.12 + 48*0.02 = 6.72ms (>= 5.0ms budget) */
  g_cost_construct_ms = 0.12;
  g_cost_serialize_ms = 0.02;
  /* Each Bullet body insertion takes 0.4ms -> 16 bodies = 6.4ms (>= 5.0ms budget) */
  g_cost_phys_add_ms = 0.4;

  build_rm3_packet(&pb1, 201, 48, kinds1, 2000, 0, NULL, 1, -1);
  build_rm3_packet(&pb2, 202, 20, kinds2, 3000, 0, NULL, 1, -1);
  mock_peer_enqueue(&g_mock_peer, &pb1.pkt);
  mock_peer_enqueue(&g_mock_peer, &pb2.pkt);

  /* Frame 1: P1 runs CONSTRUCT..SERIALIZE atomically, then yields IMMEDIATELY
     in SJ_PHASE_PHYSICS_WAKE with 48 deferred bodies; P2 stays queued in FIFO! */
  CHECK_EQ(run_client_frame(1), 0);
  CHECK_EQ(g_pending.active, 1);
  CHECK_EQ(g_pending.phase, SJ_PHASE_PHYSICS_WAKE);
  CHECK_EQ(g_pending.deferred_cnt, 48);
  CHECK_EQ(g_total_phys_added, 0);
  CHECK_EQ(pb1.pkt.deallocated, 0);
  CHECK_EQ(g_mock_peer.q_head, 1); /* P2 NOT popped yet! */

  /* Every one of P1's 48 entities already completed SERIALIZE in Frame 1! */
  for (i = 0; i < 48; i++) {
    CHECK_EQ(g_mock_reps[i].constructed, 1);
    CHECK_EQ(g_mock_reps[i].serialized, 1);
    CHECK_EQ(g_mock_reps[i].replicated, 1);
  }

  /* Frame 2: wakes exactly 16 bodies (1 batch = 6.4ms >= 5.0ms) and yields */
  CHECK_EQ(run_client_frame(1), 0);
  CHECK_EQ(g_pending.active, 1);
  CHECK_EQ(g_pending.deferred_cnt, 32);
  CHECK_EQ(g_total_phys_added, 16);
  CHECK_EQ(g_mock_peer.q_head, 1);

  /* Frame 3: wakes next 16 bodies */
  CHECK_EQ(run_client_frame(1), 0);
  CHECK_EQ(g_pending.active, 1);
  CHECK_EQ(g_pending.deferred_cnt, 16);
  CHECK_EQ(g_total_phys_added, 32);
  CHECK_EQ(g_mock_peer.q_head, 1);

  /* Frame 4: wakes final 16 bodies -> releases & deallocates P1! */
  CHECK_EQ(run_client_frame(1), 0);
  CHECK_EQ(g_pending.active, 0);
  CHECK_EQ(g_total_phys_added, 48);
  CHECK_EQ(pb1.pkt.deallocated, 1);
  CHECK_EQ(g_total_bt_sync_calls, 16); /* All 16 UNTELEPORTED_PHYS bodies synced! */

  /* Verify ZERO bodies were ever inserted at (0,0,0) */
  for (i = 0; i < 48; i++) {
    CHECK_EQ(g_mock_reps[i].added_to_bullet_count, 1);
    CHECK_EQ(g_mock_reps[i].added_at_origin_bug, 0);
  }

  /* Frame 5: now P2 pops in strict FIFO order and completes atomically! */
  CHECK_EQ(run_client_frame(1), 1);
  CHECK_EQ(g_pending.active, 0);
  CHECK_EQ(pb2.pkt.deallocated, 1);
  CHECK_EQ(g_pkt_exec_order_cnt, 2);
  CHECK_EQ(g_pkt_exec_order[0], 201);
  CHECK_EQ(g_pkt_exec_order[1], 202);
  for (i = 48; i < 68; i++) {
    CHECK_EQ(g_mock_reps[i].replicated, 1);
    CHECK_EQ(g_mock_reps[i].slottasks_assert_failed, 0);
  }
}

/* =========================================================================
** Test 3: Mid-PHYSICS_WAKE Explicit Add / Destroy / Remove / Sleep / Dynamic
** ========================================================================= */
static void test_phys_defer_mid_wake_mutations(void)
{
  static PacketBuf pb;
  uint32_t kinds[32];
  uint32_t i;

  env_reset(1);

  /* 4 dynamic phys (added during SERIALIZE) + 28 static/unteleported phys */
  for (i = 0; i < 32; i++) {
    if (i < 4)
      kinds[i] = ENT_KIND_DYNAMIC_PHYS;
    else if (i == 8 || i == 9)
      kinds[i] = ENT_KIND_UNTELEPORTED_PHYS;
    else
      kinds[i] = ENT_KIND_STATIC_PHYS;
  }

  g_cost_construct_ms = 0.2; /* 6.4ms -> yields in PHYSICS_WAKE */
  g_cost_serialize_ms = 0.0;
  g_cost_phys_add_ms = 0.0;

  build_rm3_packet(&pb, 301, 32, kinds, 4000, 0, NULL, 1, -1);
  mock_peer_enqueue(&g_mock_peer, &pb.pkt);

  /* Frame 1: 4 dynamic bodies added during SERIALIZE, 28 left deferred */
  CHECK_EQ(run_client_frame(1), 0);
  CHECK_EQ(g_pending.active, 1);
  CHECK_EQ(g_pending.phase, SJ_PHASE_PHYSICS_WAKE);
  CHECK_EQ(g_total_phys_added, 4);
  CHECK_EQ(g_pending.deferred_cnt, 28);

  /* Mutate deferred bodies BETWEEN Frame 1 and Frame 2:
     - reps[4], reps[5]: destroyed via ~PhysicsComponent hook
     - reps[6], reps[7]: removed via RemoveRigidBody hook
     - reps[8], reps[9]: UNTELEPORTED_PHYS explicitly added by Lua SetActive(true)
     - reps[10]: sleeping entity (ent[0x1c4] = 1) -> skipped by should_be_in_world
     - reps[11]: parented entity (ent[0xa0] != NULL) -> skipped by should_be_in_world */
  sj_phys_dtor_hook(&g_mock_reps[4].phys);
  sj_phys_dtor_hook(&g_mock_reps[5].phys);
  sj_phys_remove_rigid_body_hook(&g_mock_reps[6].phys);
  sj_phys_remove_rigid_body_hook(&g_mock_reps[7].phys);
  CHECK_EQ(g_pending.deferred_cnt, 24);

  /* Explicit AddRigidBody during PHYSICS_WAKE must remove from deferred,
     sync transform (since reps[8..9] are UNTELEPORTED_PHYS!), and add cleanly */
  sj_phys_add_rigid_body_hook(&g_mock_reps[8].phys);
  sj_phys_add_rigid_body_hook(&g_mock_reps[9].phys);
  CHECK_EQ(g_pending.deferred_cnt, 22);
  CHECK_EQ(g_total_phys_added, 6);
  CHECK_EQ(g_total_bt_sync_calls, 2);
  CHECK_EQ(g_mock_reps[8].added_at_origin_bug, 0);
  CHECK_EQ(g_mock_reps[9].added_at_origin_bug, 0);

  g_mock_reps[10].ent.raw[0x1c4] = 1; /* sleeping */
  *(void **)(g_mock_reps[11].ent.raw + 0xa0) = (void *)(uintptr_t)0xCAFE0001ULL; /* parented */

  /* Frame 2: drains remaining 22 deferred entries (2 skipped, 20 added) */
  CHECK_EQ(run_client_frame(1), 0);
  CHECK_EQ(g_pending.active, 0);
  CHECK_EQ(g_total_phys_added, 26); /* 4 dynamic + 2 explicit + 20 woke */
  CHECK_EQ(g_mock_reps[4].added_to_bullet_count, 0);
  CHECK_EQ(g_mock_reps[5].added_to_bullet_count, 0);
  CHECK_EQ(g_mock_reps[6].added_to_bullet_count, 0);
  CHECK_EQ(g_mock_reps[7].added_to_bullet_count, 0);
  CHECK_EQ(g_mock_reps[8].added_to_bullet_count, 1); /* NOT double-added! */
  CHECK_EQ(g_mock_reps[9].added_to_bullet_count, 1);
  CHECK_EQ(g_mock_reps[10].added_to_bullet_count, 0);
  CHECK_EQ(g_mock_reps[11].added_to_bullet_count, 0);
  for (i = 12; i < 32; i++) {
    CHECK_EQ(g_mock_reps[i].added_to_bullet_count, 1);
    CHECK_EQ(g_mock_reps[i].added_at_origin_bug, 0);
  }
}

/* =========================================================================
** Test 4: Multi-Packet Burst Packet-Boundary Pacing (deferred_cnt == 0)
** ========================================================================= */
static void test_packet_boundary_pacing_multi_burst(void)
{
  static PacketBuf pb1, pb2, pb3;
  static MockPacket rpc_pkt;
  uint32_t kinds[24];
  uint32_t i;

  env_reset(1);
  for (i = 0; i < 24; i++)
    kinds[i] = (i % 2 == 0) ? ENT_KIND_CONTAINER_CLASSIFIED : ENT_KIND_PLAIN;

  /* Each 24-entity packet takes 24 * 0.25ms = 6.0ms (>= 5.0ms), deferred_cnt == 0 */
  g_cost_construct_ms = 0.25;
  g_cost_serialize_ms = 0.0;

  build_rm3_packet(&pb1, 401, 24, kinds, 5000, 0, NULL, 1, -1);
  build_rm3_packet(&pb2, 402, 24, kinds, 5100, 0, NULL, 1, -1);
  build_rm3_packet(&pb3, 403, 24, kinds, 5200, 0, NULL, 1, -1);
  memset(&rpc_pkt, 0, sizeof(rpc_pkt));
  rpc_pkt.id = 404;
  rpc_pkt.is_rm3 = 0;

  mock_peer_enqueue(&g_mock_peer, &pb1.pkt);
  mock_peer_enqueue(&g_mock_peer, &pb2.pkt);
  mock_peer_enqueue(&g_mock_peer, &pb3.pkt);
  mock_peer_enqueue(&g_mock_peer, &rpc_pkt);

  /* Frame 1: ONLY P1 runs (atomically), then packet-boundary yield exits Receive loop! */
  CHECK_EQ(run_client_frame(1), 1);
  CHECK_EQ(g_mock_peer.q_head, 1);
  CHECK_EQ(pb1.pkt.deallocated, 1);
  CHECK_EQ(pb2.pkt.deallocated, 0);

  /* Frame 2: ONLY P2 runs */
  CHECK_EQ(run_client_frame(1), 1);
  CHECK_EQ(g_mock_peer.q_head, 2);
  CHECK_EQ(pb2.pkt.deallocated, 1);
  CHECK_EQ(pb3.pkt.deallocated, 0);

  /* Frame 3: ONLY P3 runs */
  CHECK_EQ(run_client_frame(1), 1);
  CHECK_EQ(g_mock_peer.q_head, 3);
  CHECK_EQ(pb3.pkt.deallocated, 1);
  CHECK_EQ(rpc_pkt.deallocated, 0);

  /* Frame 4: trailing RPC drains immediately */
  CHECK_EQ(run_client_frame(1), 1);
  CHECK_EQ(g_mock_peer.q_head, 4);
  CHECK_EQ(rpc_pkt.deallocated, 1);

  /* Verify strict FIFO delivery & zero assertion failures across all 72 entities */
  CHECK_EQ(g_delivered_order_cnt, 4);
  CHECK_EQ(g_delivered_order[0], 401);
  CHECK_EQ(g_delivered_order[1], 402);
  CHECK_EQ(g_delivered_order[2], 403);
  CHECK_EQ(g_delivered_order[3], 404);
  for (i = 0; i < 72; i++) {
    CHECK_EQ(g_mock_reps[i].replicated, 1);
    CHECK_EQ(g_mock_reps[i].slottasks_assert_failed, 0);
  }
}

/* =========================================================================
** Test 5: Cumulative Budget Across Medium (1..16) & Large (>16) Packets,
**         and Zero Delay for Non-Construction Packets (construct_count == 0)
** ========================================================================= */
static void test_cumulative_budget_medium_and_non_construct(void)
{
  static PacketBuf m1, m2, m3, m4;
  static PacketBuf mix1, mix2;
  static PacketBuf nc1, nc2, nc3;
  uint32_t phys_kinds[24];
  uint32_t i;

  /* 5A: Four 10-entity packets at 2.8ms each -> 2 packets per frame (5.6ms >= 5.0ms) */
  env_reset(1);
  build_rm3_packet(&m1, 501, 10, NULL, 6000, 0, NULL, 1, -1);
  build_rm3_packet(&m2, 502, 10, NULL, 6100, 0, NULL, 1, -1);
  build_rm3_packet(&m3, 503, 10, NULL, 6200, 0, NULL, 1, -1);
  build_rm3_packet(&m4, 504, 10, NULL, 6300, 0, NULL, 1, -1);
  m1.pkt.orig_handler_ms = 2.8;
  m2.pkt.orig_handler_ms = 2.8;
  m3.pkt.orig_handler_ms = 2.8;
  m4.pkt.orig_handler_ms = 2.8;
  mock_peer_enqueue(&g_mock_peer, &m1.pkt);
  mock_peer_enqueue(&g_mock_peer, &m2.pkt);
  mock_peer_enqueue(&g_mock_peer, &m3.pkt);
  mock_peer_enqueue(&g_mock_peer, &m4.pkt);

  CHECK_EQ(run_client_frame(1), 2); /* m1 (2.8) + m2 (5.6 >= 5.0) -> yield! */
  CHECK_EQ(g_mock_peer.q_head, 2);
  CHECK_EQ(run_client_frame(1), 2); /* m3 (2.8) + m4 (5.6 >= 5.0) -> yield! */
  CHECK_EQ(g_mock_peer.q_head, 4);
  CHECK_EQ(g_total_orig_on_frame_calls, 4);

  /* 5B: Mixed medium packet (3.0ms) + large physics packet (2.4ms CONSTRUCT):
     prior_ticks (3.0ms) + 2.4ms = 5.4ms >= 5.0ms -> large packet yields in
     SJ_PHASE_PHYSICS_WAKE without adding bodies on Frame 1! */
  env_reset(1);
  for (i = 0; i < 24; i++)
    phys_kinds[i] = ENT_KIND_STATIC_PHYS;
  build_rm3_packet(&mix1, 511, 8, NULL, 6400, 0, NULL, 1, -1);
  mix1.pkt.orig_handler_ms = 3.0;
  build_rm3_packet(&mix2, 512, 24, phys_kinds, 6500, 0, NULL, 1, -1);
  g_cost_construct_ms = 0.1; /* 24 * 0.1 = 2.4ms; 3.0 + 2.4 = 5.4ms >= 5.0ms */
  mock_peer_enqueue(&g_mock_peer, &mix1.pkt);
  mock_peer_enqueue(&g_mock_peer, &mix2.pkt);

  CHECK_EQ(run_client_frame(1), 1); /* mix1 delivered; mix2 yielded in PHYSICS_WAKE */
  CHECK_EQ(g_pending.active, 1);
  CHECK_EQ(g_pending.phase, SJ_PHASE_PHYSICS_WAKE);
  CHECK_EQ(g_pending.deferred_cnt, 24);
  CHECK_EQ(g_total_phys_added, 0);

  /* Frame 2 drains all 24 deferred bodies (g_cost_phys_add_ms == 0) */
  CHECK_EQ(run_client_frame(1), 0);
  CHECK_EQ(g_pending.active, 0);
  CHECK_EQ(g_total_phys_added, 24);

  /* 5C: Non-construction packets (construct_count == 0 or has_construction == 0)
     NEVER trigger packet-boundary yield even if each takes 7.0ms! */
  env_reset(1);
  build_rm3_packet(&nc1, 521, 0, NULL, 0, 0, NULL, 0, -1);
  build_rm3_packet(&nc2, 522, 0, NULL, 0, 0, NULL, 0, -1);
  build_rm3_packet(&nc3, 523, 0, NULL, 0, 0, NULL, 0, -1);
  nc1.pkt.has_construction = 0;
  nc2.pkt.has_construction = 1; /* has_construction=1 but construct_count=0 */
  nc3.pkt.has_construction = 0;
  nc1.pkt.orig_handler_ms = 7.0;
  nc2.pkt.orig_handler_ms = 7.0;
  nc3.pkt.orig_handler_ms = 7.0;
  mock_peer_enqueue(&g_mock_peer, &nc1.pkt);
  mock_peer_enqueue(&g_mock_peer, &nc2.pkt);
  mock_peer_enqueue(&g_mock_peer, &nc3.pkt);

  CHECK_EQ(run_client_frame(1), 3); /* ALL 3 drain in Frame 1 with zero delay */
  CHECK_EQ(g_pace_frame_yield_pending, 0);
}

/* =========================================================================
** Test 6: Zero Starvation Without UpdateGC (10ms Stale-Yield Safety Cap)
** ========================================================================= */
static void test_zero_starvation_without_update_gc(void)
{
  static PacketBuf pb1, pb2;
  MockPacket *got;

  env_reset(1);
  g_cost_construct_ms = 0.3; /* 20 * 0.3 = 6.0ms -> arms g_pace_frame_yield_pending */

  build_rm3_packet(&pb1, 601, 20, NULL, 7000, 0, NULL, 1, -1);
  build_rm3_packet(&pb2, 602, 20, NULL, 7100, 0, NULL, 1, -1);
  mock_peer_enqueue(&g_mock_peer, &pb1.pkt);
  mock_peer_enqueue(&g_mock_peer, &pb2.pkt);

  /* Call 1 pops P1 and arms g_pace_frame_yield_pending = 1 */
  got = (MockPacket *)sj_rakpeer_receive_hook(&g_mock_peer);
  CHECK(got == &pb1.pkt);
  CHECK_EQ(g_pace_frame_yield_pending, 1);
  mock_peer_dealloc(&g_mock_peer, got);

  /* Simulate early loop exit + paused game: UpdateGC does NOT run,
     16.6ms elapses before next Receive() -> 10ms staleness cap expires! */
  mock_clock_advance_ms(16.6);
  got = (MockPacket *)sj_rakpeer_receive_hook(&g_mock_peer);
  CHECK(got == &pb2.pkt); /* NOT stalled! Immediately receives P2! */
  mock_peer_dealloc(&g_mock_peer, got);

  /* Immediate follow-up Call 2 within the same frame (<10ms) DOES yield NULL */
  CHECK(sj_rakpeer_receive_hook(&g_mock_peer) == NULL);
  CHECK_EQ(g_pace_frame_yield_pending, 0);
}

/* =========================================================================
** Test 7: Initial Join, Host Mode, Loading Map, and ThePlayer==nil Flush
** ========================================================================= */
static void test_exemptions_and_theplayer_nil_flush(void)
{
  static PacketBuf j1, j2, h1, h2, p1, p2;
  uint32_t phys_kinds[24];
  uint32_t i;

  /* 7A: Initial join (g_pace_join_complete == 0) runs all >16 bursts unpaced */
  env_reset(0);
  build_rm3_packet(&j1, 701, 24, NULL, 8000, 0, NULL, 1, -1);
  build_rm3_packet(&j2, 702, 24, NULL, 8100, 0, NULL, 1, -1);
  j1.pkt.orig_handler_ms = 8.0;
  j2.pkt.orig_handler_ms = 8.0;
  mock_peer_enqueue(&g_mock_peer, &j1.pkt);
  mock_peer_enqueue(&g_mock_peer, &j2.pkt);
  CHECK_EQ(run_client_frame(1), 2);
  CHECK_EQ(g_total_orig_on_frame_calls, 2);
  CHECK_EQ(g_pace_saw_join_burst, 1);
  CHECK_EQ(g_pace_join_complete, 0);
  CHECK_EQ(g_pace_frame_yield_pending, 0);

  /* 7B: Host / local master sim (net_mgr[0x309] == 1) NEVER paces */
  env_reset(1);
  g_fake_net_mgr[0x309] = 1;
  build_rm3_packet(&h1, 711, 24, NULL, 8200, 0, NULL, 1, -1);
  build_rm3_packet(&h2, 712, 24, NULL, 8300, 0, NULL, 1, -1);
  h1.pkt.orig_handler_ms = 8.0;
  h2.pkt.orig_handler_ms = 8.0;
  mock_peer_enqueue(&g_mock_peer, &h1.pkt);
  mock_peer_enqueue(&g_mock_peer, &h2.pkt);
  CHECK_EQ(run_client_frame(1), 2);
  CHECK_EQ(g_total_orig_on_frame_calls, 2);
  CHECK_EQ(g_pending.active, 0);

  /* 7C: ThePlayer goes nil between frames while paused in PHYSICS_WAKE
     (Celestial Portal / c_despawn) -> synchronous flush of all 24 bodies +
     reset join state so respawn packet runs atomically! */
  env_reset(1);
  for (i = 0; i < 24; i++)
    phys_kinds[i] = ENT_KIND_STATIC_PHYS;
  g_cost_construct_ms = 0.25; /* 6.0ms -> yields in PHYSICS_WAKE */
  g_cost_phys_add_ms = 1.0;   /* Would exceed budget if NOT ignore_budget=1! */
  build_rm3_packet(&p1, 721, 24, phys_kinds, 8400, 0, NULL, 1, -1);
  build_rm3_packet(&p2, 722, 24, NULL, 8500, 0, NULL, 1, -1);
  mock_peer_enqueue(&g_mock_peer, &p1.pkt);
  mock_peer_enqueue(&g_mock_peer, &p2.pkt);

  CHECK_EQ(run_client_frame(1), 0);
  CHECK_EQ(g_pending.active, 1);
  CHECK_EQ(g_pending.deferred_cnt, 24);

  /* Now _G.ThePlayer becomes nil before Frame 2! */
  mock_set_lua_the_player(g_test_L, 0);
  CHECK_EQ(run_client_frame(0), 0);
  CHECK_EQ(g_pending.active, 0);
  CHECK_EQ(g_total_phys_added, 24); /* ALL 24 flushed synchronously despite 24ms cost! */
  CHECK_EQ(p1.pkt.deallocated, 1);
  CHECK_EQ(g_pace_join_complete, 0);

  /* Frame 3: respawn packet p2 runs natively through g_orig_on_frame_packet */
  CHECK_EQ(run_client_frame(1), 1);
  CHECK_EQ(g_total_orig_on_frame_calls, 1);

  /* 7D: ThePlayer becomes nil MID-CONSTRUCT -> does NOT arm frame yield */
  env_reset(1);
  g_cost_construct_ms = 0.3;
  g_clear_player_at_construct_idx = 10;
  build_rm3_packet(&p1, 731, 20, NULL, 8600, 0, NULL, 1, -1);
  build_rm3_packet(&p2, 732, 20, NULL, 8700, 0, NULL, 1, -1);
  mock_peer_enqueue(&g_mock_peer, &p1.pkt);
  mock_peer_enqueue(&g_mock_peer, &p2.pkt);
  CHECK_EQ(run_client_frame(1), 2); /* p2 NOT delayed after ThePlayer went nil! */
  CHECK_EQ(g_pace_frame_yield_pending, 0);
}

/* =========================================================================
** Test 8: Teardown Safety (OnClosedConn, ~RM3, on_lua_close, Re-entrant)
** ========================================================================= */
static void test_teardown_safety(void)
{
  static PacketBuf pb;
  uint32_t phys_kinds[24];
  uint32_t i;
  for (i = 0; i < 24; i++)
    phys_kinds[i] = ENT_KIND_STATIC_PHYS;

  /* 8A: OnClosedConn during active PHYSICS_WAKE releases & deallocates pkt */
  env_reset(1);
  g_cost_construct_ms = 0.25;
  build_rm3_packet(&pb, 801, 24, phys_kinds, 9000, 0, NULL, 1, -1);
  mock_peer_enqueue(&g_mock_peer, &pb.pkt);
  CHECK_EQ(run_client_frame(1), 0);
  CHECK_EQ(g_pending.active, 1);
  sj_on_closed_conn_hook(&g_mock_rm, NULL, &g_mock_conn.guid, 0);
  CHECK_EQ(g_pending.active, 0);
  CHECK_EQ(pb.pkt.deallocated, 1);
  CHECK_EQ(g_pace_join_complete, 0);

  /* 8B: ~RM3 during active PHYSICS_WAKE releases WITHOUT calling DeallocatePacket */
  env_reset(1);
  g_cost_construct_ms = 0.25;
  build_rm3_packet(&pb, 802, 24, phys_kinds, 9100, 0, NULL, 1, -1);
  mock_peer_enqueue(&g_mock_peer, &pb.pkt);
  CHECK_EQ(run_client_frame(1), 0);
  CHECK_EQ(g_pending.active, 1);
  sj_rm3_dtor_hook(&g_mock_rm);
  CHECK_EQ(g_pending.active, 0);
  CHECK_EQ(pb.pkt.deallocated, 0); /* NEVER call peer->DeallocatePacket in ~RM3 */
  CHECK_EQ(g_stub_srv_rm3_dtor_calls, 1);

  /* 8C: sj_dst_opt_win64_on_lua_close(L) during active PHYSICS_WAKE */
  env_reset(1);
  g_cost_construct_ms = 0.25;
  build_rm3_packet(&pb, 803, 24, phys_kinds, 9200, 0, NULL, 1, -1);
  mock_peer_enqueue(&g_mock_peer, &pb.pkt);
  CHECK_EQ(run_client_frame(1), 0);
  CHECK_EQ(g_pending.active, 1);
  sj_dst_opt_win64_on_lua_close(g_test_L);
  CHECK_EQ(g_pending.active, 0);
  CHECK_EQ(pb.pkt.deallocated, 1);
  CHECK(g_pace_sim == NULL && g_pace_sim_L == NULL);

  /* 8D: Re-entrant on_lua_close fired INSIDE SJ_PHASE_CONSTRUCT (alloc_rep) */
  env_reset(1);
  g_cost_construct_ms = 0.3;
  g_reentrant_close_at_construct_idx = 5;
  build_rm3_packet(&pb, 804, 20, NULL, 9300, 0, NULL, 1, -1);
  mock_peer_enqueue(&g_mock_peer, &pb.pkt);
  CHECK_EQ(run_client_frame(1), 0); /* OnFramePacket returned 3 -> Receive returned NULL */
  CHECK_EQ(g_pending.active, 0);
  CHECK_EQ(pb.pkt.deallocated, 1);  /* Deallocated exactly ONCE, zero double-free */
  CHECK_EQ(g_pace_frame_yield_pending, 0);
}

/* =========================================================================
** Test 9: Truncated Packet, Flow-Control PushBack, Secondary RakPeer
** ========================================================================= */
static void test_truncated_flow_and_secondary_peer(void)
{
  static PacketBuf pb;
  static MockPacket peer2_pkt;
  uint32_t phys_kinds[24];
  uint32_t i;
  for (i = 0; i < 24; i++)
    phys_kinds[i] = ENT_KIND_STATIC_PHYS;

  /* 9A: Truncated record mid-CONSTRUCT (at index 7 of 20) finishes cleanly */
  env_reset(1);
  build_rm3_packet(&pb, 901, 20, NULL, 9400, 0, NULL, 1, 7);
  mock_peer_enqueue(&g_mock_peer, &pb.pkt);
  CHECK_EQ(run_client_frame(1), 1);
  CHECK_EQ(g_pending.active, 0);
  CHECK_EQ(g_mock_rep_cnt, 7);
  CHECK_EQ(g_mock_conn.add_constr_calls, 7);
  CHECK_EQ(pb.pkt.deallocated, 1);

  /* 9B: Flow-control gate returns 0 -> PushBackPacket(peer, pkt, 1), return 3 */
  env_reset(1);
  g_mock_flow_ok = 0;
  build_rm3_packet(&pb, 902, 20, NULL, 9500, 0, NULL, 1, -1);
  mock_peer_enqueue(&g_mock_peer, &pb.pkt);
  CHECK_EQ(run_client_frame(1), 0);
  CHECK_EQ(g_pending.active, 0);
  CHECK_EQ(pb.pkt.pushed_back, 1);
  CHECK_EQ(pb.pkt.deallocated, 0);

  /* 9C: Secondary RakPeer instance passes through untouched while peer1 is in PHYSICS_WAKE */
  env_reset(1);
  g_cost_construct_ms = 0.25;
  build_rm3_packet(&pb, 903, 24, phys_kinds, 9600, 0, NULL, 1, -1);
  mock_peer_enqueue(&g_mock_peer, &pb.pkt);
  CHECK_EQ(run_client_frame(1), 0);
  CHECK_EQ(g_pending.active, 1);

  memset(&peer2_pkt, 0, sizeof(peer2_pkt));
  peer2_pkt.id = 999;
  peer2_pkt.is_rm3 = 0;
  mock_peer_enqueue(&g_mock_peer2, &peer2_pkt);
  CHECK(sj_rakpeer_receive_hook(&g_mock_peer2) == &peer2_pkt);
  CHECK_EQ(g_pending.active, 1);
  CHECK_EQ(g_pending.deferred_cnt, 24);
}

/* =========================================================================
** Test 10: Budget=0 Disable & PhysDefer=0 Fallback
** ========================================================================= */
static void test_budget_zero_and_phys_defer_off(void)
{
  static PacketBuf pb1, pb2;
  uint32_t kinds[24];
  uint32_t i;
  for (i = 0; i < 24; i++)
    kinds[i] = ENT_KIND_CONTAINER_CLASSIFIED;

  /* 10A: Budget=0 disables Opt 3 completely */
  env_reset(1);
  g_client_net_budget_ms = 0.0;
  build_rm3_packet(&pb1, 1001, 24, kinds, 9700, 0, NULL, 1, -1);
  build_rm3_packet(&pb2, 1002, 24, kinds, 9800, 0, NULL, 1, -1);
  pb1.pkt.orig_handler_ms = 8.0;
  pb2.pkt.orig_handler_ms = 8.0;
  mock_peer_enqueue(&g_mock_peer, &pb1.pkt);
  mock_peer_enqueue(&g_mock_peer, &pb2.pkt);
  CHECK_EQ(run_client_frame(1), 2);
  CHECK_EQ(g_total_orig_on_frame_calls, 2);

  /* 10B: PhysDefer=0 fallback still runs CONSTRUCT..SERIALIZE atomically AND
     still paces multi-packet bursts at packet boundaries! */
  env_reset(1);
  g_opt3_phys_defer = 0;
  g_cost_construct_ms = 0.25; /* 6.0ms >= 5.0ms */
  build_rm3_packet(&pb1, 1011, 24, kinds, 9900, 0, NULL, 1, -1);
  build_rm3_packet(&pb2, 1012, 24, kinds, 9950, 0, NULL, 1, -1);
  mock_peer_enqueue(&g_mock_peer, &pb1.pkt);
  mock_peer_enqueue(&g_mock_peer, &pb2.pkt);

  CHECK_EQ(run_client_frame(1), 1); /* P1 atomic, yields before P2 */
  CHECK_EQ(g_mock_peer.q_head, 1);
  CHECK_EQ(run_client_frame(1), 1); /* P2 on Frame 2 */
  CHECK_EQ(g_mock_peer.q_head, 2);
  for (i = 0; i < 48; i++) {
    CHECK_EQ(g_mock_reps[i].replicated, 1);
    CHECK_EQ(g_mock_reps[i].slottasks_assert_failed, 0);
  }
}

/* A fixed, single-atlas frame. Use the real DrawAnimFrame detour so that
** both cache hits and rejected frames exercise the argument mapping. */
static struct {
  uint8_t renderer[0x940], buffer[32], build[0xc0], frame[40], state[0x220];
  uint32_t elements[SJ_MESH_ELEMENTS][12], order[8], range[6], vertices_per_element;
  uint8_t owner[0x58], alias[0x58];
  uint8_t replacement[0xc0], third[0xc0];
  uint32_t secondary_texture, bindings, hidden, slots[8];
  float raw[258][6];
  float expected_u;
  uint32_t shader, bloom_shader, tick, draws, drawn, lookups, releases, submissions, depth;
  uint32_t uploads, fallback, invalid_upload, passes, queued;
  uint32_t segmented, phase, group_size, invalidate_pages;
  void *bound;
  float world[16], last_x;
  uint32_t effects, effect_step, bloom;
  float params[3], tint[16], sent[6][3], matrices[6][16];
  uint32_t starts[6], counts[6];
} mesh;

static uint8_t mesh_can_upload(void) { return !mesh.queued; }

static void *mesh_resource(void *manager, uint32_t id)
{
  if (manager == mesh.renderer) {
    CHECK(id == mesh.shader);
    return mesh.renderer + 0x200;
  }
  CHECK(manager == mesh.buffer && id == 13);
  return mesh.buffer;
}

static const uint32_t *mesh_symbol(void *build, const void *symbol, uint32_t index)
{
  ++mesh.lookups;
  CHECK(index == 0);
  if (build == mesh.third)
    CHECK(sj_mesh_u32(symbol, 0) == 57);
  else if (build == mesh.replacement)
    CHECK(sj_mesh_u32(symbol, 0) == 55 || sj_mesh_u32(symbol, 0) == 56);
  else
    CHECK(build == mesh.build && (sj_mesh_u32(symbol, 0) == 42 ||
          (mesh.segmented && sj_mesh_u32(symbol, 0) == 43) ||
          (mesh.effects && (sj_mesh_u32(symbol, 0) == 43 || sj_mesh_u32(symbol, 0) == 44))));
  return mesh.range;
}

static void mesh_matrix(void *out, const uint8_t *el, void *a, void *b, const void *offset)
{
  float *m = out;
  CHECK(!a && !b && offset);
  m[0] = 0; m[1] = -2; m[3] = (float)sj_mesh_u32(el, 0);
  m[4] = 3; m[5] = 0; m[7] = -1;
}

static uint32_t mesh_create(void *r, uint32_t fmt, uint32_t n, uint32_t stride,
                            const void *data, int shadow)
{
  const SjMeshVertex *v = data;
  if (mesh.group_size) {
    CHECK(n == mesh.group_size*3 && stride == 16 && !shadow);
    CHECK(n >= 6 && v[0].x == -4 && v[3].x == 1);
    if (n >= 9) CHECK(v[6].x == 6);
    if (mesh.invalid_upload) return UINT32_MAX;
    return 100 + ++mesh.uploads;
  }
  CHECK(r == mesh.renderer && fmt == 9 && stride == 16 && !shadow);
  CHECK(n == mesh.vertices_per_element*(mesh.frame[32]-mesh.hidden));
  CHECK(v[0].x == mesh.frame[32]-5 && v[0].y == 2 && v[n-mesh.vertices_per_element].x == -4);
  CHECK(v[0].u == mesh.expected_u && v[0].v == 0.75f);
  if (mesh.secondary_texture) CHECK(v[3].u == mesh.expected_u + 2.f);
  if (mesh.invalid_upload) return UINT32_MAX;
  return 100 + ++mesh.uploads;
}

static void mesh_release(void *manager, uint32_t id)
{
  CHECK(manager == mesh.buffer && id > 100);
  ++mesh.releases;
}

static void mesh_push(void *r, uint32_t slot, uint32_t n, const void *data)
{
  CHECK(r == mesh.renderer && slot == 11 && n == 3 && data && !mesh.depth);
  if (mesh.effects && mesh.effect_step < 6)
    memcpy(mesh.sent[mesh.effect_step], data, 3*sizeof(float));
  ++mesh.depth;
}

static void *mesh_colour(void *v) { return v; }
static void mesh_push_matrix(void *r, uint32_t slot, const void *data)
{
  CHECK(r == mesh.renderer && slot == 0 && data && mesh.depth == 1);
  if (mesh.effects && mesh.effect_step < 6)
    memcpy(mesh.matrices[mesh.effect_step], data, 16*sizeof(float));
  ++mesh.depth;
}

static void mesh_textures(void *build, void *r, uint32_t a, uint32_t b)
{
  CHECK(build == mesh.build && r == mesh.renderer && a == 1 && b == 2);
}

static void mesh_bind_texture(void *r, uint32_t slot, uint32_t texture)
{
  CHECK(r == mesh.renderer && slot < 8);
  if (slot < 8) mesh.slots[slot] = texture;
  if (mesh.secondary_texture) CHECK(slot == 1 && texture == mesh.secondary_texture);
  ++mesh.bindings;
}

static void mesh_filter(void *r, uint32_t slot, uint32_t min, uint32_t mag, uint32_t mip)
{
  CHECK(r == mesh.renderer && (slot == 1 || (slot >= 5 && slot <= 7)) && min == 1 && mag == 1 && mip == 2);
}

static void mesh_submit(void *r, const void *world, uint32_t first, uint32_t n, uint32_t mode)
{
  if (mesh.effects) {
    CHECK(mesh.depth == 2 && mesh.effect_step < 6 && mode == 6);
    if (mesh.effect_step < 6) {
      mesh.starts[mesh.effect_step] = first;
      mesh.counts[mesh.effect_step++] = n;
    }
  } else if (mesh.group_size) {
    CHECK(n == mesh.group_size*3 && mode == 6 && first == 0);
  } else if (mesh.segmented) {
    CHECK(mesh.depth == 2 && mode == 6);
    if (mesh.phase == 0) CHECK(first == 0 && n == 6);
    else CHECK(mesh.phase == 2 && first == 9 && n == 6);
    ++mesh.phase;
  } else CHECK(mesh.depth == 2 && !first && mode == 6 &&
               n == mesh.vertices_per_element*(mesh.frame[32]-mesh.hidden));
  CHECK(sj_mesh_u32(r, 0x14) == 100 + mesh.uploads);
  mesh.last_x = ((const float *)world)[3];
  ++mesh.submissions;
}

static void mesh_pop(void *r, uint32_t slot)
{
  CHECK(r == mesh.renderer && slot == (mesh.depth == 2 ? 0 : 11));
  --mesh.depth;
}

static void mesh_shutdown(void *r) { CHECK(r == mesh.renderer); }
static void mesh_unload(void *m, void *a) { CHECK(!m && (!a || a == mesh.owner || a == mesh.alias)); }
static void mesh_upload(void *build, void *r, int count, const float *raw)
{
  CHECK((build == mesh.build || build == mesh.replacement) &&
        r == mesh.renderer && count > 0 && raw == mesh.raw[0]);
  ((uint8_t *)build)[0x80] = 13;
}
static void *mesh_lookup(void *build, void *anim, void *r)
{
  CHECK(build == mesh.build && anim == mesh.frame && r == mesh.renderer);
  return anim;
}

static void mesh_capture(void)
{
  sj_mesh_upload_hook(mesh.build, mesh.renderer, 3, mesh.raw[0]);
}

static void mesh_original(void *r, const uint8_t *f,
  uintptr_t a3, uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7,
  uintptr_t a8, uintptr_t a9, uintptr_t a10, uintptr_t a11, uintptr_t a12,
  uintptr_t a13, uintptr_t a14, uintptr_t a15, uintptr_t a16, uintptr_t a17,
  uintptr_t a18, uintptr_t a19, uintptr_t a20, uintptr_t a21, uintptr_t a22,
  uintptr_t a23, uintptr_t a24, uintptr_t a25, uintptr_t a26)
{
  if (!a26 && mesh.group_size) {
    CHECK(!mesh.depth && f[32] == 1 && a13 && a14 && a15);
    ++mesh.fallback;
    ++*(uint32_t *)a23;
    return;
  }
  if (mesh.segmented) {
    CHECK(a3 == (uintptr_t)mesh.params && a16 == (uintptr_t)mesh.tint);
    CHECK(a18 == mesh.bloom && !mesh.depth);
    if (mesh.invalidate_pages && mesh.phase == 2) {
      CHECK(f != mesh.frame && f[32] == 2 && !mesh.bound);
      CHECK(sj_mesh_ptr(f, 24) == (uintptr_t)mesh.elements);
      CHECK(*(uint32_t *)a23 == 3 && g_mesh.newest->pins == 1);
      *(uint32_t *)a23 += 2;
      mesh.bound = mesh.build;
      ++mesh.phase;
      return;
    }
    CHECK(f != mesh.frame && f[32] == 1 && mesh.phase == 1);
    CHECK(sj_mesh_ptr(f, 24) == (uintptr_t)&mesh.elements[2]);
    CHECK(g_mesh.newest->pins == 1 && g_mesh_family && !mesh.depth);
    CHECK(*(uint32_t *)a23 == 2);
    if (mesh.invalidate_pages) {
      uintptr_t end = (uintptr_t)mesh.state + 8;
      memcpy(mesh.build+0x60, &end, sizeof(end));
    }
    ++mesh.phase;
    ++*(uint32_t *)a23;
    return;
  }
  CHECK(r == mesh.renderer && f == mesh.frame && !mesh.depth);
  CHECK(a3 && a4 && a5 && a6 && a7 && a8 && a9 && a10 && a16 && a22 && a23 && a26);
  if (a22 == 2 && (a21 == 6 || a21 == 7)) {
    ++mesh.fallback;
    return;
  }
  CHECK(!(a11 | a12 | a13 | a14 | a15 | a17 | a18 | a19 | a20 | a21 | a24 | a25));
  ++mesh.fallback;
}

/* Model the native child iterator. Its normal stride follows the extra
** distance returned by the hook, even when the native draw was used. */
static uint32_t mesh_walk_children(uint8_t *frame, const float *world, const float *parent,
                                   uintptr_t begin, uintptr_t end, uint32_t *drawn)
{
  uint32_t prepared = 0;
  uintptr_t c = begin;
  *drawn = 0;
  while (c < end) {
    uintptr_t extra = sj_draw_anim_frame_hook(mesh.renderer, frame, (uintptr_t)mesh.state,
        (uintptr_t)mesh.order, c+0x70, c+0x90, c+0xa8, (uintptr_t)mesh.build,
        (uintptr_t)&mesh.bound, (uintptr_t)world, 0, 0, (uintptr_t)parent,
        c+0x100, c+0x10c, c+0x1c, 0, 0, 0, 0, 8, 1, (uintptr_t)drawn, 0, UINT32_MAX, 0);
    ++prepared;
    CHECK(extra % 0x120 == 0 && extra <= 31*0x120 && extra <= end-c-0x120);
    c += 0x120 + extra;
  }
  CHECK(c == end);
  return prepared;
}

static void mesh_render(int expected)
{
  uint32_t submissions = mesh.submissions, fallback = mesh.fallback;
  mesh.bound = NULL;
  mesh.drawn = 0;
  mesh.effect_step = 0;
  sj_draw_anim_frame_hook(mesh.renderer, mesh.frame,
      (uintptr_t)mesh.params, (uintptr_t)mesh.order, (uintptr_t)mesh.state + 0x140,
      (uintptr_t)mesh.state + 0x160, (uintptr_t)mesh.state + 0x1e8,
      (uintptr_t)mesh.build, (uintptr_t)&mesh.bound, (uintptr_t)mesh.world,
      0, 0, 0, 0, 0, (uintptr_t)mesh.tint, 0, mesh.bloom, 0, 0, 0, mesh.passes,
      (uintptr_t)&mesh.drawn, 0, 0, (uintptr_t)mesh.frame);
  CHECK_EQ(mesh.submissions, submissions + expected + (mesh.segmented && !mesh.invalidate_pages));
  CHECK_EQ(mesh.draws, mesh.submissions);
  CHECK_EQ(mesh.fallback, fallback + !expected);
  CHECK_EQ(mesh.drawn, expected ? mesh.frame[32]-mesh.hidden : 0);
  CHECK_EQ(mesh.depth, 0);
  CHECK(mesh.bound == (expected ? mesh.build : NULL));
  if (expected) CHECK_EQ(sj_mesh_u32(mesh.renderer, 0x14), 13);
}

static void test_mesh_rectangles(void)
{
  SjMeshSource *src = calloc(1, sizeof(*src) + 6*sizeof(SjMeshVertex));
  SjMeshVertex box[2], q[6];
  float raw[36] = {0};
  uint32_t budget = 64;
  unsigned i;
  CHECK(src != NULL);
  if (!src) return;
  src->count = 18;
  src->vertices[0] = (SjMeshVertex){0, 0, 0, 1};
  src->vertices[1] = (SjMeshVertex){2.0015f, 4, .25f, .5f};
  src->vertices[2] = (SjMeshVertex){1.9985f, 1, .25f, .875f};
  src->vertices[3] = (SjMeshVertex){4, 3, .5f, .625f};
  src->vertices[4] = (SjMeshVertex){0, 0, .75f, 1};
  src->vertices[5] = (SjMeshVertex){1, 1, 1, .875f};
  CHECK(sj_mesh_rectangle(src, 0, 12, &budget, box));
  CHECK(box[0].x == 0 && box[0].y == 0 && box[0].u == 0 && box[0].v == 1);
  CHECK(box[1].x == 4 && box[1].y == 4 && box[1].u == .5f && box[1].v == .5f);
  sj_mesh_expand(q, box[0], box[1]);
  for (i = 0; i < 6; ++i) {
    raw[i*6] = q[i].x;
    raw[i*6+1] = q[i].y;
    raw[i*6+3] = q[i].u;
    raw[i*6+4] = q[i].v;
  }
  CHECK(sj_mesh_quads(raw, 6));
  raw[9] = .1f;
  CHECK(!sj_mesh_quads(raw, 6));
  src->vertices[2].u = .3f; /* Discontinuous mapping. */
  CHECK(!sj_mesh_rectangle(src, 0, 12, &budget, box));
  src->vertices[2].u = .25f;
  src->vertices[4].u = .375f; /* Another sprite inside the trimmed corner. */
  CHECK(!sj_mesh_rectangle(src, 0, 12, &budget, box));
  src->vertices[4].u = .75f;
  budget = 2;
  CHECK(!sj_mesh_rectangle(src, 0, 12, &budget, box));
  free(src);
}

static void mesh_pass(unsigned test, int skip)
{
  uint32_t fallback = mesh.fallback, draws = mesh.draws, drawn = 0;
  uint64_t skipped = g_mesh.skipped_colour_passes;
  void *bound = mesh.build;
  sj_draw_anim_frame_hook(mesh.renderer, mesh.frame, (uintptr_t)mesh.params,
      (uintptr_t)mesh.order, (uintptr_t)mesh.state + 0x140, (uintptr_t)mesh.state + 0x160,
      (uintptr_t)mesh.state + 0x1e8, (uintptr_t)mesh.build, (uintptr_t)&bound,
      (uintptr_t)mesh.world, 0, 0, 0, 0, 0, (uintptr_t)mesh.tint, 0, mesh.bloom,
      0, 0, test, 2, (uintptr_t)&drawn, 0, 0, (uintptr_t)mesh.frame);
  CHECK_EQ(mesh.draws, draws);
  CHECK_EQ(mesh.fallback, fallback + !skip);
  CHECK_EQ(g_mesh.skipped_colour_passes, skipped + skip);
  CHECK(!drawn && bound == mesh.build && !mesh.depth);
}

static void mesh_stencil_plan(void)
{
  SjMeshEntry e = {0};
  uint32_t lookups = mesh.lookups;
  e.key.count = 64;
  e.key.elements = (uintptr_t)mesh.elements;
  e.key.build = e.atlas[0] = (uintptr_t)mesh.build;
  e.span[0] = e.pages = 1;
  e.drawn = 63;
  CHECK(!sj_mesh_stencil_plan(&e)); /* hidden/missing range */
  e.drawn = 64;
  e.pages = e.span[0] = 3;
  CHECK(!sj_mesh_stencil_plan(&e));
  e.pages = e.span[0] = 1;
  g_mesh.stencil_bytes = SJ_STENCIL_PLAN_LIMIT;
  CHECK(!sj_mesh_stencil_plan(&e));
  g_mesh.stencil_bytes = 0;
  CHECK(sj_mesh_stencil_plan(&e));
  CHECK(sj_mesh_stencil_plan(&e)); /* hit */
  CHECK_EQ(mesh.lookups, lookups + 64);
  CHECK_EQ(g_mesh.stencil_bytes, 64*sizeof(SjStencilElement));
  if (e.stencil) {
    CHECK(e.stencil[0].m[3] == 63.f && e.stencil[63].m[3] == 0.f);
    CHECK(e.stencil[0].slot == 0 && e.stencil[0].first == 0 && e.stencil[0].n == 3);
  }
  sj_mesh_discard(&e);
  CHECK(!e.stencil && !g_mesh.stencil_bytes);
  {
    uint16_t ends[9] = {0, 3, 3, 3, 6, 9, 9, 12, 12};
    e.ends = ends;
    e.key.count = 9;
    e.drawn = 4;
    CHECK(sj_mesh_stencil_plan(&e));
    if (e.stencil) {
      CHECK(e.stencil[0].m[3] == 7.f && e.stencil[1].m[3] == 4.f);
      CHECK(e.stencil[2].m[3] == 3.f && e.stencil[3].m[3] == 1.f);
    }
    e.ends = NULL;
    sj_mesh_discard(&e);
    e.ends = ends;
    e.drawn = 3;
    CHECK(!sj_mesh_stencil_plan(&e));
    e.drawn = 5;
    CHECK(!sj_mesh_stencil_plan(&e));
    CHECK(!e.stencil && !g_mesh.stencil_bytes);
    memset(ends, 0, sizeof(ends));
    ends[8] = 3;
    e.drawn = 1;
    CHECK(sj_mesh_stencil_plan(&e));
    if (e.stencil) CHECK(e.stencil[0].m[3] == 0.f);
    e.ends = NULL;
    sj_mesh_discard(&e);
  }
  e.key.count = e.drawn = SJ_MESH_ELEMENTS;
  CHECK(sj_mesh_stencil_plan(&e));
  CHECK_EQ(g_mesh.stencil_bytes, SJ_MESH_ELEMENTS*sizeof(SjStencilElement));
  sj_mesh_discard(&e);
  CHECK(!g_mesh.stencil_bytes);
  mesh.lookups = lookups;
}

static void mesh_stencil_bounds(void)
{
  int box[] = {10,20,200,100}, clip[] = {110,70,60,40};
  unsigned i;
  g_stencil.drawn = 1;
  for (i = 0; i < 16; i += 5)
    g_stencil.projection[i] = g_stencil.view[i] = g_stencil.world[0][i] = 1;
  g_stencil.bounds[0][0] = g_stencil.bounds[0][1] = -.5f;
  g_stencil.bounds[0][2] = g_stencil.bounds[0][3] = .5f;
  g_stencil.floating = 1;
  CHECK(sj_stencil_bounds(box) && box[2] == 200 && box[3] == 100);
  g_stencil.floating = 0;
  g_stencil.world[0][15] = -1;
  CHECK(sj_stencil_bounds(box) && box[2] == 200 && box[3] == 100);
  g_stencil.world[0][15] = 1;
  CHECK(sj_stencil_bounds(box));
  CHECK(box[0] == 56 && box[1] == 41 && box[2] == 109 && box[3] == 59);
  CHECK(sj_stencil_intersect(box, clip));
  CHECK(box[0] == 110 && box[1] == 70 && box[2] == 55 && box[3] == 30);
  clip[0] = 165;
  CHECK(!sj_stencil_intersect(box, clip));
  memset(&g_stencil, 0, sizeof(g_stencil));
}

/* Eight hidden layers leave only the first visible element. The total
** count controls whether a mesh can be shared with the fade passes. */
static void mesh_sparse_fade(void)
{
  SjMeshKey key = g_mesh.newest->key;
  uint32_t lookups = mesh.lookups;
  for (unsigned i = 0; i < 8; ++i) key.hidden[i] = i + 1;
  for (unsigned mode = 0; mode < 4; ++mode) {
    g_mesh_stencil = mode & 1;
    g_mesh_composite = (mode >> 1) & 1;
    for (key.count = 8; key.count <= 9; ++key.count) {
      SjMeshBake bake = {0};
      key.hidden_count = key.count - 1;
      CHECK_EQ(sj_mesh_bake(&key, &bake), mode && key.count == 9 ? 3 : 0);
      CHECK_EQ(bake.drawn, 1);
      CHECK_EQ(bake.ends[key.count-2], 0);
      CHECK_EQ(bake.ends[key.count-1], 3);
      CHECK(bake.pinned[0] != NULL);
      if (bake.pinned[0]) sj_source_drop(bake.pinned[0]);
    }
  }
  g_mesh_stencil = g_mesh_composite = 0;
  mesh.lookups = lookups;
}

static void mesh_stencil_passes(void)
{
  static const unsigned fields[] = {0x2c, 0x11c, 0x11d, 0x13d, 0x140, 0x16c, 0x170, 0x174, 0x938};
  uint8_t *r = mesh.renderer, *children = mesh.state + 0x1e8;
  float params[] = {1.f, .5f, 0.f};
  unsigned i;
  r[0x11d] = 1;
  r[0x140] = 8;
  r[0x174] = 2;
  /* The frame count selects the pass. Visible IDs saturate at 255. */
  CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 8));
  CHECK(sj_mesh_stencil_pass(r, params, children, 0, 9));
  CHECK(sj_mesh_stencil_pass(r, params, children, 0, 64));
  CHECK(sj_mesh_stencil_pass(r, params, children, 0, 254));
  CHECK(sj_mesh_stencil_pass(r, params, children, 0, 255));
  CHECK(sj_mesh_stencil_pass(r, params, children, 0, 512));
  CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 513));
  CHECK_EQ(sj_stencil_ref(2), 2);
  CHECK_EQ(sj_stencil_ref(254), 254);
  CHECK_EQ(sj_stencil_ref(255), 255);
  CHECK_EQ(sj_stencil_ref(256), 255);
  CHECK_EQ(sj_stencil_ref(513), 255);
  CHECK(!sj_mesh_stencil_pass(r, params, children, 1, 64));
  CHECK(!sj_mesh_stencil_pass(NULL, params, children, 0, 64));
  CHECK(!sj_mesh_stencil_pass(r, NULL, children, 0, 64));
  CHECK(!sj_mesh_stencil_pass(r, params, NULL, 0, 64));
  for (i = 0; i < sizeof(fields)/sizeof(fields[0]); ++i) {
    r[fields[i]] ^= 1;
    CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 64));
    r[fields[i]] ^= 1;
  }
  params[0] = .5f;
  CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 64));
  params[0] = params[2] = 1.f;
  CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 64));
  params[2] = 0.f;
  children[16] = 1;
  CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 64));
  children[16] = 0;
  g_mesh.renderer = NULL;
  CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 64));
  g_mesh.renderer = r;
  g_mesh.stock_world = 0;
  CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 64));
  g_mesh.stock_world = 1;
  r[0x11d] = r[0x140] = r[0x174] = 0;
}

static void mesh_composite_passes(void)
{
  static const unsigned fields[] = {0x2c, 0x11c, 0x11d, 0x120, 0x13d, 0x140, 0x16c, 0x170, 0x174, 0x938};
  uint8_t *r = mesh.renderer, *children = mesh.state + 0x1e8;
  float params[] = {0.f, .5f, 0.f};
  unsigned i;
  r[0x11c] = 1;
  r[0x140] = 8;
  CHECK(!sj_mesh_composite_pass(r, params, children, 0, 8));
  CHECK(sj_mesh_composite_pass(r, params, children, 0, 9));
  CHECK(sj_mesh_composite_pass(r, params, children, 0, 512));
  CHECK(!sj_mesh_composite_pass(r, params, children, 0, 513));
  CHECK(!sj_mesh_composite_pass(r, params, children, 1, 9));
  CHECK(!sj_mesh_composite_pass(NULL, params, children, 0, 9));
  CHECK(!sj_mesh_composite_pass(r, NULL, children, 0, 9));
  CHECK(!sj_mesh_composite_pass(r, params, NULL, 0, 9));
  for (i = 0; i < sizeof(fields)/sizeof(fields[0]); ++i) {
    r[fields[i]] ^= 1;
    CHECK(!sj_mesh_composite_pass(r, params, children, 0, 9));
    r[fields[i]] ^= 1;
  }
  for (i = 0; i <= 2; i += 2) {
    params[i] = 1.f;
    CHECK(!sj_mesh_composite_pass(r, params, children, 0, 9));
    params[i] = 0.f;
  }
  children[16] = 1;
  CHECK(!sj_mesh_composite_pass(r, params, children, 0, 9));
  children[16] = 0;
  g_stencil.first_error = 0x502;
  CHECK(!sj_mesh_composite_pass(r, params, children, 0, 9));
  g_stencil.first_error = 0;
  g_mesh.renderer = NULL;
  CHECK(!sj_mesh_composite_pass(r, params, children, 0, 9));
  g_mesh.renderer = r;
  g_mesh.stock_world = 0;
  CHECK(!sj_mesh_composite_pass(r, params, children, 0, 9));
  g_mesh.stock_world = 1;
  r[0x11c] = r[0x140] = 0;
}

static void mesh_colour_passes(void)
{
  static const unsigned fields[] = {0x2c, 0x120, 0x13d, 0x16c, 0x170, 0x174, 0x938};
  unsigned i;
  uintptr_t manager = (uintptr_t)mesh.renderer;
  memcpy(mesh.renderer + 0x1b8, &manager, sizeof(manager));
  mesh.renderer[0x938] = 2;
  mesh.renderer[0x120] = 3;
  mesh.renderer[0x200 + 0xec] = 5;
  g_mesh.checked_program = 5;
  g_mesh.checked_generation = g_mesh_generation;
  g_mesh.stock_world = 1;
  mesh_stencil_passes();
  mesh_composite_passes();
  {
    uint8_t tint[80], copy[80];
    memset(tint, 0x5a, sizeof(tint));
    tint[7] = 102;
    tint[14] = 0;
    sj_mesh_full_colour(copy, tint);
    CHECK(copy[7] == 255 && copy[14] == 1);
    CHECK(tint[7] == 102 && !tint[14]);
    CHECK(!memcmp(copy, tint, 7) && !memcmp(copy+8, tint+8, 6));
  }
  mesh_stencil_plan();
  mesh_stencil_bounds();
  mesh_sparse_fade();
  g_mesh_skip_transparent = 0;
  mesh_pass(6, 0);
  g_mesh_skip_transparent = 1;
  mesh_pass(7, 0); /* Never skip the stencil writer. */
  mesh_pass(6, 1);
  for (i = 0; i < sizeof(fields)/sizeof(fields[0]); ++i) {
    mesh.renderer[fields[i]] ^= 1;
    mesh_pass(6, 0);
    mesh.renderer[fields[i]] ^= 1;
  }
  mesh.tint[0] = 1;
  mesh_pass(6, 0);
  mesh.tint[0] = 0;
  mesh.params[0] = 1;
  mesh_pass(6, 0);
  mesh.params[0] = 0;
  mesh.params[2] = 1;
  mesh_pass(6, 0);
  mesh.params[2] = 0;
  mesh.bloom = 1;
  mesh_pass(6, 0);
  mesh.bloom = 0;
  mesh.state[0x1f8] = 1; /* A child may be visible. */
  mesh_pass(6, 0);
  mesh.state[0x1f8] = 0;
  mesh.state[0x170] = 33;
  mesh_pass(6, 0);
  mesh.state[0x170] = 0;
  g_mesh.stock_world = 0;
  mesh_pass(6, 0);
  memset(mesh.renderer + 0x1b8, 0, sizeof(manager));
  g_mesh_skip_transparent = 0;
}

static void mesh_vertex_limits(void)
{
  static const unsigned dx[6] = {0,1,0,1,1,0}, dy[6] = {0,0,1,0,1,1};
  uint32_t i, uploads = mesh.uploads;
  uint64_t rejected = g_mesh.rejected;
  /* 254 copies of 43 adjacent strips exactly fill the input budget. */
  mesh.range[3] = 258;
  memcpy(mesh.buffer + 8, &mesh.range[3], sizeof(uint32_t));
  mesh.vertices_per_element = 6;
  mesh.expected_u = .25f;
  for (i = 0; i < mesh.range[3]; ++i) {
    unsigned x = i/6 + dx[i%6], y = dy[i%6];
    mesh.raw[i][0] = 1.f + x;
    mesh.raw[i][1] = 2.f + y;
    mesh.raw[i][3] = .25f + x/128.f;
    mesh.raw[i][4] = .75f - y/128.f;
    mesh.raw[i][5] = 0;
  }
  mesh.frame[32] = 254;
  CHECK_EQ(mesh.frame[32]*mesh.range[3], SJ_MESH_INPUT_VERTICES);
  sj_mesh_upload_hook(mesh.build, mesh.renderer, mesh.range[3], mesh.raw[0]);
  mesh_render(1); mesh_render(1);
  CHECK_EQ(mesh.uploads, uploads + 1);
  CHECK_EQ(g_mesh.newest->vertices, 254*6);
  mesh.frame[32] = 255;
  mesh_render(0); /* Input overflow even though the simplified output fits. */
  mesh.frame[32] = 32;
  CHECK(mesh.frame[32]*mesh.range[3] > SJ_MESH_VERTICES);
  mesh.raw[6][0] = mesh.raw[8][0] = mesh.raw[11][0] = 2.5f;
  sj_mesh_upload_hook(mesh.build, mesh.renderer, mesh.range[3], mesh.raw[0]);
  mesh_render(0); /* Compact strips with inconsistent UV mapping. */
  mesh.raw[8][0] = 2.f;
  sj_mesh_upload_hook(mesh.build, mesh.renderer, mesh.range[3], mesh.raw[0]);
  mesh_render(0); /* Unpacked triangle stream. */
  CHECK_EQ(g_mesh.rejected, rejected + 3);
  CHECK_EQ(mesh.uploads, uploads + 1);
}

static void test_anim_mesh_cache(void)
{
  unsigned i;
  g_sj_test_qpc_override = 1;
  g_qpc_freq = MOCK_QPC_FREQ;
  g_mesh_api = (SjMeshRenderer){mesh_can_upload, mesh_resource, mesh_symbol, mesh_matrix, mesh_create,
      mesh_release, mesh_push, mesh_colour, mesh_push_matrix, mesh_textures,
      mesh_submit, mesh_pop, &mesh.shader, &mesh.tick, &mesh.draws, mesh_bind_texture, mesh_filter,
      &mesh.bloom_shader};
  g_mesh_fast = mesh_lookup;
  g_mesh_upload = mesh_upload;
  g_mesh_shutdown = mesh_shutdown;
  g_mesh_unload = mesh_unload;
  g_orig_draw_anim_frame = mesh_original;
  mesh.shader = 3;
  mesh.passes = 1;
  memset(mesh.order, 0xff, sizeof(mesh.order));
  for (i = 0; i < SJ_MESH_ELEMENTS; ++i) {
    mesh.elements[i][0] = i;
    mesh.elements[i][4] = 42;
  }
  mesh.vertices_per_element = mesh.range[3] = 3;
  mesh.raw[0][0] = 1;
  mesh.raw[0][1] = 2;
  mesh.raw[0][2] = 99; /* z is not part of POS2D_UV */
  mesh.raw[0][3] = mesh.expected_u = 0.25f;
  mesh.raw[0][4] = 0.75f;
#define PUT_PTR(base, off, val) do { uintptr_t p_ = (uintptr_t)(val); \
  memcpy((base) + (off), &p_, sizeof(p_)); } while (0)
  PUT_PTR(mesh.frame, 24, mesh.elements);
  PUT_PTR(mesh.renderer, 0x1a8, mesh.buffer);
  PUT_PTR(mesh.build, 0x58, mesh.state);
  PUT_PTR(mesh.build, 0x60, mesh.state + 4);
  PUT_PTR(mesh.owner, 0x50, mesh.build);
  PUT_PTR(mesh.alias, 0x50, mesh.build);
  PUT_PTR(mesh.build, 0, mesh.owner);
#undef PUT_PTR
  mesh.buffer[8] = 3;
  mesh.buffer[12] = 16;
  mesh.buffer[20] = 9;
  mesh.renderer[0x2c] = 3;
  mesh.frame[32] = 33;
  CHECK(sj_mesh_fast_hook(mesh.build, mesh.frame, mesh.renderer) == mesh.frame);
  mesh_capture();
  CHECK(!g_source_bytes);
  g_mesh_enabled = 1;
  CHECK(!sj_mesh_fast_hook(mesh.build, mesh.frame, mesh.renderer));
  mesh_render(0); /* Missing upload, no native CPU shadow. */
  mesh.lookups = 0;
  mesh_capture();
  CHECK(g_source_bytes == sizeof(SjMeshSource) + 3*sizeof(SjMeshVertex));
  mesh.raw[0][3] = 0.5f; /* The input can be reused immediately. */
  mesh.frame[32] = 1;
  mesh_render(0);
  mesh.frame[32] = 33;
  mesh_render(1);
  mesh.world[3] = 75;
  mesh_render(1);
  CHECK(mesh.last_x == 75 && mesh.uploads == 1 && mesh.lookups == 33);
  CHECK(g_mesh.hits == 1 && g_mesh.saved == 64);
  mesh_colour_passes();
  mesh.bloom_shader = 16;
  mesh.renderer[0x2c] = 16;
  mesh_render(1);
  CHECK(mesh.uploads == 1 && g_mesh.hits == 2 && mesh.renderer[0x2c] == 16);
  mesh.renderer[0x2c] = 3;

  /* Re-check mutable state even when the exact same key is warm. */
  mesh.passes = 2; mesh_render(0); mesh.passes = 1;
  mesh.order[0] = 1; mesh_render(0); mesh.order[0] = UINT32_MAX;
  mesh.state[0x170] = 1; mesh_render(0); mesh.state[0x170] = 0;
  mesh.state[0x1f8] = 1; mesh_render(0); mesh.state[0x1f8] = 0;
  mesh.state[0x88] = 1; mesh_render(0); mesh.state[0x88] = 0;
  mesh.shader = 4; mesh_render(0); mesh.shader = 3;
  mesh.queued = 1; mesh_render(0); mesh.queued = 0;
  mesh_render(1);
  CHECK_EQ(mesh.uploads, 1);

  sj_mesh_unload_hook(NULL, NULL);
  g_mesh.spent = g_qpc_freq;
  mesh_render(0);
  ++mesh.tick;
  mesh_render(1);
  CHECK_EQ(mesh.uploads, 2);
  sj_mesh_unload_hook(NULL, NULL);
  mesh.range[2] = UINT32_MAX;
  mesh_render(0);
  mesh_render(0);
  CHECK_EQ(g_mesh.rejected, 1);
  mesh.range[2] = 0;
  sj_mesh_unload_hook(NULL, NULL);
  mesh.range[5] = 3; mesh_render(0); mesh.range[5] = 0;
  sj_mesh_unload_hook(NULL, NULL);
  mesh.invalid_upload = 1; mesh_render(0); mesh.invalid_upload = 0;
  mesh_render(1);
  for (i = 0; i < SJ_MESH_WAYS; ++i) {
    sj_mesh_unload_hook(NULL, NULL);
    mesh_render(1);
  }
  CHECK(mesh.releases > 0);
  mesh.expected_u = 0.5f;
  mesh_capture(); /* Same Build, frame, VBO ID and vertex count, new UV. */
  mesh_render(1);
  mesh.frame[32] = 32; mesh_render(1);
  mesh.frame[32] = 2; mesh_render(1);
  sj_mesh_unload_hook(NULL, mesh.alias);
  CHECK(g_source_bytes > 0);
  mesh_render(1);
  sj_mesh_unload_hook(NULL, mesh.owner);
  CHECK(!g_source_bytes);
  mesh_render(0);
  mesh.raw[0][5] = 1; /* Atlas index changes packed U. */
  mesh_capture(); mesh_render(0);
  mesh.raw[0][5] = 0;
  mesh.buffer[8] = 4;
  mesh_capture(); mesh_render(0);
  mesh.buffer[8] = 3;
  sj_mesh_upload_hook(mesh.build, mesh.renderer, INT_MAX, mesh.raw[0]);
  CHECK(!g_source_bytes && g_source_skipped == 1);
  mesh_render(0);
  mesh_capture(); mesh_render(1);
  CHECK_EQ(g_mesh.gpu_bytes, g_mesh.live * 6u * sizeof(SjMeshVertex));
  {
    uint8_t head[0xb0] = {0}, one[0xb0] = {0}, two[0xb0] = {0};
    uint32_t uploads = mesh.uploads;
#define STORE_PTR(base, off, val) do { uintptr_t p_ = (uintptr_t)(val); \
  memcpy((base) + (off), &p_, sizeof(p_)); } while (0)
    mesh.secondary_texture = 71;
    memcpy(mesh.replacement, mesh.build, sizeof(mesh.build));
    STORE_PTR(mesh.replacement, 0x58, &mesh.secondary_texture);
    STORE_PTR(mesh.replacement, 0x60, &mesh.secondary_texture + 1);
    mesh.replacement[0xa8] = 1;
    sj_mesh_upload_hook(mesh.replacement, mesh.renderer, 3, mesh.raw[0]);
    STORE_PTR(mesh.state, 0x168, head);
    STORE_PTR(head, 8, one);
    STORE_PTR(one, 0, head);
    STORE_PTR(one, 16, head);
    STORE_PTR(one, 0x80, mesh.replacement);
    one[0x18] = 43;
    one[0x98] = 55;
    one[0x28] = 0x10;
    mesh.state[0x170] = 1;
    mesh.elements[0][4] = 43;
    mesh_render(1); mesh_render(1);
    CHECK(mesh.uploads == uploads + 1 && mesh.bindings == 2 && g_mesh.dual == 2);
    one[0x98] = 56;
    mesh_render(1);
    CHECK_EQ(mesh.uploads, uploads + 2);
    g_mesh_symbol_effects = 0;
    one[0x28] |= 8; mesh_render(0); one[0x28] = 0x10;
    g_mesh_symbol_effects = 1;
    STORE_PTR(one, 16, two);
    STORE_PTR(two, 0, head);
    STORE_PTR(two, 16, head);
    STORE_PTR(two, 0x80, mesh.third);
    two[0x18] = 44;
    two[0x98] = 57;
    two[0x28] = 0x10;
    mesh.state[0x170] = 2;
    mesh.frame[32] = 3;
    mesh.elements[1][4] = 43;
    mesh.elements[0][4] = 44;
    mesh_render(0); mesh_render(0);
    CHECK(g_mesh.over_limit == 1 && mesh.uploads == uploads+2 && mesh.bindings == 3);
    mesh.state[0x170] = 0;
    mesh.elements[0][4] = mesh.elements[1][4] = 42;
    mesh.frame[32] = 2;
    mesh.secondary_texture = 0;
    mesh_capture();
    mesh_render(1);
    uploads = mesh.uploads;
    g_sj_test_qpc_now += 59*g_qpc_freq;
    ++mesh.tick;
    mesh_render(1);
    CHECK_EQ(mesh.uploads, uploads);
    mesh.shader = 4;
    g_sj_test_qpc_now += 2*g_qpc_freq;
    for (i = 0; i < 16; ++i) { ++mesh.tick; mesh_render(0); }
    CHECK(g_mesh.expired && mesh.uploads == mesh.releases+1);
    g_sj_test_qpc_now += 60*g_qpc_freq;
    for (i = 0; i < 16; ++i) { ++mesh.tick; mesh_render(0); }
    CHECK_EQ(mesh.uploads, mesh.releases);
    mesh.shader = 3;
    mesh_render(1);
    CHECK_EQ(mesh.uploads, uploads+1);
    {
      uint32_t layers[3][4] = {{2}, {0x1d298b03}, {0}};
      mesh.frame[32] = 4;
      mesh.elements[1][0] = 0x1d298b03; /* SNOW */
      mesh_capture();
      STORE_PTR(mesh.state, 0x148, layers);
      STORE_PTR(mesh.state, 0x150, layers+2);
      uploads = mesh.uploads;
      mesh.hidden = 2;
      mesh_render(1); mesh_render(1);
      CHECK_EQ(mesh.uploads, uploads + 1);
      layers[1][0]++; /* Same vector, SNOW now visible. */
      mesh.hidden = 1;
      mesh_render(1);
      CHECK_EQ(mesh.uploads, uploads + 2);
      layers[0][0] = 5;
      mesh.hidden = 0;
      mesh_render(1);
      CHECK_EQ(mesh.uploads, uploads + 3);
      layers[1][0] = 1; /* Unsorted. */
      mesh_render(0);
      layers[0][0] = 0;
      layers[1][0] = 2;
      layers[2][0] = 3;
      STORE_PTR(mesh.state, 0x150, layers+3);
      mesh_render(0); /* Single visible element. */
      STORE_PTR(mesh.state, 0x150, layers);
      STORE_PTR(one, 16, head);
      mesh.state[0x170] = 1;
      mesh.elements[1][4] = 43;
      one[0x28] = 0x19; /* Hidden even with other effect bits. */
      mesh_capture();
      mesh.hidden = 1;
      mesh_render(1); mesh_render(1);
      one[0x28] = 0x18; /* Independent tint on a replacement Build. */
      mesh.effects = 1;
      mesh.tint[0] = mesh.tint[5] = mesh.tint[10] = mesh.tint[15] = 1;
      mesh.tint[3] = 3;
      {
        const float local[16] = {2,0,0,1, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        memcpy(one+0x2c, local, sizeof(local));
      }
      mesh.hidden = 0;
      mesh_render(3);
      CHECK(mesh.starts[0] == 0 && mesh.counts[0] == 6);
      CHECK(mesh.starts[1] == 6 && mesh.counts[1] == 3 && mesh.starts[2] == 9);
      CHECK(mesh.matrices[0][3] == 3 && mesh.matrices[1][3] == 7 && mesh.matrices[2][3] == 3);
      uploads = mesh.uploads;
      {
        float scale = 4;
        memcpy(one+0x2c, &scale, sizeof(scale));
        mesh_render(3);
        CHECK(mesh.matrices[1][3] == 13 && mesh.uploads == uploads);
        scale = 2;
        memcpy(one+0x2c, &scale, sizeof(scale));
      }
      one[0x28] = 0x1e;
      one[0x29] = 192;
      mesh.params[0] = 7.f;
      mesh.params[1] = .25f;
      mesh.params[2] = 1.f;
      mesh.bloom = 1;
      mesh.renderer[0x2c] = 16;
      mesh_render(3);
      CHECK(mesh.sent[1][0] == 7 && mesh.sent[1][1] == 192.f/255.f && mesh.sent[1][2] == 0);
      CHECK(mesh.sent[2][1] == .25f && mesh.sent[2][2] == 1 && mesh.matrices[1][3] == 7);
      mesh.bloom = 0;
      mesh.renderer[0x2c] = 3;
      one[0x28] = 0x16;
      one[0x29] = 1; /* Below the base light. No redundant split. */
      mesh_render(1);
      CHECK(mesh.sent[0][1] == .25f && mesh.sent[0][2] == 1);
      one[0x29] = 255;
      mesh_render(3);
      CHECK(mesh.sent[1][1] == 1 && mesh.sent[1][2] == 1 && mesh.matrices[1][3] == 3);
      CHECK_EQ(mesh.uploads, uploads);
      mesh.effects = 0;
      one[0x28] = 0x10;
      mesh_render(1);
      CHECK_EQ(mesh.uploads, uploads);
      one[0x28] = 0x20;
      mesh_render(0); /* Unknown flag. */
      mesh.effects = 1;
      STORE_PTR(one, 16, two);
      STORE_PTR(two, 16, head);
      mesh.state[0x170] = 2;
      mesh.elements[2][4] = 44;
      one[0x28] = two[0x28] = 4;
      one[0x29] = two[0x29] = 128;
      mesh_capture();
      mesh_render(3);
      CHECK(mesh.starts[1] == 3 && mesh.counts[1] == 6 && mesh.sent[1][1] == 128.f/255.f);
      uploads = mesh.uploads;
      two[0x29] = 200;
      mesh_render(4);
      CHECK(mesh.sent[1][1] == 200.f/255.f && mesh.sent[2][1] == 128.f/255.f);
      mesh.params[1] = 1;
      mesh_render(1);
      CHECK_EQ(mesh.uploads, uploads);
      memset(mesh.params, 0, sizeof(mesh.params));
      mesh.effects = 0;
      mesh.elements[2][4] = 42;
      STORE_PTR(one, 16, head);
      mesh.state[0x170] = 0;
      mesh.elements[1][4] = 42;
      STORE_PTR(mesh.state, 0x148, NULL);
      STORE_PTR(mesh.state, 0x150, NULL);
    }
    {
      uint8_t node[0x50] = {0}, parent[0x50] = {0}, siblings[34][0x120] = {{0}};
      SjMeshFamily family = {mesh.state+0x1e8, 0, 0};
      unsigned before;
      STORE_PTR(mesh.state, 0x1f0, parent);
      STORE_PTR(parent, 8, node);
      STORE_PTR(node, 0, parent);
      STORE_PTR(node, 16, parent);
      STORE_PTR(node, 0x30, siblings);
      STORE_PTR(node, 0x38, siblings+3);
      node[0x18] = 43;
      mesh.state[0x1f8] = 1;
      mesh.elements[2][4] = 43;
      mesh.frame[32] = 5;
      mesh.segmented = 1;
      mesh_capture();
      mesh_render(1);
      CHECK_EQ(mesh.phase, 3);
      CHECK(!g_mesh.newest->pins && !g_mesh_family && !g_mesh_depth);
      before = mesh.uploads;
      mesh.phase = mesh.segmented = 0;
      node[0x18] = 46;
      mesh_render(1); /* Changing the attachment reuses the same VBO. */
      CHECK_EQ(mesh.uploads, before);
      node[0x18] = 43;
      mesh.segmented = 1;
      mesh_render(1);
      CHECK(mesh.phase == 3 && mesh.uploads == before);
      mesh.phase = 0;
      /* An illuminated, tinted anchor stays in the native loop. Its child
      ** receives the original params and tint, even on a failed rebind. */
      mesh.state[0x170] = 1;
      one[0x28] = 0x0e;
      one[0x29] = 255;
      mesh.params[1] = .25f;
      mesh.params[2] = 1.f;
      mesh.bloom = 1;
      mesh_render(1);
      CHECK(mesh.phase == 3 && mesh.uploads == before);
      CHECK(mesh.params[1] == .25f && mesh.params[2] == 1.f && mesh.tint[3] == 3);
      mesh.phase = 0;
      mesh.invalidate_pages = 1;
      mesh_render(1); /* Child changed the atlas. Only the suffix returns to DST. */
      CHECK(mesh.phase == 3 && mesh.uploads == before);
      CHECK(!g_mesh.newest->pins && !g_mesh_family && !g_mesh_depth);
      mesh.state[0x170] = 0;
      mesh.bloom = 0;
      memset(mesh.params, 0, sizeof(mesh.params));
      STORE_PTR(mesh.build, 0x60, mesh.state+4);
      mesh.invalidate_pages = 0;
      mesh.segmented = 0;
      for (i = 0; i < 34; ++i) {
        unsigned j;
        for (j = 0xc0; j <= 0xf0; j += 16) memset(siblings[i]+j, 0xff, 4);
        siblings[i][0x100] = (uint8_t)i;
      }
      g_mesh_family = &family;
      CHECK_EQ(sj_mesh_siblings(siblings[0]), 3);
      CHECK_EQ(sj_mesh_siblings(siblings[1]), 2);
      CHECK_EQ(sj_mesh_siblings(siblings[2]), 0);
      {
        float world[16] = {1,0,0,8, 0,1,0,10, 0,0,1,0, 0,0,0,1};
        float parent_m[16] = {1,0,0,1, 0,1,0,2, 0,0,1,0, 0,0,0,1};
        uint8_t child_frame[40];
        uint32_t pass, child_drawn;
        memcpy(child_frame, mesh.frame, sizeof(child_frame));
        child_frame[32] = 1;
        mesh.group_size = 3;
        for (i = 0; i < 34; ++i) {
          float x = (float)i*5;
          memcpy(siblings[i]+0x100, &x, sizeof(x));
          STORE_PTR(siblings[i], 8, mesh.build);
        }
        before = mesh.uploads;
        g_mesh_depth = 1;
        for (pass = 0; pass < 2; ++pass) {
          uint32_t submissions = mesh.submissions;
          g_mesh_child_advance = pass;
          CHECK_EQ(mesh_walk_children(child_frame, world, parent_m, (uintptr_t)siblings,
                                      (uintptr_t)(siblings+3), &child_drawn), pass ? 1 : 3);
          CHECK_EQ(mesh.submissions, submissions+1);
          CHECK(child_drawn == 3 && !family.skip && g_mesh_depth == 1);
          CHECK(mesh.last_x == 9+pass && g_mesh_family == &family);
          ++world[3];
        }
        CHECK_EQ(mesh.uploads, before+1);
        CHECK(g_mesh.sibling_groups == 2 && g_mesh.siblings == 6);
        CHECK_EQ(g_mesh.skipped_preparations, 2);
        {
          /* Two adjacent groups on one anchor, plus one dissimilar tail. */
          uint32_t fallback = mesh.fallback, submissions = mesh.submissions;
          uint64_t skipped = g_mesh.skipped_preparations;
          for (i = 15; i < 30; ++i) {
            siblings[i][0x18] = 1;
            memcpy(siblings[i]+0x100, siblings[i-15]+0x100, 8);
          }
          STORE_PTR(node, 0x38, siblings+31);
          mesh.group_size = 15;
          CHECK_EQ(mesh_walk_children(child_frame, world, parent_m, (uintptr_t)siblings,
                                      (uintptr_t)(siblings+31), &child_drawn), 3);
          CHECK_EQ(child_drawn, 31);
          CHECK_EQ(mesh.submissions, submissions+2);
          CHECK_EQ(mesh.fallback, fallback+1);
          CHECK_EQ(g_mesh.skipped_preparations, skipped+28);
          CHECK(!family.skip && g_mesh_depth == 1 && g_mesh_family == &family);
          for (i = 15; i < 30; ++i) siblings[i][0x18] = 0;
          mesh.group_size = 32;
          STORE_PTR(node, 0x38, siblings+33);
          CHECK_EQ(mesh_walk_children(child_frame, world, parent_m, (uintptr_t)siblings,
                                      (uintptr_t)(siblings+33), &child_drawn), 2);
          CHECK_EQ(child_drawn, 33);
          CHECK_EQ(mesh.fallback, fallback+2);
          CHECK_EQ(g_mesh.skipped_preparations, skipped+59);
          STORE_PTR(node, 0x38, siblings+34);
          CHECK_EQ(sj_mesh_siblings(siblings[0]), 32);
          CHECK_EQ(sj_mesh_siblings(siblings[32]), 2);
          /* An unconfirmed group cannot advance even by a single record. */
          STORE_PTR(node, 0x38, siblings+2);
          mesh.group_size = 2;
          g_mesh.spent = g_qpc_freq;
          CHECK_EQ(mesh_walk_children(child_frame, world, parent_m, (uintptr_t)siblings,
                                      (uintptr_t)(siblings+2), &child_drawn), 2);
          g_mesh.spent = 0;
          mesh.invalid_upload = 1;
          CHECK_EQ(mesh_walk_children(child_frame, world, parent_m, (uintptr_t)siblings,
                                      (uintptr_t)(siblings+2), &child_drawn), 2);
          mesh.invalid_upload = 0;
          CHECK_EQ(mesh.fallback, fallback+6);
          CHECK_EQ(g_mesh.skipped_preparations, skipped+59);
          CHECK_EQ(mesh_walk_children(child_frame, world, parent_m, (uintptr_t)siblings,
                                      (uintptr_t)(siblings+2), &child_drawn), 1);
          CHECK_EQ(child_drawn, 2);
          CHECK_EQ(g_mesh.skipped_preparations, skipped+60);
          CHECK(!family.skip && g_mesh_depth == 1 && g_mesh_family == &family);
          STORE_PTR(node, 0x38, siblings+3);
        }
        g_mesh_child_advance = 0;
        mesh.group_size = 0;
        g_mesh_depth = 0;
        {
          /* Differences in time, colour, nested state, depth, filtering,
          ** lighting, mirroring or frame limits must end a run. */
          static const unsigned field[] = {0x14,0x1c,0xa0,0xb8,0x108,0x114,0x115,
                                           0x117,0x118,0x119,0x11b};
          for (i = 0; i < sizeof(field)/sizeof(field[0]); ++i) {
            siblings[1][field[i]] ^= 1;
            CHECK_EQ(sj_mesh_siblings(siblings[0]), 0);
            siblings[1][field[i]] ^= 1;
          }
          CHECK_EQ(sj_mesh_siblings(siblings[0]), 3);
          STORE_PTR(node, 0x38, siblings[3]+1);
          CHECK_EQ(sj_mesh_siblings(siblings[0]), 0);
          STORE_PTR(node, 0x38, siblings+3);
        }
      }
      siblings[2][0x11b] = 1;
      CHECK_EQ(sj_mesh_siblings(siblings[0]), 2);
      siblings[1][0x18] = 1;
      CHECK_EQ(sj_mesh_siblings(siblings[0]), 0);
      CHECK_EQ(sj_mesh_sibling_count(family.map, (uintptr_t)siblings+1), 0);
      g_mesh_family = NULL;
      mesh.state[0x1f8] = 0;
      STORE_PTR(mesh.state, 0x1f0, NULL);
      mesh.elements[2][4] = 42;
      mesh.frame[32] = 4;
    }
    {
      uint32_t textures[] = {60,61,62,63,64,65};
      SjMeshEntry e = {0};
      SjMeshBake bake = {0};
      STORE_PTR(mesh.build, 0x58, textures);
      STORE_PTR(mesh.build, 0x60, textures+2);
      mesh.raw[0][5] = 1;
      mesh_capture(); mesh_render(0); /* A triangle cannot span pages. */
      mesh.raw[1][5] = mesh.raw[2][5] = 1;
      mesh.expected_u = 2.5f;
      mesh_capture(); mesh_render(1); mesh_render(1);
      STORE_PTR(mesh.build, 0x60, textures+1);
      mesh_render(0); /* Recheck page count on a hit. */
      STORE_PTR(mesh.build, 0x60, textures+6);
      mesh_render(0);
      STORE_PTR(mesh.build, 0x60, textures+2);
      STORE_PTR(mesh.replacement, 0x58, textures+2);
      STORE_PTR(mesh.replacement, 0x60, textures+5);
      CHECK_EQ(sj_mesh_sampler(&bake, (uintptr_t)mesh.build), 0);
      CHECK_EQ(sj_mesh_sampler(&bake, (uintptr_t)mesh.replacement), 2);
      CHECK_EQ(sj_mesh_sampler(&bake, (uintptr_t)mesh.replacement), 2);
      CHECK_EQ(bake.pages, 5);
      STORE_PTR(mesh.third, 0x58, textures+5);
      STORE_PTR(mesh.third, 0x60, textures+6);
      CHECK(sj_mesh_sampler(&bake, (uintptr_t)mesh.third) < 0);
      memcpy(e.atlas, bake.atlas, sizeof(e.atlas));
      memcpy(e.span, bake.span, sizeof(e.span));
      e.pages = bake.pages;
      CHECK(sj_mesh_bind_pages(&e, mesh.renderer, &mesh.bound, 1, 2));
      CHECK(mesh.slots[5] == 62 && mesh.slots[6] == 63 && mesh.slots[7] == 64);
      CHECK(!mesh.slots[2] && !mesh.slots[3] && !mesh.slots[4]);
      textures[4] = UINT32_MAX;
      CHECK(!sj_mesh_bind_pages(&e, mesh.renderer, &mesh.bound, 1, 2));
      sj_source_drop(bake.pinned[0]);
      sj_source_drop(bake.pinned[2]);
      STORE_PTR(mesh.build, 0x60, textures+4);
      mesh_capture();
      mesh_render(0); /* Shader unavailable, no partial submission. */
      CHECK_EQ(g_mesh.wide_fallback, 1);
      STORE_PTR(mesh.build, 0x60, textures+1);
      mesh_vertex_limits();
    }
#undef STORE_PTR
  }
  sj_mesh_shutdown_hook(mesh.renderer);
  CHECK(!g_source_bytes);
  CHECK(!g_mesh.sets && !g_mesh.oldest && !g_mesh.newest && !g_mesh.gpu_bytes);
  CHECK_EQ(mesh.releases, mesh.uploads);
  CHECK(!g_mesh.renderer);
  g_mesh_enabled = 0;
  g_orig_draw_anim_frame = NULL;
}

static void test_mesh_capacity(void)
{
  unsigned i;
  uint32_t vertices = SJ_MESH_VERTICES/2;
  uint32_t bytes = vertices * sizeof(SjMeshVertex);
  uint32_t count = SJ_MESH_GPU_LIMIT / bytes;
  SjMeshEntry *items = calloc(count, sizeof(*items));
  CHECK_EQ(sj_mesh_capacity(NULL), SJ_MESH_DEFAULT_ENTRIES);
  CHECK_EQ(sj_mesh_capacity("512"), 512);
  CHECK_EQ(sj_mesh_capacity("4096"), 4096);
  CHECK_EQ(sj_mesh_capacity("8192"), 8192);
  CHECK_EQ(sj_mesh_capacity("8192x"), SJ_MESH_DEFAULT_ENTRIES);
  CHECK_EQ(sj_mesh_capacity("0"), SJ_MESH_DEFAULT_ENTRIES);
  CHECK(items && count > 512);
  if (!items) return;
  g_mesh.renderer = mesh.renderer;
  g_mesh.manager = mesh.buffer;
  g_mesh_api.release = mesh_release;
  g_mesh.now = sj_qpc_now();
  g_qpc_freq = MOCK_QPC_FREQ;
  for (i = 0; i < count; ++i) {
    items[i].vbo = 101 + i;
    items[i].vertices = vertices;
    ++g_mesh.live;
    g_mesh.gpu_bytes += bytes;
    sj_mesh_touch(&items[i]);
  }
  sj_mesh_touch(&items[0]);
  CHECK(g_mesh.newest == items && g_mesh.oldest == items+1);
  items[1].pins = 1;
  CHECK(!sj_mesh_make_room(vertices, sj_qpc_now()));
  CHECK(items[1].vertices == vertices && g_mesh.live == count);
  items[1].pins = 0;
  CHECK(sj_mesh_make_room(vertices, sj_qpc_now()));
  CHECK_EQ(g_mesh.budget_evictions, 1);
  CHECK_EQ(g_mesh.gpu_bytes, (count-1)*bytes);
  CHECK(!items[1].age && !items[1].vertices && items[0].vertices);
  CHECK(g_mesh.oldest == items+2 && !items[2].older);
  CHECK(!sj_mesh_make_room(SJ_MESH_VERTICES+1, sj_qpc_now()));
  g_sj_test_qpc_now += (SJ_MESH_IDLE_SECONDS + 1)*g_qpc_freq;
  g_mesh.tick = mesh.tick - 1;
  sj_mesh_maintain(mesh.renderer);
  CHECK_EQ(g_mesh.expired, 32);
  CHECK_EQ(g_mesh.live, count-33);
  while (g_mesh.oldest) sj_mesh_discard(g_mesh.oldest);
  CHECK(!g_mesh.gpu_bytes && !g_mesh.live && !g_mesh.newest);
  free(items);
  memset(&g_mesh, 0, sizeof(g_mesh));
}

static void test_mesh_children(void)
{
  float world[] = {1,0,0,10, 0,1,0,20, 0,0,1,30, 0,0,0,1};
  float parent[] = {0,-2,0,1, 3,0,0,2, 0,0,1,3, 0,0,0,1};
  float shift[] = {4,5,6}, out[16];
  uint8_t group[3][0x120] = {{0}};
  SjMeshKey a = {0}, b = {0};
  sj_mesh_child_world(out, world, parent, shift);
  CHECK(out[3] == 1 && out[7] == 34 && out[11] == 39);
  CHECK(out[1] == -2 && out[4] == 3);
  memcpy(group[1]+0x100, shift, 8);
  sj_mesh_child_key(&a, group[0], 3);
  memcpy(group[1]+0x100, shift+1, 8);
  sj_mesh_child_key(&b, group[0], 3);
  CHECK(a.variant != b.variant && a.xy[1][0] == 4 && b.xy[1][0] == 5);
  g_mesh.scratch[0] = (SjMeshVertex){1,2,.5f,1};
  g_mesh.scratch[1] = (SjMeshVertex){3,4,.25f,1};
  CHECK_EQ(sj_mesh_expand_children(&a, 2), 6);
  CHECK(g_mesh.scratch[2].x == 5 && g_mesh.scratch[2].y == 7);
  CHECK(g_mesh.scratch[3].x == 7 && g_mesh.scratch[3].u == .25f);
  CHECK(g_mesh.scratch[5].x == 3 && g_mesh.scratch[5].y == 4);
  CHECK_EQ(sj_mesh_expand_children(&a, SJ_MESH_VERTICES), 0);
  CHECK_EQ(sj_mesh_page_limit("2"), 2);
  CHECK_EQ(sj_mesh_page_limit("4"), 4);
  CHECK_EQ(sj_mesh_page_limit("6"), 5);
  CHECK_EQ(sj_mesh_page_limit(NULL), 5);
}

/* Run the actual installer against an isolated image, including page protection.
** A signature failure in either half must leave the other half untouched. */
static void test_renderbuffer_release(void)
{
  const size_t len = sizeof(sj_primary_release);
  uint8_t expected[sizeof(sj_primary_release)];
  uintptr_t saved_base = g_opt_exe_base;
  uint8_t *image = VirtualAlloc(NULL, 0x540000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
  uint8_t *site;
  uintptr_t *retire;
  MEMORY_BASIC_INFORMATION info;
  DWORD old;
  size_t i;
  CHECK(image != NULL);
  if (!image) return;
  g_opt_exe_base = (uintptr_t)image;
  site = image + 0x3369;
  retire = (uintptr_t *)(image + 0x53e360);
  *retire = (uintptr_t)(image + 0x37f7d0);
  memcpy(site, sj_primary_release, len);
  for (i = 0; i < sizeof(sj_renderbuffer_checks)/sizeof(sj_renderbuffer_checks[0]); ++i)
    memcpy(image + sj_renderbuffer_checks[i].rva, sj_renderbuffer_checks[i].sig, 16);
  for (i = 0; i < len; ++i) {
    site[i] ^= 1;
    CHECK(!sj_install_renderbuffer_release());
    site[i] ^= 1;
    CHECK(!memcmp(site, sj_primary_release, len));
  }
  ++*retire;
  CHECK(!sj_install_renderbuffer_release());
  CHECK(!memcmp(site, sj_primary_release, len));
  --*retire;
  for (i = 0; i < sizeof(sj_renderbuffer_checks)/sizeof(sj_renderbuffer_checks[0]); ++i) {
    uint8_t *p = image + sj_renderbuffer_checks[i].rva;
    *p ^= 1;
    CHECK(!sj_install_renderbuffer_release());
    CHECK(!memcmp(site, sj_primary_release, len));
    *p ^= 1;
  }

  /* Only the direct deletes change. Manager calls, invalidations and the
  ** shared destructor must be identical, even after a second install. */
  CHECK_EQ(len, 102);
  memcpy(expected, site, len);
  memset(expected + (0x337b - 0x3369), 0x90, 5);
  memset(expected + (0x33ae - 0x3369), 0x90, 5);
  CHECK(VirtualProtect(site, len, PAGE_EXECUTE_READ, &old));
  CHECK(sj_install_renderbuffer_release());
  CHECK(VirtualQuery(site, &info, sizeof(info)) == sizeof(info));
  CHECK_EQ(info.Protect, PAGE_EXECUTE_READ);
  CHECK(!memcmp(site, expected, len));
  CHECK(!sj_install_renderbuffer_release());
  CHECK(!memcmp(site, expected, len));
  for (i = 0; i < sizeof(sj_renderbuffer_checks)/sizeof(sj_renderbuffer_checks[0]); ++i)
    CHECK(!memcmp(image + sj_renderbuffer_checks[i].rva, sj_renderbuffer_checks[i].sig, 16));
  g_opt_exe_base = saved_base;
  CHECK(VirtualFree(image, 0, MEM_RELEASE));
}

int main(void)
{
  printf("=== StarveJIT Win64 Client NetPace, PhysDefer and AnimMeshCache ===\n");
  RUN_TEST(test_atomic_construct_serialize_starvejit10);
  RUN_TEST(test_phys_defer_budgeted_wake_and_fifo);
  RUN_TEST(test_phys_defer_mid_wake_mutations);
  RUN_TEST(test_packet_boundary_pacing_multi_burst);
  RUN_TEST(test_cumulative_budget_medium_and_non_construct);
  RUN_TEST(test_zero_starvation_without_update_gc);
  RUN_TEST(test_exemptions_and_theplayer_nil_flush);
  RUN_TEST(test_teardown_safety);
  RUN_TEST(test_truncated_flow_and_secondary_peer);
  RUN_TEST(test_budget_zero_and_phys_defer_off);
  RUN_TEST(test_anim_mesh_cache);
  RUN_TEST(test_mesh_rectangles);
  RUN_TEST(test_mesh_children);
  RUN_TEST(test_mesh_capacity);
  RUN_TEST(test_renderbuffer_release);

  if (g_test_L) {
    sj_dst_opt_win64_on_lua_close(g_test_L);
    lua_close(g_test_L);
    g_test_L = NULL;
  }
  free(g_fake_exe_base);
  g_fake_exe_base = NULL;

  printf("Summary: %d tests, %d assertions, %d failures\n",
         g_tests_run, g_assertions, g_failures);
  return g_failures ? 1 : 0;
}
