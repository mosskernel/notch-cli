# Plan: Relationships between Projects

- **Spec:** [0009](../specs/0009-relationships-between-projects.md)
- **Branch:** `feat/project-relationships`
- **Status:** In progress

## Tree

```
        ┌─► A  a Project file's relationships are checked ────┐
        ├─► B  a Workspace's relationships are checked ───────┤
        ├─► C  both reports print relationships ──────────────┤
core ───┼─► D  Changelog and Project file take new records ───┼─► integration
        ├─► E  bundled Versions raise, notices are printed ───┤
        ├─► F  repositories are released bundled-first ───────┤
        └─► G  plain notch version finds the Workspace ───────┘
```

All seven tasks need only the core, so they run in one wave. E is the largest.

## Core contract

The core adds the types, moves step 4 of a Workspace run into its own module, and passes the
Workspace to `runVersion`. It also reads valid `bundles` and `uses` tables, so that B, E and G can
use real Project files before A is done. After it, notch behaves as before, except that it
accepts the two tables without checking or acting on them.

**Frozen files.** No task changes these:

- `CMakeLists.txt`, `tests/CMakeLists.txt`: register every new file listed in this plan, tests
  included.
- `src/notch/project.h`
- `src/notch/workspace.h`: comments only, the new problems of stages 4 and 5.
- `src/notch/dependency_graph.h`: comments only. `findDependencyCycles` already works on any names,
  so it finds bundle cycles unchanged; its comment must say so.
- `src/notch/versioning.h`, `src/notch/versioning.cc`, `tests/versioning_test.cc`: complete here.
- `src/notch/version_steps.h`
- `src/notch/chosen_versions.h`
- `src/notch/version_command.h`, `src/notch/version_command.cc`: `runVersion` is complete here. With a
  Workspace it calls `workOutChosenVersions` for the one Project, with plain messages; without one it
  calls `workOutVersion` with no bundled Projects.
- `src/notch/cli.h`: comments only: when the Workspace is read, and what exit 4 means.

**Changed, then handed to the task that owns them:**

| File | The core's change | Task |
|------|-------------------|------|
| `project_loader.cc` | reads the string entries of both tables, sorted by name, and reports nothing | A |
| `project_version.cc` | `withVersion` ignores `recorded_versions` | D |
| `changelog.cc` | `changelogSection` ignores `bundled` | D |
| `version_steps.cc` | `workOutVersion` ignores `bundled`; `fileUpdates` passes `raised` to `withVersion` | E |
| `chosen_versions.cc` | today's step 4, moved from `workspace_version.cc`; no relationships yet | E |
| `workspace_version.cc` | calls `workOutChosenVersions` | F |
| `cli.cc` | passes `nullptr` as the Workspace | G |

**Symbols.** Each gets a full contract comment in its header, taken from the spec.

