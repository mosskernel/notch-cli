# Plan: Up-to-date Targets

- **Spec:** [0013](../specs/0013-up-to-date-targets.md)
- **Branch:** `feat/up-to-date-targets`
- **Status:** In progress

## Tree

```
core ─┬─► A. SHA-256 ───────┐
      ├─► B. Input files ───┴─► F. Work out Fingerprints ─┐
      ├─► C. Store Fingerprints ──────────────────────────┤
      ├─► D. Parallel run ────────────────────────────────┴─► H. Runs ─┐
      ├─► E. Project file ─► G. Command line ──────────────────────────┼─► integration
      └─► I. README ───────────────────────────────────────────────────┘
```

Waves: A B C D E I, then F G, then H, then integration.

## Core contract

Every declaration gets a full contract comment, as in the existing headers. Stubs compile, link and
behave as today: no Target is ever up to date.

**Complete in the core**, with tests, since they are small and shared:

- `src/notch/project.h`: `struct PathEntry { std::string text; int line = 0; int column = 0; }`, where text
  is as written, `!` included. `Target` gets, last and with `= {}`, so that existing initializers compile:
  `std::vector<PathEntry> inputs`, `std::vector<std::string> inputs_env`, `std::vector<PathEntry> outputs`.
  The comment of `loadProject` gets the problems of the spec's table.
- `src/notch/entry_path.h`, `.cc`, `tests/entry_path_test.cc`: the text rules for paths, without disk access.
  - `std::filesystem::path resolveEntry(const std::filesystem::path &root, std::string_view entry)`: the
    absolute, lexically normal path of an entry without its `!`, with no trailing separator. UTF-8 in.
  - `bool isSameOrInside(const std::filesystem::path &path, const std::filesystem::path &folder)`:
    part by part, so `dist2` isn't inside `dist`. Both are results of `resolveEntry` or normal paths.
  - `std::string relativeText(const std::filesystem::path &path, const std::filesystem::path &root)`: UTF-8
    with `/`, also with `..`.
- `src/notch/step_report.h`, `.cc`, `tests/step_report_test.cc`: `writeUpToDate(log, shown_name)`,
  `writeUnmatchedInput(log, shown_name, entry)`, `writeUnreadableInput(log, shown_name, path, reason)`,
  `writeStoreProblem(log, path, reason)`. The exact lines are in the spec's **Output**.
- `src/notch/runner.h`, `src/notch/run_order.cc`, `tests/run_order_test.cc`: `RunOptions::force = false`, and
  `std::vector<QualifiedName> ownDependencies(std::span<const Project> projects, const QualifiedName &target)`:
  what the `depends_on` of that one Target stands for, as Targets with Steps, each once. It uses the
  existing `WaitsForWalk`. The comment of `runTargets` describes up-to-date Targets.

**Declared in the core, with a stub `.cc` and an empty test file** that a task then owns:

- `src/notch/sha256.h`: `using Sha256Digest = std::array<std::uint8_t, 32>`; `class Sha256` with
  `void update(std::string_view bytes)` and `Sha256Digest finish()`, after which it isn't used again.
- `src/notch/input_files.h`:
  - `struct InputFile { std::filesystem::path file; std::string name; std::optional<std::string> link; }`: the
    absolute path, its `relativeText`, and the path held by a symlink that counts as such.
  - `struct UnreadableInput { std::string path; std::string reason; }`
  - `struct InputFiles { std::vector<InputFile> files; std::vector<std::string> unmatched; std::optional<UnreadableInput> unreadable; }`:
    files sorted by name, each once; unmatched in the order of `inputs`; both empty when unreadable is set.
  - `InputFiles findInputFiles(const std::filesystem::path &root, std::span<const PathEntry> inputs, std::span<const PathEntry> outputs)`
