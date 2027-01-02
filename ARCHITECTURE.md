# Architecture

Verified against f46741d on 2027-01-02.

notch is a single C++20 executable. It finds and validates a `notch.toml`, then
prints the Project, runs its Targets through the Shell, one by one or at the same time and without
those that are up to date, or works out the next Version from git history. A `notch-workspace.toml` groups Projects, so that a run or
a Release can span them. Everything lives in one static library, `notch_core`;
[`src/main.cc`](src/main.cc) only calls `notch::run()` and exits with its result, also when
output can't be written, so tests can drive the whole CLI in-process. The two outside worlds, processes and git, each sit behind one
header. Terms are defined in [`GLOSSARY.md`](GLOSSARY.md).

## Commands

| Task             | Command                                                       |
|------------------|---------------------------------------------------------------|
| Set up a clone   | `make dev-setup`                                              |
| Build            | `notch run build`                                             |
| Test, all cores  | `notch run test`                                              |
| Test one by one  | `notch run test -- -j 1`                                      |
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
- [`project.h`](src/notch/project.h): the `Project`, `Target`, `TargetReference`
  (an entry of `depends_on` or `parallel`), `PathEntry` (one of `inputs` or `outputs`), `Relationship` and `Diagnostic` types and `ProjectError`. `Project::inputs` are the Shared Inputs,
  `Project::isPrivate` tells whether it is a Private Project, and `namedProject` whether an entry of `inputs` names a Project. Implemented by `project.cc` (errors, lookups), `discovery.cc`
  (`findProjectFile`), `project_loader.cc` (`loadProject`: parse and validate; `declaresPrivateProject`: only that) and
  `project_version.cc` (`withVersion`: replaces only the bytes of the Version and of recorded Versions).
- [`workspace.h`](src/notch/workspace.h): the `Workspace` type and `WorkspaceError`.
  Implemented by `workspace.cc` (errors), `discovery.cc` (`findWorkspaceFile`) and
  `workspace_loader.cc` (`loadWorkspace`: loads every Member with `loadProject`, then
  checks names, Dependencies, Parallel Targets, relationships, Shared Inputs and cycles across them).
- [`workspace_members.h`](src/notch/workspace_members.h): the folders that one entry of
  `members`, a path or a pattern, stands for. Used by the Workspace loader.
- [`toml_reader.h`](src/notch/toml_reader.h): parses a TOML file and checks keys and types, for
  both loaders. Only it, the loaders and `project_version.cc` use toml++.
- [`qualified_name.h`](src/notch/qualified_name.h): `QualifiedName`, the identity of a Target
  in every run, with or without a Workspace.
- [`project_rules.h`](src/notch/project_rules.h), [`dependency_graph.h`](src/notch/dependency_graph.h):
  value rules (names, SemVer, Tag patterns, `cwd`, Inputs and Outputs), and what can be wrong between Targets: cycles, also
  among bundles and Shared Inputs, and entries of a `parallel` list that would have to finish first
  (`findBlockedEntries`), which a Service never has to. Used by both loaders.
- [`project_printer.h`](src/notch/project_printer.h): the `notch project` report.
  [`workspace_printer.h`](src/notch/workspace_printer.h) is the `notch workspace` one.
- [`target_selection.h`](src/notch/target_selection.h): turns the names on the command line,
  plain, qualified or with `--all`, into Targets, and Project names into Projects to version, or into
  problems to print. Projects to version never include a Private Project; it gives `privateProjectProblem` for one that was named.
- [`runner.h`](src/notch/runner.h): `runOrder`, which gives stages and what each waits for,
  `ownDependencies` and `findOutsideDependency`, which Services a run needs (`neededServices`) and which one would
  keep it from going on (`findEndlessService`), all in `run_order.cc`, and `runTargets` (`runner.cc`), over a set of Projects;
  without a Workspace that is just the current one. `runTargets` takes `RunOptions` (`-j`,
  `--keep-going` and `--force`), makes the run's one `UpToDateCheck`, works out what a failure skips and
  writes the summary. Depends on `project`, `qualified_name`, `process`, `target_arguments`,
  `parallel_run`, `up_to_date_check` and `step_report`.
