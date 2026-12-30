# Plan: Private Projects

- **Spec:** [0017](../specs/0017-private-projects.md)
- **Branch:** `feat/private-projects`
- **Status:** In progress

## Tree

```
core ─┬─► A. Workspace problems ───────┐
      ├─► B. Selection and CLI ────────┼─► integration
      ├─► C. Versioning a Workspace ───┤
      └─► D. README ───────────────────┘
```

The Project file's own rules are in the core, because the tests of A and B load private Projects from files.

## Core contract

**Frozen files.** No task edits these:

| File | Change |
|------|--------|
| `src/notch/project.h` | `constexpr std::string_view kPrivateVersion = "private"`. `bool Project::isPrivate() const`, inline: whether `version` is exactly that. `Project::version` then holds `private` as written, so both printers print it without a change. The comments of `version`, `tag_pattern`, `bundles` and `loadProject` get the new value, the three problems, and what holds for a private Project: no `bundles`, and `sets_tag_pattern` is false. |
| `src/notch/project_loader.cc` | The first table under "File format", complete; see below. |
| `src/notch/workspace.h` | Comments only: no `bundles` or `uses` of a loaded Workspace names a private Project, and the two new messages in stage 4 of `loadWorkspace`. |
| `src/notch/target_selection.h` | `std::string privateProjectProblem(const Project &project)`: `project '<name>' is private and has no version`, without the `notch: ` prefix. Declared here, defined by B. Comments: `ProjectSelection::projects` never holds a private Project, `problems` has this message for one that was named, once and in the order of the names, and without names private Projects are left out silently. |
| `src/notch/version_command.h` | Comments only: `project` and `chosen` are never private; the two messages when `chosen` is empty (no Members, or only private ones); private Members don't count in step 1, and git isn't asked about them. |
| `src/notch/chosen_versions.h` | Comments only: no `chosen` is private; a private Project can be the `<project>` of notice 3, never the `<name>` of any notice. |

In `readProjectTable`, once the Version is read:

- `version` is valid when `isValidVersion` accepts it or it equals `kPrivateVersion`. `isValidVersion` itself doesn't change.
- `project.version` gets its own message, with `, or 'private'`. The one for `bundles` stays that of spec 0009.
- In a private Project, `tag` and `bundles` give their problem at the **key** (`table.find(...)->first.source()`), and
  their value isn't read at all, so a wrong type or a bad entry adds nothing. `uses` is read as always, also its check for a
  name that is in both tables.

Tests, finished here:

- `tests/project_test.cc`: `isPrivate`, also for `Private`, `private ` and an empty Version.
- `tests/project_loader_test.cc`: every row of the table; the values `""`, `"Private"`, `"private "` and `"1.2"`; a missing
  `version`; `tag` and `bundles` with a valid value, a wrong type and, for `bundles`, empty; several problems at once; `private` in
  `bundles` of a versioned Project; a private Project with `uses`, `inputs` and Targets.
- `tests/project_printer_test.cc`: `version: private`.
- `tests/project_command_test.cc`: only the longer message for an invalid `project.version`.

**Verify:** `notch run test lint`: no warnings, and everything passes. Outside the new tests, only the expected message for an
invalid `project.version` changed, in `project_loader_test.cc` and `project_command_test.cc`.

- [ ] Done

## Tasks

Every task: follow `CODING_STANDARDS.md`, write tests first, and read the header contract of the module as well as the
spec, including its Decisions. Messages use the exact texts of the spec. **Verify** also includes `notch run test lint`
for each task.

### A. The Workspace refuses relationships with a private Project

- **Needs:** core
- **Owns:** `src/notch/workspace_loader.cc`, `tests/workspace_loader_test.cc`, `tests/workspace_printer_test.cc`
- **Brief:** The second table under "File format". In stage 4 (`checkReferences`), `addUnknownProjects` already goes through
  `bundles` and `uses` of every Member: also report an entry whose Project exists but is private, at the entry's key. Rename
  the function to fit. The problems sort by position with the others of that file, and those of all Members are reported.
  - Test both tables, next to an unknown name in the same file, and over two Members. Test what stays allowed: a private Project
    that `uses` a versioned one, `depends_on` a Target of a private Project, and `@contracts` in `inputs`.
  - In `workspace_printer_test.cc`, test the aligned columns of the spec's example. The printer itself needs no change; if the
    test shows that it does, report that.
- **Verify:** `notch run test -- -R 'WorkspaceLoaderTest|WorkspacePrinter'`
- [ ] Done

### B. A private Project can't be versioned directly

- **Needs:** core
- **Owns:** `src/notch/target_selection.cc`, `src/notch/cli.cc`, `tests/target_selection_test.cc`, `tests/workspace_command_test.cc`
- **Brief:** The first two rows under "Command line".
  - `target_selection.cc`: define `privateProjectProblem`. `selectProjects` leaves out private Projects without names. With names, a
    private one is a problem, in one pass with the unknown names so that the order given is kept, each message once.
    `runChosenVersions` in `cli.cc` already prints problems and exits 2.
  - `cli.cc`: in `runProjectVersion`, right after the Project is loaded, a private one prints `notch: ` and
    `privateProjectProblem` and returns `kExitProject`. That comes before the search for the Workspace, the date and git.
  - Test in `workspace_command_test.cc`: plain `notch version` in a private Project outside a git repository, below a broken
    Workspace file, and with `uses` but no Workspace file, which gives no warning; `notch version api contracts` and with an
    unknown name; each with `--json`, `--dry-run` and `--release`, an empty stdout and unchanged files.
  - `--all` with a private Member next to a versioned one can still fail on a shared Tag pattern until C is there. Leave
    that to C and integration.
