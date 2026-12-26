#include <cognoryta/behaviortree/BehaviorTree.hpp>

#include <algorithm>
#include <cstdio>
#include <unordered_set>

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
    if (n.type == NodeType::Wait || n.type == NodeType::Timeout || n.type == NodeType::Cooldown ||
        n.type == NodeType::Delay || n.type == NodeType::WaitEvent || n.type == NodeType::RateLimiter) {
        std::snprintf(buf, sizeof(buf), ",\"duration_ns\":%lld", static_cast<long long>(n.duration.count()));
        out += buf;
    }
    if (n.type == NodeType::Repeat || n.type == NodeType::Retry || n.type == NodeType::Parallel ||
        n.type == NodeType::RepeatUntilSuccess || n.type == NodeType::RepeatUntilFailure ||
        n.type == NodeType::RateLimiter) {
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

bool checkStaticSubtreeCycle(const BehaviorTreeDefinition* def,
                             std::unordered_set<const BehaviorTreeDefinition*>& visiting, u32 depth,
                             std::string& outErr) {
    if (def == nullptr) {
        return true;
    }
    if (depth > BehaviorTreeDefinition::kMaxSubtreeDepth) {
        outErr = "static subtree nesting exceeds maximum depth";
        return false;
    }
    if (!visiting.insert(def).second) {
        outErr = "cycle detected in static subtree references";
        return false;
    }
    for (u32 i = 0; i < def->subtreeCount(); ++i) {
        const auto& sub = def->subtree(i);
        if (sub.staticDef && !checkStaticSubtreeCycle(sub.staticDef.get(), visiting, depth + 1, outErr)) {
            return false;
        }
    }
    visiting.erase(def);
    return true;
}

} // namespace

const char* nodeTypeName(NodeType t) noexcept {
    switch (t) {
    case NodeType::Sequence: return "Sequence";
    case NodeType::Selector: return "Selector";
    case NodeType::ReactiveSequence: return "ReactiveSequence";
    case NodeType::ReactiveSelector: return "ReactiveSelector";
    case NodeType::Parallel: return "Parallel";
    case NodeType::MemorySequence: return "MemorySequence";
    case NodeType::MemorySelector: return "MemorySelector";
    case NodeType::RandomSequence: return "RandomSequence";
    case NodeType::RandomSelector: return "RandomSelector";
    case NodeType::WeightedRandomSelector: return "WeightedRandomSelector";
    case NodeType::PrioritySelector: return "PrioritySelector";
    case NodeType::Inverter: return "Inverter";
    case NodeType::Succeeder: return "Succeeder";
    case NodeType::Failer: return "Failer";
    case NodeType::Repeat: return "Repeat";
    case NodeType::Retry: return "Retry";
    case NodeType::Timeout: return "Timeout";
    case NodeType::RepeatUntilSuccess: return "RepeatUntilSuccess";
    case NodeType::RepeatUntilFailure: return "RepeatUntilFailure";
    case NodeType::Cooldown: return "Cooldown";
    case NodeType::Delay: return "Delay";
    case NodeType::RateLimiter: return "RateLimiter";
    case NodeType::Guard: return "Guard";
    case NodeType::Conditional: return "Conditional";
    case NodeType::RunOnce: return "RunOnce";
    case NodeType::Condition: return "Condition";
    case NodeType::Action: return "Action";
    case NodeType::Wait: return "Wait";
    case NodeType::WaitEvent: return "WaitEvent";
    case NodeType::SetBlackboardValue: return "SetBlackboardValue";
    case NodeType::CompareBlackboardValue: return "CompareBlackboardValue";
    case NodeType::EmitEvent: return "EmitEvent";
    case NodeType::CustomNode: return "CustomNode";
    case NodeType::Subtree: return "Subtree";
    case NodeType::DynamicSubtree: return "DynamicSubtree";
    }
    return "?";
}

// ---- SubtreeRegistry --------------------------------------------------------------------------------------------

VoidResult SubtreeRegistry::add(Name id, std::shared_ptr<const BehaviorTreeDefinition> def) {
    if (!id.valid() || !def) {
        return makeError(ErrorCode::InvalidArgument, "invalid subtree id or null definition");
    }
    auto [it, inserted] = m_entries.try_emplace(id, Entry{std::move(def), 1});
    if (!inserted) {
        return makeError(ErrorCode::AlreadyExists, "subtree already registered", nameString(id));
    }
    return {};
}

