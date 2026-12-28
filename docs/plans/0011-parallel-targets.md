# Plan: Parallel Targets

- **Spec:** [0011](../specs/0011-parallel-targets.md)
- **Branch:** `feat/parallel-targets`
- **Status:** In progress

## Tree

```
core ─┬─► A project file ──┬─► A2 workspace file ─┐
      │                    └─┐                    │
      ├─► B run order ───────┼─► G command line ──┤
      │        └───────────┐ │                    │
      ├─► C Unix group ────┼─┼──────┐             │
      ├─► E prefixed output┴─┴─► F runner ────────┼─► integration
      ├─► D Windows group ────────────────────────┤
      └─► H docs ─────────────────────────────────┘
```

Waves: core, then A B C D E H, then A2 F G, then integration.

| Task | Needs |
|------|-------|
| A, B, C, D, E, H | core |
| A2 | A |
| F | B, C, E |
| G | A, B |

## Core contract

Header comments are full contracts here, so write them in full: later tasks code against them.

**Frozen** (no task edits these):

- `src/notch/project.h`
  - `Dependency` becomes `TargetReference`, with the same members.
  - `Target` gets `std::vector<TargetReference> parallel = {};` as its last member. Without the
    initializer, `-Wextra` rejects the tests' aggregate initialization.
  - The comments of `Target::steps` (empty for a Parallel Target) and `loadProject` (the
    problems of spec 0011 that it finds, and which it leaves to `loadWorkspace`).
- `src/notch/workspace.h`: comments only, for stages 4 and 5 and what a loaded `Workspace` guarantees.
- `src/notch/dependency_graph.h`: `findDependencyCycles` stays. New, for both loaders:

  ```cpp
  // What one Target leads to, by name: plain within a Project, qualified in a Workspace.
  struct TargetEdges {
      std::vector<std::string> depends_on;
      std::vector<std::string> parallel;
  };

  // An entry of a Parallel Target's list that has to finish before the list starts.
  struct BlockedEntry {
      std::size_t entry;                     // index in the list
      std::optional<std::size_t> dependent;  // the first other entry that depends on it, or
                                             // std::nullopt when the Parallel Target does
  };

  // In list order, at most one per entry; the Parallel Target goes before another entry.
  std::vector<BlockedEntry> findBlockedEntries(const std::map<std::string, TargetEdges> &graph,
                                               const std::string &parallel_target);
  ```

- `src/notch/runner.h`
  - `struct RunStage { QualifiedName target; std::vector<QualifiedName> listed; };` and
    `std::vector<RunStage> runOrder(...)`. `listed` is empty for a Target with Steps, and for a
    Parallel Target whose whole list already ran.
  - `enum class EntryKind { kDependsOn, kParallel };` and `OutsideDependency::kind`.
  - `runTargets(projects, targets, args, style, shell, out, log)`.
- `src/notch/process.h`: `runStep` and `runCaptured` don't change. New:

  ```cpp
  enum class OutputStream { kOut, kErr };

  enum class StopRequest {
      kEnd,        // SIGTERM on Unix
      kInterrupt,  // SIGINT on Unix; both are Ctrl-Break on Windows
  };

  class ProcessGroup {
  public:
      using StepId = std::size_t;

      struct Output { StepId id; OutputStream stream; std::string bytes; };
      struct Ended { StepId id; StepResult result; };
      struct Killed { StepId id; };
      struct Interrupted {};
      struct EndRequested {};
      using Event = std::variant<Output, Ended, Killed, Interrupted, EndRequested>;

      explicit ProcessGroup(std::chrono::milliseconds grace_period);
      ~ProcessGroup();  // not copyable or movable

      StepId start(const Shell &shell, std::string_view step, const std::filesystem::path &cwd,
                   const std::map<std::string, std::string> &env);
      std::optional<Event> next();
      void askToStop(StopRequest request);
      void killAll();
      [[noreturn]] void endNotch();

  private:
      struct Impl;
      std::unique_ptr<Impl> impl_;
  };
  ```

  The comments must promise:
  - At most one `ProcessGroup` lives at a time, used from one thread. The constructor and
    `start` throw `StepStartError`; `next` doesn't. `start` isn't called after `askToStop` or `killAll`.
  - Every started Step gives exactly one `Ended`, when its Shell ends, after all output the
    Shell itself wrote. `Output` for that id can still follow, from processes it left behind.
  - `next` blocks until there is an event. It returns `std::nullopt` only after `askToStop` or
    `killAll`, once everything has ended and all output was given.
  - `askToStop` reaches every process of every Step, also of ended ones. A second call does
    nothing. When the grace period is over, whatever still runs is killed, with one `Killed` per
    Step concerned, in start order. `killAll` kills at once and gives no `Killed`.
  - A SIGHUP that was ignored when the group was constructed stays ignored, also in the Steps.
  - Every Ctrl-C gives one `Interrupted`. `endNotch` ends notch by the signal behind the last
    `EndRequested`; call it only after one, once `next` returned `std::nullopt`.
  - While it lives, writing to a closed pipe is an error for notch instead of its end, and on
    Windows notch's stdout and stderr don't translate line ends. Callers flush both before
    constructing and before destroying it.
  - The destructor kills what still runs and restores all signal handling. A signal that came
    in but wasn't reported is then raised again.
