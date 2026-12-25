#pragma once
// 이벤트 · EventBus (Core 타깃).
//
//   EventBus bus;
//   auto sub = bus.subscribe("Alarm"_n, [](const Event& e) { ... });
//   bus.publish(Event{"Alarm"_n, Value(3)});                // 즉시 전달 (재귀 깊이 제한)
//   bus.enqueue(Event{"Tick"_n}, /*delay*/ 2s);             // 지연 · 예약 이벤트
//   bus.dispatchPending(now, /*maxEvents*/ 1024);           // 시각이 된 이벤트를 우선순위 · 시각 · 순번 순서로
//
// Axiontela 의 EventQueue 는 C++ 타입 기반 (템플릿) 이라 실행 중 정의되는 이벤트 이름 · 우선순위 · 지연 · 취소 ·
// C ABI 노출이 필요한 이 모듈에 맞지 않는다 (DEPENDENCIES.md "재사용 검토").
//
// 결정론: 큐의 전달 순서는 (time, priority 큰 것 먼저, sequence) — sequence 는 enqueue 순서. 같은 입력이면 같은 순서.
// Event Storm 방지: 큐 크기 한도 (넘으면 RateLimited + dropped 계수), publish 재귀 깊이 한도 (넘으면 RateLimited),
//   dispatchPending 은 호출 시점에 시각이 된 이벤트만, 최대 maxEvents 개 전달한다 (전달 중 enqueue 된 것은 다음 호출).
//
// 스레드 안전: 한 스레드가 쓴다. 병렬 Agent 갱신 중에는 TickContext::commands 로 이벤트를 보낸다.

#include <functional>
#include <span>
#include <unordered_set>
#include <vector>

#include <cognoryta/core/Name.hpp>
#include <cognoryta/core/Types.hpp>
#include <cognoryta/value/Value.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

struct Event {
    Name type;
    Value payload;
    i32 priority = 0;
    u64 target = 0;   // 받는 Agent (AgentId::toU64) — 0 이면 대상 없음 (구독자만)
    u64 source = 0;   // 보낸 쪽 (선택)
    Duration time{0}; // 전달 예정 시각 (enqueue 가 채운다)
    u64 sequence = 0; // enqueue 순번 (EventBus 가 채운다; 취소 키)
};

using SubscriptionId = u64;

struct EventBusConfig {
    u32 maxQueueSize = 65536;  // 대기 이벤트 한도
    u32 maxPublishDepth = 8;   // publish 안에서 publish 하는 재귀 깊이 한도
    u32 historyCapacity = 0;   // 최근 전달한 이벤트 기록 (0 = 기록 안 함)
    bool coalesceDuplicates = false;        // true: enqueue 시 같은 (type, target) 대기 이벤트를 병합
    bool preventSameTypeReentrancy = false; // true: 전달 중인 동일 이벤트 타입의 재진입 publish 거부
};

struct EventBusStats {
    u64 published = 0;
    u64 enqueued = 0;
    u64 dispatched = 0;
    u64 dropped = 0;   // 큐가 가득 차거나 깊이를 넘어 버린 수
    u64 cancelled = 0;
    u64 coalesced = 0; // 중복 병합된 이벤트 수
};

class EventBus {
public:
    using Handler = std::function<void(const Event&)>;
    using Filter = std::function<bool(const Event&)>;

    explicit EventBus(EventBusConfig config = {});

    // type 이 무효 Name 이면 모든 이벤트. filter 가 있으면 true 일 때만 전달.
    SubscriptionId subscribe(Name type, Handler handler, Filter filter = {});
    bool unsubscribe(SubscriptionId id);

    // 즉시 전달 (구독자를 등록 순서로 호출)
    VoidResult publish(const Event& event);
    // 큐에 넣는다. time = now() + delay. 반환: sequence (취소 키)
    Result<u64> enqueue(Event event, Duration delay = Duration{0});
    // 같은 (type, target) 의 미취소 대기 이벤트가 있으면 payload · priority · 더 이른 시각으로 병합하고 기존 sequence 반환
    Result<u64> enqueueCoalesced(Event event, Duration delay = Duration{0});
    bool cancel(u64 sequence);
    // 시각 now 까지의 이벤트를 최대 maxEvents 개 전달. sink 가 있으면 구독자 전달 뒤 각 이벤트를 sink 에도 넘긴다
    // (Agent 모듈이 target 이 있는 이벤트를 Agent 수신함으로 옮기는 데 쓴다).
    usize dispatchPending(Duration now, u32 maxEvents = 0xFFFF'FFFFu, const Handler& sink = {});

    void setTime(Duration now) noexcept { m_now = now; }
    [[nodiscard]] Duration now() const noexcept { return m_now; }
    [[nodiscard]] usize pendingCount() const noexcept { return m_queue.size() - m_cancelledInQueue; }
    [[nodiscard]] const EventBusStats& stats() const noexcept { return m_stats; }
    [[nodiscard]] std::vector<Event> history() const; // 오래된 것부터
    void clear();

private:
    struct Subscription {
        SubscriptionId id;
        Name type;
        Handler handler;
        Filter filter;
        bool active;
    };
    void deliver(const Event& event);
    void remember(const Event& event);

    EventBusConfig m_config;
    std::vector<Subscription> m_subs;
    std::vector<Event> m_queue; // 힙 (순서: priority, time, sequence)
    std::unordered_set<u64> m_cancelled;
    std::vector<Name> m_activeTypes; // 재진입 감지용
    usize m_cancelledInQueue = 0;
    std::vector<Event> m_history;
    usize m_historyHead = 0;
    SubscriptionId m_nextSub = 1;
    u64 m_nextSeq = 1;
    u32 m_depth = 0;
    bool m_dirtySubs = false;
    Duration m_now{0};
    EventBusStats m_stats;
};

} // namespace cognoryta
