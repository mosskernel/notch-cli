# 0014. Services

- **Status:** Implemented
- **Date:** 2026-12-29

## Problem

A Dependency must end before the next Target starts, so nothing can depend on a server. A
Parallel Target ([spec 0011](0011-parallel-targets.md)) does start servers, but all at once,
without waiting until one is usable. So a developer who seeds a database through a running
server starts that server by hand in another terminal. Whoever starts a bundler and then a
server writes a script that is mostly waiting and cleaning up.

Done means that a Target says how to tell that it is ready, that others can depend on it
while it keeps running, and that nothing is left running when the run ends.

## Behaviour

A Target with a `ready` key is a **Service**. The key holds a command that succeeds once the
Service can be used.

```toml
[targets.mail]
command = "node dist/main.js"
ready = "curl -fsS http://127.0.0.1:3001/health"

[targets.seed]
command = "tsx src/dev/seed.ts"
depends_on = ["mail"]
```

```
$ notch run seed
> mail: node dist/main.js
mail | listening on :3001
> seed: tsx src/dev/seed.ts
seed | 40 rows added
$ echo $?
0
```

notch starts `mail`, repeats its **ready check** until that exits 0, runs `seed`, and then stops
`mail`. Two Targets that depend on `mail` share the one that runs.

**Alone.** `notch run mail` runs `mail` like any other Target, connected to the terminal and
without the ready check, because nothing waits for it.

**In a `parallel` list.** An entry may now depend on another entry that is a Service. Here
`server` starts once the bundle is there, and Ctrl-C stops both:

```toml
[targets.bundler]
command = ["rm -rf dist", "node esbuild.config.cjs --watch"]
ready = "test -f dist/server.js"

[targets.server]
command = "node --watch-path=dist dist/server.js"
depends_on = ["bundler"]

[targets.dev]
parallel = ["bundler", "server"]
```

**Failure.** A Service that ends while something still needs it has failed, also when it exits
with 0. So has one that isn't ready in time:

```
notch: target 'mail' failed: not ready after 60 seconds
notch: the last ready check of 'mail' exited with 7
mail | curl: (7) Failed to connect to 127.0.0.1 port 3001
```

## Out of scope

- Restarting a Service, and using one that already runs.
- Services that go on after notch ends.
- Built-in checks for a URL, a port or a line of output.
- Stopping a Service before the end of the run, when nothing needs it any more.
- Keeping the terminal for the named Target in a run that needs a Service.
- Changing how often notch checks.

## Contract

### File format: `notch.toml`

Two optional keys in `[targets.<name>]`:

| Key | Type | Rule |
|-----|------|------|
| `ready` | string | one Shell command, not blank |
| `ready_timeout` | integer | seconds, from 1 to 86400; 60 when absent; only with `ready` |

Problems, reported like the others in the Project file, with exit code 3:

| Problem | Message | At |
|---------|---------|----|
| `ready` has the wrong type | `ready must be a string` | the value |
| `ready` is empty or only whitespace | `ready must not be empty` | the value |
| `ready_timeout` has the wrong type or is out of range | `ready_timeout must be a whole number of seconds from 1 to 86400` | the value |
| `ready_timeout` without `ready` | `'ready_timeout' needs 'ready' in [targets.<name>]` | the key |
| `inputs` with `ready` | `'inputs' cannot be used with 'ready' in [targets.<name>]: a service is never up to date` | the `inputs` key |
| either key next to `parallel` | `'<key>' cannot be used with 'parallel' in [targets.<name>]: set it on the targets it lists` | the key |

- Next to `parallel`, only the last problem is given for the key itself; values are still checked.
- `parallel lists '<entry>', but '<other>' depends on it` no longer applies when `<entry>` is a
  Service, within a Project or across two. Cycles are still refused.

### When a Service is needed

- A Target **needs** a Service when its `depends_on` names it, or names a Parallel Target that
  stands for it as in spec 0012. It also needs what the Services that it needs, need themselves.
- A Service is needed by the run when a Target in the Run order needs it. That stays so until
  each of those Targets has ended, was skipped, or was up to date. For a Service among them, it
  stays so until that one isn't needed any more either, or, if nothing ever needed it, has ended.
