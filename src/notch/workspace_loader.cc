// notch/workspace.h is this file's own header. clang-format would move it
// into the project group, since its name differs from this file's.
// clang-format off
#include "notch/workspace.h"
// clang-format on

#include <filesystem>

namespace notch {

// Stub: reads nothing, and returns a Workspace without Projects.
Workspace loadWorkspace(const std::filesystem::path &file) {
    Workspace workspace;
    workspace.file = std::filesystem::absolute(file).lexically_normal();
    workspace.root = workspace.file.parent_path();

    return workspace;
}

}  // namespace notch
