#include <cognoryta/statemachine/StateMachine.hpp>

#include <algorithm>
#include <deque>
#include <unordered_map>

#include "debug/TraceEmit.hpp"

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {
namespace {

constexpr usize kMaxQueuedEvents = 256;
constexpr u32 kMaxHierarchyDepth = 64;
constexpr u32 kMaxPseudoDepth = 16;
using namespace cognoryta::literals;

bool isActivityTrigger(TransitionTrigger t) noexcept {
    return t == TransitionTrigger::ActivitySucceeded || t == TransitionTrigger::ActivityFailed ||
           t == TransitionTrigger::ActivityFinished;
}

const char* triggerName(TransitionTrigger t) noexcept {
    switch (t) {
    case TransitionTrigger::Condition: return "condition";
    case TransitionTrigger::Event: return "event";
    case TransitionTrigger::Timeout: return "timeout";
    case TransitionTrigger::ActivitySucceeded: return "activity-succeeded";
    case TransitionTrigger::ActivityFailed: return "activity-failed";
    case TransitionTrigger::ActivityFinished: return "activity-finished";
    case TransitionTrigger::Completion: return "completion";
    }
    return "?";
}

bool isPseudoKind(StateKind k) noexcept {
    return k == StateKind::ShallowHistory || k == StateKind::DeepHistory || k == StateKind::Choice ||
           k == StateKind::Junction || k == StateKind::Fork || k == StateKind::Join;
}

bool isFinalState(const StateDesc& d) noexcept {
    return d.final || d.kind == StateKind::Final;
}

} // namespace

const char* stateKindName(StateKind kind) noexcept {
    switch (kind) {
    case StateKind::Simple: return "Simple";
    case StateKind::Composite: return "Composite";
    case StateKind::Parallel: return "Parallel";
    case StateKind::Region: return "Region";
    case StateKind::ShallowHistory: return "ShallowHistory";
    case StateKind::DeepHistory: return "DeepHistory";
    case StateKind::Choice: return "Choice";
    case StateKind::Junction: return "Junction";
    case StateKind::Fork: return "Fork";
    case StateKind::Join: return "Join";
    case StateKind::Final: return "Final";
    }
    return "?";
}

std::string ValidationReport::summary() const {
    std::string s;
    for (const auto& e : errors) {
        s += (s.empty() ? "" : "; ") + e;
    }
    return s;
}

// ---- Builder ----------------------------------------------------------------------------------------------------

StateMachineBuilder::StateMachineBuilder(Name name) : m_name(name) {}

StateMachineBuilder& StateMachineBuilder::state(StateDesc desc) {
    m_states.push_back(std::move(desc));
    return *this;
}

StateMachineBuilder& StateMachineBuilder::transition(TransitionDesc desc) {
    m_transitions.push_back(std::move(desc));
    return *this;
}

StateMachineBuilder& StateMachineBuilder::initial(Name id) {
    m_initial = id;
    return *this;
}

StateMachineBuilder& StateMachineBuilder::transitionOrder(TransitionOrder order) {
    m_order = order;
    return *this;
}

StateMachineBuilder& StateMachineBuilder::maxTransitionsPerTick(u32 n) {
    m_maxTransitions = n == 0 ? 1 : n;
    return *this;
}

StateMachineBuilder& StateMachineBuilder::version(u32 v) {
    m_version = v == 0 ? 1 : v;
    return *this;
}

StateMachineBuilder& StateMachineBuilder::revision(u32 r) {
    m_revision = r == 0 ? 1 : r;
    return *this;
}

StateMachineBuilder& StateMachineBuilder::composite(Name id, Name initialChild, Name parent, Name activity) {
    StateDesc d;
    d.id = id;
    d.parent = parent;
    d.kind = StateKind::Composite;
    d.initialChild = initialChild;
    d.activity = activity;
    return state(std::move(d));
}

StateMachineBuilder& StateMachineBuilder::parallel(Name id, Name parent) {
    StateDesc d;
    d.id = id;
    d.parent = parent;
    d.kind = StateKind::Parallel;
    return state(std::move(d));
}

StateMachineBuilder& StateMachineBuilder::region(Name id, Name parent, Name initialChild) {
    StateDesc d;
    d.id = id;
    d.parent = parent;
    d.kind = StateKind::Region;
    d.initialChild = initialChild;
    return state(std::move(d));
}

StateMachineBuilder& StateMachineBuilder::history(Name id, Name parent, bool deep, Name defaultTarget) {
    StateDesc d;
    d.id = id;
    d.parent = parent;
    d.kind = deep ? StateKind::DeepHistory : StateKind::ShallowHistory;
    d.historyDefault = defaultTarget;
    return state(std::move(d));
}

StateMachineBuilder& StateMachineBuilder::choice(Name id, Name parent) {
    StateDesc d;
    d.id = id;
    d.parent = parent;
    d.kind = StateKind::Choice;
    return state(std::move(d));
}

StateMachineBuilder& StateMachineBuilder::junction(Name id, Name parent) {
    StateDesc d;
    d.id = id;
    d.parent = parent;
    d.kind = StateKind::Junction;
    return state(std::move(d));
}

StateMachineBuilder& StateMachineBuilder::fork(Name id, std::vector<Name> targets, Name parent) {
    StateDesc d;
    d.id = id;
    d.parent = parent;
    d.kind = StateKind::Fork;
    d.forkTargets = std::move(targets);
    return state(std::move(d));
}

StateMachineBuilder& StateMachineBuilder::join(Name id, Name parent) {
    StateDesc d;
    d.id = id;
    d.parent = parent;
    d.kind = StateKind::Join;
    return state(std::move(d));
}

StateMachineBuilder& StateMachineBuilder::onCondition(Name from, Name to, Condition guard, i32 priority) {
    TransitionDesc t;
    t.from = from;
    t.to = to;
    t.trigger = TransitionTrigger::Condition;
    t.guard = std::move(guard);
    t.priority = priority;
    return transition(std::move(t));
}

StateMachineBuilder& StateMachineBuilder::onEvent(Name from, Name to, Name event, Condition guard, i32 priority) {
    TransitionDesc t;
    t.from = from;
    t.to = to;
    t.trigger = TransitionTrigger::Event;
    t.event = event;
    t.guard = std::move(guard);
    t.priority = priority;
    return transition(std::move(t));
}

StateMachineBuilder& StateMachineBuilder::onTimeout(Name from, Name to, Duration after, i32 priority) {
    TransitionDesc t;
    t.from = from;
    t.to = to;
    t.trigger = TransitionTrigger::Timeout;
    t.timeout = after;
    t.priority = priority;
    return transition(std::move(t));
}

StateMachineBuilder& StateMachineBuilder::onSuccess(Name from, Name to, i32 priority) {
    TransitionDesc t;
    t.from = from;
    t.to = to;
    t.trigger = TransitionTrigger::ActivitySucceeded;
    t.priority = priority;
    return transition(std::move(t));
}

StateMachineBuilder& StateMachineBuilder::onFailure(Name from, Name to, i32 priority) {
    TransitionDesc t;
    t.from = from;
    t.to = to;
    t.trigger = TransitionTrigger::ActivityFailed;
    t.priority = priority;
    return transition(std::move(t));
}

StateMachineBuilder& StateMachineBuilder::onFinished(Name from, Name to, i32 priority) {
    TransitionDesc t;
    t.from = from;
    t.to = to;
    t.trigger = TransitionTrigger::ActivityFinished;
    t.priority = priority;
    return transition(std::move(t));
}

StateMachineBuilder& StateMachineBuilder::onCompletion(Name from, Name to, Condition guard, i32 priority) {
    TransitionDesc t;
    t.from = from;
    t.to = to;
    t.trigger = TransitionTrigger::Completion;
    t.guard = std::move(guard);
    t.priority = priority;
    return transition(std::move(t));
}

StateMachineBuilder& StateMachineBuilder::onLocal(Name from, Name to, Name event, Condition guard, i32 priority) {
    TransitionDesc t;
    t.from = from;
    t.to = to;
    t.trigger = event.valid() ? TransitionTrigger::Event : TransitionTrigger::Condition;
    t.event = event;
    t.guard = std::move(guard);
    t.priority = priority;
    t.kind = TransitionKind::Local;
    return transition(std::move(t));
}

ValidationReport StateMachineBuilder::validate(const ActionRegistry* registry) const {
    ValidationReport r;
    std::unordered_map<Name, u32> index;
    if (m_states.empty()) {
        r.errors.push_back("state machine has no states");
        return r;
    }
    for (u32 i = 0; i < m_states.size(); ++i) {
        const StateDesc& s = m_states[i];
        if (!s.id.valid()) {
            r.errors.push_back("state #" + std::to_string(i) + " has no id");
            continue;
        }
        if (!index.try_emplace(s.id, i).second) {
            r.errors.push_back("duplicate state id '" + nameString(s.id) + "'");
        }
        if (isFinalState(s) && s.finalStatus != Status::Success && s.finalStatus != Status::Failure) {
            r.errors.push_back("final state '" + nameString(s.id) + "' must end with Success or Failure");
        }
        if (registry != nullptr && s.activity.valid() && registry->find(s.activity) == nullptr) {
            r.errors.push_back("state '" + nameString(s.id) + "' activity '" + nameString(s.activity) +
                               "' is not registered");
        }
    }
    if (!m_initial.valid()) {
        r.errors.push_back("no initial state");
    } else if (!index.contains(m_initial)) {
        r.errors.push_back("initial state '" + nameString(m_initial) + "' does not exist");
    }

    // 계층 구조 검증
    std::vector<u32> regionCounts(m_states.size(), 0);
    for (u32 i = 0; i < m_states.size(); ++i) {
        const StateDesc& s = m_states[i];
        if (!s.id.valid()) {
            continue;
        }
        if (s.parent.valid()) {
            auto pit = index.find(s.parent);
            if (pit == index.end()) {
                r.errors.push_back("state '" + nameString(s.id) + "' has unknown parent '" + nameString(s.parent) + "'");
            } else {
                const StateDesc& p = m_states[pit->second];
                if (p.kind == StateKind::Parallel && s.kind != StateKind::Region && !isPseudoKind(s.kind)) {
                    r.errors.push_back("child '" + nameString(s.id) + "' of parallel state '" + nameString(p.id) +
                                       "' must be a Region");
                }
                if (p.kind == StateKind::Parallel && s.kind == StateKind::Region) {
                    ++regionCounts[pit->second];
                }
                // 순환 부모 검출
                u32 cur = pit->second;
                u32 steps = 0;
                while (cur != StateMachineDefinition::kNoState) {
                    if (cur == i) {
                        r.errors.push_back("cycle detected in parent hierarchy of state '" + nameString(s.id) + "'");
                        break;
                    }
                    if (++steps > kMaxHierarchyDepth) {
                        r.errors.push_back("hierarchy depth limit exceeded for state '" + nameString(s.id) + "'");
                        break;
                    }
                    const Name gp = m_states[cur].parent;
                    if (!gp.valid() || !index.contains(gp)) {
                        break;
                    }
                    cur = index.at(gp);
                }
            }
        } else if (s.kind == StateKind::Region) {
            r.errors.push_back("region '" + nameString(s.id) + "' must have a Parallel parent");
        }

        if (s.kind == StateKind::Composite || s.kind == StateKind::Region) {
            if (!s.initialChild.valid()) {
                r.errors.push_back("composite/region state '" + nameString(s.id) + "' requires initialChild");
            } else if (!index.contains(s.initialChild)) {
                r.errors.push_back("composite/region state '" + nameString(s.id) + "' has unknown initialChild '" +
                                   nameString(s.initialChild) + "'");
            } else if (m_states[index.at(s.initialChild)].parent != s.id) {
                r.errors.push_back("initialChild '" + nameString(s.initialChild) + "' is not a direct child of '" +
                                   nameString(s.id) + "'");
            }
        }
        if ((s.kind == StateKind::ShallowHistory || s.kind == StateKind::DeepHistory)) {
            if (!s.parent.valid()) {
                r.errors.push_back("history state '" + nameString(s.id) + "' must have a parent state");
            }
            if (s.historyDefault.valid() && !index.contains(s.historyDefault)) {
                r.errors.push_back("history state '" + nameString(s.id) + "' has unknown historyDefault '" +
                                   nameString(s.historyDefault) + "'");
            }
        }
        if (s.kind == StateKind::Fork) {
            if (s.forkTargets.empty()) {
                r.errors.push_back("fork state '" + nameString(s.id) + "' must have at least one forkTarget");
            }
            for (Name tgt : s.forkTargets) {
                if (!index.contains(tgt)) {
                    r.errors.push_back("fork state '" + nameString(s.id) + "' has unknown forkTarget '" +
                                       nameString(tgt) + "'");
                }
            }
        }
    }
    for (u32 i = 0; i < m_states.size(); ++i) {
        if (m_states[i].kind == StateKind::Parallel && regionCounts[i] == 0) {
            r.errors.push_back("parallel state '" + nameString(m_states[i].id) + "' has no Region children");
        }
    }

    for (usize i = 0; i < m_transitions.size(); ++i) {
        const TransitionDesc& t = m_transitions[i];
        const std::string where = "transition #" + std::to_string(i) + " (" + nameString(t.from) + " -> " +
                                  nameString(t.to) + ", " + triggerName(t.trigger) + ")";
        if (t.from.valid() && !index.contains(t.from)) {
            r.errors.push_back(where + ": unknown source state");
        }
        if ((t.kind == TransitionKind::External || t.kind == TransitionKind::Local) && !index.contains(t.to)) {
            r.errors.push_back(where + ": unknown target state");
        }
        if (t.kind == TransitionKind::Internal && !t.from.valid()) {
            r.errors.push_back(where + ": internal transition needs a source state");
        }
        if (t.kind == TransitionKind::Local && !t.from.valid()) {
            r.errors.push_back(where + ": local transition needs a source state");
        }
        if (t.trigger == TransitionTrigger::Event && !t.event.valid()) {
            r.errors.push_back(where + ": event transition without event");
        }
        if (t.trigger == TransitionTrigger::Timeout && t.timeout.count() <= 0) {
            r.errors.push_back(where + ": timeout must be positive");
        }
        if (!t.guard.valid()) {
            r.errors.push_back(where + ": guard condition is invalid (too deep)");
        }
        if (isActivityTrigger(t.trigger)) {
            if (!t.from.valid()) {
                r.errors.push_back(where + ": activity transition needs a source state");
            } else if (auto it = index.find(t.from); it != index.end() && !m_states[it->second].activity.valid()) {
                r.errors.push_back(where + ": source state has no activity");
            }
        }
        // 모호한 전이: 같은 출발 · 트리거 · 이벤트 · 우선순위 · 시간의 무조건 External 전이 둘
        for (usize j = 0; j < i; ++j) {
            const TransitionDesc& u = m_transitions[j];
            if (u.from == t.from && u.trigger == t.trigger && u.event == t.event && u.priority == t.priority &&
                u.timeout == t.timeout && u.guard.empty() && t.guard.empty() && u.to != t.to) {
                r.errors.push_back(where + ": ambiguous with transition #" + std::to_string(j) +
                                   " (same trigger and priority, no guards)");
            }
        }
    }
    if (!r.errors.empty()) {
        return r;
    }

    // 도달 가능성 (경고) — 계층 초기 자식 · Parallel 영역 · Fork 대상 포함
    std::vector<bool> reach(m_states.size(), false);
    std::deque<u32> work;
    const u32 init = index.at(m_initial);
    auto mark = [&](u32 idx) {
        if (!reach[idx]) {
            reach[idx] = true;
            work.push_back(idx);
        }
    };
    mark(init);
    while (!work.empty()) {
        const u32 s = work.front();
        work.pop_front();
        const StateDesc& sd = m_states[s];
        if ((sd.kind == StateKind::Composite || sd.kind == StateKind::Region) && sd.initialChild.valid()) {
            mark(index.at(sd.initialChild));
        }
        if (sd.kind == StateKind::Parallel) {
            for (u32 c = 0; c < m_states.size(); ++c) {
                if (m_states[c].parent == sd.id && m_states[c].kind == StateKind::Region) {
                    mark(c);
                }
            }
        }
        if (sd.kind == StateKind::Fork) {
            for (Name tgt : sd.forkTargets) {
                mark(index.at(tgt));
            }
        }
        if ((sd.kind == StateKind::ShallowHistory || sd.kind == StateKind::DeepHistory) && sd.historyDefault.valid()) {
            mark(index.at(sd.historyDefault));
        }
        for (const TransitionDesc& t : m_transitions) {
            if (t.kind == TransitionKind::Internal) {
                continue;
            }
            if (!t.from.valid() || index.at(t.from) == s) {
                mark(index.at(t.to));
            }
        }
    }
    bool hasAny = false;
    for (const TransitionDesc& t : m_transitions) {
        hasAny = hasAny || !t.from.valid();
    }
    for (u32 i = 0; i < m_states.size(); ++i) {
        if (!reach[i]) {
            r.warnings.push_back("state '" + nameString(m_states[i].id) + "' is unreachable from the initial state");
        }
        if (!isFinalState(m_states[i]) && !hasAny && m_states[i].kind == StateKind::Simple) {
            const bool out = std::any_of(m_transitions.begin(), m_transitions.end(),
                                         [&](const TransitionDesc& t) { return t.from == m_states[i].id; });
            if (!out && !m_states[i].parent.valid()) {
                r.warnings.push_back("non-final state '" + nameString(m_states[i].id) + "' has no outgoing transitions");
            }
        }
    }
    return r;
}

Result<std::shared_ptr<const StateMachineDefinition>> StateMachineBuilder::build(const ActionRegistry* registry) const {
    ValidationReport report = validate(registry);
    if (!report.ok()) {
        return makeError(ErrorCode::ValidationFailed, report.summary(), nameString(m_name));
    }
    auto def = std::make_shared<StateMachineDefinition>();
    def->m_name = m_name;
    def->m_maxTransitions = m_maxTransitions;
    def->m_order = m_order;
    def->m_version = m_version;
    def->m_revision = m_revision;

    std::unordered_map<Name, u32> index;
    for (u32 i = 0; i < m_states.size(); ++i) {
        index.emplace(m_states[i].id, i);
        StateMachineDefinition::State s;
        s.desc = m_states[i];
        if (s.desc.kind == StateKind::Final) {
            s.desc.final = true;
        }
        if (registry != nullptr && s.desc.activity.valid()) {
            s.activity = registry->find(s.desc.activity);
        }
        if (s.desc.parent.valid() || s.desc.kind != StateKind::Simple || !s.desc.deferredEvents.empty()) {
            def->m_hasHierarchy = true;
        }
        def->m_states.push_back(std::move(s));
    }
    // 부모 · 자식 · 초기 자식 · Fork 대상 인덱스 연결
    for (u32 i = 0; i < def->m_states.size(); ++i) {
        auto& st = def->m_states[i];
        if (st.desc.parent.valid()) {
            st.parent = index.at(st.desc.parent);
            def->m_states[st.parent].children.push_back(i);
        }
        if (st.desc.initialChild.valid()) {
            st.initialChild = index.at(st.desc.initialChild);
        }
        if (st.desc.historyDefault.valid()) {
            st.historyDefault = index.at(st.desc.historyDefault);
        }
        for (Name tgt : st.desc.forkTargets) {
            st.forkTargetIndices.push_back(index.at(tgt));
        }
    }
    for (u32 i = 0; i < def->m_states.size(); ++i) {
        u32 d = 0;
        u32 p = def->m_states[i].parent;
        while (p != StateMachineDefinition::kNoState) {
            ++d;
            p = def->m_states[p].parent;
        }
        def->m_states[i].depth = d;
    }

    def->m_initial = index.at(m_initial);
    for (const TransitionDesc& t : m_transitions) {
        StateMachineDefinition::Transition tr;
        tr.desc = t;
        tr.from = t.from.valid() ? index.at(t.from) : StateMachineDefinition::kAnyState;
        tr.to = (t.kind == TransitionKind::External || t.kind == TransitionKind::Local) ? index.at(t.to) : tr.from;
        if (t.kind == TransitionKind::Local || t.trigger == TransitionTrigger::Completion) {
            def->m_hasHierarchy = true;
        }
        def->m_transitions.push_back(std::move(tr));
    }
    // 상태별 전이 목록: 우선순위 큰 것 → 선언 순서
    std::vector<u32> order(def->m_transitions.size());
    for (u32 i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::stable_sort(order.begin(), order.end(), [&](u32 a, u32 b) {
        return def->m_transitions[a].desc.priority > def->m_transitions[b].desc.priority;
    });
    for (u32 i : order) {
        const u32 from = def->m_transitions[i].from;
        if (from == StateMachineDefinition::kAnyState) {
            def->m_any.push_back(i);
        } else {
            def->m_states[from].transitions.push_back(i);
        }
    }
    return std::shared_ptr<const StateMachineDefinition>(std::move(def));
}

std::optional<u32> StateMachineDefinition::findState(Name id) const noexcept {
    for (u32 i = 0; i < m_states.size(); ++i) {
        if (m_states[i].desc.id == id) {
            return i;
        }
    }
    return std::nullopt;
}

bool StateMachineDefinition::isAncestor(u32 ancestor, u32 descendant) const noexcept {
    if (ancestor >= m_states.size() || descendant >= m_states.size()) {
        return false;
    }
    u32 cur = m_states[descendant].parent;
    while (cur != kNoState) {
        if (cur == ancestor) {
            return true;
        }
        cur = m_states[cur].parent;
    }
    return false;
}

u32 StateMachineDefinition::lowestCommonAncestor(u32 a, u32 b) const noexcept {
    if (a >= m_states.size() || b >= m_states.size()) {
        return kNoState;
    }
    while (m_states[a].depth > m_states[b].depth) {
        a = m_states[a].parent;
    }
    while (m_states[b].depth > m_states[a].depth) {
        b = m_states[b].parent;
    }
    while (a != b) {
        a = m_states[a].parent;
        b = m_states[b].parent;
        if (a == kNoState || b == kNoState) {
            return kNoState;
        }
    }
    return a;
}

// ---- Instance ---------------------------------------------------------------------------------------------------

StateMachine::StateMachine(std::shared_ptr<const StateMachineDefinition> definition,
                           std::shared_ptr<const ActionRegistry> registry)
    : m_def(std::move(definition)), m_registry(std::move(registry)) {
    if (m_def && m_def->hasHierarchy()) {
        initHierarchyStorage();
    }
}

void StateMachine::initHierarchyStorage() {
    const usize n = m_def->states().size();
    m_active.assign(n, 0);
    m_enterTimes.assign(n, Duration{0});
    m_shallowHistory.assign(n, StateMachineDefinition::kNoState);
    m_deepHistory.assign(n, {});
    m_parked.resize(n);
}

Name StateMachine::kind() const noexcept {
    return "StateMachine"_n;
}

Name StateMachine::currentState() const noexcept {
    if (!m_started) {
        return Name{};
    }
    return m_def->states()[m_current].desc.id;
}

std::vector<Name> StateMachine::activeStates() const {
    std::vector<Name> out;
    if (!m_started) {
        return out;
    }
    if (!m_def->hasHierarchy()) {
        out.push_back(m_def->states()[m_current].desc.id);
        return out;
    }
    for (u32 i = 0; i < m_active.size(); ++i) {
        if (m_active[i]) {
            out.push_back(m_def->states()[i].desc.id);
        }
    }
    return out;
}

bool StateMachine::isStateActive(Name id) const noexcept {
    if (!m_started) {
        return false;
    }
    auto idx = m_def->findState(id);
    if (!idx) {
        return false;
    }
    if (!m_def->hasHierarchy()) {
        return m_current == *idx;
    }
    return *idx < m_active.size() && m_active[*idx] != 0;
}

// ---- 평탄 FSM 고속 경로 (v0.1.0 유지) ---------------------------------------------------------------------------

bool StateMachine::locked() const noexcept {
    const ActionStatus s = m_activity.status();
    return (s == ActionStatus::Running || s == ActionStatus::Suspended) && !m_activity.interruptible();
}

void StateMachine::enter(TickContext& ctx, u32 state) {
    m_current = state;
    m_enterTime = ctx.now;
    const auto& st = m_def->states()[state];
    if (m_parked.size() != m_def->states().size()) {
        m_parked.resize(m_def->states().size());
    }
    m_activity = std::move(m_parked[state]);
    if (st.desc.activity.valid()) {
        std::shared_ptr<const ActionDefinition> def = st.activity;
        if (!def && m_registry) {
            def = m_registry->find(st.desc.activity);
        }
        if (!def) {
            COGNORYTA_TRACE(ctx, TraceKind::Error, st.desc.activity, 0, state, "UnknownAction"_n);
        }
        m_activity.assign(std::move(def));
    } else {
        m_activity.assign(nullptr);
    }
    COGNORYTA_TRACE(ctx, TraceKind::StateEnter, st.desc.id, 0, state);
    if (st.desc.onEnter) {
        st.desc.onEnter(ctx);
    }
    if (st.desc.final) {
        m_status = st.desc.finalStatus;
    }
}

void StateMachine::exit(TickContext& ctx) {
    const auto& st = m_def->states()[m_current];
    m_activity.cancel(ctx);
    if (m_current < m_parked.size()) {
        m_parked[m_current] = std::move(m_activity);
        m_activity = ActionRunner();
    }
    if (st.desc.onExit) {
        st.desc.onExit(ctx);
    }
    COGNORYTA_TRACE(ctx, TraceKind::StateExit, st.desc.id, 0, m_current);
}

void StateMachine::fire(TickContext& ctx, u32 transition) {
    const auto& t = m_def->transitions()[transition];
    const Name fromId = m_def->states()[m_current].desc.id;
    ++m_transitionCount;
    if (t.desc.kind == TransitionKind::Internal) {
        COGNORYTA_TRACE(ctx, TraceKind::Transition, fromId, 0, transition, fromId);
        if (t.desc.effect) {
            t.desc.effect(ctx);
        }
        return;
    }
    exit(ctx);
    COGNORYTA_TRACE(ctx, TraceKind::Transition, m_def->states()[t.to].desc.id, 0, transition, fromId);
    if (t.desc.effect) {
        t.desc.effect(ctx);
    }
    enter(ctx, t.to);
}

bool StateMachine::transitionEnabled(const TickContext& ctx, const StateMachineDefinition::Transition& t,
                                     Name event) const {
    if (t.from == StateMachineDefinition::kAnyState && t.to == m_current &&
        t.desc.kind == TransitionKind::External) {
        return false;
    }
    const ActionStatus a = m_activity.status();
    switch (t.desc.trigger) {
    case TransitionTrigger::Event:
        if (!event.valid() || t.desc.event != event) {
            return false;
        }
        break;
    case TransitionTrigger::Condition:
        if (event.valid()) {
            return false;
        }
        break;
    case TransitionTrigger::Timeout:
        if (event.valid() || ctx.now - m_enterTime < t.desc.timeout) {
            return false;
        }
        break;
    case TransitionTrigger::ActivitySucceeded:
        if (event.valid() || a != ActionStatus::Succeeded) {
            return false;
        }
        break;
    case TransitionTrigger::ActivityFailed:
        if (event.valid() ||
            !(a == ActionStatus::Failed || a == ActionStatus::Cancelled || a == ActionStatus::TimedOut)) {
            return false;
        }
        break;
    case TransitionTrigger::ActivityFinished:
        if (event.valid() || !isFinished(a)) {
            return false;
        }
        break;
    case TransitionTrigger::Completion: return false;
    }
    return t.desc.guard.evaluate(ctx);
}

std::optional<u32> StateMachine::select(const TickContext& ctx, Name event, bool eventPhase) const {
    const Name ev = eventPhase ? event : Name{};
    const auto& transitions = m_def->transitions();
    const std::vector<u32>& own = m_def->states()[m_current].transitions;
    const std::vector<u32>& any = m_def->anyStateTransitions();
    if (m_def->transitionOrder() == TransitionOrder::Unified) {
        usize a = 0;
        usize b = 0;
        while (a < own.size() || b < any.size()) {
            u32 i = 0;
            if (b >= any.size()) {
                i = own[a++];
            } else if (a >= own.size()) {
                i = any[b++];
            } else {
                const i32 pa = transitions[own[a]].desc.priority;
                const i32 pb = transitions[any[b]].desc.priority;
                i = (pa > pb || (pa == pb && own[a] < any[b])) ? own[a++] : any[b++];
            }
            if (transitionEnabled(ctx, transitions[i], ev)) {
                return i;
            }
        }
        return std::nullopt;
    }
    std::optional<u32> best;
    for (u32 i : own) {
        if (transitionEnabled(ctx, transitions[i], ev)) {
            best = i;
            break;
        }
    }
    for (u32 i : any) {
        const auto& t = transitions[i];
        if (best && transitions[*best].desc.priority >= t.desc.priority) {
            break;
        }
        if (transitionEnabled(ctx, t, ev)) {
            best = i;
            break;
        }
    }
    return best;
}

// ---- HFSM · Statechart 경로 (v0.2.0) ---------------------------------------------------------------------------

void StateMachine::enterSingleState(TickContext& ctx, u32 state) {
    if (m_active[state]) {
        return;
    }
    m_active[state] = 1;
    m_enterTimes[state] = ctx.now;
    m_current = state;
    m_enterTime = ctx.now;

    const auto& st = m_def->states()[state];
    if (st.desc.activity.valid()) {
        std::shared_ptr<const ActionDefinition> def = st.activity;
        if (!def && m_registry) {
            def = m_registry->find(st.desc.activity);
        }
        if (!def) {
            COGNORYTA_TRACE(ctx, TraceKind::Error, st.desc.activity, 0, state, "UnknownAction"_n);
        }
        m_parked[state].assign(std::move(def));
    } else {
        m_parked[state].assign(nullptr);
    }
    COGNORYTA_TRACE(ctx, TraceKind::StateEnter, st.desc.id, 0, state);
    if (st.desc.onEnter) {
        st.desc.onEnter(ctx);
    }
    if (isFinalState(st.desc) && st.parent == StateMachineDefinition::kNoState) {
        m_status = st.desc.finalStatus;
    }
}

void StateMachine::enterDownward(TickContext& ctx, u32 state, u32 pseudoDepth) {
    if (pseudoDepth >= kMaxPseudoDepth || isTerminal(m_status)) {
        return;
    }
    const auto& st = m_def->states()[state];
    switch (st.desc.kind) {
    case StateKind::Composite:
    case StateKind::Region:
        if (st.initialChild != StateMachineDefinition::kNoState) {
            enterSingleState(ctx, st.initialChild);
            enterDownward(ctx, st.initialChild, pseudoDepth + 1);
        }
        break;
    case StateKind::Parallel:
        for (u32 c : st.children) {
            if (m_def->states()[c].desc.kind == StateKind::Region) {
                enterSingleState(ctx, c);
                enterDownward(ctx, c, pseudoDepth + 1);
            }
        }
        break;
    case StateKind::ShallowHistory: {
        m_active[state] = 0; // 의사 상태는 활성으로 남지 않음
        const u32 parent = st.parent;
        u32 target = (parent != StateMachineDefinition::kNoState) ? m_shallowHistory[parent] : StateMachineDefinition::kNoState;
        if (target == StateMachineDefinition::kNoState) {
            target = st.historyDefault != StateMachineDefinition::kNoState
                         ? st.historyDefault
                         : (parent != StateMachineDefinition::kNoState ? m_def->states()[parent].initialChild
                                                                       : StateMachineDefinition::kNoState);
        }
        if (target != StateMachineDefinition::kNoState) {
            enterStateTree(ctx, target, parent);
        }
        break;
    }
    case StateKind::DeepHistory: {
        m_active[state] = 0;
        const u32 parent = st.parent;
        if (parent != StateMachineDefinition::kNoState && !m_deepHistory[parent].empty()) {
            const auto saved = m_deepHistory[parent];
            for (u32 leaf : saved) {
                enterStateTree(ctx, leaf, parent);
            }
        } else {
            u32 target = st.historyDefault != StateMachineDefinition::kNoState
                             ? st.historyDefault
                             : (parent != StateMachineDefinition::kNoState ? m_def->states()[parent].initialChild
                                                                           : StateMachineDefinition::kNoState);
            if (target != StateMachineDefinition::kNoState) {
                enterStateTree(ctx, target, parent);
            }
        }
        break;
    }
    case StateKind::Choice:
    case StateKind::Junction: {
        m_active[state] = 0;
        for (u32 ti : st.transitions) {
            const auto& t = m_def->transitions()[ti];
            if (t.desc.guard.evaluate(ctx)) {
                ++m_transitionCount;
                COGNORYTA_TRACE(ctx, TraceKind::Transition, m_def->states()[t.to].desc.id, 0, ti, st.desc.id);
                if (t.desc.effect) {
                    t.desc.effect(ctx);
                }
                const u32 lca = m_def->lowestCommonAncestor(state, t.to);
                enterStateTree(ctx, t.to, lca);
                break;
            }
        }
        break;
    }
    case StateKind::Fork: {
        m_active[state] = 0;
        if (!st.forkTargetIndices.empty()) {
            // 모든 forkTarget 의 공통 Parallel 조상을 먼저 진입하고, 각 대상에 직접 진입한다
            for (u32 tgt : st.forkTargetIndices) {
                enterStateTree(ctx, tgt, StateMachineDefinition::kNoState);
            }
            // forkTarget 에 지정되지 않은 형제 Region 도 초기 자식으로 활성화
            for (u32 tgt : st.forkTargetIndices) {
                u32 p = m_def->states()[tgt].parent;
                while (p != StateMachineDefinition::kNoState) {
                    if (m_def->states()[p].desc.kind == StateKind::Parallel) {
                        for (u32 reg : m_def->states()[p].children) {
                            if (m_def->states()[reg].desc.kind == StateKind::Region && !m_active[reg]) {
                                enterSingleState(ctx, reg);
                                enterDownward(ctx, reg, pseudoDepth + 1);
                            }
                        }
                    }
                    p = m_def->states()[p].parent;
                }
            }
        }
        break;
    }
    case StateKind::Join: {
        m_active[state] = 0;
        for (u32 ti : st.transitions) {
            const auto& t = m_def->transitions()[ti];
            if (t.desc.guard.evaluate(ctx)) {
                ++m_transitionCount;
                COGNORYTA_TRACE(ctx, TraceKind::Transition, m_def->states()[t.to].desc.id, 0, ti, st.desc.id);
                if (t.desc.effect) {
                    t.desc.effect(ctx);
                }
                enterStateTree(ctx, t.to, StateMachineDefinition::kNoState);
                break;
            }
        }
        break;
    }
    default: break;
    }
}

void StateMachine::enterStateTree(TickContext& ctx, u32 target, u32 stopAncestor) {
    // target 부터 stopAncestor 직전까지 조상을 모아 외부 → 내부 순으로 진입
    std::vector<u32> path;
    u32 cur = target;
    while (cur != StateMachineDefinition::kNoState && cur != stopAncestor) {
        path.push_back(cur);
        cur = m_def->states()[cur].parent;
    }
    for (usize i = path.size(); i-- > 0;) {
        const u32 s = path[i];
        const bool wasActive = m_active[s] != 0;
        if (!wasActive) {
            enterSingleState(ctx, s);
            // Parallel 상태에 특정 자식을 통해 진입할 때는 다른 형제 Region 도 활성화
            if (i > 0 && m_def->states()[s].desc.kind == StateKind::Parallel) {
                const u32 nextOnPath = path[i - 1];
                for (u32 reg : m_def->states()[s].children) {
                    if (reg != nextOnPath && m_def->states()[reg].desc.kind == StateKind::Region && !m_active[reg]) {
                        enterSingleState(ctx, reg);
                        enterDownward(ctx, reg, 0);
                    }
                }
            }
        }
    }
    enterDownward(ctx, target, 0);
}

void StateMachine::recordHistory(u32 compositeState) {
    const auto& st = m_def->states()[compositeState];
    if (st.desc.kind != StateKind::Composite && st.desc.kind != StateKind::Region) {
        return;
    }
    for (u32 c : st.children) {
        if (m_active[c] && !isPseudoKind(m_def->states()[c].desc.kind)) {
            m_shallowHistory[compositeState] = c;
            break;
        }
    }
    // Deep History: 이 composite 아래에서 현재 활성인 모든 리프 상태 기록
    std::vector<u32> leaves;
    auto collectLeaves = [&](auto& self, u32 s) -> void {
        bool hasActiveChild = false;
        for (u32 c : m_def->states()[s].children) {
            if (m_active[c]) {
                hasActiveChild = true;
                self(self, c);
            }
        }
        if (!hasActiveChild && s != compositeState && !isPseudoKind(m_def->states()[s].desc.kind)) {
            leaves.push_back(s);
        }
    };
    collectLeaves(collectLeaves, compositeState);
    if (!leaves.empty()) {
        m_deepHistory[compositeState] = std::move(leaves);
    }
}

void StateMachine::exitSubtree(TickContext& ctx, u32 state) {
    if (!m_active[state]) {
        return;
    }
    const auto& st = m_def->states()[state];
    recordHistory(state);
    // 내부 → 외부 (역순)
    for (usize i = st.children.size(); i-- > 0;) {
        const u32 c = st.children[i];
        if (m_active[c]) {
            exitSubtree(ctx, c);
        }
    }
    m_parked[state].cancel(ctx);
    if (st.desc.onExit) {
        st.desc.onExit(ctx);
    }
    COGNORYTA_TRACE(ctx, TraceKind::StateExit, st.desc.id, 0, state);
    m_active[state] = 0;
}

bool StateMachine::isStateCompleted(u32 state) const noexcept {
    if (!m_active[state]) {
        return false;
    }
    const auto& st = m_def->states()[state];
    if (st.desc.kind == StateKind::Composite || st.desc.kind == StateKind::Region) {
        for (u32 c : st.children) {
            if (m_active[c] && isFinalState(m_def->states()[c].desc)) {
                return true;
            }
        }
        return false;
    }
    if (st.desc.kind == StateKind::Parallel) {
        bool hasRegion = false;
        for (u32 reg : st.children) {
            if (m_def->states()[reg].desc.kind == StateKind::Region) {
                hasRegion = true;
                if (!isStateCompleted(reg)) {
                    return false;
                }
            }
        }
        return hasRegion;
    }
    return false;
}

bool StateMachine::hierarchyTransitionEnabled(const TickContext& ctx, const StateMachineDefinition::Transition& t,
                                              u32 ownerState, Name event) const {
    if (t.from == StateMachineDefinition::kAnyState && m_active[t.to] && t.desc.kind == TransitionKind::External) {
        return false;
    }
    const ActionStatus a = ownerState < m_parked.size() ? m_parked[ownerState].status() : ActionStatus::Ready;
    const Duration enterAt = ownerState < m_enterTimes.size() ? m_enterTimes[ownerState] : m_enterTime;
    switch (t.desc.trigger) {
    case TransitionTrigger::Event:
        if (!event.valid() || t.desc.event != event) {
            return false;
        }
        break;
    case TransitionTrigger::Condition:
        if (event.valid()) {
            return false;
        }
        break;
    case TransitionTrigger::Timeout:
        if (event.valid() || ctx.now - enterAt < t.desc.timeout) {
            return false;
        }
        break;
    case TransitionTrigger::ActivitySucceeded:
        if (event.valid() || a != ActionStatus::Succeeded) {
            return false;
        }
        break;
    case TransitionTrigger::ActivityFailed:
        if (event.valid() ||
            !(a == ActionStatus::Failed || a == ActionStatus::Cancelled || a == ActionStatus::TimedOut)) {
            return false;
        }
        break;
    case TransitionTrigger::ActivityFinished:
        if (event.valid() || !isFinished(a)) {
            return false;
        }
        break;
    case TransitionTrigger::Completion:
        if (event.valid() || !isStateCompleted(ownerState)) {
            return false;
        }
        break;
    }
    return t.desc.guard.evaluate(ctx);
}

bool StateMachine::hierarchyLocked(u32 root) const noexcept {
    if (!m_active[root]) {
        return false;
    }
    const ActionStatus s = m_parked[root].status();
    if ((s == ActionStatus::Running || s == ActionStatus::Suspended) && !m_parked[root].interruptible()) {
        return true;
    }
    for (u32 c : m_def->states()[root].children) {
        if (m_active[c] && hierarchyLocked(c)) {
            return true;
        }
    }
    return false;
}

std::optional<u32> StateMachine::selectFromSubtree(const TickContext& ctx, u32 root, Name event,
                                                   bool eventPhase) const {
    if (!m_active[root]) {
        return std::nullopt;
    }
    const Name ev = eventPhase ? event : Name{};
    const auto& st = m_def->states()[root];
    // 자식 우선 (가장 깊은 활성 리프 → 조상 순)
    for (u32 c : st.children) {
        if (m_active[c]) {
            if (auto sub = selectFromSubtree(ctx, c, event, eventPhase)) {
                return sub;
            }
        }
    }
    if (hierarchyLocked(root)) {
        return std::nullopt;
    }
    for (u32 ti : st.transitions) {
        if (hierarchyTransitionEnabled(ctx, m_def->transitions()[ti], root, ev)) {
            return ti;
        }
    }
    return std::nullopt;
}

bool StateMachine::isEventDeferred(Name event) const noexcept {
    for (u32 i = 0; i < m_active.size(); ++i) {
        if (!m_active[i]) {
            continue;
        }
        const auto& defEvs = m_def->states()[i].desc.deferredEvents;
        if (std::find(defEvs.begin(), defEvs.end(), event) != defEvs.end()) {
            return true;
        }
    }
    return false;
}

void StateMachine::fireHierarchy(TickContext& ctx, u32 transition) {
    const auto& t = m_def->transitions()[transition];
    const u32 src = (t.from == StateMachineDefinition::kAnyState) ? m_current : t.from;
    const Name fromId = m_def->states()[src].desc.id;
    ++m_transitionCount;

    if (t.desc.kind == TransitionKind::Internal) {
        COGNORYTA_TRACE(ctx, TraceKind::Transition, fromId, 0, transition, fromId);
        if (t.desc.effect) {
            t.desc.effect(ctx);
        }
        return;
    }

    u32 lca = StateMachineDefinition::kNoState;
    if (t.desc.kind == TransitionKind::Local && t.from != StateMachineDefinition::kAnyState &&
        (m_def->isAncestor(t.from, t.to) || t.from == t.to)) {
        // Local 전이: from 자신은 떠나지 않고 자식들만 종료 → effect → 자식 진입
        lca = t.from;
        const auto& fromSt = m_def->states()[t.from];
        for (usize i = fromSt.children.size(); i-- > 0;) {
            if (m_active[fromSt.children[i]]) {
                exitSubtree(ctx, fromSt.children[i]);
            }
        }
    } else if (t.from == StateMachineDefinition::kAnyState) {
        // Global 전이: 모든 최상위 활성 상태 종료
        for (u32 i = static_cast<u32>(m_def->states().size()); i-- > 0;) {
            if (m_active[i] && m_def->states()[i].parent == StateMachineDefinition::kNoState) {
                exitSubtree(ctx, i);
            }
        }
    } else if (src == t.to) {
        // Self External 전이: src 자신을 종료하고 다시 진입
        lca = m_def->states()[src].parent;
        exitSubtree(ctx, src);
    } else {
        lca = m_def->lowestCommonAncestor(src, t.to);
        if (lca == src || lca == t.to) {
            // 조상 ↔ 자손 External 전이: lca 자체도 종료 · 재진입 (UML External 의미론)
            lca = m_def->states()[lca].parent;
        }
        // lca 의 직계 자식 중 src 를 포함하는 서브트리 종료
        u32 exitRoot = src;
        while (exitRoot != StateMachineDefinition::kNoState && m_def->states()[exitRoot].parent != lca) {
            exitRoot = m_def->states()[exitRoot].parent;
        }
        if (exitRoot != StateMachineDefinition::kNoState) {
            exitSubtree(ctx, exitRoot);
        }
    }

    COGNORYTA_TRACE(ctx, TraceKind::Transition, m_def->states()[t.to].desc.id, 0, transition, fromId);
    if (t.desc.effect) {
        t.desc.effect(ctx);
    }
    enterStateTree(ctx, t.to, lca);

    // 상태가 바뀌었으므로 보류 중이던 Deferred Event 를 다시 큐에 올려 재평가한다
    if (!m_deferred.empty()) {
        for (Name ev : m_deferred) {
            if (m_queue.size() < kMaxQueuedEvents) {
                m_queue.push_back(ev);
            }
        }
        m_deferred.clear();
    }
}

Status StateMachine::tickHierarchy(TickContext& ctx) {
    if (isTerminal(m_status)) {
        return m_status;
    }
    if (m_pendingReload) {
        applyPendingReload(ctx);
        if (!m_def->hasHierarchy()) {
            return tick(ctx);
        }
    }
    if (!m_started) {
        m_started = true;
        m_status = Status::Running;
        enterStateTree(ctx, m_def->initialState(), StateMachineDefinition::kNoState);
        if (isTerminal(m_status)) {
            return m_status;
        }
    }

    const u32 limit = m_def->maxTransitionsPerTick();
    u32 fired = 0;
    bool limited = false;

    auto findTransition = [&](Name ev, bool eventPhase) -> std::optional<u32> {
        std::optional<u32> best;
        // 최상위 활성 상태들에서 탐색
        for (u32 i = 0; i < m_def->states().size(); ++i) {
            if (m_active[i] && m_def->states()[i].parent == StateMachineDefinition::kNoState) {
                if (auto t = selectFromSubtree(ctx, i, ev, eventPhase)) {
                    if (!best || m_def->transitions()[*t].desc.priority > m_def->transitions()[*best].desc.priority) {
                        best = t;
                    }
                }
            }
        }
        // Global (anyState) 전이 경쟁
        for (u32 ti : m_def->anyStateTransitions()) {
            const auto& tr = m_def->transitions()[ti];
            if (best) {
                const i32 bp = m_def->transitions()[*best].desc.priority;
                if (m_def->transitionOrder() == TransitionOrder::StateFirst) {
                    if (bp >= tr.desc.priority) {
                        break;
                    }
                } else {
                    if (bp > tr.desc.priority || (bp == tr.desc.priority && *best < ti)) {
                        break;
                    }
                }
            }
            if (hierarchyTransitionEnabled(ctx, tr, m_current, eventPhase ? ev : Name{})) {
                best = ti;
                break;
            }
        }
        return best;
    };

    // (1) 이벤트 처리 (Parallel 상태의 각 Region 도 독립적으로 전이 평가)
    std::vector<Name>& events = m_scratchEvents;
    events.clear();
    for (const Event& e : ctx.inbox) {
        events.push_back(e.type);
    }
    events.insert(events.end(), m_queue.begin(), m_queue.end());
    m_queue.clear();

    for (usize k = 0; k < events.size(); ++k) {
        if (!ctx.consumeStep()) {
            m_queue.assign(events.begin() + static_cast<std::ptrdiff_t>(k), events.end());
            COGNORYTA_TRACE(ctx, TraceKind::BudgetExhausted, m_def->name(), 0,
                            static_cast<u32>(ctx.budget ? ctx.budget->reason() : BudgetStop::None));
            return m_status;
        }
        const Name ev = events[k];
        bool consumed = false;
        // Parallel 상태의 각 활성 Region 에 대해 독립 전이 시도 (선언 순서)
        std::vector<u32> firedRegions;
        for (u32 i = 0; i < m_def->states().size() && !limited; ++i) {
            if (m_active[i] && m_def->states()[i].desc.kind == StateKind::Parallel) {
                for (u32 reg : m_def->states()[i].children) {
                    if (!m_active[reg] || m_def->states()[reg].desc.kind != StateKind::Region) {
                        continue;
                    }
                    if (auto t = selectFromSubtree(ctx, reg, ev, true)) {
                        firedRegions.push_back(*t);
                    }
                }
            }
        }
        if (!firedRegions.empty()) {
            for (u32 ti : firedRegions) {
                if (limited || isTerminal(m_status)) {
                    break;
                }
                const auto& tr = m_def->transitions()[ti];
                if (tr.from == StateMachineDefinition::kAnyState || m_active[tr.from]) {
                    fireHierarchy(ctx, ti);
                    consumed = true;
                    if (++fired >= limit) {
                        limited = true;
                    }
                }
            }
        }
        if (!consumed && !limited && !isTerminal(m_status)) {
            if (auto t = findTransition(ev, true)) {
                fireHierarchy(ctx, *t);
                consumed = true;
                if (++fired >= limit) {
                    limited = true;
                }
            }
        }
        if (!consumed && isEventDeferred(ev)) {
            if (m_deferred.size() < kMaxQueuedEvents) {
                m_deferred.push_back(ev);
            }
        }
        if (isTerminal(m_status)) {
            return m_status;
        }
        if (limited) {
            break;
        }
    }

    // (2) 활성 상태 활동 · onUpdate (외부 → 내부 순서)
    if (!limited) {
        for (u32 i = 0; i < m_def->states().size(); ++i) {
            if (!m_active[i]) {
                continue;
            }
            const auto& st = m_def->states()[i];
            if (st.desc.activity.valid() && !isFinished(m_parked[i].status())) {
                m_parked[i].tick(ctx);
            }
            if (st.desc.onUpdate) {
                st.desc.onUpdate(ctx);
            }
        }
    }

    // (3) 조건 · 시간 · 활동 완료 · Completion 전이 연쇄 (Run-to-completion, 상한 준수)
    while (!limited && !isTerminal(m_status)) {
        if (!ctx.consumeStep()) {
            COGNORYTA_TRACE(ctx, TraceKind::BudgetExhausted, m_def->name(), 0,
                            static_cast<u32>(ctx.budget ? ctx.budget->reason() : BudgetStop::None));
            break;
        }
        auto t = findTransition(Name{}, false);
        if (!t) {
            break;
        }
        fireHierarchy(ctx, *t);
        if (isTerminal(m_status)) {
            return m_status;
        }
        if (++fired >= limit) {
            limited = true;
        }
    }
    if (limited) {
        COGNORYTA_TRACE(ctx, TraceKind::TransitionLimit, m_def->states()[m_current].desc.id, 0, fired);
    }
    if (m_pendingReload) {
        applyPendingReload(ctx);
    }
    return m_status;
}

// ---- 공통 진입점 · Hot Reload ----------------------------------------------------------------------------------

Status StateMachine::tick(TickContext& ctx) {
    if (m_def->hasHierarchy()) {
        return tickHierarchy(ctx);
    }
    if (isTerminal(m_status)) {
        return m_status;
    }
    if (m_pendingReload) {
        applyPendingReload(ctx);
        if (m_def->hasHierarchy()) {
            return tickHierarchy(ctx);
        }
    }
    if (!m_started) {
        m_started = true;
        m_status = Status::Running;
        enter(ctx, m_def->initialState());
        if (isTerminal(m_status)) {
            return m_status;
        }
    }
    const u32 limit = m_def->maxTransitionsPerTick();
    u32 fired = 0;
    bool limited = false;

    // (1) 이벤트
    std::vector<Name>& events = m_scratchEvents;
    events.clear();
    for (const Event& e : ctx.inbox) {
        events.push_back(e.type);
    }
    events.insert(events.end(), m_queue.begin(), m_queue.end());
    m_queue.clear();
    for (usize k = 0; k < events.size(); ++k) {
        if (!ctx.consumeStep()) {
            m_queue.assign(events.begin() + static_cast<std::ptrdiff_t>(k), events.end());
            COGNORYTA_TRACE(ctx, TraceKind::BudgetExhausted, m_def->name(), 0,
                            static_cast<u32>(ctx.budget ? ctx.budget->reason() : BudgetStop::None));
            return m_status;
        }
        if (locked()) {
            continue;
        }
        if (auto t = select(ctx, events[k], true)) {
            fire(ctx, *t);
            if (isTerminal(m_status)) {
                return m_status;
            }
            if (++fired >= limit) {
                limited = true;
                break;
            }
        }
    }

    // (2) 활동 · onUpdate
    if (!limited) {
        const auto& st = m_def->states()[m_current];
        if (st.desc.activity.valid() && !isFinished(m_activity.status())) {
            m_activity.tick(ctx);
        }
        if (st.desc.onUpdate) {
            st.desc.onUpdate(ctx);
        }
    }

    // (3) 조건 · 시간 · 활동 완료 전이 연쇄
    while (!limited && !locked()) {
        if (!ctx.consumeStep()) {
            COGNORYTA_TRACE(ctx, TraceKind::BudgetExhausted, m_def->name(), 0,
                            static_cast<u32>(ctx.budget ? ctx.budget->reason() : BudgetStop::None));
            break;
        }
        auto t = select(ctx, Name{}, false);
        if (!t) {
            break;
        }
        fire(ctx, *t);
        if (isTerminal(m_status)) {
            return m_status;
        }
        if (++fired >= limit) {
            limited = true;
        }
    }
    if (limited) {
        COGNORYTA_TRACE(ctx, TraceKind::TransitionLimit, m_def->states()[m_current].desc.id, 0, fired);
    }
    if (m_pendingReload) {
        applyPendingReload(ctx);
    }
    return m_status;
}

void StateMachine::applyPendingReload(TickContext& ctx) {
    if (!m_pendingReload) {
        return;
    }
    bool anyRunning = false;
    if (!m_def->hasHierarchy()) {
        anyRunning = m_activity.status() == ActionStatus::Running;
    } else {
        for (u32 i = 0; i < m_active.size(); ++i) {
            if (m_active[i] && m_parked[i].status() == ActionStatus::Running) {
                anyRunning = true;
                break;
            }
        }
    }
    if (anyRunning) {
        return; // 아직 진행 중인 Action 이 끝날 때까지 대기
    }
    auto pending = std::move(m_pendingReload);
    const HotReloadPolicy policy = m_pendingReloadPolicy;
    auto r = reload(pending, policy, &ctx);
    if (!r) {
        (void)reload(pending, HotReloadPolicy::Restart, &ctx);
    }
}

VoidResult StateMachine::reload(std::shared_ptr<const StateMachineDefinition> newDefinition, HotReloadPolicy policy,
                                TickContext* ctx) {
    if (!newDefinition) {
        return makeError(ErrorCode::InvalidArgument, "hot reload: null state machine definition");
    }
    if (policy == HotReloadPolicy::FinishCurrentAction) {
        bool anyRunning = false;
        if (!m_def->hasHierarchy()) {
            anyRunning = m_activity.status() == ActionStatus::Running;
        } else {
            for (u32 i = 0; i < m_active.size(); ++i) {
                if (m_active[i] && m_parked[i].status() == ActionStatus::Running) {
                    anyRunning = true;
                    break;
                }
            }
        }
        if (anyRunning) {
            m_pendingReload = std::move(newDefinition);
            m_pendingReloadPolicy = HotReloadPolicy::PreserveCompatibleState;
            return {};
        }
        policy = HotReloadPolicy::PreserveCompatibleState;
    }

    if (policy == HotReloadPolicy::CancelAndRestart) {
        if (ctx != nullptr && m_started && !isTerminal(m_status)) {
            if (!m_def->hasHierarchy()) {
                exit(*ctx);
            } else {
                for (u32 i = static_cast<u32>(m_def->states().size()); i-- > 0;) {
                    if (m_active[i] && m_def->states()[i].parent == StateMachineDefinition::kNoState) {
                        exitSubtree(*ctx, i);
                    }
                }
            }
        }
        m_pendingReload.reset();
        m_def = std::move(newDefinition);
        reset();
        return {};
    }

    if (policy == HotReloadPolicy::Restart) {
        m_pendingReload.reset();
        m_def = std::move(newDefinition);
        reset();
        return {};
    }

    // PreserveCompatibleState: 검증 후 원자적으로 교체 (실패 시 기존 정의 · 상태 그대로 유지 = Rollback)
    if (!m_started) {
        m_pendingReload.reset();
        m_def = std::move(newDefinition);
        reset();
        return {};
    }

    const std::vector<Name> curActive = activeStates();
    std::vector<u32> mappedIndices;
    mappedIndices.reserve(curActive.size());
    for (Name id : curActive) {
        auto idx = newDefinition->findState(id);
        if (!idx) {
            return makeError(ErrorCode::ValidationFailed,
                             "hot reload rollback: active state '" + nameString(id) + "' missing in new definition");
        }
        mappedIndices.push_back(*idx);
    }
    auto newCurrent = newDefinition->findState(currentState());
    if (!newCurrent) {
        return makeError(ErrorCode::ValidationFailed,
                         "hot reload rollback: current state '" + nameString(currentState()) + "' missing");
    }

    // 매핑 성공 → 안전하게 교체
    m_pendingReload.reset();
    const Duration savedEnter = m_enterTime;
    const Status savedStatus = m_status;
    const u64 savedTransitions = m_transitionCount;
    m_def = std::move(newDefinition);
    m_parked.clear();
    m_parked.resize(m_def->states().size());
    m_activity.reset();
    m_current = *newCurrent;
    m_enterTime = savedEnter;
    m_status = savedStatus;
    m_transitionCount = savedTransitions;
    if (m_def->hasHierarchy()) {
        initHierarchyStorage();
        for (u32 idx : mappedIndices) {
            m_active[idx] = 1;
            m_enterTimes[idx] = savedEnter;
            const auto& st = m_def->states()[idx];
            if (st.desc.activity.valid()) {
                auto act = st.activity ? st.activity : (m_registry ? m_registry->find(st.desc.activity) : nullptr);
                m_parked[idx].assign(std::move(act));
            }
        }
    } else {
        m_active.clear();
        m_enterTimes.clear();
        m_shallowHistory.clear();
        m_deepHistory.clear();
        const auto& st = m_def->states()[m_current];
        if (st.desc.activity.valid()) {
            auto act = st.activity ? st.activity : (m_registry ? m_registry->find(st.desc.activity) : nullptr);
            m_activity.assign(std::move(act));
        }
    }
    return {};
}

void StateMachine::abort(TickContext& ctx) {
    if (m_started && !isTerminal(m_status)) {
        if (!m_def->hasHierarchy()) {
            exit(ctx);
        } else {
            for (u32 i = static_cast<u32>(m_def->states().size()); i-- > 0;) {
                if (m_active[i] && m_def->states()[i].parent == StateMachineDefinition::kNoState) {
                    exitSubtree(ctx, i);
                }
            }
        }
    }
    m_status = Status::Aborted;
}

void StateMachine::reset() {
    m_activity.reset();
    for (auto& r : m_parked) {
        r.reset();
    }
    m_queue.clear();
    m_deferred.clear();
    m_started = false;
    m_status = Status::Idle;
    m_transitionCount = 0;
    m_current = 0;
    m_enterTime = Duration{0};
    if (m_def && m_def->hasHierarchy()) {
        initHierarchyStorage();
    } else {
        m_active.clear();
        m_enterTimes.clear();
        m_shallowHistory.clear();
        m_deepHistory.clear();
    }
}

VoidResult StateMachine::dispatchEvent(Name event) {
    if (!event.valid()) {
        return makeError(ErrorCode::InvalidArgument, "invalid event");
    }
    if (m_queue.size() >= kMaxQueuedEvents) {
        return makeError(ErrorCode::RateLimited, "state machine event queue full", nameString(event));
    }
    m_queue.push_back(event);
    return {};
}

VoidResult StateMachine::forceState(TickContext& ctx, Name state) {
    auto idx = m_def->findState(state);
    if (!idx) {
        return makeError(ErrorCode::NotFound, "unknown state", nameString(state));
    }
    if (!m_def->hasHierarchy()) {
        if (m_started && !isTerminal(m_status)) {
            exit(ctx);
        }
        m_started = true;
        m_status = Status::Running;
        ++m_transitionCount;
        enter(ctx, *idx);
        return {};
    }
    if (m_started && !isTerminal(m_status)) {
        for (u32 i = static_cast<u32>(m_def->states().size()); i-- > 0;) {
            if (m_active[i] && m_def->states()[i].parent == StateMachineDefinition::kNoState) {
                exitSubtree(ctx, i);
            }
        }
    }
    m_started = true;
    m_status = Status::Running;
    ++m_transitionCount;
    enterStateTree(ctx, *idx, StateMachineDefinition::kNoState);
    return {};
}

void StateMachine::hash(axiontela::Fnv1a64& h) const {
    h.byte(static_cast<u8>(m_status)).u64le(m_current).u64le(m_transitionCount).byte(static_cast<u8>(m_activity.status()));
    h.i64le(m_enterTime.count());
    for (u8 a : m_active) {
        h.byte(a);
    }
}

StateMachineSnapshot StateMachine::snapshot(Duration now) const {
    StateMachineSnapshot s{m_def->name(), m_current, now - m_enterTime, m_status, m_started, m_transitionCount, {}};
    if (m_def->hasHierarchy()) {
        for (u32 i = 0; i < m_active.size(); ++i) {
            if (m_active[i]) {
                s.activeStates.push_back(i);
            }
        }
    }
    return s;
}

VoidResult StateMachine::restore(const StateMachineSnapshot& s, Duration now) {
    if (s.definition != m_def->name()) {
        return makeError(ErrorCode::VersionMismatch, "snapshot belongs to another state machine definition");
    }
    if (s.state >= m_def->states().size()) {
        return makeError(ErrorCode::OutOfRange, "snapshot state index out of range");
    }
    for (u32 a : s.activeStates) {
        if (a >= m_def->states().size()) {
            return makeError(ErrorCode::OutOfRange, "snapshot active state index out of range");
        }
    }
    m_activity.reset();
    m_queue.clear();
    m_deferred.clear();
    m_current = s.state;
    m_enterTime = now - s.stateTime;
    m_status = s.status;
    m_started = s.started;
    m_transitionCount = s.transitions;
    if (m_def->hasHierarchy()) {
        initHierarchyStorage();
        for (u32 a : s.activeStates) {
            m_active[a] = 1;
            m_enterTimes[a] = m_enterTime;
            const auto& st = m_def->states()[a];
            if (m_started && st.desc.activity.valid()) {
                std::shared_ptr<const ActionDefinition> def = st.activity;
                if (!def && m_registry) {
                    def = m_registry->find(st.desc.activity);
                }
                m_parked[a].assign(std::move(def));
            }
        }
    } else {
        const auto& st = m_def->states()[m_current];
        if (m_started && st.desc.activity.valid()) {
            std::shared_ptr<const ActionDefinition> def = st.activity;
            if (!def && m_registry) {
                def = m_registry->find(st.desc.activity);
            }
            m_activity.assign(std::move(def));
        }
    }
    return {};
}

} // namespace cognoryta
