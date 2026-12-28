# Plan: Parallel runs

- **Spec:** [0012](../specs/0012-parallel-runs.md)
- **Branch:** `feat/parallel-runs`
- **Status:** In progress

## Tree

```
core ─┬─► A. Command line ──────────┐
      ├─► B. Parallel engine ───────┤
      ├─► C. Runner ────────────────┼─► integration
      ├─► D. Ctrl-C in runStep ─────┤
      └─► E. User documentation ────┘
```

No task needs another one. The core has the finished Run order and summary lines, since the
runner's tests need both. Everything that takes two tasks to show, such as `-j` through `runTargets`
or the command line, is tested in integration.

## Core contract

- **Files:** `CMakeLists.txt`, `tests/CMakeLists.txt`, and in `src/notch/`: `runner.h`,
  `parallel_run.h`, `step_report.h`, `step_report.cc`, `process.h`, `processor_count.h`, `cli.h`,
  `run_order.cc`. Tests: `tests/run_order_test.cc`, `tests/step_report_test.cc` (new),
  `tests/process_group_windows_test.cc`.
- **Also touched, then handed to its task:** `cli.cc`, `processor_count.cc` (new),
  `tests/processor_count_test.cc` (new), `parallel_run.cc`, `tests/parallel_run_test.cc`,
  `runner.cc`, `tests/runner_test.cc`. Only what the new signatures need, so that all tests pass.

The header comments are full contracts, as everywhere in this repository: write them from the spec
and the notes here. Update the parts of the existing comments that no longer hold.

**`process.h`**

```cpp
struct StepResult {
    // end and code as they are
    bool notch_interrupted = false;  // set by runStep only: notch got a Ctrl-C (or Ctrl-Break) while the Step ran
};
```

It is separate from `end`, which keeps its meaning. `ProcessGroup` leaves it false, because it has
`Interrupted` events. Stub: nothing sets it yet.

**`processor_count.h`**: `std::size_t processorCount();` gives the logical processors that notch may
run on, or 1 when that isn't known. Never 0, and not limited to 1024: the caller does that. Stub:
returns 1.

**`step_report.h`**, finished in the core. The stopping line moves here from `parallel_run.cc`, since
all three lines share their list of names.

```cpp
// "notch: stopping '<a>', '<b>'". Writes nothing when shown_names is empty.
void writeStopping(std::ostream &log, std::span<const std::string> shown_names);

// "notch: failed: '<a>', '<b>'", and "notch: skipped: ..." when skipped isn't empty.
// failed isn't empty. Both are in Run order.
void writeSummary(std::ostream &log, std::span<const std::string> failed, std::span<const std::string> skipped);
```

**`runner.h`**

```cpp
struct RunStage {
    QualifiedName target;
    std::vector<QualifiedName> listed;

    // The Targets that must have succeeded before this stage starts, each once. All have
    // Steps and are in an earlier stage.
    std::vector<QualifiedName> waits_for;
};

struct RunOptions {
    std::optional<std::size_t> jobs;  // at least 1; empty for a run without -j
    bool keep_going = false;
};

int runTargets(std::span<const Project> projects, std::span<const QualifiedName> targets,
               std::span<const std::string> args, const RunOptions &options, NameStyle style,
               const Shell &shell, std::ostream &out, std::ostream &log);
```

`waits_for` is finished in the core, in `run_order.cc`. It comes from the `depends_on` of the stage's
Target, then from that of each Target in `listed`, in order. An entry with Steps gives itself. An
entry that is a Parallel Target gives what its own `depends_on` gives, and then every Target in its
`parallel`, also those that ran in another stage. A name already there is left out. Don't walk a
Parallel Target twice for one stage, or a chain of them takes exponential time.

Test at least: a diamond, a Dependency on a Parallel Target, one whose list ran partly or wholly
elsewhere, one that depends on another Parallel Target, a listed Target's Dependency, a stage with an
empty `listed`, and plain and qualified entries across Projects.

**`parallel_run.h`** replaces `ListedTarget`:

