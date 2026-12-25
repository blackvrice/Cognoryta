#include <cognoryta/event/Event.hpp>

#include <algorithm>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {
namespace {

// 힙 비교: true 면 a 가 b 보다 나중 (std::push_heap 은 최대 힙 — "가장 먼저 전달할 것" 이 맨 위)
bool laterThan(const Event& a, const Event& b) noexcept {
    if (a.time != b.time) {
        return a.time > b.time;
    }
    if (a.priority != b.priority) {
        return a.priority < b.priority;
    }
    return a.sequence > b.sequence;
}

} // namespace

EventBus::EventBus(EventBusConfig config) : m_config(config) {
    if (m_config.historyCapacity > 0) {
        m_history.reserve(m_config.historyCapacity);
    }
}

SubscriptionId EventBus::subscribe(Name type, Handler handler, Filter filter) {
    const SubscriptionId id = m_nextSub++;
    m_subs.push_back(Subscription{id, type, std::move(handler), std::move(filter), true});
    return id;
}

bool EventBus::unsubscribe(SubscriptionId id) {
    for (auto& s : m_subs) {
        if (s.id == id && s.active) {
            s.active = false; // 전달 중일 수 있어 지우지 않고 표시만
            m_dirtySubs = true;
            return true;
        }
    }
    return false;
}

void EventBus::deliver(const Event& event) {
    // 전달 중 subscribe 가 벡터를 재할당할 수 있어 인덱스로 돈다. 새 구독은 이번 전달에 포함되지 않는다.
    const usize n = m_subs.size();
    for (usize i = 0; i < n; ++i) {
        if (!m_subs[i].active) {
            continue;
        }
        if (m_subs[i].type.valid() && m_subs[i].type != event.type) {
            continue;
        }
        if (m_subs[i].filter && !m_subs[i].filter(event)) {
            continue;
        }
        // 핸들러가 subscribe 해서 재할당돼도 사본을 부르므로 안전
        Handler h = m_subs[i].handler;
        h(event);
    }
    if (m_depth == 0 && m_dirtySubs) {
        std::erase_if(m_subs, [](const Subscription& s) { return !s.active; });
        m_dirtySubs = false;
    }
    remember(event);
}

void EventBus::remember(const Event& event) {
    if (m_config.historyCapacity == 0) {
        return;
    }
    if (m_history.size() < m_config.historyCapacity) {
        m_history.push_back(event);
    } else {
        m_history[m_historyHead] = event;
        m_historyHead = (m_historyHead + 1) % m_config.historyCapacity;
    }
}

VoidResult EventBus::publish(const Event& event) {
    if (m_depth >= m_config.maxPublishDepth) {
        ++m_stats.dropped;
        return makeError(ErrorCode::RateLimited, "event publish depth limit reached", nameString(event.type));
    }
    if (m_config.preventSameTypeReentrancy &&
        std::find(m_activeTypes.begin(), m_activeTypes.end(), event.type) != m_activeTypes.end()) {
        ++m_stats.dropped;
        return makeError(ErrorCode::RateLimited, "event same-type reentrancy prevented", nameString(event.type));
    }
    ++m_depth;
    if (m_config.preventSameTypeReentrancy) {
        m_activeTypes.push_back(event.type);
    }
    ++m_stats.published;
    deliver(event);
    if (m_config.preventSameTypeReentrancy && !m_activeTypes.empty()) {
        m_activeTypes.pop_back();
    }
    --m_depth;
    return {};
}

Result<u64> EventBus::enqueue(Event event, Duration delay) {
    if (m_config.coalesceDuplicates) {
        return enqueueCoalesced(std::move(event), delay);
    }
    if (pendingCount() >= m_config.maxQueueSize) {
        ++m_stats.dropped;
        return makeError(ErrorCode::RateLimited, "event queue full", nameString(event.type));
    }
    if (delay.count() < 0) {
        delay = Duration{0};
    }
    event.time = m_now + delay;
    event.sequence = m_nextSeq++;
    const u64 seq = event.sequence;
    m_queue.push_back(std::move(event));
    std::push_heap(m_queue.begin(), m_queue.end(), laterThan);
    ++m_stats.enqueued;
    return seq;
}

Result<u64> EventBus::enqueueCoalesced(Event event, Duration delay) {
    if (delay.count() < 0) {
        delay = Duration{0};
    }
    const Duration targetTime = m_now + delay;
    for (Event& existing : m_queue) {
        if (existing.type == event.type && existing.target == event.target && !m_cancelled.contains(existing.sequence)) {
            existing.payload = std::move(event.payload);
            if (event.priority > existing.priority) {
                existing.priority = event.priority;
            }
            if (targetTime < existing.time) {
                existing.time = targetTime;
            }
            std::make_heap(m_queue.begin(), m_queue.end(), laterThan);
            ++m_stats.coalesced;
            return existing.sequence;
        }
    }
    if (pendingCount() >= m_config.maxQueueSize) {
        ++m_stats.dropped;
        return makeError(ErrorCode::RateLimited, "event queue full", nameString(event.type));
    }
    event.time = targetTime;
    event.sequence = m_nextSeq++;
    const u64 seq = event.sequence;
    m_queue.push_back(std::move(event));
    std::push_heap(m_queue.begin(), m_queue.end(), laterThan);
    ++m_stats.enqueued;
    return seq;
}

bool EventBus::cancel(u64 sequence) {
    if (m_cancelled.contains(sequence)) {
        return false;
    }
    for (const Event& e : m_queue) {
        if (e.sequence == sequence) {
            m_cancelled.insert(sequence);
            ++m_cancelledInQueue;
            ++m_stats.cancelled;
            return true;
        }
    }
    return false;
}

usize EventBus::dispatchPending(Duration now, u32 maxEvents, const Handler& sink) {
    m_now = now;
    // 이번 호출 전에 이미 있던 이벤트만 (전달 중 enqueue 된 것은 sequence 가 더 크다)
    const u64 limitSeq = m_nextSeq;
    usize dispatched = 0;
    std::vector<Event> deferred; // 이번 호출 뒤에 넣은 것 중 시각이 된 것 — 다음 호출로 돌린다
    while (!m_queue.empty() && dispatched < maxEvents) {
        if (m_queue.front().time > now) {
            break;
        }
        std::pop_heap(m_queue.begin(), m_queue.end(), laterThan);
        Event e = std::move(m_queue.back());
        m_queue.pop_back();
        if (m_cancelled.erase(e.sequence) > 0) {
            --m_cancelledInQueue;
            continue;
        }
        if (e.sequence >= limitSeq) {
            deferred.push_back(std::move(e));
            continue;
        }
        ++m_depth;
        deliver(e);
        --m_depth;
        if (sink) {
            sink(e);
        }
        ++m_stats.dispatched;
        ++dispatched;
    }
    for (Event& e : deferred) {
        m_queue.push_back(std::move(e));
        std::push_heap(m_queue.begin(), m_queue.end(), laterThan);
    }
    if (m_dirtySubs && m_depth == 0) {
        std::erase_if(m_subs, [](const Subscription& s) { return !s.active; });
        m_dirtySubs = false;
    }
    return dispatched;
}

std::vector<Event> EventBus::history() const {
    std::vector<Event> out;
    out.reserve(m_history.size());
    for (usize i = 0; i < m_history.size(); ++i) {
        out.push_back(m_history[(m_historyHead + i) % m_history.size()]);
    }
    return out;
}

void EventBus::clear() {
    m_queue.clear();
    m_cancelled.clear();
    m_cancelledInQueue = 0;
}

} // namespace cognoryta
