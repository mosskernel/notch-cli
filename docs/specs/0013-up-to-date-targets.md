# 0013. Up-to-date Targets

- **Status:** Implemented
- **Date:** 2026-12-29

## Problem

`notch run` runs every Target every time. `notch run test` always runs `build` first, and
`notch run --all test` tests Projects that nobody touched. Compilers often have an
incremental build that hides some of this; test runners, linters and bundlers mostly don't.
So a developer waits for work that can't have another result.

Done means that a Target can declare what it reads, that it then doesn't run again while
nothing it declared has changed, and that notch says so. Targets that declare nothing
always run, as before.

## Behaviour

A Target can declare its **Inputs** and **Outputs**:

```toml
[targets.build]
command = "node esbuild.config.cjs"
inputs = ["src/**", "esbuild.config.cjs", "../../package-lock.json", "!src/**/*.spec.ts"]
inputs_env = ["NODE_ENV"]
outputs = ["dist"]
```

```
$ notch run test
> build: up to date
> test: npx jest
```

**Up to date.** When a Target with `inputs` succeeds, notch stores its **Fingerprint**, which
covers everything that Target declared. The next time, the Target is up to date when its
Fingerprint is still the same and all its Outputs exist. notch then writes one line instead of
running it. An up-to-date Target counts as succeeded.

**Dependencies.** A Dependency's Fingerprint is part of that of the Target. So a changed
Input of `build` also makes `test` run. A Dependency without `inputs` always runs, and notch
can't tell what it changed, so what depends on it always runs too.

**When in doubt, it runs.** A pattern that matches nothing, an Input that can't be read, or a
damaged Fingerprint makes the Target run. It never makes notch fail.

**`notch run --force`** runs every Target of the run, up to date or not, and stores new
Fingerprints. It is meant for changes that notch can't see, such as a new compiler, and for CI
that wants to be certain.

## Out of scope

- Restoring earlier Outputs, or replaying what an up-to-date Target printed before.
- Sharing Fingerprints or Outputs between machines.
- Finding Inputs by itself, and noticing new tool versions or Outputs that were changed by hand.
- Explaining why a Target wasn't up to date.
- Sets of Inputs with a name, or shared by several Targets.
- `inputs` in notch's own `notch.toml`: that needs a released notch that knows the key.

## Contract

### File format: `notch.toml`

Three optional keys in `[targets.<name>]`, each an array of strings:

| Key | Holds |
|-----|-------|
| `inputs` | paths and patterns of the files that the Target reads |
| `inputs_env` | names of variables in notch's own environment that change what the Target does |
| `outputs` | paths of the files and folders that the Target makes |