- [`parallel_run.h`](src/notch/parallel_run.h): `runParallel` runs stages with a number of Jobs: all
  of a run with `-j` or that needs a Service, or else the one stage of a Parallel Target. One loop over the events of a
  `ProcessGroup` decides what starts, why the run stops and the exit code. It knows which
  Services are still needed, and returns which Targets failed and which never began. Depends on `process`,
  `prefixed_output`, `ready_check`, `target_arguments`, `target_check` and `step_report`.
- [`ready_check.h`](src/notch/ready_check.h): `ReadyCheck`, when the next ready check of one Service is due, when its
  time is up, and what its last check wrote. No processes and no clock of its own, so it is tested on its own.
- [`target_check.h`](src/notch/target_check.h): `TargetCheck`, the interface through which both ways to
  run ask whether a Target has to run (`begin`) and tell how it ended (`finish`).
- [`up_to_date_check.h`](src/notch/up_to_date_check.h): `UpToDateCheck`, the `TargetCheck` of a real run:
  which Targets have a Fingerprint, and when one is stored or removed, also for shared Outputs. Writes the
  warning about an entry of Shared Inputs without a match once for the whole run.
  Depends on `fingerprint`, `entry_path` and `step_report`.
- [`fingerprint.h`](src/notch/fingerprint.h): works out a Fingerprint (`fingerprint.cc`), and stores,
  compares and removes it (`fingerprint_store.cc`, the only code that knows `.notch/`). Depends on
  `input_files`, `sha256`, `entry_path` and `files`.
- [`input_files.h`](src/notch/input_files.h): the files that the `inputs` of a Target stand for, with the
  Shared Inputs that they reach, and which entries match nothing. Knows nothing of runs or Fingerprints.
- [`shared_inputs.h`](src/notch/shared_inputs.h): `reachedInputs`, the Projects whose Shared Inputs a list of
  `inputs` reaches through its `@` entries, and the first one that is missing. Looks only at Projects in memory.
  Used by `run_order.cc` and `outside_entries`; `input_files` follows the entries itself.
- [`star_pattern.h`](src/notch/star_pattern.h): `matchesStars`, whether a name matches a pattern with `*`.
  Shared by `input_files` and `workspace_members`, which each decide themselves about hidden names. Pure.
- [`entry_path.h`](src/notch/entry_path.h): what an entry of `inputs` or `outputs` means as a path, on
  the text alone. [`sha256.h`](src/notch/sha256.h): SHA-256 of bytes that come in pieces (ADR 0006). Both are pure.
- [`outside_entries.h`](src/notch/outside_entries.h): the problems of `inputs` and `outputs` that lead
  out of the Project, also in the Shared Inputs that the run reaches. Finds the Workspace file without reading it. Used by `cli.cc`.
- [`processor_count.h`](src/notch/processor_count.h): the processors that notch may run on, for
  `-j auto`. Used by `cli.cc`, which limits it to 1024.
- [`prefixed_output.h`](src/notch/prefixed_output.h): turns the bytes of one stream of a Step into
  whole lines with the Target's name in front. No processes, so it is tested on its own.
- [`step_report.h`](src/notch/step_report.h): the echo, up-to-date, failure and stopping lines, the warnings
  about Inputs, Shared Inputs and Fingerprints, those about Services and their last ready check, and the summary, for both ways to run.
- [`target_arguments.h`](src/notch/target_arguments.h): quotes Target arguments for `sh`
  or `cmd.exe` and appends them to a Step.
- [`version_command.h`](src/notch/version_command.h): the two entries of `notch version`.
  `runVersion` (`version_command.cc`) versions one Project; `runWorkspaceVersion`
  (`workspace_version.cc`) versions several, checking Tag patterns and Main Projects across all
  Members of the chosen repositories before the first write, and releasing one repository at a time,
  one with a bundled Project before that of its bundler.
  Neither gets a Private Project to version, and `workspace_version.cc` never asks git about private Members.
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
  finds nested Projects, from the `notch.toml` files git tracks; `version_steps` leaves the private ones in.
