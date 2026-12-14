#include <cognoryta/profiling/Profiling.hpp>

#include <algorithm>
#include <chrono>

#include <axiontela/profiling/Profiler.hpp>

#ifndef COGNORYTA_PROFILING_ENABLED
#define COGNORYTA_PROFILING_ENABLED 1
#endif

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

LatencyHistogram::LatencyHistogram(usize capacity) : m_samples(capacity == 0 ? 1 : capacity) {}

void LatencyHistogram::add(u64 ns) {
    m_samples[m_head] = ns;
    m_head = (m_head + 1) % m_samples.size();
    if (m_size < m_samples.size()) {
        ++m_size;
    }
}

u64 LatencyHistogram::percentile(f64 p) const {
    if (m_size == 0) {
        return 0;
    }
    std::vector<u64> sorted(m_samples.begin(), m_samples.begin() + static_cast<std::ptrdiff_t>(m_size));
    if (m_size == m_samples.size()) {
        sorted = m_samples;
    }
    p = std::clamp(p, 0.0, 1.0);
    const usize idx = std::min(m_size - 1, static_cast<usize>(p * static_cast<f64>(m_size - 1) + 0.5));
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(idx), sorted.end());
    return sorted[idx];
}

void LatencyHistogram::clear() noexcept {
    m_head = 0;
    m_size = 0;
}

u64 monotonicNanoseconds() noexcept {
    return static_cast<u64>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

ProfileScope::ProfileScope(const char* name, TimingStat* stat) noexcept
    : m_name(name), m_stat(stat), m_start(monotonicNanoseconds()) {}

ProfileScope::~ProfileScope() {
    const u64 end = monotonicNanoseconds();
    const u64 dur = end - m_start;
    if (m_stat != nullptr) {
        m_stat->add(dur);
    }
#if COGNORYTA_PROFILING_ENABLED
    if (axiontela::profiling::enabled()) {
        const u64 axEnd = axiontela::profiling::nowNanoseconds();
        axiontela::profiling::record(m_name, axEnd > dur ? axEnd - dur : 0, dur);
    }
#else
    (void)m_name;
#endif
}

} // namespace cognoryta
