# Plan: Services

- **Spec:** [0014](../specs/0014-services.md)
- **Branch:** `feat/services`
- **Status:** In progress

## Tree

```
core ─┬─► A. Project file ─────────┬─► H. Refusal ─────────┐
      ├─► B. Needs of a Run order ─┴──┐                    │
      │                               ├─► G. Runner ───────┤
      ├─► C. ProcessGroup, Unix ─┬─► F. Loop               ├─► integration
      ├─► D. Ready check, lines ─┘                         │
      ├─► E. ProcessGroup, Windows ────────────────────────┤
      └─► I. README ───────────────────────────────────────┘
```

| Task | Needs |
|------|-------|
| A, B, C, D, E, I | core |
| F | C, D |
| G | B, F |
| H | A, B |

## Core contract

The headers and CMake files below are frozen once the core is done. The core also touches some `.cc`
files, only to make everything compile. Those then belong to the task that owns them.

- **Files:** in `src/notch/`: `project.h`, `dependency_graph.h`, `process.h`, `step_report.h`,
  `ready_check.h` (new), `target_check.h`, `parallel_run.h`, `runner.h`; `CMakeLists.txt`,
  `tests/CMakeLists.txt`.
- **Stubs:** `ready_check.cc`, `step_report.cc`, `run_order.cc`, `runner.cc`, `parallel_run.cc`,
  `process_group_posix.cc`, `process_group_windows.cc`, and new test files that hold only their includes:
  `tests/ready_check_test.cc`, `tests/parallel_run_services_test.cc`,
  `tests/service_end_to_end_test.cc`. All new files are registered in CMake.
- **Header comments are the contract**, as everywhere in this repository. Write the rules below, and those
  of the spec that belong there, into them in full.

**`project.h`**

