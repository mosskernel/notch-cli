#ifndef NOTCH_QUALIFIED_NAME_H_
#define NOTCH_QUALIFIED_NAME_H_

#include <compare>
#include <optional>
#include <string>
#include <string_view>

namespace notch {

// Identifies a Target in a set of Projects, by its Project's name and its own.
// Written as text it is a qualified name, "<project>/<target>".
struct QualifiedName {
    std::string project;  // the Project's name, not its folder
    std::string target;

    // Orders by project, then target. This is not the order of the formatted
    // text: "a/x" comes before "a-b/x" here, and after it as text, because
    // '-' sorts before '/'.
    auto operator<=>(const QualifiedName &) const = default;
};

// Splits text at its one '/' into a Project name and a Target name. Returns
// std::nullopt unless there is exactly one '/', the part before it is a valid
// Project name and the part after it a valid Target name (project_rules.h).
// So a plain name, "/build", "core/", "a/b/c" and "core/Build" all give
// std::nullopt. Doesn't check that the Project or the Target exists.
std::optional<QualifiedName> parseQualifiedName(std::string_view text);

// Returns "<project>/<target>". Checks nothing: for valid names,
// parseQualifiedName gives name back.
std::string formatQualifiedName(const QualifiedName &name);

}  // namespace notch

#endif  // NOTCH_QUALIFIED_NAME_H_
