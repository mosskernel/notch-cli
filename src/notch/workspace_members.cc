#include "notch/workspace_members.h"

#include <filesystem>
#include <optional>
#include <string_view>
#include <system_error>

#include "notch/project.h"
#include "notch/project_rules.h"

namespace notch {

// Stub: handles only a plain path that holds a notch.toml. Any other entry
// gives no folders and no problem.
MemberFolders memberFolders(const std::filesystem::path &root, std::string_view entry) {
    if (entry.empty() || entry.find('*') != std::string_view::npos) return {};

    const std::optional<std::filesystem::path> folder = normalizeCwd(entry);
    if (!folder) return {};

    std::error_code error;
    if (!std::filesystem::is_regular_file(root / *folder / kProjectFileName, error)) return {};

    return MemberFolders{{*folder}, ""};
}

}  // namespace notch
