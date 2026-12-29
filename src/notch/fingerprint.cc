#include "notch/fingerprint.h"

#include <filesystem>
#include <span>
#include <string>

#include "notch/process.h"
#include "notch/project.h"

namespace notch {

FingerprintResult fingerprintOf(const std::filesystem::path & /*root*/, const Target & /*target*/, std::span<const std::string> /*args*/,
                                ShellKind /*shell*/, std::span<const DependencyFingerprint> /*dependencies*/) {
    return {};
}

}  // namespace notch
