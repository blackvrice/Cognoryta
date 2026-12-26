#pragma once
// Behavior Tree (BehaviorTree 타깃, v0.2.0 확장).
//
// Composite:
//   Sequence · Selector · ReactiveSequence · ReactiveSelector · MemorySequence · MemorySelector ·
//   RandomSequence · RandomSelector · WeightedRandomSelector · PrioritySelector ·
//   Parallel (All · Any · Threshold)
// Decorator:
//   Inverter · Succeeder(ForceSuccess) · Failer(ForceFailure) · Repeat(Repeater) ·
//   RepeatUntilSuccess · RepeatUntilFailure · Retry · Timeout · Cooldown · Delay ·
//   RateLimiter · Guard · Conditional · RunOnce
//   (Guard · Conditional 은 Observer Abort 정책 None / Self / LowerPriority / Both 지원)
// Leaf:
//   Condition · Action · Wait · WaitEvent · SetBlackboardValue · CompareBlackboardValue ·
//   EmitEvent · CustomNode · Subtree · DynamicSubtree
//
// 정의(BehaviorTreeDefinition)는 불변 공유, 실행 상태(BehaviorTree)는 Agent 별로 분리된다.
// HotReload · SubtreeRegistry · Observer Abort 를 지원한다.
//
// 스레드 안전: 정의는 불변 — 여러 스레드의 인스턴스가 공유해도 된다. 인스턴스는 한 스레드가 쓴다.

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cognoryta/action/Action.hpp>
#include <cognoryta/action/Behavior.hpp>
#include <cognoryta/blackboard/Blackboard.hpp>
#include <cognoryta/condition/Condition.hpp>
#include <cognoryta/core/Name.hpp>
#include <cognoryta/core/Types.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

enum class NodeType : u8 {
    // Composite (0 .. 10)
    Sequence = 0,
    Selector,
    ReactiveSequence,
    ReactiveSelector,
    Parallel,
    MemorySequence,
    MemorySelector,
    RandomSequence,
    RandomSelector,
    WeightedRandomSelector,
    PrioritySelector,

    // Decorator (11 .. 24)
    Inverter,
    Succeeder,
    Failer,
    Repeat,
    Retry,
    Timeout,
    RepeatUntilSuccess,
    RepeatUntilFailure,
    Cooldown,
    Delay,
    RateLimiter,
    Guard,
    Conditional,
    RunOnce,

    // Leaf (25 .. 34)
    Condition,
    Action,
    Wait,
    WaitEvent,
    SetBlackboardValue,
    CompareBlackboardValue,
    EmitEvent,
    CustomNode,
    Subtree,
    DynamicSubtree,
};

[[nodiscard]] const char* nodeTypeName(NodeType t) noexcept;
[[nodiscard]] constexpr bool isComposite(NodeType t) noexcept { return t <= NodeType::PrioritySelector; }
[[nodiscard]] constexpr bool isDecorator(NodeType t) noexcept {
    return t >= NodeType::Inverter && t <= NodeType::RunOnce;
}

// Observer Abort 정책 (Guard · Conditional 데코레이터)
enum class AbortPolicy : u8 {
    None = 0,      // Polling 만 사용 (중단 없음)
    Self,          // 자기 서브트리가 Running 중 조건이 거짓이 되면 즉시 중단
    LowerPriority, // 조건이 참이 되면 같은 Selector 의 더 낮은 우선순위 형제를 중단
    Both,          // Self + LowerPriority
};

using CustomNodeFn = std::function<Status(TickContext&)>;

// Subtree 키 매핑 · 파라미터 · 스코프 설정
struct SubtreeBinding {
    bool localScope = false;                            // true: Subtree 전용 로컬 Blackboard (parent = 호출자)
    std::vector<std::pair<Name, Name>> inputMappings;   // 호출자 키 → Subtree 키
    std::vector<std::pair<Name, Name>> outputMappings;  // Subtree 완료 시 Subtree 키 → 호출자 키
    std::vector<std::pair<Name, Value>> parameters;     // 고정 입력 파라미터
};

class BehaviorTreeDefinition;

// Dynamic Subtree 및 이름 기반 Subtree 조회 레지스트리
class SubtreeRegistry {
public:
    VoidResult add(Name id, std::shared_ptr<const BehaviorTreeDefinition> def);
    VoidResult replace(Name id, std::shared_ptr<const BehaviorTreeDefinition> def);
    bool remove(Name id);
    [[nodiscard]] std::shared_ptr<const BehaviorTreeDefinition> find(Name id) const;
    [[nodiscard]] u64 revisionOf(Name id) const;
    [[nodiscard]] usize size() const noexcept { return m_entries.size(); }

private:
    struct Entry {
        std::shared_ptr<const BehaviorTreeDefinition> def;
        u64 revision = 1;
    };
    std::unordered_map<Name, Entry> m_entries;
};

