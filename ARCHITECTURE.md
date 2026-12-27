# Architecture

Verified against 2a6df08 on 2026-12-27.

notch is a single C++20 executable. It finds and validates a `notch.toml`, then
prints the Project, runs its Targets through the Shell, or works out the next
Version from git history. A `notch-workspace.toml` groups Projects, so that a run or
a Release can span them. Everything lives in one static library, `notch_core`;
[`src/main.cc`](src/main.cc) only calls `notch::run()`, so tests can drive the whole
CLI in-process. The two outside worlds, processes and git, each sit behind one
header. Terms are defined in [`GLOSSARY.md`](GLOSSARY.md).

## Commands

| Task             | Command                                                       |
|------------------|---------------------------------------------------------------|
| Set up a clone   | `make dev-setup`                                              |
| Build            | `notch run build`                                             |
| Test             | `notch run test`                                              |
| Test in parallel | `notch run test -- -j 8`                                      |
| Some tests       | `notch run test -- -R <regex>`                                |
| Lint / format    | `notch run lint` / `notch run format`                         |
| Run your build   | `notch run dev -- <arg>...`                                   |
| Package          | `notch run package`                                           |
| Clean            | `notch run clean`                                             |
| Without notch    | `cmake -S . -B build/plain && cmake --build build/plain`      |

All were run on Linux; the Windows and macOS builds are _unverified_ here and
covered by CI. Passing arguments after `--` needs notch 0.1.0 or later.

## Layout

`src/notch/`, from the command line down. A header's functions may be implemented
in several `.cc` files.

- [`cli.h`](src/notch/cli.h) / `cli.cc`: parses the command line, dispatches the
  Subcommands and defines every exit code. Depends on all the modules below.
- [`project.h`](src/notch/project.h): the `Project`, `Target`, `Dependency`,
  `Relationship` and `Diagnostic` types and `ProjectError`. Implemented by `project.cc` (errors), `discovery.cc`
  (`findProjectFile`), `project_loader.cc` (`loadProject`: parse and validate) and
  `project_version.cc` (`withVersion`: replaces only the bytes of the Version and of recorded Versions).
- [`workspace.h`](src/notch/workspace.h): the `Workspace` type and `WorkspaceError`.
  Implemented by `workspace.cc` (errors), `discovery.cc` (`findWorkspaceFile`) and
  `workspace_loader.cc` (`loadWorkspace`: loads every Member with `loadProject`, then
  checks names, Dependencies, relationships and cycles across them).
- [`workspace_members.h`](src/notch/workspace_members.h): the folders that one entry of
  `members`, a path or a pattern, stands for. Used by the Workspace loader.
- [`toml_reader.h`](src/notch/toml_reader.h): parses a TOML file and checks keys and types, for
  both loaders. Only it, the loaders and `project_version.cc` use toml++.
- [`qualified_name.h`](src/notch/qualified_name.h): `QualifiedName`, the identity of a Target
  in every run, with or without a Workspace.
- [`project_rules.h`](src/notch/project_rules.h), [`dependency_graph.h`](src/notch/dependency_graph.h):
  value rules (names, SemVer, Tag patterns, `cwd`) and cycle detection, for Dependencies and
  bundles, used by both loaders.
- [`project_printer.h`](src/notch/project_printer.h): the `notch project` report.
  [`workspace_printer.h`](src/notch/workspace_printer.h) is the `notch workspace` one.
- [`target_selection.h`](src/notch/target_selection.h): turns the names on the command line,
  plain, qualified or with `--all`, into Targets, and Project names into Projects, or into
  problems to print.
- [`runner.h`](src/notch/runner.h): `runOrder` and `findOutsideDependency` (`run_order.cc`), and
  `runTargets` (`runner.cc`), over a set of Projects; without a Workspace that is just the
  current one. Depends on `project`, `qualified_name`, `process` and `target_arguments`.
- [`target_arguments.h`](src/notch/target_arguments.h): quotes Target arguments for `sh`
  or `cmd.exe` and appends them to a Step.
- [`version_command.h`](src/notch/version_command.h): the two entries of `notch version`.
  `runVersion` (`version_command.cc`) versions one Project; `runWorkspaceVersion`
  (`workspace_version.cc`) versions several, checking all of them before the first write and
  releasing one repository at a time, one with a bundled Project before that of its bundler.
  Both are built on `chosen_versions` and `version_steps`, and fill a `version_report`.
- [`version_report.h`](src/notch/version_report.h): the result of a run, with an entry for each
  Project that gets a new Version, and its JSON writer. `runWithReport` wraps the steps of both
  entries: with `--json` it discards their text and decides whether the document is printed.
  Depends on `version_steps`, `versioning` and `project`.