- A Service that no Target in the Run order needs is an ordinary Target in that run: no ready
  check, no time limit, and it succeeds when its last Step does.

What follows is about Services that the run needs, also when they are named on the command line
or in a `parallel` list.

### Ready check

- It starts when the last Step of the Service starts. Earlier Steps run first, as always, so one
  of them can remove an old file that would make the check pass too soon.
- It runs through the Shell, in the Service's `cwd` with its `env`, and a silent stdin. It isn't
  echoed.
- One check runs at a time. The next starts 200 ms after the previous one ended, until one exits
  0. The Service is then ready, and is never checked again.
- What a check leaves in the background is killed when that check ends. A check that still runs
  when the time limit passes, the Service ends or the run stops is killed at once.
- The time limit counts from the start of the last Step.

### Order

- A Dependency on a Service is met when the Service is ready. This also holds for a Service that a
  Parallel Target lists, for what depends on that Parallel Target.
- The Run order doesn't change. A Service that an entry of a `parallel` list depends on comes before
  that list, as every Dependency does, and the rest of the list starts once it is ready.
- A run that needs a Service runs as with `-j 1` when `-j` isn't given: one Target at a time, in Run
  order, with prefixed output and a silent stdin for every Target. What Steps leave in the background is
  stopped at the end of the run.
- A Service takes a free Job when it starts, and gives it back when it is ready. One in a
  `parallel` list that is still to start shares the Job of that list, which is given back when each
  Target it started has ended or is ready.
- When every other Target has ended and nothing can start any more, notch stops all Services
  together, as in spec 0011. How they end then doesn't count, and there is no stopping line.

A run without `-j` is refused when a Service that it doesn't need has its own place in the Run
order and another Target with something to run comes after it. Nothing runs and the exit code is 2:

`notch: service '<name>' keeps running, so '<next>' would never start: use -j, or list both in 'parallel'`

`<next>` is the first Target after it. This comes after the problems with names and with the
Workspace. `notch run build api` is fine, since `api` comes last.

### Failure

| Cause | Line on stderr |
|-------|----------------|
| a Step fails or can't start | those of spec 0002 |
| the last Step exits with 0 while the Service is needed | `notch: target '<name>' failed: it ended while other targets need it` |
| the time limit passes | `notch: target '<name>' failed: not ready after <n> seconds`, then the last check |
| the check can't start | `notch: target '<name>' failed: cannot run its ready check: <reason>` |

The last check is the one that was running at the time limit when it had written something, and
otherwise the last one that ended. It is shown on stderr as one of these lines, and then its output:

- `notch: the last ready check of '<name>' exited with <code>`
- `notch: the last ready check of '<name>' was killed by signal <n>`
- `notch: the last ready check of '<name>' was still running`

The output has the Target's name in front, like that of a Step: stdout first, then stderr, and of
each only the last 64 KiB. The output of all other checks is dropped.

- Without `--keep-going`, a failed Service stops the run like any failure. The stopping line comes
  last, and names the Services that still run too.
- With `--keep-going`, it counts as a failed Target. What depends on it and hasn't started is
  skipped, Targets that already run go on, and the summary names it. One that wasn't ready in time is
  stopped only at the end of the run.
- A Service that ends when it isn't needed any more hasn't failed, whatever its exit code.
- `<name>` is plain or qualified, as in the rest of the run. There are no new exit codes: a failed
  Service gives 1.

### Up-to-date Targets

A Service has no Fingerprint, so what depends on it always runs
([spec 0013](0013-up-to-date-targets.md)). It may have `outputs`, which then count as being
written for as long as it runs.

### C++ interface

- **`project.h`**: `Target` gets `ready`, empty when it isn't a Service, and `ready_timeout` in
  seconds.
- **`dependency_graph.h`**: `findBlockedEntries` also learns which names are Services, and never
  gives those as blocked.
- **`runner.h`**: a function that says whether a Run order needs a Service, and one that finds the
  Service and the next Target of the refusal above. `cli.cc` prints it. `runTargets` picks the way
  to run.
- **`parallel_run.h`**: each Target of a stage also says which Services it needs, and a Service whether
  the run needs it. "Ready" becomes a state between begun and ended, which unlocks what waits
  for the Target.