- `src/notch/fingerprint.h`, the only module that knows `.notch/`:
  - `using Fingerprint = Sha256Digest`; `struct DependencyFingerprint { QualifiedName name; Fingerprint fingerprint; }`
  - `struct FingerprintResult { std::optional<Fingerprint> fingerprint; std::vector<std::string> unmatched; std::optional<UnreadableInput> unreadable; }`
  - `FingerprintResult fingerprintOf(const std::filesystem::path &root, const Target &target, std::span<const std::string> args, ShellKind shell, std::span<const DependencyFingerprint> dependencies)`,
    for a Target with `inputs` whose Dependencies all have one. In `fingerprint.cc`.
  - `struct StoreProblem { std::filesystem::path path; std::string reason; }`
  - `bool isUpToDate(root, const Target &target, const Fingerprint &fingerprint)`: equals the stored one, and
    every Output exists. `std::optional<StoreProblem> storeFingerprint(root, std::string_view target_name, const Fingerprint &)`
    and `std::optional<StoreProblem> removeFingerprint(root, std::string_view target_name)`. In `fingerprint_store.cc`.
- `src/notch/target_check.h`, header only: what both ways to run ask and tell.
  - `enum class TargetTurn { kRun, kUpToDate }`
  - `class TargetCheck`, abstract: `virtual TargetTurn begin(const Target &target) = 0` when a Target's turn comes,
    before its first Step; `virtual void finish(const Target &target, bool succeeded) = 0`, exactly once for
    each `begin` that gave `kRun`, however the Target ends. Both write their own lines to the log and flush
    it, the up-to-date line included, and throw nothing but `std::bad_alloc`.
- `src/notch/up_to_date_check.h`: `class UpToDateCheck : public TargetCheck`, one per run.
  - `struct CheckedTarget { QualifiedName name; std::string shown_name; const Project *project; const Target *target; std::span<const std::string> args; std::vector<QualifiedName> dependencies; }`
  - `UpToDateCheck(std::vector<CheckedTarget> targets, bool force, ShellKind shell, std::ostream &log)`. The
    stub gives `kRun` and does nothing in `finish`.
- `src/notch/outside_entries.h`: `std::vector<Diagnostic> findOutsideEntries(std::span<const Project> projects, std::span<const QualifiedName> targets)`:
  the problems of the spec's **Outside the Project**, for every Target in the Run order.
- `src/notch/parallel_run.h`: `runParallel` gets `TargetCheck &check` after `options`. Its comment says when
  `begin` and `finish` are called (see task D). `parallel_run.cc` accepts it unused, `runner.cc` passes an
  `UpToDateCheck`, and the calls in `tests/parallel_run_test.cc` and
  `tests/process_group_windows_test.cc` pass an `AlwaysRun`.
- `tests/target_check_test_support.h`: `AlwaysRun`, and `RecordingCheck`, a fake that is told which Targets are up
  to date and records every call in order.
- `CMakeLists.txt` and `tests/CMakeLists.txt`: every new `.cc` of the core and of the tasks, and
  `tests/up_to_date_end_to_end_test.cc`.

- **Files:** all of the above.
- **Verify:** `notch run build && notch run test -- -j 8 && notch run lint`; all existing tests pass.
- [x] Done

## Tasks

### A. SHA-256 of bytes that come in pieces

- **Needs:** core
- **Owns:** `src/notch/sha256.cc`, `tests/sha256_test.cc`
- **Brief:** Implement FIPS 180-4 in portable C++20 behind `sha256.h`, without platform code or
  dependence on byte order. Don't collect the input: process blocks of 64 bytes as they come. Test
  the published vectors, the empty input, 55, 56, 63, 64 and 65 bytes, a million times `a`, and one
  input in pieces of different sizes, also empty ones. Get expected values from the standard or
  `sha256sum`, not from the implementation.
- **Verify:** `notch run build && notch run test -- -R Sha256`
- [x] Done

### B. Find the Inputs of a Target

