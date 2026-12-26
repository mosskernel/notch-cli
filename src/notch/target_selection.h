#ifndef NOTCH_TARGET_SELECTION_H_
#define NOTCH_TARGET_SELECTION_H_

// Internal to notch_core: finds the Targets that the names on the command line
// of `notch run` stand for.

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "notch/project.h"
#include "notch/qualified_name.h"

namespace notch {

// The Targets that the names of one `notch run` select.
struct Selection {
    // The Targets to pass to runOrder, in the order given. A Target selected
    // more than once is in it as often; runOrder runs it once. When problems
    // isn't empty, this holds only the Targets that were found, and nothing
    // should run.
    std::vector<QualifiedName> targets;

    // One message for each name that selects nothing, without the "notch: "
    // prefix, each message once, in the order of the names. Empty when every
    // name selects a Target.
    std::vector<std::string> problems;
};

// Selects the Targets for `notch run <name>...`, without --all.
//
// names are the Target names as typed, plain or qualified. A name that holds a
// '/' is qualified; any other is plain, and means the Target with that name in
// the Project called current. projects are the Projects that can be selected
// from, with unique names. current may be empty when every name is qualified; a
// plain name is an unknown Target when projects has no Project called current.
//
// The problems, of which a name gets at most one:
// - "unknown target '<name>'", with the name as typed, for a plain name that
//   current lacks, a qualified name that parseQualifiedName rejects, or one whose
//   Project exists but lacks the Target
// - "unknown project '<project>'" for a well-formed qualified name whose
//   Project isn't in projects
Selection selectTargets(std::span<const std::string_view> names, std::string_view current, std::span<const Project> projects);

// Selects the Targets for `notch run --all <name>...`.
//
// names are plain Target names; the caller has rejected any with a '/'.
// projects are all of the Workspace's, in Member order, with unique names. For
// each name, in the order given, selects the Target with that name in every
// Project that has it, in the order of projects. Projects without it are
// skipped silently. A name that no Project has gives the problem "no project in
// the workspace has target '<name>'".
Selection selectFromAll(std::span<const std::string_view> names, std::span<const Project> projects);

}  // namespace notch

#endif  // NOTCH_TARGET_SELECTION_H_