- **`process.h`**, `ProcessGroup`:
  - `next` also takes a moment to wait until, and then gives a new event, `TimedOut`;
  - a new call kills everything that one started Step still has, at once, and frees what the group
    keeps for it. After it, that Step gives no events. Only ready checks use it.
- **`step_report.h`**: gets the new failure lines and those about the last check.
- `runStep` and `runCaptured` don't change.

## Decisions

- **`ready` makes a Target a Service**, instead of a separate key such as `service = true`. Without a
  check, notch couldn't know when to start what depends on it.
- **A command, not built-in checks.** It also covers files, and needs no network code. The cost is
  that it relies on tools such as `curl`. A table with a URL can be added later without breaking
  anything.
- **60 seconds, with a key.** A first build can be slow, and a limit keeps a typo from hanging CI.
- **Services stop at the end of the run**, so notch still stops everything together. A Service may
  run longer than needed, and two Services can't use the same port one after the other.
- **Every Target loses the terminal in such a run**, so there is one way to run several processes.
  Prompts don't work, and some programs turn off colours, which `env` can force.
- **Exit code 0 is a failure while needed.** What depends on a Service can't work without it.
- **A Service gives its Job back when ready.** Otherwise `-j 1` could never go on, while its start
  may be heavy enough to count.
- **A run that would wait forever is refused** rather than run in parallel by itself, so that only
  `-j` and `parallel` do that.
- **One event loop**, that of specs 0011 and 0012, also runs the checks. Running them with
  `runCaptured` would hold up output and Ctrl-C.
- **Checks are freed as they end.** One Service can take 300 checks, and every ended Step otherwise
  keeps an entry in the process table on Unix, and memory on Windows, until the run ends.
- **Assumption:** `inputs` on a Service is an error, since a server that has to run can't be up to date.
- **Assumption:** 200 ms is short enough not to be noticed, and long enough not to load the machine.
- **Known limitation:** the check can't tell which process answers. When an old server still uses the
  port, the check passes, and the run fails only when the new one ends because of it.
- **Known limitation:** with `-j`, a Service that nothing needs holds its Job until it ends, as in
  spec 0012. So `notch run -j 1 api web` never starts `web`.
- **Known limitation:** the refusal looks only at Services. notch can't know that an ordinary Target or a
  Parallel Target never ends.
- An older notch refuses a Project file with these keys, as it does with every unknown key.

Readings made while planning, where the text above leaves room:

- **A Target counts as a Service** in the checks of the Project file when it has the `ready` key, also
  when its value is wrong, as with `parallel`.
- **A Parallel Target that depends on a Service** needs it until the Targets that start in its place have
  ended. One with nothing left to start needs it until its place comes, which is when the Service is ready.
- **A Service that isn't needed any more when its turn comes** doesn't start. This only happens with
  `--keep-going`, after a failure. The summary names it as skipped, also when the command line names it.
- **A Service that isn't needed any more before it is ready** can't fail. Its check is killed, it gives
  its Job back, and no further Step of it starts. What runs of it is stopped at the end of the run.
- **A Service that fails gives its Job back**, also when it runs on until the end of the run. Its `outputs`
  count as being written until it really ends.
- **A Service ended by an interrupt** ends the run as in spec 0011 while it is needed, and is ignored when it isn't.
- **A check that exits 0 before notch notices that the time limit passed** makes the Service ready.
- **When no check has ended yet** at the time limit, the last check is the running one, also when it wrote
  nothing. A check that an interrupt ended is shown as killed by signal 2.
- **A listed Target that never starts** is only named through its Parallel Target in the summary, as in spec 0012.
- **The refusal** comes after the check of `inputs` and `outputs` outside the Project. `<next>` is the Target
  of the next place with something to run, so a Parallel Target is named itself.

Decided while building:

- **A Service that isn't needed any more holds nothing up.** What waited for it only because of its place in the Run
  order starts without it. Otherwise it would wait forever for a Service that never starts.
- **A Parallel Target stops needing its Services** when each ordinary Target it lists has ended and none of the Services
  it lists is needed. Otherwise a list with only Services would keep the run from ending.
