#pragma once
// Agent 저장소 (Agent 타깃).
//
//   World world({.seed = 42});
//   world.actions().add(ActionDefinition::fromFunction("Idle"_n, ...));
//   GroupId squad = world.createGroup("Squad"_n).value();
//   AgentId a = world.createAgent({.type = "Guard"_n, .group = squad, .updateInterval = 100ms},
//                                 std::make_unique<BehaviorTree>(def)).value();
//   world.blackboard(a)->set(kHealth, 100.0);
//   world.sendEvent(a, Event{"Alarm"_n});
//   Scheduler scheduler(world, {.workerThreads = 4});
//   scheduler.update(16ms);
//
// World 는 Agent 데이터와 공유 자원 (전역 Blackboard · 그룹 · EventBus · ActionRegistry · 추적) 만 가진다.
// 갱신 순서 · 예산 · 병렬화는 Scheduler (scheduler/Scheduler.hpp) 가, 의사결정은 각 Behavior 가 맡는다
// — 하나의 거대한 AI Manager 를 만들지 않는다.
//
// Agent 는 게임 오브젝트 · ECS Entity · 로봇에 묶이지 않는다. 외부 객체와는 userData · EntityRef 로 연결한다.
// 저장 구조: 세대 핸들 (AgentId) → 조밀 배열. 갱신에 쓰는 뜨거운 데이터 (상태 · 주기 · 다음 갱신 시각 · 우선순위) 와
//   차가운 데이터 (Behavior · Blackboard · 수신함) 를 나눈다.
// 제거: 갱신 중 destroyAgent 는 갱신이 끝난 뒤 적용된다 (Deferred Mutation). 핸들은 세대가 바뀌어 즉시 무효가 된 것처럼
//   보인다 (alive() == false). 잘못된 · 옛 핸들은 NotFound 오류 — 정의되지 않은 동작이 없다.
//
// 스레드 안전: World 의 공개 함수는 한 스레드 (갱신을 부르는 스레드) 에서 부른다. 병렬 갱신 중 Behavior 는 자기 Agent 의
//   데이터와 TickContext 만 쓰고, 공유 상태 변경은 TickContext::commands 로 한다.

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <axiontela/base/Handle.hpp>
#include <axiontela/random/CounterRng.hpp>
#include <cognoryta/action/Action.hpp>
#include <cognoryta/action/Behavior.hpp>
#include <cognoryta/blackboard/Blackboard.hpp>
#include <cognoryta/context/Context.hpp>
#include <cognoryta/core/Name.hpp>
#include <cognoryta/core/Types.hpp>
#include <cognoryta/debug/Trace.hpp>
#include <cognoryta/event/Event.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

using AgentId = axiontela::Handle<struct AgentTag>;
using GroupId = axiontela::Handle<struct AgentGroupTag>;

enum class AgentState : u8 {
    Created = 0,
    Idle,
    Observing,
    Evaluating,
    Reasoning,
    Planning,
    Executing,
    Waiting,
    Suspended,
    Completed,
    Failed,
    Cancelled,
    Terminated,
};
[[nodiscard]] const char* agentStateName(AgentState s) noexcept;

enum class AgentAffinity : u8 { Any = 0, CallerThread };

struct AgentDesc {
    Name type;
    GroupId group{};                // 무효 = 그룹 없음 (Blackboard 부모 = 전역)
    i32 priority = 0;               // 갱신 수 한도가 있을 때 큰 것이 먼저
    Duration updateInterval{0};     // 0 = 매 갱신
    bool staggerFirstUpdate = true; // 첫 갱신 시각을 interval 안에서 흩어 한꺼번에 몰리지 않게 (결정론적)
    u32 maxStepsPerTick = 4096;     // 한 tick 의 실행 예산 (노드 · 전이 단계)
    AgentAffinity affinity = AgentAffinity::Any;
    bool localBlackboard = true;    // false 면 그룹/전역 Blackboard 를 직접 쓴다 (경량 Agent)
    bool wakeOnEvent = true;        // 이벤트를 받으면 다음 갱신에 바로 tick
    bool eventDriven = false;       // true: 주기적 tick 없이 sleep 상태로 대기, 이벤트 또는 wake() 시에만 tick (v0.2.0)
    bool restartOnCompletion = false; // Behavior 가 끝나면 reset 해서 다시 (끝나도 Completed/Failed 로 멈추지 않음)
    u32 inboxCapacity = 64;         // 넘는 이벤트는 버리고 계수 (Event Storm 방지)
    u64 userData = 0;
    std::vector<Name> capabilities;
};

