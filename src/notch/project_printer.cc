#include "notch/project_printer.h"

#include <algorithm>
#include <cstddef>
#include <ostream>
#include <span>
#include <string>
#include <string_view>

#include "notch/project.h"

namespace notch {
namespace {

std::size_t longestTargetName(const Project &project) {
    std::size_t longest = 0;
    for (const auto &[name, target] : project.targets) {
        longest = std::max(longest, name.size());
    }

    return longest;
}

void printTargets(const Project &project, std::ostream &out) {
    if (project.targets.empty()) {
        out << "targets: none\n";
        return;
    }

    out << "targets:\n";
    printTargetLines(project, "  ", out);
}

}  // namespace

void printProject(const Project &project, std::ostream &out) {
    out << "name: " << project.name << '\n';
    out << "version: " << project.version << '\n';
    if (project.sets_tag_pattern) {
        out << "tag: " << project.tag_pattern << '\n';
    }
    if (project.is_main) {
        out << "main: true\n";
    }
    if (!project.description.empty()) {
        out << "description: " << project.description << '\n';
    }
    if (!project.bundles.empty()) {
        out << "bundles: " << relationshipList(project.bundles) << '\n';
    }
    if (!project.uses.empty()) {
        out << "uses: " << relationshipList(project.uses) << '\n';
    }
    out << "root: " << project.root.string() << '\n';
    out << "file: " << project.file.string() << '\n';

    out << '\n';
    printTargets(project, out);
}

void printTargetLines(const Project &project, std::string_view indent, std::ostream &out) {
    const std::size_t width = longestTargetName(project);

    for (const auto &[name, target] : project.targets) {
        out << indent << name;
        if (!target.description.empty()) {
            out << std::string(width - name.size(), ' ') << "  " << target.description;
        }
        out << '\n';
    }
}

std::string relationshipList(std::span<const Relationship> relationships) {
    std::string list;
    for (const Relationship &relationship : relationships) {
        if (!list.empty()) {
            list += ", ";
        }
        list += relationship.project + ' ' + relationship.version;
    }

    return list;
}

}  // namespace notch
