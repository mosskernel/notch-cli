#ifndef NOTCH_WORKSPACE_H_
#define NOTCH_WORKSPACE_H_

#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "notch/project.h"

namespace notch {

// The file name findWorkspaceFile looks for.
constexpr std::string_view kWorkspaceFileName = "notch-workspace.toml";

// A group of Projects, its Members, as declared in its Workspace file. In one
// that loadWorkspace returned, every entry of a Target's depends_on and parallel
// names an existing Target, and together they form no cycle, also across
// Projects. No entry of parallel names a Parallel Target, or a Target other than a
// Service that the Parallel Target or another entry of the list depends on, directly
// or through other Targets. Every entry of a Member's bundles and uses names another
// Member that isn't private, and no Members bundle each other, directly or through a
// chain. Members may use each other, and a private one may use others. Every Project
// that an entry of inputs names, in a Member or in one of its Targets, is a Member
// whose own inputs aren't empty, and the inputs of Members form no cycle.
struct Workspace {
    std::filesystem::path file;     // absolute, normalized path of the Workspace file
    std::filesystem::path root;     // file.parent_path()
    std::vector<Project> projects;  // the Members, in Member order, names unique; may be empty
};

// Thrown by loadWorkspace. what() is the first diagnostic's text, as
// formatDiagnostic writes it.
class WorkspaceError : public std::runtime_error {
public:
    // Keeps the given order, unlike ProjectError, because the diagnostics can
    // be about several files. Throws std::invalid_argument when diagnostics is
    // empty.
    explicit WorkspaceError(std::vector<Diagnostic> diagnostics);

    // Every problem found, in the order to print them. Never empty.
    const std::vector<Diagnostic> &diagnostics() const;

private:
    std::vector<Diagnostic> diagnostics_;
};

// Searches start, then each parent folder up to the filesystem root, for
// kWorkspaceFileName. The nearest one wins. Unlike findProjectFile, it doesn't
// stop at a folder that holds .git, because Members can be repositories of
// their own. Only a regular file, or a symlink to one, counts; a folder with
// that name is passed over. The file isn't read, so one without read permission
// is still found, and loadWorkspace reports it. start must be absolute, and need
// not exist. Parents are taken from its text, so normalize a start that holds
// "..". Returns the absolute path of the file, or std::nullopt when there isn't
// one.
std::optional<std::filesystem::path> findWorkspaceFile(const std::filesystem::path &start);

// Reads, parses and validates the Workspace file at file, which may be relative
// to the current folder, and loads every Member.
//
// Members come in the order of the entries of workspace.members, and one
// pattern's matches as memberFolders sorts them. Folders that are the same on
// disk, also through a symlink, count once, at the first place and with the
// first spelling. A Member's Project::file is <root>/<folder>/notch.toml,
// normalized, so its root lies inside the Workspace root as spelled.
//
// Throws WorkspaceError when something is wrong. The checks run in stages; a
// stage with problems reports them all and ends the load:
// 1. The Workspace file itself, sorted with sortByPosition: a syntax error, an
//    unknown key, or a missing or mistyped [workspace] or members, with the
//    messages of spec 0001, and for each entry of members the problem that
//    memberFolders gives, at the entry. A file that can't be read gives
//    "cannot read <file>: <reason>", with an empty Diagnostic::file.
// 2. The Members' Project files: every diagnostic of each one's ProjectError,
//    in Member order.
// 3. Names: "project name '<name>' is already used by <path of the first
//    notch.toml>", without a position, in the later Member's file.
// 4. Names of other Projects and their Targets, by Member order, then position:
//    "depends_on names unknown project '<project>'" or "depends_on names
//    unknown target '<project>/<target>'", at the entry; the same two with
//    "parallel names" for an entry of parallel; and "bundles names unknown
//    project '<name>'" or "uses names unknown project '<name>'", at the entry's
//    key. When that Project exists but is private: "bundles names project '<name>',
//    which is private and has no version" or "uses names project '<name>', which is
//    private and has no version", at the entry's key. Also, for every entry of a
//    Member's or a Target's inputs that names a Project: "inputs names unknown project
//    '<name>'", when no Member has that name, or "inputs names project '<name>', which
//    has no inputs", when that Member's inputs are empty, at the entry.
// 5. Lists that can't run, at the entry of parallel, which gets the first of
//    these that applies: "parallel lists '<entry>', which has a 'parallel' list
//    itself", for an entry in another Project; and "parallel lists '<entry>', but
//    '<other>' depends on it", as findBlockedEntries finds them over the
//    qualified names of all Members, so also for a plain entry that is only
//    blocked by way of another Project, but never for a Service. <entry>
//    and <other> are written as the list writes them, and <other> is the plain name
//    of the Parallel Target when that is what depends on the entry.
//    Also cycles across Projects, over depends_on and parallel: "dependency
//    cycle: app/build -> core/build -> app/build", each starting with its first
//    qualified name, compared as text, byte by byte (which is not QualifiedName's
//    own order), and at most one per first Target, as findDependencyCycles gives
//    them when a Target leads to its depends_on and then to its parallel. Each is
//    at the entry in its first Target that leads to the second, the one in
//    depends_on when both lists have it.
//    Also cycles of Projects that bundle each other: "bundle cycle: api -> types
//    -> api", each starting with its alphabetically first Project, and at most
//    one per first Project, as findDependencyCycles gives them. Each is at the
//    key in its first Project's bundles that leads to the second.
//    Also cycles of Projects whose inputs name each other: "inputs cycle: a -> b -> a",
//    with the same start and at most one per first Project, as findDependencyCycles gives
//    them when a Project leads to the Projects that its inputs name, in file order. Each is
//    at the entry in its first Project's inputs that names the second. The inputs of
//    Targets are never part of one.
//    All of these come together in the Member order of the Project whose file
//    they are in, then by position.
Workspace loadWorkspace(const std::filesystem::path &file);

}  // namespace notch

#endif  // NOTCH_WORKSPACE_H_
