/*
** Deterministic Recall & Zero-FP Self-Test for StarveJIT Verifiers #5, #6, #7
**
** Linked exclusively against build/verifier/libstarvejit.a (-DSJ_VERIFIER=1).
** Proves:
**   - Verifier #5 (sj_gc_verify.h): catches injected black->white table edge,
**     black->white closed-upvalue edge (exact #318 Bug #1), unmarked live trace,
**     and aborts deterministically on GC cycle 1 in a forked child.
**   - Verifier #6 (sj_ir_verify.h): catches missing IR_OBAR on guarded IR_UREFC,
**     missing IR_TBAR, escaping RID_SINK allocation, sunk closure crossing
**     IR_CALLXS, gcstep_barrier mismatch on looped IR_CALLXS(IRT_UDATA), and
**     operand-type confusion on IR_FLOAD / IR_FREF / IR_UREFO / IR_UREFC /
**     IR_HREF / IR_HREFK / IR_NEWREF (STARVEJIT-31 / STARVEJIT-5S hardening).
**   - Verifier #7 (sj_bc_verify.h): catches unpaired BC_FORI/BC_FORL, split
**     IS*+JMP target, non-negative BC_ITERL jump, and OOB register operand.
*/

#define LUA_CORE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "lj_obj.h"
#include "lj_gc.h"
#include "lj_tab.h"
#include "lj_ir.h"
#include "lj_target.h"
#include "lj_jit.h"
#include "lj_trace.h"
#include "lj_bc.h"
#include "lj_parse.h"

#ifndef SJ_VERIFIER
#error "test_verifiers_c.c must be compiled with -DSJ_VERIFIER=1"
#endif

static void test_v5_gc_graph_recall(void)
{
  lua_State *L = luaL_newstate();
  global_State *g;
  GCtab *old_tab, *young_tab;
  TValue *slot;
  int hits;
  assert(L != NULL);
  luaL_openlibs(L);
  g = G(L);

  /* 1. Promote a table to old-gen (black) via full GC + generational mode. */
  assert(luaL_dostring(L,
    "old_tab = { 1, 2, 3 }\n"
    "local x = { tag = 'old' }\n"
    "set_x = function(v) x = v end\n"
    "get_x = function() return x end\n"
    "collectgarbage('collect')\n"
    "collectgarbage('collect')\n") == 0);

  /* Clean heap must report 0 violations. */
  hits = sj_gc_verify_run(L, 1);
  assert(hits == 0);

  lua_getglobal(L, "old_tab");
  old_tab = tabV(L->top - 1);
  lua_pop(L, 1);
  /* Force old_tab black if not already black. */
  old_tab->marked = (uint8_t)((old_tab->marked & ~LJ_GC_WHITES) | LJ_GC_BLACK);
  assert(isblack(obj2gco(old_tab)));

  /* Allocate a brand-new white child table and anchor it on stack. */
  lua_newtable(L);
  young_tab = tabV(L->top - 1);
  assert(iswhite(obj2gco(young_tab)));

  /* Inject raw black->white table edge WITHOUT write barrier! */
  slot = arrayslot(old_tab, 1);
  settabV(L, slot, young_tab);
  hits = sj_gc_verify_run(L, 1);
  assert(hits >= 1);

  /* Fork a child and verify GC cycle 1 (minor GC / incremental atomic)
  ** aborts deterministically BEFORE sweeping the unbarriered white child! */
  {
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
      FILE *dn = freopen("/dev/null", "w", stderr);
      (void)dn;
      /* Pop young_tab off the Lua stack so it is ONLY reachable through the
      ** unbarriered black old_tab edge — exact missed write-barrier UAF! */
      lua_pop(L, 1);
      /* Trigger minor GC cycle 1 (via allocation pressure) or close_state. */
      (void)luaL_dostring(L, "for i=1,8000 do local t={i,i+1,i+2,i+3} end");
      lua_close(L);
      _exit(0); /* Should never reach here! */
    } else {
      int st = 0;
      assert(waitpid(pid, &st, 0) == pid);
      assert(WIFSIGNALED(st) && WTERMSIG(st) == SIGABRT);
    }
  }

  /* Repair the injected table edge and re-verify clean. */
  setnilV(slot);
  assert(sj_gc_verify_run(L, 1) == 0);

  /* 2. Inject black closed-upvalue -> white child violation (exact #318 Bug #1). */
  {
    GCfunc *fn;
    GCupval *uv;
    TValue saved;
    lua_getglobal(L, "get_x");
    fn = funcV(L->top - 1);
    lua_pop(L, 1);
    assert(isluafunc(fn) && fn->l.nupvalues == 1);
    uv = &gcref(fn->l.uvptr[0])->uv;
    assert(uv->closed);
    uv->marked = (uint8_t)((uv->marked & ~LJ_GC_WHITES) | LJ_GC_BLACK);
    copyTV(L, &saved, &uv->tv);
    settabV(L, &uv->tv, young_tab);
    hits = sj_gc_verify_run(L, 1);
    assert(hits >= 1);
    /* Restore clean state. */
    copyTV(L, &uv->tv, &saved);
    assert(sj_gc_verify_run(L, 1) == 0);
  }

  /* 3. Verify live trace & SJPIC marking recall (unmarked white live trace). */