```cpp
// A Target to run. target isn't null, has at least one Step and outlives the run. It also
// identifies the Target, so it is in only one stage.
struct StageTarget {
    std::string shown_name;
    const Target *target;
    std::filesystem::path root;
    std::span<const std::string> args = {};  // Target arguments, for the last Step
};

// Targets that start together and take one Job until all have ended.
struct ParallelStage {
    std::vector<StageTarget> targets;       // not empty
    std::vector<const Target *> waits_for;  // each in an earlier stage of the same call
};

struct ParallelOptions {
    std::size_t jobs = 1;  // at least 1: how many stages run at once
    bool keep_going = false;
    std::chrono::milliseconds grace_period = kStopGracePeriod;
};

struct ParallelResult {
    int exit_code;  // kExitOk, kExitTargetFailed or kExitInterrupted

    // Only with keep_going, and only when the run went on until nothing could start any
    // more: the Targets that failed, in the order of the stages and their targets. Empty
    // when something else ended the run, also when a Target had failed before.
    std::vector<const Target *> failed;

    // Only with keep_going: a Ctrl-C came after every Target had ended, while what they
    // left behind was stopped. It killed that at once, but wrote no line and didn't change
    // exit_code. The caller decides what it means for the run.
    bool interrupted_while_stopping = false;
};

ParallelResult runParallel(std::span<const ParallelStage> stages, std::size_t name_width,
                           const ParallelOptions &options, const Shell &shell,
                           std::ostream &out, std::ostream &log);
```

`stages` is in Run order and not empty. The function never writes the summary. Without `keep_going`,
one stage behaves in every detail as a list does today, including Ctrl-C while the leftovers of a
success are stopped: `notch: interrupted` and 130. Stub: today's code, running `stages.front()` with
`grace_period` and ignoring the rest.

A `ProcessGroup` that can't be set up counts as step 1 of the first Target of the first stage, and
the stopping line names the others of that stage. It ends the run with an empty `failed`, also with
`keep_going`.

**`cli.h`**: the comments on `run()` and the exit codes cover both options.

- **Verify:** `notch run build`; `notch run test -- -j 8`; `notch run lint`. The existing tests change
  only for the new names and signatures. Compare every symbol with the spec's Contract.
- [x] Done

## Tasks

### A. The command line takes `-j`, `--jobs` and `--keep-going`

- **Needs:** core
- **Owns:** `src/notch/cli.cc`, `src/notch/processor_count.cc`, `tests/cli_test.cc`,
  `tests/run_command_test.cc`, `tests/processor_count_test.cc`
- **Brief:** Extend `parseRunRequest` and `kUsage` as the spec's "Command line" says, and pass a
  `RunOptions` to `runTargets`. It becomes a loop with an index, because `-j` takes the next argument.
  - Errors come from left to right in one pass with `--all` and unknown options. "Given more than
    once" comes before looking at the second value. The checks on names and Target arguments stay
    after the loop.
  - The split at the first `--` comes first, so `-j --` has no value. Any other next argument is the
    value, also `--all` or a Target name.
  - Accept digits only, and don't let 30 digits overflow. `auto` is `processorCount()`, at most 1024.
    Only the exact text `auto` counts.
  - `processorCount()`: `sched_getaffinity` on Linux, since `std::thread::hardware_concurrency()`
    ignores `taskset` there (checked with GCC 16). When a fixed `cpu_set_t` is too small (`EINVAL`),
    fall back. On Windows `GetProcessAffinityMask`, falling back when it fails or gives 0. The
    fallback, and macOS, is `hardware_concurrency()`, with 1 for 0. Test on Linux by limiting the
    affinity of the test's own thread, and putting it back.
  - Cover the "Command line" acceptance criteria, including that the errors come without a
    `notch.toml`, and that both options after `--` are Target arguments. The runner still ignores the
    options in this task, so only test that valid ones are accepted and the Target runs.
- **Verify:** `notch run build && notch run test -- -j 8 -R '^(CliTest|RunCommandTest|ProcessorCount)'`,
  with the regex adjusted to the suites' names; `notch run lint`
- [x] Done

### B. `runParallel` runs stages with Jobs, and can keep going

