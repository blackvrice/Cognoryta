#pragma once
// Navoryta 선택적 연동 어댑터 (integrations/navoryta/NavorytaAdapter.hpp).
//
// Cognoryta 핵심 라이브러리(include/ · src/) 는 Navoryta 에 의존하지 않는다.
// 이 헤더는 사용자가 Navoryta (또는 모의 Navigation 서비스) 를 Cognoryta Action/Event 로 연결할 때
// 선택적으로 포함한다.
//
// 지원 시나리오:
//   - 비동기 경로 요청 (requestPath)
//   - 경로 계산 대기 (Pending)
//   - 이동 완료 이벤트 (NavArrived)
//   - 경로 실패 이벤트 (NavPathFailed)
//   - 이동 취소 (cancel)
//   - 목적지 변경 및 경로 재탐색 (목적지 Blackboard 키 변경 감지 시 자동 재요청)

#include <atomic>
#include <memory>

#include <cognoryta/action/Action.hpp>
#include <cognoryta/blackboard/Blackboard.hpp>
#include <cognoryta/core/Name.hpp>
#include <cognoryta/core/Types.hpp>

namespace cognoryta::integration::navoryta {

enum class NavQueryStatus : u8 {
    Pending = 0, // 경로 계산 중 또는 이동 중
    Arrived,     // 목적지 도착 완료
    Failed,      // 경로 탐색 실패 / 도달 불가
    Cancelled,   // 취소됨
};

struct NavRequestHandle {
    u64 id = 0;
    [[nodiscard]] bool valid() const noexcept { return id != 0; }
};

// 외부 경로 탐색 엔진(Navoryta 또는 시뮬레이터/Mock) 추상 인터페이스
class INavigationService {
public:
    virtual ~INavigationService() = default;
    virtual NavRequestHandle requestPath(u64 agentId, const Vector3& from, const Vector3& destination) = 0;
    virtual NavQueryStatus pollStatus(NavRequestHandle handle) = 0;
    virtual void cancelRequest(NavRequestHandle handle) = 0;
};

// Cognoryta Action 으로 동작하는 Navoryta 이동 행동.
// Blackboard 키:
//   - positionKey (기본 "position"): 현재 위치 (Vector3)
//   - destinationKey (기본 "destination"): 목표 위치 (Vector3)
// 완료 시 "NavArrived", 실패 시 "NavPathFailed" 이벤트를 CommandBuffer 로 발행한다.
class NavorytaMoveAction final : public Action {
public:
    NavorytaMoveAction(std::shared_ptr<INavigationService> nav, Name positionKey = Name("position"),
                       Name destinationKey = Name("destination"))
        : m_nav(std::move(nav)), m_posKey(positionKey), m_destKey(destinationKey) {}

    ActionStatus start(TickContext& ctx) override {
        if (!m_nav || ctx.blackboard == nullptr) {
            return ActionStatus::Failed;
        }
        auto dest = ctx.blackboard->get(Key<Vector3>(m_destKey));
        if (!dest) {
            return ActionStatus::Failed;
        }
        const Vector3 from = ctx.blackboard->getOr(Key<Vector3>(m_posKey), Vector3{});
        m_lastDestination = *dest;
        m_handle = m_nav->requestPath(ctx.agent, from, *dest);
        if (!m_handle.valid()) {
            emitNavEvent(ctx, Name("NavPathFailed"));
            return ActionStatus::Failed;
        }
        return pollAndUpdate(ctx);
    }

    ActionStatus update(TickContext& ctx) override {
        if (!m_nav || !m_handle.valid()) {
            return ActionStatus::Failed;
        }
        // 목적지 변경 감지 → 기존 요청 취소 후 경로 재탐색
        if (ctx.blackboard != nullptr) {
            auto dest = ctx.blackboard->get(Key<Vector3>(m_destKey));
            if (dest && !(*dest == m_lastDestination)) {
                m_nav->cancelRequest(m_handle);
                const Vector3 from = ctx.blackboard->getOr(Key<Vector3>(m_posKey), Vector3{});
                m_lastDestination = *dest;
                m_handle = m_nav->requestPath(ctx.agent, from, *dest);
                if (!m_handle.valid()) {
                    emitNavEvent(ctx, Name("NavPathFailed"));
                    return ActionStatus::Failed;
                }
            }
        }
        return pollAndUpdate(ctx);
    }

    void cancel(TickContext&) override {
        if (m_nav && m_handle.valid()) {
            m_nav->cancelRequest(m_handle);
            m_handle = {};
        }
    }

    void cleanup(TickContext&) override { m_handle = {}; }

private:
    void emitNavEvent(TickContext& ctx, Name type) const {
        if (ctx.commands != nullptr) {
            Event e;
            e.type = type;
            e.target = ctx.agent;
            e.source = ctx.agent;
            ctx.commands->postEvent(std::move(e));
        }
    }

    ActionStatus pollAndUpdate(TickContext& ctx) {
        switch (m_nav->pollStatus(m_handle)) {
        case NavQueryStatus::Pending: return ActionStatus::Running;
        case NavQueryStatus::Arrived:
            if (ctx.blackboard != nullptr) {
                (void)ctx.blackboard->set(m_posKey, Value(m_lastDestination));
            }
            emitNavEvent(ctx, Name("NavArrived"));
            m_handle = {};
            return ActionStatus::Succeeded;
        case NavQueryStatus::Failed:
            emitNavEvent(ctx, Name("NavPathFailed"));
            m_handle = {};
            return ActionStatus::Failed;
        case NavQueryStatus::Cancelled:
            m_handle = {};
            return ActionStatus::Cancelled;
        }
        return ActionStatus::Failed;
    }

    std::shared_ptr<INavigationService> m_nav;
    Name m_posKey;
    Name m_destKey;
    NavRequestHandle m_handle{};
    Vector3 m_lastDestination{};
};

[[nodiscard]] inline ActionDefinition makeNavorytaMoveAction(Name actionId, std::shared_ptr<INavigationService> nav,
                                                             Name positionKey = Name("position"),
                                                             Name destinationKey = Name("destination")) {
    ActionDefinition d;
    d.id = actionId;
    d.factory = [nav = std::move(nav), positionKey, destinationKey]() -> std::unique_ptr<Action> {
        return std::make_unique<NavorytaMoveAction>(nav, positionKey, destinationKey);
    };
    return d;
}

} // namespace cognoryta::integration::navoryta