- [`chosen_versions.h`](src/notch/chosen_versions.h): step 4 of a Workspace run, which `runVersion`
  shares when it has a Workspace. Works out bundled Projects before their bundlers, and prints
  the notices about Projects that bundle or use each other. Depends on `version_steps`,
  `versioning` and `workspace`.
- [`version_steps.h`](src/notch/version_steps.h): the steps both entries share: release checks,
  working out a Version, writing, committing and tagging, with rollback. Depends on
  `versioning`, `git`, `files` and `project`.
- [`versioning.h`](src/notch/versioning.h): pure functions, no I/O or clock. Commit parsing
  and Version arithmetic and comparison, Version tags and the release commit's message are in `versioning.cc`,
  Changelog text in `changelog.cc`.
- [`git.h`](src/notch/git.h): every git call, made by running the `git` program (ADR 0003). It also
  finds nested Projects, from the `notch.toml` files git tracks.
- [`process.h`](src/notch/process.h): starts processes (ADR 0002). `runStep` goes through the
  Shell with inherited stdio; `runCaptured` runs a program directly and captures its output.
  CMake picks `process_posix.cc` or `process_windows.cc`; `process_support.cc` holds the
  platform-neutral parts, so they are tested everywhere.
- [`files.h`](src/notch/files.h): whole-file reads and atomic, symlink-following writes.
- `version.h.in`: becomes `build/<dir>/generated/notch/version.h`.

Elsewhere:

- [`tests/`](tests/): mostly one `<module>_test.cc` per module, plus `*_command_test.cc` and
  `cli_test.cc` for the CLI, and `*_end_to_end_test.cc`, which drive whole commands
  on real folders, in-process or through the built binary.
  `test_support.h` has temporary folders and scoped environment;
  `git_test_support.h` has throwaway repositories isolated from your git configuration;
  `workspace_test_support.h` has the fixture of the end-to-end tests that version a Workspace.
- [`scripts/`](scripts/): `install-notch.sh` (install a release), `package.sh` (build an
  archive), `platform.sh` (shared platform detection).
- [`.github/workflows/`](.github/workflows/): `ci.yml`, `release-pr.yml` (develop to
  `release/next`), `release.yml` (tag, archives, publish, merge back).
- [`.githooks/`](.githooks/): commit message and formatting checks, enabled by `make dev-setup`.
- [`docs/`](docs/): specs and ADRs. The specs hold the exact messages and edge cases.
- `build/`, `dist/`: generated and ignored by git.

## Flow: `notch run test -- -R Foo`

1. [`src/main.cc`](src/main.cc): passes the arguments and streams to `run()`.
2. [`src/notch/cli.cc`](src/notch/cli.cc): reads global options, then `runRun` splits at the first `--`.
3. [`src/notch/discovery.cc`](src/notch/discovery.cc): finds `notch.toml`, unless `--file` names it.
4. [`src/notch/project_loader.cc`](src/notch/project_loader.cc): parses and validates it, using
   `files`, `project_rules` and `dependency_graph`. It collects every problem before throwing.
5. [`src/notch/target_selection.cc`](src/notch/target_selection.cc): checks the Target names. Then
   `cli.cc` finds the Shell and checks that it can pass the arguments.
6. [`src/notch/run_order.cc`](src/notch/run_order.cc): puts Dependencies first (`build`, `test`).
7. [`src/notch/runner.cc`](src/notch/runner.cc): echoes each Step to stderr and runs it, stopping at
   the first failure. [`target_arguments.cc`](src/notch/target_arguments.cc) adds the arguments to
   the named Target's last Step only.
8. [`src/notch/process_posix.cc`](src/notch/process_posix.cc) or `process_windows.cc`: starts the
   Shell in the Target's `cwd` with its `env`, and waits.

A run that needs the Workspace differs in `runRun` in `cli.cc`:

- With `--all` or a qualified name, it loads the Workspace before step 5. With `--all`, or only
  qualified names, it skips steps 3 and 4, so there is no current Project.
- With only plain names, `findOutsideDependency` looks after step 5 for a Dependency in another
  Project, and only then is the Workspace loaded.
- The current Project must be a Member. The Workspace's copy of it replaces the one from step 4,
  and echo and failure lines get qualified names.

`notch workspace` only finds, loads and prints the Workspace.

`notch version` shares steps 1 to 4, then goes through `version_command.cc` and
`version_steps.cc` to `git.cc`, `versioning.cc`, `changelog.cc`, `project_version.cc` and `files.cc`.
When the Project bundles or uses another one, `cli.cc` first loads the Workspace, warning when
there is none, and `runVersion` works out the Version with `chosen_versions.cc`, as a Workspace run
that names only this Project does.

