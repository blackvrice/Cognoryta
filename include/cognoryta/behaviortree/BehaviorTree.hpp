#pragma once
// Behavior Tree (BehaviorTree 타깃).
//
//   BehaviorTreeBuilder b("Guard"_n);
//   b.reactiveSelector()
//       .sequence("Attack"_n)
//           .condition(Condition::isTrue("enemyVisible"_n))
//           .action("Shoot"_n)
//       .end()
//       .sequence("Patrol"_n)
//           .action("MoveToNext"_n)
//           .wait(2s)
//       .end()
//   .end();
//   auto def = b.build(registry).value();       // 불변 정의 — 많은 Agent 가 공유
//   BehaviorTree tree(def);                      // 인스턴스 (노드 상태 · Action 실행 상태만)
//   tree.tick(ctx);
//
// 노드 (0.1.0)
//   Composite: Sequence · Selector (진행 중인 자식부터 이어서) · ReactiveSequence · ReactiveSelector (매 tick 처음부터
//              다시 평가, 다른 자식이 결정되면 실행 중이던 자식을 중단) · Parallel (successThreshold · failureThreshold)
//   Decorator: Inverter · Succeeder · Failer · Repeat(n, 0=무한) · Retry(n) · Timeout(d)
//              데코레이터는 자식 하나를 받으면 자동으로 닫힌다 (end() 불필요).
//   Leaf:      Condition · Action (ActionRegistry 의 ID) · Wait(d)
// 상태: Idle · Running · Success · Failure · Aborted (중단된 노드; 다음 실행 때 처음부터).
// Repeat · Retry 는 tick 당 자식 한 번 — 즉시 끝나는 자식이 한 tick 안에서 무한 반복하지 않는다.
// 예산: 노드 tick 하나 = 예산 한 단계. 예산이 다하면 Running 을 돌려주고 다음 tick 에 그 자리에서 이어서 한다.
// 비중단 Action (interruptible=false) 이 실행 중이면 Reactive 노드는 그 자식만 끝날 때까지 tick 한다
//   (Timeout 데코레이터 · abort 는 그래도 취소한다).
// 검증 (build): 열린 노드 · 루트 개수 · 빈 Composite · 데코레이터 자식 수 · Parallel 한도 · 미등록 Action ·
//   잘못된 조건 · 깊이 (kMaxDepth) · 노드 수 (kMaxNodes).
// HotReload: 정의는 불변이라 새 정의로 새 인스턴스를 만들어 바꾼다 (World::setBehavior). Subtree · Cooldown ·
//   Observer Abort 등은 0.2.0 (ROADMAP.md).
//
// 스레드 안전: 정의는 불변 — 여러 스레드의 인스턴스가 공유해도 된다. 인스턴스는 한 스레드가 쓴다.

#include <memory>
#include <span>
#include <string>
#include <vector>

#include <cognoryta/action/Action.hpp>
#include <cognoryta/action/Behavior.hpp>
#include <cognoryta/condition/Condition.hpp>
#include <cognoryta/core/Name.hpp>
#include <cognoryta/core/Types.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

enum class NodeType : u8 {
    Sequence = 0,
    Selector,
    ReactiveSequence,
    ReactiveSelector,
    Parallel,
    Inverter,
    Succeeder,
    Failer,
    Repeat,
    Retry,
    Timeout,
    Condition,
    Action,
    Wait,
};
[[nodiscard]] const char* nodeTypeName(NodeType t) noexcept;
[[nodiscard]] constexpr bool isComposite(NodeType t) noexcept { return t <= NodeType::Parallel; }
[[nodiscard]] constexpr bool isDecorator(NodeType t) noexcept { return t >= NodeType::Inverter && t <= NodeType::Timeout; }

class BehaviorTreeDefinition {
public:
    static constexpr u32 kMaxDepth = 128;
    static constexpr u32 kMaxNodes = 1u << 20;
    static constexpr u32 kNone = 0xFFFF'FFFFu;

    // 전위 순서 평탄 배열. 노드 i 의 자식은 i+1 부터, 다음 형제는 i + subtreeSize.
    struct Node {
        NodeType type = NodeType::Sequence;
        u32 parent = kNone;
        u32 subtreeSize = 1;
        u32 childCount = 0;
        u32 param = 0;        // Repeat/Retry 횟수 · Parallel successThreshold
        u32 param2 = 0;       // Parallel failureThreshold
        Duration duration{0}; // Wait · Timeout
        u32 condition = kNone; // conditions() 의 번호
        u32 actionSlot = kNone; // actions() 의 번호 (인스턴스의 Action 실행 상태 칸)
        u32 depth = 0;
        Name name;
    };

