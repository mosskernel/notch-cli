#include "notch/qualified_name.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "notch/project_rules.h"

namespace notch {

std::optional<QualifiedName> parseQualifiedName(std::string_view text) {
    const std::size_t slash = text.find('/');
    if (slash == std::string_view::npos) return std::nullopt;

    // A second '/' ends up in target, where it isn't valid.
    const std::string_view project = text.substr(0, slash);
    const std::string_view target = text.substr(slash + 1);
    if (!isValidProjectName(project) || !isValidTargetName(target)) return std::nullopt;

    return QualifiedName{std::string(project), std::string(target)};
}

std::string formatQualifiedName(const QualifiedName &name) {
    return name.project + "/" + name.target;
}

}  // namespace notch