- **Needs:** core
- **Owns:** `src/notch/input_files.cc`, `tests/input_files_test.cc`
- **Brief:** Implement `findInputFiles` by the spec's **Paths and patterns** and its Decisions. The loader has
  validated the entries.
  - Work with absolute, resolved paths for inclusions, exclusions and Outputs, so that `../api/src/a`
    and `src/a` are one file. The parts that come from the root are literal, also when a folder there has a
    `*` in its name.
  - Walk from the literal start of each entry, not from the root. Don't open a folder that is
    excluded as a whole, by `!secret` or `!secret/**`, that is an own Output, or is named `.git` or `.notch`.
  - A literal part is looked up directly, then its spelling is checked in the folder's listing. When the
    folder can be entered but not listed, take it as written.
  - Tell "not there" (missing, or a file where a folder is needed) from "can't be read" (any other error).
    A symlink loop counts as a broken symlink. Only names decide the order, never the order on disk.
  - Never throw a `filesystem_error`; use `std::error_code`. A name on Windows that isn't valid
    Unicode counts as unreadable. Compare names in native form, as `workspace_members.cc` does; don't change
    that module, since `*` treats hidden files differently there.
  - Test every criterion under **Patterns** that needs no run, and a symlink to the own parent folder. Tests
    with symlinks or permissions skip where those can't be made, as when the tests run as root.
- **Verify:** `notch run build && notch run test -- -R InputFiles`
- [x] Done

### C. Store and compare Fingerprints

- **Needs:** core
- **Owns:** `src/notch/fingerprint_store.cc`, `tests/fingerprint_store_test.cc`
- **Brief:** Implement `isUpToDate`, `storeFingerprint` and `removeFingerprint` by the spec's **Storage**.
  - One file per Target in `<root>/.notch/`, whose name works on Windows for `test:unit` and `con`; a fixed
    prefix avoids reserved names, and names of different Targets never collide.
  - The content has a recognizable format, and anything that isn't exactly that counts as none, silently.
  - `storeFingerprint` creates `.notch/` and a `.gitignore` with `*` when missing, and writes with
    `writeFileAtomically`. `removeFingerprint` never creates anything, and a file or folder that isn't
    there is no problem.
  - Outputs are found with `resolveEntry`. An empty folder exists; a broken symlink doesn't.
  - Turn every file error into a `StoreProblem`; nothing but `std::bad_alloc` escapes.
- **Verify:** `notch run build && notch run test -- -R FingerprintStore`
- [x] Done

### D. Up-to-date Targets in `runParallel`

- **Needs:** core
- **Owns:** `src/notch/parallel_run.cc`, `tests/parallel_run_test.cc`
- **Brief:** Call `check` as `target_check.h` says, tested with `RecordingCheck`.
  - When a stage is ready and a Job is free, call `begin` for all its Targets in order, then start those that
    gave `kRun`. The others have succeeded. A stage without any to start takes no Job, and can make later
    stages ready in the same pass. `endTarget` counts `unfinished` down, so don't use that as the size
    of the stage any more. Look at the streams after each `begin`, since it writes lines.
  - `finish(target, true)` comes right after the last Step succeeded, before stages that wait for it are looked at.
    `finish(target, false)` comes right after a failure. A Target that a stop ended gets it once everything
    has stopped, before notch returns or ends by a signal. That includes one that began but never started.
  - The stopping line doesn't name Targets that are up to date.
  - When the `ProcessGroup` can't be set up, neither is called.
  - A run in which everything is up to date gives `kExitOk`, with `-j 1` and more, in the order of the stages.
- **Verify:** `notch run build && notch run test -- -R Parallel`
- [x] Done

### E. The new keys in the Project file

- **Needs:** core
- **Owns:** `src/notch/project_loader.cc`, `src/notch/project_rules.h`, `src/notch/project_rules.cc`,
  `tests/project_loader_test.cc`, `tests/project_rules_test.cc`