`outputs` may stand without `inputs`. The Target then always runs, but notch knows what it
overwrites (see [Shared Outputs](#shared-outputs)).

Problems, reported like the others in the Project file, with exit code 3:

| Problem | Message | At |
|---------|---------|----|
| wrong type | `<key> must be an array of strings` | the value |
| `inputs` is `[]` | `inputs must not be empty` | the value |
| `inputs` has only entries with `!` | `inputs needs an entry without '!'` | the value |
| the same entry twice | `<key> lists '<entry>' more than once` | the entry |
| an input that is empty, only `!`, absolute, or has `..` after another part | `invalid input '<entry>': expected a relative path or pattern, with '..' only at the start` | the entry |
| `**` next to other characters, as in `src**` | `invalid input '<entry>': '**' must be a whole folder name` | the entry |
| an output that is empty, absolute, holds `*`, or has `..` after another part | `invalid output '<entry>': expected a relative path without '*', with '..' only at the start` | the entry |
| an output that is the Project root or a folder above it | `invalid output '<entry>': it holds the whole project` | the entry |
| a bad name in `inputs_env` | `invalid environment variable name '<name>'` | the entry |
| `inputs_env` without `inputs` | `'inputs_env' needs 'inputs' in [targets.<name>]` | the key |
| any of the three next to `parallel` | `'<key>' cannot be used with 'parallel' in [targets.<name>]: set it on the targets it lists` | the key |

### Paths and patterns

- Entries are relative to the Project root, not to `cwd`, with `/` between parts.
- `*` matches any run of characters, also an empty one, within one name. `**` matches any number
  of folders, also none; at the end it matches every file below. No other character is special.
- An entry whose last part has no `*` and that matches a folder stands for every file in it, at any
  depth. So `src` equals `src/**`, and `src/*` is only the files directly in `src`.
- An entry that starts with `!` excludes what the rest of it matches. Excluding always wins,
  whatever the order. An excluded folder isn't read at all. An exclusion may match nothing.
- Matching is case-sensitive. Hidden files match, and so do files that git ignores.
- Never an Input: anything in a folder named `.git` or `.notch`, a `.git` file, the Target's own
  Outputs, and what isn't a regular file, such as a socket.
- A symlink to a file counts with the contents of that file. A symlink to a folder that a
  part with `*` finds isn't entered: it counts as the path it holds. So does a broken symlink. A
  part without `*` follows symlinks.

**Outside the Project.** An entry of `inputs` or `outputs` may start with `..`, up to the
Workspace root: the folder of the `notch-workspace.toml` that is nearest above the Project root.
notch searches for that file only when a Target in the Run order has such an entry, and doesn't
read it. These problems come before anything runs, also with `--force`, with exit code 3 and the
position of the entry:

| Problem | Message |
|---------|---------|
| no Workspace file | `'<entry>' is outside the project, but there is no notch-workspace.toml in <root> or its parents` |
| above the Workspace root | `'<entry>' is outside the workspace root <root>` |

### Fingerprint

A Target has a Fingerprint only when it has `inputs` and every Dependency has a Fingerprint. A
Dependency on a Parallel Target stands for that one's own Dependencies and all Targets it
lists, as in spec 0012. The Fingerprint is a SHA-256 ([ADR 0006](../adr/0006-detect-changes-with-own-sha-256-of-contents.md)) over:

- the path, relative to the Project root, and the contents of every Input;
- the Steps, `cwd`, `env` and the Target arguments;
- for each name in `inputs_env`: whether it is set in notch's environment, and its value;
- the kind of Shell, the operating system and the processor architecture;
- the qualified name and Fingerprint of each of its own Dependencies, in any order;
- a number that changes when notch works out Fingerprints in another way.

It doesn't cover file times, permissions, the description, the location of the Project, or
other lines of `notch.toml`. The same Target has the same Fingerprint whether it is named,
a Dependency, or run from a `parallel` list, with or without `-j`.

### When notch checks and stores

1. When a Target's turn comes, after its Dependencies have succeeded, notch works out its
   Fingerprint. A Dependency can therefore make Inputs.
2. Without `--force`, when that equals the stored one and all Outputs exist, the Target is up to
   date and its Steps don't run. A folder counts as existing also when it is empty.
3. Otherwise notch removes the stored Fingerprint before the first Step starts. It does so for
   every Target that runs, also one without `inputs`.
4. When the last Step has succeeded, notch stores the Fingerprint of point 1. An Input that changed
   while the Target ran thus counts as changed the next time. After a failure, Ctrl-C or a stop, it
   stores nothing.

Only the last success is kept: after `notch run test -- -R Foo`, a plain `notch run test` runs.

An up-to-date Target in a `parallel` list doesn't start; the others do. With `-j`, an up-to-date
Target takes no Job.

### Shared Outputs

Two Outputs overlap when they are the same path or one lies inside the other. When a
Target with Outputs runs, notch removes the stored Fingerprints of all other Targets in the same
Project with an overlapping Output, before its first Step and again when it ends, however it
ends. So after `build:prod` wrote `dist`, `build` runs again.

What depends on `build` may then have used the `dist` of `build:prod`. So once a Target begins to run,
the others that share an Output with it have no Fingerprint any more in this run for what depends on
them, directly or through other Targets, also when they were up to date. The same holds for a Target that
succeeds while one that shares an Output with it is still running. A dependant that starts after that runs
and stores nothing. One that was already running stores nothing when it ends, and has no Fingerprint
for its own dependants. What a dependant stored before that stays.

### Storage

Fingerprints are in `.notch/` in the root of each Project, with a `.gitignore` in it that holds
`*`. notch creates the folder when it first stores one, so a Project without `inputs` never gets
it. Each Target has its own file, so that two notches at once can't bring back each other's old
Fingerprints. The file names and format are internal and may change. Deleting the folder
is always safe, and makes every Target run once.

### Command line

```
  run [--all] [-j|--jobs <n>] [--keep-going] [--force] <target>... [-- <arg>...]
                      ...
                      --force also runs targets that are up to date
```

`--force` may stand anywhere before the first `--`. A second one is the usage error `notch: --force
given more than once`, exit code 2, found together with those of spec 0012.

### Output

All lines go to stderr, with the Target's name plain or qualified as in the rest of the run:

| Line | When |
|------|------|
| `> <name>: up to date` | in place of the echo lines of a Target that is up to date |
| `notch: warning: input '<entry>' of target '<name>' matches no file, so it always runs` | for each entry without `!` that matches no Input, after exclusions |
| `notch: warning: cannot read input '<path>' of target '<name>': <reason>` | for the first file or folder that can't be read |
| `notch: warning: cannot update <path>: <reason>` | when a stored Fingerprint can't be written or removed |

- After one of the first two warnings the Target has no Fingerprint: it runs, and so does what
  depends on it. The third doesn't stop or fail anything either.
- When a Dependency has no Fingerprint, notch doesn't read the Target's Inputs, so these warnings
  about them don't appear.
- A damaged or unreadable stored Fingerprint counts as none, without a line.
- A stored Fingerprint that can't be removed is made invalid in its place, so that it counts as none. The
  third warning comes all the same.
- There are no new exit codes for `run`. When everything is up to date, it exits 0.
- An up-to-date Target is in neither line of the `--keep-going` summary.

### C++ interface

- **`project.h`**: `Target` gets `inputs`, `inputs_env` and `outputs`. Entries of `inputs` and
  `outputs` keep their position, for the problems that only show at run time.
- **`sha256.h`** (new): the SHA-256 of bytes that come in pieces. Pure.
- **`input_files.h`** (new): from a Project root, `inputs` and `outputs`, gives the sorted Inputs,
  the entries that match nothing, or what can't be read. Knows nothing of Targets that run.
- **`fingerprint.h`** (new): works out a Fingerprint, says whether a Target is up to date, and
  stores and removes Fingerprints. The only module that knows `.notch/`.
- **`runner.h`**: `RunOptions` gets `force`. `runTargets` gets each Target's own Dependencies, which
  `RunStage::waits_for` doesn't give for a listed Target, since it merges those of the whole list.
- **`parallel_run.h`**: `runParallel` asks for each Target whether it is up to date just before it
  would start, and reports how it ended, so that both ways to run share one set of rules. A stage
  can now end without starting a process, which can make later stages ready at once.
- **`step_report.h`**: gets the up-to-date line and the warnings.

## Decisions

- **Opt-in per Target.** notch can't know what a command reads, so only its author can say that
  running it again is pointless.
- **"Up to date", not "skipped".** Since spec 0012, a skipped Target is one that couldn't run
  because a Dependency failed.
- **A Dependency without `inputs` makes its dependants run.** The alternative, looking only at
  a Target's own Inputs, reports old results as good when an Input is forgotten. The cost is that one
  Dependency such as `docker compose up -d` turns this off for everything that depends on it.
- **Hidden and git-ignored files match.** A forgotten `.eslintrc` would give a wrong "up to
  date", and running needs no git. `members` keeps its own rule, as in a shell. Whoever writes
  `**` in a folder with `node_modules` has to exclude that.
- **A pattern without a match warns and runs.** Accepting it silently would hide a typo, and an
  error would break a run in which a file doesn't exist yet.
- **Outputs only have to exist.** Comparing their contents would mean reading all of `build/`
  every time, and tools such as `ctest` write there later. Shared Outputs get the rule above.
- **What depends on an overwritten Output has no Fingerprint.** In `notch run build build:prod test`, where
  `test` depends on `build`, `test` tests the Output of `build:prod`. Storing that success would make a later
  `notch run test` build again and then call `test` up to date, for an Output it never tested. notch can't
  tell which of the two Outputs a dependant read, so it runs once more than may be needed. A Target
  that rewrites the Output of its own Dependency keeps its Fingerprint, since that is what it is for.
- **Contents, not file times**, so that changing branches or a fresh checkout changes nothing.
  See [ADR 0006](../adr/0006-detect-changes-with-own-sha-256-of-contents.md).
- **`--force` is for the whole run**, so it always means "as if nothing were stored".
- **`.notch/` in the Project**, not a cache in the home folder: each clone and worktree has its own
  Outputs, so it needs its own Fingerprints, and they disappear together.
- **The Workspace file is found but not read**, so that a run within one Project still works
  below a broken one.
- **Assumption:** reading every Input on every run is fast enough. A shortcut by file time and size
  can be added later without changing the contract.
- **Assumption:** permissions don't matter, also not whether a file is executable.
- **Known limitation:** a forgotten Input gives a wrong "up to date", such as green tests for code
  that wasn't tested. The README tells users to list lock files and shared configuration, and to
  use `--force` where that must not happen.
- **Known limitation:** Targets in different Projects with overlapping Outputs aren't noticed.
- **Known limitation:** a Target that writes files matching its own `inputs`, without listing them in
  `outputs`, runs at least once more.
- **Known limitation:** with `-j` or in a `parallel` list, output and Ctrl-C wait while notch reads
  the Inputs of a Target.
- **Known limitation:** a notch that is killed can't remove Fingerprints any more. It removed
  those that matter before the first Step, so only Targets that ran at the same time and share
  Outputs are affected.
- **Known limitation:** a stored Fingerprint that notch can neither remove nor write, as on a read-only file
  system, or when a symlink has taken the place of its file, stays valid. After a failure or a
  Target that shares an Output, a Target can then wrongly be up to date. The warning `cannot update` tells of it.
- **Known limitation, Windows:** a Step that exits 0 because of the key press (Ctrl-Break with `-j` or in a
  `parallel` list, Ctrl-C or Ctrl-Break without) can end before notch has seen the key. Its Target then counts
  as succeeded and its Fingerprint is stored. `--force` runs it again.
- An older notch refuses a Project file with these keys, as it does with every unknown key.

Readings made while planning, where the text above leaves room:

- **Problems in the Project file.** An entry gives at most one problem, the first that applies in the
  order of the table. "The same entry" means the same text, so `src` and `src/` may both be there.
  Next to `parallel`, `inputs_env` without `inputs` gives only the problem about `parallel`.
- **Writing a path.** Empty parts and `.` are dropped, so `./src/` equals `src`, and `./!a` names a
  file that starts with `!`. "Absolute" and the separators are as for `cwd`, so on Windows a drive
  letter counts as absolute and `\` also separates parts.
- **Comparing paths.** `..` is resolved in the text, as in the search for the Workspace file. So
  `../api/src/a` in the Project folder `api` is `src/a`, and `../api` is an Output that holds the
  whole Project. Whether an Output holds a file or overlaps another one is also decided on the text,
  without following symlinks.
- **Case.** A part without `*` has to be spelled as on disk, also on a file system that ignores case.
- **A symlink to a folder that isn't entered**, and a broken one, is an Input when its own path
  matches the entry, as a file would be. So `src/*` finds `src/link`, and `*/package.json` finds
  neither `link` nor `link/package.json`.
- **What an entry with `!` excludes** is decided on the text of the path, without looking at symlinks. So
  `!*/a` also excludes `link/a` when `link` is listed, although `*/a` as an Input wouldn't find it.
- **`.git` and `.notch`** are looked for only in the path from the Project root, so a Project that
  itself lies in a folder with such a name works.
- **One kind of warning per Target.** When a folder can't be read, the entries without a match aren't
  named, since that folder may be why. When an entry has no match, notch doesn't read contents.
- **Paths in warnings.** `<path>` of an Input is relative to the Project root, with `/`. That of a
  stored Fingerprint is absolute, and gives its warning once per run.
- **The Fingerprint** doesn't cover the text of `inputs` or `outputs`, only what `inputs` finds, nor the
  order of `inputs_env`.
- **An entry that starts with `..`** needs a Workspace file, also when it leads back into the Project.
  The folder that its `..` parts lead to must be the Workspace root or below it. The search starts in the
  Project root itself. All these problems are reported, after those of the command line and of
  loading the Workspace, and before notch looks for the Shell.
- **With `-j`, notch looks at a Target when a Job is free**, since Inputs could still change while it
  waits for one. In a `parallel` list, it looks at all Targets before it starts the first.
- **A Step that exits 0 although notch got a Ctrl-C or SIGQUIT** while it ran may be incomplete. The Target
  succeeds as before, but notch stores nothing, and what depends on it runs too.
- **When notch can't prepare to run Steps at the same time**, no Target has started, so all stored
  Fingerprints stay.
- **Several Targets in a row:** the limitation about output and Ctrl-C holds until notch has looked at every
  Target whose turn came at that moment.
- **`notch project`** doesn't show the new keys, as it doesn't show Steps or Dependencies.

## Acceptance criteria

Up to date:

- [x] A second run of a Target with `inputs` writes `> <name>: up to date`, runs no Step and exits 0.
- [x] Changing the contents of an Input, adding, removing or renaming one makes the Target run.
- [x] Giving an Input a new time or new permissions, or copying the whole Project with `.notch/` to
      another folder, doesn't.
- [x] Changing a Step, `cwd`, a value in `env` or the Target arguments makes it run. Changing
      `description` doesn't.
- [x] A variable in `inputs_env` that gets another value, is set to empty after being unset, or
      is unset makes it run. One that isn't listed doesn't.
- [x] When an Output is missing, it runs. When an Output is an empty folder, it doesn't.
- [x] A Target without `inputs` runs every time, and creates no `.notch/`.
- [x] After a failed Step, a Step that can't start, or Ctrl-C, the next run runs the Target, also when
      its Inputs are again those of an earlier success.
- [x] An Input that a Step changes while the Target runs makes the next run run it.
- [x] After `notch run test -- x`, `notch run test -- x` is up to date and `notch run test` runs.

Dependencies:

- [x] A changed Input of a Dependency makes the Dependency and what depends on it run, also through
      another Target and in another Project.
- [x] When a Dependency runs only because its Output was missing, what depends on it is up to date.
- [x] A Target whose Dependency has no `inputs` runs every time, also when that is indirect.
- [x] A Target that depends on a Parallel Target runs when an Input of a listed Target changed, and
      is up to date when nothing did.
- [x] An Input that a Dependency makes is compared after that Dependency ran.
- [x] A Target that ran by name is up to date as a Dependency, in a `parallel` list and with `-j`.

Patterns:

- [x] `src/*` matches `src/a` and not `src/b/c`; `src/**`, `src` and `src/` match both; `src/**/c`
      matches `src/c` and `src/b/c`; `*.ts` doesn't match `src/a.ts`.
- [x] `*` and `**` match `.env` and a git-ignored file. Files in `.git` and `.notch` never count.
- [x] `!` excludes both before and after the entry that includes. A folder without read permission
      that is excluded gives no warning.
- [x] A changed file in the Target's own Outputs that also matches `inputs` doesn't make it run.
- [x] A changed file behind a symlink to a file makes it run. A symlink that points to its own parent
      folder doesn't hang notch.
- [x] An entry without a match gives its warning, and the Target runs every time. An exclusion
      without a match gives none.
- [x] An Input without read permission gives its warning, and the Target runs.

Outside the Project:

- [x] A changed file matched by `../../libs/contracts/src/**` makes the Target run.
- [x] An Input or Output directly in the Workspace root is accepted. One above it, or any with `..`
      without a Workspace file, gives its message with position, runs nothing and exits 3.
- [x] A broken Workspace file doesn't matter to a run that only searches for it.
- [x] `notch project`, and a run without such a Target, work without a Workspace file.

Shared Outputs:

- [x] After `build`, `build:prod` with the same Output, and `build` again, the last one runs. The same
      holds when one Output lies inside the other, when `build:prod` has no `inputs`, and
      when it fails.
- [x] After both ran at once with `-j 2`, at most one is up to date.
- [x] `dist` and `dist2` don't overlap.

Storage:

- [x] After a first success in a git repository, `git status` shows nothing new.
- [x] An empty, cut off or random stored Fingerprint, and a deleted `.notch/`, make the Target run
      without a message.
- [x] When `.notch` can't be written, the run gives the warning and exits 0.
- [x] A Target named `test:unit`, and one named `con`, are up to date the second time, also on Windows.

`--force` and other options:

- [x] `--force` runs the named Targets and their Dependencies. The next run without it is up to date.
- [x] `--force --force` gives its message and exits 2. After `--`, `--force` is a Target argument.
- [x] `notch --help` shows `--force`.
- [x] With `-j 1` and `-j 4`, a run in which everything is up to date writes a line for each Target, in
      Run order, and exits 0. One in which some are runs the others in the right order.
- [x] In a `parallel` list, up-to-date Targets don't start and the others do.
- [x] With `--keep-going`, an up-to-date Target isn't in the summary, and what depends on it isn't skipped.
- [x] In a run that uses the Workspace, all new lines have qualified names.

Project file:

- [x] Every problem in the table of the file format gives its message at its position, exit code 3.
- [x] `outputs = []`, `inputs_env = []` next to `inputs`, and `outputs` without `inputs` are accepted.

Hash and documentation:

- [x] The SHA-256 of the published test vectors is right, also for the empty input, for 55, 56, 63, 64
      and 65 bytes, and for one input given in pieces of different sizes.
- [x] The README explains the keys and `--force`, and warns about forgotten Inputs.

Existing behaviour:

- [x] Without the new keys and `--force`, every acceptance criterion of specs 0002, 0006, 0007, 0011
      and 0012 still holds.
