#pragma once
// 성능 측정 (Core 타깃). Scheduler · 벤치마크가 쓴다.
//
//   TimingStat stat;
//   { ProfileScope s("cognoryta.update", &stat); ... }   // stat 에 누적 + (켜져 있으면) Axiontela Profiling 구간 기록
//   LatencyHistogram h(1024); h.add(ns); h.percentile(0.99);
//
// Axiontela Profiling (Chrome Trace) 연동: 빌드 옵션 COGNORYTA_ENABLE_PROFILING=ON 이고
// axiontela::profiling::setEnabled(true) 일 때만 구간을 기록한다. 끄면 ProfileScope 는 TimingStat 만 갱신한다.
//
// 스레드 안전: TimingStat · LatencyHistogram 은 한 스레드가 쓴다.

#include <vector>

#include <cognoryta/core/Types.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

struct TimingStat {
    u64 count = 0;
    u64 totalNs = 0;
    u64 maxNs = 0;
    u64 lastNs = 0;

    void add(u64 ns) noexcept {
        ++count;
        totalNs += ns;
        lastNs = ns;
        if (ns > maxNs) {
            maxNs = ns;
        }
    }
    [[nodiscard]] f64 meanNs() const noexcept {
        return count == 0 ? 0.0 : static_cast<f64>(totalNs) / static_cast<f64>(count);
    }
    void reset() noexcept { *this = {}; }
};

// 최근 N 개 표본으로 백분위 (P50 · P95 · P99) 를 계산한다
class LatencyHistogram {
public:
    explicit LatencyHistogram(usize capacity = 1024);
    void add(u64 ns);
    [[nodiscard]] u64 percentile(f64 p) const; // p ∈ [0, 1]. 표본이 없으면 0
    [[nodiscard]] usize sampleCount() const noexcept { return m_size; }
    void clear() noexcept;

private:
    std::vector<u64> m_samples;
    usize m_head = 0;
    usize m_size = 0;
};

[[nodiscard]] u64 monotonicNanoseconds() noexcept;

class ProfileScope {
public:
    ProfileScope(const char* name, TimingStat* stat) noexcept;
    ~ProfileScope();
    ProfileScope(const ProfileScope&) = delete;
    ProfileScope& operator=(const ProfileScope&) = delete;

private:
    const char* m_name;
    TimingStat* m_stat;
    u64 m_start;
};

} // namespace cognoryta