struct AgentInfo {
    AgentId id;
    Name type;
    GroupId group;
    AgentState state = AgentState::Created;
    Status lastStatus = Status::Idle;
    i32 priority = 0;
    Duration updateInterval{0};
    Duration nextUpdate{0};
    Duration lastUpdate{0};
    u64 tickCount = 0;
    u64 droppedEvents = 0;
    u32 lastStepsUsed = 0;
    bool enabled = true;
    u64 userData = 0;
};

struct AgentSnapshot {
    AgentInfo info;
    BlackboardSnapshot blackboard; // localBlackboard 가 아니면 빈 스냅샷
    Name behaviorKind;
};

struct WorldConfig {
    u64 seed = 0;                  // Agent 난수 시드 = mixSeed(seed, 생성 순번)
    usize traceCapacity = 0;       // 0 = 추적 끔
    EventBusConfig events{};
};

class Scheduler;

class World {
public:
    explicit World(WorldConfig config = {});
    ~World();
    World(const World&) = delete;
    World& operator=(const World&) = delete;

    // --- 공유 자원 ---
    [[nodiscard]] ActionRegistry& actions() noexcept { return *m_actions; }
    [[nodiscard]] const std::shared_ptr<ActionRegistry>& actionsShared() const noexcept { return m_actions; }
    [[nodiscard]] Blackboard& globalBlackboard() noexcept { return *m_global; }
    [[nodiscard]] EventBus& events() noexcept { return m_events; }
    [[nodiscard]] TraceBuffer* trace() noexcept { return m_trace.get(); }
    void enableTrace(usize capacity); // 0 = 끄기
    [[nodiscard]] const WorldConfig& config() const noexcept { return m_config; }
    [[nodiscard]] Duration now() const noexcept { return m_now; }
    [[nodiscard]] u64 frame() const noexcept { return m_frame; }

    // --- 그룹 (Shared Blackboard · 일괄 제어) ---
    Result<GroupId> createGroup(Name name);
    VoidResult destroyGroup(GroupId group); // 구성원이 남아 있으면 ValidationFailed
    [[nodiscard]] Blackboard* groupBlackboard(GroupId group);
    [[nodiscard]] std::vector<AgentId> groupMembers(GroupId group) const;

    // --- Agent 수명 ---
    Result<AgentId> createAgent(const AgentDesc& desc, std::unique_ptr<Behavior> behavior = nullptr);
    // 같은 설명으로 count 개. factory(i) 가 Behavior 를 만든다 (nullptr 가능). 하나라도 실패하면 만든 것을 지우고 실패.
    Result<std::vector<AgentId>> createAgents(u32 count, const AgentDesc& desc,
                                              const std::function<std::unique_ptr<Behavior>(u32)>& factory = {});
    VoidResult destroyAgent(AgentId id);
    usize destroyAgents(std::span<const AgentId> ids);
    [[nodiscard]] bool alive(AgentId id) const noexcept;
    [[nodiscard]] usize agentCount() const noexcept;

    // --- Agent 제어 ---
    VoidResult setBehavior(AgentId id, std::unique_ptr<Behavior> behavior); // 실행 중이던 것은 abort 후 교체
    VoidResult suspend(AgentId id);   // 갱신을 멈춘다. 실행 중 Action 의 시뮬레이션 시각 제한 시간은 계속 흐른다 (알려진 제약)
    VoidResult resume(AgentId id);
    VoidResult cancel(AgentId id);    // Behavior abort → Cancelled
    VoidResult restart(AgentId id);   // Behavior reset → Idle (다음 갱신에 처음부터)
    VoidResult setEnabled(AgentId id, bool enabled);
    VoidResult setPriority(AgentId id, i32 priority);
    VoidResult setUpdateInterval(AgentId id, Duration interval);
    VoidResult setMaxSteps(AgentId id, u32 steps);
    VoidResult sleep(AgentId id);     // Waiting(Sleeping) 상태로 전환 — 이벤트 또는 wake() 까지 tick 안 함 (v0.2.0)
    VoidResult wake(AgentId id);      // 다음 갱신에 바로 tick (Sleeping 상태도 깨운다)
    VoidResult suspendGroup(GroupId group);
    VoidResult resumeGroup(GroupId group);
    VoidResult setGroupUpdateInterval(GroupId group, Duration interval);
    VoidResult setGroupEnabled(GroupId group, bool enabled);
    VoidResult wakeGroup(GroupId group);

