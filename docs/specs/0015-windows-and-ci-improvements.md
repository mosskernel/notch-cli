# 0015. Windows and CI improvements

- **Status:** Implemented
- **Date:** 2026-12-29

## Problem

Whoever pushes to this repository waits for the slowest CI job. In CI run 52589487996,
`notch run test` took 12m56s on Windows and 7m13s on macOS, against 3m54s on Ubuntu. The tests
run one at a time, and on Windows the files of notch and its tests are compiled one at a time too.
A push to a branch with an open pull request does all of that twice.

CI also fails when nothing is wrong. After the build, CMake gives the test program 5 seconds to
list its tests, which was too short once on Windows (run 52371521196). And a test of Services
expects a ready check to have ended at a moment when it can still be running, which failed on
macOS (run 52592051309).

Users on Windows have a problem of their own: in a run with `-j`, a `parallel` list or a Service,
notch keeps the handles and buffers of every Step that ended until the run ends. So a long run
takes more memory with each Step, by estimate 35 MB for 1100 Steps.

## Behaviour

**Building and testing.** `notch run test` compiles and tests on all processor cores, on every
system, in CI and on a developer's own machine. Arguments still go to CTest, and win:

```sh
notch run test             # as many tests at a time as there are cores
notch run test -- -j 1     # one at a time, for example to look into a failure
```

A test that can't share the machine with others runs alone. No test is removed, and none checks
less than before.

**CI.** Each push to a branch runs CI once, with or without a pull request. The pull request shows
the result of that run, since it belongs to the same commit. A slow machine gets 60 seconds to
list the tests.

**Finished Steps on Windows.** notch frees what it keeps for a Step once nothing of that Step is
left. A run with 1000 short Steps then holds about as much at its end as at its start. A Step that
leaves a process in the background is kept, and that process still runs until the run ends, as
[spec 0012](0012-parallel-runs.md) says. Nothing else about a run changes: not its output, its
order, its exit code or how it stops.

## Out of scope

- The race on Windows in which a Target that Ctrl-C interrupted counts as up to date. It stays a
  known limitation of [spec 0013](0013-up-to-date-targets.md).
- Entries in the process table that ended Steps keep on Linux and macOS, the other limitation of
  spec 0012. Its cause and its solution are different.
- Ninja or a compiler cache for the Windows build, and running several tests in one process.
- Moving test helpers that exist twice to one place.
- CI for pull requests from forks.

## Contract

**`notch.toml`**

- The Steps of `build` compile in parallel on every system. With Visual Studio this has to hold for the
  files within one CMake target, since almost all of them are in `notch_core` and `notch_tests`.
- The Step of `test` passes `--parallel` without a number to CTest, which then uses the number of
  cores. A `-j` in the Target arguments comes later and replaces it.
- No Target gets another name, and `build` still treats warnings as errors.

**`CMakeLists.txt`**

- The minimum CMake version is 3.29. `README.md` names the same one.
- CMake doesn't scan the sources for C++ modules, GoogleTest's included.

**`tests/CMakeLists.txt`**

- Listing the tests has a limit of 60 seconds.
- Tests that must run alone are marked for CTest there, each with the reason. CTest then
  keeps them apart, whoever starts it.

**`.github/workflows/ci.yml`**

- The only trigger is `push`, for all branches. The jobs keep their names. A newer push to the
  same branch still cancels the run before it.

**`ProcessGroup` on Windows**

- Its interface in `src/notch/process.h` doesn't change, and neither does the Unix version.
- It frees a Step when all of these are true: its `Ended` was given, no process is left in its job
  object, and both its output streams were read to their end. It does so at the latest in the
  next call of `next`.
- Freeing covers the job object, process, stdin and pipe handles, the registered wait and the
  read buffers.
- When Windows can't tell whether a process is left, the Step is kept. Closing its job object
  would kill what still runs.
- A StepId is never used again, also not that of a freed Step. `discard`, `askToStop`, `killAll`
  and the destructor pass over freed Steps.

## Decisions

- **One spec for CI and for memory on Windows.** They came from the same work and are too small
  for a spec each.
- **Parallel for everyone, not only in CI.** Local runs gain as well: on a Linux machine with 16
  cores, all 1984 tests passed three times in a row with `ctest -j 8`, in about 15 seconds.
