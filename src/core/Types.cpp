#include <cognoryta/core/Types.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

const char* statusName(Status s) noexcept {
    switch (s) {
    case Status::Idle: return "Idle";
    case Status::Running: return "Running";
    case Status::Success: return "Success";
    case Status::Failure: return "Failure";
    case Status::Suspended: return "Suspended";
    case Status::Aborted: return "Aborted";
    }
    return "?";
}

} // namespace cognoryta
