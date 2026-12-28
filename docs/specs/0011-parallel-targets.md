# 0011. Parallel Targets

- **Status:** Implemented
- **Date:** 2026-12-28

## Problem

notch runs one Target at a time and waits for each Step to end. A development server
never ends, so no Target can start both a backend and a frontend. A developer opens a
terminal for each, or hides `a & b & wait` in a Step. That leaves processes behind
after a crash or Ctrl-C, mixes up their output, and doesn't work under `cmd.exe`.

Done means that one command starts everything a Project needs while it is developed,
shows which process wrote what, and leaves nothing running when it ends.

## Behaviour

A Target can have a `parallel` list instead of a `command`. It is then a **Parallel
Target**: it has no Steps of its own, and runs the Targets it lists at the same time.

```toml
[targets.backend]
command = "./build/server --port 8080"
depends_on = ["build"]

[targets.frontend]
command = "npm run dev"
cwd = "web"

[targets.dev]
description = "Run the backend and the frontend"
parallel = ["backend", "frontend"]
```

```
$ notch run dev
> build: make server
cc -o build/server server.c
> backend: ./build/server --port 8080
> frontend: npm run dev
backend  | listening on :8080
frontend | ready on http://localhost:5173
^Cnotch: interrupted
$ echo $?
130
```

`notch run backend` still runs only the backend, connected to the terminal as before.

**Order.** The Dependencies of the Parallel Target run first, then those of each listed
Target, in list order. They run one at a time, as in spec 0002. Only when all of them
have succeeded do the listed Targets start, together. Each runs its own Steps in order.
The Parallel Target is done when all listed Targets are, and only then does the rest of
the Run order continue. A Target still runs at most once: a listed Target that already
ran in this run is not started again.

**Output.** Every line a listed Target writes gets its name in front, padded to the
longest name in the list. Lines from stdout go to stdout and lines from stderr to stderr.
Lines of different processes never mix.

**Input.** Listed Targets get a stdin that never gives input and never ends.

**Failure.** When a Step of a listed Target fails, notch stops the others and exits 1.
A listed Target that succeeds is done, and the others go on.

```
backend  | error: port 8080 is already in use
notch: target 'backend' failed: step 1 exited with 1
notch: stopping 'frontend'
```

**Stopping.** notch asks each remaining process, and the processes it started, to stop.
What still runs after 5 seconds is killed. Ctrl-C stops everything the same way, and a
further Ctrl-C while notch is stopping kills at once.

**Workspaces.** The list may hold qualified names, such as `["api/dev", "web/dev"]`.
The Workspace is then needed, as for a Dependency in another Project (spec 0007).

## Out of scope

- Running Targets in parallel from the command line (`--parallel`), and running
  Dependencies, or the Projects of `--all`, in parallel. `notch run --all dev` still
  waits for one Project's `dev` before it starts the next.
- A Parallel Target inside a `parallel` list.
- Waiting until a listed Target is ready before starting another, and restarting one.
- Raw output, choosing prefixes or colours, and sending input to a listed Target.
- Changing the 5 seconds, and letting the others go on after a failure.
- A limit on how many Targets run at once.

## Contract

### File format: `notch.toml`

| Key | Type | Required | Rule |
|-----|------|----------|------|
| `targets.<name>.command` | as in spec 0001 | unless `parallel` is there | |
| `targets.<name>.parallel` | array of strings | no | not empty; each entry is `<target>` or `<project>/<target>`; no duplicates |

- A Target with `parallel` may also have `description` and `depends_on`, but not
  `command`, `cwd` or `env`.
- `depends_on` may name a Parallel Target, which must then end first.
- `parallel` entries count as edges, like `depends_on`, when looking for cycles.
- An entry can't be something that has to finish before the list starts: neither the
  Parallel Target nor another entry may depend on it, directly or through other Targets.

### Error messages

Diagnostics in spec 0001's format, exit 3. The position is that of the entry unless
the table says otherwise.