```cpp
// project.h
// One entry of project.bundles or project.uses.
struct Relationship {
    std::string project;  // the other Project's name
    std::string version;  // as written: the recorded Version in bundles, the declared major one in uses
    int line = 0;         // of the key, as in Dependency
    int column = 0;
};
// Project gains, both sorted by name:
std::vector<Relationship> bundles;
std::vector<Relationship> uses;
// recorded_versions maps the name of an entry in project.bundles to its new Version.
std::string withVersion(std::string_view project_file_text, std::string_view new_version,
                        const std::map<std::string, std::string> &recorded_versions = {});

// versioning.h: all pure, for valid Versions with numbers of any length
// SemVer precedence. Build metadata doesn't count.
std::weak_ordering compareVersions(std::string_view left, std::string_view right);
// The level that a bundled Project asks for: the spec's level table. kNone when to isn't later.
Bump bumpBetween(std::string_view from, std::string_view to);
// "2" for "2.0.0-rc.1".
std::string majorVersion(std::string_view version);
// A Project that another one bundles.
struct BundledVersion {
    std::string name;
    std::string recorded;  // in the bundler's Project file
    std::string current;   // in this run
};
// bundled are the ones whose recorded Version changes, sorted by name.
std::string changelogSection(std::string_view version, std::string_view date,
                             std::span<const ConventionalCommit> commits,
                             std::span<const BundledVersion> bundled = {});

// version_steps.h
// PendingVersion gains:
std::vector<BundledVersion> raised;  // the recorded Versions to write, sorted by name
// bundled holds every Project that project bundles, sorted by name. Prints, after the skipped
// commits and by name, "bundles <name> <old> -> <new>" for each raised one and "warning: records
// ..." for each that is ahead, then "no releasable commits ..." only when nothing asks for a Bump.
std::optional<PendingVersion> workOutVersion(git, const Project &project,
                                             std::span<const BundledVersion> bundled,
                                             std::string_view date, bool report_skipped,
                                             std::string_view prefix, std::ostream &err);

// chosen_versions.h: internal to notch_core. Step 4 of a Workspace run, which runVersion shares.
enum class MessageStyle {
    kPlain,  // "notch: ": plain `notch version`
    kNamed,  // "notch: <project>: ": a Workspace run
};
struct ChosenVersion {
    const Project *project;  // into the Workspace
    PendingVersion pending;
};
struct ChosenVersions {
    int exit_code;                        // kExitOk, kExitNothingToRelease or kExitGit
    std::vector<ChosenVersion> versions;  // in Member order; empty unless exit_code is kExitOk
};
// Works out the Version of each chosen Project, bundled ones before their bundlers, and prints
// the lines of step 4 in the order the spec gives. style is for the lines about one Project.
// Prints a GitError about a chosen Project and doesn't throw it.
ChosenVersions workOutChosenVersions(git, const Workspace &workspace,
                                     std::span<const Project *const> chosen, std::string_view date,
                                     bool report_skipped, MessageStyle style, std::ostream &err);

// version_command.h
// workspace is nullptr when there is none; otherwise project points into workspace->projects.
int runVersion(const Project &project, const Workspace *workspace, const VersionOptions &options,
               std::string_view date, const FileWriter &write_file, std::ostream &out, std::ostream &err);
```

- **Files:** those above, plus `tests/chosen_versions_test.cc` and
  `tests/relationships_end_to_end_test.cc`, created with only their opening comment.
- **Tests here:** `versioning_test.cc` covers every row of the level table, prerelease precedence by
  the SemVer rules, build metadata, and numbers longer than 64 bits.
- **Verify:** `notch run test` and `notch run lint` pass. Existing tests change only where they call
  `runVersion` or `workOutVersion`.
- [x] Done

## Tasks

Every task: write tests first, use real files and git repositories (`TempDir`, `TestRepository`), and
build in your own worktree. The first configure there downloads toml++ and GoogleTest.
`notch run lint` must pass too. Exact messages are in the spec, and the spec's Decisions settle what
its Contract leaves open. Header comments in frozen files are the contract; if one doesn't fit, stop
and report it.

### A. A Project file's relationships are checked

- **Needs:** core
- **Owns:** `src/notch/project_loader.cc`, `src/notch/project_rules.h`, `src/notch/project_rules.cc`,
  `tests/project_loader_test.cc`, `tests/project_rules_test.cc`
- **Brief:** Report every problem in the spec's first table under "File format", at the key for a
  problem with the name and at the value for one with the value. One entry can have both. Add
  `isValidMajorVersion` to `project_rules.h`; the numeric identifier rule there already fits. Share
  the message for an invalid project name with `project.name`. Skip the check for the Project itself
  when the file gives no name. Test both tables as regular tables, inline tables and dotted keys;
  empty and absent tables; `[[project.bundles]]`; sorting by name; the positions kept in
  `Relationship`; the valid and invalid major Versions of the acceptance criteria; and a file with
  several problems at once.
- **Verify:** `notch run test -- -R '^Project(Loader|Rules)'`
- [ ] Done

### B. A Workspace's relationships are checked

