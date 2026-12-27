# Plan: Version several Projects

- **Spec:** [0008](../specs/0008-version-several-projects.md)
- **Branch:** `feat/workspace-versioning`
- **Status:** In progress

## Tree

```
        ┌─► A  Tag patterns load and print ──────┐
        ├─► B  git knows nested Projects ────────┤
core ───┼─► C  one Project warns about its tag ──┼─► integration
        ├─► D  a Workspace run versions Projects ┤
        └─► E  the command line ─────────────────┘
```

All five tasks need only the core, so they run in one wave. D is the largest.

## Core contract

The core splits `version_command.cc`: the steps that both entries share move to
`version_steps.cc`, with parameters for what differs between them. After it, notch behaves
exactly as before.

**Frozen files.** No task changes these:

- `CMakeLists.txt`, `tests/CMakeLists.txt`: register every new file listed in this plan,
  tests included, so that no task has to.
- `src/notch/project.h`
- `src/notch/project_rules.h`
- `src/notch/versioning.h`, `src/notch/versioning.cc`, `tests/versioning_test.cc`: complete here.
- `src/notch/git.h`
- `src/notch/version_steps.h`
- `src/notch/version_command.h`, `src/notch/version_command.cc`: `runVersion` and `localDate`
  stay here, with `runVersion` built on `version_steps.h`. Its contract speaks of the Version
  tag instead of `v<Version>` and includes the warning.
- `src/notch/target_selection.h`
- `src/notch/cli.h`: comments only. `run`'s comment covers `version --all` and names, and
  `kExitProject` also covers a shared Tag pattern.

**Moved or ported, then handed to the task that owns them:** `version_steps.cc` (C), `git.cc` (B).

**Stubs, handed to the task that owns them:**

| Stub | Does |
|------|------|
| `isValidTagPattern` in `project_rules.cc` | returns `true` |
| `nestedProjectFolders` in `git.cc` | returns no folders |
| `commitsSince` in `git.cc` | ignores `excluded` |
| `workOutVersion` in `version_steps.cc` | everything but the missing tag warning |
| `runWorkspaceVersion` in `workspace_version.cc` | returns `kExitNothingToRelease` |
| `selectProjects` in `target_selection.cc` | returns an empty `ProjectSelection` |

The core creates each new test file with only its opening comment.

**Symbols.** Each gets a full contract comment in its header, taken from the spec.

