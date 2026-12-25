#include <cognoryta/agent/World.hpp>

#include <algorithm>

#include "debug/TraceEmit.hpp"

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {
namespace {
using namespace cognoryta::literals;

std::unexpected<Error> notFound(AgentId id) {
    return makeError(ErrorCode::NotFound, "agent not found (destroyed or invalid handle)",
                     "agent " + std::to_string(id.toU64()));
}
std::unexpected<Error> duringTick() {
    return makeError(ErrorCode::Unsupported,
                     "World cannot be changed while agents are ticking — use TickContext::commands");
}

} // namespace

const char* agentStateName(AgentState s) noexcept {
    switch (s) {
    case AgentState::Created: return "Created";
    case AgentState::Idle: return "Idle";
    case AgentState::Observing: return "Observing";
    case AgentState::Evaluating: return "Evaluating";
    case AgentState::Reasoning: return "Reasoning";
    case AgentState::Planning: return "Planning";
    case AgentState::Executing: return "Executing";
    case AgentState::Waiting: return "Waiting";
    case AgentState::Suspended: return "Suspended";
    case AgentState::Completed: return "Completed";
    case AgentState::Failed: return "Failed";
    case AgentState::Cancelled: return "Cancelled";
    case AgentState::Terminated: return "Terminated";
    }
    return "?";
}

World::World(WorldConfig config)
    : m_config(config), m_actions(std::make_shared<ActionRegistry>()), m_global(std::make_shared<Blackboard>()),
      m_events(config.events) {
    m_global->setScope(BlackboardScope::Global);
    if (config.traceCapacity > 0) {
        m_trace = std::make_unique<TraceBuffer>(config.traceCapacity);
    }
}

World::~World() {
    // 실행 중인 Action 에 취소를 알린다 (RAII: Behavior 소멸 전에)
    for (u32 d = 0; d < m_hot.size(); ++d) {
        if (m_cold[d].behavior && m_cold[d].behavior->status() == Status::Running) {
            TickContext ctx = makeContext(d);
            m_cold[d].behavior->abort(ctx);
        }
    }
}

void World::enableTrace(usize capacity) {
    if (capacity == 0) {
        m_trace.reset();
    } else {
        m_trace = std::make_unique<TraceBuffer>(capacity);
    }
}

// ---- 내부 ---------------------------------------------------------------------------------------------------------

u32 World::denseIndex(AgentId id) const noexcept {
    if (id.index >= m_sparse.size() || m_generations[id.index] != id.generation) {
        return kNoIndex;
    }
    const u32 d = m_sparse[id.index];
    if (d == kNoIndex || m_hot[d].pendingDestroy) {
        return kNoIndex;
    }
    return d;
}

u32 World::groupSlot(GroupId g) const noexcept {
    if (g.index >= m_groups.size()) {
        return kNoIndex;
    }
    const Group& grp = m_groups[g.index];
    return grp.alive && grp.generation == g.generation ? g.index : kNoIndex;
}

Blackboard* World::contextBlackboard(u32 dense) noexcept {
    if (m_cold[dense].blackboard) {
        return m_cold[dense].blackboard.get();
    }
    const u32 g = m_hot[dense].group;
    if (g != kNoIndex && g < m_groups.size() && m_groups[g].alive) {
        return m_groups[g].blackboard.get();
    }
    return m_global.get();
}

TickContext World::makeContext(u32 dense) {
    Cold& c = m_cold[dense];
    TickContext ctx;
    ctx.agent = m_hot[dense].id.toU64();
    ctx.blackboard = contextBlackboard(dense);
    ctx.now = m_now;
    ctx.frame = m_frame;
    ctx.inbox = c.processing;
    ctx.commands = &c.commands;
    ctx.trace = m_trace.get();
    ctx.rng = &c.rng;
    return ctx;
}

void World::setTime(Duration now, u64 frame) {
    m_now = now;
    m_frame = frame;
    m_global->setTime(now);
    for (Group& g : m_groups) {
        if (g.alive) {
            g.blackboard->setTime(now);
        }
    }
    m_events.setTime(now);
}

void World::eraseDense(u32 d) {
    const u32 slot = m_hot[d].id.index;
    if (++m_generations[slot] == 0) { // 세대 0 은 쓰지 않는다: toU64() == 0 은 "대상 없음" · C ABI 의 null 핸들
        m_generations[slot] = 1;
    }
    m_sparse[slot] = kNoIndex;
    m_freeSlots.push_back(slot);
    const u32 last = static_cast<u32>(m_hot.size()) - 1;
    if (d != last) {
        m_hot[d] = std::move(m_hot[last]);
        m_cold[d] = std::move(m_cold[last]);
        m_sparse[m_hot[d].id.index] = d;
    }
    m_hot.pop_back();
    m_cold.pop_back();
}

void World::applyPendingDestroys() {
    if (m_pendingDestroyCount == 0) {
        return;
    }
    // 뒤에서부터 지운다: 교환 삭제가 아직 보지 않은 원소를 앞으로 옮기지 않게
    for (u32 d = static_cast<u32>(m_hot.size()); d-- > 0;) {
        if (m_hot[d].pendingDestroy) {
            eraseDense(d);
        }
    }
    m_pendingDestroyCount = 0;
}

void World::deliver(u32 d, const Event& e) {
    Cold& c = m_cold[d];
    if (c.inbox.size() >= c.inboxCapacity) {
        ++c.droppedEvents;
        if (m_trace) {
            m_trace->record(TraceRecord{m_frame, m_now, m_hot[d].id.toU64(), TraceKind::EventDropped, 0, 0, e.type,
                                        Name{}, 0});
        }
        return;
    }
    c.inbox.push_back(e);
    if (m_hot[d].wakeOnEvent) {
        if (m_hot[d].sleeping) {
            m_hot[d].sleeping = false;
            if (m_hot[d].state == AgentState::Waiting) {
                m_hot[d].state = AgentState::Idle;
            }
        }
        if (m_hot[d].nextUpdate > m_now) {
            m_hot[d].nextUpdate = m_now;
        }
    }
}

AgentInfo World::infoOf(u32 d) const {
    const Hot& h = m_hot[d];
    const Cold& c = m_cold[d];
    AgentInfo i;
    i.id = h.id;
    i.type = c.type;
    if (h.group != kNoIndex && h.group < m_groups.size()) {
        i.group = GroupId{h.group, m_groups[h.group].generation};
    }
    i.state = h.state;
    i.lastStatus = c.lastStatus;
    i.priority = h.priority;
    i.updateInterval = h.interval;
    i.nextUpdate = h.nextUpdate;
    i.lastUpdate = c.lastUpdate;
    i.tickCount = c.tickCount;
    i.droppedEvents = c.droppedEvents;
    i.lastStepsUsed = c.lastSteps;
    i.enabled = h.enabled;
    i.userData = c.userData;
    return i;
}

// ---- 그룹 ---------------------------------------------------------------------------------------------------------

Result<GroupId> World::createGroup(Name name) {
    for (u32 i = 0; i < m_groups.size(); ++i) {
        if (!m_groups[i].alive) {
            Group& g = m_groups[i];
            g.alive = true;
            g.name = name;
            g.blackboard = std::make_shared<Blackboard>(m_global);
            g.blackboard->setScope(BlackboardScope::Group);
            g.blackboard->setTime(m_now);
            return GroupId{i, g.generation};
        }
    }
    Group g;
    g.alive = true;
    g.name = name;
    g.blackboard = std::make_shared<Blackboard>(m_global);
    g.blackboard->setScope(BlackboardScope::Group);
    g.blackboard->setTime(m_now);
    m_groups.push_back(std::move(g));
    m_groups.back().generation = 1; // 세대 0 은 쓰지 않는다 (toU64() == 0 은 null)
    return GroupId{static_cast<u32>(m_groups.size() - 1), 1};
}

VoidResult World::destroyGroup(GroupId group) {
    const u32 slot = groupSlot(group);
    if (slot == kNoIndex) {
        return makeError(ErrorCode::NotFound, "group not found");
    }
    for (const Hot& h : m_hot) {
        if (h.group == slot && !h.pendingDestroy) {
            return makeError(ErrorCode::ValidationFailed, "group still has members");
        }
    }
    Group& g = m_groups[slot];
    g.alive = false;
    if (++g.generation == 0) {
        g.generation = 1;
    }
    g.blackboard.reset();
    return {};
}

Blackboard* World::groupBlackboard(GroupId group) {
    const u32 slot = groupSlot(group);
    return slot == kNoIndex ? nullptr : m_groups[slot].blackboard.get();
}

std::vector<AgentId> World::groupMembers(GroupId group) const {
    std::vector<AgentId> out;
    const u32 slot = groupSlot(group);
    if (slot == kNoIndex) {
        return out;
    }
    for (const Hot& h : m_hot) {
        if (h.group == slot && !h.pendingDestroy) {
            out.push_back(h.id);
        }
    }
    return out;
}

// ---- Agent 수명 ---------------------------------------------------------------------------------------------------

Result<AgentId> World::createAgent(const AgentDesc& desc, std::unique_ptr<Behavior> behavior) {
    if (m_updating && m_ticking) {
        return duringTick();
    }
    u32 groupIdx = kNoIndex;
    if (desc.group.valid()) {
        groupIdx = groupSlot(desc.group);
        if (groupIdx == kNoIndex) {
            return makeError(ErrorCode::NotFound, "agent group not found");
        }
    }
    if (desc.maxStepsPerTick == 0) {
        return makeError(ErrorCode::InvalidArgument, "maxStepsPerTick must be positive");
    }
    if (desc.updateInterval.count() < 0) {
        return makeError(ErrorCode::InvalidArgument, "updateInterval must not be negative");
    }
    if (m_hot.size() >= static_cast<usize>(kNoIndex) - 1) {
        return makeError(ErrorCode::OutOfMemory, "too many agents");
    }

    u32 slot;
    if (!m_freeSlots.empty()) {
        slot = m_freeSlots.back();
        m_freeSlots.pop_back();
    } else {
        slot = static_cast<u32>(m_sparse.size());
        m_sparse.push_back(kNoIndex);
        m_generations.push_back(1);
    }
    const u32 dense = static_cast<u32>(m_hot.size());
    m_sparse[slot] = dense;
    const u64 seq = m_nextSequence++;

    Hot h;
    h.id = AgentId{slot, m_generations[slot]};
    h.group = groupIdx;
    h.state = behavior ? AgentState::Created : AgentState::Idle;
    h.affinity = desc.affinity;
    h.wakeOnEvent = desc.wakeOnEvent;
    h.eventDriven = desc.eventDriven;
    h.sleeping = desc.eventDriven;
    h.restartOnCompletion = desc.restartOnCompletion;
    if (desc.eventDriven) {
        h.state = AgentState::Waiting;
    }
    h.priority = desc.priority;
    h.maxSteps = desc.maxStepsPerTick;
    h.interval = desc.updateInterval;
    h.sequence = seq;
    h.nextUpdate = m_now;
    if (desc.staggerFirstUpdate && desc.updateInterval.count() > 0) {
        h.nextUpdate += Duration(desc.updateInterval.count() * static_cast<i64>(seq % 16) / 16);
    }

    Cold c;
    c.type = desc.type;
    if (desc.localBlackboard) {
        std::shared_ptr<Blackboard> parent = groupIdx != kNoIndex ? m_groups[groupIdx].blackboard : m_global;
        c.blackboard = std::make_shared<Blackboard>(std::move(parent));
        c.blackboard->setScope(BlackboardScope::Agent);
        c.blackboard->setTime(m_now);
    }
    c.behavior = std::move(behavior);
    c.rng = axiontela::random::CounterRng(axiontela::random::mixSeed(m_config.seed, seq));
    c.inboxCapacity = desc.inboxCapacity;
    c.userData = desc.userData;
    c.capabilities = desc.capabilities;
    std::sort(c.capabilities.begin(), c.capabilities.end());

    m_hot.push_back(std::move(h));
    m_cold.push_back(std::move(c));
    return m_hot.back().id;
}

Result<std::vector<AgentId>> World::createAgents(u32 count, const AgentDesc& desc,
                                                 const std::function<std::unique_ptr<Behavior>(u32)>& factory) {
    std::vector<AgentId> ids;
    ids.reserve(count);
    m_hot.reserve(m_hot.size() + count);
    m_cold.reserve(m_cold.size() + count);
    for (u32 i = 0; i < count; ++i) {
        auto id = createAgent(desc, factory ? factory(i) : nullptr);
        if (!id) {
            destroyAgents(ids);
            return std::unexpected(id.error());
        }
        ids.push_back(*id);
    }
    return ids;
}

VoidResult World::destroyAgent(AgentId id) {
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return notFound(id);
    }
    if (m_updating) {
        // 갱신 중: 표시만 하고 갱신이 끝날 때 지운다. Behavior abort 는 tick 중이 아닐 때만 (tick 중이면 지울 때).
        m_hot[d].pendingDestroy = true;
        m_hot[d].state = AgentState::Terminated;
        ++m_pendingDestroyCount;
        if (!m_ticking && m_cold[d].behavior && m_cold[d].behavior->status() == Status::Running) {
            TickContext ctx = makeContext(d);
            m_cold[d].behavior->abort(ctx);
        }
        return {};
    }
    if (m_cold[d].behavior && m_cold[d].behavior->status() == Status::Running) {
        TickContext ctx = makeContext(d);
        m_cold[d].behavior->abort(ctx);
    }
    eraseDense(d);
    return {};
}

