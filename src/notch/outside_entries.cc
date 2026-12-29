#include "notch/outside_entries.h"

#include <span>
#include <vector>

#include "notch/project.h"
#include "notch/qualified_name.h"

namespace notch {

std::vector<Diagnostic> findOutsideEntries(std::span<const Project> /*projects*/, std::span<const QualifiedName> /*targets*/) {
    return {};
}

}  // namespace notch