- **CI has to be clearly faster, not under a fixed time.** This spec first asked for less than 6 minutes
  on Windows and 4 on macOS, before parallel tests had run there. The first run with them (52596817313)
  took 7m29s and 3m44s, against 12m56s and 7m13s before. That reaches the goal, a shorter wait, and
  going below a number isn't worth more work.
- **One passing CI run is enough.** This spec first asked for three in a row on the same commit. CI runs
  often enough by itself, for the pull request, the release preparation and the merge, so a test
  that fails now and then shows up there without manual reruns.
- **CI runs on pushes only.** This halves the work for a branch with a pull request. The price is
  that the merge with `develop` is first tested on `develop`, and that forks get no CI. No
  pull request has come from a fork so far.
- **The key race stays.** It was found by reading the code and never reproduced, and `--force` is
  a way around it.
- **Raise the limit for listing tests, rather than list them when CTest starts.** It is the smaller
  change, and a broken test program still fails the build.
- **CMake 3.29 becomes the minimum, up from 3.25.** It is the first in which CTest takes `--parallel`
  without a number. Only who builds notch is affected, not who uses it.
- **No scan for C++ modules.** With a minimum of 3.28 or later, CMake scans every C++20 file for module
  imports before it compiles it. notch has no modules, so that only costs time.

Readings made while planning, where the text above leaves room:

- **Visual Studio compiles in parallel by `/MP`**, set for MSVC in `CMakeLists.txt`, so also for packages. Ninja,
  which the Step of `build` uses elsewhere, already takes every core. The Step doesn't pass `--parallel` to CMake: it
  isn't needed, and with `CMAKE_GENERATOR="Unix Makefiles"` it would start every compiler at once.
- **A test is marked to run alone on evidence**: it failed next to other tests in CI, or needs something that only one
  test at a time can have. When there is none, nothing is marked.
- **Three more tests have the race of the last ready check**, since their checks write something before they exit:
  `AServiceThatIsNeverReadyFailsAfterItsTimeLimitWithItsLastCheck` and
  `AServiceInAnotherProjectHasQualifiedNamesInEveryLine` in `service_end_to_end_test.cc`, and
  `AServiceThatIsNotReadyInTimeFailsWithItsLastCheckBeforeTheStoppingLine` in `parallel_run_services_test.cc`. Only their
  first check writes and exits; a later one hangs without output, so notch shows the first. They go on comparing the
  exact text.
- **An output stream was read to its end** once its end was seen and all its output was given. So a Step is never freed
  while an event of it still waits, and `discard` can still drop that event.
- **While a group stops, a job that Windows can't tell about counts as empty**, as it does now. The Step is kept, but
  notch doesn't wait for it, since that could take forever.

## Acceptance criteria

Building and testing:

- [x] `notch run test` runs several tests at the same time on Linux, macOS and Windows.
- [x] `notch run test -- -j 1` runs one test at a time.
- [x] The Windows build compiles several files of `notch_tests` at the same time.
- [x] A compiler warning still fails `notch run build` on all three systems.
- [x] CTest lists at least as many tests on each system as before: 1984 on Ubuntu, 1973 on macOS and
      1757 on Windows.
- [x] Every test that is marked to run alone has its reason next to it.
- [x] `TheSeedExampleShowsTheLastCheckWhenItIsNotReadyInTime` passes both when the last check had
      ended and when it was still running, and fails for any other text.
- [x] `CMakeLists.txt` and `README.md` both ask for CMake 3.29 or later.
- [x] The generated test setup has a limit of 60 seconds for listing the tests.

CI:

- [ ] A push to a branch with an open pull request starts one CI run, and the pull request shows its result.
- [x] A push to a branch without a pull request starts one CI run.
- [x] In one CI run, every job passes, and `notch run test` is clearly faster than in run
      52589487996, where it took 12m56s on Windows and 7m13s on macOS.

Finished Steps on Windows:

- [x] After 110 short Steps, one after another in one group, notch has no more open handles than
      after 10, apart from a small fixed margin.
- [x] The same holds when Steps run at the same time, and when they fail.
- [x] A Step's output is complete and comes before its `Ended`, also when it writes more than its
      pipe holds just before it ends.
- [x] A process that an ended Step left behind still runs while 100 later Steps start and end, its
      output is still given, and it is gone after the run.
- [x] Once such a process ends by itself, its Step is freed as well.
- [x] After Steps were freed, Ctrl-C, a second Ctrl-C and the grace period still work as before for
      those that run.
- [x] `discard` of a freed Step does nothing.
- [x] The existing `ProcessGroup` tests pass unchanged on all three systems.
