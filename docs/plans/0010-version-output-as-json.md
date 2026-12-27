# Plan: Version output as JSON

- **Spec:** [0010](../specs/0010-version-output-as-json.md)
- **Branch:** `feat/version-json`
- **Status:** In progress

## Tree

```
        ┌─► A  a plain run reports as JSON ─────┐
core ───┼─► B  a Workspace run reports as JSON ─┼─► integration
        └─► C  the command line takes --json ───┘
```

All three tasks need only the core, so they run in one wave.

## Core contract

The core holds the whole document: its types, the JSON writer and the rule for when it is printed. A
and B both need it to check their output, so it is complete here and not a stub. After the core,
notch behaves as before: `VersionOptions::json` exists, but nothing sets or reads it.

**Frozen files.** No task changes these:

- `CMakeLists.txt`, `tests/CMakeLists.txt`: register `version_report.cc`, `version_report_test.cc` and
  `version_json_end_to_end_test.cc`.
- `src/notch/version_report.h`, `src/notch/version_report.cc`, `tests/version_report_test.cc`: new, complete here.
- `src/notch/version_steps.h`, `src/notch/version_steps.cc`: `workOutVersion` fills the two new members of
  `PendingVersion`. No signature changes. The header says that `commitUpdates` and `createTags` print nothing
  to `out` when it discards what it gets, as `std::ostream(nullptr)` does.
- `src/notch/version_command.h`: `VersionOptions::json`, and in the comments of both entries what changes with it:
  the spec's "When there is a document" table.
- `src/notch/cli.h`: comments only, `--json` among the options of `version`.
- `tests/version_json_end_to_end_test.cc`: created with only its opening comment, for integration.

**Symbols.** Each gets a full contract comment in its header, taken from the spec.

```cpp
// version_command.h: VersionOptions gains
bool json = false;  // print the result as one JSON document instead of text

// version_steps.h: PendingVersion gains
Bump bump;                                // the level asked for, never kNone
std::vector<ConventionalCommit> commits;  // those in section, newest first; may be empty

// version_report.h: internal to notch_core
// One Project that gets a new Version.
struct ReportedProject {
    std::string name;
    std::string folder;            // as the document gives it
    std::string previous_version;
    PendingVersion pending;        // version, bump, tag, changelog, commits and bundles
    std::optional<std::string> release_commit;  // the full hash
    bool tagged = false;
};

struct VersionReport {
    std::vector<ReportedProject> projects;  // in Member order
};

// The entry for project before any Release. Works out folder from the current folder. Never throws
// for a current folder that can't be read: folder is then absolute.
ReportedProject reportedProject(const Project &project, const PendingVersion &pending);

// Prints report as the document: one line, ended with a newline.
void printVersionReport(const VersionReport &report, std::ostream &out);

// The steps of a run. They add every Project to report where the text output prints its
// "<old> -> <new>" lines, before the first write, and fill in release_commit and tagged
// as they release. Text goes to text_out. Returns the exit code.
using VersionRun = std::function<int(VersionReport &report, std::ostream &text_out)>;

// Calls steps and returns its exit code. Without options.json, text_out is out. With it, text_out
// discards everything, and the document is printed to out afterwards when the exit code is
// kExitOk or kExitNothingToRelease, or when options.release is set and report has a Project.
int runWithReport(const VersionOptions &options, std::ostream &out, const VersionRun &steps);
```

`folder` comes from `std::filesystem::relative`, which resolves symlinks on both sides, with the
`std::error_code` overload. When that fails or gives nothing, it is the absolute path. Convert it with
`generic_u8string`, not `string`, which isn't UTF-8 on Windows.

- **Tests here**, in `version_report_test.cc`, with exact expected text:
  - an empty report, and the spec's example;
  - null and present `scope`, `breaking_note` and `release_commit`; the three Bumps; two Projects;
  - every escape of the spec's Decisions, DEL, `é`, an emoji, and invalid UTF-8: a lone continuation byte, a sequence
    cut off by the end of the text or by an ASCII character, an overlong form, a surrogate, and one
    above U+10FFFF;
  - `folder` from the root itself, above, below and beside it, and through a symlink (not on Windows);
  - `runWithReport` with fake steps, for each row of the spec's table and without `json`.

  `version_command_test.cc` belongs to A, so the core tests `bump` and `commits` through `workOutVersion` in
  `version_report_test.cc` too.
- **Verify:** `notch run test` and `notch run lint` pass, and no existing test changed.
- [x] Done

## Tasks

Every task: write tests first, use real files and git repositories, and build in your own
worktree. The first configure there downloads toml++ and GoogleTest. `notch run lint` must pass too.
Header comments in frozen files are the contract; if one doesn't fit, stop and report it.
Without `json`, no output may change, so existing tests stay as they are unless the task says otherwise.
The tests have no JSON parser: compare with exact text.

### A. A plain run reports as JSON

