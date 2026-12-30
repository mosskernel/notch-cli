#ifndef NOTCH_DEPENDENCY_GRAPH_H_
#define NOTCH_DEPENDENCY_GRAPH_H_

// Internal to notch_core: cycle detection over any named nodes: Targets and what
// their depends_on and parallel list, Projects and the Projects they bundle, or Projects
// and the Projects whose Shared Inputs they include.
// Also finds the entries of a Parallel Target that can't run at the same time.

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace notch {

// graph maps each name to the names it leads to, in the order to follow them:
// a Target to the Targets in its depends_on and then those in its parallel, both
// in file order; a Project to the Projects it bundles, sorted by name as in
// Project::bundles; or a Project to the Projects that its inputs name, in file order.
// The function treats all the same, so it finds cycles of Projects as it finds
// cycles of Targets; one graph holds only one of the three kinds.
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

// What one Target leads to, by name: plain within a Project, qualified in a
// Workspace. Both lists are in file order.
struct TargetEdges {
    std::vector<std::string> depends_on;
    std::vector<std::string> parallel;
    bool is_service = false;  // the Target has a ready check, so what depends on it doesn't wait until it ends
};

// An entry of a Parallel Target's list that has to finish before the list starts.
struct BlockedEntry {
    std::size_t entry;                     // index in the list
    std::optional<std::size_t> dependent;  // the first other entry that depends on it, or
                                           // std::nullopt when the Parallel Target does
};

// Finds the entries in the parallel list of parallel_target that can't start
// together with the rest, because parallel_target or another entry depends on
// them, directly or through other Targets. graph maps the name of every Target to
// what it leads to, and must have parallel_target as a key.
//
// What a Target depends on is found by following its own depends_on, and from
// there both depends_on and parallel, since a Parallel Target only finishes when
// what it lists does. So the parallel list of parallel_target, or of an entry,
// doesn't count by itself. The search never goes through parallel_target again: a
// way back to it is a cycle, which findDependencyCycles reports.
//
// An entry whose edges have is_service is never blocked, since what depends on a Service
// only waits until it is ready, and it can become that while the list runs. The edges of
// a Service are followed like any other, so an entry that isn't a Service but that a
// Service depends on is still blocked.
//
// Returns the blocked entries in list order, at most one per entry. When both
// parallel_target and another entry depend on an entry, parallel_target is given;
// of several other entries, the first in the list. An entry is never blocked by
// itself, nor by another entry with the same name.
//
// Unlike findDependencyCycles, it takes a graph that still has problems: names that
// aren't keys are ignored, but do count in the indexes; an entry that is
// parallel_target itself is ignored too; and graph may hold cycles.
std::vector<BlockedEntry> findBlockedEntries(const std::map<std::string, TargetEdges> &graph,
                                             const std::string &parallel_target);

}  // namespace notch

#endif  // NOTCH_DEPENDENCY_GRAPH_H_
