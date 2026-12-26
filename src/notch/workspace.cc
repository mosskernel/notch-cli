#include "notch/workspace.h"

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "notch/project.h"

namespace notch {
namespace {

// Returns the first diagnostic formatted. Throws std::invalid_argument when
// diagnostics is empty.
std::string formatFirst(const std::vector<Diagnostic> &diagnostics) {
    if (diagnostics.empty()) throw std::invalid_argument("WorkspaceError needs at least one diagnostic");

    return formatDiagnostic(diagnostics.front());
}

}  // namespace

// The base is initialized before diagnostics_, so the parameter is read before
// it is moved.
WorkspaceError::WorkspaceError(std::vector<Diagnostic> diagnostics)
    : std::runtime_error(formatFirst(diagnostics)), diagnostics_(std::move(diagnostics)) {
}

const std::vector<Diagnostic> &WorkspaceError::diagnostics() const {
    return diagnostics_;
}

}  // namespace notch