- [`process.h`](src/notch/process.h): starts processes (ADR 0002). `runStep` goes through the
  Shell with inherited stdio; `runCaptured` runs a program directly and captures its output;
  `ProcessGroup` runs several Steps at once, waits for what happens to them or until a moment, and stops them
  with everything they started, all together or one at once (`discard`).
  CMake picks the platform's files: `process_posix.cc` or `process_windows.cc` for the two
  functions, `process_group_posix.cc` (process groups, `poll`) or `process_group_windows.cc` (job
  objects, an I/O completion port) for the class, and `process_posix_support.cc` or
  `process_windows_support.cc` for what both need. `process_support.cc` holds the platform-neutral
  parts, so they are tested everywhere.
- [`files.h`](src/notch/files.h): whole-file reads and atomic, symlink-following writes.
- `version.h.in`: becomes `build/<dir>/generated/notch/version.h`.

Elsewhere:

- [`tests/`](tests/): mostly one `<module>_test.cc` per module, plus `*_command_test.cc` and
  `cli_test.cc` for the CLI, and `*_end_to_end_test.cc`, which drive whole commands
  on real folders, in-process or through the built binary.
  `test_support.h` has temporary folders and scoped environment;
  `git_test_support.h` has throwaway repositories isolated from your git configuration;
  `affinity_test_support.h` limits the processors of a test, on Linux;
  `running_notch_test_support.h` starts the built notch and sends it signals, on Unix;
  `parallel_run_test_support.h` has the fixture of the `runParallel` tests, and Steps for tests that run several Targets or a Service;
  `end_to_end_test_support.h` has Project files and the fixture for end-to-end tests that run Targets;
  `target_check_test_support.h` has a `TargetCheck` that is told which Targets are up to date;
  `workspace_test_support.h` has the fixture of the end-to-end tests that version a Workspace.
- [`scripts/`](scripts/): `install-notch.sh` (install a release), `package.sh` (build an
  archive), `platform.sh` (shared platform detection).
- [`.github/workflows/`](.github/workflows/): `ci.yml`, `release-pr.yml` (develop to
  `release/next`), `release.yml` (tag, archives, publish, merge back).
- [`.githooks/`](.githooks/): commit message and formatting checks, enabled by `make dev-setup`.
- [`docs/`](docs/): specs and ADRs. The specs hold the exact messages and edge cases.
- `build/`, `dist/`: generated and ignored by git.
- `.notch/`: in the root of every Project that has a Target with `inputs`, not only this one: a file with the
  Fingerprint of each such Target, and a `.gitignore` that covers the folder. Always safe to delete.

## Flow: `notch run test -- -R Foo`

1. [`src/main.cc`](src/main.cc): passes the arguments and streams to `run()`.
2. [`src/notch/cli.cc`](src/notch/cli.cc): reads global options, then `runRun` splits at the first `--`.
3. [`src/notch/discovery.cc`](src/notch/discovery.cc): finds `notch.toml`, unless `--file` names it.
4. [`src/notch/project_loader.cc`](src/notch/project_loader.cc): parses and validates it, using
   `files`, `project_rules` and `dependency_graph`. It collects every problem before throwing.
5. [`src/notch/target_selection.cc`](src/notch/target_selection.cc): checks the Target names. Then
   `cli.cc` lets [`outside_entries.cc`](src/notch/outside_entries.cc) refuse `inputs` and `outputs` that
   lead out of the Workspace, finds the Shell and checks that it can pass the arguments.
6. [`src/notch/run_order.cc`](src/notch/run_order.cc): puts Dependencies first (`build`, `test`). Each
   Target is a stage; the Targets of a Parallel Target share its stage.
7. [`src/notch/runner.cc`](src/notch/runner.cc): `runTarget` asks `UpToDateCheck::begin` about each
   Target. When it is up to date, that has written its line and the next Target follows. Otherwise
   `runSteps` echoes each Step to stderr and runs it, stopping at the first failure.
   [`target_arguments.cc`](src/notch/target_arguments.cc) adds the arguments to the named Target's last
   Step only.
8. [`src/notch/process_posix.cc`](src/notch/process_posix.cc) or `process_windows.cc`: starts the
   Shell in the Target's `cwd` with its `env`, and waits.
9. `UpToDateCheck::finish` stores the Fingerprint after a success.

