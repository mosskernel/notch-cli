#include "notch/project.h"

#include <algorithm>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace notch {
namespace {

// Sorts diagnostics by position and returns the first one formatted. Throws
// std::invalid_argument when diagnostics is empty.
std::string sortAndFormatFirst(std::vector<Diagnostic> &diagnostics) {
    if (diagnostics.empty()) throw std::invalid_argument("ProjectError needs at least one diagnostic");

    sortByPosition(diagnostics);

    return formatDiagnostic(diagnostics.front());
}

}  // namespace

void sortByPosition(std::vector<Diagnostic> &diagnostics) {
    std::stable_sort(diagnostics.begin(), diagnostics.end(), [](const Diagnostic &a, const Diagnostic &b) {
        if (a.line != b.line) return a.line < b.line;

        return a.column < b.column;
    });
}

// The base is initialized before diagnostics_, so the parameter is sorted
// before it is moved.
ProjectError::ProjectError(std::vector<Diagnostic> diagnostics)
    : std::runtime_error(sortAndFormatFirst(diagnostics)), diagnostics_(std::move(diagnostics)) {
}

const std::vector<Diagnostic> &ProjectError::diagnostics() const {
    return diagnostics_;
}

std::string formatDiagnostic(const Diagnostic &diagnostic) {
    if (diagnostic.file.empty()) return "notch: " + diagnostic.message;
    if (diagnostic.line == 0) return diagnostic.file.string() + ": " + diagnostic.message;

    return diagnostic.file.string() + ":" + std::to_string(diagnostic.line) + ":" + std::to_string(diagnostic.column) + ": " + diagnostic.message;
}

const Project *projectNamed(std::span<const Project> projects, std::string_view name) {
    const auto found = std::ranges::find(projects, name, &Project::name);
    if (found == projects.end()) return nullptr;

    return &*found;
}

std::string_view namedProject(const PathEntry &input) {
    if (!input.text.starts_with('@')) return {};

    return std::string_view(input.text).substr(1);
}

}  // namespace notch
