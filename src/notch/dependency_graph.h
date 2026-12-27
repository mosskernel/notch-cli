#ifndef NOTCH_DEPENDENCY_GRAPH_H_
#define NOTCH_DEPENDENCY_GRAPH_H_

// Internal to notch_core: cycle detection over any named nodes: Targets and
// their Dependencies, or Projects and the Projects they bundle.

#include <map>
#include <string>
#include <vector>

namespace notch {

// graph maps each name to the names it leads to, in the order to follow them:
// a Target to the Targets it depends on, in file order, or a Project to the
// Projects it bundles, sorted by name as in Project::bundles. The function
// treats both the same, so it finds bundle cycles as it finds Dependency
// cycles; one graph holds only one of the two kinds.
//
// Callers pass only edges that lead to a name that is a key of graph, and no
// self-edges. Returns at most one cycle per name t: the one that starts and
// ends at t and passes only through names alphabetically after t, found by
// following edges in the given order and stopping at the first edge back to
// t, e.g. {"a", "b", "a"}. A name with no such cycle gets none, so a cycle is
// reported once, at its alphabetically first name. Cycles are sorted by that
// first name.
std::vector<std::vector<std::string>> findDependencyCycles(
        const std::map<std::string, std::vector<std::string>> &graph);

}  // namespace notch

#endif  // NOTCH_DEPENDENCY_GRAPH_H_
