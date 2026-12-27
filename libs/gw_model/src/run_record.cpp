// gw/model/run_record.hpp — name tables.
#include "gw/model/run_record.hpp"

namespace gw {

std::string_view run_state_name(RunRecord::State s) noexcept {
    switch (s) {
        case RunRecord::State::Pending: return "pending";
        case RunRecord::State::Running: return "running";
        case RunRecord::State::Succeeded: return "succeeded";
        case RunRecord::State::Failed: return "failed";
        case RunRecord::State::Cancelled: return "cancelled";
        case RunRecord::State::Interrupted: return "interrupted";
    }
    return {};
}

std::string_view backend_name(RunRecord::Backend b) noexcept {
    switch (b) {
        case RunRecord::Backend::Native: return "native";
        case RunRecord::Backend::Gslib: return "gslib";
    }
    return {};
}

}  // namespace gw