In [`up_to_date_check.cc`](src/notch/up_to_date_check.cc), `begin` gives a Target a Fingerprint only when it
has `inputs` and each of its own Dependencies has one in this run. `fingerprintOf` finds the Inputs, also those
that `@<project>` brings in from the Projects of the run, reads them and hashes them with the rest. When that equals the stored one and every Output exists, the Target is up to date,
unless there is `--force`. When it isn't, its stored Fingerprint is removed before the first Step, with those
of Targets that share an Output. `finish` removes the latter again and stores what `begin` worked out. What
depends on a Target whose Output another one overwrites in this run loses its Fingerprint, so it runs and stores nothing.
A stored Fingerprint that can't be removed is emptied in its place, so that it doesn't count.
[Spec 0013](docs/specs/0013-up-to-date-targets.md) has the exact rules, and
[spec 0016](docs/specs/0016-shared-inputs.md) those of Shared Inputs.

A stage with listed Targets, as for `notch run dev` with `parallel = ["backend", "frontend"]`, and
every run with `-j` or that needs a Service, take another way from step 7:

1. [`src/notch/runner.cc`](src/notch/runner.cc): with `-j`, or when the run needs a Service, `runWithJobs` makes one call of
   `runParallel` with every stage that has something to run, and the width of the longest name in the Run
   order. Without it, `runAlone` makes a call for each such stage, with the width of its whole list.
2. [`src/notch/parallel_run.cc`](src/notch/parallel_run.cc): makes the `ProcessGroup` and starts the
   stages whose turn has come while a Job is free. It calls `begin` for all Targets of a stage and then starts those that have to
   run; a stage without any takes no Job and may let others start at once. `finish` comes right after
   a Target ends, or, for one that is stopped, once everything has. It handles one event at a time: output goes through
   `PrefixedOutput`, an ended Step starts the next one of its Target, and an ended Target may let stages
   start or free a Job.
3. The first cause to stop (nothing left to run, a failure without `--keep-going`, output that can't be
   written, Ctrl-C or a signal to end) decides the exit code. It then calls `askToStop`, also after success, for what the Steps left
   behind, and goes on handling events until `next` returns nothing.
4. [`src/notch/process_group_posix.cc`](src/notch/process_group_posix.cc) or `process_group_windows.cc`:
   asks every process to stop, and kills what still runs when the grace period is over. After SIGTERM,
   SIGHUP or SIGQUIT, `endNotch` ends notch by that same signal.

With `--keep-going`, `runTogether` (with `-j` or a needed Service) or `runInTurn` (without) in `runner.cc` then goes through the
stages in Run order with a `FailureRecord`: a stage that waits for something that didn't succeed is
skipped, and the summary ends the run. A failure without failed Targets in the `ParallelResult` means that
something else ended the run, so its exit code is returned at once. Without `-j`, a SIGQUIT that `runStep`
reports in `notch_quit` ends notch right after that Step, by `endNotchByQuit`; without `--keep-going` it is not looked at.

[Spec 0011](docs/specs/0011-parallel-targets.md) and [spec 0012](docs/specs/0012-parallel-runs.md) have
the exact lines and exit codes.

A run that needs the Workspace differs in `runRun` in `cli.cc`:

- With `--all` or a qualified name, it loads the Workspace before step 5. With `--all`, or only
  qualified names, it skips steps 3 and 4, so there is no current Project.
- With only plain names, `findOutsideDependency` looks after the names are checked for an entry of
  `depends_on` or `parallel` in another Project, or `inputs` that reach another one through `@`, also through
  the Project's own Shared Inputs. Only when there is one, the Workspace is loaded, before `outside_entries.cc`
  looks at the paths. Only Targets in the Run order count.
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

## Flow: a run with a Service

For `notch run seed`, where `seed` depends on `mail`, which has `ready`:

1. `cli.cc`: without `-j`, `findEndlessService` first refuses a run in which a Service that nothing needs would
   keep a later Target from starting.
2. [`runner.cc`](src/notch/runner.cc): `neededServices` isn't empty, so `runWithJobs` makes one call of `runParallel`
   for the whole run, with one Job unless there is `-j`. Each `StageTarget` says which Services it `needs`, and whether
   it is itself a needed one. A Service that nothing needs is an ordinary Target.
3. [`parallel_run.cc`](src/notch/parallel_run.cc): starts `mail`. With its last Step it makes a `ReadyCheck` and starts the
   first check, another Step of the same `ProcessGroup` whose output goes to the `ReadyCheck` instead of the log.