- `src/notch/prefixed_output.h`, internal:

  ```cpp
  constexpr std::size_t kMaxLineSize = 64 * 1024;

  // Turns the bytes of one Step's stdout or stderr into prefixed lines.
  class PrefixedOutput {
  public:
      PrefixedOutput(std::string_view name, std::size_t name_width, std::ostream &stream);
      void write(std::string_view bytes);  // writes every line that is complete; doesn't flush
      void finish();                       // writes text without a newline as a line; may be repeated
  };
  ```

- `src/notch/parallel_run.h`, internal:

  ```cpp
  constexpr std::chrono::milliseconds kStopGracePeriod = std::chrono::seconds(5);

  struct ListedTarget {
      std::string shown_name;
      const Target *target;
      std::filesystem::path root;  // of the Target's own Project
  };

  // Runs targets at the same time. Not empty. name_width is that of the longest name in the
  // whole list. Returns kExitOk, kExitTargetFailed or kExitInterrupted, or ends notch by the
  // signal it was sent. The killed line gives grace_period in whole seconds.
  int runParallel(std::span<const ListedTarget> targets, std::size_t name_width, const Shell &shell,
                  std::ostream &out, std::ostream &log,
                  std::chrono::milliseconds grace_period = kStopGracePeriod);
  ```

- `src/notch/cli.h`: comments only: the exit codes and `run`.
- `CMakeLists.txt`, `tests/CMakeLists.txt`: every new file below. `process_group_test.cc` is built on
  Unix only, `process_group_windows_test.cc` on Windows only.

**Prepared, then owned by a task:**

- The rename and the new signatures in every existing `.cc` and test file that uses them, with
  behaviour unchanged. `cli.cc` passes `out`; `runner.cc` walks the stages and runs those with Steps.
- Stubs, so that everything links: `findBlockedEntries` returns nothing; `ProcessGroup`'s constructor
  throws `StepStartError("not built yet")`; `PrefixedOutput` and `runParallel` do nothing.
- New files that hold only their namespace until their task fills them: `process_posix_support.{h,cc}`,
  `process_windows_support.{h,cc}`, `step_report.{h,cc}` and the new test files.

- **Verify:** `notch run lint && notch run test -- -j 8`: builds without warnings and all 1117 existing
  tests pass. `grep -rwn Dependency src tests --include=*.cc --include=*.h` finds the word only in comments
  and test names. Push, and CI is green on macOS and Windows too.
- [x] Done

## Tasks

### A. A Project file with `parallel` loads, or gives every problem

- **Needs:** core
- **Owns:** `src/notch/dependency_graph.cc`, `src/notch/project_loader.cc`,
  `tests/dependency_graph_test.cc`, `tests/project_loader_test.cc`, `tests/project_command_test.cc`
