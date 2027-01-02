#ifndef NOTCH_PROJECT_PRINTER_H_
#define NOTCH_PROJECT_PRINTER_H_

// Internal to notch_core: the `notch project` report, and the Target lines and
// the lists of relationships it shares with the `notch workspace` report.

#include <ostream>
#include <span>
#include <string>
#include <string_view>

#include "notch/project.h"

namespace notch {

// Writes the `notch project` report for project to out, in the spec's format. The
// line `main: true` comes after `version` and `tag` (when set) and before the
// description, only when project.is_main is true. The lines `bundles: types 1.2.0`
// and `uses: api 1, auth 3` come after the description, or where it would be, each
// only when project has such relationships.
void printProject(const Project &project, std::ostream &out);

// Writes one line to out for each of project's Targets, in name order: indent,
// then the name. When the Target has a description, the name is padded to the
// longest Target name in project, and two spaces and the description follow. No
// line ends in a space. Writes nothing when project has no Targets.
void printTargetLines(const Project &project, std::string_view indent, std::ostream &out);

// Returns relationships as both reports print them, in the order given: each name
// and its Version, separated by commas, such as "api 1, auth 3". Empty when there
// are none.
std::string relationshipList(std::span<const Relationship> relationships);

}  // namespace notch

#endif  // NOTCH_PROJECT_PRINTER_H_
