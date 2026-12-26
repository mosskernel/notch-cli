# Plan: Workspaces

- **Spec:** [0007](../specs/0007-workspaces.md)
- **Branch:** `feat/workspaces`
- **Status:** In progress

## Tree

```
        ┌─► A  qualified Dependencies load ────┐
        ├─► B  Members and the file are found ─┤
        ├─► C  a Workspace loads ──────────────┤
core ───┼─► D  runs span Projects ─────────────┼─► integration
        ├─► E  names select Targets ───────────┤
        ├─► F  a Workspace prints ─────────────┤
        └─► G  the command line ───────────────┘
```

All seven tasks need only the core, so they run in one wave.

## Core contract

The core changes types that existing code uses, so it also ports that code. After it,
notch behaves exactly as before and every existing test passes.

**Frozen files.** No task changes these:

- `CMakeLists.txt`, `tests/CMakeLists.txt`: register every new file listed in this plan,
  tests included, so that no task has to.
- `src/notch/project.h`, `src/notch/project.cc`
- `src/notch/qualified_name.h`, `src/notch/qualified_name.cc`, `tests/qualified_name_test.cc`
- `src/notch/toml_reader.h`, `src/notch/toml_reader.cc`
- `src/notch/workspace.h`, `src/notch/workspace.cc` (`WorkspaceError` only), `tests/workspace_test.cc`
- `src/notch/workspace_members.h`, `src/notch/workspace_printer.h`
- `src/notch/project_printer.h`, `src/notch/project_printer.cc`
- `src/notch/runner.h`, `src/notch/target_selection.h`
- `src/notch/cli.h`: comments only. `kExitUsage` and `kExitProject` also cover the
  Workspace cases of the spec, and `run`'s comment covers `workspace`, `--all` and
  qualified names.

**Ported, then handed to the task that owns them** (behaviour unchanged):

- `project_loader.cc`: uses `toml_reader.h`; each entry becomes a `Dependency` with an
  empty `project` and its position.
- `run_order.cc`, `runner.cc`, `cli.cc`: use the new signatures, with one Project
  and `NameStyle::kPlain`.
- `tests/project_loader_test.cc`, `tests/run_order_test.cc`, `tests/runner_test.cc`: only
  what is needed to compile against the new types.

**Stubs, handed to the task that owns them:**

| Stub | Returns |
|------|---------|
| `findWorkspaceFile` in `discovery.cc` | `std::nullopt` |
| `memberFolders` in `workspace_members.cc` | the normalized folder for a plain path that holds a `notch.toml`; otherwise no folders and no problem |
| `loadWorkspace` in `workspace_loader.cc` | a `Workspace` with `file` and `root` set and no Projects |
| `findOutsideDependency` in `run_order.cc` | `std::nullopt` |
| `selectTargets` in `target_selection.cc` | plain names looked up in `current`, with today's unknown Target message, once each; every name counts as plain |
| `selectFromAll` in `target_selection.cc` | an empty `Selection` |
| `printWorkspace` in `workspace_printer.cc` | prints nothing |

The core creates each new test file with only its opening comment.

**Symbols.** Each gets a full contract comment in its header, taken from the spec.

