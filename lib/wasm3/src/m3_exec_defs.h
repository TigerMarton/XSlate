//
//  m3_exec_defs.h
//
//  Created by Steven Massey on 5/1/19.
//  Copyright © 2019 Steven Massey. All rights reserved.
//

#ifndef m3_exec_defs_h
#define m3_exec_defs_h

#include "m3_core.h"

d_m3BeginExternC

#define m3MemData(mem)              (u8*)(((M3MemoryHeader*)(mem))+1)
#define m3MemRuntime(mem)           (((M3MemoryHeader*)(mem))->runtime)
#define m3MemInfo(mem)              (((M3MemoryHeader*)(mem))->memory)

#define d_m3BaseOpSig               pc_t _pc, m3stack_t _sp, M3MemoryHeader * _mem, m3reg_t _r0
#define d_m3BaseOpArgs              _sp, _mem, _r0
#define d_m3BaseOpAllArgs           _pc, _sp, _mem, _r0
#define d_m3BaseOpDefaultArgs       0
#define d_m3BaseClearRegisters      _r0 = 0;
#define d_m3BaseCstr                ""

#define d_m3ExpOpSig(...)           d_m3BaseOpSig, __VA_ARGS__
#define d_m3ExpOpArgs(...)          d_m3BaseOpArgs, __VA_ARGS__
#define d_m3ExpOpAllArgs(...)       d_m3BaseOpAllArgs, __VA_ARGS__
#define d_m3ExpOpDefaultArgs(...)   d_m3BaseOpDefaultArgs, __VA_ARGS__
#define d_m3ExpClearRegisters(...)  d_m3BaseClearRegisters; __VA_ARGS__

#if d_m3HasFloat
#  define d_m3OpSig                 d_m3ExpOpSig            (f64 _fp0)
#  define d_m3OpArgs                d_m3ExpOpArgs           (_fp0)
#  define d_m3OpAllArgs             d_m3ExpOpAllArgs        (_fp0)
#  define d_m3OpDefaultArgs         d_m3ExpOpDefaultArgs    (0.)
#  define d_m3ClearRegisters        d_m3ExpClearRegisters   (_fp0 = 0.;)
#else
#  define d_m3OpSig                 d_m3BaseOpSig
#  define d_m3OpArgs                d_m3BaseOpArgs
#  define d_m3OpAllArgs             d_m3BaseOpAllArgs
#  define d_m3OpDefaultArgs         d_m3BaseOpDefaultArgs
#  define d_m3ClearRegisters        d_m3BaseClearRegisters
#endif


#if d_m3UseTrampoline
#define d_m3RetSig                  static inline m3ret_t
typedef struct M3ExecState {
    pc_t            pc;
    m3stack_t       sp;
    M3MemoryHeader* mem;
    m3reg_t         r0;
#if d_m3HasFloat
    f64             fp0;
#endif
} M3ExecState;

#define d_m3ContinueSentinel        ((m3ret_t)(uintptr_t)1)
typedef m3ret_t (*IM3Operation)(M3ExecState* _es);
#define d_m3Op(NAME)                M3_NO_UBSAN d_m3RetSig op_##NAME (M3ExecState* _es)

d_m3RetSig RunCode (d_m3OpSig)
{
#if d_m3HasFloat
    M3ExecState es = { _pc, _sp, _mem, _r0, _fp0 };
#else
    M3ExecState es = { _pc, _sp, _mem, _r0 };
#endif
    for (;;) {
        IM3Operation op = (IM3Operation)(*es.pc++);
        m3ret_t r = op(&es);
        if (M3_UNLIKELY(r != d_m3ContinueSentinel)) {
            return r;
        }
    }
}

#define nextOpImpl()                RunCode(_es->pc, _es->sp, _es->mem, _es->r0 d_m3TrampFpArg)
#define jumpOpImpl(PC)              RunCode((pc_t)(PC), _es->sp, _es->mem, _es->r0 d_m3TrampFpArg)
#if d_m3HasFloat
#  define d_m3TrampFpArg            , _es->fp0
#else
#  define d_m3TrampFpArg
#endif
#define nextOpDirect()              return d_m3ContinueSentinel
#define jumpOpDirect(PC)            do { _es->pc = (pc_t)(PC); return d_m3ContinueSentinel; } while (0)
#else
#define d_m3RetSig                  static inline m3ret_t vectorcall
#if (d_m3EnableOpProfiling || d_m3EnableOpTracing)
typedef m3ret_t(vectorcall* IM3Operation)(d_m3OpSig, cstr_t i_operationName);
#  define d_m3Op(NAME)              M3_NO_UBSAN d_m3RetSig op_##NAME (d_m3OpSig, cstr_t i_operationName)

#  define nextOpImpl()              ((IM3Operation)(* _pc))(_pc + 1, d_m3OpArgs, __FUNCTION__)
#  define jumpOpImpl(PC)            ((IM3Operation)(*  PC))( PC + 1, d_m3OpArgs, __FUNCTION__)
#else
typedef m3ret_t(vectorcall* IM3Operation)(d_m3OpSig);
#  define d_m3Op(NAME)              M3_NO_UBSAN d_m3RetSig op_##NAME (d_m3OpSig)

#  define nextOpImpl()              ((IM3Operation)(* _pc))(_pc + 1, d_m3OpArgs)
#  define jumpOpImpl(PC)            ((IM3Operation)(*  PC))( PC + 1, d_m3OpArgs)
#endif

#define nextOpDirect()              M3_MUSTTAIL return nextOpImpl()
#define jumpOpDirect(PC)            M3_MUSTTAIL return jumpOpImpl((pc_t)(PC))

#if (d_m3EnableOpProfiling || d_m3EnableOpTracing)
d_m3RetSig RunCode (d_m3OpSig, cstr_t i_operationName)
#else
d_m3RetSig RunCode (d_m3OpSig)
#endif
{
    nextOpDirect();
}
#endif // d_m3UseTrampoline

d_m3EndExternC

#endif // m3_exec_defs_h