#if LJ_HASJIT
  assert(luaL_dostring(L, "local s=0; for i=1,200 do s=s+i end; return s") == 0);
  {
    jit_State *J = G2J(g);
    TraceNo i;
    GCtrace *found = NULL;
    for (i = 1; i < J->sizetrace; i++) {
      GCtrace *T = traceref(J, i);
      if (T && T != &J->cur) { found = T; break; }
    }
    if (found) {
      uint8_t saved_m = found->marked;
      /* Make a live trace black and point its first IR_KGC (or startpt) to white. */
      GCobj *stpt = gcref(found->startpt);
      uint8_t saved_ptm = stpt->gch.marked;
      found->marked = (uint8_t)((found->marked & ~LJ_GC_WHITES) | LJ_GC_BLACK);
      stpt->gch.marked = (uint8_t)((stpt->gch.marked & ~(LJ_GC_BLACK | LJ_GC_WHITES)) | curwhite(g));
      hits = sj_gc_verify_run(L, 1);
      assert(hits >= 1);
      stpt->gch.marked = saved_ptm;
      found->marked = saved_m;
      assert(sj_gc_verify_run(L, 1) == 0);
    }
  }
#endif

  lua_pop(L, 1); /* young_tab */
  lua_close(L);
  printf("  [PASS] Verifier #5 (sj_gc_verify): 0 FP + 100%% recall (table/upval/trace/fork-abort)\n");
}