```cpp
// project.h
struct Dependency {
    std::string project;  // empty for the same Project
    std::string target;
    int line = 0;         // position of the entry in the Project file
    int column = 0;
};
// Target::depends_on becomes std::vector<Dependency>, in file order.

// Sorts by line, then column, stable; 0:0 first. ProjectError uses it.
void sortByPosition(std::vector<Diagnostic> &diagnostics);

// The Project called name, or nullptr. Points into projects.
const Project *projectNamed(std::span<const Project> projects, std::string_view name);

// qualified_name.h
struct QualifiedName {
    std::string project;
    std::string target;
    auto operator<=>(const QualifiedName &) const = default;
};
// Splits at the one '/'. nullopt unless both parts are valid names (project_rules.h).
std::optional<QualifiedName> parseQualifiedName(std::string_view text);
std::string formatQualifiedName(const QualifiedName &name);  // "<project>/<target>"

// toml_reader.h: internal to notch_core, moved out of project_loader.cc.
// The only new header that shows toml++ types; no public header includes it (ADR 0001).
class Problems;  // as today
struct ParsedFile {
    std::filesystem::path file;        // absolute, normalized
    toml::table document;
    std::vector<Diagnostic> problems;  // the read or syntax error; document is empty then
};
ParsedFile parseTomlFile(const std::filesystem::path &file);
void checkKnownKeys(...);      // these four as today
void requireKey(...);
std::optional<std::string> readString(...);
bool isArrayOfStrings(const toml::node &node);

// workspace.h
constexpr std::string_view kWorkspaceFileName = "notch-workspace.toml";
struct Workspace {
    std::filesystem::path file;     // absolute, normalized
    std::filesystem::path root;     // file.parent_path()
    std::vector<Project> projects;  // in Member order, names unique
};
class WorkspaceError : public std::runtime_error {
public:
    // Keeps the given order. what() is the first one formatted.
    // Throws std::invalid_argument when diagnostics is empty.
    explicit WorkspaceError(std::vector<Diagnostic> diagnostics);
    const std::vector<Diagnostic> &diagnostics() const;
};
// start must be absolute. Doesn't stop at .git.
std::optional<std::filesystem::path> findWorkspaceFile(const std::filesystem::path &start);
Workspace loadWorkspace(const std::filesystem::path &file);

// workspace_members.h: internal to notch_core
struct MemberFolders {
    std::vector<std::filesystem::path> folders;  // relative to root, normalized, in order; empty path is root
    std::string problem;                         // the diagnostic message; empty when valid
};
// The folders that one entry of workspace.members stands for.
MemberFolders memberFolders(const std::filesystem::path &root, std::string_view entry);

// workspace_printer.h: internal to notch_core
void printWorkspace(const Workspace &workspace, std::ostream &out);

// project_printer.h: one line per Target, each starting with indent; used by both printers
void printTargetLines(const Project &project, std::string_view indent, std::ostream &out);

// runner.h
enum class NameStyle { kPlain, kQualified };
struct OutsideDependency {
    QualifiedName target;      // the Target that has the Dependency
    QualifiedName dependency;  // in a Project that projects lacks
};
// The first Dependency, in Run order's walk, whose Project isn't in projects.
// Doesn't look past it.
std::optional<OutsideDependency> findOutsideDependency(std::span<const Project> projects, std::span<const QualifiedName> targets);
// Every name, and every Dependency reached, must exist in projects.
std::vector<QualifiedName> runOrder(std::span<const Project> projects, std::span<const QualifiedName> targets);
int runTargets(std::span<const Project> projects, std::span<const QualifiedName> targets,
               std::span<const std::string> args, NameStyle style, const Shell &shell, std::ostream &log);

// target_selection.h: internal to notch_core
struct Selection {
    std::vector<QualifiedName> targets;  // in run order's input order
    std::vector<std::string> problems;   // messages without "notch: ", each once, in the order given
};
// names as on the command line. current is the current Project's name, whose
// Targets plain names mean; it may be empty when every name is qualified.
Selection selectTargets(std::span<const std::string_view> names, std::string_view current, std::span<const Project> projects);
// For --all: names are plain.
Selection selectFromAll(std::span<const std::string_view> names, std::span<const Project> projects);
```

- **Verify:** `notch run test` and `notch run lint` pass, with no existing assertion changed
  beyond the type of `depends_on`.
- [x] Done

## Tasks

Every task: write tests first, use `TempDir` for files, and build in your own worktree. The
first configure there downloads toml++ and GoogleTest. `notch run lint` must pass too.

### A. Qualified Dependencies load from `notch.toml`

- **Needs:** core
- **Owns:** `src/notch/project_loader.cc`, `tests/project_loader_test.cc`
- **Brief:** Extend `readDependsOn`. An entry with `/` goes through `parseQualifiedName` and
  becomes a `Dependency` with its `project` set. Report malformed entries (`"/build"`, `"core/"`,
  `"a/b/c"`, `"core/Build"`) and the Project's own name (`"app/build"` in `app`) with the messages
  in the spec's "Found when loading a Project" table, at the entry. Each entry gets one
  diagnostic, in the order the spec's Decisions give. A valid qualified name is not checked
  for existence and adds no edge to the cycle check. An entry without `/` behaves as before.
  Test that every `Dependency` carries its line and column, also in a multi-line array, and that
  a missing or invalid `project.name` doesn't cause extra diagnostics.
