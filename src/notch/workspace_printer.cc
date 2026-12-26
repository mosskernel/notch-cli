#include "notch/workspace_printer.h"

#include <algorithm>
#include <cstddef>
#include <ostream>
#include <string>

#include "notch/project.h"
#include "notch/project_printer.h"
#include "notch/workspace.h"

namespace notch {
namespace {

std::string padded(const std::string &text, std::size_t width) {
    return text + std::string(width - text.size(), ' ');
}

void printProjects(const Workspace &workspace, std::ostream &out) {
    if (workspace.projects.empty()) {
        out << "projects: none\n";
        return;
    }

    std::size_t name_width = 0;
    std::size_t version_width = 0;
    for (const Project &project : workspace.projects) {
        name_width = std::max(name_width, project.name.size());
        version_width = std::max(version_width, project.version.size());
    }

    out << "projects:\n";
    for (const Project &project : workspace.projects) {
        // Gives "." for the Workspace root itself.
        const std::string folder = project.root.lexically_relative(workspace.root).generic_string();

        out << "  " << padded(project.name, name_width) << "  " << padded(project.version, version_width) << "  " << folder << '\n';
        printTargetLines(project, "    ", out);
    }
}

}  // namespace

void printWorkspace(const Workspace &workspace, std::ostream &out) {
    out << "root: " << workspace.root.string() << '\n';
    out << "file: " << workspace.file.string() << '\n';

    out << '\n';
    printProjects(workspace, out);
}

}  // namespace notch