- `Target` gets `std::string ready = {}` (empty when it isn't a Service) and
  `std::chrono::seconds ready_timeout{60}`, both last, so that existing aggregate initialization compiles.
- The comment of `loadProject` gets the six problems of the spec.

**`dependency_graph.h`**

- `TargetEdges` gets `bool is_service = false`. `findBlockedEntries` never gives an entry whose edges have it.
  It still follows the edges of a Service.

**`process.h`**, `ProcessGroup`

- `struct TimedOut {}` joins `Event`.
- `std::optional<Event> next(std::optional<std::chrono::steady_clock::time_point> until = std::nullopt)`.
  Events that are there come first. Once `until` has passed, `next` looks once more at what happened, gives
  that, and then gives `TimedOut`. So `until` may be in the past, and a Step that never stops writing
  can't hold `TimedOut` up. Without `until` nothing changes.
- `void discard(StepId id)`: kills at once everything that Step still has, drops its events that weren't given
  yet, and frees its process table entry, descriptors and buffers. That id gives no event afterwards, also no
  `Killed`. It may be called before or after the Step's `Ended`, and before or after `askToStop`. A second call
  does nothing. Other ids don't change, and the id isn't used again. It doesn't wait for a process
  that notch may not signal.

**`ready_check.h`** (new, internal, no processes and no clock of its own)

- Constants `kReadyCheckInterval` (200 ms) and `kMaxCheckOutput` (64 KiB for each stream).
- `struct LastCheck { std::optional<StepResult> result; std::string out; std::string err; }`, where an empty
  `result` means that it was still running. It is defined in `step_report.h`, which `ready_check.h` includes.
- `class ReadyCheck`, for one Service, with `Clock = std::chrono::steady_clock`:
  - `ReadyCheck(Clock::time_point started, std::chrono::seconds timeout)`: `started` is when the last Step started;
  - `enum class Action { kWait, kStartCheck, kGiveUp }`, and `Action dueAt(Clock::time_point now) const`. The
    first check is due at once, and `kGiveUp` goes before `kStartCheck`;
  - `Clock::time_point nextMoment() const`: when `dueAt` can next give something else than `kWait`;
  - `void checkStarted()`, `void addOutput(OutputStream stream, std::string_view bytes)`;
  - `bool checkEnded(const StepResult &result, Clock::time_point now)`: true when the Service is ready;
  - `LastCheck lastCheck() const`, once a check was started.

**`step_report.h`**

- `writeEndedWhileNeeded(log, shown_name)`, `writeNotReady(log, shown_name, std::chrono::seconds timeout)`,
  `writeCheckStartFailure(log, shown_name, const StepStartError &)`.
- `writeLastCheck(log, shown_name, name_width, const LastCheck &)`: its line, and then its stdout and stderr through
  `PrefixedOutput`.

**`target_check.h`**

- `begin`: a Service that `target` depends on is ready instead of succeeded, and is still between its own
  `begin` and `finish`.
- `finish`: for a Service that the run needs, always with false, and only once its Shell has ended or
  everything has stopped. So one that failed by its time limit gets it later than its failure line. This
  is what makes its `outputs` count for as long as it runs.

**`parallel_run.h`**

- `StageTarget` gets `std::vector<const Target *> needs = {}`: the Services among its own Dependencies, each a
  Target of an earlier stage of the call. What those need themselves follows from their own `needs`.
- `StageTarget` gets `bool is_needed_service = false`: the run needs it, so it gets a ready check and a time limit.
- `ParallelStage` gets `std::vector<const Target *> needs = {}`: the same for the Parallel Target itself. Its
  `targets` may be empty when `needs` isn't. Such a stage takes no Job and has ended as soon as its turn came.
  The first stage always has a Target.
- `ParallelResult` gets `std::vector<const Target *> skipped = {}`: the Targets that never began, in stage
  order, only when `failed` has entries.
- The comment of `runParallel` gets the rules of task F.

**`runner.h`**

- `std::string shownName(const QualifiedName &name, NameStyle style)`, moved out of `runner.cc`.
- `std::set<QualifiedName> neededServices(projects, std::span<const RunStage> order)`: every Service that is in
  the `ownDependencies` of a Target in the order, also of a Parallel Target or a listed one. A run needs a
  Service when this isn't empty.
- `struct EndlessService { QualifiedName service; QualifiedName next; }` and
  `std::optional<EndlessService> findEndlessService(projects, order)`: the refusal of the spec, for a run without `-j`.
- The comment of `runTargets` says how a run that needs a Service runs, with and without `-j`.

**Stub behaviour:** `next` ignores `until`, `discard` does nothing, `ParallelRun` ignores `TimedOut`, `ReadyCheck`
always waits, the new functions write or return nothing.

- **Verify:** `notch run build`, `notch run test -- -j 8` and `notch run lint` pass, with no existing test changed.
- [x] Done

## Tasks

Every task: work test-first against real files and processes, follow `CODING_STANDARDS.md`, and run `notch run
format` on your own files only. Tests may not rely on short sleeps: wait for a file or a line of output.
Steps in tests are POSIX `sh`, without `curl` or `node`: a ready check is `test -f <file>` or a small script.
Use a build folder of your own when tasks share a checkout.

### A. The Project file accepts and checks Services

- **Needs:** core
- **Owns:** `src/notch/project_loader.cc`, `src/notch/workspace_loader.cc`, `src/notch/dependency_graph.cc`,
  `tests/project_loader_test.cc`, `tests/workspace_loader_test.cc`, `tests/dependency_graph_test.cc`,
  `tests/project_command_test.cc`
- **Brief:** Read `ready` and `ready_timeout` into `Target`, with the six problems of the spec at their
  positions. `ready_timeout` must be a TOML integer, so `1.5`, `60.0` and `"60"` are refused. Next to `parallel`, a
  key gets only the `parallel` problem, but its value is still checked. So no `'ready_timeout' needs
  'ready'` there, and no `inputs` with `ready`. When both `inputs` and `ready` are there without `parallel`, the
  problem is at the `inputs` key. Set `is_service` in the graphs of both loaders. In `project_loader.cc` it follows
  from the `ready` key being there, whatever its value, so that one mistake doesn't give a second problem.
  `findBlockedEntries` leaves out Services, but a non-Service that a Service depends on is still blocked. A
  cycle through a Service is still reported. `notch project` lists a Service like any other.
- **Verify:** `notch run test -- -R "ProjectLoader|WorkspaceLoader|DependencyGraph|BlockedEntries|ProjectCommand"`,
  after checking with `ctest -N` that the expression matches the suites of all four files.
- [x] Done

### B. A Run order tells which Services it needs

- **Needs:** core
- **Owns:** `src/notch/run_order.cc`, `tests/run_order_test.cc`
- **Brief:** Write `neededServices` and `findEndlessService`. `runOrder` itself doesn't change. Add tests that pin
  what the rest builds on: with `dev = [bundler, server]` and `server` depending on `bundler`, `bundler` gets its own
  stage before `dev`, in either list order. No Target ever depends on another one in the same `listed`.
  `findEndlessService` looks for the first stage whose own `target` is a Service that isn't needed, followed by a later
  stage with something to run (Steps, or a non-empty `listed`). A Service in a `listed` never counts. Cover
  `api web`, `api test`, `build api`, `mail seed`, `api seed` where `seed` needs `mail`, and two Projects.
- **Verify:** `notch run test -- -R "RunOrder|WaitsFor|OwnDependencies|OutsideDependency"`, checked with `ctest -N` as in A.
- [x] Done

### C. ProcessGroup waits until a moment and discards a Step, on Unix

- **Needs:** core
- **Owns:** `src/notch/process_group_posix.cc`, `tests/process_group_test.cc`
- **Brief:** `next(until)`: when no event is waiting and the last `update` was at or after `until`, give `TimedOut`;
  otherwise update, and let `poll` wait no longer than `until`. Round the wait up, so that it doesn't spin.
  `discard`: SIGKILL to the process group while the Shell is still unreaped, so that the id can't be another
  process's, then reap, close the descriptors and drop its queued events. A Shell that notch may not signal is
  not waited for: try to reap it again in later updates. A small entry may stay in `steps`, since ids are indexes, but it
  must not slow down `wait`, `settleAll`, `continueStop`, `signalAll` or the destructor, nor signal an id that was
  reaped. Test: events before `TimedOut`; `until` in the past; `TimedOut` next to a Step that never stops writing;
  Ctrl-C while waiting; discarding a running Step, an ended one, and one with a background child; no
  events after it; a second call; discarding during a stop; no zombie and no open descriptor after 100
  discarded Steps, while another Step runs on.
- **Verify:** `notch run test -- -R ProcessGroupTest --repeat until-fail:5`
- [x] Done

### D. The ready check and its lines

- **Needs:** core
- **Owns:** `src/notch/ready_check.cc`, `src/notch/step_report.cc`, `tests/ready_check_test.cc`, `tests/step_report_test.cc`
- **Brief:** Write `ReadyCheck` as a pure state machine, tested with made-up moments. The next check is due 200 ms
  after the previous one ended, and none while one runs. The time limit counts from `started` and also passes while
  a check runs. `lastCheck` gives the running check when it wrote something or when none has ended, and
  otherwise the last one that ended. Output of older checks is dropped, and of each stream only the last
  64 KiB is kept, without holding much more in memory. In `step_report.cc`, write the lines exactly as in the spec's
  Failure section. An interrupted check is shown as `killed by signal 2`. The output is stdout first, then
  stderr, all to `log`, each ending with a newline.
- **Verify:** `notch run test -- -R "ReadyCheck|StepReport"`
- [x] Done

### E. ProcessGroup waits until a moment and discards a Step, on Windows

- **Needs:** core
- **Owns:** `src/notch/process_group_windows.cc`, `tests/process_group_windows_test.cc`
- **Brief:** The same contract as C. For `TimedOut` next to a Step that never stops writing: once `until` has passed,
  post a marker packet with a key of its own to the completion port, and give `TimedOut` when it comes out and the events
  before it were given. The interrupt key is 0 and Steps start at 1, so make room for the marker key. A marker
  that is still in the port from an earlier call must not give an early `TimedOut`. `discard`: end the job, stop the
  `EndWatch`, cancel both reads, and free the `RunningStep` only when no read is under way any more, since Windows
  writes to its buffers until then. Packets for a discarded id can still arrive and must be ignored. Every loop over
  `steps` has to skip freed entries, and the destructor has to wait for reads that a discard cancelled. Port the tests of C
  that make sense here.
- **Verify:** this can't be compiled on Linux, so only the `windows-latest` job of CI proves it. Until then: review it
  against the contract and `notch run lint`. The box is ticked when that job is green.
- [x] Done

### F. The event loop runs Services

- **Needs:** C, D
- **Owns:** `src/notch/parallel_run.cc`, `tests/parallel_run_test.cc`, `tests/parallel_run_services_test.cc`,
  `tests/target_check_test_support.h`, `tests/parallel_run_test_support.h` (new, optional: the fixture that both tests share)
- **Brief:** Applies to Targets with `is_needed_service`. All others behave exactly as now.
  - **Ready.** Add a state between begun and ended. When the last Step starts, make a `ReadyCheck` and start the first
    check with the Service's folder and `env`, without an echo. Pass the earliest `nextMoment` to `next`, and act on
    `TimedOut` with `dueAt`. Keep the output of checks out of `out` and `log`. Call `discard` on every check as soon
    as it ends. `waits_for` is met by a Target that succeeded or is ready.
  - **Needed.** Work it out again after each change, in two passes. Forwards: a stage that hasn't begun is skipped when
    something in its `waits_for` failed or is in a skipped stage. Backwards: a stage that isn't skipped and hasn't
    ended needs its `needs`; an ordinary Target that isn't skipped and hasn't ended needs its `needs`; a needed Service
    passes the need on to its own `needs` while it is needed itself.
  - **Jobs.** A stage gives its Job back when each of its Targets has ended, failed, is ready, or isn't needed any more.
  - **No longer needed.** Before it began: a stage with only such Services never starts. Before it was ready:
    discard its check, and start no further Step. In both cases, and when it ends later, it hasn't failed.
  - **Failure.** The four causes of the spec. For the time limit: the failure line, `writeLastCheck`, then the stopping
    line. With `--keep-going` the process of a Service that wasn't ready in time runs on, and its later `Ended` changes
    nothing but `finish`. The stopping line names every other Target that began and still runs, ready Services included.
  - **End of the run.** When every ordinary Target has ended or is skipped and every stage has ended, is skipped or
    holds only Services that aren't needed. Services then count as what was left behind: no stopping line, the exit
    code stays, and Ctrl-C while they stop is handled as it is now.
  - **Stopping.** Discard every running check before `askToStop`, and pass no `until` any more. Call `finish` once for each
    `begin`, as `target_check.h` says.

  Step ids no longer belong only to Steps of Targets, so `steps_` can't stay a vector indexed by id. Test every item
  under Waiting, Running, Failure and Stopping in the spec that can be shown without a Project file.
- **Verify:** `notch run test -- -R ParallelRun --repeat until-fail:5`
- [x] Done

### G. runTargets picks the way to run

- **Needs:** B, F
- **Owns:** `src/notch/runner.cc`, `tests/runner_test.cc`, `tests/up_to_date_end_to_end_test.cc`
- **Brief:** When `neededServices` isn't empty, run through `runTogether`, with 1 Job when `-j` isn't given. Fill `needs`
  (the `ownDependencies` that are Services) and `is_needed_service` for each Target, and `needs` of the stage for a
  Parallel Target. Pass a stage without Targets on only when it needs a Service, so that runs without Services don't
  change. The summary also names a stage as skipped when all its Targets are in `ParallelResult::skipped`.
  `UpToDateCheck` needs no change. Prove that with tests: what depends on a Service runs again although its own
  `inputs` didn't change; a Target whose `outputs` overlap those of a running Service isn't up to date
  in the next run. Also test: a Service alone inherits notch's stdin and gets no check; `mail seed`; one process for two
  Targets that need it, with and without `-j`; a Parallel Target with nothing left to start that depends on a Service;
  `--keep-going` with a failed Service and with one that never had to start; qualified names across two Projects.
- **Verify:** `notch run test -- -R "Runner|UpToDate"`
- [x] Done

### H. A run that would never go on is refused

- **Needs:** A, B
- **Owns:** `src/notch/cli.cc`, `src/notch/cli.h`, `tests/run_command_test.cc`, `tests/workspace_command_test.cc`
- **Brief:** In `runRun`, without `-j`, call `findEndlessService` on the Run order right after the check of outside
  entries and before the Shell is looked for. Print the line of the spec with `shownName`, in the style that
  the run would have, and exit 2. Nothing may have run. Cover `api web`, `api test`, `--all serve` with two Projects
  (qualified names), and that a wrong name or a broken Workspace is reported first. `build api` and `-j 2 api web`
  aren't refused; use Services that end by themselves for those.
- **Verify:** `notch run test -- -R "RunCommand|WorkspaceCommand"`
- [x] Done

### I. The README explains Services

- **Needs:** core
- **Owns:** `README.md`
- **Brief:** A section "Waiting for a server" after "Using more cores", in the tone of its neighbours: the `mail` and
  `seed` example, `ready_timeout`, a bundler and a server in one `parallel` list, what happens when a Service isn't
  ready in time, and the refusal with its two ways out. Say that every Target loses the terminal in such a run, that
  Services stop at the end of the run, and that a `ready` that finds an old file or an old server passes too soon.
  Link to spec 0014.
- **Verify:** every example is valid by the spec's file format. Integration runs them.
- [x] Done

## Integration

- **Wires:** nothing new at the entry points: G and H connect the parts. Integration owns
  `tests/service_end_to_end_test.cc`, `ARCHITECTURE.md` (modules, the flow of a run with a Service, hazards: what
  `discard` may be used for, and `finish` that comes late), `GLOSSARY.md` when names in the code changed, the ticks
  in the spec, and its status in the spec and in `docs/specs/README.md`.
- **Verify:**
  - `tests/service_end_to_end_test.cc` drives the built notch on real Project files. One test or more for each
    criterion, by the headings of the spec:
    - **Project file:** covered by A. Here only that the examples of the spec and the README load.
    - **Waiting:** `seed` with `mail`; a check that fails twice, counted in a file; the bundler and server list; a
      Service in another Project, with qualified names.
    - **Running:** `mail` alone; without `-j`, `-j 1` and `-j 2`; every refusal and its exit code 2.
    - **Failure:** each line of the Failure table; a hanging check; a slow first Step; `--keep-going`.
    - **Stopping:** Ctrl-C and SIGTERM through `RunningNotch`; no process left, by polling; no zombies, from `/proc`
      on Linux.
  - Existing behaviour: `notch run test -- -j 8` passes in full, and the new suites pass with `--repeat until-fail:10`.
  - `notch run lint`.
  - CI is green on Linux, macOS and Windows. This needs a push of the branch, so ask the user first.
- [x] Done

## Deviations

Where these differ from the text above, these and the header comments count.

- **Core, `waits_for`:** a Service in `waits_for` that isn't needed any more doesn't hold up the stage. By the
  plan's rule such a stage could wait forever for a Service that never starts.
- **Core, needs of a stage:** a stage stops needing its `needs` when each of its ordinary Targets has ended and none
  of its Services is needed, and one without Targets once its turn came. By the plan's "hasn't ended", a stage with
  only Services could keep the run from ending.
- **Core, a check that can't start:** with `--keep-going`, the Service runs on until the end of the run, like one that
  wasn't ready in time.
- **Core, mixed stages:** a Service that isn't needed any more doesn't start, also in a list with ordinary Targets.
- **A** also owns the comment of `workspace.h` on list entries that may not be depended on: Services are the exception.
- **C** adds a `TimedOut` branch where `process_group_test.cc` ends its chain of events in a plain `else`.
- **D** may change the private part of `ReadyCheck` in `ready_check.h`.
- **G** replaces the rule for skipped stages in the summary: in a run that needs a Service, a stage with Targets is
  skipped exactly when all of them are in `ParallelResult::skipped`. The old rule would also name a Target that ran
  fine before its Service crashed.
- **C, outside the brief:** `hasOnlyZombies` threw when a process ended while its `/proc` entry was read, which could
  crash notch during a stop. That bug is older than this feature, and is fixed in a commit of its own.
- **G, known limit:** a Parallel Target with nothing left to start isn't in `ParallelResult::skipped`. When its turn
  came and its Service crashed later, the summary of `--keep-going` still calls it skipped. Only that line is wrong.
