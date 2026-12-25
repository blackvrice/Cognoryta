#include <cognoryta/blackboard/Blackboard.hpp>
#include <cognoryta/condition/Condition.hpp>

#include <algorithm>
#include <cstdio>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

const char* compareOpSymbol(CompareOp op) noexcept {
    switch (op) {
    case CompareOp::Equal: return "==";
    case CompareOp::NotEqual: return "!=";
    case CompareOp::Less: return "<";
    case CompareOp::LessEqual: return "<=";
    case CompareOp::Greater: return ">";
    case CompareOp::GreaterEqual: return ">=";
    }
    return "?";
}

bool compareValues(const Value& a, CompareOp op, const Value& b) noexcept {
    const auto x = a.toNumber();
    const auto y = b.toNumber();
    if (x && y) {
        switch (op) {
        case CompareOp::Equal: return *x == *y;
        case CompareOp::NotEqual: return *x != *y;
        case CompareOp::Less: return *x < *y;
        case CompareOp::LessEqual: return *x <= *y;
        case CompareOp::Greater: return *x > *y;
        case CompareOp::GreaterEqual: return *x >= *y;
        }
        return false;
    }
    switch (op) {
    case CompareOp::Equal: return a == b;
    case CompareOp::NotEqual: return !(a == b);
    default: {
        // 문자열은 사전 순서 비교를 허용한다
        const std::string* s = a.get<std::string>();
        const std::string* t = b.get<std::string>();
        if (s == nullptr || t == nullptr) {
            return false;
        }
        const int c = s->compare(*t);
        switch (op) {
        case CompareOp::Less: return c < 0;
        case CompareOp::LessEqual: return c <= 0;
        case CompareOp::Greater: return c > 0;
        case CompareOp::GreaterEqual: return c >= 0;
        default: return false;
        }
    }
    }
}

namespace detail {

enum class CondKind : u8 { Constant, IsTrue, Exists, Compare, CompareKeys, Range, Elapsed, Event, Custom, And, Or, Not, Xor };

struct CondNode {
    CondKind kind = CondKind::Constant;
    CompareOp op = CompareOp::Equal;
    bool constant = true;
    Name key;
    Name key2;
    Value value;
    f64 lo = 0, hi = 0;
    Duration d{0};
    u32 first = 0; // children[first .. first+count)
    u32 count = 0;
    u32 fn = 0;
};

struct ConditionProgram {
    std::vector<CondNode> nodes;
    std::vector<u32> children;
    std::vector<ConditionFn> fns;
    u32 root = 0;
    u32 depth = 1;
    bool valid = true;
};

} // namespace detail

using detail::CondKind;
using detail::CondNode;
using detail::ConditionProgram;