class BehaviorTreeDefinition {
public:
    static constexpr u32 kMaxDepth = 128;
    static constexpr u32 kMaxNodes = 1u << 20;
    static constexpr u32 kMaxSubtreeDepth = 16;
    static constexpr u32 kNone = 0xFFFF'FFFFu;

    // 전위 순서 평탄 배열. 노드 i 의 자식은 i+1 부터, 다음 형제는 i + subtreeSize.
    struct Node {
        NodeType type = NodeType::Sequence;
        u32 parent = kNone;
        u32 subtreeSize = 1;
        u32 childCount = 0;
        u32 param = 0;          // Repeat/Retry/RateLimiter 횟수 · Parallel successThreshold
        u32 param2 = 0;         // Parallel failureThreshold
        Duration duration{0};   // Wait · WaitEvent timeout · Timeout · Cooldown · Delay · RateLimiter window
        u32 condition = kNone;  // conditions() 의 번호
        u32 actionSlot = kNone; // actions() 의 번호 (인스턴스의 Action 실행 상태 칸)
        u32 depth = 0;
        Name name;

        // v0.2.0 확장 메타데이터
        AbortPolicy abortPolicy = AbortPolicy::None;
        CompareOp compareOp = CompareOp::Equal;
        Name key;               // WaitEvent · SetBB · CompareBB · EmitEvent · DynamicSubtree ID
        u32 valueSlot = kNone;  // values() 번호 (SetBB · CompareBB · EmitEvent payload)
        u32 customSlot = kNone; // customNodes() 번호
        u32 subtreeSlot = kNone;// subtrees() 번호
        f64 weight = 1.0;       // WeightedRandomSelector 가중치
        i32 priority = 0;       // PrioritySelector 우선순위
    };

    struct SubtreeEntry {
        Name id;
        std::shared_ptr<const BehaviorTreeDefinition> staticDef; // Static Subtree 면 유효, Dynamic 이면 nullptr
        SubtreeBinding binding;
    };

    [[nodiscard]] Name name() const noexcept { return m_name; }
    [[nodiscard]] u32 version() const noexcept { return m_version; }
    [[nodiscard]] u32 revision() const noexcept { return m_revision; }
    [[nodiscard]] std::span<const Node> nodes() const noexcept { return m_nodes; }
    [[nodiscard]] const Condition& condition(u32 i) const { return m_conditions[i]; }
    [[nodiscard]] const std::shared_ptr<const ActionDefinition>& action(u32 slot) const { return m_actions[slot]; }
    [[nodiscard]] const Value& value(u32 slot) const { return m_values[slot]; }
    [[nodiscard]] const CustomNodeFn& customNode(u32 slot) const { return m_customNodes[slot]; }
    [[nodiscard]] const SubtreeEntry& subtree(u32 slot) const { return m_subtrees[slot]; }
    [[nodiscard]] u32 actionCount() const noexcept { return static_cast<u32>(m_actions.size()); }
    [[nodiscard]] u32 subtreeCount() const noexcept { return static_cast<u32>(m_subtrees.size()); }
    [[nodiscard]] u32 maxDepth() const noexcept { return m_maxDepth; }
    [[nodiscard]] bool hasObservers() const noexcept { return m_hasObservers; }
    // 노드 상태를 뺀 트리 구조 JSON (편집기 · 시각화용)
    [[nodiscard]] std::string toJson() const;

private:
    friend class BehaviorTreeBuilder;
    Name m_name;
    u32 m_version = 1;
    u32 m_revision = 1;
    std::vector<Node> m_nodes;
    std::vector<Condition> m_conditions;
    std::vector<std::shared_ptr<const ActionDefinition>> m_actions;
    std::vector<Value> m_values;
    std::vector<CustomNodeFn> m_customNodes;
    std::vector<SubtreeEntry> m_subtrees;
    u32 m_maxDepth = 0;
    bool m_hasObservers = false;
};

class BehaviorTreeBuilder {
public:
    explicit BehaviorTreeBuilder(Name name = Name{});

    BehaviorTreeBuilder& version(u32 v);
    BehaviorTreeBuilder& revision(u32 r);

    // 다음 추가되는 노드의 가중치 / 우선순위 설정 (WeightedRandomSelector · PrioritySelector 자식용)
    BehaviorTreeBuilder& nextWeight(f64 w);
    BehaviorTreeBuilder& nextPriority(i32 p);

