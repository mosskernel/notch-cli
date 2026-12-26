#ifndef NOTCH_PROJECT_PRINTER_H_
#define NOTCH_PROJECT_PRINTER_H_

// Internal to notch_core: the `notch project` report, and the Target lines it
// shares with the `notch workspace` report.

#include <ostream>
#include <string_view>

#include "notch/project.h"

namespace notch {

// Writes the `notch project` report for project to out, in the spec's format.
void printProject(const Project &project, std::ostream &out);

// Writes one line to out for each of project's Targets, in name order: indent,
// then the name. When the Target has a description, the name is padded to the
// longest Target name in project, and two spaces and the description follow. No
// line ends in a space. Writes nothing when project has no Targets.
void printTargetLines(const Project &project, std::string_view indent, std::ostream &out);

}  // namespace notch

#endif  // NOTCH_PROJECT_PRINTER_H_