| Problem | Message |
|---------|---------|
| `command` and `parallel` (at the `parallel` key) | `[targets.<name>] has both 'command' and 'parallel': use one of them` |
| `cwd` or `env` with `parallel` (at that key) | `'<key>' cannot be used with 'parallel' in [targets.<name>]: set it on the targets it lists` |
| wrong type (at the value) | `parallel must be an array of strings` |
| empty list (at the value) | `parallel must not be empty` |
| the Target itself | `target '<name>' cannot run itself in parallel` |
| duplicate | `parallel lists '<entry>' more than once` |
| malformed qualified name | `invalid parallel target '<entry>': expected <target> or <project>/<target>` |
| qualified name of the Project itself | `parallel names this project's own target '<entry>': write '<target>'` |
| unknown Target | `parallel names unknown target '<entry>'` |
| unknown Project | `parallel names unknown project '<project>'` |
| a Parallel Target | `parallel lists '<entry>', which has a 'parallel' list itself` |
| an entry that must finish first | `parallel lists '<entry>', but '<other>' depends on it` |

- `<other>` is the Parallel Target, or the first other entry that depends on `<entry>`.
- A Target with neither key gives `[targets.<name>] is missing required key 'command'`,
  as before.
- A cycle keeps spec 0001's message. Its position is the `depends_on` or `parallel` value
  through which the cycle leaves its first Target, or across Projects the entry.
- What involves another Project is checked when the Workspace is loaded, in the stages of
  spec 0007: unknown names in stage 4, the last two problems and cycles in stage 5.

Without a Workspace file, a run that reaches such an entry prints this and exits 3:
`notch: target '<target>' runs '<project>/<target>' in parallel, but no notch-workspace.toml was found in <root> or its parents`

### Command line

Target arguments for a Parallel Target are refused before anything runs, after the names
are checked, with exit 2: `notch: arguments after '--' cannot be used with parallel target '<name>'`.

`notch project` and `notch workspace` list a Parallel Target like any other.

### Output of a run

`<name>` is plain or qualified, as in the rest of the run.

| When | Line on stderr | Exit |
|------|----------------|------|
| before each Step | `> <name>: <step>` | — |
| a Step fails or can't start | the failure lines of spec 0002 | 1 |
| after that, if others still run | `notch: stopping '<name>'`, with more names as `'<a>', '<b>'` in list order | — |
| a Target is killed after 5 seconds | `notch: killed '<name>': still running after 5 seconds` | — |
| Ctrl-C, or a Step ended by an interrupt | `notch: interrupted`, once everything has stopped | 130 |

- A line of output is `<name>`, padding, ` | `, then the text, byte for byte.
- A line is written once it is complete. Text without a newline at the end of a Step is
  written as a line, with a newline added. A line longer than 64 KiB is split into lines
  of 64 KiB, so that it can't use unlimited memory.
- Output that arrives while notch is stopping is still shown.
- Only the first failure is reported. How a process ends after notch asked it to stop is
  not reported and doesn't change the exit code.
- After Ctrl-C the exit code is 130, however the processes end. A Ctrl-C while notch is
  stopping after a failure kills at once, and the exit code stays 1.
- When notch can't write output any more, for example because `head` closed the pipe, it
  stops everything and exits 1.

### Stopping

| | Unix | Windows |
|---|---|---|
| What is stopped | the process group of each Step | the job of each Step |
| Asked with | SIGTERM, or SIGINT after Ctrl-C | Ctrl-Break |
| Killed with | SIGKILL | ending the job |

- A Step ends when its Shell does. What it leaves in the background is stopped when the
  Parallel Target ends, whether that succeeds or not.
- On Unix, SIGTERM, SIGHUP or SIGQUIT sent to notch stops everything too, after which
  notch ends by that signal. A SIGHUP that was already ignored when notch started, as under
  `nohup`, stays ignored. On Windows, closing the console kills everything.

### C++ interface

- **`project.h`**: `Dependency` is renamed `TargetReference`, since `parallel` entries have
  the same shape. `Target` gets `parallel`, a list of them in file order. Exactly one of
  `steps` and `parallel` is non-empty.
- **`runner.h`**: `runOrder` returns a list of stages. A stage has the `target` and, for a
  Parallel Target, the listed Targets that have yet to run, in list order.
  `findOutsideDependency` also follows `parallel`, and its result says which kind of entry
  it found. `runTargets` also takes the stream for stdout.