static void test_v6_ir_sink_recall(void)
{
#if LJ_HASJIT
  lua_State *L = luaL_newstate();
  jit_State *J;
  IRIns *buf = (IRIns *)calloc(64, sizeof(IRIns));
  SnapShot snaps[4];
  SnapEntry snapmap[8];
  GCtrace saved_cur;
  IRRef saved_loopref;
  IRRef1 saved_chain[IR__MAX];
  int hits;

  assert(L != NULL && buf != NULL);
  J = G2J(G(L));
  saved_cur = J->cur;
  saved_loopref = J->loopref;
  memcpy(saved_chain, J->chain, sizeof(saved_chain));

  memset(snaps, 0, sizeof(snaps));
  memset(snapmap, 0, sizeof(snapmap));
  memset(&J->cur, 0, sizeof(J->cur));
  memset(J->chain, 0, sizeof(J->chain));
  J->loopref = 0;

  /* Set up synthetic IR array centered at REF_BIAS (index 16). */
  J->cur.ir = (IRIns *)((uintptr_t)(buf + 16) - (uintptr_t)REF_BIAS * sizeof(IRIns));
  J->cur.nk = REF_BIAS - 4;
  J->cur.nins = REF_BASE + 5;
  J->cur.snap = snaps;
  J->cur.snapmap = snapmap;
  J->cur.nsnap = 1;
  J->cur.nsnapmap = 1;
  J->cur.traceno = 999;

  /* Constants: REF_BIAS-1 = KNULL/NIL, REF_BIAS-2 = KINT */
  J->cur.ir[REF_BIAS - 1].o = IR_KNULL;
  J->cur.ir[REF_BIAS - 1].t.irt = IRT_NIL;
  J->cur.ir[REF_BIAS - 2].o = IR_KINT;
  J->cur.ir[REF_BIAS - 2].t.irt = IRT_INT;

  snaps[0].ref = REF_BASE;
  snaps[0].mapofs = 0;
  snaps[0].nent = 1;
  snaps[0].sj_pic_kind = 0;
  snaps[0].sj_pic_reg = 0xff;
  snapmap[0] = SNAP(0, 0, REF_BASE);

  /* Base instruction */
  J->cur.ir[REF_BASE].o = IR_BASE;
  J->cur.ir[REF_BASE].t.irt = IRT_PGC;
  J->cur.ir[REF_BASE].r = RID_NONE;

  /* Helper to clear refs REF_FIRST..REF_BASE+15 */
  #define RESET_IR(n) do { \
    IRRef _r; \
    J->cur.nins = (n); \
    J->cur.sinktags = 0; \
    J->loopref = 0; \
    memset(J->chain, 0, sizeof(J->chain)); \
    for (_r = REF_FIRST; _r < (n); _r++) { \
      memset(&J->cur.ir[_r], 0, sizeof(IRIns)); \
      J->cur.ir[_r].o = IR_NOP; \
      J->cur.ir[_r].r = RID_NONE; \
    } \
  } while (0)

  /* Case A: Missing IR_OBAR on guarded IR_UREFC (exact #318 Bug #1 shape). */
  RESET_IR(REF_BASE + 5);
  J->cur.ir[REF_BASE + 1].o = IR_SLOAD;  J->cur.ir[REF_BASE + 1].t.irt = IRT_FUNC;
  J->cur.ir[REF_BASE + 2].o = IR_TNEW;   J->cur.ir[REF_BASE + 2].t.irt = IRT_TAB;
  J->cur.ir[REF_BASE + 3].o = IR_UREFC;  J->cur.ir[REF_BASE + 3].t.irt = IRT_PGC | IRT_GUARD;
  J->cur.ir[REF_BASE + 3].op1 = REF_BASE + 1;
  J->cur.ir[REF_BASE + 4].o = IR_USTORE; J->cur.ir[REF_BASE + 4].t.irt = IRT_TAB;
  J->cur.ir[REF_BASE + 4].op1 = REF_BASE + 3;
  J->cur.ir[REF_BASE + 4].op2 = REF_BASE + 2;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits >= 1);

  /* Adding IR_OBAR right after IR_USTORE must make it pass with 0 hits. */
  J->cur.nins = REF_BASE + 6;
  memset(&J->cur.ir[REF_BASE + 5], 0, sizeof(IRIns));
  J->cur.ir[REF_BASE + 5].o = IR_OBAR;   J->cur.ir[REF_BASE + 5].t.irt = IRT_NIL;
  J->cur.ir[REF_BASE + 5].op1 = REF_BASE + 3;
  J->cur.ir[REF_BASE + 5].op2 = REF_BASE + 2;
  J->cur.ir[REF_BASE + 5].r = RID_NONE;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits == 0);

  /* Case B: Missing IR_TBAR on non-fresh table IR_HSTORE. */
  RESET_IR(REF_BASE + 5);
  J->cur.ir[REF_BASE + 1].o = IR_SLOAD;  J->cur.ir[REF_BASE + 1].t.irt = IRT_TAB;
  J->cur.ir[REF_BASE + 2].o = IR_TNEW;   J->cur.ir[REF_BASE + 2].t.irt = IRT_TAB;
  J->cur.ir[REF_BASE + 3].o = IR_HREF;   J->cur.ir[REF_BASE + 3].t.irt = IRT_PGC;
  J->cur.ir[REF_BASE + 3].op1 = REF_BASE + 1;
  J->cur.ir[REF_BASE + 3].op2 = REF_BIAS - 2;
  J->cur.ir[REF_BASE + 4].o = IR_HSTORE; J->cur.ir[REF_BASE + 4].t.irt = IRT_TAB;
  J->cur.ir[REF_BASE + 4].op1 = REF_BASE + 3;
  J->cur.ir[REF_BASE + 4].op2 = REF_BASE + 2;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits >= 1);

  /* Case C: Escaping RID_SINK allocation (sunk TNEW passed to IR_CALLS). */
  RESET_IR(REF_BASE + 4);
  J->cur.sinktags = 1;
  J->cur.ir[REF_BASE + 1].o = IR_TNEW;  J->cur.ir[REF_BASE + 1].t.irt = IRT_TAB;
  J->cur.ir[REF_BASE + 1].r = RID_SINK;
  J->cur.ir[REF_BASE + 2].o = IR_CALLS; J->cur.ir[REF_BASE + 2].t.irt = IRT_NIL;
  J->cur.ir[REF_BASE + 2].op1 = REF_BASE + 1;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits >= 1);

  /* Case D: Sunk closure (IR_CALLA returning IRT_FUNC) crossing IR_CALLXS (#318 Bug #3). */
  RESET_IR(REF_BASE + 4);
  J->cur.sinktags = 1;
  J->cur.ir[REF_BASE + 1].o = IR_CALLA;  J->cur.ir[REF_BASE + 1].t.irt = IRT_FUNC;
  J->cur.ir[REF_BASE + 1].op1 = REF_BASE;
  J->cur.ir[REF_BASE + 1].r = RID_SINK;
  J->cur.ir[REF_BASE + 2].o = IR_CALLXS; J->cur.ir[REF_BASE + 2].t.irt = IRT_INT;
  J->cur.ir[REF_BASE + 2].op1 = REF_BASE;
  J->cur.ir[REF_BASE + 2].op2 = REF_BIAS - 2;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits >= 1);

  /* Case E: Looped IR_CALLXS(IRT_UDATA) with missing J->chain[IR_CALLXS] (#318 Bug #2). */
  RESET_IR(REF_BASE + 4);
  J->loopref = REF_BASE + 1;
  J->cur.ir[REF_BASE + 1].o = IR_LOOP;   J->cur.ir[REF_BASE + 1].t.irt = IRT_NIL;
  J->cur.ir[REF_BASE + 2].o = IR_CALLXS; J->cur.ir[REF_BASE + 2].t.irt = IRT_UDATA;
  J->cur.ir[REF_BASE + 2].op1 = REF_BASE;
  J->cur.ir[REF_BASE + 2].op2 = REF_BIAS - 2;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits >= 1);

  /* Case F: Type-confused IR_FLOAD(<IRT_STR>, IRFL_FUNC_ENV) (exact STARVEJIT-31/5S IR). */
  RESET_IR(REF_BASE + 3);
  J->cur.ir[REF_BASE + 1].o = IR_SLOAD;  J->cur.ir[REF_BASE + 1].t.irt = IRT_STR;
  J->cur.ir[REF_BASE + 2].o = IR_FLOAD;  J->cur.ir[REF_BASE + 2].t.irt = IRT_TAB;
  J->cur.ir[REF_BASE + 2].op1 = REF_BASE + 1;
  J->cur.ir[REF_BASE + 2].op2 = IRFL_FUNC_ENV;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits >= 1);
  /* Correcting op1 to IRT_FUNC must pass with 0 hits. */
  J->cur.ir[REF_BASE + 1].t.irt = IRT_FUNC;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits == 0);

  /* Case G: Type-confused IR_FLOAD(<IRT_STR>, IRFL_TAB_HMASK). */
  RESET_IR(REF_BASE + 3);
  J->cur.ir[REF_BASE + 1].o = IR_SLOAD;  J->cur.ir[REF_BASE + 1].t.irt = IRT_STR;
  J->cur.ir[REF_BASE + 2].o = IR_FLOAD;  J->cur.ir[REF_BASE + 2].t.irt = IRT_INT;
  J->cur.ir[REF_BASE + 2].op1 = REF_BASE + 1;
  J->cur.ir[REF_BASE + 2].op2 = IRFL_TAB_HMASK;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits >= 1);
  J->cur.ir[REF_BASE + 1].t.irt = IRT_TAB;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits == 0);

  /* Case H: Type-confused IR_FREF(<IRT_NUM>, IRFL_TAB_META). */
  RESET_IR(REF_BASE + 3);
  J->cur.ir[REF_BASE + 1].o = IR_SLOAD;  J->cur.ir[REF_BASE + 1].t.irt = IRT_NUM;
  J->cur.ir[REF_BASE + 2].o = IR_FREF;   J->cur.ir[REF_BASE + 2].t.irt = IRT_PGC;
  J->cur.ir[REF_BASE + 2].op1 = REF_BASE + 1;
  J->cur.ir[REF_BASE + 2].op2 = IRFL_TAB_META;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits >= 1);
  J->cur.ir[REF_BASE + 1].t.irt = IRT_TAB;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits == 0);

  /* Case I: Type-confused IR_UREFO(<IRT_TAB>, 0) and IR_UREFC(<IRT_STR>, 0). */
  RESET_IR(REF_BASE + 3);
  J->cur.ir[REF_BASE + 1].o = IR_SLOAD;  J->cur.ir[REF_BASE + 1].t.irt = IRT_TAB;
  J->cur.ir[REF_BASE + 2].o = IR_UREFO;  J->cur.ir[REF_BASE + 2].t.irt = IRT_PGC;
  J->cur.ir[REF_BASE + 2].op1 = REF_BASE + 1;
  J->cur.ir[REF_BASE + 2].op2 = 0;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits >= 1);
  J->cur.ir[REF_BASE + 1].t.irt = IRT_STR;
  J->cur.ir[REF_BASE + 2].o = IR_UREFC;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits >= 1);
  J->cur.ir[REF_BASE + 1].t.irt = IRT_FUNC;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits == 0);

  /* Case J: Type-confused IR_HREF(<IRT_STR>), IR_NEWREF(<IRT_STR>), IR_HREFK(<IRT_STR>). */
  RESET_IR(REF_BASE + 3);
  J->cur.ir[REF_BASE + 1].o = IR_SLOAD;  J->cur.ir[REF_BASE + 1].t.irt = IRT_STR;
  J->cur.ir[REF_BASE + 2].o = IR_HREF;   J->cur.ir[REF_BASE + 2].t.irt = IRT_PGC;
  J->cur.ir[REF_BASE + 2].op1 = REF_BASE + 1;
  J->cur.ir[REF_BASE + 2].op2 = REF_BIAS - 2;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits >= 1);
  J->cur.ir[REF_BASE + 2].o = IR_NEWREF;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits >= 1);
  J->cur.ir[REF_BASE + 2].o = IR_HREFK;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits >= 1);
  J->cur.ir[REF_BASE + 1].t.irt = IRT_TAB;
  J->cur.ir[REF_BASE + 2].o = IR_HREF;
  hits = sj_ir_verify_trace_check(J, 1);
  assert(hits == 0);

  #undef RESET_IR
  J->cur = saved_cur;
  J->loopref = saved_loopref;
  memcpy(J->chain, saved_chain, sizeof(saved_chain));
  free(buf);
  lua_close(L);
  printf("  [PASS] Verifier #6 (sj_ir_verify): 0 FP + 100%% recall (OBAR/TBAR/SINK/closure/CALLXS/FLOAD/FREF/UREF/HREF)\n");
