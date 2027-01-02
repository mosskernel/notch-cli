#ifndef NOTCH_PROJECT_H_
#define NOTCH_PROJECT_H_

#include <chrono>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace notch {

// The file name Discovery looks for.
constexpr std::string_view kProjectFileName = "notch.toml";

// The Tag pattern of a Project whose Project file doesn't set one.
constexpr std::string_view kDefaultTagPattern = "v{version}";

// What project.version holds in a private Project, in place of a Version.
constexpr std::string_view kPrivateVersion = "private";

// A Target as another Target names it: one entry of depends_on or parallel.
// line and column are the entry's position in the Project file, counted as in
// Diagnostic; both are 0 when it wasn't loaded from a file.
struct TargetReference {
    std::string project;  // empty for the same Project, otherwise the name of another one
    std::string target;   // the Target's name in that Project
    int line = 0;
    int column = 0;
};

// One entry of a Target's inputs or outputs, or of a Project's inputs. line and column are
// its position in the Project file, counted as in Diagnostic; both are 0 when it wasn't
// loaded from a file. An entry of inputs can name a Project instead of a path: ask
// namedProject.
struct PathEntry {
    std::string text;  // as written, in UTF-8, with the '!' of an entry of inputs that excludes, or its '@'
    int line = 0;
    int column = 0;
};

// A named task that a Project defines. In one that loadProject returned, exactly
// one of steps and parallel has entries. One with parallel is a Parallel Target:
// it runs the Targets listed there at the same time, once its own Dependencies
// and theirs have finished, and its cwd, env, inputs, inputs_env and outputs are empty.
//
// A Target with inputs can be up to date, and then doesn't run (spec 0013). One without
// always runs.
//
// A Target with ready is a Service (spec 0014): others can depend on it while it keeps
// running. It has steps, and its parallel and inputs are empty.
struct Target {
    std::string name;
    std::string description;                     // empty when absent
    std::vector<std::string> steps;              // `command`, which as a string is one Step; empty for a Parallel Target
    std::filesystem::path cwd;                   // relative to the Project root, normalized; empty means the root
    std::map<std::string, std::string> env;      // empty when absent
    std::vector<TargetReference> depends_on;     // in file order; see loadProject for what is checked
    std::vector<TargetReference> parallel = {};  // the same; empty for a Target with Steps
    std::vector<PathEntry> inputs = {};          // the files it reads, as paths, patterns and "@<project>", in file order; empty when absent
    std::vector<std::string> inputs_env = {};    // names of variables in notch's environment, in file order; empty when absent
    std::vector<PathEntry> outputs = {};         // the files and folders it makes, as paths, in file order; empty when absent
    std::string ready = {};                      // the ready check, one Shell command, not blank; empty when it isn't a Service
    std::chrono::seconds ready_timeout{60};      // how long the last Step gets to become ready, 1 to 86400; means nothing without ready
};

// A relationship of one Project with another one: one entry of project.bundles or
// project.uses. line and column are the position of the entry's key, the name, in
// the Project file, counted as in Diagnostic; both are 0 when it wasn't loaded
// from a file.
struct Relationship {
    std::string project;  // the other Project's name
    std::string version;  // as written: the recorded Version in bundles, the declared major Version in uses
    int line = 0;
    int column = 0;
};

// A codebase that notch manages, as declared in its Project file.
struct Project {
    std::filesystem::path file;  // absolute, normalized path of the Project file
    std::filesystem::path root;  // file.parent_path()
    std::string name;
    std::string version;                    // validated SemVer string, or kPrivateVersion, as written; ask isPrivate before using it as a Version
    std::string description;                // empty when absent
    std::map<std::string, Target> targets;  // keyed and sorted by name

    // The Tag pattern, which gives the Version tags their names: a git tag name
    // with {version} exactly once, where the Version goes. Holds project.tag as
    // written, or kDefaultTagPattern when the key is absent. Means nothing in a private
    // Project, which has no Version tags.
    std::string tag_pattern{kDefaultTagPattern};

    // Whether the Project file has project.tag, also when that is the default.
    // Always false in a private Project that loadProject returned.
    bool sets_tag_pattern = false;

    // Whether the Project file has project.main = true (spec 0018). Always false
    // in a private Project that loadProject returned.
    bool is_main = false;

    // The Projects whose code this one ships as part of itself, each with the
    // Version it last shipped. Sorted by name, names unique; empty when
    // project.bundles is absent or empty, and always in a private Project that
    // loadProject returned. See loadProject for what is checked.
    std::vector<Relationship> bundles;