usize World::destroyAgents(std::span<const AgentId> ids) {
    usize n = 0;
    for (AgentId id : ids) {
        n += destroyAgent(id).has_value() ? 1u : 0u;
    }
    return n;
}

bool World::alive(AgentId id) const noexcept {
    return denseIndex(id) != kNoIndex;
}

usize World::agentCount() const noexcept {
    return m_hot.size() - m_pendingDestroyCount;
}

// ---- Agent 제어 ---------------------------------------------------------------------------------------------------

VoidResult World::setBehavior(AgentId id, std::unique_ptr<Behavior> behavior) {
    if (m_ticking) {
        return duringTick();
    }
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return notFound(id);
    }
    Cold& c = m_cold[d];
    if (c.behavior && c.behavior->status() == Status::Running) {
        TickContext ctx = makeContext(d);
        c.behavior->abort(ctx);
    }
    c.behavior = std::move(behavior);
    m_hot[d].state = c.behavior ? AgentState::Created : AgentState::Idle;
    m_hot[d].nextUpdate = m_now;
    return {};
}

VoidResult World::suspend(AgentId id) {
    if (m_ticking) {
        return duringTick();
    }
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return notFound(id);
    }
    m_hot[d].state = AgentState::Suspended;
    return {};
}

VoidResult World::resume(AgentId id) {
    if (m_ticking) {
        return duringTick();
    }
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return notFound(id);
    }
    if (m_hot[d].state == AgentState::Suspended) {
        const Behavior* b = m_cold[d].behavior.get();
        m_hot[d].state = b == nullptr ? AgentState::Idle
                                      : (b->status() == Status::Running ? AgentState::Executing : AgentState::Created);
        m_hot[d].nextUpdate = m_now;
    }
    return {};
}

