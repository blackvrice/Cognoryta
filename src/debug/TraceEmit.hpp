#pragma once
// 내부 전용: 추적 기록 지점. 빌드 옵션 COGNORYTA_ENABLE_DEBUG_TRACE=OFF 면 기록 지점이 사라진다.
#include <cognoryta/context/Context.hpp>
#include <cognoryta/debug/Trace.hpp>

#ifndef COGNORYTA_DEBUG_TRACE_ENABLED
#define COGNORYTA_DEBUG_TRACE_ENABLED 1
#endif

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE::detail {

inline void traceEmit(const TickContext& ctx, TraceKind kind, Name name, u8 status = 0, u32 index = 0,
                      Name detail = {}, f64 value = 0) {
    ctx.trace->record(TraceRecord{ctx.frame, ctx.now, ctx.agent, kind, status, index, name, detail, value});
}

} // namespace cognoryta::detail

#if COGNORYTA_DEBUG_TRACE_ENABLED
#define COGNORYTA_TRACE(ctx, ...)                                                                                      \
    do {                                                                                                               \
        if ((ctx).trace != nullptr) {                                                                                  \
            ::cognoryta::detail::traceEmit((ctx), __VA_ARGS__);                                                        \
        }                                                                                                              \
    } while (false)
#else
#define COGNORYTA_TRACE(ctx, ...)                                                                                      \
    do {                                                                                                               \
    } while (false)
#endif