```cpp
// project.h
constexpr std::string_view kDefaultTagPattern = "v{version}";
// Project gains:
std::string tag_pattern{kDefaultTagPattern};  // as written; the default when the key is absent
bool sets_tag_pattern = false;                // whether the Project file has project.tag

// project_rules.h
// The rule of project.tag in spec 0008, judged with Version 1.2.0 filled in.
bool isValidTagPattern(std::string_view pattern);

// versioning.h: both pure
// tag_pattern with version in place of {version}.
std::string versionTag(std::string_view tag_pattern, std::string_view version);
// "chore(release): <tag>" for one tag; for more "chore(release): <n> projects", a blank
// line and "- <tag>" for each. No final newline. Throws std::invalid_argument when tags is empty.
std::string releaseCommitMessage(std::span<const std::string> tags);

// git.h
// excluded are folders relative to root whose paths don't count, taken literally.
std::vector<Commit> commitsSince(git, root, const std::optional<std::string> &since,
                                 std::span<const std::filesystem::path> excluded);
// The folders below root in which git tracks a notch.toml, relative to root and sorted.
// Never root itself, and no folder inside another one in the result.
std::vector<std::filesystem::path> nestedProjectFolders(git, root);
// The top folder of root's work tree, with symlinks resolved. Exists today as a local
// function. Throws GitError "git rev-parse failed: <reason>" when root is in none.
std::filesystem::path workTreeTop(git, root);

// version_steps.h: internal to notch_core. prefix starts every message: "notch: " or
// "notch: <name>: ". The functions are today's code unless noted.
constexpr std::size_t kShortHashLength = 7;

// Why the repository isn't fit for a Release, or std::nullopt. Throws GitError.
std::optional<std::string> releaseRefusal(git, root);

struct PendingVersion {
    std::string version;  // the new Version
    std::string tag;      // its Version tag
    std::string section;  // its Changelog section
};
// Reads the commits, without those of nested Projects. Prints the missing tag warning, the
// skipped commits when report_skipped, and "no releasable commits since ..." when it
// returns std::nullopt. Throws GitError.
std::optional<PendingVersion> workOutVersion(git, const Project &project, std::string_view date,
                                             bool report_skipped, std::string_view prefix, std::ostream &err);

struct FileUpdate { ... };                     // as today
class FileError : public std::runtime_error;   // as today
// The Changelog, then the Project file. Reads both, writes nothing.
// Throws FileError, and ProjectError when the file lost its Version.
std::vector<FileUpdate> fileUpdates(const Project &project, const PendingVersion &pending);

enum class WriteFailure {
    kNameWritten,  // name each file already written: runVersion without --release
    kRestore,      // restore them: every other run
};
// Writes updates in order. When one fails, prints "notch: cannot write ..." and handles
// the ones already written. Returns kExitOk or kExitWrite.
int writeUpdates(std::span<const FileUpdate> updates, WriteFailure on_failure,
                 const FileWriter &write_file, std::ostream &err);

// The repository a Release is made in, and how messages name it.
struct ReleaseRepository {
    std::filesystem::path git;
    std::filesystem::path folder;  // where git runs: the Project root, or the top folder
    std::string prefix;            // "notch: " or "notch: <top folder>: "
    std::string git_command;       // for the finishing command: git, or git -C "<top folder>"
};
// Commits the written updates and prints "committed <hash7> <subject>" to out. When that
// fails, prints git's output and the error, restores files and index entries, and returns
// std::nullopt. Otherwise returns the full hash.
std::optional<std::string> commitUpdates(const ReleaseRepository &repository, std::span<const FileUpdate> updates,
                                         const std::string &message, const FileWriter &write_file,
                                         std::ostream &out, std::ostream &err);
// Creates the annotated tags in order, printing "tagged <tag>" to out for each. Stops at the
// first failure: prints it, then the finishing command for that tag and each one after it.
// Returns how many tags were created.
std::size_t createTags(const ReleaseRepository &repository, std::span<const std::string> tags,
                       const std::string &commit, std::ostream &out, std::ostream &err);

// version_command.h
// chosen point into workspace.projects, in Member order, each once.
int runWorkspaceVersion(const Workspace &workspace, std::span<const Project *const> chosen,
                        const VersionOptions &options, std::string_view date,
                        const FileWriter &write_file, std::ostream &out, std::ostream &err);

// target_selection.h
struct ProjectSelection {
    std::vector<const Project *> projects;  // into the given projects, in their order, each once
    std::vector<std::string> problems;      // "unknown project '<name>'", each once, in the order given
};
// Every Project when names is empty.
ProjectSelection selectProjects(std::span<const std::string_view> names, std::span<const Project> projects);
```

- **Files:** those above, plus `src/notch/workspace_version.cc`, `tests/workspace_version_test.cc`
  and `tests/workspace_version_end_to_end_test.cc`.
- **Verify:** `notch run test` and `notch run lint` pass. Existing tests change only where they
  call `versionTag`, `releaseCommitMessage` or `commitsSince`.
- [x] Done

## Tasks

Every task: write tests first, use real files and git repositories (`TempDir`,
`TestRepository`), and build in your own worktree. The first configure there downloads toml++ and
GoogleTest. `notch run lint` must pass too. Exact messages are in the spec, and the spec's
Decisions settle what its Contract leaves open.

### A. Tag patterns load and print

- **Needs:** core
- **Owns:** `src/notch/project_rules.cc`, `src/notch/project_loader.cc`, `src/notch/project_printer.cc`,
  `tests/project_rules_test.cc`, `tests/project_loader_test.cc`, `tests/project_printer_test.cc`,
  `tests/project_command_test.cc`