- **`process.h`**: a new `ProcessGroup` runs several Steps at once. Its caller can:
  - start a Step with a Shell, `cwd` and `env`, which gives an id or throws `StepStartError`;
  - wait for the next event: output (id, stdout or stderr, bytes), an ended Step (id,
    `StepResult`), a killed Step (id), an interrupt, or a request to end notch;
  - ask everything to stop, or kill everything. After asking, it kills by itself when the
    grace period is over. The period is set at construction, so tests can shorten it.

  Destroying it kills whatever still runs. No platform type appears in the header.
- `runStep` and `runCaptured` don't change.

## Decisions

- **A `parallel` key, not a flag on `depends_on`.** A Dependency must finish first, and
  a server never does. Listed Targets stay ordinary Targets that also run alone.
- **Prefixed output.** It goes through a pipe, so some programs turn off colours. A
  Target can force them through `env`, for example with `FORCE_COLOR`.
- **Stop on failure, not on every end.** This suits servers as well as checks such as
  `lint` and `test`.
- **An open, silent stdin.** Some watchers, such as `esbuild --watch`, stop when stdin
  ends. A program that waits for input hangs until Ctrl-C.
- **A fixed 5 seconds.** A key for it can be added later without breaking anything.
- **No nesting.** Allowing it later breaks nothing.
- **Only declared lists run in parallel**, so the Run order stays predictable elsewhere.
- **notch's own process layer is extended**, as
  [ADR 0002](../adr/0002-start-step-processes-with-own-platform-layer.md) foresaw.
- **Assumption:** `cwd` and `env` next to `parallel` are errors, not defaults for the
  listed Targets. Those would then behave differently when run alone.
- **Assumption:** Target arguments are refused, as it isn't clear which Target they are for.
- **Assumption:** a list with one entry is valid, and still gets prefixes.
- **Known limitation:** a process that leaves its process group, such as a daemon, isn't
  stopped on Unix. Nor is anything when notch itself is killed with SIGKILL. Ctrl-Z
  suspends notch but not the processes it runs.
- **Known limitation:** a Shell without job control makes what it starts with `&` ignore
  SIGINT. After Ctrl-C such a process runs on until notch kills it after 5 seconds.
- **Known limitation:** while whatever reads notch's output doesn't read on, such as a paused
  `notch run dev | less`, notch waits to write. Ctrl-C, a request to end and the grace period
  then have no effect until it reads on or closes the output.
- **Known limitation:** a process that notch may not signal, such as one started with `sudo`,
  isn't stopped on Unix. notch waits for it until the grace period is over, on macOS only when it
  is the Step's Shell itself, and then ends without a line while it runs on.
- **Known limitation:** on Linux without a readable `/proc`, ended processes that nobody
  reaps, as in some containers, count as running until the grace period is over.
- **Known limitation, Windows:** Git's `sh.exe` sometimes doesn't stop on Ctrl-Break. notch then
  kills it after the grace period, with the line for that.
- **Known limitation, Windows:** Ctrl-Break also reaches the Steps directly. A Step that handles
  it by exiting with a non-zero code before notch gets the key makes the run a failure, with exit
  code 1, and the others are then killed at once.
- **notch's own `notch.toml`** can't use `parallel` until a release has it.

Readings made while planning, where the text above leaves room:

- **One problem per entry.** An entry of `parallel` gets the first problem that applies, in
  the order of the table, as an entry of `depends_on` does. Cycles are reported separately.
- **What must finish first** is found through `depends_on` and `parallel` of the Targets in
  between. A path back through the Parallel Target itself is only reported as a cycle.
- **`<entry>` and `<other>`** are written as the list writes them, and the Parallel Target
  by its plain name, also across Projects.
- **A Target counts as a Parallel Target** when it has the `parallel` key, also when its value
  is wrong.
- **The refusal of Target arguments** names the Target as the command line does, and comes
  before a missing Workspace is reported.
- **Prefixes are padded to the whole list**, also to an entry that already ran and isn't started.
- **The stopping line** names the listed Targets that have not finished. What finished
  Targets left in the background is stopped without a line, but does get the line about being
  killed. That line comes at most once per Target, and not when a Ctrl-C causes the kill.