namespace {

std::shared_ptr<const ConditionProgram> leaf(CondNode n, ConditionFn fn = {}) {
    auto p = std::make_shared<ConditionProgram>();
    if (fn) {
        n.fn = 0;
        p->fns.push_back(std::move(fn));
    }
    p->nodes.push_back(std::move(n));
    return p;
}

// 자식 프로그램들을 이어 붙이고 새 루트 노드를 만든다
std::shared_ptr<const ConditionProgram> combine(CondKind kind, const std::vector<const ConditionProgram*>& kids) {
    auto p = std::make_shared<ConditionProgram>();
    std::vector<u32> roots;
    u32 depth = 0;
    for (const ConditionProgram* k : kids) {
        const u32 nodeOff = static_cast<u32>(p->nodes.size());
        const u32 childOff = static_cast<u32>(p->children.size());
        const u32 fnOff = static_cast<u32>(p->fns.size());
        for (CondNode n : k->nodes) {
            n.first += childOff;
            if (n.kind == CondKind::Custom) {
                n.fn += fnOff;
            }
            p->nodes.push_back(std::move(n));
        }
        for (u32 c : k->children) {
            p->children.push_back(c + nodeOff);
        }
        for (const auto& f : k->fns) {
            p->fns.push_back(f);
        }
        roots.push_back(k->root + nodeOff);
        depth = std::max(depth, k->depth);
        p->valid = p->valid && k->valid;
    }
    CondNode n;
    n.kind = kind;
    n.first = static_cast<u32>(p->children.size());
    n.count = static_cast<u32>(roots.size());
    p->children.insert(p->children.end(), roots.begin(), roots.end());
    p->root = static_cast<u32>(p->nodes.size());
    p->nodes.push_back(std::move(n));
    p->depth = depth + 1;
    if (p->depth > Condition::kMaxDepth) {
        p->valid = false;
    }
    return p;
}

std::shared_ptr<const ConditionProgram> constantProgram(bool v) {
    CondNode n;
    n.kind = CondKind::Constant;
    n.constant = v;
    return leaf(std::move(n));
}

bool evalNode(const ConditionProgram& p, u32 i, const TickContext& ctx) {
    const CondNode& n = p.nodes[i];
    const Blackboard* bb = ctx.blackboard;
    switch (n.kind) {
    case CondKind::Constant: return n.constant;
    case CondKind::IsTrue: {
        const Value* v = bb != nullptr ? bb->find(n.key) : nullptr;
        const bool* b = v != nullptr ? v->get<bool>() : nullptr;
        return b != nullptr && *b;
    }
    case CondKind::Exists: return bb != nullptr && bb->find(n.key) != nullptr;
    case CondKind::Compare: {
        const Value* v = bb != nullptr ? bb->find(n.key) : nullptr;
        return v != nullptr && compareValues(*v, n.op, n.value);
    }
    case CondKind::CompareKeys: {
        const Value* a = bb != nullptr ? bb->find(n.key) : nullptr;
        const Value* b = bb != nullptr ? bb->find(n.key2) : nullptr;
        return a != nullptr && b != nullptr && compareValues(*a, n.op, *b);
    }
    case CondKind::Range: {
        const Value* v = bb != nullptr ? bb->find(n.key) : nullptr;
        const auto x = v != nullptr ? v->toNumber() : std::nullopt;
        return x && *x >= n.lo && *x <= n.hi;
    }
    case CondKind::Elapsed: {
        const Value* v = bb != nullptr ? bb->find(n.key) : nullptr;
        const Timestamp* t = v != nullptr ? v->get<Timestamp>() : nullptr;
        return t != nullptr && ctx.now - t->time >= n.d;
    }
    case CondKind::Event: return ctx.findEvent(n.key) != nullptr;
    case CondKind::Custom: return p.fns[n.fn](ctx);
    case CondKind::And:
        for (u32 k = 0; k < n.count; ++k) {
            if (!evalNode(p, p.children[n.first + k], ctx)) {
                return false;
            }
        }
        return true;
    case CondKind::Or:
        for (u32 k = 0; k < n.count; ++k) {
            if (evalNode(p, p.children[n.first + k], ctx)) {
                return true;
            }
        }
        return false;
    case CondKind::Not: return !evalNode(p, p.children[n.first], ctx);
    case CondKind::Xor: {
        bool r = false;
        for (u32 k = 0; k < n.count; ++k) {
            r = r != evalNode(p, p.children[n.first + k], ctx);
        }
        return r;
    }
    }
    return false;
}

void describeNode(const ConditionProgram& p, u32 i, std::string& out) {
    const CondNode& n = p.nodes[i];
    char buf[64];
    switch (n.kind) {
    case CondKind::Constant: out += n.constant ? "true" : "false"; return;
    case CondKind::IsTrue: out += nameString(n.key); return;
    case CondKind::Exists: out += "exists(" + nameString(n.key) + ")"; return;
    case CondKind::Compare:
        out += nameString(n.key) + " " + compareOpSymbol(n.op) + " " + n.value.toString();
        return;
    case CondKind::CompareKeys:
        out += nameString(n.key) + " " + compareOpSymbol(n.op) + " " + nameString(n.key2);
        return;
    case CondKind::Range:
        std::snprintf(buf, sizeof(buf), " in [%g, %g]", n.lo, n.hi);
        out += nameString(n.key) + buf;
        return;
    case CondKind::Elapsed:
        std::snprintf(buf, sizeof(buf), ") >= %gs", toSeconds(n.d));
        out += "elapsed(" + nameString(n.key) + buf;
        return;
    case CondKind::Event: out += "event(" + nameString(n.key) + ")"; return;
    case CondKind::Custom: out += nameString(n.key) + "()"; return;
    case CondKind::Not:
        out += "!";
        describeNode(p, p.children[n.first], out);
        return;
    case CondKind::And:
    case CondKind::Or:
    case CondKind::Xor: {
        const char* sep = n.kind == CondKind::And ? " && " : (n.kind == CondKind::Or ? " || " : " ^ ");
        out += "(";
        for (u32 k = 0; k < n.count; ++k) {
            if (k) {
                out += sep;
            }
            describeNode(p, p.children[n.first + k], out);
        }
        out += ")";
        return;
    }
    }
}

} // namespace

Condition Condition::constant(bool value) {
    return Condition(constantProgram(value));
}

Condition Condition::isTrue(Name key) {
    CondNode n;
    n.kind = CondKind::IsTrue;
    n.key = key;
    return Condition(leaf(std::move(n)));
}

Condition Condition::exists(Name key) {
    CondNode n;
    n.kind = CondKind::Exists;
    n.key = key;
    return Condition(leaf(std::move(n)));
}

Condition Condition::compare(Name key, CompareOp op, Value rhs) {
    CondNode n;
    n.kind = CondKind::Compare;
    n.key = key;
    n.op = op;
    n.value = std::move(rhs);
    return Condition(leaf(std::move(n)));
}