    // The Projects this one works with but doesn't ship, each with the major
    // Version it works with, such as "2". Sorted by name, names unique; empty when
    // project.uses is absent or empty. See loadProject for what is checked.
    std::vector<Relationship> uses;

    // The Shared Inputs (spec 0016), in file order, with the same kinds of entries as
    // Target::inputs. Paths are relative to root, whichever list includes them. They do
    // nothing for a Target that doesn't reach them through an "@<project>" entry. Empty
    // exactly when project.inputs is absent, in a Project that loadProject returned.
    std::vector<PathEntry> inputs;

    // Whether this is a private Project (spec 0017), which is never released: version is
    // exactly kPrivateVersion. Code that needs a SemVer Version asks this first.
    bool isPrivate() const { return version == kPrivateVersion; }
};

// Returns the name of the Project whose Shared Inputs input stands for, which is what
// follows its '@', or an empty view when input is a path or pattern, or excludes one.
// input is an entry of the inputs of a Target or a Project, never one of outputs, where
// an '@' has no meaning. So "@core" gives "core", and "./@core", "!./@core" and "src/@core"
// give nothing. Looks only at the text: for an entry that loadProject has accepted, the
// name is a valid Project name, but that Project may be the entry's own or not exist.
//
// The view points into input.text, so it is valid as long as that isn't changed or
// destroyed. Don't pass a temporary.
std::string_view namedProject(const PathEntry &input);

// One problem in a Project file or a Workspace file. line and column count from 1; both are 0
// when the problem has no position in the file. file is empty when the
// problem is not about the file's contents (the file cannot be read).
struct Diagnostic {
    std::filesystem::path file;
    int line;
    int column;
    std::string message;
};

// Sorts diagnostics in place by line, then column, keeping the given order
// among equal positions; positionless ones (0:0) come first. Doesn't look at
// file, so it is meant for diagnostics about one file. diagnostics may be empty.
void sortByPosition(std::vector<Diagnostic> &diagnostics);

// Thrown by loadProject and withVersion. what() is the first diagnostic's text, as
// formatDiagnostic writes it.
class ProjectError : public std::runtime_error {
public:
    // Sorts diagnostics with sortByPosition. Throws std::invalid_argument when
    // diagnostics is empty.
    explicit ProjectError(std::vector<Diagnostic> diagnostics);

    // Every problem found, sorted by line, then column. Never empty.
    const std::vector<Diagnostic> &diagnostics() const;

private:
    std::vector<Diagnostic> diagnostics_;
};

// Formats a diagnostic as one line, without a newline:
// "<file>:<line>:<column>: <message>" when it has a position,
// "<file>: <message>" when line is 0, and "notch: <message>" when file is empty.
std::string formatDiagnostic(const Diagnostic &diagnostic);

// Discovery: searches start, then each parent folder, for kProjectFileName,
// stopping after a folder that holds .git or after the filesystem root.
// start must be absolute. Returns the absolute path of the file, or
// std::nullopt when there isn't one.
std::optional<std::filesystem::path> findProjectFile(const std::filesystem::path &start);

// Whether the Project file at file declares a private Project: its project.version is
// exactly kPrivateVersion. Nothing else in it is checked. Returns false when the file
// can't be read or parsed. Never throws for a problem with the file.
bool declaresPrivateProject(const std::filesystem::path &file);

