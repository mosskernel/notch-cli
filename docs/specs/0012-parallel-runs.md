# 0012. Parallel runs

- **Status:** Implemented
- **Date:** 2026-12-28

## Problem

`notch run` works through the Run order one Target at a time, also when Targets have
nothing to do with each other. Checking a whole Workspace then takes as long as all its
Projects together, for a developer and in CI. A `lint` that depends on `contracts/lint`,
`server/lint` and `web/lint` runs them one after another. A Parallel Target
([spec 0011](0011-parallel-targets.md)) doesn't solve this: someone has to write its list
down, and its Dependencies still run one by one.

A run also stops at its first failure. Whoever wants to know everything that is broken
has to fix one problem, run again, and find the next.

Done means that one option makes any run use the machine's cores without breaking the
order that Dependencies ask for, and another shows every failure in one run.

## Behaviour

`-j <n>` lets a run use `<n>` **Jobs**, so at most that many Targets run at once.
`--keep-going` lets a run go on after a failure. They work together and separately, and
without them nothing changes.

```
$ notch run -j 2 --all test
> contracts/test: vitest run
> server/test: vitest run
contracts/test | 12 passed
> web/test: vitest run
server/test    | 80 passed
web/test       | 41 passed
$ echo $?
0
```

**Order with `-j`.** A Target starts when all its Dependencies have succeeded and a Job is
free. When several are ready, the Run order decides which goes first. Nothing else gives
an order, not even the command line: `notch run -j 4 clean build` may run both at once.
Whoever needs that order runs `notch run clean && notch run -j 4 build`. Every Target
still runs at most once, and its Steps run in order.

**Parallel Targets with `-j`.** A Parallel Target starts as a whole: once its own
Dependencies and those of the Targets it still has to run have succeeded and one Job is free,
it starts them all together. It takes one Job, however many Targets it lists, until all of
those have ended.

**Output and input with `-j`.** They are as for a Parallel Target, for every Target and for
any `<n>`, also 1: each line has the Target's name in front, and Steps get a silent stdin.

**Failure.** Without `--keep-going`, the first failure stops everything, as before. With it,
only what depends on the failed Target is skipped, and the run ends with a summary:

```
$ notch run -j 4 --keep-going --all test
> core/build: make
> web/test: vitest run
core/build | error: expected ';'
notch: target 'core/build' failed: step 1 exited with 2
web/test   | 41 passed
notch: failed: 'core/build'
notch: skipped: 'core/test', 'app/test'
$ echo $?
1
```

**Stopping with `-j`.** Ctrl-C, a request to end, the 5 seconds and the kill after them work
as in spec 0011, for everything that the run started.

## Out of scope

- Limits per Target, and marking Targets that may not run together.
- Showing each Target's output as one block instead of prefixing lines.
- A default number of Jobs in a file or environment variable.
- `-j4`, `--jobs=4`, `-j` without a value, and a short form of `--keep-going`.
- Stopping only part of a run, such as the rest of one `parallel` list.
- Waiting until a server is ready, and skipping Targets that haven't changed.

## Contract

### Command line

```
  run [--all] [-j|--jobs <n>] [--keep-going] <target>... [-- <arg>...]
                      run targets and their dependencies;
                      ...
                      --jobs runs up to <n> of them at the same time,
                      or one per processor core with 'auto';
                      --keep-going goes on after a failure with every
                      target that doesn't depend on the failed one
```

- The options may stand anywhere before the first `--`, in any order. The argument after
  `-j` or `--jobs` is always its value.
- `<n>` is a decimal number from 1 to 1024, in digits only, or `auto`: the number of
  processor cores that notch can use, at most 1024, or 1 when that isn't known.
- Target arguments work with both options, under the rules of specs 0006, 0007 and 0011.

These usage errors come before anything is loaded, print the usage and exit 2. They are
found from left to right, together with those that `notch run` already has for options:

| Problem | Message |
|---------|---------|
| `-j` or `--jobs` a second time | `notch: --jobs given more than once` |
| no value: the end of the arguments, or `--` | `notch: --jobs needs a number from 1 to 1024 or 'auto'` |
| any other value | `notch: --jobs needs a number from 1 to 1024 or 'auto', got '<value>'` |
| `--keep-going` a second time | `notch: --keep-going given more than once` |