VoidResult World::cancel(AgentId id) {
    if (m_ticking) {
        return duringTick();
    }
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return notFound(id);
    }
    if (m_cold[d].behavior) {
        TickContext ctx = makeContext(d);
        m_cold[d].behavior->abort(ctx);
    }
    m_hot[d].state = AgentState::Cancelled;
    return {};
}

VoidResult World::restart(AgentId id) {
    if (m_ticking) {
        return duringTick();
    }
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return notFound(id);
    }
    Cold& c = m_cold[d];
    if (c.behavior) {
        if (c.behavior->status() == Status::Running) {
            TickContext ctx = makeContext(d);
            c.behavior->abort(ctx);
        }
        c.behavior->reset();
    }
    m_hot[d].state = c.behavior ? AgentState::Created : AgentState::Idle;
    m_hot[d].nextUpdate = m_now;
    return {};
}

#define COGNORYTA_AGENT_SETTER(fn, param_t, field)                                                                     \
    VoidResult World::fn(AgentId id, param_t v) {                                                                      \
        if (m_ticking) {                                                                                               \
            return duringTick();                                                                                       \
        }                                                                                                              \
        const u32 d = denseIndex(id);                                                                                  \
        if (d == kNoIndex) {                                                                                           \
            return notFound(id);                                                                                       \
        }                                                                                                              \
        m_hot[d].field = v;                                                                                            \
        return {};                                                                                                     \
    }