- **Needs:** core
- **Owns:** `src/notch/workspace_loader.cc`, `tests/workspace_loader_test.cc`
- **Brief:** Two additions to `loadWorkspace`.
  - Stage 4: names in `bundles` and `uses` that no Member has. They are reported with the unknown
    names in `depends_on`: by Member order, then position.
  - Stage 5: bundle cycles, with `findDependencyCycles` on a graph of Project names. Each is at the key in
    its first Project that leads to the second. They too are sorted in with the Dependency cycles of
    the same Member by position.

  Test cycles of two and three Projects whose Member order isn't alphabetical, two separate cycles, a
  chain that isn't a cycle, two Projects that use each other, one that bundles a Project that uses it,
  and a stage 4 problem that hides a cycle.
- **Verify:** `notch run test -- -R '^WorkspaceLoader'`
- [ ] Done

### C. Both reports print relationships

- **Needs:** core
- **Owns:** `src/notch/project_printer.h`, `src/notch/project_printer.cc`, `src/notch/workspace_printer.h`,
  `src/notch/workspace_printer.cc`, `tests/project_printer_test.cc`, `tests/workspace_printer_test.cc`,
  `tests/project_command_test.cc`
- **Brief:** `notch project` prints `bundles:` and `uses:` lines after `description:`, or where that line
  would be. `notch workspace` adds `  (bundles ...; uses ...)` after the folder. Both write a list as
  `api 1, auth 3`, so share that through `project_printer.h`. Update both header comments. Test each
  table alone, both, and neither, for which the existing expected output must not change. Build
  Projects by hand.
- **Verify:** `notch run test -- -R '^(Project(Printer|Command)|WorkspacePrinter)'`
- [ ] Done

### D. The Changelog and the Project file take new recorded Versions

- **Needs:** core
- **Owns:** `src/notch/changelog.cc`, `src/notch/project_version.cc`, `tests/changelog_test.cc`,
  `tests/project_version_test.cc`
- **Brief:** Two parts.
  - `changelogSection` ends with the `### Bundled projects` group, after every other group, also those
    for unknown types. Without commits it is the only group.
  - `withVersion` replaces the value token of each named entry in `project.bundles`, like that of the Version.
    Work out every position on the original text and replace from the last one to the first,
    since the entries can come before the Version. An entry that is missing or not a string throws a
    `ProjectError` as the spec's Decisions say.

  Test regular, inline and dotted tables, all on one line, an entry before the Version, CRLF, a byte
  order mark, comments and non-ASCII text on the same line, single quotes, an entry in `uses` with
  the same name, and entries that aren't named, which stay as they are.
- **Verify:** `notch run test -- -R '^(Changelog|ProjectVersion)'`
- [ ] Done

### E. Bundled Versions raise their bundler, and notices are printed

- **Needs:** core
- **Owns:** `src/notch/version_steps.cc`, `src/notch/chosen_versions.cc`, `tests/chosen_versions_test.cc`,
  `tests/version_command_test.cc`
- **Brief:** Two parts.
  - `workOutVersion`: the Bump is the highest of the commits' and `bumpBetween` for each bundled
    Project. `raised` holds those that `compareVersions` finds lower than the current Version.
  - `workOutChosenVersions`: work out bundled Projects before their bundlers, but print in Member order,
    so collect each Project's lines first. The current Version of a chosen Project is its new one,
    if any. Any other Project keeps the one in its file. Then print the notices, in the
    order of the spec's Decisions. For "has something to release", follow `bundles` through chosen
    and unchosen Projects alike, visit each once, and call `workOutVersion` with a stream that is
    thrown away. A `GitError` there leaves the notice out. After a `GitError` for a chosen Project, print
    no notices and return `kExitGit`.

  Build each `Workspace` by hand in `chosen_versions_test.cc`, and assert exit code, `err`, Versions
  and `raised`. Cover every criterion under "Bundles", "Uses" and "Chosen Projects", except what needs
  written files or the command line. Cover too: `sdk`, `api` and `types` in all six Member orders; a
  Project bundled by two others; `sdk` and `types` chosen without `api`; a recorded Version that is
  ahead next to one that is raised; a prerelease bundler that graduates; an unchosen bundled Project
  outside any repository; a failing chosen Project next to a good one.
  In `version_command_test.cc`, cover `runVersion` with a Workspace: no `<project>: ` in lines about
  the Project, the notices, and exit 4. Tasks run in parallel, so don't assert the "Bundled
  projects" group or changed recorded Versions in files: those are D's, and integration proves them.