- **Brief:** Implement `findBlockedEntries` and read `parallel` in `loadProject`.
  - `findBlockedEntries`: from the Parallel Target follow only its `depends_on`; from another entry follow
    its `depends_on`; beyond that follow both kinds. Never walk through the Parallel Target itself, and
    end on graphs with cycles. Edges to names that aren't keys are ignored.
  - Within one file, report every problem of the spec's table except unknown Projects, and names that
    another Project has. Read the messages and positions from the table and the readings in Decisions.
    An entry gets the first problem that applies. The nested and "depends on it" checks need all
    Targets, so they come after the loop over the table.
  - `requireKey` for `command` applies only without `parallel`. With both keys, report that and still
    check the entries. `cwd` and `env` next to `parallel` are reported at their key.
  - Cycles run over `depends_on`, then `parallel`. The position is the value of the key that leads to the
    second name, `depends_on` when both do. Self-references and unknown names are not edges; an entry
    that is itself a Parallel Target is one.
  - A qualified entry goes in `Target::parallel` with its Project, unchecked, as for `depends_on`.
  - In `project_command_test.cc`: `notch project` lists a Parallel Target like any other.
- **Verify:** `notch run test -- -R 'DependencyGraph|ProjectLoader|ProjectCommand'`
- [x] Done

### A2. `parallel` across Projects is checked when the Workspace loads

- **Needs:** A
- **Owns:** `src/notch/workspace_loader.cc`, `tests/workspace_loader_test.cc`
- **Brief:** Stage 4: `parallel names unknown project '<project>'` and `parallel names unknown target
  '<entry>'`, at the entry. Stage 5: an entry in another Project that is a Parallel Target; blocked entries,
  through `findBlockedEntries` over qualified names; and cycles, over `depends_on`, then `parallel`, at the
  entry that leads to the second name. An entry gets the first problem that applies. Everything stays in
  Member order, then by position. Problems within one Project already ended the load in stage 2, so nothing
  is reported twice. Also test an entry in the Project itself that is blocked only by way of another Project.
- **Verify:** `notch run test -- -R WorkspaceLoader`
- [x] Done

### B. The Run order has stages

- **Needs:** core
- **Owns:** `src/notch/run_order.cc`, `tests/run_order_test.cc`
- **Brief:** For a Parallel Target, visit its own Dependencies, then those of each listed Target in list order,
  then add one stage with the listed Targets not visited yet, and mark them visited. An entry with an empty
  `project` is in the Parallel Target's own Project. `findOutsideDependency` walks the same way and returns the
  first `depends_on` or `parallel` entry whose Project is missing, with its `kind`. Cover: `run a dev`,
  `run dev a`, two lists that share an entry, a list that already ran entirely, a Dependency shared by two
  entries, a Target that depends on a Parallel Target, and the same Target name in two Projects.
- **Verify:** `notch run test -- -R 'RunOrder|OutsideDependency'`
- [x] Done

### C. `ProcessGroup` works on Unix

- **Needs:** core
- **Owns:** `src/notch/process_group_posix.cc`, `src/notch/process_posix.cc`,
  `src/notch/process_posix_support.{h,cc}`, `tests/process_group_test.cc`, `tests/process_test.cc`
- **Brief:** Move the helpers of `process_posix.cc` that both need (descriptors, pipes, environment, child errors)
  to `process_posix_support`, in a commit of its own, then build the group on `fork`, `setpgid` and `poll`.
  What is easy to get wrong:
  - Each Step gets its own process group, set in both parent and child. Block signals around `fork`, and
    reset handlers in the child before unblocking: a signal in between must not reach notch's self-pipe, or
    one Ctrl-C counts twice. The Step starts with default SIGINT and SIGQUIT, and with the SIGPIPE and signal
    mask that notch had. Only async-signal-safe calls after `fork`.
  - Handlers for SIGINT, SIGTERM, SIGHUP, SIGQUIT and SIGCHLD write to a non-blocking self-pipe. Ignore SIGPIPE.
    Leave SIGHUP alone when it is already ignored; the Steps then inherit that.
    SIGCHLD coalesces, so check every child. Never `waitpid(-1)`: the process may have other children.
  - stdin is the read end of a pipe whose write end only notch holds and never writes to.
  - Leave an ended Shell unreaped (`waitid` with `WNOWAIT`) until the stop, so its group id can't be reused and
    signalled by mistake. At the stop: signal the group, reap, then probe with `kill(-pgid, 0)` every few
    milliseconds. ESRCH means empty, and so does EPERM, which macOS gives for zombies. After SIGKILL reap
    the Shell but don't wait for the group to be empty: in a container nobody may reap its orphans.
  - Don't wait for end-of-file to finish: a daemon that left the group can hold a pipe open. Drain what is
    there when a Shell ends, before its `Ended`, and again when all groups are gone.
  - A stop with nothing left running returns at once.

  Test with short grace periods: two Steps at once; 2 MiB on both streams; `cwd` and `env`; a missing `cwd`;
  stdin that neither gives nor ends; a child of a running and of an ended Shell; one that ignores SIGTERM; one that
  ends in time with last output; `killAll` during the grace period; SIGINT and SIGTERM to the test process as
  events; an ignored SIGHUP that gives none; the destructor; restored handlers; and no leaked descriptors.