COGNORYTA_AGENT_SETTER(setEnabled, bool, enabled)
COGNORYTA_AGENT_SETTER(setPriority, i32, priority)
#undef COGNORYTA_AGENT_SETTER

VoidResult World::setUpdateInterval(AgentId id, Duration interval) {
    if (m_ticking) {
        return duringTick();
    }
    if (interval.count() < 0) {
        return makeError(ErrorCode::InvalidArgument, "interval must not be negative");
    }
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return notFound(id);
    }
    m_hot[d].interval = interval;
    m_hot[d].nextUpdate = std::min(m_hot[d].nextUpdate, m_now + interval);
    return {};
}

VoidResult World::setMaxSteps(AgentId id, u32 steps) {
    if (m_ticking) {
        return duringTick();
    }
    if (steps == 0) {
        return makeError(ErrorCode::InvalidArgument, "steps must be positive");
    }
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return notFound(id);
    }
    m_hot[d].maxSteps = steps;
    return {};
}

VoidResult World::sleep(AgentId id) {
    if (m_ticking) {
        return duringTick();
    }
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return notFound(id);
    }
    m_hot[d].sleeping = true;
    m_hot[d].state = AgentState::Waiting;
    return {};
}

VoidResult World::wake(AgentId id) {
    if (m_ticking) {
        return duringTick();
    }
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return notFound(id);
    }
    m_hot[d].sleeping = false;
    if (m_hot[d].state == AgentState::Waiting) {
        m_hot[d].state = AgentState::Idle;
    }
    m_hot[d].nextUpdate = m_now;
    return {};
}