4. The loop calls `next` with the moment at which the `ReadyCheck` next has something to do. On `TimedOut` it starts
   the check that is due, or fails a Service whose time is up. An ended check is discarded at once.
5. After a check that exited with 0, `mail` goes from `kBegun` to `kReady`. That frees its Job and lets `seed` start.
6. `updateNeeds` works out after every change of state which Services are still needed. A Service that ends while it is
   needed has failed. One that isn't needed any more can't fail, and doesn't start when it hadn't yet.
7. Once every ordinary Target has ended, `stop` asks the Services to stop, like what other Steps left behind.
   How they end doesn't count.

With `--keep-going`, `runTogether` takes a stage as skipped when all its Targets are in `ParallelResult::skipped`, or,
without Targets, when it is in `skipped_empty_stages`, since a Service can also fail after what waited for it had
its turn. [Spec 0014](docs/specs/0014-services.md) has the rules.

## Conventions

- Results go to `out`, diagnostics and Step echoes to `err`, as streams passed in. Nothing in
  the library uses `std::cout`. A Step inherits notch's real stdio instead, except under a Parallel
  Target or with `-j`, where its output does go through the streams.
- Modules throw typed errors (`ProjectError`, `WorkspaceError`, `GitError`, `StepStartError`); the
  command layer (`cli.cc`, `runner.cc`, `parallel_run.cc`, `version_command.cc`, `version_steps.cc`,
  `chosen_versions.cc`, `workspace_version.cc`) turns them into messages and exit codes.
- Header comments are full contracts: messages, order of checks, what is thrown. Change
  them with the code. Headers marked "Internal to notch_core" are helpers.
- User text and commands are UTF-8 internally; the Windows process files convert at the boundary.
- Tests use real files, processes and git repositories. The one injected fake is `FileWriter`,
  to make writes fail.

## Hazards

- **Two notches.** `notch run` uses the released notch on your `PATH`, and so does CI.
  `notch.toml` can't use a new Project file feature until a release has it.
- **The Version line is read without a TOML parser** by `CMakeLists.txt`, `scripts/package.sh` and
  `release.yml`. It must stay `version = "<Version>"` at the start of a line, and no other line in
  `notch.toml` may look like that.
- **`Project::version` can be `private`**, which is no SemVer Version, so ask `Project::isPrivate` before using it as one.
  The functions of `versioning.h` must never get it. The printers print it as it is.
- **The Workspace is read only when a command needs it.** `project`, a run within one
  Project, and plain `version` in a Project without `bundles` or `uses` must work below a broken
  Workspace file, so never search for one earlier.
- **`loadProject` doesn't check entries of `depends_on`, `parallel` and `inputs` that name other Projects**; only
  `loadWorkspace` does. `runOrder` needs every Project it reaches, and `findOutsideEntries` and `runTargets` also those
  that `inputs` reach, so call `findOutsideDependency` first when there is no Workspace.
- **An `@` entry is no Dependency.** `runOrder` ignores `inputs`, so a Project can be in a run only for its files.
  Shared Inputs are followed once for each list, not for each way to it, because the ways grow exponentially.
- **The two searches differ.** Discovery stops at a git repository's root; the search for the
  Workspace file doesn't.
- **Nested Projects come from git's index, not from the Workspace**, so that every kind of run gives
  the same Version. Any tracked `notch.toml` below a Project root, also a test fixture, takes its
  folder out of that Project's commits, unless the file on disk says that its Project is private.
- **Only a Workspace run notices a shared Tag pattern or two Main Projects.** Plain `notch version`
  doesn't check for either, also when it reads the Workspace.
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
- **Change `kFormat` in `fingerprint.cc`** with everything that goes into a Fingerprint, or with which files
  `inputs` stand for. Otherwise a notch that works them out differently trusts those of the older one.
- **Every `begin` that returns `kRun` needs one `finish`**, on every way out, also right before notch ends itself by a
  signal. Without it, a shared Output that was overwritten can still count as up to date.
- **Text and disk differ for paths in `inputs` and `outputs`.** Whether Outputs overlap or hold an Input, and what an
  entry with `!` leaves out, also of what another Project's list finds, is decided on the text of the path, without following symlinks; an entry that includes does
  follow one that it names.
