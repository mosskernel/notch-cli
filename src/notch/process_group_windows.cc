#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "notch/process.h"

namespace notch {

struct ProcessGroup::Impl {};

ProcessGroup::ProcessGroup(std::chrono::milliseconds /*grace_period*/) {
    throw StepStartError("not built yet");
}

ProcessGroup::~ProcessGroup() = default;

ProcessGroup::StepId ProcessGroup::start(const Shell & /*shell*/, std::string_view /*step*/, const std::filesystem::path & /*cwd*/,
                                         const std::map<std::string, std::string> & /*env*/) {
    throw StepStartError("not built yet");
}

std::optional<ProcessGroup::Event> ProcessGroup::next() {
    return std::nullopt;
}

void ProcessGroup::askToStop(StopRequest /*request*/) {
}

void ProcessGroup::killAll() {
}

void ProcessGroup::endNotch() {
    std::abort();
}

}  // namespace notch