VoidResult World::suspendGroup(GroupId group) {
    const u32 slot = groupSlot(group);
    if (slot == kNoIndex) {
        return makeError(ErrorCode::NotFound, "group not found");
    }
    for (const Hot& h : m_hot) {
        if (h.group == slot && !h.pendingDestroy) {
            if (auto r = suspend(h.id); !r) {
                return r;
            }
        }
    }
    return {};
}

VoidResult World::resumeGroup(GroupId group) {
    const u32 slot = groupSlot(group);
    if (slot == kNoIndex) {
        return makeError(ErrorCode::NotFound, "group not found");
    }
    for (const Hot& h : m_hot) {
        if (h.group == slot && !h.pendingDestroy) {
            if (auto r = resume(h.id); !r) {
                return r;
            }
        }
    }
    return {};
}

VoidResult World::setGroupUpdateInterval(GroupId group, Duration interval) {
    const u32 slot = groupSlot(group);
    if (slot == kNoIndex) {
        return makeError(ErrorCode::NotFound, "group not found");
    }
    for (const Hot& h : m_hot) {
        if (h.group == slot && !h.pendingDestroy) {
            if (auto r = setUpdateInterval(h.id, interval); !r) {
                return r;
            }
        }
    }
    return {};
}

VoidResult World::setGroupEnabled(GroupId group, bool enabled) {
    const u32 slot = groupSlot(group);
    if (slot == kNoIndex) {
        return makeError(ErrorCode::NotFound, "group not found");
    }
    for (const Hot& h : m_hot) {
        if (h.group == slot && !h.pendingDestroy) {
            if (auto r = setEnabled(h.id, enabled); !r) {
                return r;
            }
        }
    }
    return {};
}

VoidResult World::wakeGroup(GroupId group) {
    const u32 slot = groupSlot(group);
    if (slot == kNoIndex) {
        return makeError(ErrorCode::NotFound, "group not found");
    }
    for (const Hot& h : m_hot) {
        if (h.group == slot && !h.pendingDestroy) {
            if (auto r = wake(h.id); !r) {
                return r;
            }
        }
    }
    return {};
}

// ---- 조회 ---------------------------------------------------------------------------------------------------------

Result<AgentState> World::state(AgentId id) const {
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return notFound(id);
    }
    return m_hot[d].state;
}

Result<AgentInfo> World::info(AgentId id) const {
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return notFound(id);
    }
    return infoOf(d);
}

Blackboard* World::blackboard(AgentId id) {
    const u32 d = denseIndex(id);
    return d == kNoIndex ? nullptr : contextBlackboard(d);
}

Behavior* World::behavior(AgentId id) {
    const u32 d = denseIndex(id);
    return d == kNoIndex ? nullptr : m_cold[d].behavior.get();
}

Result<AgentSnapshot> World::snapshot(AgentId id) const {
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return notFound(id);
    }
    AgentSnapshot s;
    s.info = infoOf(d);
    if (m_cold[d].blackboard) {
        s.blackboard = m_cold[d].blackboard->snapshot();
    }
    s.behaviorKind = m_cold[d].behavior ? m_cold[d].behavior->kind() : Name{};
    return s;
}

bool World::hasCapability(AgentId id, Name capability) const {
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return false;
    }
    const auto& caps = m_cold[d].capabilities;
    return std::binary_search(caps.begin(), caps.end(), capability);
}

std::vector<AgentId> World::agents() const {
    std::vector<AgentId> out;
    out.reserve(m_hot.size());
    for (const Hot& h : m_hot) {
        if (!h.pendingDestroy) {
            out.push_back(h.id);
        }
    }
    return out;
}