With `--all` or Project names, it skips steps 3 and 4: `cli.cc` loads the Workspace,
`selectProjects` picks the Members, and `workspace_version.cc` takes them through the eight
steps of [spec 0008](docs/specs/0008-version-several-projects.md), using the same `chosen_versions.cc`
and `version_steps.cc`. [Spec 0009](docs/specs/0009-relationships-between-projects.md) adds what
relationships change in steps 4 and 8.

Both runs go through `runWithReport` in `version_report.cc`. The steps add each Project to the
report where they print its `<old> -> <new>` line, before the first write, and fill in the release
commit and tag as they release. With `--json`, the document is printed once, at the end, also when a
Release failed after that point; [spec 0010](docs/specs/0010-version-output-as-json.md) has the rules.

## Conventions

- Results go to `out`, diagnostics and Step echoes to `err`, as streams passed in. Nothing in
  the library uses `std::cout`.
- Modules throw typed errors (`ProjectError`, `WorkspaceError`, `GitError`, `StepStartError`); the
  command layer (`cli.cc`, `runner.cc`, `version_command.cc`, `version_steps.cc`,
  `chosen_versions.cc`, `workspace_version.cc`) turns them into messages and exit codes.
- Header comments are full contracts: messages, order of checks, what is thrown. Change
  them with the code. Headers marked "Internal to notch_core" are helpers.
- User text and commands are UTF-8 internally; `process_windows.cc` converts at the boundary.
- Tests use real files, processes and git repositories. The one injected fake is `FileWriter`,
  to make writes fail.

## Hazards

- **Two notches.** `notch run` uses the released notch on your `PATH`, and so does CI.
  `notch.toml` can't use a new Project file feature until a release has it.
- **The Version line is read without a TOML parser** by `CMakeLists.txt`, `scripts/package.sh` and
  `release.yml`. It must stay `version = "<Version>"` at the start of a line, and no other line in
  `notch.toml` may look like that.
- **The Workspace is read only when a command needs it.** `project`, a run within one
  Project, and plain `version` in a Project without `bundles` or `uses` must work below a broken
  Workspace file, so never search for one earlier.
- **`loadProject` doesn't check Dependencies in other Projects**; only `loadWorkspace` does.
  `runOrder` needs every Project it reaches, so call `findOutsideDependency` first when there is
  no Workspace.
- **The two searches differ.** Discovery stops at a git repository's root; the search for the
  Workspace file doesn't.
- **Nested Projects come from git's index, not from the Workspace**, so that every kind of run gives
  the same Version. Any tracked `notch.toml` below a Project root, also a test fixture, takes its
  folder out of that Project's commits.
- **Only a Workspace run notices a shared Tag pattern.** Plain `notch version` doesn't check
  for one, also when it reads the Workspace.
- **A Workspace run points into its `Workspace`.** `ProjectSelection`, `ChosenVersions` and
  `runWorkspaceVersion` hold `Project` pointers, so the `Workspace` must outlive them and not change.
  `runVersion` with a Workspace needs the Workspace's own copy of the Project, not an equal one.
- **CI depends on CLI output.** `release-pr.yml` relies on exit code 4 and on the text after
  ` -> ` from `notch version`. The keys of the `--json` document are an interface too, for the CI of
  other repositories: adding one is fine, but removing or renaming one, or changing its type or
  meaning, is a breaking change.
- **`notch version --release` is not how notch itself is released.** The workflows use plain
  `notch version` and tag after the merge; see [`AGENTS.md`](AGENTS.md).
- **New files need registering** in [`CMakeLists.txt`](CMakeLists.txt) or
  [`tests/CMakeLists.txt`](tests/CMakeLists.txt); an unlisted test file is silently not built.
- **Two process implementations.** A change to `process.h` needs both, and each platform
  compiles only its own, so only CI checks the other.
- **After `fork()`** in `process_posix.cc`, the child may make only async-signal-safe calls;
  build everything it needs before.
- **Exit codes live in `cli.h`**, so `runner.cc`, `version_command.cc`, `version_steps.cc`,
  `chosen_versions.cc` and `workspace_version.cc` include the layer above them.
- **`clang-format off` around the first include** in `discovery.cc`, `project_loader.cc`,
  `project_version.cc`, `workspace_loader.cc` and `changelog.cc` is deliberate: their own header
  has another name (such as `project.h`), so the formatter would move it.
- **The formatter version matters**: lint expects the one in `.clang-format-version`. The
  pre-commit hook checks the files on disk, not the staged content.
- **The first configure of a build folder needs the network**, for toml++ and GoogleTest.
- **Churn** is highest in `cli.cc`, `cli.h` and the two `CMakeLists.txt` files: every feature touches them.
