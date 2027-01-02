# Plan: Main Project

- **Spec:** [0018](../specs/0018-main-project.md)
- **Branch:** `feat/main-project`
- **Status:** In progress

## Tree

```
core ─┬─► A. Printing ──────────────┐
      ├─► B. Two Main Projects ─────┼─► integration
      └─► C. README ────────────────┘
```

The JSON key is in the core: it is a few lines, but it changes the expected documents in four test files, one of which B
also needs.

## Core contract

**Frozen files.** No task edits these:

| File | Change |
|------|--------|
| `src/notch/project.h` | `bool is_main = false` in `Project`, after `sets_tag_pattern`: whether the Project file has `main = true`; never true in a private Project that `loadProject` returned. The comment of `loadProject` gets spec 0018, the two problems, and what holds for a private Project. |
| `src/notch/project_loader.cc` | The table under "File format", complete; see below. |
| `src/notch/version_report.h`, `version_report.cc` | `bool is_main = false` in `ReportedProject`, after `pending`. `reportedProject` copies it, and `printVersionReport` prints it as the boolean `"main"`, right after `"tag"`. Both comments say so. |
| `src/notch/version_command.h` | Comments only: step 1 of `runWorkspaceVersion` gets the second check, its message, and that all problems with Tag patterns come before it. |
| `src/notch/project_printer.h`, `workspace_printer.h` | Comments only: the `main: true` line, and `main` as the first item in the parentheses. |
| `src/notch/cli.h` | Comments only: two Main Projects in one repository, next to the shared Tag pattern, at `kExitProject` and `run`. |

In `readProjectTable`:

- Add `main` to the known keys.
- In a private Project, `rejectInPrivateProject` with the reason `no releases`, between `tag` and `bundles`. The value isn't read.
- Otherwise `readVersioningKeys` reads it between `tag` and `bundles`. Use `as_boolean()` on the node, not `value<bool>()`,
  which also accepts `1`. Anything else gives `main must be true or false` at the value.

Tests, finished here:

- `tests/project_loader_test.cc`: `true`, `false` and no key; `"true"`, `1` and an array, each at the value; `true`, `false`
  and `"x"` in a private Project, each with only the message at the key; `main` between `tag` and `bundles` when all three are wrong.
- `tests/version_report_test.cc`: `"main":false` in every expected document, a marked Project, and `reportedProject` copying the mark.
- `tests/version_command_test.cc`, `tests/version_json_end_to_end_test.cc`, `tests/workspace_version_test.cc`: `"main":false` in
  the text their helpers expect. The helper in `workspace_version_test.cc` also gets a member `bool main = false` that it
  prints, for B. That file is B's once the core is done.

**Verify:** `notch run test lint`: no warnings, and everything passes. In existing tests, only the new key in the JSON changed.

- [x] Done

## Tasks

Every task: follow `CODING_STANDARDS.md`, write tests first, and read the header contract of the module as well as the
spec, including its Decisions. Messages use the exact texts of the spec. **Verify** also includes `notch run test lint`
for each task.

### A. Both reports show the Main Project

- **Needs:** core
- **Owns:** `src/notch/project_printer.cc`, `src/notch/workspace_printer.cc`, `tests/project_printer_test.cc`, `tests/workspace_printer_test.cc`
- **Brief:** "`notch project`" and "`notch workspace`" under "Command line".
  - `printProject`: `main: true` when `is_main`, after the `tag` line and before `description`. Nothing otherwise.
  - `workspace_printer.cc`: `relationshipSuffix` puts `main` first, joined with `; ` to the relationships, and is empty only
    without all three. Rename it to fit, and update its comment.
  - Test `main: true` with and without `tag` and a description. For the Workspace, test the three lines of the spec's example, `main`
    with only `bundles` and with only `uses`, and that the lines of other Projects stay the same.
- **Verify:** `notch run test -- -R 'ProjectPrinterTest|WorkspacePrinterTest'`
- [ ] Done

### B. Two Main Projects in one repository are refused