- **Needs:** core
- **Owns:** `src/notch/parallel_run.cc`, `tests/parallel_run_test.cc`
- **Brief:** Turn the event loop from one list into a scheduler over `stages`.
  - After the start and after every Target that ended, start ready stages in order while a Job is
    free. A stage is ready when every Target in its `waits_for` has succeeded. It keeps its Job until
    all its Targets have ended, but what waits for only one of them may start as soon as that one
    succeeded and another Job is free.
  - Starting can fail at once, which with `keep_going` ends that Target and can free the Job. Do this
    in a loop, not by recursion. When nothing runs and no stage is ready, all Targets have ended:
    stop the leftovers.
  - `args` go to the last Step with `appendArguments`, also in its echo.
  - Without `keep_going`, the first failure stops everything as today. The stopping line names the
    Targets of all stages that started, except the failed one and those that finished, in the order of
    `stages` and `targets`. Stages that never started aren't named.
  - With `keep_going`, a failure writes its line, runs none of that Target's later Steps, and stops
    nothing. Interrupts, requests to end and output that can't be written end the run as today, with
    an empty `failed`. That includes output that fails while the leftovers are stopped.
  - Ctrl-C after a failure that `keep_going` let pass, while Targets still run, gives
    `notch: interrupted` and 130. After everything ended, it kills and sets
    `interrupted_while_stopping`, also when every Target succeeded. A second Ctrl-C while stopping
    after a first one still kills at once.
  - Keep `key_press_handled_` (Windows) and `endNotch` working as they do.
  - One `ProcessGroup` for the whole call, so what a Step leaves in the background lives until the
    end. A later stage can use it.
  - Test the order criteria of the spec at this level: Targets that wait for each other's files, two
    of four at once and never more, `jobs` 1 in order, the first ready stage gets a freed Job, a
    diamond, a stage of three with `jobs` 1. Prove "never more" with files that the Steps make and
    remove, not with timing.
- **Verify:** `notch run build && notch run test -- -j 8 -R '^ParallelRunTest'`, ten times in a row with
  `--repeat until-fail:10`; `notch run lint`
- [x] Done

### C. `runTargets` takes the options, skips and sums up

- **Needs:** core
- **Owns:** `src/notch/runner.cc`, `tests/runner_test.cc`
- **Brief:** Without options, nothing changes. Leave out stages of Parallel Targets with nothing in
  `listed` when it comes to running, but not when it comes to skipping.
  - **With `jobs`:** one `runParallel` over all stages that have something to run. `name_width` is the
    longest shown name of all Targets with Steps in the Run order, also those in a `listed`. The Target
    arguments go to the `StageTarget` of the named Target. No stages means `kExitOk` without a call.
  - **Without `jobs`:** one stage at a time as today: `runStep` for a Target with Steps, and
    `runParallel` with one stage and an empty `waits_for` for a list, padded to the whole list.
  - **Skipping**, the same for both: walk the stages in order. One of which something in `waits_for`
    hasn't succeeded is skipped, and its Targets haven't succeeded either. With `jobs`, do this
    afterwards with the `failed` that `runParallel` returned. A skipped stage is named by its
    `target` alone.
  - **`runParallel` returned something else than `kExitOk` with an empty `failed`:** return that code at
    once, without a summary. With a `failed`, note those Targets and go on.
  - **`interrupted_while_stopping`:** when a later stage would still run, write `notch: interrupted` and
    return `kExitInterrupted`. When none would, return `kExitTargetFailed` without a summary if any
    Target failed in this run, and otherwise write `notch: interrupted` and return `kExitInterrupted`.
  - **With `keep_going` and without `jobs`:** when `StepResult::notch_interrupted` is set, write
    `notch: interrupted` and return `kExitInterrupted`, whatever `end` and `code` are. Without
    `keep_going`, ignore it. Before each stage and before the summary, return `kExitTargetFailed` when
    `out` or `log` is in an error state.
  - At the end, when a Target failed: `writeSummary` and `kExitTargetFailed`.
  - Test here what works with the core alone: `keep_going` with Targets that have Steps, across
    Projects too, a skipped Parallel Target, and a failed `cwd`. Paths that need tasks B or D are tested
    in integration, so read them twice against the contract.
- **Verify:** `notch run build && notch run test -- -j 8 -R '^Runner'`; `notch run lint`
- [x] Done

### D. `runStep` reports a Ctrl-C that notch got

- **Needs:** core
- **Owns:** `src/notch/process_posix.cc`, `src/notch/process_windows.cc`, `tests/process_test.cc`,
  `tests/process_windows_test.cc`
- **Brief:** Fill `StepResult::notch_interrupted`. notch must survive the key press as it does now, and
  the Step must still get it with its default action.
  - **Unix:** `IgnoreInterrupts` installs a handler with `SA_RESTART` for SIGINT that sets a lock-free
    flag, instead of `SIG_IGN`. SIGQUIT stays ignored. The flag is cleared before the handler is
    installed, for every Step. The old actions come back afterwards, as the existing tests check.
  - **Windows:** the console handler sets an atomic flag. It runs in a thread of its own, so a Step can
    end just before the flag is set. Such a Step mostly ends as `kInterrupted` anyway; note it in a
    comment and don't wait for it.
  - Test on Unix with Steps that send SIGINT to notch (`kill -INT $PPID`) and then exit 0 and 1, that a
    Step without one gives false, that the flag doesn't stay for the next Step, and that a Step ended by
    SIGINT itself is still `kInterrupted`. On Windows, use the child process that
    `process_group_windows_test.cc` shows for console events, if `process_windows_test.cc` can do so
    without changing that file. Otherwise report it.
