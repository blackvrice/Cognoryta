#pragma once
// 실행 컨텍스트 (Context 디렉터리, Core 타깃).
//
// TickContext — 조건 · 행동 · Behavior Tree · State Machine 이 한 번 실행될 때 받는 모든 것.
//   모듈 사이의 결합은 이 명시적인 컨텍스트로만 한다 (전역 상태 없음). 필드는 모두 선택이다: nullptr 이면 그 기능을 쓰지 않는다.
//   Agent 모듈의 Scheduler 가 Agent 마다 채운다. Agent 없이 BT · FSM 을 직접 돌릴 때는 사용자가 채운다.
//
// CommandBuffer — 지연 변경 (Deferred Mutation). 병렬 갱신 중 공유 상태 (공유 Blackboard · EventBus · 다른 Agent) 를
//   직접 바꾸지 않고 여기에 기록한다. Scheduler 가 갱신 단계가 끝난 뒤 Agent 순서대로 적용한다 (명시적 Write Commit).
//
// Executor — 비동기 Action 이 일을 넘기는 곳. InlineExecutor 는 그 자리에서 실행한다 (스레드 없는 환경 · 시험).
//
// 스레드 안전: TickContext 는 한 번의 tick 동안 한 스레드만 쓴다. CommandBuffer 도 마찬가지 (Agent 마다 하나).

#include <functional>
#include <span>
#include <variant>
#include <vector>

#include <axiontela/random/CounterRng.hpp>
#include <cognoryta/core/Budget.hpp>
#include <cognoryta/core/Name.hpp>
#include <cognoryta/core/Types.hpp>
#include <cognoryta/event/Event.hpp>
#include <cognoryta/value/Value.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

class Blackboard;
class TraceBuffer;
class EventBus;

class Executor {
public:
    virtual ~Executor() = default;
    // job 을 언젠가 실행한다. job 은 예외를 던지지 않는다.
    virtual void submit(std::function<void()> job) = 0;
    // 동시에 실행할 수 있는 작업 수 (InlineExecutor = 0: 호출 스레드에서 즉시)
    [[nodiscard]] virtual u32 concurrency() const noexcept = 0;
};

class InlineExecutor final : public Executor {
public:
    void submit(std::function<void()> job) override { job(); }
    [[nodiscard]] u32 concurrency() const noexcept override { return 0; }
};

class CommandBuffer {
public:
    struct SetValue {
        Blackboard* target;
        Name key;
        Value value;
    };
    struct RemoveValue {
        Blackboard* target;
        Name key;
    };
    struct PostEvent {
        Event event;
        Duration delay;
    };
    enum class AgentOp : u8 { Destroy = 0, Suspend, Resume, Cancel };
    struct AgentCommand {
        AgentOp op;
        u64 agent;
    };
    struct Custom {
        std::function<void()> fn;
    };
    using Command = std::variant<SetValue, RemoveValue, PostEvent, AgentCommand, Custom>;

    void setValue(Blackboard& target, Name key, Value value) {
        m_commands.emplace_back(SetValue{&target, key, std::move(value)});
    }
    void removeValue(Blackboard& target, Name key) { m_commands.emplace_back(RemoveValue{&target, key}); }
    void postEvent(Event event, Duration delay = Duration{0}) {
        m_commands.emplace_back(PostEvent{std::move(event), delay});
    }
    void agentCommand(AgentOp op, u64 agent) { m_commands.emplace_back(AgentCommand{op, agent}); }
    void custom(std::function<void()> fn) { m_commands.emplace_back(Custom{std::move(fn)}); }

    [[nodiscard]] std::span<const Command> commands() const noexcept { return m_commands; }
    [[nodiscard]] bool empty() const noexcept { return m_commands.empty(); }
    [[nodiscard]] usize size() const noexcept { return m_commands.size(); }
    void clear() noexcept { m_commands.clear(); }

private:
    std::vector<Command> m_commands;
};

// Blackboard · EventBus 대상 명령을 적용한다 (AgentCommand 는 handler 가 처리; 없으면 무시하고 개수만 센다).
// 반환: 적용한 명령 수. 실패한 Blackboard 쓰기 (권한 · 타입) 는 errors 에 더한다.
usize applyCommands(const CommandBuffer& buffer, EventBus* events,
                    const std::function<void(const CommandBuffer::AgentCommand&)>& agentHandler,
                    std::vector<Error>* errors = nullptr);

struct TickContext {
    u64 agent = 0;                         // AgentId::toU64 (Agent 없이 실행하면 0)
    Blackboard* blackboard = nullptr;      // 읽기 · 쓰기 (Agent 로컬, 부모 계층 포함)
    Duration now{0};                       // 시뮬레이션 시각
    Duration dt{0};                        // 이번 갱신 간격
    u64 frame = 0;                         // 갱신 번호
    std::span<const Event> inbox;          // 이번 tick 에 이 Agent 가 받은 이벤트 (보낸 순서)
    CommandBuffer* commands = nullptr;     // 지연 변경
    ExecutionBudget* budget = nullptr;     // nullptr = 무제한
    TraceBuffer* trace = nullptr;          // nullptr = 기록 안 함
    axiontela::random::CounterRng* rng = nullptr;  // 결정론 난수 (Agent 마다 시드)
    Executor* executor = nullptr;          // 비동기 Action 용 (nullptr = 그 자리에서 실행)
    void* userData = nullptr;              // 사용자 데이터 (SDK 는 읽지 않는다)
    bool callerThread = true;              // 갱신을 부른 스레드에서 실행 중인가 (ThreadAffinity 검사)

    // 예산 한 단계 (예산이 없으면 항상 true)
    [[nodiscard]] bool consumeStep() const noexcept { return budget == nullptr || budget->consume(); }
    [[nodiscard]] bool cancelled() const noexcept {
        return budget != nullptr && budget->cancellation().cancelled();
    }
    // inbox 에 이 형식의 이벤트가 있는가
    [[nodiscard]] const Event* findEvent(Name type) const noexcept {
        for (const Event& e : inbox) {
            if (e.type == type) {
                return &e;
            }
        }
        return nullptr;
    }
};

} // namespace cognoryta
