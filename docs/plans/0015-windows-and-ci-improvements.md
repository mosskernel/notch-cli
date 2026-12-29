# Plan: Windows and CI improvements

- **Spec:** [0015](../specs/0015-windows-and-ci-improvements.md)
- **Branch:** `perf/windows-and-ci`
- **Status:** In progress

## Tree

```
core ─┬─► A. finished Steps are freed on Windows ─┐
      ├─► B. ready check tests without a race ────┤
      ├─► C. how CTest lists and runs the tests ──┼─► integration
      └─► D. documentation ───────────────────────┘
```

The tasks share no symbols, only the build and CI that all of them are verified with. So that is the core.

## Core contract

- **Files:** `CMakeLists.txt`, `README.md`, `notch.toml`, `.github/workflows/ci.yml`
- **`CMakeLists.txt`:** `cmake_minimum_required(VERSION 3.29)`. For MSVC, `/MP` for everything that is compiled, GoogleTest
  included: `add_compile_options` with a `CXX_COMPILER_ID` generator expression, before the first `FetchContent`, with a
  comment that says why. `set(CMAKE_CXX_SCAN_FOR_MODULES OFF)` next to the `CMAKE_CXX_STANDARD` lines, so also before the
  first `FetchContent`, with a comment that says why.
- **`README.md`:** asks for CMake 3.29 or later.
- **`notch.toml`:** the Step of `test` becomes
  `ctest --parallel --test-dir build/debug --build-config Debug --output-on-failure`. `--parallel` comes first, so that a
  Target argument can't be taken for its number. The Steps of `build` don't change.
- **`.github/workflows/ci.yml`:** the only trigger is `push` with `branches: ["**"]`. The `concurrency` group no longer needs
  the event name; `cancel-in-progress` and the job names stay.
- **Verify:** `notch run build`; `notch run test`; `notch run test -- -j 1 -R KilledAfter5Seconds` takes about 15 seconds
  and without `-j 1` about 5; `ctest --test-dir build/debug -N` lists 1984 tests. Then push, and check in the CI run:
  one run for the push, all three systems build, and how long the build of `notch_tests` takes on Windows (it was 143 seconds
  in run 52589487996). Tests that fail there only because others run at the same time don't block the core: list them
  in the report, for task C.
- [x] Done

## Tasks

### A. Finished Steps are freed on Windows

- **Needs:** core
- **Owns:** `src/notch/process_group_windows.cc`, `tests/process_group_windows_test.cc`
- **Brief:** Build the section "`ProcessGroup` on Windows" of the spec's Contract, with the spec's Decisions about output
  streams and about a group that stops. `process.h` stays as it is.
  - `next` frees Steps where it now calls `freeDiscarded`, so once for each turn of its loop. A Step is freed when
    `end_given` is set, no event in `events` is about it, both readers are closed, and its job is empty for certain. Freeing resets its place in
    `steps`, as `discard` does, so the other functions already pass over it and its id isn't used again. No
    packet can still come for it: the one of its Shell came before `end_given`, and a closed reader has no read under way.
  - `RunningStep::isRunning` returns false when `QueryInformationJobObject` fails. That stays so for stopping and for discarded
    Steps, but freeing needs to tell "empty" from "unknown", and keeps the Step when it is unknown.
  - Check the cheap conditions before asking Windows about the job, since this runs for every event.
  - Update the comment on `steps` and those that say how long a Step is kept.
  - Tests, next to `DiscardedStepsLeaveNoHandlesBehindWhileAnotherRuns` and with its way to count handles (a small margin, and
    polling, since a job may become empty just after its Shell ended):
    1. After 110 Steps one after another, no more handles than after 10. Also with Steps that run at the same time,
       and with ones that fail (`streams` exits with 3).
    2. `flood` output is complete at `Ended`, for Steps that are freed afterwards.
    3. A `leave` Step with a `polite` grandchild: still there after 100 later Steps, its "bye" is given after `askToStop`,
       and it is gone after the run.
    4. About 20 Steps whose grandchild ends by itself once a file appears: the handles go back afterwards. This needs a new
       child program, since `await` ends as soon as `startGrandchild` sees its file.
    5. After Steps were freed: a stop, the grace period with `Killed` for those that run only, `killAll`, and the
       destructor. A driver for a first and a second Ctrl-C after freed Steps, as in `driveInterrupts`.
    6. `discard` of a freed Step does nothing, and the next Step gets the next id.
  - The existing tests in this file stay as they are.
- **Verify:** `notch run lint`. This code compiles only on Windows, so push and see in CI that the Windows job
  builds without warnings and that all `ProcessGroupWindowsTest` tests pass.
- [x] Done

### B. Ready check tests without a race

- **Needs:** core
- **Owns:** `tests/service_end_to_end_test.cc`, `tests/parallel_run_services_test.cc`
- **Brief:** At its time limit, notch shows the check that runs when it already wrote something, and otherwise the last one that ended
  (`ReadyCheck::lastCheck`). A check that writes and then exits can be caught in between.
  - `TheSeedExampleShowsTheLastCheckWhenItIsNotReadyInTime`: accept exactly two outputs, "exited with 7" and "was still
    running", each between the same lines as now and followed by the same line of `curl`. Any other text fails. Put the
    comparison in a small function, and show in the test that it accepts both texts and refuses a third.
  - The three tests that the spec's Decisions name: only the first check writes and exits, as with
    `[ ! -f checked.txt ] || exec sleep 60; touch checked.txt; <what it did>`. Their expected text doesn't change. The hanging
    check has to be gone after the run.
  - No other test changes. Nothing in `src/` changes.