// Reads, parses and validates the Project file at file. Throws ProjectError
// listing every problem when the file cannot be read, does not parse, or
// breaks a rule of spec 0001 or of the "File format: notch.toml" of spec 0007,
// 0008, 0009, 0011, 0013, 0014, 0016, 0017 or 0018.
//
// project.version is a SemVer Version or exactly kPrivateVersion, which makes the
// Project private. The problems about that are:
// - "invalid version '<value>': expected a SemVer version such as 1.2.0, or
//   'private'", at the value of project.version, when it is a string but neither;
// - "tag cannot be used in a private project, which has no version tags", at the tag
//   key of a private Project;
// - "main cannot be used in a private project, which has no releases", at the main
//   key of a private Project;
// - "bundles cannot be used in a private project, which has no version to raise", at
//   the bundles key of a private Project, also when it is empty.
// The last three replace every other problem with the value of that key. The value of
// uses is checked as in any Project, also against the names in the forbidden bundles.
//
// project.main, when present in a Project that isn't private, must be a TOML
// boolean; otherwise "main must be true or false", at the value.
//
// The problems with project.bundles and project.uses, which may be regular
// tables, inline tables or dotted keys, are:
// - "bundles must be a table" or "uses must be a table", at the value;
// - "<name> must be a string", at an entry's value;
// - "invalid version '<value>': expected a SemVer version such as 1.2.0", at an
//   entry's value in bundles, also for "private";
// - "invalid major version '<value>': expected a number such as 2", at an entry's
//   value in uses that isn't "0" or digits without a leading zero;
// - at an entry's key, the first of these that applies: "invalid project name
//   '<name>': ...", with the same text as for project.name; "project '<name>'
//   cannot bundle itself" or "project '<name>' cannot use itself", which is
//   skipped when the file gives no name; and, for an entry in uses, "project
//   '<name>' is in both bundles and uses".
// An entry's key and value are checked separately, so one entry can have a
// problem with each.
//
// The problems with a Target that has the parallel key are:
// - "[targets.<name>] has both 'command' and 'parallel': use one of them", at the
//   parallel key; the entries of parallel are still checked;
// - "'<key>' cannot be used with 'parallel' in [targets.<name>]: set it on the
//   targets it lists", at that key, for cwd and for env;
// - "parallel must be an array of strings" or "parallel must not be empty", at the
//   value;
// - at an entry, the first of these that applies: "target '<name>' cannot run
//   itself in parallel"; "parallel lists '<entry>' more than once"; "invalid
//   parallel target '<entry>': expected <target> or <project>/<target>"; "parallel
//   names this project's own target '<entry>': write '<target>'"; "parallel names
//   unknown target '<entry>'", for a plain name; "parallel lists '<entry>', which
//   has a 'parallel' list itself", for a Target with the parallel key, whatever
//   its value; and "parallel lists '<entry>', but '<other>' depends on it", as
//   findBlockedEntries finds them among this Project's own Targets. That is never for
//   an entry with the ready key.
// "[targets.<name>] is missing required key 'command'" is only for a Target with
// neither key. A Dependency may be a Parallel Target.
//
// The problems with the inputs, inputs_env and outputs of a Target, and with the inputs
// of [project], for which everything about inputs here holds too, are:
// - "<key> must be an array of strings", at the value;
// - "inputs must not be empty", at the value; the other two may be empty;
// - "inputs needs an entry without '!'", at the value, when inputs has entries and all
//   of them start with '!'; this comes on top of the problems of the entries;
// - at an entry of inputs, the first of these that applies: "inputs lists '<entry>'
//   more than once"; "invalid input '<entry>': expected @<project>, or './@...' for a
//   path", when it starts with '@' and the rest isn't exactly a valid Project name;
//   "invalid input '<entry>': '!' cannot exclude a project, write '!./@...' for a path",
//   when it starts with "!@", whatever follows; "project '<name>' cannot include its own
//   inputs", for an entry of [project] that names this Project; "inputs names project
//   '<name>', which has no inputs", for an entry of a Target that names this Project, when
//   [project] has no inputs key, whatever its value would be; "invalid input '<entry>':
//   expected a relative path or pattern, with '..' only at the start", when what follows
//   its '!', if any, is empty, is absolute, or has ".." after another part than "." or
//   ".."; and "invalid input '<entry>': '**' must be a whole folder name", when a part
//   holds "**" and more;
// - at an entry of outputs, the first of these that applies: "outputs lists '<entry>'
//   more than once"; "invalid output '<entry>': expected a relative path without '*',
//   with '..' only at the start", when it is empty, is absolute, holds '*', or has ".."
//   as above; and "invalid output '<entry>': it holds the whole project", when the
//   Project root is the same as or inside what resolveEntry gives for it;
// - at an entry of inputs_env, the first of these that applies: "inputs_env lists
//   '<name>' more than once"; and "invalid environment variable name '<name>'";
// - "'inputs_env' needs 'inputs' in [targets.<name>]", at the key, when the Target has
//   no inputs key, whatever the value of inputs_env;
// - "'<key>' cannot be used with 'parallel' in [targets.<name>]: set it on the targets
//   it lists", at the key, for each of the three. Their values are still checked, but
//   the problem that inputs_env needs inputs isn't given then.
//
// The problems with the ready and ready_timeout of a Target are:
// - "ready must be a string", at the value;
// - "ready must not be empty", at the value, when it is empty or only whitespace;
// - "ready_timeout must be a whole number of seconds from 1 to 86400", at the value,
//   when it isn't a TOML integer, so also for 60.0 and "60", or is out of range;
// - "'ready_timeout' needs 'ready' in [targets.<name>]", at the key, when the Target has
//   no ready key, whatever the value of ready_timeout;
// - "'inputs' cannot be used with 'ready' in [targets.<name>]: a service is never up to
//   date", at the inputs key, when the Target has both keys, whatever their values; the
//   value of inputs is still checked;
// - "'<key>' cannot be used with 'parallel' in [targets.<name>]: set it on the targets
//   it lists", at the key, for each of the two. Their values are still checked, but the
//   two problems before this one aren't given then.
// A Target counts as a Service in every check here when it has the ready key, whatever
// its value, so that one mistake doesn't give a second problem.
//
// For inputs, inputs_env and outputs, two entries are the same when their texts are, so
// "src" and "src/" may both be there. "Absolute" and the separators are as for cwd. A '!'
// or '@' in outputs is part of the name. The two problems about an entry that names this
// Project are skipped when the file gives no name. An entry that names another Project is
// no problem here, whether or not that Project exists.
//
// A cycle, "dependency cycle: a -> b -> a", runs over the entries of depends_on
// and parallel that name another, existing Target of this Project. It is at the
// value of the key through which it leaves its first Target: depends_on when both
// lead to the second one, otherwise parallel.
//
// In the result, a TargetReference with an empty project names a Target of this
// Project, and those in depends_on and parallel together form no cycle. One with
// a project is only known to hold two valid names and not to name this Project
// itself. No two entries of one depends_on, or of one parallel, are the same. No
// plain entry of parallel names a Parallel Target, or a Target other than a Service
// that has to finish before the list starts as far as this Project's own Targets show.
// For loadWorkspace to check are: whether the other Project and its Target exist,
// whether that Target is a Parallel Target, and entries that have to finish
// first, and cycles, by way of another Project.
//
// Every entry of a Target's inputs and outputs and of the Project's inputs is valid as
// above, and at least one entry of a non-empty inputs doesn't exclude; that can be an entry
// that names a Project. When a Target's inputs name this Project, its own inputs aren't
// empty, and those never name this Project. For loadWorkspace to check are: whether another
// Project that inputs name exists and has inputs, and cycles of them. A Target with a non-empty inputs_env has
// inputs. Whether an entry that starts with ".." stays inside the Workspace is not
// checked here, but by findOutsideEntries before a run.
//
// A Target with a non-empty ready has steps, no inputs, and a ready_timeout from 1 to
// 86400 seconds, which is 60 when the key is absent.
//
// Every entry of bundles and uses holds a valid Project name other than this
// Project's, in only one of the two, and a valid Version or major Version. Whether
// that Project exists, and whether Projects bundle each other, is for
// loadWorkspace to check, as is whether it is private.
//
// A private Project has no bundles, its sets_tag_pattern and is_main are false and
// its tag_pattern is the default. Its uses, inputs and Targets are as in any other.
Project loadProject(const std::filesystem::path &file);