- **Brief:** Read and validate `inputs`, `inputs_env` and `outputs` by the table under **File format** and the
  Decisions, with positions. The value rules go in `project_rules`. A `..` may come after `.` parts, but
  not after another part. Whether an Output holds the whole Project is
  `isSameOrInside(project.root, resolveEntry(project.root, entry))`, so `../<own folder>` counts too. The
  problem about only `!` entries comes on top of those of the entries. Next to `parallel`, values are
  still checked, as for `cwd` and `env`. Test every row of the table, and what is accepted: `outputs = []`,
  `inputs_env = []` next to `inputs`, `outputs` alone, `.` and `..` as an Input.
- **Verify:** `notch run build && notch run test -- -R 'ProjectLoader|ProjectRules'`
- [x] Done

### F. Work out a Fingerprint

- **Needs:** A, B
- **Owns:** `src/notch/fingerprint.cc`, `tests/fingerprint_test.cc`
- **Brief:** Implement `fingerprintOf` over exactly the list under **Fingerprint** in the spec.
  - Different declarations must never give the same bytes: put a length or count in front of everything of
    varying size, and a tag that tells a file from a symlink and an unset variable from an empty one. Start
    with the format number.
  - Read files in pieces, and hash each file on its own first, so that its size needn't be known. A file
    that can't be read, also because it is gone by now, gives `unreadable`. With unmatched entries, return
    before reading any contents.
  - Sort `inputs_env` and the Dependencies, so that their order doesn't matter. Read the environment on
    Windows with the wide API, where set but empty differs from unset. `cwd` goes in with `/`.
  - The operating system and architecture are those notch was built for. Steps and Target arguments go
    in separately, not as `appendArguments` joins them.
  - Test that each listed thing changes the result and each excluded thing (times, permissions, description,
    location, order) doesn't, on real files.
- **Verify:** `notch run build && notch run test -- -R FingerprintTest`
- [x] Done

### G. `--force` and entries outside the Project

- **Needs:** E
- **Owns:** `src/notch/cli.h`, `src/notch/cli.cc`, `src/notch/outside_entries.cc`, `tests/cli_test.cc`,
  `tests/run_command_test.cc`, `tests/outside_entries_test.cc`
- **Brief:** Parse `--force` as `--keep-going` is, with its usage error and the usage text from **Command
  line**, and pass it on in `RunOptions`. Implement `findOutsideEntries`: only when an entry in the Run
  order, listed Targets included, starts with `..` (after a `!`), find the Workspace file with
  `findWorkspaceFile(project.root)`, once per Project and without reading it. Group problems by Project in
  Run order, then by position. `runRun` prints them and returns `kExitProject`, after any Workspace is loaded
  and before `shellFor`, also with `--force`. Update the comments in `cli.h`. Test the criteria under
  **Outside the Project** that don't need an up-to-date Target, among them a broken Workspace file, and
  `notch project` without one.
- **Verify:** `notch run build && notch run test -- -R 'Cli|RunCommand|OutsideEntries'`
- [x] Done

### H. The rules for a run

- **Needs:** C, D, F
- **Owns:** `src/notch/up_to_date_check.cc`, `tests/up_to_date_check_test.cc`, `src/notch/runner.cc`,
  `tests/runner_test.cc`