- **Needs:** core
- **Owns:** `src/notch/version_command.cc`, `tests/version_command_test.cc`
- **Brief:** Run `runVersionSteps` through `runWithReport` in `runVersion`. A `GitError` must still be printed and
  give `kExitGit`, with no document. Add the Project to the report where `<old> -> <new>` is printed, set
  `release_commit` after `commitUpdates` and `tagged` after `createTags`.

  Test with `json`: a `feat`, where the files are the same as without it and `changelog` is the text added to
  `CHANGELOG.md`; `major`, `minor` and `patch`, and `1.0.0-rc.1` with a `fix`; `docs` and `chore` commits, and one that isn't
  a Conventional Commit; a Tag pattern; a bundler without commits of its own, through
  `VersionCommandWorkspaceTest`; nothing to release; a dry run with and without `release`, which changes nothing. For
  Releases: success, a rejected commit (5), a failed tag (5), a Changelog that can't be written
  (6), and a Project file that lost its Version (3). Without a document: outside a repository (5), a
  refused Release (7), and without `release` a failed write (6) and a lost Version (3). `err` must equal that of
  the same run without `json`, once for a dry run with a skipped commit and once for a failed tag.
- **Verify:** `notch run test -- -R '^(VersionCommand|VersionEndToEnd|ReleaseEndToEnd|RelationshipsEndToEnd)'`
- [x] Done

### B. A Workspace run reports as JSON

- **Needs:** core
- **Owns:** `src/notch/workspace_version.cc`, `tests/workspace_version_test.cc`
- **Brief:** Run the body of `runWorkspaceVersion` through `runWithReport`. Add the Projects to the report, in
  Member order, where `printVersions` is called. `releaseRepository` then records the commit for each
  Project of its repository, and `tagged` for the first `created` of them. Repositories are released in their own
  order, so find entries by Project and not by position.

  Test with `json`: Projects in Member order with one left out that has nothing to release; named Projects;
  no Projects chosen; nothing to release; a bundler without commits of its own; a dry run with and without
  `release`. For Releases: two Projects in one repository with one hash; a bundler first in Member
  order whose repository is released last; a commit rejected in the second of three repositories, which gives hash and
  true, then twice null and false (5); the second of two tags failing, which gives the hash twice, then true
  and false (5); a Changelog that can't be written in the second repository (6); and a file that can't be read
  before the first write (6). Without a document: a shared Tag pattern (3), a refused Release (7), and
  without `release` a failed write (6). `err`, summary lines included, must equal that of the same
  run without `json`.
- **Verify:** `notch run test -- -R '^(WorkspaceVersion|RelationshipsEndToEnd)'`
- [x] Done

### C. The command line takes `--json`

- **Needs:** core
- **Owns:** `src/notch/cli.cc`, `tests/cli_test.cc`, `tests/workspace_command_test.cc`
- **Brief:** Set `VersionOptions::json` in `parseVersionRequest`, once, in any place. Change the usage text and the message for
  an unknown or repeated option to the spec's Contract, and the existing tests that hold the old
  ones. A and B run in parallel, so don't assert a document: prove that `--json` is accepted by what
  follows, such as exit 3 for an invalid Project file. Test `--json` before and after each other option and
  names, `--json --json`, `--foo` after `--json`, and that stdout is empty for each usage error and for an
  invalid Project file.
- **Verify:** `notch run test -- -R '^(Cli|WorkspaceCommand)'`
- [x] Done

## Integration

- **Wires:** nothing new in `src/`. Write `tests/version_json_end_to_end_test.cc`, suite `VersionJsonEndToEndTest`, on
  `WorkspaceFolderTest`, which drives `run()` with `--json`. It covers what crosses tasks: a plain and an `--all`
  run with their files; options and names in several orders; `folder` from the Project root, the Workspace
  root, a sibling folder, a folder below, and with `--file`; `release_commit` against what the tag points to;
  warnings and notices on stderr; and a commit subject with every special character and an invalid byte, made
  with `git commit -F` (the invalid byte not on Windows).

  Update `README.md` with a short section on `--json` in CI that handles exit 4, linking to the spec. Update
  `ARCHITECTURE.md`: the module map, the version flow, and the hazard about CI and CLI output, since
  the keys of the document are now an interface too.
- **Verify:** tick each criterion in the spec when its command passes:
  - Command line: `notch run test -- -R '^(Cli|WorkspaceCommand|VersionJsonEndToEnd)'`
  - The document and Folder: `notch run test -- -R '^(VersionReport|VersionCommand|VersionJsonEndToEnd)'`
  - Workspace runs, Releases and Errors: `notch run test -- -R '^(VersionCommand|WorkspaceVersion|VersionJsonEndToEnd)'`
  - Every earlier criterion: `notch run test` and `notch run lint`, everything green
  - Seen for real, with a real JSON parser: in a scratch Workspace, run both `sh` examples from the spec with the built
    `notch`, and compare the special characters that `jq` gives back with the commit. Also run
    the README's example.

  Windows and macOS are proven only by CI, once the branch is pushed.
- [x] Done

## Deviations

- **Integration:** `git commit -F` alone can't make a subject with an invalid byte, because git takes it for
  Latin-1 and converts it. The test sets `i18n.commitEncoding` to `unknown` first, so git keeps the raw byte.