// Returns the Project called name, or nullptr when projects has none. The
// result points into projects, so it lives as long as they do. Names should be
// unique; when they aren't, the first one is returned.
const Project *projectNamed(std::span<const Project> projects, std::string_view name);

// The text of a Project file with its Version changed to new_version, and the
// recorded Versions of the bundled Projects in recorded_versions changed too.
//
// project_file_text is the file's whole content, byte for byte. recorded_versions
// maps the name of an entry in project.bundles to its new Version; it may be empty.
// Only the value of project.version and of each named entry in project.bundles
// changes: its whole TOML string token, quotes included, becomes "<version>" in
// double quotes. The table may be a regular table, an inline table or dotted keys,
// and may come before or after the Version. Every other byte is kept, including
// comments, spacing, line endings, a byte order mark, entries of project.bundles
// that aren't named and all of project.uses. Every new Version is a valid SemVer
// string, so it needs no escaping. Reads and writes no file.
//
// Throws ProjectError when the text does not parse as TOML; when it has no
// project.version that is a string, "cannot set the version: the Project file has
// no project.version string"; and when a named entry is missing or not a string,
// "cannot set the version: the Project file has no project.bundles.<name> string",
// for the first such name in alphabetical order. A problem with the Version comes
// first, and there is one diagnostic. It has an empty file and no position, since
// the text comes without a path.
std::string withVersion(std::string_view project_file_text, std::string_view new_version,
                        const std::map<std::string, std::string> &recorded_versions = {});

}  // namespace notch

#endif  // NOTCH_PROJECT_H_