- **Verify:** `notch run test -- -R '^(ChosenVersions|VersionCommand|VersionEndToEnd|ReleaseEndToEnd|WorkspaceVersion)'`
- [ ] Done

### F. Repositories are released bundled-first

- **Needs:** core
- **Owns:** `src/notch/workspace_version.cc`, `tests/workspace_version_test.cc`
- **Brief:** Reorder the result of `groupByRepository`, which step 8 and the `would` lines of a dry run
  both follow. Between the repositories to release, one leads to another when a Project in it that gets a new
  Version bundles one in the other that gets one too. A repository waits for each one it leads to, directly or through others,
  unless that one also leads back to it. Repeatedly take the first repository, by first chosen
  Member, that waits for none of those left. Steps 1 to 3 keep their order.

  Give both Projects a commit of their own in the tests, so they don't need E. Cover: a bundler that
  comes first in Member order; a chain over three repositories; two that bundle from each other, and a third
  that bundles from one of them; two that would bundle from each other only through a Project without a
  new Version; repositories without a relationship; the first Release failing,
  which leaves the bundler's repository untouched and gives both summary lines; the order of the dry run.
- **Verify:** `notch run test -- -R '^WorkspaceVersionTest'`
- [ ] Done

### G. Plain `notch version` finds the Workspace

- **Needs:** core
- **Owns:** `src/notch/cli.cc`, `tests/cli_test.cc`, `tests/workspace_command_test.cc`
- **Brief:** In `runProjectVersion`, when the Project has an entry in `bundles` or `uses`, search with
  `findWorkspaceFile` from its root, before git runs.
  - Not found: print the spec's warning and pass `nullptr`.
  - Found: load it and check that the Project is a Member, with today's `loadWorkspaceFile` and `checkIsMember`,
    exit 3 if not. Pass the Workspace's own copy of the Project, found by file and not by name.

  Any other Project, also one with only empty tables, never searches. Test each case, `--file` from
  another folder, a Workspace reached through a symlink, a broken Workspace file with and without
  relationships, and that nothing is written on exit 3. Check the warning together with exit 4 and exit 0.
- **Verify:** `notch run test -- -R '^(Cli|WorkspaceCommand)'`
- [ ] Done

## Integration

- **Wires:** nothing new in `src/`: the tasks replace what the core left out. Check that nothing
  ignores a parameter any more. Then write `tests/relationships_end_to_end_test.cc`, suite
  `RelationshipsEndToEndTest`, which drives `run()` on real folders and repositories, with one test per
  acceptance criterion that no task proves through the command line. It must cover what crosses
  tasks: recorded Versions written to `notch.toml` with every other byte kept, the Changelog group,
  running again after a Release, one commit with four files and two tags, `types` in its own
  repository and released twice, `notch version` in `api` against `notch version api`, and running
  again after `api`'s Release failed.

  Update `README.md` (a short section on relationships), the "In code" lines of Bundle and Use in
  `GLOSSARY.md`, and in `ARCHITECTURE.md` the module map, the version flow and the hazard about
  when the Workspace is read.
- **Verify:** tick each criterion in the spec when its command passes:
  - Project file: `notch run test -- -R '^(Project|WorkspaceLoader|WorkspacePrinter|RelationshipsEndToEnd)'`
  - Bundles, Uses, Chosen Projects: `notch run test -- -R '^(Versioning|Changelog|ProjectVersion|ChosenVersions|RelationshipsEndToEnd)'`
  - One Project: `notch run test -- -R '^(VersionCommand|WorkspaceCommand|RelationshipsEndToEnd)'`
  - Releases: `notch run test -- -R '^(WorkspaceVersion|RelationshipsEndToEnd)'`
  - Every earlier criterion: `notch run test` and `notch run lint`, everything green
  - Seen for real: `notch run dev -- --file <scratch workspace>/notch.toml version --all`, on the
    `types`, `api` and `web` of the spec's example, compared with the output there

  Windows and macOS are proven only by CI, once the branch is pushed.
- [ ] Done

## Deviations