    // --- 조회 ---
    [[nodiscard]] Result<AgentState> state(AgentId id) const;
    [[nodiscard]] Result<AgentInfo> info(AgentId id) const;
    [[nodiscard]] Blackboard* blackboard(AgentId id);  // localBlackboard=false 면 그룹/전역
    [[nodiscard]] Behavior* behavior(AgentId id);
    [[nodiscard]] Result<AgentSnapshot> snapshot(AgentId id) const;
    [[nodiscard]] bool hasCapability(AgentId id, Name capability) const;
    [[nodiscard]] std::vector<AgentId> agents() const; // 조밀 배열 순서
    void forEachAgent(const std::function<void(AgentId, const AgentInfo&)>& fn) const;

    // --- 이벤트 ---
    // 수신함에 직접 (지금). 수신함이 가득 차면 RateLimited.
    VoidResult sendEvent(AgentId id, Event event);
    // 모든 Agent (group 이 유효하면 그 그룹) 수신함에. 반환: 전달한 수.
    usize broadcast(const Event& event, GroupId group = {});

    // 결정론 상태 해시 (Agent 순서 · 상태 · Blackboard · Behavior). 같은 입력 → 같은 값 (같은 플랫폼 · 빌드).
    [[nodiscard]] u64 stateHash() const;
    // 외부 디버거 · Visual Editor 용 현재 World · Agent 상태 JSON 스냅샷 (v0.2.0)
    [[nodiscard]] std::string debugSnapshotJson() const;

private:
    friend class Scheduler;

    struct Hot {
        AgentId id;
        u32 group = 0xFFFF'FFFFu; // 그룹 슬롯
        AgentState state = AgentState::Created;
        AgentAffinity affinity = AgentAffinity::Any;
        bool enabled = true;
        bool pendingDestroy = false;
        bool wakeOnEvent = true;
        bool eventDriven = false;
        bool sleeping = false;
        bool restartOnCompletion = false;
        i32 priority = 0;
        u32 deferredFrames = 0; // 우선순위 기아 방지용 에이징 카운터 (v0.2.0)
        u32 maxSteps = 4096;
        Duration interval{0};
        Duration nextUpdate{0};
        u64 sequence = 0;
    };
    struct Cold {
        Name type;
        std::shared_ptr<Blackboard> blackboard; // 로컬 (없으면 그룹/전역)
        std::unique_ptr<Behavior> behavior;
        std::vector<Event> inbox;
        std::vector<Event> processing; // tick 동안의 수신함 (TickContext::inbox)
        CommandBuffer commands;
        axiontela::random::CounterRng rng{0};
        u32 inboxCapacity = 64;
        u64 droppedEvents = 0;
        u64 userData = 0;
        u64 tickCount = 0;
        Status lastStatus = Status::Idle;
        Duration lastUpdate{0};
        u32 lastSteps = 0;
        std::vector<Name> capabilities;
    };
    struct Group {
        Name name;
        u32 generation = 0;
        bool alive = false;
        std::shared_ptr<Blackboard> blackboard;
    };

    [[nodiscard]] u32 denseIndex(AgentId id) const noexcept; // 없으면 kNoIndex
    [[nodiscard]] u32 groupSlot(GroupId g) const noexcept;
    [[nodiscard]] Blackboard* contextBlackboard(u32 dense) noexcept;
    TickContext makeContext(u32 dense);
    void eraseDense(u32 dense);
    void applyPendingDestroys();
    void setTime(Duration now, u64 frame);
    void deliver(u32 dense, const Event& e);
    VoidResult agentCommand(const CommandBuffer::AgentCommand& c);
    [[nodiscard]] AgentInfo infoOf(u32 dense) const;

    static constexpr u32 kNoIndex = 0xFFFF'FFFFu;

    WorldConfig m_config;
    std::shared_ptr<ActionRegistry> m_actions;
    std::shared_ptr<Blackboard> m_global;
    EventBus m_events;
    std::unique_ptr<TraceBuffer> m_trace;
    std::vector<Hot> m_hot;
    std::vector<Cold> m_cold;
    std::vector<u32> m_sparse;      // 슬롯 → 조밀 번호
    std::vector<u32> m_generations; // 슬롯 → 세대
    std::vector<u32> m_freeSlots;
    std::vector<Group> m_groups;
    u64 m_nextSequence = 0;
    Duration m_now{0};
    u64 m_frame = 0;
    bool m_updating = false;
    bool m_ticking = false;
    usize m_pendingDestroyCount = 0;
};

} // namespace cognoryta
