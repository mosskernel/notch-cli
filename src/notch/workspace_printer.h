#ifndef NOTCH_WORKSPACE_PRINTER_H_
#define NOTCH_WORKSPACE_PRINTER_H_

// Internal to notch_core: the `notch workspace` report.

#include <ostream>

#include "notch/workspace.h"

namespace notch {

// Writes the `notch workspace` report for workspace to out:
//
//     root: /home/me/work
//     file: /home/me/work/notch-workspace.toml
//
//     projects:
//       app   1.4.0   app  (bundles core 0.12.1)
//         build     Build the app
//         generate
//       core  0.12.1  libs/core
//         build
//
// Each Member has a line, in Member order: two spaces, its name, its Version
// and its folder, two spaces apart. The name and the Version are padded to the
// longest among the Members. The folder is relative to the Workspace root, with
// '/' on every platform, and "." for the root itself. When it is marked as main
// or has relationships, two spaces and "(main; bundles types 1.2.0; uses api 1, auth 3)"
// come after the folder, with the lists of relationshipList; any of main, bundles
// and uses that doesn't apply is left out. Its Targets follow, as
// printTargetLines writes them with an indent of four spaces, so Target names
// are padded per Project; a Project without Targets has none. Without Members,
// the header is "projects: none" and nothing follows. root and file are written
// as in the `notch project` report. No line ends in a space.
void printWorkspace(const Workspace &workspace, std::ostream &out);

}  // namespace notch

#endif  // NOTCH_WORKSPACE_PRINTER_H_