- **Brief:** Three parts.
  - `isValidTagPattern`: `{version}` exactly once, and the allowed characters around it. Then
    fill in `1.2.0` and apply git's rules (`git help check-ref-format`) that those characters can
    still break: no leading `-`, no leading, trailing or double `/`, no `..`, no trailing `.`, and
    no part between slashes that starts with `.` or ends in `.lock`. Don't run git. Test every
    valid and invalid pattern of the acceptance criteria, plus `x.lock/{version}`, `a/.{version}`,
    `{version}.`, `a//{version}`, `{Version}` and `é{version}`. `@{version}` is valid.
  - The loader: accept `tag` in `[project]`, set `tag_pattern` and `sets_tag_pattern`, and report
    an invalid value at the value. Without the key, both keep their defaults.
  - The printer: `tag: <pattern>` right after `version:`, only when `sets_tag_pattern`, so also
    for an explicit `v{version}`.
- **Verify:** `notch run test -- -R '^Project(Rules|Loader|Printer|Command)'`
- [x] Done

### B. git knows nested Projects

- **Needs:** core
- **Owns:** `src/notch/git.cc`, `tests/git_test.cc`
- **Brief:** Two parts.
  - `nestedProjectFolders`: `git ls-files -z -- ':(glob)**/notch.toml'` in root lists paths relative
    to root. Leave out root's own file, duplicates (an unmerged index lists a path more than once)
    and folders inside another result, which also keeps the later command line short. Build paths
    from UTF-8, as `workTreeTop` does.
  - `commitsSince`: add `:(exclude,literal)<folder>` after `.` for each excluded folder, relative
    and with forward slashes. Keep the other options.

  Test: a commit that touches only an excluded folder, and one that touches both; root in a
  subfolder of the repository; an untracked, a staged and a removed `notch.toml`; a file called
  `my-notch.toml`; folder names with spaces, `[x]*` and non-ASCII letters; `libs/core` excluded
  while `libs/core2` counts; a separate repository in a subfolder, which must not be listed; `workTreeTop` from a
  subfolder, through a symlink, and outside a repository.
- **Verify:** `notch run test -- -R '^GitTest'`
- [x] Done

### C. One Project warns about its missing tag

- **Needs:** core
- **Owns:** `src/notch/version_steps.cc`, `tests/version_command_test.cc`,
  `tests/version_end_to_end_test.cc`, `tests/release_end_to_end_test.cc`
- **Brief:** Add the warning to `workOutVersion`: when the Tag pattern isn't `v{version}`, its tag
  for the current Version names no commit and `v<Version>` does, print both lines, each
  starting with `prefix`, before any skipped commit. Every commit still counts. Then prove Tag
  patterns for one Project in `version_command_test.cc`, setting `tag_pattern` by hand,
  since the loader is A's: counting from `core@1.2.0`, the commit message and annotated tag of
  a Release, the existing tag refusal, `no releasable commits since core@1.2.0`, the dry run, and
  the finishing command. For the warning: with and without `--dry-run`, with neither tag,
  with both, with `v1.2.0` on a tree, and gone after running the printed command. No existing
  test may change its expected output: that proves the default pattern.
- **Verify:** `notch run test -- -R '^(VersionCommand|VersionEndToEnd|ReleaseEndToEnd)'`
- [x] Done

### D. A Workspace run versions and releases several Projects

- **Needs:** core
- **Owns:** `src/notch/workspace_version.cc`, `tests/workspace_version_test.cc`
- **Brief:** Implement `runWorkspaceVersion` as the spec's eight steps, with the shared steps in
  `version_steps.h`. Don't copy code from them. If one doesn't fit, stop and report it.
  1. An empty `chosen` ends the run first, then `findGit`. Work out each Member's top folder
     with `workTreeTop`; two are in the same repository when these are equal.
  2. Steps 1 to 5 print every problem of the step, then return the first one's exit code. Catch
     `GitError` per Project or repository, not around the whole step.
  3. Step 3 runs `releaseRefusal` once per repository. Steps 4 and 5 go in Member order.
  4. Step 6 prints all Projects, then the `would` lines per repository.
  5. Before the first write, collect `fileUpdates` for every Project, also with `--release`.
     Without it, one `writeUpdates` call with `kRestore` covers the whole run.
  6. Step 8 goes per repository: `writeUpdates`, `commitUpdates`, `createTags`. Track the finished
     tags and the Projects without a release commit, for the two summary lines. They are
     printed only after a failure, when more than one repository was to be released.

  Build each `Workspace` by hand, with `tag_pattern` set. `TestRepository` can be created more than once
  in a test for several repositories; destroy them in reverse order. Cover every criterion
  under "Workspace runs" and "Workspace releases" and the first two under "Errors", except those that
  need `notch.toml` loading, nested Projects or the command line. Cover too:
  Members of two repositories interleaved in Member order; a repository with nothing to
  release between two others; three Members with one pattern; an unchosen Member outside any
  repository; one repository dirty and another without an answer from git; a write that fails in
  the second repository; a Project file that lost its Version. Use a `FileWriter` that throws
  for write failures and hooks for commit failures. `release_end_to_end_test.cc` shows how
  to make a tag fail.