    // Composite — end() 로 닫는다
    BehaviorTreeBuilder& sequence(Name name = Name{});
    BehaviorTreeBuilder& selector(Name name = Name{});
    BehaviorTreeBuilder& reactiveSequence(Name name = Name{});
    BehaviorTreeBuilder& reactiveSelector(Name name = Name{});
    BehaviorTreeBuilder& memorySequence(Name name = Name{});
    BehaviorTreeBuilder& memorySelector(Name name = Name{});
    BehaviorTreeBuilder& randomSequence(Name name = Name{});
    BehaviorTreeBuilder& randomSelector(Name name = Name{});
    BehaviorTreeBuilder& weightedRandomSelector(Name name = Name{});
    BehaviorTreeBuilder& prioritySelector(Name name = Name{});
    // successThreshold 0 = 모든 자식, failureThreshold 0 = 1
    BehaviorTreeBuilder& parallel(u32 successThreshold = 0, u32 failureThreshold = 0, Name name = Name{});
    BehaviorTreeBuilder& parallelAll(Name name = Name{}) { return parallel(0, 1, name); }
    BehaviorTreeBuilder& parallelAny(Name name = Name{}) { return parallel(1, 0, name); }
    BehaviorTreeBuilder& parallelThreshold(u32 successThreshold, u32 failureThreshold, Name name = Name{}) {
        return parallel(successThreshold, failureThreshold, name);
    }
    BehaviorTreeBuilder& end();

    // Decorator — 다음 노드 하나를 감싼다
    BehaviorTreeBuilder& inverter(Name name = Name{});
    BehaviorTreeBuilder& succeeder(Name name = Name{});
    BehaviorTreeBuilder& forceSuccess(Name name = Name{}) { return succeeder(name); }
    BehaviorTreeBuilder& failer(Name name = Name{});
    BehaviorTreeBuilder& forceFailure(Name name = Name{}) { return failer(name); }
    BehaviorTreeBuilder& repeat(u32 count, Name name = Name{}); // 0 = 무한
    BehaviorTreeBuilder& repeater(u32 count, Name name = Name{}) { return repeat(count, name); }
    BehaviorTreeBuilder& repeatUntilSuccess(u32 maxAttempts = 0, Name name = Name{});
    BehaviorTreeBuilder& repeatUntilFailure(u32 maxAttempts = 0, Name name = Name{});
    BehaviorTreeBuilder& retry(u32 attempts, Name name = Name{});
    BehaviorTreeBuilder& timeout(Duration limit, Name name = Name{});
    BehaviorTreeBuilder& cooldown(Duration period, Name name = Name{});
    BehaviorTreeBuilder& delay(Duration waitTime, Name name = Name{});
    BehaviorTreeBuilder& rateLimiter(u32 maxCalls, Duration window, Name name = Name{});
    BehaviorTreeBuilder& guard(Condition c, AbortPolicy abortPolicy = AbortPolicy::None, Name name = Name{});
    BehaviorTreeBuilder& conditional(Condition c, AbortPolicy abortPolicy = AbortPolicy::None, Name name = Name{});
    BehaviorTreeBuilder& runOnce(Name name = Name{});

    // Leaf
    BehaviorTreeBuilder& condition(Condition c, Name name = Name{});
    BehaviorTreeBuilder& action(Name actionId, Name name = Name{});
    BehaviorTreeBuilder& wait(Duration d, Name name = Name{});
    BehaviorTreeBuilder& waitEvent(Name eventType, Duration timeout = Duration{0}, Name name = Name{});
    BehaviorTreeBuilder& setBlackboard(Name key, Value value, Name name = Name{});
    BehaviorTreeBuilder& compareBlackboard(Name key, CompareOp op, Value rhs, Name name = Name{});
    BehaviorTreeBuilder& emitEvent(Name eventType, Value payload = {}, Name name = Name{});
    BehaviorTreeBuilder& customNode(Name id, CustomNodeFn fn);
    BehaviorTreeBuilder& subtree(std::shared_ptr<const BehaviorTreeDefinition> def, SubtreeBinding binding = {},
                                 Name name = Name{});
    BehaviorTreeBuilder& dynamicSubtree(Name subtreeId, SubtreeBinding binding = {}, Name name = Name{});

    [[nodiscard]] Result<std::shared_ptr<const BehaviorTreeDefinition>> build(const ActionRegistry& registry) const;

private:
    struct Pending {
        BehaviorTreeDefinition::Node node;
        Condition condition;
        Name actionId;
        Value value;
        CustomNodeFn customFn;
        BehaviorTreeDefinition::SubtreeEntry subtree;
    };
    BehaviorTreeBuilder& open(NodeType type, Name name, u32 param = 0, u32 param2 = 0, Duration d = Duration{0});
    BehaviorTreeBuilder& leaf(Pending p);
    void closeNode(u32 index);
    void completeChild();