- **Verify:** `notch run test -- -R 'TargetSelection|WorkspaceCommandTest'`
- [ ] Done

### C. A Workspace run passes over private Members

- **Needs:** core
- **Owns:** `src/notch/workspace_version.cc`, `tests/workspace_version_test.cc`, `tests/chosen_versions_test.cc`
- **Brief:** The last two rows under "Command line", in `runWorkspaceVersion`, which gets no private Project in `chosen`.
  - `findWorkTrees` skips private Members. `checkTagPatterns` passes over a Member without a top folder, so they then never
    share a Tag pattern, and git isn't asked about them. Update the comment of `WorkTrees`.
  - `runSteps`: when `chosen` is empty, print `the workspace has no projects` without Members and `every project of the workspace
    is private` otherwise. Both return `kExitNothingToRelease` before git is looked for. `runWithReport` then gives `{"projects":[]}`.
  - `chosen_versions.cc` needs no change: private Projects are never chosen, bundled or used.
  - Test in `workspace_version_test.cc`: two private Members and a versioned one, all with the default Tag pattern, in one
    repository; two versioned ones that share a pattern still fail next to a private one; a private Member in no repository; only
    private Members, as text, as JSON and without git on the `PATH`.
  - Test in `chosen_versions_test.cc`: a private Project with `uses.api = "1"` gives the warning when `api` goes to 2.0.0.
- **Verify:** `notch run test -- -R 'WorkspaceVersionTest|WorkspaceVersionJsonTest|ChosenVersionsTest'`
- [ ] Done

### D. The README explains private Projects

- **Needs:** core
- **Owns:** `README.md`
- **Brief:** A short subsection "Projects that are never released" after "Projects that rely on each other", in the style around
  it. Show `contracts` with `version = "private"`. Say that its targets and shared inputs work as always; that `notch version --all`
  leaves it out and that versioning it by name is an error; that its changes don't release the projects that ship it, and that a
  package whose changes should do that needs a version and an entry in their `bundles`. Say that it can have `uses`, but no `tag` or
  `bundles`, and that no project can name it in `bundles` or `uses`. Link spec 0017.
- **Verify:** read against the spec; every TOML example is valid by its rules.
- [ ] Done

## Integration

- **Wires:** nothing is left to connect in the code. Write `tests/private_projects_end_to_end_test.cc` with
  `WorkspaceFolderTest` of `workspace_test_support.h`, and register it in `tests/CMakeLists.txt`. Its `projectFileText` always writes
  a `tag`, so write private Project files without it. Update `ARCHITECTURE.md`: `project.h`, `target_selection.h`,
  `workspace_version.cc`, the hazard that `Project::version` can be `private` so ask `isPrivate` first, and the "Verified against"
  line. Add `Project::isPrivate` to "In code" of Private Project in `GLOSSARY.md`. Tick the criteria in the spec.
- **Verify:** `notch run test lint`, and for the acceptance criteria:

| Criteria | Proof |
|----------|-------|
| `private` loads, other values don't, `version` is required | `notch run test -- -R ProjectLoaderTest` |
| Every problem of the two tables, several at once | `-R 'ProjectLoaderTest\|WorkspaceLoaderTest'` for every row; `-R PrivateProjectsEndToEndTest`: one from each table with exit 3 |
| `contracts = "private"` in `bundles` | `-R ProjectLoaderTest` |
| `notch run` with a private Project | `-R PrivateProjectsEndToEndTest`: its own Target, as a Dependency of `api`, with `--all`, and `@contracts` in the `inputs` of `api`, where a change in `contracts` runs the Target again |
| `notch project` and `notch workspace` | `-R PrivateProjectsEndToEndTest`: the output of both |
| `notch version` in one, or naming one | `-R WorkspaceCommandTest` |
| `--all` with two private Projects and the default Tag pattern | `-R PrivateProjectsEndToEndTest`: also with `--release`, and the files of the private ones unchanged |
| A private Member in no git repository | `-R PrivateProjectsEndToEndTest` |
| A `feat` in `contracts` only, and in both | `-R PrivateProjectsEndToEndTest`: next to `api` and in its folder, with exit 4 and with a Bump |
| Only private Members | `-R PrivateProjectsEndToEndTest`: as text and with `--json` |
| `e2e` uses `api` | `-R PrivateProjectsEndToEndTest`: the warning on the way to 2.0.0 |
| Specs 0008, 0009 and 0010 still hold | the full suite, where `git diff develop -- tests` changes no existing expectation but the message for an invalid `project.version` |
| README | read it against the spec, and run its example with `build/debug/notch` in a temporary folder |

- [ ] Done

## Deviations