- **Verify:** `notch run test -- -R '^WorkspaceVersionTest'`
- [x] Done

### E. The command line versions several Projects

- **Needs:** core
- **Owns:** `src/notch/cli.cc`, `src/notch/target_selection.cc`, `tests/cli_test.cc`,
  `tests/target_selection_test.cc`, `tests/workspace_command_test.cc`
- **Brief:** Implement `selectProjects`, then extend `runVersionSubcommand`:
  1. Parse left to right. An argument that starts with `-` is an option; any other must pass
     `isValidProjectName`. Then reject `--all` with names. Use the three messages of the spec and
     its help text.
  2. Without `--all` or names, continue exactly as today and never search for a Workspace.
  3. Otherwise load the Workspace with `loadWorkspaceFrom(workspaceSearchStart(file), err)` and no
     current Project. Print the problems of `selectProjects` as `notch: <problem>` and exit 2.
     Then read the date and call `runWorkspaceVersion` with `writeFileAtomically`.

  The usage message for a bad argument changes from spec 0004's, so existing assertions on it
  change; `extra` is now a valid name, so those tests need another argument or expect the
  missing Workspace. Test every usage error and option order, an empty argument, unknown names
  each once, no Workspace file for `--all` and for names (exit 3), `--file`, and plain `notch version`
  below a broken Workspace file. `runWorkspaceVersion` is a stub here that returns 4.
- **Verify:** `notch run test -- -R '^(Cli|TargetSelection|WorkspaceCommand)'`
- [x] Done

## Integration

- **Wires:** nothing new in `src/`: the tasks replace the stubs. Check that no stub is left, then
  write `tests/workspace_version_end_to_end_test.cc`, which drives `run()` on real folders and
  repositories, with one test per acceptance criterion that no task's test proves through
  the command line. It must cover what crosses tasks: a `tag` key read from `notch.toml`, nested
  Projects in plain and Workspace runs, the warning in a Workspace run, a Workspace root without
  a `notch.toml`, and running again after a rejected commit. Update `README.md` (a short section on
  versioning several projects), the "not built yet" line for Tag pattern and the "In code" lines
  of Release and Version tag in `GLOSSARY.md`, and the module map, flow and hazards in
  `ARCHITECTURE.md`.
- **Verify:** tick each criterion in the spec when its command passes:
  - Tag pattern: `notch run test -- -R '^(Project|Versioning|VersionCommand|VersionEndToEnd|ReleaseEndToEnd|WorkspaceVersion)'`
  - Commits that count: `notch run test -- -R '^(GitTest|WorkspaceVersionEndToEnd)'`
  - Workspace runs and releases: `notch run test -- -R '^WorkspaceVersion'`
  - Errors: `notch run test -- -R '^(Cli|TargetSelection|WorkspaceCommand|WorkspaceVersion)'`
  - Every earlier criterion: `notch run test` and `notch run lint`, everything green
  - Seen for real: `notch run dev -- --file <scratch workspace>/notch.toml version --all --release`,
    on a scratch Workspace with two Projects in one repository and one in another

  Windows and macOS are proven only by CI, once the branch is pushed.
- [ ] Done

## Deviations

- **Core:** `prefix` doesn't start every message. `cannot write`, `cannot restore` and
  `<tag> is committed but not tagged` start with plain `notch: `, as the spec has them;
  `ReleaseRepository::prefix` only starts the line of a failed git command.
- **Core:** the spec gives no text for a Project file that lost its Version in a Workspace run.
  It is `notch: <project>: <message>`, the spec's form for a problem about one Project.
- **D:** the spec leaves the order of the Projects in the "not released" line open. They are listed
  in the order their repositories would have been released.