- **Needs:** core
- **Owns:** `src/notch/workspace_version.cc`, `tests/workspace_version_test.cc`
- **Brief:** "Two Main Projects" under "Command line", as a second check in step 1 of `runSteps`.
  - Like `checkTagPatterns`, go through all Members in Member order, and pass over those without a top folder or outside
    `repositories`. Keep the first marked Member of each repository, and report each later one against it with `kExitProject`.
  - Always run both checks, Tag patterns first, and only then stop. Share the filter on repositories instead of copying it.
  - Test in `WorkspaceVersionTest`: two marked Members with `--all` and with only a third one chosen; three marked ones, which give two
    lines; a shared Tag pattern as well, which gives both messages in order; marked Members in two repositories, also when each
    has two; two marked ones in a repository of no chosen Project, which is fine; one marked next to unmarked ones.
    For the refusals, also with `kDryRun` and `kRelease`: empty stdout and an unchanged `snapshot`.
  - Test in `WorkspaceVersionJsonTest`: no document for two marked Members; a marked and an unmarked one with `kWrite`, `kDryRun`
    and `kRelease`; only the unmarked one has something to release; one marked in each of two repositories.
  - Members in these tests are built by hand, so set `is_main` on the `Project`. Loading it from a file is for integration.
- **Verify:** `notch run test -- -R 'WorkspaceVersionTest|WorkspaceVersionJsonTest'`
- [ ] Done

### C. The README explains the Main Project

- **Needs:** core
- **Owns:** `README.md`
- **Brief:** A short subsection "The main project" after "Projects that are never released", in the style around it.
  Show `main = true` in a Project file. Say that a repository can have one, that `notch version` with `--all` or names refuses two,
  that a private project can't be it, and that it changes no version, tag or changelog. Say that notch publishes nothing
  itself: CI reads `main` from `--json` and decides which release becomes the latest, with the `jq` line of the spec and its
  output. When the main project isn't in the document, CI should leave the latest release as it was. Say that CI needs a notch
  that knows the key, since an older one reports it as unknown. Link spec 0018 and "Versioning in CI".
- **Verify:** read against the spec; every TOML example is valid by its rules, and the `jq` line gives the output shown.
- [ ] Done

## Integration

- **Wires:** nothing is left to connect in the code. Write `tests/main_project_end_to_end_test.cc` with `WorkspaceFolderTest` of
  `workspace_test_support.h`, and register it in `tests/CMakeLists.txt`. `projectFileText` ends in the `[project]` table, so
  `main = true` can follow it. Update `ARCHITECTURE.md`: `version_command.h`, the hazard that only a Workspace run notices a
  shared Tag pattern, which now also holds for two Main Projects, and the "Verified against" line. Add `Project::is_main` to "In code" of
  Main Project in `GLOSSARY.md`. Tick the criteria in the spec.
- **Verify:** `notch run test lint`, and for the acceptance criteria:

| Criteria | Proof |
|----------|-------|
| `true`, `false` and no key load | `notch run test -- -R ProjectLoaderTest` |
| Wrong values, and `main` in a private Project | `-R ProjectLoaderTest` for every row; `-R MainProjectEndToEndTest`: one of each with exit 3 |
| `notch project` and `notch workspace` | `-R 'ProjectPrinterTest\|WorkspacePrinterTest'`; `-R MainProjectEndToEndTest`: the output of both, from files |
| `--all --json` with `axon` and `cursor`, also with `--dry-run` and `--release` | `-R 'WorkspaceVersionJsonTest\|MainProjectEndToEndTest'` |
| Only `cursor` has something to release | `-R 'WorkspaceVersionJsonTest\|MainProjectEndToEndTest'` |
| Plain `notch version --json`, marked and not | `-R MainProjectEndToEndTest`: without a Workspace file |
| Two marked Members with `--all` and with the name of a third | `-R 'WorkspaceVersionTest\|WorkspaceVersionJsonTest'`; `-R MainProjectEndToEndTest`: exit 3, an empty stdout and an unchanged `snapshot`, also with `--json` and `--release` |
| Three marked Members, and a shared Tag pattern as well | `-R WorkspaceVersionTest` |
| Marked Members in different repositories | `-R 'WorkspaceVersionTest\|WorkspaceVersionJsonTest'` |
| `notch run --all`, `notch workspace` and plain `notch version` with two marked | `-R MainProjectEndToEndTest` |
| Without `--json` nothing changes | `-R MainProjectEndToEndTest`: the same repository versioned with and without the key gives the same output, Versions, Changelogs and tag names |
| Earlier specs still hold | the full suite, where `git diff develop -- tests` changes no existing expectation but the new key in the JSON |
| README | read it against the spec, and run its example with `build/debug/notch` in a temporary folder |

- [ ] Done

## Deviations