- **Verify:** `notch run test -- -R '^ProjectLoader'`
- [x] Done

### B. Members and the Workspace file are found

- **Needs:** core
- **Owns:** `src/notch/workspace_members.cc`, `src/notch/discovery.cc`,
  `tests/workspace_members_test.cc`, `tests/workspace_discovery_test.cc`
- **Brief:** Two parts.
  - `memberFolders`: checks the entry in the order of the spec's stage 1 table (empty,
    absolute or outside; `**`; no `notch.toml`) and returns the first message that applies.
    `normalizeCwd` in `project_rules.h` does the path check, but accepts `""`, which is an error
    here. `"."` gives the empty path. A pattern may have `*` in any part (`libs/*`, `lib-*`,
    `*/cpp`, `a*b`), and `*` may match nothing (`lib*` matches `lib`). Follow the spec's Decisions for
    dot folders, case, sorting and unlistable folders. Match on `path::native()` text, because
    converting names to `std::string` can throw on Windows. Symlinked folders match.
    A `notch.toml` counts only when it is a regular file or a symlink to one.
  - `findWorkspaceFile`: like `findProjectFile`, but `.git` doesn't stop it. Share the file
    check. Test: from a subfolder of a repository below the Workspace; the nearest of two
    files wins; a folder with that name is skipped; `findProjectFile` is unchanged.
- **Verify:** `notch run test -- -R '^(WorkspaceMembers|WorkspaceDiscovery|Discovery)'`
- [x] Done

### C. A Workspace loads, or reports everything wrong with it

