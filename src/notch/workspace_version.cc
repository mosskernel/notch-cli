#include <ostream>
#include <span>
#include <string_view>

#include "notch/cli.h"
#include "notch/project.h"
#include "notch/version_command.h"
#include "notch/workspace.h"

namespace notch {

int runWorkspaceVersion(const Workspace & /*workspace*/, std::span<const Project *const> /*chosen*/,
                        const VersionOptions & /*options*/, std::string_view /*date*/, const FileWriter & /*write_file*/,
                        std::ostream & /*out*/, std::ostream & /*err*/) {
    return kExitNothingToRelease;
}

}  // namespace notch