### When a Target may start

- Every Target has the place that the Run order of spec 0011 gives it. One that is in two
  `parallel` lists, or that is also named or a Dependency, runs only in its first place.
- A Target with Steps waits for its Dependencies. A Parallel Target waits for its
  Dependencies and for those of the Targets that start with it. It doesn't wait for listed
  Targets that have another place.
- A Dependency on a Target with Steps is met when its last Step succeeds, also when it runs
  as part of a Parallel Target. A Dependency on a Parallel Target is met when its own
  Dependencies and all Targets it lists have succeeded, wherever those ran.
- Everything a place waits for is in an earlier place, so a run can't lock itself.
- A Parallel Target with nothing left to start takes no Job.

### Failure

A Target fails when one of its Steps does, or can't be started. Its later Steps don't run.

| | Without `--keep-going` | With `--keep-going` |
|---|---|---|
| Targets that run | with `-j` or in a `parallel` list: stopped | go on |
| Targets that depend on the failed one, directly or through others | don't start | don't start: they are **skipped** |
| Other Targets | don't start | run |
| Exit code | 1 | 1, after the summary |

- A listed Target that fails doesn't stop the others in its list with `--keep-going`. The
  Parallel Target then hasn't succeeded, so what depends on it is skipped.
- When a Dependency of one listed Target fails, the whole Parallel Target is skipped.
- `--keep-going` doesn't outlast Ctrl-C, a Step ended by an interrupt, a request to end, or
  output that can't be written. Nor does it when notch can't set up the process group that Steps
  run in. All of these end the run as in spec 0011, without a summary.

### Output

`<name>` is plain or qualified, as in the rest of the run. All lines of notch itself go to
stderr. With `-j`, every line of spec 0011 can appear, with these readings:

- Names are padded to the longest name of all Targets with Steps in the Run order.
- `notch: stopping ...` names the Targets that started and haven't finished, in Run order and
  within a `parallel` list in list order. Targets that never started aren't named.

The summary of `--keep-going` comes last, when at least one Target failed:

| Line | When |
|------|------|
| `notch: failed: '<a>', '<b>'` | always |
| `notch: skipped: '<a>', '<b>'` | when a Target was skipped |

- Both are in Run order. A Parallel Target of which a listed Target failed is in neither line;
  the listed Target is in the first. A skipped Parallel Target is named itself, and the
  Targets that would have started with it aren't.
- The failure line of each Target still appears when it fails.

### Exit codes

No new ones. A run in which any Target failed exits 1. Ctrl-C exits 130, also when a Target had
failed before it and `--keep-going` let the run go on. Once a run is stopping because of a
failure, or because all its Targets ended and one had failed, Ctrl-C kills at once and the
exit code stays 1.

### C++ interface

- **`runner.h`**
  - `RunStage` also gets what it waits for: the Targets that must have succeeded before it
    starts, each once.
  - `runTargets` also takes the options of a run: the number of Jobs, or none for a run without
    `-j`, and whether to keep going. Its exit codes don't change.
- **`parallel_run.h`**: `runParallel` runs a set of stages with a number of Jobs, instead of one
  list, and takes the Target arguments for the last Step of the named Target. A Parallel Target in
  a run without `-j` is the case of one stage. With `--keep-going` it reports which Targets
  failed, so that `runTargets` can skip what depends on them.
- **`step_report.h`**: gets the two lines of the summary.
- **`process.h`**: `StepResult` also says whether notch got a Ctrl-C while `runStep` waited for
  the Step, and on Unix whether it got a SIGQUIT. After that one, a run with `--keep-going` and
  without `-j` calls the new `endNotchByQuit`, which ends notch by SIGQUIT. `ProcessGroup` doesn't
  change. One serves a whole run with `-j`.

## Decisions

- **Only `depends_on` gives an order with `-j`.** Then `-j 4 --all typecheck lint` runs at full
  speed, as with nx and make. The promise of spec 0007 that `--all build test` builds everything
  before it tests anything holds only without `-j`.
- **A Parallel Target takes one Job.** Its Targets may need each other, so starting only some of
  them could make them wait forever. More than `<n>` Targets can therefore run at once.