- **Verify:** `notch run build && notch run test -- -j 8 -R '^Process'`; `notch run lint`. The Windows part
  only in CI: push the feature branch once the task is on it.
- [x] Done

### E. The README and the glossary explain both options

- **Needs:** core
- **Owns:** `README.md`, `GLOSSARY.md`
- **Brief:** Extend "Running targets at the same time" in the README with `-j <n>`, `-j auto` and
  `--keep-going`: one short example with output, that only `depends_on` gives an order with `-j`
  (`notch run clean && notch run -j 4 build`), that output gets prefixes, and a link to spec 0012. In
  the glossary, fill "In code" of **Job** (`RunOptions::jobs` in `src/notch/runner.h`,
  `ParallelOptions::jobs` in `src/notch/parallel_run.h`), and correct **Run order** and **Parallel
  Target** where they no longer hold with `-j`.
- **Verify:** every symbol, link and command named exists; the example's lines match the spec
- [x] Done

## Integration

- **Wires:** nothing new: `cli.cc` already passes the options on. Extend
  `tests/parallel_end_to_end_test.cc`, which has the binary, the signals and the process checks, and
  update `ARCHITECTURE.md`: `runner`, `parallel_run`, `step_report`, `processor_count`, the flow of a run
  with `-j`, and the hazards about one `ProcessGroup` and unreaped Shells, which now last a whole run.
  Fix what this step finds in any file, and note it under Deviations.
- **Verify:**
  - All: `notch run build && notch run test -- -j 8 && notch run lint`, and the end-to-end tests ten
    times with `--repeat until-fail:10`.
  - **Command line** criteria: task A's tests, plus `notch run dev -- run -j 2 build` in a scratch
    Project for one valid value of each form.
  - **Order**, **Parallel Targets** and **Output and input with `-j`**: end-to-end tests with files that
    Targets wait for. Include `--all` and a Dependency in another Project, a Target named first that is
    also listed, Target arguments, and a Step that reads stdin.
  - **Failure without `--keep-going`**: one test on the two lines and exit code 1.
  - **`--keep-going`**: each criterion as one test that runs with and without `-j`, comparing `notch:`
    lines and the exit code. Include Ctrl-C after a failure, and without `-j` a Step that traps
    Ctrl-C and exits 0 or 1. The signal has to reach both notch and the Step there, so start notch in a
    process group of its own and signal that group.
  - **Stopping with `-j`**: signal tests like those for `run dev`: one and two times Ctrl-C, a Target that
    ignores it, SIGTERM, a background process that a later Target still finds and that is gone
    afterwards, and `| head -n 1` with and without `--keep-going`.
  - **Readings** in the spec's Decisions: Ctrl-C while leftovers are stopped, for each of its outcomes.
  - **Existing behaviour**: the tests of specs 0002, 0006, 0007 and 0011 pass without changed
    expectations: check `git diff develop -- tests`.
  - Windows and macOS: push the feature branch and watch CI.
- [x] Done

## Deviations

Found during integration; no behaviour had to change:

- **The comment of `prefixed_output.h`** still said that it serves only the Targets of a Parallel Target.
  With `-j` it serves every Target.
- **A test of spec 0011**, `WhatIgnoresCtrlCIsKilledAfter5Seconds`, could fail under load: bash goes on
  after a Ctrl-C when the `sleep` it waits for just ended by itself, and notch then kills it after 5
  seconds, with a line. Its Step now has a trap that ends it. The expectations are the same.
- **`ScopedAffinity`** moved from `processor_count_test.cc` to the new `affinity_test_support.h`, so that
  the end-to-end test of `-j auto` can use it.

Changed after the review, with the user's approval:

- **The contract of `process.h`** got `StepResult::notch_quit` and `endNotchByQuit`. `runStep` ignored
  a SIGQUIT without reporting it, so `--keep-going` without `-j` went on with the next Target, while the
  spec says that it doesn't outlast a request to end.

Left as it is, since the spec doesn't settle it:

- **`--keep-going` without `-j`, when notch's own output breaks during the last Target with Steps** and no
  Target failed: exit code 0, the same as without `--keep-going`. The spec only says that the run ends
  before the next Target starts, and there is none. With `-j`, and in a `parallel` list, it is 1.
