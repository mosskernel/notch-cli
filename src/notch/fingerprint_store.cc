// notch/fingerprint.h is this file's own header. clang-format would move it
// into the project group, since its name differs from this file's.
// clang-format off
#include "notch/fingerprint.h"
// clang-format on

#include <filesystem>
#include <optional>
#include <string_view>

#include "notch/project.h"

namespace notch {

bool isUpToDate(const std::filesystem::path & /*root*/, const Target & /*target*/, const Fingerprint & /*fingerprint*/) {
    return false;
}

std::optional<StoreProblem> storeFingerprint(const std::filesystem::path & /*root*/, std::string_view /*target_name*/, const Fingerprint & /*fingerprint*/) {
    return std::nullopt;
}

std::optional<StoreProblem> removeFingerprint(const std::filesystem::path & /*root*/, std::string_view /*target_name*/) {
    return std::nullopt;
}

}  // namespace notch