Condition Condition::compareKeys(Name lhs, CompareOp op, Name rhs) {
    CondNode n;
    n.kind = CondKind::CompareKeys;
    n.key = lhs;
    n.key2 = rhs;
    n.op = op;
    return Condition(leaf(std::move(n)));
}

Condition Condition::inRange(Name key, f64 lo, f64 hi) {
    CondNode n;
    n.kind = CondKind::Range;
    n.key = key;
    n.lo = lo;
    n.hi = hi;
    return Condition(leaf(std::move(n)));
}

Condition Condition::elapsedSince(Name timestampKey, Duration d) {
    CondNode n;
    n.kind = CondKind::Elapsed;
    n.key = timestampKey;
    n.d = d;
    return Condition(leaf(std::move(n)));
}

Condition Condition::eventReceived(Name eventType) {
    CondNode n;
    n.kind = CondKind::Event;
    n.key = eventType;
    return Condition(leaf(std::move(n)));
}

Condition Condition::custom(Name id, ConditionFn fn) {
    if (!fn) {
        auto p = std::make_shared<ConditionProgram>(*constantProgram(false));
        p->valid = false;
        return Condition(std::move(p));
    }
    CondNode n;
    n.kind = CondKind::Custom;
    n.key = id;
    return Condition(leaf(std::move(n), std::move(fn)));
}


// Condition 의 private 프로그램에 접근하기 위한 내부 도우미
struct ConditionAccess {
    static const ConditionProgram* get(const Condition& c,
                                       std::vector<std::shared_ptr<const ConditionProgram>>& hold);
};

namespace {
std::shared_ptr<const ConditionProgram> combineConditions(CondKind kind, const std::vector<Condition>& cs);
}

Condition Condition::allOf(const std::vector<Condition>& conditions) {
    if (conditions.empty()) {
        return constant(true);
    }
    return Condition(combineConditions(CondKind::And, conditions));
}

Condition Condition::anyOf(const std::vector<Condition>& conditions) {
    if (conditions.empty()) {
        return constant(false);
    }
    return Condition(combineConditions(CondKind::Or, conditions));
}

Condition Condition::notOf(const Condition& c) {
    return Condition(combineConditions(CondKind::Not, {c}));
}

Condition Condition::xorOf(const Condition& a, const Condition& b) {
    return Condition(combineConditions(CondKind::Xor, {a, b}));
}

namespace {
std::shared_ptr<const ConditionProgram> combineConditions(CondKind kind, const std::vector<Condition>& cs) {
    std::vector<std::shared_ptr<const ConditionProgram>> hold;
    std::vector<const ConditionProgram*> kids;
    kids.reserve(cs.size());
    for (const Condition& c : cs) {
        kids.push_back(ConditionAccess::get(c, hold));
    }
    return combine(kind, kids);
}
} // namespace

const ConditionProgram* ConditionAccess::get(const Condition& c,
                                             std::vector<std::shared_ptr<const ConditionProgram>>& hold) {
    if (c.empty()) {
        hold.push_back(constantProgram(true));
        return hold.back().get();
    }
    return c.m_program.get();
}

bool Condition::evaluate(const TickContext& ctx) const {
    if (!m_program) {
        return true;
    }
    if (!m_program->valid) {
        return false;
    }
    return evalNode(*m_program, m_program->root, ctx);
}

bool Condition::valid() const noexcept {
    return m_program == nullptr || m_program->valid;
}

u32 Condition::depth() const noexcept {
    return m_program ? m_program->depth : 0;
}

usize Condition::nodeCount() const noexcept {
    return m_program ? m_program->nodes.size() : 0;
}

std::string Condition::describe() const {
    if (!m_program) {
        return "true";
    }
    std::string out;
    if (!m_program->valid) {
        out = "<invalid> ";
    }
    describeNode(*m_program, m_program->root, out);
    return out;
}