- **A Step ended by an interrupt** that notch didn't get itself is handled as a Ctrl-C: the
  others are asked with SIGINT and the exit code is 130.
- **Ctrl-C while the leftovers of a successful list are stopped** kills at once, prints
  `notch: interrupted` and exits 130.
- **SIGTERM, SIGHUP or SIGQUIT while notch is already stopping** doesn't kill at once, but
  notch still ends by that signal afterwards. No line announces it.
- **Output that can't be written** is noticed at the next write, to stdout or stderr. notch
  then stops everything without a line of its own.
- **Ctrl-Break** on Windows does the same as Ctrl-C. When a Step ended by an interrupt before
  notch got one, the first that notch gets counts as the same key press, and a later one kills.
- **An ignored SIGHUP stays ignored**, so that `nohup notch run dev` outlives its terminal, as
  it does for a Target with Steps.

## Acceptance criteria

Project file:

- [x] A Target with `parallel` and no `command` is valid, also with `description` and
      `depends_on`, and appears in `notch project` like any other.
- [x] Each problem in the table of error messages gives its message at its position and
      exit 3. Several in one file are all reported.
- [x] A Target with neither `command` nor `parallel` gives spec 0001's message.
- [x] A cycle through a `parallel` entry is reported, within a Project and across two.
- [x] An entry that another entry, or the Parallel Target, depends on through a third
      Target is reported.
- [x] `depends_on` naming a Parallel Target is valid.

Running:

- [x] Two listed Targets that each wait for a file the other one creates both succeed,
      and notch exits 0.
- [x] The Dependencies of the Parallel Target and of its entries all end before the first
      listed Target starts, in the order described, each once.
- [x] When one of those Dependencies fails, no listed Target starts and notch exits 1.
- [x] A listed Target with two Steps runs them in order, while the others run.
- [x] A Target that depends on a Parallel Target starts after all listed Targets end.
- [x] With `dev` listing `a` and `b`, `notch run a dev` runs `a` once, before `b`.
- [x] A list with one entry works.
- [x] Each listed Target runs in its own `cwd` with its own `env`.
- [x] `notch run dev -- x` prints its message, runs nothing and exits 2.
- [x] `notch run backend` runs without prefixes and with notch's stdin.

Output:

- [x] Prefixes are padded to the longest name. stdout lines arrive on stdout, stderr
      lines on stderr, and notch's own lines only on stderr.
- [x] Two Targets that each write 10,000 lines at once give 20,000 whole lines, each
      Target's in order.
- [x] A last line without a newline is shown and ended with one. An empty line is shown
      as just the prefix.
- [x] A line of 64 KiB is one line; one byte more gives two.
- [x] A line is shown while its process still runs.
- [x] When stdout is closed early, nothing keeps running.

Input:

- [x] A listed Target that reads stdin gets neither input nor its end while it runs.

Failure and stopping:

- [x] When one listed Target exits with 3, the others are stopped, stderr has the failure
      line and then the stopping line, and notch exits 1.
- [x] When one exits 0, the others go on. When the last one fails there is no stopping line.
- [x] A listed Target whose `cwd` doesn't exist gives the `cannot run step` line, and the
      others are stopped.
- [x] After a failure, no further Step or Target starts.
- [x] A process that ignores the request is killed after the grace period, with its line. One
      that ends within it is not, and its last output is shown.
- [x] A child process that a Step started is stopped too, also when its Shell already ended.
- [x] Ctrl-C stops everything, prints `notch: interrupted` and exits 130, also when the
      processes exit 0.
- [x] A second Ctrl-C kills at once. After a failure, a Ctrl-C kills at once and notch
      exits 1.
- [x] On Unix, SIGTERM to notch stops everything, and notch ends by SIGTERM.
- [x] Under `nohup`, SIGHUP to notch stops nothing.

Workspaces:

- [x] `parallel = ["api/dev", "web/dev"]` runs each in its own Project's folder, with
      qualified names in every line.
- [x] Without a Workspace file it prints its message, runs nothing and exits 3, while
      other Targets of the Project still run.

Existing behaviour:

- [x] Every earlier acceptance criterion of `notch run` still holds.
