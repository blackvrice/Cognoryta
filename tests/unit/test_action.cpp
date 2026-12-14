#include <doctest/doctest.h>

#include <cognoryta/action/Action.hpp>
#include <cognoryta/action/Behavior.hpp>
#include <cognoryta/blackboard/Blackboard.hpp>
#include <cognoryta/debug/Trace.hpp>

#include <atomic>
#include <stdexcept>
#include <thread>

using namespace cognoryta;
using namespace cognoryta::literals;

namespace {

struct Log {
    int starts = 0, updates = 0, cancels = 0, cleanups = 0, compensations = 0, suspends = 0, resumes = 0;
};

// n 번 update 뒤 result
class Scripted final : public Action {
public:
    Scripted(Log* log, int runFor, ActionStatus result) : m_log(log), m_left(runFor), m_result(result) {}
    ActionStatus start(TickContext&) override {
        ++m_log->starts;
        return m_left == 0 ? m_result : ActionStatus::Running;
    }
    ActionStatus update(TickContext&) override {
        ++m_log->updates;
        return --m_left <= 0 ? m_result : ActionStatus::Running;
    }
    void cancel(TickContext&) override { ++m_log->cancels; }
    void cleanup(TickContext&) override { ++m_log->cleanups; }
    void compensate(TickContext&) override { ++m_log->compensations; }
    void onSuspend(TickContext&) override { ++m_log->suspends; }
    void onResume(TickContext&) override { ++m_log->resumes; }

private:
    Log* m_log;
    int m_left;
    ActionStatus m_result;
};

std::shared_ptr<const ActionDefinition> def(ActionDefinition d) {
    return std::make_shared<const ActionDefinition>(std::move(d));
}

} // namespace

TEST_CASE("ActionRunner: full lifecycle and effects") {
    Log log;
    Blackboard bb;
    TraceBuffer trace(64);
    TickContext ctx;
    ctx.blackboard = &bb;
    ctx.trace = &trace;
    ActionRunner r(def(ActionDefinition::make<Scripted>("Work"_n, &log, 2, ActionStatus::Succeeded)
                           .withEffect("done"_n, Value(true))));
    CHECK(r.status() == ActionStatus::Ready);
    CHECK(r.tick(ctx) == ActionStatus::Running);
    CHECK(r.tick(ctx) == ActionStatus::Running);
    CHECK(r.tick(ctx) == ActionStatus::Succeeded);
    CHECK(r.tick(ctx) == ActionStatus::Succeeded); // 끝난 뒤에는 그대로
    CHECK(log.starts == 1);
    CHECK(log.updates == 2);
    CHECK(log.cleanups == 1);
    CHECK(bb.getOr(Key<bool>("done"), false));
    CHECK(r.result().attempts == 1);
    const auto recs = trace.records();
    REQUIRE(recs.size() == 2);
    CHECK(recs[0].kind == TraceKind::ActionStart);
    CHECK(recs[1].kind == TraceKind::ActionEnd);
    r.reset();
    CHECK(r.status() == ActionStatus::Ready);
}

TEST_CASE("ActionRunner: precondition and validation failures") {
    TickContext ctx;
    Blackboard bb;
    ctx.blackboard = &bb;
    Log log;
    ActionRunner p(def(ActionDefinition::make<Scripted>("P"_n, &log, 0, ActionStatus::Succeeded)
                           .withPrecondition(Condition::isTrue("ready"_n))));
    CHECK(p.tick(ctx) == ActionStatus::Failed);
    CHECK(p.result().failure == ActionFailure::PreconditionFailed);
    CHECK(log.starts == 0);

    struct Invalid final : Action {
        VoidResult validate(TickContext&) override { return makeError(ErrorCode::InvalidArgument, "no"); }
        ActionStatus start(TickContext&) override { return ActionStatus::Succeeded; }
    };
    ActionRunner v(def(ActionDefinition::make<Invalid>("V"_n)));
    CHECK(v.tick(ctx) == ActionStatus::Failed);
    CHECK(v.result().failure == ActionFailure::ValidationFailed);

    ActionRunner none;
    CHECK(none.tick(ctx) == ActionStatus::Failed);
}

