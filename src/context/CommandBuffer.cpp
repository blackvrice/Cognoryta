#include <cognoryta/blackboard/Blackboard.hpp>
#include <cognoryta/context/Context.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

usize applyCommands(const CommandBuffer& buffer, EventBus* events,
                    const std::function<void(const CommandBuffer::AgentCommand&)>& agentHandler,
                    std::vector<Error>* errors) {
    usize applied = 0;
    for (const CommandBuffer::Command& cmd : buffer.commands()) {
        if (auto* s = std::get_if<CommandBuffer::SetValue>(&cmd)) {
            if (s->target == nullptr) {
                continue;
            }
            if (auto r = s->target->set(s->key, s->value); !r) {
                if (errors != nullptr) {
                    errors->push_back(r.error());
                }
                continue;
            }
        } else if (auto* rm = std::get_if<CommandBuffer::RemoveValue>(&cmd)) {
            if (rm->target == nullptr) {
                continue;
            }
            rm->target->remove(rm->key);
        } else if (auto* p = std::get_if<CommandBuffer::PostEvent>(&cmd)) {
            if (events == nullptr) {
                continue;
            }
            if (auto r = events->enqueue(p->event, p->delay); !r) {
                if (errors != nullptr) {
                    errors->push_back(r.error());
                }
                continue;
            }
        } else if (auto* a = std::get_if<CommandBuffer::AgentCommand>(&cmd)) {
            if (!agentHandler) {
                continue;
            }
            agentHandler(*a);
        } else if (auto* c = std::get_if<CommandBuffer::Custom>(&cmd)) {
            if (c->fn) {
                c->fn();
            }
        }
        ++applied;
    }
    return applied;
}

} // namespace cognoryta