- **Verify:** `notch run build`, then these four tests 50 times with `ctest --test-dir build/debug --repeat until-fail:50 -j 16 -R '<names>'`,
  then `notch run test` and `notch run lint`.
- [x] Done

### C. How CTest lists and runs the tests

- **Needs:** core
- **Owns:** `tests/CMakeLists.txt`
- **Brief:** Give `gtest_discover_tests` a `DISCOVERY_TIMEOUT` of 60. Then decide which tests run alone, from the CI run
  of the core and from the code: a test qualifies when it failed there next to others, or needs something that only one test at a time
  can have. A test that task B fixes doesn't qualify. In the planning, all 1984 tests passed on Linux in three parallel runs
  with 16 cores, and in three runs at once with 12 tests at a time on 4 cores each, so no candidate comes from Linux.
  - When there are any: a list of their names with the reason in a comment above each, and two calls of `gtest_discover_tests`. One has
    `TEST_FILTER "-<names>"`, the other `TEST_FILTER "<names>"` with its own `TEST_LIST` and `PROPERTIES RUN_SERIAL TRUE`. This was
    tried in the planning and keeps all 1984 tests. Take care that the second call isn't made with an empty list,
    since an empty filter means every test, also on a system where none of the names exist.
  - When there are none: one call, and say so in the report.
- **Verify:** `notch run test`; `ctest --test-dir build/debug -N` lists at least 1984 tests;
  `grep TEST_DISCOVERY_TIMEOUT build/debug/tests/*_discovery.cmake` shows 60 everywhere.
- [x] Done

### D. Documentation

- **Needs:** core
- **Owns:** `ARCHITECTURE.md`, `AGENTS.md`
- **Brief:** Describe the repository as it is once this plan is done.
  - `ARCHITECTURE.md`: in Commands, `notch run test` uses every core, and the row "Test in parallel" becomes one for one test
    at a time, `-- -j 1`. The hazard about the stdin of an ended Step ends with what Windows keeps: now only of Steps that left
    a process behind. Add a hazard: tests run at the same time, so one that needs something for itself is marked in
    `tests/CMakeLists.txt`, with the reason.
  - `AGENTS.md`: `notch run test` runs the tests on every core. CI runs once for each push, and not for pull requests from forks.
- **Verify:** `grep -n -i 'j 8\|parallel\|until the run ends' ARCHITECTURE.md AGENTS.md` shows nothing outdated.
- [x] Done

## Integration

- **Wires:** nothing in the code. When a test still fails only next to others, it is marked in `tests/CMakeLists.txt` as in task C.
- **Verify:**
  - Every system: push. The CI run passes on all three, and the
    step `notch run test` is clearly faster than the 12m56s on Windows and 7m13s on macOS of run 52589487996
    (`gh run view <id> --log`).
  - Tests at the same time: in each log, the sum of the test times is well above "Total Test time (real)". One at a
    time: `notch run test -- -j 1 -R KilledAfter5Seconds` locally.
  - Files at the same time: in the Windows log, `notch_tests` takes far less than the 143 seconds it took before.
  - Number of tests in each log: at least 1984 on Ubuntu, 1973 on macOS and 1757 on Windows.
  - Warnings (the user approved this push and the deletion): push a commit with an unused variable in `src/notch/sha256.cc` to a throwaway branch
    `test/warning-fails-the-build`, see all three build jobs fail on it, and delete that branch.
  - That branch has no pull request, so its push also shows that one run starts without one. For a branch with a pull
    request, the check comes after the user opened the one for this branch: `gh run list --commit <sha>` shows one
    CI run, and `gh pr checks` its result.
  - Windows criteria: the tests of task A in the CI log, and `git diff develop -- tests/process_group_test.cc
    tests/process_group_windows_test.cc` shows only additions.
  - The rest: `notch run lint`, and `grep -n '3\.29' CMakeLists.txt README.md`.
- [x] Done, except the check with an open pull request, which follows once the user has opened it

## Deviations

- **Core: module scanning is turned off.** The plan didn't foresee that a minimum of CMake 3.28 or later makes CMake scan
  every C++20 file for module imports. The first CI run of the core showed it. notch has no modules, so the user chose to
  turn it off with `CMAKE_CXX_SCAN_FOR_MODULES`.
- **Integration: no fixed time limits for CI.** The plan asked for less than 6 minutes on Windows and 4 on macOS. The first
  CI run of the core took 7m29s and 3m44s. The user decided that these aren't hard limits: the goal was a faster CI,
  and it is. The spec and the check above now ask for clearly faster than before.
- **Integration: one passing CI run instead of three.** The plan asked for two reruns of the same commit. The user decided
  that one passing run is enough, since CI runs often enough by itself: for the pull request, the release preparation
  and the merge. The second attempt of run 52600578466 was cancelled for that reason.