TEST_CASE("ActionRunner: retries, retry delay and compensation") {
    TickContext ctx;
    Log log;
    ActionRunner r(def(ActionDefinition::make<Scripted>("F"_n, &log, 0, ActionStatus::Failed).withRetries(2)));
    CHECK(r.tick(ctx) == ActionStatus::Failed); // 즉시 재시도 2번 후 실패
    CHECK(log.starts == 3);
    CHECK(r.result().attempts == 3);
    CHECK(r.result().failure == ActionFailure::ExecutionFailed);

    Log log2;
    ActionRunner d(def(ActionDefinition::make<Scripted>("D"_n, &log2, 0, ActionStatus::Failed)
                           .withRetries(1, 1s)
                           .withCompensation()));
    ctx.now = 0s;
    CHECK(d.tick(ctx) == ActionStatus::Running);
    ctx.now = 500ms;
    CHECK(d.tick(ctx) == ActionStatus::Running);
    CHECK(log2.starts == 1);
    ctx.now = 1s;
    CHECK(d.tick(ctx) == ActionStatus::Failed);
    CHECK(log2.starts == 2);
    CHECK(log2.compensations == 1);
}

TEST_CASE("ActionRunner: timeout cancels the action") {
    TickContext ctx;
    Log log;
    ActionRunner r(def(ActionDefinition::make<Scripted>("T"_n, &log, 100, ActionStatus::Succeeded).withTimeout(2s)));
    ctx.now = 0s;
    CHECK(r.tick(ctx) == ActionStatus::Running);
    ctx.now = 1s;
    CHECK(r.tick(ctx) == ActionStatus::Running);
    ctx.now = 2s;
    CHECK(r.tick(ctx) == ActionStatus::TimedOut);
    CHECK(log.cancels == 1);
    CHECK(log.cleanups == 1);
    CHECK(r.result().failure == ActionFailure::Timeout);
}

TEST_CASE("ActionRunner: cancel, suspend and resume") {
    TickContext ctx;
    Log log;
    ActionRunner r(def(ActionDefinition::make<Scripted>("C"_n, &log, 100, ActionStatus::Succeeded)));
    CHECK(r.tick(ctx) == ActionStatus::Running);
    r.suspend(ctx);
    CHECK(r.tick(ctx) == ActionStatus::Suspended);
    CHECK(log.updates == 0);
    r.resume(ctx);
    CHECK(r.tick(ctx) == ActionStatus::Running);
    r.cancel(ctx);
    CHECK(r.status() == ActionStatus::Cancelled);
    CHECK(log.cancels == 1);
    CHECK(log.cleanups == 1);
    CHECK(log.suspends == 1);
    CHECK(log.resumes == 1);
    r.cancel(ctx); // 두 번째는 아무 일 없음
    CHECK(log.cancels == 1);

    CancellationSource src;
    ExecutionBudget budget;
    budget.setCancellation(src.token());
    ctx.budget = &budget;
    Log log2;
    ActionRunner r2(def(ActionDefinition::make<Scripted>("C2"_n, &log2, 100, ActionStatus::Succeeded)));
    CHECK(r2.tick(ctx) == ActionStatus::Running);
    src.cancel();
    CHECK(r2.tick(ctx) == ActionStatus::Cancelled);
}

TEST_CASE("ActionRunner: exceptions become failures") {
    struct Throws final : Action {
        ActionStatus start(TickContext&) override { throw std::runtime_error("boom"); }
    };
    TickContext ctx;
    ActionRunner r(def(ActionDefinition::make<Throws>("X"_n)));
    CHECK(r.tick(ctx) == ActionStatus::Failed);
    CHECK(r.result().failure == ActionFailure::Exception);
}

TEST_CASE("ActionRunner: thread affinity is enforced") {
    TickContext ctx;
    ctx.callerThread = false;
    ActionRunner r(def(ActionDefinition::fromFunction("UI"_n, [](TickContext&) { return ActionStatus::Succeeded; })
                           .withAffinity(ThreadAffinity::CallerThread)));
    CHECK(r.tick(ctx) == ActionStatus::Failed);
    CHECK(r.result().failure == ActionFailure::ThreadAffinity);
    ctx.callerThread = true;
    r.reset();
    CHECK(r.tick(ctx) == ActionStatus::Succeeded);
}