void World::forEachAgent(const std::function<void(AgentId, const AgentInfo&)>& fn) const {
    for (u32 d = 0; d < m_hot.size(); ++d) {
        if (!m_hot[d].pendingDestroy) {
            fn(m_hot[d].id, infoOf(d));
        }
    }
}

// ---- 이벤트 -------------------------------------------------------------------------------------------------------

VoidResult World::sendEvent(AgentId id, Event event) {
    if (m_ticking) {
        return duringTick();
    }
    const u32 d = denseIndex(id);
    if (d == kNoIndex) {
        return notFound(id);
    }
    if (m_cold[d].inbox.size() >= m_cold[d].inboxCapacity) {
        deliver(d, event); // 계수 · 추적
        return makeError(ErrorCode::RateLimited, "agent inbox full", nameString(event.type));
    }
    event.target = id.toU64();
    event.time = m_now;
    deliver(d, event);
    return {};
}

usize World::broadcast(const Event& event, GroupId group) {
    if (m_ticking) {
        return 0;
    }
    const u32 slot = group.valid() ? groupSlot(group) : kNoIndex;
    if (group.valid() && slot == kNoIndex) {
        return 0;
    }
    usize n = 0;
    for (u32 d = 0; d < m_hot.size(); ++d) {
        if (m_hot[d].pendingDestroy || (slot != kNoIndex && m_hot[d].group != slot)) {
            continue;
        }
        const usize before = m_cold[d].inbox.size();
        deliver(d, event);
        n += m_cold[d].inbox.size() > before ? 1u : 0u;
    }
    return n;
}

VoidResult World::agentCommand(const CommandBuffer::AgentCommand& c) {
    const AgentId id = AgentId::fromU64(c.agent);
    switch (c.op) {
    case CommandBuffer::AgentOp::Destroy: return destroyAgent(id);
    case CommandBuffer::AgentOp::Suspend: return suspend(id);
    case CommandBuffer::AgentOp::Resume: return resume(id);
    case CommandBuffer::AgentOp::Cancel: return cancel(id);
    }
    return makeError(ErrorCode::InvalidArgument, "unknown agent command");
}

u64 World::stateHash() const {
    axiontela::Fnv1a64 h;
    h.i64le(m_now.count()).u64le(m_frame).u64le(m_hot.size());
    m_global->hash(h);
    for (const Group& g : m_groups) {
        h.byte(g.alive ? 1 : 0);
        if (g.alive) {
            g.blackboard->hash(h);
        }
    }
    for (u32 d = 0; d < m_hot.size(); ++d) {
        const Hot& x = m_hot[d];
        const Cold& c = m_cold[d];
        if (x.pendingDestroy) {
            continue;
        }
        h.u64le(x.id.toU64()).byte(static_cast<u8>(x.state)).byte(x.enabled ? 1 : 0).i64le(x.priority);
        h.i64le(x.nextUpdate.count()).u64le(c.tickCount).byte(static_cast<u8>(c.lastStatus)).u64le(c.rng.counter());
        if (c.blackboard) {
            c.blackboard->hash(h);
        }
        if (c.behavior) {
            c.behavior->hash(h);
        }
    }
    return h.value();
}

std::string World::debugSnapshotJson() const {
    std::string out = "{\"frame\":" + std::to_string(m_frame) + ",\"time_ns\":" + std::to_string(m_now.count()) +
                      ",\"agentCount\":" + std::to_string(agentCount()) + ",\"agents\":[";
    bool first = true;
    for (u32 d = 0; d < m_hot.size(); ++d) {
        if (m_hot[d].pendingDestroy) {
            continue;
        }
        if (!first) {
            out += ',';
        }
        first = false;
        const Hot& h = m_hot[d];
        const Cold& c = m_cold[d];
        out += "{\"id\":" + std::to_string(h.id.toU64()) + ",\"type\":\"" + nameString(c.type) + "\",\"state\":\"" +
               agentStateName(h.state) + "\",\"status\":\"" + statusName(c.lastStatus) + "\",\"priority\":" +
               std::to_string(h.priority) + ",\"ticks\":" + std::to_string(c.tickCount) + ",\"steps\":" +
               std::to_string(c.lastSteps) + ",\"sleeping\":" + (h.sleeping ? "true" : "false") + "}";
    }
    out += "]}";
    return out;
}

} // namespace cognoryta