- **Verify:** `notch run test -- -R Process`, and `ctest --test-dir build/debug -R ProcessGroup --repeat until-fail:50 -j 8`
- [x] Done

### D. `ProcessGroup` works on Windows

- **Needs:** core
- **Owns:** `src/notch/process_group_windows.cc`, `src/notch/process_windows.cc`,
  `src/notch/process_windows_support.{h,cc}`, `tests/process_group_windows_test.cc`, `tests/process_windows_test.cc`
- **Brief:** Move shared helpers to `process_windows_support`, in a commit of its own, then build the group on
  job objects. What is easy to get wrong:
  - Start with `CREATE_SUSPENDED | CREATE_NEW_PROCESS_GROUP`, assign to the Step's own job, then resume. The job has
    `KILL_ON_JOB_CLOSE`, which also covers a closed console, and doesn't allow breakaway. When assigning fails,
    end the process and throw `StepStartError`.
  - Pass exactly the Step's three handles with `PROC_THREAD_ATTRIBUTE_HANDLE_LIST`, or one Step holds another's
    pipe open. stdin is a pipe that notch never writes to and keeps open.
  - Reader threads put output in a queue of limited size. No thread may outlive the object: after the jobs
    ended, cancel reads that still block.
  - A console handler turns Ctrl-C and Ctrl-Break into `Interrupted`; it runs on its own thread. Ask with
    `GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, <process id>)`. When that fails, as without a console, the grace
    period decides. A job is empty when it has no active processes.
  - `Ended` comes after what the Shell wrote, though a child may still hold the pipe.
  - Set notch's stdout and stderr to binary while the object lives, and restore the old mode.
  - `EndRequested` never happens; `endNotch` ends the process with exit code 1.

  Test what C lists, as far as it applies, with this test executable as the child program, as
  `process_windows_test.cc` does.
- **Verify:** only CI can build this: push the branch, `gh run watch`; the `windows-latest` job passes.
- [x] Done

### E. Output gets its prefix

- **Needs:** core
- **Owns:** `src/notch/prefixed_output.cc`, `tests/prefixed_output_test.cc`
- **Brief:** Implement `PrefixedOutput`: `<name>`, padding, ` | `, the text byte for byte, a newline. Hold an
  incomplete line back until its newline, `finish`, or one byte more than `kMaxLineSize`. 64 KiB followed by a
  newline is one line, however the bytes are split over calls. Cover: an empty line, `\r\n` and NUL bytes kept,
  `finish` with nothing held back, exactly 64 KiB and then `finish`, one byte more, and three times the size in one call.
- **Verify:** `notch run test -- -R PrefixedOutput`
- [x] Done

### F. A Parallel Target runs, fails and stops as specified

- **Needs:** B, C, E
- **Owns:** `src/notch/runner.cc`, `src/notch/parallel_run.cc`, `src/notch/step_report.{h,cc}`,
  `tests/runner_test.cc`, `tests/parallel_run_test.cc`