    [[nodiscard]] Name name() const noexcept { return m_name; }
    [[nodiscard]] std::span<const Node> nodes() const noexcept { return m_nodes; }
    [[nodiscard]] const Condition& condition(u32 i) const { return m_conditions[i]; }
    [[nodiscard]] const std::shared_ptr<const ActionDefinition>& action(u32 slot) const { return m_actions[slot]; }
    [[nodiscard]] u32 actionCount() const noexcept { return static_cast<u32>(m_actions.size()); }
    [[nodiscard]] u32 maxDepth() const noexcept { return m_maxDepth; }
    // 노드 상태를 뺀 트리 구조 JSON (편집기 · 시각화용)
    [[nodiscard]] std::string toJson() const;

private:
    friend class BehaviorTreeBuilder;
    Name m_name;
    std::vector<Node> m_nodes;
    std::vector<Condition> m_conditions;
    std::vector<std::shared_ptr<const ActionDefinition>> m_actions;
    u32 m_maxDepth = 0;
};

class BehaviorTreeBuilder {
public:
    explicit BehaviorTreeBuilder(Name name = Name{});

    // Composite — end() 로 닫는다
    BehaviorTreeBuilder& sequence(Name name = Name{});
    BehaviorTreeBuilder& selector(Name name = Name{});
    BehaviorTreeBuilder& reactiveSequence(Name name = Name{});
    BehaviorTreeBuilder& reactiveSelector(Name name = Name{});
    // successThreshold 0 = 모든 자식, failureThreshold 0 = 1
    BehaviorTreeBuilder& parallel(u32 successThreshold = 0, u32 failureThreshold = 0, Name name = Name{});
    BehaviorTreeBuilder& end();

    // Decorator — 다음 노드 하나를 감싼다
    BehaviorTreeBuilder& inverter(Name name = Name{});
    BehaviorTreeBuilder& succeeder(Name name = Name{});
    BehaviorTreeBuilder& failer(Name name = Name{});
    BehaviorTreeBuilder& repeat(u32 count, Name name = Name{}); // 0 = 무한
    BehaviorTreeBuilder& retry(u32 attempts, Name name = Name{});
    BehaviorTreeBuilder& timeout(Duration limit, Name name = Name{});

    // Leaf
    BehaviorTreeBuilder& condition(Condition c, Name name = Name{});
    BehaviorTreeBuilder& action(Name actionId, Name name = Name{});
    BehaviorTreeBuilder& wait(Duration d, Name name = Name{});

    [[nodiscard]] Result<std::shared_ptr<const BehaviorTreeDefinition>> build(const ActionRegistry& registry) const;

private:
    struct Pending {
        BehaviorTreeDefinition::Node node;
        Condition condition;
        Name actionId;
    };
    BehaviorTreeBuilder& open(NodeType type, Name name, u32 param = 0, u32 param2 = 0, Duration d = Duration{0});
    BehaviorTreeBuilder& leaf(Pending p);
    void closeNode(u32 index);
    void completeChild();

    Name m_name;
    std::vector<Pending> m_nodes;
    std::vector<u32> m_stack;
    std::vector<std::string> m_errors;
    u32 m_roots = 0;
};

class BehaviorTree final : public Behavior {
public:
    explicit BehaviorTree(std::shared_ptr<const BehaviorTreeDefinition> definition);

    Status tick(TickContext& ctx) override;
    void abort(TickContext& ctx) override;
    void reset() override;
    [[nodiscard]] Status status() const noexcept override { return m_root; }
    [[nodiscard]] Name kind() const noexcept override;
    void hash(axiontela::Fnv1a64& h) const override;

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
    };
    Status tickNode(u32 i, TickContext& ctx);
    Status tickComposite(u32 i, TickContext& ctx);
    void halt(u32 i, TickContext& ctx);
    void haltChildren(u32 i, TickContext& ctx, u32 except);
    [[nodiscard]] bool subtreeLocked(u32 i) const noexcept;
    void setStatus(u32 i, Status s, TickContext& ctx);

    std::shared_ptr<const BehaviorTreeDefinition> m_def;
    std::vector<NodeState> m_state;
    std::vector<ActionRunner> m_runners;
    Status m_root = Status::Idle;
    u64 m_ticks = 0;
};

} // namespace cognoryta