    Name m_name;
    u32 m_version = 1;
    u32 m_revision = 1;
    f64 m_pendingWeight = 1.0;
    i32 m_pendingPriority = 0;
    std::vector<Pending> m_nodes;
    std::vector<u32> m_stack;
    std::vector<std::string> m_errors;
    u32 m_roots = 0;
};

class BehaviorTree final : public Behavior {
public:
    explicit BehaviorTree(std::shared_ptr<const BehaviorTreeDefinition> definition,
                          std::shared_ptr<const SubtreeRegistry> subtrees = nullptr, u32 subtreeDepth = 0);
    ~BehaviorTree() override;

    Status tick(TickContext& ctx) override;
    void abort(TickContext& ctx) override;
    void reset() override;
    [[nodiscard]] Status status() const noexcept override { return m_root; }
    [[nodiscard]] Name kind() const noexcept override;
    void hash(axiontela::Fnv1a64& h) const override;

    // 실행 중 정의 교체 (Hot Reload). 실패 시 기존 정의와 상태가 유지된다 (Rollback).
    VoidResult reload(std::shared_ptr<const BehaviorTreeDefinition> newDefinition,
                      HotReloadPolicy policy = HotReloadPolicy::PreserveCompatibleState, TickContext* ctx = nullptr);
    [[nodiscard]] bool hasPendingReload() const noexcept { return m_pendingReload != nullptr; }

    [[nodiscard]] Status nodeStatus(u32 node) const noexcept;
    [[nodiscard]] std::vector<Status> nodeStatuses() const;
    [[nodiscard]] u64 tickCount() const noexcept { return m_ticks; }
    [[nodiscard]] const BehaviorTreeDefinition& definition() const noexcept { return *m_def; }
    [[nodiscard]] const ActionRunner* actionRunner(u32 node) const noexcept;
    // 구조 + 노드 상태 JSON (실행 시각화 데이터)
    [[nodiscard]] std::string toJson() const;

private:
    struct NodeState {
        Status status = Status::Idle;
        u32 counter = 0;
        u32 counter2 = 0;
        Duration start{0};
        Duration lastEnd{Duration::min()}; // Cooldown · RateLimiter 윈도우 시작 시각
        Status cachedResult = Status::Idle; // RunOnce 캐시
        std::vector<u32> order;            // Random · WeightedRandom · Priority 실행 순서
    };
    struct ObserverEntry {
        u32 nodeIndex = 0;
        AbortPolicy policy = AbortPolicy::None;
        std::vector<Name> keys;
        std::vector<Name> events;
        bool dirty = false;
        bool lastResult = false;
        bool evaluated = false;
    };
    struct SubtreeInstance {
        std::unique_ptr<BehaviorTree> tree;
        std::shared_ptr<const BehaviorTreeDefinition> boundDef;
        u64 boundRevision = 0;
        std::shared_ptr<Blackboard> localBb;
    };

    void initRuntime();
    void bindObservers(Blackboard* bb);
    void unbindObservers();
    void processObservers(TickContext& ctx);
    Status tickNode(u32 i, TickContext& ctx);
    Status tickComposite(u32 i, TickContext& ctx);
    Status tickSubtree(u32 i, TickContext& ctx);
    void halt(u32 i, TickContext& ctx);
    void haltChildren(u32 i, TickContext& ctx, u32 except);
    [[nodiscard]] bool subtreeLocked(u32 i) const noexcept;
    void setStatus(u32 i, Status s, TickContext& ctx);
    void applyPendingReload(TickContext& ctx);

    std::shared_ptr<const BehaviorTreeDefinition> m_def;
    std::shared_ptr<const SubtreeRegistry> m_subtrees;
    u32 m_subtreeDepth = 0;
    std::vector<NodeState> m_state;
    std::vector<ActionRunner> m_runners;
    std::vector<SubtreeInstance> m_subtreeInstances;
    Status m_root = Status::Idle;
    u64 m_ticks = 0;

    // Observer Abort 상태
    Blackboard* m_observedBb = nullptr;
    std::weak_ptr<const void> m_observedAlive; // 구독 콜백이 쥔 토큰 — Blackboard 가 먼저 없어지면 만료된다 (소멸 순서와 무관하게 안전)
    std::vector<ListenerId> m_listenerIds;
    std::vector<ObserverEntry> m_observers;
    bool m_inObserverCallback = false;

    // 지연 Hot Reload
    std::shared_ptr<const BehaviorTreeDefinition> m_pendingReload;
    HotReloadPolicy m_pendingReloadPolicy = HotReloadPolicy::Restart;
};

} // namespace cognoryta