- **`-j` always needs a value.** An optional one would be ambiguous next to Target names.
- **`-j 1` is not the same as no `-j`.** Whether `-j` is there decides how a run looks, never its
  number, so `-j auto` behaves the same on a machine with one core.
- **`--keep-going` works without `-j`**: one Target at a time, connected to the terminal.
- **`--keep-going` also goes on within a `parallel` list.** Stopping one list would need a
  `ProcessGroup` that can stop some of its Steps. When another listed Target is a server, the
  run goes on until Ctrl-C.
- **What a Step leaves in the background is stopped when a run with `-j` ends**, and not
  before, so later Targets can use it. Without `-j` it still runs on after notch. A Target that is
  meant to leave something running has to be run without `-j`.
- **One event loop for both ways to run in parallel**, the one of spec 0011. A thread for each
  Target around `runStep` was the alternative, but that has no prefixed output, and Ctrl-C
  and stopping would have to be solved a second time.
- **Assumption:** 1024 is far above any useful number, and catches typing errors.
- **Assumption:** no summary after Ctrl-C, as each failure already had its line.
- **Known limitation:** a server holds its Job until the run ends. With as many servers as Jobs,
  the other Targets never start.
- **Known limitation:** `auto` doesn't look at the CPU quota of a container.
- **Known limitation:** two Targets that write the same files, and don't depend on each other,
  can now get in each other's way. notch can't see that.
- **Known limitation:** on Unix, a run with `-j` keeps an entry in the process table for every Step
  that ended, until the run ends, so that notch can't stop a process that isn't its own. A run
  with more Steps than the process limit, such as a container's, fails to start the rest.
- The known limitations of spec 0011 about stopping and output hold for every run with `-j`.
- **Without `-j`, `--keep-going` ends at a Ctrl-C however the Step ends**, also when the Step
  catches it and exits with a code of its own, even 0. Ctrl-C goes to the Step then, and spec 0002
  calls such an end a success or an ordinary failure, after which `--keep-going` would start the
  next Target. So `runStep` reports the Ctrl-C. Runs without `--keep-going` keep spec 0002's rule.
- **Without `-j`, `--keep-going` also ends at a SIGQUIT**, on Unix. notch waits for the Step to end,
  and then ends by that signal without a line, however the Step ended. notch ignores SIGQUIT while a
  Step runs, so without this the next Target would start. Runs without `--keep-going` keep spec
  0002's rule here too.

Readings made while planning, where the text above leaves room:

- **What a place waits for** is given as Targets with Steps only. A Dependency on a Parallel
  Target stands for that one's own Dependencies and all Targets it lists.
- **A Parallel Target is skipped** exactly when something its place waits for hasn't succeeded. That
  holds even if it has nothing left to start, or a Target it lists failed in an earlier place. In
  every other case it is in neither line of the summary, even if a listed Target with an earlier
  place was skipped.
- **The Targets of one `parallel` list count as started together.** When one of them can't start,
  the stopping line also names those after it in the list, as in spec 0011.
- **Ctrl-C while notch stops what was left behind**, after all Targets ended: the exit code is 1
  when a Target had failed, and otherwise 130, as in spec 0011. There is no summary. Without `-j`
  this can also happen after a `parallel` list while other Targets still have to run. The run then
  isn't over, so it ends with 130.
- **Output that can't be written** ends a run with `--keep-going` and without `-j` too, before the
  next Target starts. Only what notch itself writes counts, since Steps write directly. When it
  breaks during the last Target and none failed, the exit code is 0, as without `--keep-going`.
  With `-j`, and in a `parallel` list, it is 1.
- **Output that can't be written after a Ctrl-C** that came while notch stops what was left behind
  gives exit code 1 with `--keep-going`. Without it, it is 130, as in spec 0011.
- **`auto` counts logical processors**, and only those that notch may run on, on Linux and Windows.
  On macOS, which has no such limit, it counts all.
- **`<n>` may have leading zeros**: `-j 04` is `-j 4`.

## Acceptance criteria

Command line:

