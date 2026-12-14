#include <cognoryta/behaviortree/BehaviorTree.hpp>

#include <cstdio>

#include "debug/TraceEmit.hpp"

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {
namespace {
using namespace cognoryta::literals;
using Node = BehaviorTreeDefinition::Node;
constexpr u32 kNone = BehaviorTreeDefinition::kNone;

void appendJsonName(std::string& out, Name n) {
    out += '"';
    if (n.valid()) {
        for (const char c : nameString(n)) {
            if (c == '"' || c == '\\') {
                out += '\\';
            }
            if (static_cast<unsigned char>(c) >= 0x20) {
                out += c;
            }
        }
    }
    out += '"';
}

void nodeJson(std::string& out, const BehaviorTreeDefinition& def, u32 i, const Status* status) {
    const Node& n = def.nodes()[i];
    char buf[160];
    std::snprintf(buf, sizeof(buf), "{\"index\":%u,\"type\":\"%s\",\"parent\":%d,\"depth\":%u,\"children\":%u,", i,
                  nodeTypeName(n.type), n.parent == kNone ? -1 : static_cast<int>(n.parent), n.depth, n.childCount);
    out += buf;
    out += "\"name\":";
    appendJsonName(out, n.name);
    if (n.actionSlot != kNone) {
        out += ",\"action\":";
        appendJsonName(out, def.action(n.actionSlot)->id);
    }
    if (n.condition != kNone) {
        out += ",\"condition\":\"";
        for (const char c : def.condition(n.condition).describe()) {
            if (c == '"' || c == '\\') {
                out += '\\';
            }
            out += c;
        }
        out += '"';
    }
    if (n.type == NodeType::Wait || n.type == NodeType::Timeout) {
        std::snprintf(buf, sizeof(buf), ",\"duration_ns\":%lld", static_cast<long long>(n.duration.count()));
        out += buf;
    }
    if (n.type == NodeType::Repeat || n.type == NodeType::Retry || n.type == NodeType::Parallel) {
        std::snprintf(buf, sizeof(buf), ",\"param\":%u,\"param2\":%u", n.param, n.param2);
        out += buf;
    }
    if (status != nullptr) {
        out += ",\"status\":\"";
        out += statusName(status[i]);
        out += '"';
    }
    out += '}';
}

} // namespace

const char* nodeTypeName(NodeType t) noexcept {
    switch (t) {
    case NodeType::Sequence: return "Sequence";
    case NodeType::Selector: return "Selector";
    case NodeType::ReactiveSequence: return "ReactiveSequence";
    case NodeType::ReactiveSelector: return "ReactiveSelector";
    case NodeType::Parallel: return "Parallel";
    case NodeType::Inverter: return "Inverter";
    case NodeType::Succeeder: return "Succeeder";
    case NodeType::Failer: return "Failer";
    case NodeType::Repeat: return "Repeat";
    case NodeType::Retry: return "Retry";
    case NodeType::Timeout: return "Timeout";
    case NodeType::Condition: return "Condition";
    case NodeType::Action: return "Action";
    case NodeType::Wait: return "Wait";
    }
    return "?";
}

std::string BehaviorTreeDefinition::toJson() const {
    std::string out = "{\"name\":";
    appendJsonName(out, m_name);
    out += ",\"nodes\":[";
    for (u32 i = 0; i < m_nodes.size(); ++i) {
        if (i) {
            out += ',';
        }
        nodeJson(out, *this, i, nullptr);
    }
    out += "]}";
    return out;
}

// ---- Builder ----------------------------------------------------------------------------------------------------

BehaviorTreeBuilder::BehaviorTreeBuilder(Name name) : m_name(name) {}

BehaviorTreeBuilder& BehaviorTreeBuilder::open(NodeType type, Name name, u32 param, u32 param2, Duration d) {
    Pending p;
    p.node.type = type;
    p.node.name = name;
    p.node.param = param;
    p.node.param2 = param2;
    p.node.duration = d;
    return leaf(std::move(p));
}

BehaviorTreeBuilder& BehaviorTreeBuilder::leaf(Pending p) {
    if (m_stack.empty() && m_roots >= 1) {
        m_errors.push_back("node #" + std::to_string(m_nodes.size()) + " (" + nodeTypeName(p.node.type) +
                           ") is a second root");
    }
    const u32 index = static_cast<u32>(m_nodes.size());
    p.node.parent = m_stack.empty() ? kNone : m_stack.back();
    p.node.depth = static_cast<u32>(m_stack.size());
    if (!m_stack.empty()) {
        ++m_nodes[m_stack.back()].node.childCount;
    }
    const NodeType type = p.node.type;
    m_nodes.push_back(std::move(p));
    if (isComposite(type) || isDecorator(type)) {
        m_stack.push_back(index);
    } else {
        completeChild();
    }
    return *this;
}

void BehaviorTreeBuilder::closeNode(u32 index) {
    m_nodes[index].node.subtreeSize = static_cast<u32>(m_nodes.size()) - index;
}

void BehaviorTreeBuilder::completeChild() {
    // 데코레이터는 자식 하나가 끝나면 닫힌다 (연쇄)
    while (!m_stack.empty()) {
        const u32 top = m_stack.back();
        if (!isDecorator(m_nodes[top].node.type) || m_nodes[top].node.childCount < 1) {
            return;
        }
        m_stack.pop_back();
        closeNode(top);
    }
    ++m_roots;
}

BehaviorTreeBuilder& BehaviorTreeBuilder::sequence(Name name) { return open(NodeType::Sequence, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::selector(Name name) { return open(NodeType::Selector, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::reactiveSequence(Name name) { return open(NodeType::ReactiveSequence, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::reactiveSelector(Name name) { return open(NodeType::ReactiveSelector, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::parallel(u32 successThreshold, u32 failureThreshold, Name name) {
    return open(NodeType::Parallel, name, successThreshold, failureThreshold);
}
BehaviorTreeBuilder& BehaviorTreeBuilder::inverter(Name name) { return open(NodeType::Inverter, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::succeeder(Name name) { return open(NodeType::Succeeder, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::failer(Name name) { return open(NodeType::Failer, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::repeat(u32 count, Name name) { return open(NodeType::Repeat, name, count); }
BehaviorTreeBuilder& BehaviorTreeBuilder::retry(u32 attempts, Name name) { return open(NodeType::Retry, name, attempts); }
BehaviorTreeBuilder& BehaviorTreeBuilder::timeout(Duration limit, Name name) {
    return open(NodeType::Timeout, name, 0, 0, limit);
}
BehaviorTreeBuilder& BehaviorTreeBuilder::wait(Duration d, Name name) {
    return open(NodeType::Wait, name, 0, 0, d);
}

BehaviorTreeBuilder& BehaviorTreeBuilder::condition(Condition c, Name name) {
    Pending p;
    p.node.type = NodeType::Condition;
    p.node.name = name;
    p.condition = std::move(c);
    return leaf(std::move(p));
}

BehaviorTreeBuilder& BehaviorTreeBuilder::action(Name actionId, Name name) {
    Pending p;
    p.node.type = NodeType::Action;
    p.node.name = name.valid() ? name : actionId;
    p.actionId = actionId;
    return leaf(std::move(p));
}

BehaviorTreeBuilder& BehaviorTreeBuilder::end() {
    if (m_stack.empty()) {
        m_errors.push_back("end() without an open composite");
        return *this;
    }
    const u32 top = m_stack.back();
    if (!isComposite(m_nodes[top].node.type)) {
        m_errors.push_back("end() closes decorator #" + std::to_string(top) + " that has no child");
        m_stack.pop_back();
        closeNode(top);
        return *this;
    }
    m_stack.pop_back();
    closeNode(top);
    completeChild();
    return *this;
}

Result<std::shared_ptr<const BehaviorTreeDefinition>> BehaviorTreeBuilder::build(const ActionRegistry& registry) const {
    std::vector<std::string> errors = m_errors;
    if (m_nodes.empty()) {
        errors.push_back("behavior tree is empty");
    }
    if (!m_stack.empty()) {
        errors.push_back(std::to_string(m_stack.size()) + " node(s) not closed (missing end() or decorator child)");
    }
    if (m_nodes.size() > BehaviorTreeDefinition::kMaxNodes) {
        errors.push_back("too many nodes");
    }
    auto def = std::make_shared<BehaviorTreeDefinition>();
    def->m_name = m_name;
    for (u32 i = 0; i < m_nodes.size(); ++i) {
        const Pending& p = m_nodes[i];
        Node n = p.node;
        const std::string where = "node #" + std::to_string(i) + " (" + nodeTypeName(n.type) +
                                  (n.name.valid() ? " '" + nameString(n.name) + "'" : std::string()) + ")";
        if (n.depth >= BehaviorTreeDefinition::kMaxDepth) {
            errors.push_back(where + ": tree deeper than " + std::to_string(BehaviorTreeDefinition::kMaxDepth));
        }
        if (isComposite(n.type) && n.childCount == 0) {
            errors.push_back(where + ": composite has no children");
        }
        if (isDecorator(n.type) && n.childCount != 1) {
            errors.push_back(where + ": decorator needs exactly one child");
        }
        if (n.type == NodeType::Parallel) {
            const u32 s = n.param == 0 ? n.childCount : n.param;
            const u32 f = n.param2 == 0 ? 1 : n.param2;
            if (s > n.childCount || f > n.childCount) {
                errors.push_back(where + ": parallel threshold larger than child count");
            }
            n.param = s;
            n.param2 = f;
        }
        if ((n.type == NodeType::Wait || n.type == NodeType::Timeout) && n.duration.count() < 0) {
            errors.push_back(where + ": negative duration");
        }
        if (n.type == NodeType::Condition) {
            if (!p.condition.valid()) {
                errors.push_back(where + ": invalid condition");
            }
            n.condition = static_cast<u32>(def->m_conditions.size());
            def->m_conditions.push_back(p.condition);
        }
        if (n.type == NodeType::Action) {
            auto a = registry.find(p.actionId);
            if (!a) {
                errors.push_back(where + ": action '" + nameString(p.actionId) + "' is not registered");
            }
            n.actionSlot = static_cast<u32>(def->m_actions.size());
            def->m_actions.push_back(std::move(a));
        }
        def->m_maxDepth = std::max(def->m_maxDepth, n.depth);
        def->m_nodes.push_back(n);
    }
    if (!errors.empty()) {
        std::string msg;
        for (const auto& e : errors) {
            msg += (msg.empty() ? "" : "; ") + e;
        }
        return makeError(ErrorCode::ValidationFailed, msg, nameString(m_name));
    }
    return std::shared_ptr<const BehaviorTreeDefinition>(std::move(def));
}

// ---- Instance ---------------------------------------------------------------------------------------------------

BehaviorTree::BehaviorTree(std::shared_ptr<const BehaviorTreeDefinition> definition) : m_def(std::move(definition)) {
    m_state.resize(m_def->nodes().size());
    m_runners.reserve(m_def->actionCount());
    for (u32 s = 0; s < m_def->actionCount(); ++s) {
        m_runners.emplace_back(m_def->action(s));
    }
}

Name BehaviorTree::kind() const noexcept {
    return "BehaviorTree"_n;
}

void BehaviorTree::setStatus(u32 i, Status s, TickContext& ctx) {
    NodeState& st = m_state[i];
    if (st.status != s) {
        st.status = s;
        COGNORYTA_TRACE(ctx, TraceKind::NodeStatus, m_def->nodes()[i].name, static_cast<u8>(s), i);
    }
    (void)ctx;
}

bool BehaviorTree::subtreeLocked(u32 i) const noexcept {
    const auto nodes = m_def->nodes();
    const u32 end = i + nodes[i].subtreeSize;
    for (u32 j = i; j < end; ++j) {
        if (nodes[j].type == NodeType::Action && m_state[j].status == Status::Running &&
            !m_runners[nodes[j].actionSlot].interruptible()) {
            return true;
        }
    }
    return false;
}

void BehaviorTree::halt(u32 i, TickContext& ctx) {
    const auto nodes = m_def->nodes();
    const u32 end = i + nodes[i].subtreeSize;
    for (u32 j = i; j < end; ++j) {
        if (m_state[j].status != Status::Running) {
            continue;
        }
        if (nodes[j].type == NodeType::Action) {
            m_runners[nodes[j].actionSlot].cancel(ctx);
        }
        setStatus(j, Status::Aborted, ctx);
    }
}

void BehaviorTree::haltChildren(u32 i, TickContext& ctx, u32 except) {
    const auto nodes = m_def->nodes();
    const u32 end = i + nodes[i].subtreeSize;
    for (u32 c = i + 1; c < end; c += nodes[c].subtreeSize) {
        if (c != except) {
            halt(c, ctx);
        }
    }
}

Status BehaviorTree::tickComposite(u32 i, TickContext& ctx) {
    const auto nodes = m_def->nodes();
    const Node& n = nodes[i];
    NodeState& st = m_state[i];
    const u32 end = i + n.subtreeSize;
    const u32 first = i + 1;

    switch (n.type) {
    case NodeType::Sequence:
    case NodeType::Selector: {
        const bool seq = n.type == NodeType::Sequence;
        u32 c = st.counter == 0 ? first : st.counter;
        while (c < end) {
            const Status s = tickNode(c, ctx);
            if (s == Status::Running) {
                m_state[i].counter = c;
                return Status::Running;
            }
            if (s == (seq ? Status::Failure : Status::Success)) {
                m_state[i].counter = 0;
                return s;
            }
            c += nodes[c].subtreeSize;
        }
        m_state[i].counter = 0;
        return seq ? Status::Success : Status::Failure;
    }
    case NodeType::ReactiveSequence:
    case NodeType::ReactiveSelector: {
        const bool seq = n.type == NodeType::ReactiveSequence;
        // 비중단 Action 이 실행 중인 자식은 끝날 때까지 그것만
        for (u32 c = first; c < end; c += nodes[c].subtreeSize) {
            if (m_state[c].status == Status::Running && subtreeLocked(c)) {
                const Status s = tickNode(c, ctx);
                if (s == Status::Running) {
                    return Status::Running;
                }
                if (s == (seq ? Status::Failure : Status::Success)) {
                    haltChildren(i, ctx, c);
                    return s;
                }
                return Status::Running; // 다음 tick 에 처음부터 다시 평가
            }
        }
        for (u32 c = first; c < end; c += nodes[c].subtreeSize) {
            const Status s = tickNode(c, ctx);
            if (s == Status::Running || s == (seq ? Status::Failure : Status::Success)) {
                haltChildren(i, ctx, c);
                return s;
            }
        }
        return seq ? Status::Success : Status::Failure;
    }
    case NodeType::Parallel: {
        if (st.counter == 0) { // 새 실행: 자식 상태를 지운다
            st.counter = 1;
            for (u32 c = first; c < end; c += nodes[c].subtreeSize) {
                if (m_state[c].status != Status::Running) {
                    m_state[c].status = Status::Idle;
                }
            }
        }
        u32 succ = 0;
        u32 fail = 0;
        for (u32 c = first; c < end; c += nodes[c].subtreeSize) {
            Status s = m_state[c].status;
            if (s != Status::Success && s != Status::Failure) {
                s = tickNode(c, ctx);
            }
            succ += s == Status::Success ? 1u : 0u;
            fail += s == Status::Failure ? 1u : 0u;
        }
        if (succ >= n.param) {
            haltChildren(i, ctx, kNone);
            m_state[i].counter = 0;
            return Status::Success;
        }
        if (fail >= n.param2 || fail > n.childCount - n.param) {
            haltChildren(i, ctx, kNone);
            m_state[i].counter = 0;
            return Status::Failure;
        }
        return Status::Running;
    }
    default: return Status::Failure;
    }
}

Status BehaviorTree::tickNode(u32 i, TickContext& ctx) {
    if (!ctx.consumeStep()) {
        COGNORYTA_TRACE(ctx, TraceKind::BudgetExhausted, m_def->nodes()[i].name, 0,
                        static_cast<u32>(ctx.budget ? ctx.budget->reason() : BudgetStop::None));
        return Status::Running; // 다음 tick 에 이 자리에서 이어서
    }
    const Node& n = m_def->nodes()[i];
    NodeState& st = m_state[i];
    const bool fresh = st.status != Status::Running;
    if (fresh) {
        st.counter = 0;
        st.counter2 = 0;
        st.start = ctx.now;
    }
    Status r = Status::Failure;
    switch (n.type) {
    case NodeType::Condition: {
        const bool ok = m_def->condition(n.condition).evaluate(ctx);
        COGNORYTA_TRACE(ctx, TraceKind::ConditionResult, n.name, 0, i, Name{}, ok ? 1.0 : 0.0);
        r = ok ? Status::Success : Status::Failure;
        break;
    }
    case NodeType::Action: {
        ActionRunner& runner = m_runners[n.actionSlot];
        if (fresh) {
            runner.reset();
        }
        switch (runner.tick(ctx)) {
        case ActionStatus::Running:
        case ActionStatus::Suspended:
        case ActionStatus::Ready: r = Status::Running; break;
        case ActionStatus::Succeeded: r = Status::Success; break;
        default: r = Status::Failure; break;
        }
        break;
    }
    case NodeType::Wait: r = ctx.now - m_state[i].start >= n.duration ? Status::Success : Status::Running; break;
    case NodeType::Inverter: {
        const Status c = tickNode(i + 1, ctx);
        r = c == Status::Running ? Status::Running : (c == Status::Success ? Status::Failure : Status::Success);
        break;
    }
    case NodeType::Succeeder: {
        const Status c = tickNode(i + 1, ctx);
        r = c == Status::Running ? Status::Running : Status::Success;
        break;
    }
    case NodeType::Failer: {
        const Status c = tickNode(i + 1, ctx);
        r = c == Status::Running ? Status::Running : Status::Failure;
        break;
    }
    case NodeType::Repeat: {
        const Status c = tickNode(i + 1, ctx);
        if (c == Status::Success) {
            ++m_state[i].counter;
            r = (n.param != 0 && m_state[i].counter >= n.param) ? Status::Success : Status::Running;
        } else {
            r = c;
        }
        break;
    }
    case NodeType::Retry: {
        const Status c = tickNode(i + 1, ctx);
        if (c == Status::Failure) {
            ++m_state[i].counter;
            r = m_state[i].counter > n.param ? Status::Failure : Status::Running;
        } else {
            r = c;
        }
        break;
    }
    case NodeType::Timeout: {
        if (!fresh && ctx.now - m_state[i].start >= n.duration) {
            halt(i + 1, ctx);
            COGNORYTA_TRACE(ctx, TraceKind::Error, n.name, 0, i, "Timeout"_n);
            r = Status::Failure;
        } else {
            r = tickNode(i + 1, ctx);
        }
        break;
    }
    default: r = tickComposite(i, ctx); break;
    }
    setStatus(i, r, ctx);
    return r;
}

Status BehaviorTree::tick(TickContext& ctx) {
    if (m_root == Status::Success || m_root == Status::Failure || m_root == Status::Aborted) {
        return m_root;
    }
    ++m_ticks;
    m_root = tickNode(0, ctx);
    return m_root;
}

void BehaviorTree::abort(TickContext& ctx) {
    halt(0, ctx);
    m_root = Status::Aborted;
}

void BehaviorTree::reset() {
    for (NodeState& s : m_state) {
        s = NodeState{};
    }
    for (ActionRunner& r : m_runners) {
        r.reset();
    }
    m_root = Status::Idle;
}

void BehaviorTree::hash(axiontela::Fnv1a64& h) const {
    h.byte(static_cast<u8>(m_root)).u64le(m_ticks);
    for (const NodeState& s : m_state) {
        h.byte(static_cast<u8>(s.status)).u64le(s.counter).i64le(s.start.count());
    }
    for (const ActionRunner& r : m_runners) {
        h.byte(static_cast<u8>(r.status())).u64le(r.result().attempts);
    }
}

Status BehaviorTree::nodeStatus(u32 node) const noexcept {
    return node < m_state.size() ? m_state[node].status : Status::Idle;
}

std::vector<Status> BehaviorTree::nodeStatuses() const {
    std::vector<Status> out;
    out.reserve(m_state.size());
    for (const NodeState& s : m_state) {
        out.push_back(s.status);
    }
    return out;
}

const ActionRunner* BehaviorTree::actionRunner(u32 node) const noexcept {
    if (node >= m_state.size() || m_def->nodes()[node].type != NodeType::Action) {
        return nullptr;
    }
    return &m_runners[m_def->nodes()[node].actionSlot];
}

std::string BehaviorTree::toJson() const {
    const std::vector<Status> st = nodeStatuses();
    std::string out = "{\"name\":";
    appendJsonName(out, m_def->name());
    out += ",\"status\":\"";
    out += statusName(m_root);
    out += "\",\"ticks\":" + std::to_string(m_ticks) + ",\"nodes\":[";
    for (u32 i = 0; i < m_state.size(); ++i) {
        if (i) {
            out += ',';
        }
        nodeJson(out, *m_def, i, st.data());
    }
    out += "]}";
    return out;
}

} // namespace cognoryta