- **Brief:** Implement `UpToDateCheck` by **When notch checks and stores**, **Shared Outputs** and **Output**.
  - `begin`: without `inputs`, or when a Dependency has no Fingerprint in this run, there is none, and Inputs
    aren't read. Otherwise work it out and write the warnings. Up to date only without `force`. For a Target that
    runs, remove its own stored Fingerprint, and with Outputs also those of every Target of its Project
    with an overlapping Output, also ones that aren't in the run.
  - `finish`: remove those of the overlapping Targets again. After a success, store the Fingerprint of `begin`.
    After a failure, forget it, so that nothing later in the run builds on it.
  - Overlap is `isSameOrInside`, either way round, on resolved Outputs. Write each `StoreProblem` once per path.
  - In `runner.cc`, make one `UpToDateCheck` for the whole run, with `ownDependencies` for each Target and the
    Target arguments for the named one only. Without `-j`, `runAlone` calls `begin` before the first echo
    and `finish` on every way out of `runSteps`, before `endNotchByQuit` too. A Step with
    `notch_interrupted` or `notch_quit` makes that `false`, also when the run goes on.
  - Up-to-date Targets count as succeeded in `FailureRecord`.
  - Test in `runner_test.cc` that all ways to run give the same Fingerprint: by name, as a Dependency, listed,
    with and without `-j`, and that a Dependency on a Parallel Target counts its listed Targets.
- **Verify:** `notch run build && notch run test -- -R 'UpToDateCheck|Runner|Parallel|RunEndToEnd'`
- [x] Done

### I. README

- **Needs:** core
- **Owns:** `README.md`
- **Brief:** Add a section about not running Targets again, after **Running targets at the same time** and in its
  style: an example with the three keys and its output, patterns in short, `--force`, and that `.notch/`
  can be deleted and ignores itself in git. Warn that a forgotten Input gives a wrong "up to date": list lock
  files and shared configuration, exclude `node_modules` when using `**`, and use `--force` where it must
  be certain, as in CI. Say that a Dependency without `inputs` makes everything after it run, and that Targets
  that share an Output make each other run again. Link to the spec for the exact rules.
- **Verify:** read it against the spec; the example is valid by the spec's **File format**
- [x] Done

## Integration

- **Wires:** nothing new: `runTargets` and `cli.cc` already connect the parts. Owns
  `tests/up_to_date_end_to_end_test.cc`, which drives the built notch on real folders. Then updates
  `ARCHITECTURE.md` (the new modules, both run flows, `.notch/`, hazards) and the **In code** lines of
  Fingerprint, Input and Up to date in `GLOSSARY.md`.
- **Verify:** `notch run build && notch run test -- -j 8 && notch run lint`, and per group of acceptance criteria:
  - **Up to date, Dependencies, Shared Outputs, `--force` and other options:**
    `notch run test -- -R 'UpToDateEndToEnd|UpToDateCheck|Runner|ParallelRun'`. Each criterion has at least one
    end-to-end test. Ctrl-C is a real SIGINT to the built notch, without `-j`, with it, and in a `parallel` list.
  - **Patterns:** `notch run test -- -R 'InputFiles|UpToDateEndToEnd'`
  - **Outside the Project:** `notch run test -- -R 'OutsideEntries|UpToDateEndToEnd'`
  - **Storage:** `notch run test -- -R 'FingerprintStore|UpToDateEndToEnd'`, with a real `git status` in a
    throwaway repository. The Windows names are checked by the `windows-latest` job in CI.
  - **Project file:** `notch run test -- -R ProjectLoader`
  - **Hash and documentation:** `notch run test -- -R Sha256`; read the README section, and run its example.
  - **Existing behaviour:** the full suite. Apart from the new parameter of `runParallel`, no existing test
    was changed to pass.
  - **All platforms:** push the feature branch and watch CI with `gh run watch`: Linux, macOS and Windows green.
- [x] Done

## Deviations

- **B, exclusions behind a symlink:** entries with `!` are matched on the text of the path, as Outputs are.
  So `!*/a` also excludes `link/a` when `inputs` lists `link`, a symlink to a folder, although `*/a` as an
  Input wouldn't find it. The spec doesn't say this yet.
- **G, integration:** besides the parameter of `runParallel`, one existing test changed: the one for the
  text of `notch run --help`, which now has `--force`.
- **Integration:** the helper that sends signals to notch moved from `tests/parallel_end_to_end_test.cc` to
  `tests/running_notch_test_support.h`.