- [x] `-j 1`, `-j 1024`, `--jobs 4` and `-j auto` are accepted, before, between and after names.
- [x] `-j 0`, `-j 1025`, `-j -1`, `-j +4`, `-j 4x`, `-j build`, `-j ''` and a number of 30 digits
      give the message with `got`, run nothing and exit 2.
- [x] `notch run build -j` and `notch run build -j -- x` give the message without `got`, exit 2.
- [x] `-j 2 --jobs 2` and `--keep-going --keep-going` give their messages and exit 2.
- [x] `-j4` is refused as an unknown option, as today.
- [x] These errors come also when there is no `notch.toml`.
- [x] After `--`, `-j` and `--keep-going` are Target arguments.
- [x] `notch --help` shows both options.

Order with `-j`:

- [x] Two independent Targets that each wait for a file the other creates succeed with `-j 2`,
      as Dependencies of one Target, as two names, and as one name with `--all`.
- [x] With `-j 2` and four ready Targets, two run at once and never more. With `-j 1`, never more
      than one runs, in Run order.
- [x] With `-j 8` and two Targets, both run and notch exits 0.
- [x] When a Job becomes free, the ready Target that is first in the Run order starts.
- [x] A Target starts only after all its Dependencies ended, also when one is in another Project.
- [x] With `a` depending on `b` and `c`, and both on `d`, `d` runs once, and `b` and `c` run
      together.
- [x] A Target with two Steps runs them in order and keeps its Job in between.
- [x] `notch run -j 2 test -- x` passes `x` to the last Step of `test` only.

Parallel Targets with `-j`:

- [x] A Parallel Target with three Targets that wait for each other succeeds with `-j 1`.
- [x] With `-j 2`, it runs next to one other Target, and a third waits.
- [x] It starts only when the Dependencies of all Targets it starts have succeeded.
- [x] What depends on it starts after all its Targets ended. What depends on one listed Target
      starts when that one ended, while the others still run.
- [x] A listed Target that is also named first on the command line runs once, and what depends
      on the Parallel Target waits for it.

Output and input with `-j`:

- [x] Every line of a Step has its Target's name in front, padded to the longest in the Run
      order, on the stream it was written to, also with `-j 1` and a single Target.
- [x] In a run that uses the Workspace, all names are qualified.
- [x] A Step that reads stdin gets neither input nor its end while it runs.

Failure without `--keep-going`:

- [x] With `-j 2`, when one Target fails, the other is stopped, no other starts, stderr has the
      failure line and a stopping line that names only the other, and notch exits 1.

`--keep-going`, each with and without `-j`:

- [x] When a Target fails, what depends on it, directly or through another, doesn't run. An
      independent Target after it does. The summary names both groups and notch exits 1.
- [x] Two independent failures give two failure lines and one `failed` line with both.
- [x] Without skipped Targets there is no `skipped` line. Without failures there is no summary
      and notch exits 0.
- [x] A Target whose `cwd` doesn't exist counts as failed, and the others run.
- [x] After a failed first Step, the second Step of that Target doesn't run.
- [x] When one listed Target fails, the others end normally, what depends on the Parallel
      Target is skipped, and only the listed Target is named as failed.
- [x] When a Dependency of a listed Target fails, no Target of that list starts, and the
      `skipped` line names the Parallel Target only.
- [x] Ctrl-C after a failure ends the run without a summary, with exit code 130.

Without `-j`, `--keep-going` also:

- [x] Runs one Target at a time, without prefixes and with notch's own stdin.
- [x] Ends at a Ctrl-C with `notch: interrupted` and exit code 130, also when the Step catches it
      and exits with 0 or 1.

Stopping with `-j`:

- [x] Ctrl-C stops every running Target, starts no other, prints `notch: interrupted` and exits
      130. A second one kills at once.
- [x] A Target that ignores the request is killed after the grace period, with its line.
- [x] On Unix, SIGTERM to notch stops everything, and notch ends by SIGTERM.
- [x] A process that a Step left in the background still runs while a later Target does, and is
      gone after the run.
- [x] When stdout is closed early, nothing keeps running and notch exits 1, also with
      `--keep-going`.

Existing behaviour:

- [x] Without `-j` and `--keep-going`, every acceptance criterion of specs 0002, 0006, 0007 and
      0011 still holds.
