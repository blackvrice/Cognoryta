#pragma once
// 실행 추적 (Debug · Explainability 의 기초, Core 타깃).
//
//   TraceBuffer trace(4096);                 // 고리 버퍼 — 가득 차면 오래된 기록을 덮는다
//   ctx.trace = &trace;                       // TickContext 에 넣으면 BT · FSM · Action · Scheduler 가 기록한다
//   std::string json = trace.exportJson();    // 외부 도구 (Genesyra · 웹 뷰어) 용
//
// 기록 비용: TickContext::trace 가 nullptr 이면 분기 하나. 빌드 옵션 COGNORYTA_ENABLE_DEBUG_TRACE=OFF 면 기록 지점
// 자체가 컴파일되지 않는다 (공개 헤더 · ABI 는 같다).
// 기록 순서: 직렬 갱신에서는 실행 순서. 병렬 갱신에서는 Agent 사이 순서가 정해지지 않는다 (Agent 안 순서는 유지).
//
// 스레드 안전: record · 읽기 함수는 내부 mutex 로 보호되어 여러 스레드에서 불러도 된다.

#include <mutex>
#include <string>
#include <vector>

#include <cognoryta/core/Name.hpp>
#include <cognoryta/core/Types.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

enum class TraceKind : u8 {
    AgentTick = 0,     // status = Behavior 결과, value = 사용한 예산 단계
    AgentState,        // index = 새 AgentState
    NodeStatus,        // BT: index = 노드, name = 노드 이름, status = 새 상태
    StateEnter,        // FSM: name = 상태
    StateExit,         // FSM: name = 상태
    Transition,        // FSM: name = 대상 상태, detail = 원래 상태, index = 전이 번호
    TransitionLimit,   // FSM: 한 tick 의 전이 수 한도 도달 (무한 전이 방지)
    ActionStart,       // name = Action ID
    ActionEnd,         // name = Action ID, status = ActionStatus, index = ActionFailure
    ConditionResult,   // name = 조건 이름, value = 0/1
    EventDispatched,   // name = 이벤트 형식
    EventDropped,      // name = 이벤트 형식
    BudgetExhausted,   // index = BudgetStop
    Error,             // name = 오류 범주
    BlackboardChanged, // name = 키 (v0.2.0)
    HotReload,         // name = 정의 이름, index = 정책 (v0.2.0)
    ObserverAbort,     // name = 노드 이름, index = 노드 번호 (v0.2.0)
    SubtreeEnter,      // name = Subtree 이름 (v0.2.0)
    SubtreeExit,       // name = Subtree 이름, status = 결과 (v0.2.0)
    Custom,
};
[[nodiscard]] const char* traceKindName(TraceKind k) noexcept;

struct TraceRecord {
    u64 frame = 0;
    Duration time{0};
    u64 agent = 0;
    TraceKind kind = TraceKind::Custom;
    u8 status = 0;
    u32 index = 0;
    Name name;
    Name detail;
    f64 value = 0;
};

class TraceBuffer {
public:
    explicit TraceBuffer(usize capacity = 4096);

    void record(const TraceRecord& r);
    // 한 Agent 만 기록 (0 = 모두)
    void setAgentFilter(u64 agent) noexcept;
    void clear();

    [[nodiscard]] std::vector<TraceRecord> records() const; // 오래된 것부터
    [[nodiscard]] usize size() const;
    [[nodiscard]] usize capacity() const noexcept { return m_capacity; }
    [[nodiscard]] u64 totalRecorded() const;
    [[nodiscard]] u64 overwritten() const;
    // [{"frame":..,"time_ns":..,"agent":..,"kind":"NodeStatus","status":..,"index":..,"name":"..","detail":"..","value":..}, ...]
    [[nodiscard]] std::string exportJson() const;

private:
    mutable std::mutex m_mutex;
    std::vector<TraceRecord> m_ring;
    usize m_capacity;
    usize m_head = 0;
    usize m_size = 0;
    u64 m_total = 0;
    u64 m_filter = 0;
};

} // namespace cognoryta