- **Needs:** core
- **Owns:** `src/notch/workspace_loader.cc`, `tests/workspace_loader_test.cc`
- **Brief:** Implement `loadWorkspace` as the spec's five stages; each reports all its problems
  and ends the load.
  1. `parseTomlFile`, then spec 0001's messages for unknown keys, a missing or mistyped
     `[workspace]` and `members`. Call `memberFolders` per entry and report its problem at the
     entry. Order this stage with `sortByPosition`. An unreadable file gives `cannot read`.
  2. Drop folders that are the same on disk as an earlier one (`std::filesystem::canonical`),
     then `loadProject` each `<root>/<folder>/notch.toml` and collect every `ProjectError`'s
     diagnostics in Member order.
  3. Duplicate names, on the later Member's file without a position, naming the path of the
     first Member with that name.
  4. Unknown Projects and Targets in `depends_on`, by Member, then position.
  5. Cycles: call `findDependencyCycles` with formatted qualified names as keys. Put each
     at the entry in its first Target that leads to the second, by Member order of
     the first Target, then position. `loadProject` has already rejected cycles inside one Project.

  Test with plain paths only: the core's `memberFolders` stub handles those and task B builds
  the rest. Cover same folder twice (`"app"`, `"./app"`, and a symlink, skipped where links
  can't be made), `members = []`, `"."`, and that a problem in one stage hides later stages.
- **Verify:** `notch run test -- -R '^WorkspaceLoader'`
- [x] Done

### D. Runs span Projects

- **Needs:** core
- **Owns:** `src/notch/run_order.cc`, `src/notch/runner.cc`, `tests/run_order_test.cc`,
  `tests/runner_test.cc`
- **Brief:** Implement `runOrder`, `findOutsideDependency` and `runTargets` over several Projects.
  An empty `Dependency::project` means the Project of the Target that has it, not the first
  Project. Two Projects can have a Target with the same name: both run. Each Target runs in its
  own Project's `root / cwd` with its own `env`. `style` sets the name in the echo and in every
  failure line. `args` go to the last Step of the one named Target only, not to a Target with
  the same name in another Project. `findOutsideDependency` must find one reached through another Target.
  Build Projects by hand in the tests; no files are loaded.
- **Verify:** `notch run test -- -R '^(RunOrder|OutsideDependency|Runner)'`
- [x] Done

### E. Names select Targets

- **Needs:** core
- **Owns:** `src/notch/target_selection.cc`, `tests/target_selection_test.cc`
- **Brief:** Pure functions, no I/O. `selectTargets`: a name with `/` is qualified; one that
  doesn't parse gives `unknown target '<name>'`; an unknown Project gives `unknown project
  '<project>'`; a missing Target gives `unknown target '<name>'` with the name as typed. A plain
  name is looked up in `current`. `selectFromAll`: name by name, then Member order; Projects
  without the Target are skipped, and a name no Project has gives `no project in the workspace
  has target '<name>'`. Each message appears once (`nope/a nope/b` gives one unknown Project), in
  the order given. Cover no Projects at all.
- **Verify:** `notch run test -- -R '^TargetSelection'`
- [x] Done

### F. A Workspace prints

- **Needs:** core
- **Owns:** `src/notch/workspace_printer.cc`, `tests/workspace_printer_test.cc`
- **Brief:** Implement `printWorkspace` to the exact layout under "`notch workspace`" in the spec.
  Names and Versions are padded to the longest among the Members; folders are relative to the
  root, with `/` on every platform and `.` for the root. Targets come from
  `printTargetLines` with four spaces. Cover `projects: none`, a Project without Targets,
  a Target without a description, and that no line ends in a space. Build the `Workspace` by hand.
- **Verify:** `notch run test -- -R '^WorkspacePrinter'`
- [x] Done

### G. The command line understands Workspaces

- **Needs:** core
- **Owns:** `src/notch/cli.cc`, `tests/cli_test.cc`, `tests/run_command_test.cc`,
  `tests/workspace_command_test.cc`
- **Brief:** Add `workspace`, `run --all` and qualified names, and the help text from the spec's
  "Command line". `notch run` goes in this order:
  1. Usage errors, in the order the spec's Decisions give. Existing messages keep their text.
     `--all` after `--` is a Target argument.
  2. With `--all`, or only qualified names: load the Workspace, searching from the current
     folder or from the folder of `--file`. Otherwise load the current Project as today and, if any name is
     qualified, the Workspace, searching from the Project root.
  3. `selectTargets` or `selectFromAll`; print the problems as `notch: <problem>` and exit 2.
  4. If the Workspace isn't loaded yet and `findOutsideDependency` finds one, load it from the
     Project root. Without a Workspace file, print the Dependency message.
  5. The Shell and argument checks as today, then `runTargets`, with `kQualified` exactly when
     the Workspace was loaded.

  Whenever a current Project is used with the Workspace, check after loading that its file is
  a Member's (`std::filesystem::equivalent`), and run the Workspace's copy. Print a
  `WorkspaceError` like a `ProjectError`; every Workspace problem exits 3. `project`, `version` and
  runs that need no Workspace must never search for one.

  The other tasks are stubs in your worktree, so test what doesn't depend on them: help, every
  usage error, `workspace` with an extra argument, the not-found message for all three
  commands and with `--file`. The stubs handle a single Project, so every existing `run`
  test must stay green. Integration tests the rest.
- **Verify:** `notch run test -- -R '^(Cli|RunCommand|RunEndToEnd|WorkspaceCommand)'`
- [x] Done

## Integration

- **Wires:** nothing new in `src/`: the tasks replace the stubs. Check that no stub is left, then
  write `tests/workspace_end_to_end_test.cc`, which drives `run()` on real folders, with one
  test per acceptance criterion that no task's test proves through the command line. Update `README.md` (a short
  Workspaces section), the "not built yet" lines in `GLOSSARY.md`, and the module map, flow
  and hazards in `ARCHITECTURE.md`.
- **Verify:** tick each criterion in the spec when its command passes:
  - Workspace file: `notch run test -- -R '^Workspace(Members|Loader|Printer|EndToEnd)'`
  - Finding it: `notch run test -- -R '^Workspace(Discovery|Command|EndToEnd)'`
  - Dependencies: `notch run test -- -R '^(ProjectLoader|RunOrder|OutsideDependency|Runner|WorkspaceLoader|WorkspaceEndToEnd)'`
  - Command line: `notch run test -- -R '^(Cli|RunCommand|TargetSelection|Workspace)'`
  - Every earlier criterion: `notch run test` and `notch run lint`, everything green
  - The layout, seen for real: `notch run dev -- --file <scratch workspace>/notch.toml workspace`

  Windows and macOS are proven only by CI, once the branch is pushed.
- [ ] Done

## Deviations

- **Core:** added seven tests for the new shared functions to `tests/project_test.cc` and
  `tests/project_printer_test.cc`, which the plan doesn't list.
- **C:** one test covers a bad entry reported at its position, which the `memberFolders` stub
  could not prove; it passes with B.
