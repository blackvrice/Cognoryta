#include <cognoryta/debug/Trace.hpp>

#include <cstdio>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

const char* traceKindName(TraceKind k) noexcept {
    switch (k) {
    case TraceKind::AgentTick: return "AgentTick";
    case TraceKind::AgentState: return "AgentState";
    case TraceKind::NodeStatus: return "NodeStatus";
    case TraceKind::StateEnter: return "StateEnter";
    case TraceKind::StateExit: return "StateExit";
    case TraceKind::Transition: return "Transition";
    case TraceKind::TransitionLimit: return "TransitionLimit";
    case TraceKind::ActionStart: return "ActionStart";
    case TraceKind::ActionEnd: return "ActionEnd";
    case TraceKind::ConditionResult: return "ConditionResult";
    case TraceKind::EventDispatched: return "EventDispatched";
    case TraceKind::EventDropped: return "EventDropped";
    case TraceKind::BudgetExhausted: return "BudgetExhausted";
    case TraceKind::Error: return "Error";
    case TraceKind::BlackboardChanged: return "BlackboardChanged";
    case TraceKind::HotReload: return "HotReload";
    case TraceKind::ObserverAbort: return "ObserverAbort";
    case TraceKind::SubtreeEnter: return "SubtreeEnter";
    case TraceKind::SubtreeExit: return "SubtreeExit";
    case TraceKind::Custom: return "Custom";
    }
    return "?";
}

TraceBuffer::TraceBuffer(usize capacity) : m_capacity(capacity == 0 ? 1 : capacity) {
    m_ring.resize(m_capacity);
}

void TraceBuffer::record(const TraceRecord& r) {
    std::lock_guard lock(m_mutex);
    if (m_filter != 0 && r.agent != m_filter) {
        return;
    }
    m_ring[m_head] = r;
    m_head = (m_head + 1) % m_capacity;
    if (m_size < m_capacity) {
        ++m_size;
    }
    ++m_total;
}

void TraceBuffer::setAgentFilter(u64 agent) noexcept {
    std::lock_guard lock(m_mutex);
    m_filter = agent;
}

void TraceBuffer::clear() {
    std::lock_guard lock(m_mutex);
    m_head = 0;
    m_size = 0;
}

std::vector<TraceRecord> TraceBuffer::records() const {
    std::lock_guard lock(m_mutex);
    std::vector<TraceRecord> out;
    out.reserve(m_size);
    const usize start = (m_head + m_capacity - m_size) % m_capacity;
    for (usize i = 0; i < m_size; ++i) {
        out.push_back(m_ring[(start + i) % m_capacity]);
    }
    return out;
}

usize TraceBuffer::size() const {
    std::lock_guard lock(m_mutex);
    return m_size;
}

u64 TraceBuffer::totalRecorded() const {
    std::lock_guard lock(m_mutex);
    return m_total;
}

u64 TraceBuffer::overwritten() const {
    std::lock_guard lock(m_mutex);
    return m_total - m_size;
}

namespace {
void appendJsonString(std::string& out, const std::string& s) {
    out += '"';
    for (const char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out += c;
            }
        }
    }
    out += '"';
}
} // namespace

std::string TraceBuffer::exportJson() const {
    const std::vector<TraceRecord> recs = records();
    std::string out = "[";
    char buf[160];
    for (usize i = 0; i < recs.size(); ++i) {
        const TraceRecord& r = recs[i];
        std::snprintf(buf, sizeof(buf), "%s{\"frame\":%llu,\"time_ns\":%lld,\"agent\":%llu,\"kind\":\"%s\",\"status\":%u,\"index\":%u,",
                      i ? "," : "", static_cast<unsigned long long>(r.frame), static_cast<long long>(r.time.count()),
                      static_cast<unsigned long long>(r.agent), traceKindName(r.kind), static_cast<unsigned>(r.status),
                      static_cast<unsigned>(r.index));
        out += buf;
        out += "\"name\":";
        appendJsonString(out, r.name.valid() ? nameString(r.name) : std::string());
        out += ",\"detail\":";
        appendJsonString(out, r.detail.valid() ? nameString(r.detail) : std::string());
        std::snprintf(buf, sizeof(buf), ",\"value\":%.17g}", r.value);
        out += buf;
    }
    out += "]";
    return out;
}

} // namespace cognoryta