- **A ready check that can't start** fails the Service. With `--keep-going`, the Service then runs on until the end of the
  run, like one that wasn't ready in time.
- **Known limitation:** with `--keep-going`, the summary names a Parallel Target with nothing left to start as skipped
  when a Service it depends on crashes after its place came. What runs and the exit code are right.

## Acceptance criteria

Project file:

- [x] A Target with `ready`, with or without `ready_timeout`, is valid, and appears in `notch project`
      like any other.
- [x] `ready_timeout` accepts 1 and 86400, and refuses 0, 86401, -1, `1.5` and `"60"`.
- [x] Each problem in the table gives its message at its position and exit 3. Several in one file
      are all reported.
- [x] A `parallel` list with an entry that another entry, or the Parallel Target, depends on is valid
      when that entry is a Service, and still refused when it isn't, within a Project and across two.
- [x] A cycle through a Service is refused.

Waiting:

- [x] What depends on a Service starts only after its check exited 0, and the Service still runs then.
- [x] A check that fails twice and then succeeds is run three times, and not again after that.
- [x] The check starts only when the last Step does: with a first Step that removes the file the check
      looks for, an old file doesn't make the Service ready.
- [x] The check runs in the Service's `cwd` with its `env`. Its echo and output don't appear on success.
- [x] A check that reads stdin gets neither input nor its end.
- [x] Two Targets that need the same Service share one process, with and without `-j`.
- [x] A Service that depends on another Service starts after that one is ready.
- [x] What depends on a Parallel Target that lists two Services starts when both are ready.
- [x] `parallel = ["bundler", "server"]`, with `server` depending on `bundler`, starts `server` when
      `bundler` is ready. When `server` exits 0, `bundler` is stopped and notch exits 0.
- [x] A Service in another Project of the Workspace works, with qualified names in every line.

Running:

- [x] `notch run mail` runs without prefixes and check, with notch's own stdin, and exits 0 when
      `mail` does.
- [x] Without `-j`, a run that needs a Service has the name in front of every line, also of Targets
      that don't need it, and never runs two Targets at once apart from ready Services.
- [x] With `-j 1`, what depends on a Service runs. With `-j 2` and a ready Service, two other Targets
      run at once. While a Service isn't ready, it takes a Job.
- [x] `notch run api web`, with two Services that nothing needs, gives the refusal, runs nothing and
      exits 2. So does `--all serve` with two Projects. `notch run api test` is refused too.
- [x] `notch run build api` and `notch run -j 2 api web` aren't refused.
- [x] `notch run mail seed` runs `mail` once and ends after `seed`.
- [x] What depends on a Service runs again although its own `inputs` didn't change.

Failure:

- [x] A Service that ends before it is ready fails the run at once, with exit code 0 and with 3, each
      with its line. notch exits 1 and nothing that depends on it starts.
- [x] A ready Service that ends while a Target that needs it runs fails the run, and that Target is
      stopped.
- [x] A Service that crashes after everything that needs it ended, while another Target still runs,
      doesn't change the exit code.
- [x] A Service that is never ready fails after `ready_timeout` seconds, with the line about its last
      check and that check's output.
- [x] A check that hangs doesn't extend the time limit, and is gone afterwards.
- [x] A slow first Step doesn't count towards the time limit.
- [x] With `--keep-going`, a failed Service is in the `failed` line, what depends on it in the `skipped`
      line, an unrelated Target still runs, and notch exits 1.
- [x] When a Target that needs a Service fails, the stopping line names the Service.

Stopping:

- [x] After success, failure, Ctrl-C and, on Unix, SIGTERM, no Service, check or child process of
      either is left running.
- [x] After success, a Service that exits with 1 when asked to stop leaves the exit code at 0. One that
      ignores the request is killed after the grace period, with its line.
- [x] Ctrl-C while notch waits for a Service exits 130 with `notch: interrupted`.
- [x] What a check leaves in the background is gone before the next check starts.
- [x] On Unix, ended checks leave no zombie processes while the run goes on.

Existing behaviour:

- [x] Every earlier acceptance criterion of `notch run` still holds in a run that needs no Service.