VoidResult SubtreeRegistry::replace(Name id, std::shared_ptr<const BehaviorTreeDefinition> def) {
    if (!id.valid() || !def) {
        return makeError(ErrorCode::InvalidArgument, "invalid subtree id or null definition");
    }
    auto it = m_entries.find(id);
    if (it == m_entries.end()) {
        m_entries.emplace(id, Entry{std::move(def), 1});
    } else {
        it->second.def = std::move(def);
        ++it->second.revision;
    }
    return {};
}

bool SubtreeRegistry::remove(Name id) {
    return m_entries.erase(id) > 0;
}

std::shared_ptr<const BehaviorTreeDefinition> SubtreeRegistry::find(Name id) const {
    auto it = m_entries.find(id);
    return it != m_entries.end() ? it->second.def : nullptr;
}

u64 SubtreeRegistry::revisionOf(Name id) const {
    auto it = m_entries.find(id);
    return it != m_entries.end() ? it->second.revision : 0;
}

// ---- Definition -------------------------------------------------------------------------------------------------

std::string BehaviorTreeDefinition::toJson() const {
    std::string out = "{\"name\":";
    appendJsonName(out, m_name);
    out += ",\"version\":" + std::to_string(m_version) + ",\"revision\":" + std::to_string(m_revision);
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

BehaviorTreeBuilder& BehaviorTreeBuilder::version(u32 v) {
    m_version = v == 0 ? 1 : v;
    return *this;
}

BehaviorTreeBuilder& BehaviorTreeBuilder::revision(u32 r) {
    m_revision = r == 0 ? 1 : r;
    return *this;
}

BehaviorTreeBuilder& BehaviorTreeBuilder::nextWeight(f64 w) {
    m_pendingWeight = w;
    return *this;
}

BehaviorTreeBuilder& BehaviorTreeBuilder::nextPriority(i32 p) {
    m_pendingPriority = p;
    return *this;
}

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
    p.node.weight = m_pendingWeight;
    p.node.priority = m_pendingPriority;
    m_pendingWeight = 1.0;
    m_pendingPriority = 0;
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
BehaviorTreeBuilder& BehaviorTreeBuilder::memorySequence(Name name) { return open(NodeType::MemorySequence, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::memorySelector(Name name) { return open(NodeType::MemorySelector, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::randomSequence(Name name) { return open(NodeType::RandomSequence, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::randomSelector(Name name) { return open(NodeType::RandomSelector, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::weightedRandomSelector(Name name) {
    return open(NodeType::WeightedRandomSelector, name);
}
BehaviorTreeBuilder& BehaviorTreeBuilder::prioritySelector(Name name) { return open(NodeType::PrioritySelector, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::parallel(u32 successThreshold, u32 failureThreshold, Name name) {
    return open(NodeType::Parallel, name, successThreshold, failureThreshold);
}
BehaviorTreeBuilder& BehaviorTreeBuilder::inverter(Name name) { return open(NodeType::Inverter, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::succeeder(Name name) { return open(NodeType::Succeeder, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::failer(Name name) { return open(NodeType::Failer, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::repeat(u32 count, Name name) { return open(NodeType::Repeat, name, count); }
BehaviorTreeBuilder& BehaviorTreeBuilder::repeatUntilSuccess(u32 maxAttempts, Name name) {
    return open(NodeType::RepeatUntilSuccess, name, maxAttempts);
}
BehaviorTreeBuilder& BehaviorTreeBuilder::repeatUntilFailure(u32 maxAttempts, Name name) {
    return open(NodeType::RepeatUntilFailure, name, maxAttempts);
}
BehaviorTreeBuilder& BehaviorTreeBuilder::retry(u32 attempts, Name name) { return open(NodeType::Retry, name, attempts); }
BehaviorTreeBuilder& BehaviorTreeBuilder::timeout(Duration limit, Name name) {
    return open(NodeType::Timeout, name, 0, 0, limit);
}
BehaviorTreeBuilder& BehaviorTreeBuilder::cooldown(Duration period, Name name) {
    return open(NodeType::Cooldown, name, 0, 0, period);
}
BehaviorTreeBuilder& BehaviorTreeBuilder::delay(Duration waitTime, Name name) {
    return open(NodeType::Delay, name, 0, 0, waitTime);
}
BehaviorTreeBuilder& BehaviorTreeBuilder::rateLimiter(u32 maxCalls, Duration window, Name name) {
    return open(NodeType::RateLimiter, name, maxCalls, 0, window);
}
BehaviorTreeBuilder& BehaviorTreeBuilder::guard(Condition c, AbortPolicy abortPolicy, Name name) {
    Pending p;
    p.node.type = NodeType::Guard;
    p.node.name = name;
    p.node.abortPolicy = abortPolicy;
    p.condition = std::move(c);
    return leaf(std::move(p));
}
BehaviorTreeBuilder& BehaviorTreeBuilder::conditional(Condition c, AbortPolicy abortPolicy, Name name) {
    Pending p;
    p.node.type = NodeType::Conditional;
    p.node.name = name;
    p.node.abortPolicy = abortPolicy;
    p.condition = std::move(c);
    return leaf(std::move(p));
}
BehaviorTreeBuilder& BehaviorTreeBuilder::runOnce(Name name) { return open(NodeType::RunOnce, name); }
BehaviorTreeBuilder& BehaviorTreeBuilder::wait(Duration d, Name name) { return open(NodeType::Wait, name, 0, 0, d); }

BehaviorTreeBuilder& BehaviorTreeBuilder::waitEvent(Name eventType, Duration timeout, Name name) {
    Pending p;
    p.node.type = NodeType::WaitEvent;
    p.node.name = name.valid() ? name : eventType;
    p.node.key = eventType;
    p.node.duration = timeout;
    return leaf(std::move(p));
}

BehaviorTreeBuilder& BehaviorTreeBuilder::setBlackboard(Name key, Value value, Name name) {
    Pending p;
    p.node.type = NodeType::SetBlackboardValue;
    p.node.name = name.valid() ? name : key;
    p.node.key = key;
    p.value = std::move(value);
    return leaf(std::move(p));
}

BehaviorTreeBuilder& BehaviorTreeBuilder::compareBlackboard(Name key, CompareOp op, Value rhs, Name name) {
    Pending p;
    p.node.type = NodeType::CompareBlackboardValue;
    p.node.name = name.valid() ? name : key;
    p.node.key = key;
    p.node.compareOp = op;
    p.value = std::move(rhs);
    return leaf(std::move(p));
}

BehaviorTreeBuilder& BehaviorTreeBuilder::emitEvent(Name eventType, Value payload, Name name) {
    Pending p;
    p.node.type = NodeType::EmitEvent;
    p.node.name = name.valid() ? name : eventType;
    p.node.key = eventType;
    p.value = std::move(payload);
    return leaf(std::move(p));
}

BehaviorTreeBuilder& BehaviorTreeBuilder::customNode(Name id, CustomNodeFn fn) {
    Pending p;
    p.node.type = NodeType::CustomNode;
    p.node.name = id;
    p.customFn = std::move(fn);
    return leaf(std::move(p));
}

BehaviorTreeBuilder& BehaviorTreeBuilder::subtree(std::shared_ptr<const BehaviorTreeDefinition> def,
                                                  SubtreeBinding binding, Name name) {
    Pending p;
    p.node.type = NodeType::Subtree;
    p.node.name = name.valid() ? name : (def ? def->name() : Name{});
    p.subtree.id = def ? def->name() : Name{};
    p.subtree.staticDef = std::move(def);
    p.subtree.binding = std::move(binding);
    return leaf(std::move(p));
}

BehaviorTreeBuilder& BehaviorTreeBuilder::dynamicSubtree(Name subtreeId, SubtreeBinding binding, Name name) {
    Pending p;
    p.node.type = NodeType::DynamicSubtree;
    p.node.name = name.valid() ? name : subtreeId;
    p.node.key = subtreeId;
    p.subtree.id = subtreeId;
    p.subtree.binding = std::move(binding);
    return leaf(std::move(p));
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
    def->m_version = m_version;
    def->m_revision = m_revision;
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
        if ((n.type == NodeType::Wait || n.type == NodeType::Timeout || n.type == NodeType::Cooldown ||
             n.type == NodeType::Delay || n.type == NodeType::WaitEvent || n.type == NodeType::RateLimiter) &&
            n.duration.count() < 0) {
            errors.push_back(where + ": negative duration");
        }
        if (n.type == NodeType::RateLimiter && n.param == 0) {
            errors.push_back(where + ": rateLimiter maxCalls must be positive");
        }
        if (n.weight < 0.0) {
            errors.push_back(where + ": negative weight");
        }
        if (n.type == NodeType::Condition || n.type == NodeType::Guard || n.type == NodeType::Conditional) {
            if (!p.condition.valid()) {
                errors.push_back(where + ": invalid condition");
            }
            n.condition = static_cast<u32>(def->m_conditions.size());
            def->m_conditions.push_back(p.condition);
            if ((n.type == NodeType::Guard || n.type == NodeType::Conditional) && n.abortPolicy != AbortPolicy::None) {
                def->m_hasObservers = true;
            }
        }
        if (n.type == NodeType::Action) {
            auto a = registry.find(p.actionId);
            if (!a) {
                errors.push_back(where + ": action '" + nameString(p.actionId) + "' is not registered");
            }
            n.actionSlot = static_cast<u32>(def->m_actions.size());
            def->m_actions.push_back(std::move(a));
        }
        if (n.type == NodeType::SetBlackboardValue || n.type == NodeType::CompareBlackboardValue ||
            n.type == NodeType::EmitEvent) {
            if (!n.key.valid()) {
                errors.push_back(where + ": invalid key/event name");
            }
            n.valueSlot = static_cast<u32>(def->m_values.size());
            def->m_values.push_back(p.value);
        }
        if (n.type == NodeType::WaitEvent && !n.key.valid()) {
            errors.push_back(where + ": invalid event name");
        }
        if (n.type == NodeType::CustomNode) {
            if (!p.customFn) {
                errors.push_back(where + ": custom node has no callback");
            }
            n.customSlot = static_cast<u32>(def->m_customNodes.size());
            def->m_customNodes.push_back(p.customFn);
        }
        if (n.type == NodeType::Subtree) {
            if (!p.subtree.staticDef) {
                errors.push_back(where + ": static subtree definition is null");
            }
            n.subtreeSlot = static_cast<u32>(def->m_subtrees.size());
            def->m_subtrees.push_back(p.subtree);
        }
        if (n.type == NodeType::DynamicSubtree) {
            if (!p.subtree.id.valid()) {
                errors.push_back(where + ": dynamic subtree id is invalid");
            }
            n.subtreeSlot = static_cast<u32>(def->m_subtrees.size());
            def->m_subtrees.push_back(p.subtree);
        }
        def->m_maxDepth = std::max(def->m_maxDepth, n.depth);
        def->m_nodes.push_back(n);
    }

    // 정적 Subtree 순환 및 깊이 검증
    if (errors.empty() && def->subtreeCount() > 0) {
        std::unordered_set<const BehaviorTreeDefinition*> visiting;
        std::string subErr;
        if (!checkStaticSubtreeCycle(def.get(), visiting, 0, subErr)) {
            errors.push_back(subErr);
        }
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

BehaviorTree::BehaviorTree(std::shared_ptr<const BehaviorTreeDefinition> definition,
                           std::shared_ptr<const SubtreeRegistry> subtrees, u32 subtreeDepth)
    : m_def(std::move(definition)), m_subtrees(std::move(subtrees)), m_subtreeDepth(subtreeDepth) {
    initRuntime();
}

BehaviorTree::~BehaviorTree() {
    unbindObservers();
}

void BehaviorTree::initRuntime() {
    m_state.assign(m_def->nodes().size(), NodeState{});
    m_runners.clear();
    m_runners.reserve(m_def->actionCount());
    for (u32 s = 0; s < m_def->actionCount(); ++s) {
        m_runners.emplace_back(m_def->action(s));
    }
    m_subtreeInstances.clear();
    m_subtreeInstances.resize(m_def->subtreeCount());

    m_observers.clear();
    if (m_def->hasObservers()) {
        const auto nodes = m_def->nodes();
        for (u32 i = 0; i < nodes.size(); ++i) {
            if ((nodes[i].type == NodeType::Guard || nodes[i].type == NodeType::Conditional) &&
                nodes[i].abortPolicy != AbortPolicy::None && nodes[i].condition != kNone) {
                ObserverEntry obs;
                obs.nodeIndex = i;
                obs.policy = nodes[i].abortPolicy;
                obs.keys = m_def->condition(nodes[i].condition).referencedKeys();
                obs.events = m_def->condition(nodes[i].condition).referencedEvents();
                m_observers.push_back(std::move(obs));
            }
        }
    }
}

void BehaviorTree::unbindObservers() {
    if (m_observedBb != nullptr && !m_observedAlive.expired()) {
        for (ListenerId id : m_listenerIds) {
            (void)m_observedBb->unsubscribe(id);
        }
    }
    m_listenerIds.clear();
    m_observedAlive.reset();
    m_observedBb = nullptr;
}

void BehaviorTree::bindObservers(Blackboard* bb) {
    // 구독이 없으면 (이벤트만 보는 Observer) 토큰도 없다. 토큰이 만료됐으면 같은 주소라도 새 Blackboard 다.
    if (bb == m_observedBb && (m_listenerIds.empty() || !m_observedAlive.expired())) {
        return;
    }
    unbindObservers();
    if (bb == nullptr || m_observers.empty()) {
        return;
    }
    m_observedBb = bb;
    // 모든 Observer 가 참조하는 고유 키만 구독 (중복 구독 방지)
    std::vector<Name> uniqueKeys;
    for (const auto& obs : m_observers) {
        uniqueKeys.insert(uniqueKeys.end(), obs.keys.begin(), obs.keys.end());
    }
    std::sort(uniqueKeys.begin(), uniqueKeys.end());
    uniqueKeys.erase(std::unique(uniqueKeys.begin(), uniqueKeys.end()), uniqueKeys.end());

    const std::shared_ptr<const void> alive = std::make_shared<char>();
    m_observedAlive = alive;
    for (Name key : uniqueKeys) {
        ListenerId id = bb->subscribe(key, [this, key, alive](const BlackboardChange&) {
            if (m_inObserverCallback) {
                return; // 재진입 방지
            }
            m_inObserverCallback = true;
            for (auto& obs : m_observers) {
                if (std::binary_search(obs.keys.begin(), obs.keys.end(), key)) {
                    obs.dirty = true;
                }
            }
            m_inObserverCallback = false;
        });
        m_listenerIds.push_back(id);
    }
}

void BehaviorTree::processObservers(TickContext& ctx) {
    if (m_observers.empty()) {
        return;
    }
    bindObservers(ctx.blackboard);

    // 이번 tick inbox 이벤트에 매칭되는 Observer 를 dirty 로 표시
    if (!ctx.inbox.empty()) {
        for (auto& obs : m_observers) {
            if (obs.events.empty()) {
                continue;
            }
            for (const Event& e : ctx.inbox) {
                if (std::binary_search(obs.events.begin(), obs.events.end(), e.type)) {
                    obs.dirty = true;
                    break;
                }
            }
        }
    }

    const auto nodes = m_def->nodes();
    for (auto& obs : m_observers) {
        if (!obs.dirty) {
            continue;
        }
        obs.dirty = false;
        const bool ok = m_def->condition(nodes[obs.nodeIndex].condition).evaluate(ctx);
        obs.lastResult = ok;
        obs.evaluated = true;

        const bool isRunning = m_state[obs.nodeIndex].status == Status::Running;
        // Self Abort: 자기 서브트리가 Running 중 조건이 false 가 되면 즉시 중단
        if (isRunning && !ok && (obs.policy == AbortPolicy::Self || obs.policy == AbortPolicy::Both)) {
            if (!subtreeLocked(obs.nodeIndex)) {
                halt(obs.nodeIndex, ctx);
            }
        }
        // LowerPriority Abort: 자신이 Running 이 아니고 조건이 true 가 되면, 조상 Selector 의 더 낮은 우선순위 형제를 중단
        if (!isRunning && ok && (obs.policy == AbortPolicy::LowerPriority || obs.policy == AbortPolicy::Both)) {
            u32 child = obs.nodeIndex;
            u32 p = nodes[child].parent;
            while (p != kNone) {
                const NodeType pt = nodes[p].type;
                if (pt == NodeType::Selector || pt == NodeType::MemorySelector || pt == NodeType::ReactiveSelector ||
                    pt == NodeType::PrioritySelector) {
                    const u32 pEnd = p + nodes[p].subtreeSize;
                    bool abortedLower = false;
                    // child 보다 뒤에 있는 형제 중 Running 인 것을 중단
                    for (u32 sib = child + nodes[child].subtreeSize; sib < pEnd; sib += nodes[sib].subtreeSize) {
                        if (m_state[sib].status == Status::Running && !subtreeLocked(sib)) {
                            halt(sib, ctx);
                            abortedLower = true;
                        }
                    }
                    if (abortedLower) {
                        m_state[p].counter = 0; // 다음 평가에서 높은 우선순위 브랜치부터 다시 시작
                    }
                    break;
                }
                child = p;
                p = nodes[p].parent;
            }
        }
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
        } else if (nodes[j].type == NodeType::Subtree || nodes[j].type == NodeType::DynamicSubtree) {
            auto& inst = m_subtreeInstances[nodes[j].subtreeSlot];
            if (inst.tree) {
                inst.tree->abort(ctx);
            }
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

Status BehaviorTree::tickSubtree(u32 i, TickContext& ctx) {
    const Node& n = m_def->nodes()[i];
    if (m_subtreeDepth >= BehaviorTreeDefinition::kMaxSubtreeDepth) {
        COGNORYTA_TRACE(ctx, TraceKind::Error, n.name, 0, i, "SubtreeDepthLimit"_n);
        return Status::Failure;
    }
    const auto& entry = m_def->subtree(n.subtreeSlot);
    auto& inst = m_subtreeInstances[n.subtreeSlot];

    std::shared_ptr<const BehaviorTreeDefinition> targetDef = entry.staticDef;
    u64 targetRev = 0;
    if (n.type == NodeType::DynamicSubtree) {
        if (!m_subtrees) {
            return Status::Failure;
        }
        targetDef = m_subtrees->find(entry.id);
        targetRev = m_subtrees->revisionOf(entry.id);
    }
    if (!targetDef) {
        return Status::Failure;
    }

    // 정의가 처음 바인딩되거나 Dynamic Subtree 가 교체된 경우
    if (!inst.tree || inst.boundDef != targetDef || inst.boundRevision != targetRev) {
        if (inst.tree && inst.tree->status() == Status::Running) {
            inst.tree->abort(ctx);
        }
        inst.boundDef = targetDef;
        inst.boundRevision = targetRev;
        inst.tree = std::make_unique<BehaviorTree>(targetDef, m_subtrees, m_subtreeDepth + 1);
    }

    const bool fresh = m_state[i].status != Status::Running;
    if (fresh) {
        inst.tree->reset();
    }

    TickContext subCtx = ctx;
    if (entry.binding.localScope) {
        if (!inst.localBb) {
            // 호출자 Blackboard 가 있으면 로컬 스코프 생성 (소유권 없는 래퍼 대신 parent 연결 없이 입력 복사 또는 스냅샷)
            inst.localBb = std::make_shared<Blackboard>();
            inst.localBb->setScope(BlackboardScope::Subtree);
        }
        if (fresh) {
            inst.localBb->clear();
            inst.localBb->setTime(ctx.now);
            for (const auto& [k, v] : entry.binding.parameters) {
                (void)inst.localBb->set(k, v);
            }
            if (ctx.blackboard != nullptr) {
                for (const auto& [srcKey, dstKey] : entry.binding.inputMappings) {
                    if (auto v = ctx.blackboard->get(srcKey)) {
                        (void)inst.localBb->set(dstKey, std::move(*v));
                    }
                }
            }
        }
        subCtx.blackboard = inst.localBb.get();
    } else if (fresh && ctx.blackboard != nullptr) {
        for (const auto& [k, v] : entry.binding.parameters) {
            (void)ctx.blackboard->set(k, v);
        }
        for (const auto& [srcKey, dstKey] : entry.binding.inputMappings) {
            if (srcKey != dstKey) {
                if (auto v = ctx.blackboard->get(srcKey)) {
                    (void)ctx.blackboard->set(dstKey, std::move(*v));
                }
            }
        }
    }

    const Status r = inst.tree->tick(subCtx);
    if (r == Status::Success && ctx.blackboard != nullptr) {
        Blackboard* srcBb = entry.binding.localScope ? inst.localBb.get() : ctx.blackboard;
        if (srcBb != nullptr) {
            for (const auto& [subKey, parentKey] : entry.binding.outputMappings) {
                if (auto v = srcBb->get(subKey)) {
                    (void)ctx.blackboard->set(parentKey, std::move(*v));
                }
            }
        }
    }
    return r;
}

Status BehaviorTree::tickComposite(u32 i, TickContext& ctx) {
    const auto nodes = m_def->nodes();
    const Node& n = nodes[i];
    NodeState& st = m_state[i];
    const u32 end = i + n.subtreeSize;
    const u32 first = i + 1;

    switch (n.type) {
    case NodeType::Sequence:
    case NodeType::MemorySequence:
    case NodeType::Selector:
    case NodeType::MemorySelector: {
        const bool seq = (n.type == NodeType::Sequence || n.type == NodeType::MemorySequence);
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
    case NodeType::RandomSequence:
    case NodeType::RandomSelector:
    case NodeType::WeightedRandomSelector:
    case NodeType::PrioritySelector: {
        const bool seq = (n.type == NodeType::RandomSequence);
        if (st.order.empty()) {
            st.order.reserve(n.childCount);
            for (u32 c = first; c < end; c += nodes[c].subtreeSize) {
                st.order.push_back(c);
            }
            if (n.type == NodeType::PrioritySelector) {
                std::stable_sort(st.order.begin(), st.order.end(), [&](u32 a, u32 b) {
                    return nodes[a].priority > nodes[b].priority;
                });
            } else if (n.type == NodeType::WeightedRandomSelector) {
                // 가중치 기반 비복원 추출 순서 (결정론 RNG 사용)
                std::vector<u32> pool = std::move(st.order);
                st.order.clear();
                st.order.reserve(pool.size());
                while (!pool.empty()) {
                    f64 totalW = 0.0;
                    for (u32 idx : pool) {
                        totalW += std::max(0.0, nodes[idx].weight);
                    }
                    usize pick = 0;
                    if (totalW > 0.0 && ctx.rng != nullptr) {
                        const f64 u = static_cast<f64>(ctx.rng->nextU64() >> 11) * (1.0 / 9007199254740992.0);
                        f64 acc = u * totalW;
                        for (usize k = 0; k < pool.size(); ++k) {
                            acc -= std::max(0.0, nodes[pool[k]].weight);
                            if (acc <= 0.0) {
                                pick = k;
                                break;
                            }
                        }
                    }
                    st.order.push_back(pool[pick]);
                    pool.erase(pool.begin() + static_cast<std::ptrdiff_t>(pick));
                }
            } else if (ctx.rng != nullptr) {
                // Fisher-Yates 결정론 셔플
                for (usize k = st.order.size(); k > 1; --k) {
                    const usize j = static_cast<usize>(ctx.rng->nextU64() % k);
                    std::swap(st.order[k - 1], st.order[j]);
                }
            }
        }
        while (st.counter < st.order.size()) {
            const u32 c = st.order[st.counter];
            const Status s = tickNode(c, ctx);
            if (s == Status::Running) {
                return Status::Running;
            }
            if (s == (seq ? Status::Failure : Status::Success)) {
                st.counter = 0;
                st.order.clear();
                return s;
            }
            ++st.counter;
        }
        st.counter = 0;
        st.order.clear();
        return seq ? Status::Success : Status::Failure;
    }
    case NodeType::ReactiveSequence:
    case NodeType::ReactiveSelector: {
        const bool seq = n.type == NodeType::ReactiveSequence;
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
                return Status::Running;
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
        if (st.counter == 0) {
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
        return Status::Running;
    }
    const Node& n = m_def->nodes()[i];
    NodeState& st = m_state[i];
    const bool fresh = st.status != Status::Running;
    if (fresh) {
        st.counter = 0;
        st.counter2 = 0;
        st.start = ctx.now;
        st.order.clear();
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
    case NodeType::WaitEvent: {
        if (ctx.findEvent(n.key) != nullptr) {
            r = Status::Success;
        } else if (n.duration.count() > 0 && ctx.now - m_state[i].start >= n.duration) {
            r = Status::Failure;
        } else {
            r = Status::Running;
        }
        break;
    }
    case NodeType::SetBlackboardValue: {
        if (ctx.blackboard != nullptr && ctx.blackboard->set(n.key, m_def->value(n.valueSlot)).has_value()) {
            r = Status::Success;
        } else {
            r = Status::Failure;
        }
        break;
    }
    case NodeType::CompareBlackboardValue: {
        const Value* v = ctx.blackboard != nullptr ? ctx.blackboard->find(n.key) : nullptr;
        r = (v != nullptr && compareValues(*v, n.compareOp, m_def->value(n.valueSlot))) ? Status::Success
                                                                                        : Status::Failure;
        break;
    }
    case NodeType::EmitEvent: {
        if (ctx.commands != nullptr) {
            Event e;
            e.type = n.key;
            e.payload = m_def->value(n.valueSlot);
            e.source = ctx.agent;
            ctx.commands->postEvent(std::move(e));
            r = Status::Success;
        } else {
            r = Status::Failure;
        }
        break;
    }
    case NodeType::CustomNode: {
        try {
            r = m_def->customNode(n.customSlot)(ctx);
        } catch (...) {
            r = Status::Failure;
        }
        break;
    }
    case NodeType::Subtree:
    case NodeType::DynamicSubtree: r = tickSubtree(i, ctx); break;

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
    case NodeType::RepeatUntilSuccess: {
        const Status c = tickNode(i + 1, ctx);
        if (c == Status::Success) {
            r = Status::Success;
        } else if (c == Status::Failure) {
            ++m_state[i].counter;
            r = (n.param != 0 && m_state[i].counter >= n.param) ? Status::Failure : Status::Running;
        } else {
            r = Status::Running;
        }
        break;
    }
    case NodeType::RepeatUntilFailure: {
        const Status c = tickNode(i + 1, ctx);
        if (c == Status::Failure) {
            r = Status::Success;
        } else if (c == Status::Success) {
            ++m_state[i].counter;
            r = (n.param != 0 && m_state[i].counter >= n.param) ? Status::Failure : Status::Running;
        } else {
            r = Status::Running;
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
    case NodeType::Cooldown: {
        if (fresh && st.lastEnd != Duration::min() && ctx.now - st.lastEnd < n.duration) {
            r = Status::Failure;
        } else {
            r = tickNode(i + 1, ctx);
            if (r == Status::Success || r == Status::Failure) {
                m_state[i].lastEnd = ctx.now;
            }
        }
        break;
    }
    case NodeType::Delay: {
        if (ctx.now - m_state[i].start < n.duration) {
            r = Status::Running;
        } else {
            r = tickNode(i + 1, ctx);
        }
        break;
    }
    case NodeType::RateLimiter: {
        if (fresh) {
            if (st.lastEnd == Duration::min() || ctx.now - st.lastEnd >= n.duration) {
                st.lastEnd = ctx.now;
                st.counter2 = 0;
            }
            if (st.counter2 >= n.param) {
                r = Status::Failure;
                break;
            }
            ++st.counter2;
        }
        r = tickNode(i + 1, ctx);
        break;
    }
    case NodeType::Guard:
    case NodeType::Conditional: {
        const bool ok = m_def->condition(n.condition).evaluate(ctx);
        COGNORYTA_TRACE(ctx, TraceKind::ConditionResult, n.name, 0, i, Name{}, ok ? 1.0 : 0.0);
        if (!ok) {
            if (!fresh && !subtreeLocked(i + 1)) {
                halt(i + 1, ctx);
            }
            r = Status::Failure;
        } else {
            r = tickNode(i + 1, ctx);
        }
        break;
    }
    case NodeType::RunOnce: {
        if (st.cachedResult == Status::Success || st.cachedResult == Status::Failure) {
            r = st.cachedResult;
        } else {
            r = tickNode(i + 1, ctx);
            if (r == Status::Success || r == Status::Failure) {
                m_state[i].cachedResult = r;
            }
        }
        break;
    }
    default: r = tickComposite(i, ctx); break;
    }
    setStatus(i, r, ctx);
    return r;
}

Status BehaviorTree::tick(TickContext& ctx) {
    if (m_pendingReload) {
        applyPendingReload(ctx);
    }
    if (m_root == Status::Success || m_root == Status::Failure || m_root == Status::Aborted) {
        return m_root;
    }
    if (m_def->hasObservers()) {
        processObservers(ctx);
    }
    ++m_ticks;
    m_root = tickNode(0, ctx);
    if (m_pendingReload) {
        applyPendingReload(ctx);
    }
    return m_root;
}

void BehaviorTree::applyPendingReload(TickContext& ctx) {
    if (!m_pendingReload) {
        return;
    }
    for (const auto& r : m_runners) {
        if (r.status() == ActionStatus::Running) {
            return;
        }
    }
    auto pending = std::move(m_pendingReload);
    const HotReloadPolicy policy = m_pendingReloadPolicy;
    auto res = reload(pending, policy, &ctx);
    if (!res) {
        (void)reload(pending, HotReloadPolicy::Restart, &ctx);
    }
}

VoidResult BehaviorTree::reload(std::shared_ptr<const BehaviorTreeDefinition> newDefinition, HotReloadPolicy policy,
                                TickContext* ctx) {
    if (!newDefinition) {
        return makeError(ErrorCode::InvalidArgument, "hot reload: null behavior tree definition");
    }
    if (policy == HotReloadPolicy::FinishCurrentAction) {
        bool anyRunning = false;
        for (const auto& r : m_runners) {
            if (r.status() == ActionStatus::Running) {
                anyRunning = true;
                break;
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
        if (ctx != nullptr && m_root == Status::Running) {
            halt(0, *ctx);
        }
        m_pendingReload.reset();
        unbindObservers();
        m_def = std::move(newDefinition);
        initRuntime();
        m_root = Status::Idle;
        return {};
    }

    if (policy == HotReloadPolicy::Restart) {
        m_pendingReload.reset();
        unbindObservers();
        m_def = std::move(newDefinition);
        initRuntime();
        m_root = Status::Idle;
        return {};
    }

    // PreserveCompatibleState: 노드 구조(개수 · 타입) 호환성 검증, 실패 시 Rollback
    const auto oldNodes = m_def->nodes();
    const auto newNodes = newDefinition->nodes();
    if (oldNodes.size() != newNodes.size()) {
        return makeError(ErrorCode::ValidationFailed,
                         "hot reload rollback: node count mismatch (" + std::to_string(oldNodes.size()) + " vs " +
                             std::to_string(newNodes.size()) + ")");
    }
    for (usize i = 0; i < oldNodes.size(); ++i) {
        if (oldNodes[i].type != newNodes[i].type) {
            return makeError(ErrorCode::ValidationFailed,
                             "hot reload rollback: node #" + std::to_string(i) + " type mismatch");
        }
    }

    // 호환됨 → 실행 상태 보존하며 교체
    m_pendingReload.reset();
    auto savedState = std::move(m_state);
    const Status savedRoot = m_root;
    unbindObservers();
    m_def = std::move(newDefinition);
    initRuntime();
    m_state = std::move(savedState);
    m_root = savedRoot;
    return {};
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
    for (auto& inst : m_subtreeInstances) {
        if (inst.tree) {
            inst.tree->reset();
        }
    }
    for (auto& obs : m_observers) {
        obs.dirty = false;
        obs.evaluated = false;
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