TEST_CASE("Async action: runs on executor, completes and can be cancelled") {
    class ThreadExecutor final : public Executor {
    public:
        ~ThreadExecutor() override {
            for (auto& t : threads) {
                t.join();
            }
        }
        void submit(std::function<void()> job) override { threads.emplace_back(std::move(job)); }
        [[nodiscard]] u32 concurrency() const noexcept override { return 1; }
        std::vector<std::thread> threads;
    };
    std::atomic<bool> release{false};
    ThreadExecutor exec;
    TickContext ctx;
    ctx.executor = &exec;
    ActionRunner r(def(ActionDefinition::async("Compute"_n, [&](const CancellationToken&) {
        while (!release.load()) {
            std::this_thread::yield();
        }
        return true;
    })));
    CHECK(r.tick(ctx) == ActionStatus::Running);
    CHECK(r.tick(ctx) == ActionStatus::Running);
    release = true;
    ActionStatus s = ActionStatus::Running;
    for (int i = 0; i < 100000 && s == ActionStatus::Running; ++i) {
        s = r.tick(ctx);
        std::this_thread::yield();
    }
    CHECK(s == ActionStatus::Succeeded);

    ActionRunner c(def(ActionDefinition::async("Long"_n, [](const CancellationToken& t) {
        while (!t.cancelled()) {
            std::this_thread::yield();
        }
        return false;
    })));
    CHECK(c.tick(ctx) == ActionStatus::Running);
    c.cancel(ctx); // 작업은 토큰을 보고 끝난다 (Executor 소멸자가 join)
    CHECK(c.status() == ActionStatus::Cancelled);

    // Executor 가 없으면 그 자리에서
    TickContext inl;
    ActionRunner i(def(ActionDefinition::async("Inline"_n, [](const CancellationToken&) { return false; })));
    CHECK(i.tick(inl) == ActionStatus::Failed);
}

TEST_CASE("ActionRunner: reuseInstance avoids a factory call per start") {
    int created = 0;
    Log log;
    auto make = [&](bool reuse) {
        ActionDefinition d;
        d.id = "R"_n;
        d.factory = [&created, &log]() -> std::unique_ptr<Action> {
            ++created;
            return std::make_unique<Scripted>(&log, 0, ActionStatus::Succeeded);
        };
        d.reuseInstance = reuse;
        return def(std::move(d));
    };
    TickContext ctx;
    ActionRunner fresh(make(false));
    for (int i = 0; i < 3; ++i) {
        fresh.reset();
        CHECK(fresh.tick(ctx) == ActionStatus::Succeeded);
    }
    CHECK(created == 3);
    created = 0;
    ActionRunner reused(make(true));
    for (int i = 0; i < 3; ++i) {
        reused.reset();
        CHECK(reused.tick(ctx) == ActionStatus::Succeeded);
    }
    CHECK(created == 1);
    CHECK(log.cleanups == 6); // 수명 콜백은 실행마다 그대로
}

TEST_CASE("ActionRegistry: add, duplicate, replace, remove") {
    ActionRegistry reg;
    CHECK(reg.add(ActionDefinition::fromFunction("A"_n, [](TickContext&) { return ActionStatus::Succeeded; })));
    CHECK(reg.add(ActionDefinition::fromFunction("A"_n, [](TickContext&) { return ActionStatus::Succeeded; }))
              .error()
              .code == ErrorCode::AlreadyExists);
    CHECK(reg.add(ActionDefinition{}).error().code == ErrorCode::InvalidArgument);
    CHECK(reg.add(ActionDefinition::fromFunction("B"_n, nullptr)).error().code == ErrorCode::InvalidArgument);
    auto old = reg.find("A"_n);
    CHECK(reg.replace(ActionDefinition::fromFunction("A"_n, [](TickContext&) { return ActionStatus::Failed; })));
    CHECK(reg.find("A"_n) != old);
    CHECK(reg.remove("A"_n));
    CHECK(reg.find("A"_n) == nullptr);
    CHECK(reg.size() == 0);
}

TEST_CASE("FunctionBehavior: ticks until terminal") {
    int n = 0;
    auto b = makeFunctionBehavior("F"_n, [&](TickContext&) { return ++n < 3 ? Status::Running : Status::Success; });
    TickContext ctx;
    CHECK(b->tick(ctx) == Status::Running);
    CHECK(b->tick(ctx) == Status::Running);
    CHECK(b->tick(ctx) == Status::Success);
    CHECK(b->tick(ctx) == Status::Success);
    CHECK(n == 3);
    b->reset();
    CHECK(b->status() == Status::Idle);
}