- **Brief:** `step_report` holds the echo and failure lines, shared by both ways to run. `runTargets` calls
  `runParallel` for a stage with listed Targets, skips a Parallel Target whose list already ran, and passes the
  width of the longest shown name in the whole `parallel` list. `runParallel` is one loop over `next()`:
  - Start each Target's first Step in list order, then its next Step when one ends with 0. Echo before each
    start. Each Step has its own `PrefixedOutput` per stream: `finish` both at `Ended`, before any failure line,
    and again at the end for what leftovers wrote. Flush after every event.
  - The first cause decides the exit code: a failure or `StepStartError` (also from the constructor, reported
    for the first listed Target's step 1) gives 1, then the stopping line if other Targets haven't finished. An
    interrupt gives 130 and `notch: interrupted` once all has stopped. A stream that can't be written gives 1.
    After it, start nothing, and ignore how Steps end.
  - Once all have succeeded, ask to stop anyway, for what they left behind.
  - `Interrupted` while stopping calls `killAll`. It changes the exit code to 130 only when nothing had failed.
  - `EndRequested` asks to stop when not stopping yet, and always ends in `endNotch` after flushing.
  - `Killed` gives one line per Target.

  Test with real processes and a short grace period. In-process tests cover the acceptance criteria under
  Running, Output, Input and Failure that need no signal to notch itself; integration does the rest.
- **Verify:** `notch run test -- -R 'Runner|ParallelRun'`, and the same tests with
  `ctest --test-dir build/debug -R ParallelRun --repeat until-fail:30 -j 8`
- [x] Done

### G. The command line refuses what can't run

- **Needs:** A, B
- **Owns:** `src/notch/cli.cc`, `tests/run_command_test.cc`, `tests/workspace_command_test.cc`
- **Brief:** In `runRun`, right after the names are checked and before an outside entry is looked for, refuse
  Target arguments for a Parallel Target with the spec's message, exit 2; the name is as given on the command
  line. Without a Workspace file, an entry of kind `kParallel` gives the spec's "runs ... in parallel" message
  and exit 3, while other Targets of the Project still run. These tests start no Parallel Target, so they don't need F.
- **Verify:** `notch run test -- -R 'RunCommand|WorkspaceCommand'`
- [x] Done

### H. The docs explain Parallel Targets

- **Needs:** core
- **Owns:** `README.md`, `GLOSSARY.md`
- **Brief:** README: show `parallel` with the backend and frontend example, in a few lines, next to what it says about
  Targets, and that Ctrl-C or a failure stops all. GLOSSARY, following the `glossary` skill: "In code" of
  Dependency (`TargetReference`), Parallel Target (`Target::parallel`, `runParallel`, `ProcessGroup`) and Run order
  (`RunStage`).
- **Verify:** `git diff` reads well; every symbol named exists in the headers.
- [x] Done

## Integration

- **Wires:** nothing new: `cli.cc` already reaches `runTargets`. Writes `tests/parallel_end_to_end_test.cc`, which
  runs the notch binary on real folders, and updates `ARCHITECTURE.md` with the `explore-codebase` skill: new
  files, the flow of a Parallel Target, and the hazards (one `ProcessGroup` at a time, SIGPIPE, unreaped Shells).
- **Verify:** tick each criterion in the spec with the test that proves it.
  - Project file: `notch run test -- -R 'ProjectLoader|WorkspaceLoader|ProjectCommand'`
  - Running, Output and Input: `notch run test -- -R 'RunOrder|OutsideDependency|Runner|ParallelRun|PrefixedOutput|RunCommand|ParallelEndToEnd'`.
    End to end: the two Targets that wait for each other's file; 10,000 lines each; stdout and stderr apart;
    `notch run dev | head -n 1` leaves no process; `notch run backend` has no prefixes and reads notch's stdin.
  - Failure and stopping, end to end on Unix, with signals to the binary: Ctrl-C with processes that exit 0; a second
    Ctrl-C; Ctrl-C after a failure; SIGTERM, checking that notch itself ended by it. Each checks that no process is left.
    Also SIGHUP to `nohup notch run dev`, after which everything still runs.
  - Workspaces, end to end: `["api/dev", "web/dev"]` in their own folders with qualified names.
  - By hand, in a terminal: the spec's example, with a real Ctrl-C.
  - Existing behaviour: `notch run lint && notch run test -- -j 8`, and CI green on Linux, macOS and Windows.
- [x] Done

## Deviations

- **Core:** `PrefixedOutput` got its private members `prefix_`, `stream_` and `held_back_` in the core, because
  task E doesn't own the header.
- **D:** no reader threads and no queue of limited size. Overlapped reads, ended Shells and Ctrl-C arrive on one
  I/O completion port, because a blocking read can't tell when all that the Shell wrote has been read while a child
  still holds the pipe. Memory stays limited to one 16 KiB read per stream.
- **Integration:** `main.cc`, which no task owned, now ends with `std::_Exit` when stdout or stderr has failed.
  On macOS notch otherwise ended by SIGPIPE, with 141 instead of 1, after `notch run dev | head -n 1`.
- **Integration, Windows:** Git's `sh.exe` sometimes doesn't stop on Ctrl-Break and is then killed after the grace
  period. The end-to-end test of a failure accepts that there.