std::vector<Name> Condition::referencedKeys() const {
    std::vector<Name> keys;
    if (!m_program) {
        return keys;
    }
    for (const CondNode& n : m_program->nodes) {
        switch (n.kind) {
        case CondKind::IsTrue:
        case CondKind::Exists:
        case CondKind::Compare:
        case CondKind::Range:
        case CondKind::Elapsed:
            if (n.key.valid()) {
                keys.push_back(n.key);
            }
            break;
        case CondKind::CompareKeys:
            if (n.key.valid()) {
                keys.push_back(n.key);
            }
            if (n.key2.valid()) {
                keys.push_back(n.key2);
            }
            break;
        default: break;
        }
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    return keys;
}

std::vector<Name> Condition::referencedEvents() const {
    std::vector<Name> evs;
    if (!m_program) {
        return evs;
    }
    for (const CondNode& n : m_program->nodes) {
        if (n.kind == CondKind::Event && n.key.valid()) {
            evs.push_back(n.key);
        }
    }
    std::sort(evs.begin(), evs.end());
    evs.erase(std::unique(evs.begin(), evs.end()), evs.end());
    return evs;
}

ConditionSpec Condition::exportSpec() const {
    ConditionSpec spec;
    if (!m_program) {
        return spec;
    }
    spec.root = m_program->root;
    spec.nodes.reserve(m_program->nodes.size());
    for (const CondNode& n : m_program->nodes) {
        ConditionNodeDesc d;
        d.kind = static_cast<ConditionKind>(n.kind);
        d.op = n.op;
        d.constant = n.constant;
        d.key = n.key;
        d.key2 = n.key2;
        d.value = n.value;
        d.lo = n.lo;
        d.hi = n.hi;
        d.duration = n.d;
        for (u32 k = 0; k < n.count; ++k) {
            d.children.push_back(m_program->children[n.first + k]);
        }
        spec.nodes.push_back(std::move(d));
    }
    return spec;
}

Result<Condition> Condition::fromSpec(const ConditionSpec& spec, const ConditionRegistry* registry) {
    if (spec.nodes.empty()) {
        return Condition{};
    }
    if (spec.root >= spec.nodes.size()) {
        return makeError(ErrorCode::ValidationFailed, "condition spec root out of range");
    }
    auto p = std::make_shared<ConditionProgram>();
    p->root = spec.root;
    p->nodes.reserve(spec.nodes.size());
    for (usize i = 0; i < spec.nodes.size(); ++i) {
        const ConditionNodeDesc& d = spec.nodes[i];
        CondNode n;
        n.kind = static_cast<CondKind>(d.kind);
        n.op = d.op;
        n.constant = d.constant;
        n.key = d.key;
        n.key2 = d.key2;
        n.value = d.value;
        n.lo = d.lo;
        n.hi = d.hi;
        n.d = d.duration;
        n.first = static_cast<u32>(p->children.size());
        n.count = static_cast<u32>(d.children.size());
        for (u32 c : d.children) {
            if (c >= spec.nodes.size()) {
                return makeError(ErrorCode::ValidationFailed, "condition child index out of range");
            }
            p->children.push_back(c);
        }
        if (n.kind == CondKind::Custom) {
            ConditionFn fn = registry != nullptr ? registry->find(n.key) : nullptr;
            if (!fn) {
                return makeError(ErrorCode::NotFound, "custom condition not registered", nameString(n.key));
            }
            n.fn = static_cast<u32>(p->fns.size());
            p->fns.push_back(std::move(fn));
        }
        p->nodes.push_back(std::move(n));
    }
    // 순환 및 깊이 검증 (DFS)
    std::vector<u8> color(p->nodes.size(), 0); // 0=미방문, 1=진행중, 2=완료
    u32 maxDepth = 0;
    auto dfs = [&](auto& self, u32 idx, u32 depth) -> VoidResult {
        if (depth > Condition::kMaxDepth) {
            return makeError(ErrorCode::ValidationFailed, "condition depth limit exceeded");
        }
        if (color[idx] == 1) {
            return makeError(ErrorCode::ValidationFailed, "cycle detected in condition spec");
        }
        if (color[idx] == 2) {
            return {};
        }
        color[idx] = 1;
        maxDepth = std::max(maxDepth, depth);
        const CondNode& n = p->nodes[idx];
        for (u32 k = 0; k < n.count; ++k) {
            if (auto r = self(self, p->children[n.first + k], depth + 1); !r) {
                return r;
            }
        }
        color[idx] = 2;
        return {};
    };
    if (auto r = dfs(dfs, p->root, 1); !r) {
        return std::unexpected(r.error());
    }
    p->depth = maxDepth;
    p->valid = true;
    return Condition(std::move(p));
}

VoidResult ConditionRegistry::add(Name id, ConditionFn fn) {
    if (!id.valid() || !fn) {
        return makeError(ErrorCode::InvalidArgument, "invalid condition id or function");
    }
    auto [it, inserted] = m_fns.try_emplace(id, std::move(fn));
    if (!inserted) {
        return makeError(ErrorCode::AlreadyExists, "condition already registered", nameString(id));
    }
    return {};
}

VoidResult ConditionRegistry::replace(Name id, ConditionFn fn) {
    if (!id.valid() || !fn) {
        return makeError(ErrorCode::InvalidArgument, "invalid condition id or function");
    }
    m_fns[id] = std::move(fn);
    return {};
}

bool ConditionRegistry::remove(Name id) {
    return m_fns.erase(id) > 0;
}

ConditionFn ConditionRegistry::find(Name id) const {
    auto it = m_fns.find(id);
    return it != m_fns.end() ? it->second : nullptr;
}

} // namespace cognoryta