- **notch reads Inputs on the thread that handles events**, so with `-j` output and Ctrl-C wait meanwhile.
- **Tests that use `**` as an Input** must keep notch's redirected output and other files that change out of the
  Project folder, or the Target never is up to date.
- **One `ProcessGroup` at a time, used from one thread.** It takes over signal handling for the whole
  process and restores it when it is destroyed. With `-j` or a needed Service, one serves the whole run, so what a Step leaves
  in the background lives until the run ends; without it, until its `parallel` list ends. A test that runs a Parallel Target in process and then
  sends itself a signal gets it as an event.
- **SIGPIPE is ignored while a `ProcessGroup` lives**, so writing to a closed pipe sets the stream's error
  state instead of ending notch. Check the stream after a flush, as `parallel_run.cc` does; the Steps get
  the old handling back. Unwritten bytes can stay in the stdio buffer (macOS), so `main.cc` doesn't let
  the exit write them again once SIGPIPE is back.
- **`ProcessGroup::discard` is only for ready checks.** It kills a Step at once, without asking, and gives no event for
  it, not even its end. The event loop would wait forever for a Target whose Step was discarded.
- **`finish` can come long after a Service failed.** One that isn't ready in time, or whose check can't start, runs
  on with `--keep-going`, and its `outputs` count as being written until its Shell has ended. So `finish` isn't
  the moment of the failure line, and for a Service that the run needs it never says that it succeeded.
- **Ended Shells stay unreaped until the stop**, except those of ready checks, on Unix, because their process id is also the id of the
  process group, which must not be reused and then signalled. So they show up as zombies, with `-j` one for every Step until
  the run ends, which counts towards the system's process limit, and nothing in notch may call `waitpid(-1)`.
- **The stdin of an ended Step stays open while a process reads it** on Unix, because what a Step left in the
  background must not see it end. `ProcessGroup::start` closes the ones without a reader, so a run with `-j` can have
  more Steps than the open-file limit. On Windows, notch frees the stdin, handles and output
  buffers of an ended Step once none of its processes is left, so only a Step that left a process behind keeps them,
  until that process ends or the run does.
- **Tests run at the same time**, as many as there are cores, each in a process of its own. A test that can't share the
  machine with others has to be marked to run alone in [`tests/CMakeLists.txt`](tests/CMakeLists.txt), with the reason
  next to it. Passing with `-j 1` doesn't show that a test can run next to others.
- **Killed children aren't waited for.** A process of a Step can be there for a moment after `runParallel`
  returned, so a test that checks that nothing is left has to poll.
- **`/bin/sh` differs**: dash on Ubuntu, bash on Arch and macOS. dash has no `set -m` without a terminal and may
  write "Terminated" to stderr. Tests may not depend on either.
- **A Shell can miss a Ctrl-C** when the program it waits for just ended by itself: bash then goes on
  with the next one. A trap doesn't help with bash 3.2, the `sh` of macOS, which can lose the SIGINT and never run
  it. So a Step in a test that has to act on a SIGINT may not start programs in a loop, such as `sleep`, nor
  run one just before the signal: it writes its file with `: > file` instead of `touch`. A Step without a trap then
  ends with `exec sleep 60`, and one with a trap waits in `while :; do :; done`, which keeps a core busy, so only
  until the signal. SIGTERM and SIGQUIT don't have this problem.
- **After `fork()`** in `process_posix.cc` and `process_group_posix.cc`, the child may make only async-signal-safe calls;
  build everything it needs before.
- **Exit codes live in `cli.h`**, so `runner.cc`, `parallel_run.cc`, `version_command.cc`, `version_steps.cc`,
  `chosen_versions.cc` and `workspace_version.cc` include the layer above them.
- **`clang-format off` around the first include** in `discovery.cc`, `project_loader.cc`,
  `project_version.cc`, `workspace_loader.cc`, `workspace_version.cc` and `changelog.cc` is deliberate: their own header
  has another name (such as `project.h`), so the formatter would move it.
- **The formatter version matters**: lint expects the one in `.clang-format-version`. The
  pre-commit hook checks the files on disk, not the staged content.
- **The first configure of a build folder needs the network**, for toml++ and GoogleTest.
- **Churn** is highest in `cli.cc`, `cli.h` and the two `CMakeLists.txt` files: every feature touches them.