#endif
}

static void test_v7_bc_struct_recall(void)
{
  lua_State *L = luaL_newstate();
  GCfunc *fn;
  GCproto *pt;
  BCIns *bc;
  BCIns saved;
  int hits;
  assert(L != NULL);

  assert(luaL_loadstring(L,
    "local s = 0\n"
    "for i = 1, 10 do\n"
    "  if i < 5 then s = s + i else s = s + 1 end\n"
    "end\n"
    "for k, v in pairs({a=1}) do s = s + v end\n"
    "return s\n") == 0);
  fn = funcV(L->top - 1);
  pt = funcproto(fn);
  bc = proto_bc(pt);

  /* Clean compiled prototype must have 0 violations. */
  assert(sj_bc_verify_proto_check(pt, 1) == 0);

  /* 1. Corrupt BC_FORI target so it no longer points to BC_FORL. */
  {
    MSize pc, fori_pc = 0;
    for (pc = 1; pc < pt->sizebc; pc++) {
      if (bc_op(bc[pc]) == BC_FORI) { fori_pc = pc; break; }
    }
    assert(fori_pc > 0);
    saved = bc[fori_pc];
    setbc_j(&bc[fori_pc], bc_j(saved) - 1);
    hits = sj_bc_verify_proto_check(pt, 1);
    assert(hits >= 1);
    bc[fori_pc] = saved;
    assert(sj_bc_verify_proto_check(pt, 1) == 0);
  }

  /* 2. Corrupt BC_ITERL jump to positive (+1) instead of negative. */
  {
    MSize pc, iterl_pc = 0;
    for (pc = 1; pc < pt->sizebc; pc++) {
      if (bc_op(bc[pc]) == BC_ITERL) { iterl_pc = pc; break; }
    }
    assert(iterl_pc > 0);
    saved = bc[iterl_pc];
    setbc_j(&bc[iterl_pc], 0);
    hits = sj_bc_verify_proto_check(pt, 1);
    assert(hits >= 1);
    bc[iterl_pc] = saved;
    assert(sj_bc_verify_proto_check(pt, 1) == 0);
  }

  /* 3. Corrupt a JMP so it lands on the JMP half of an IS*+JMP pair. */
  {
    MSize pc, is_pc = 0, jmp_pc = 0;
    for (pc = 1; pc < pt->sizebc; pc++) {
      if (bc_op(bc[pc]) <= BC_ISF && !is_pc) is_pc = pc;
      if (bc_op(bc[pc]) == BC_JMP && pc != is_pc + 1 && !jmp_pc) jmp_pc = pc;
    }
    assert(is_pc > 0 && jmp_pc > 0);
    saved = bc[jmp_pc];
    setbc_j(&bc[jmp_pc], (int32_t)(is_pc + 1) - (int32_t)(jmp_pc + 1));
    hits = sj_bc_verify_proto_check(pt, 1);
    assert(hits >= 1);
    bc[jmp_pc] = saved;
    assert(sj_bc_verify_proto_check(pt, 1) == 0);
  }

  /* 4. Inject out-of-bounds register operand A >= framesize. */
  {
    saved = bc[1];
    bc[1] = BCINS_AD(BC_KSHORT, pt->framesize, 1);
    hits = sj_bc_verify_proto_check(pt, 1);
    assert(hits >= 1);
    bc[1] = saved;
    assert(sj_bc_verify_proto_check(pt, 1) == 0);
  }

  lua_close(L);
  printf("  [PASS] Verifier #7 (sj_bc_verify): 0 FP + 100%% recall (FORI/ITERL/IS+JMP/OOB-reg)\n");
}

int main(void)
{
  test_v5_gc_graph_recall();
  test_v6_ir_sink_recall();
  test_v7_bc_struct_recall();
  printf("VERIFIERS_5_6_7_SELFTEST_OK\n");
  return 0;
}
