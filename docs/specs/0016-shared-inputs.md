# 0016. Shared Inputs

- **Status:** Implemented
- **Date:** 2026-12-30

## Problem

Since [spec 0013](0013-up-to-date-targets.md), each Target lists all its Inputs itself. The Targets of
one Project mostly read the same files, so they repeat the same list: the Project's own folder without
installed packages and build output, the lock file, shared configuration, and the sources of every
library it uses. In one real `notch.toml`, 32 Targets do this, and the lists are most of the file.

It is also a risk. When a Project starts to use another library, several lists have to change, and a
forgotten one gives a wrong "up to date".

Done means that a Project's files are written down once, that a Target only says how it differs, and
that a Project can take over the list of a library it uses.

## Behaviour

A Project can declare **Shared Inputs** in `[project]`. An entry `@<project>` stands for the Shared Inputs
of that Project, in the `inputs` of a Target and in those of another Project:

```toml
# libs/contracts/notch.toml
[project]
name = "contracts"
version = "1.0.2"
inputs = ["**", "!node_modules", "../../package-lock.json", "../../tsconfig.base.json"]

[targets.test]
command = "npx jest"
inputs = ["@contracts"]
```

```toml
# apps/server/notch.toml
[project]
name = "server"
version = "1.0.2"
inputs = ["**", "!node_modules", "@contracts", "!../../libs/**/*.spec.ts"]

[targets.build]
command = "node esbuild.config.cjs"
inputs = ["@server", "!**/*.spec.ts"]
outputs = ["../../dist/apps/server"]

[targets.test]
command = "npx jest"
inputs = ["@server"]

[targets.lint]
command = "npx eslint ."
inputs = ["@server", "!../../libs", "../../eslint.config.mjs"]

[targets.serve]
command = "node ../../dist/apps/server/server.js"
depends_on = ["build"]
```

- A changed test of `server` makes `test` and `lint` run, but not `build`.
- A changed source file of `contracts` makes `build` and `test` of `server` run, but not `lint`.
- A changed test of `contracts` makes no Target of `server` run.
- `serve` has no `inputs`, so it always runs.

**Only Targets that ask.** Shared Inputs do nothing by themselves. A Target without `inputs` always
runs, also when its Project has Shared Inputs.

## Out of scope

- Several lists in one Project, or lists with a name of their own.
- Shared Inputs in `notch-workspace.toml`.
- Sharing `inputs_env` or `outputs`.
- Taking over the Shared Inputs of a bundled Project without an `@` entry.
- A Project without a Version. Splitting a `notch.toml` into several Projects gives each its own Version,
  as [spec 0008](0008-version-several-projects.md) has it.
- Changing the Project files of other repositories, or `inputs` in notch's own `notch.toml`.
- Showing Shared Inputs in `notch project` or `notch workspace`.

## Contract

### File format: `notch.toml`

`[project]` gets an optional key `inputs`, an array of strings. It takes the same entries as `inputs` of a
Target, by the rules of spec 0013. In both, an entry that starts with `@` is no longer a path:

| Entry | Stands for |
|-------|------------|
| `@<project>` | the Shared Inputs of that Project: the Target's own one, or another Member |
| `./@<path>` | a path that starts with `@` |
| `!./@<path>` | the same, excluded |

Problems that can be seen in the Project file itself, with exit code 3:

| Problem | Message | At |
|---------|---------|----|
| the problems of spec 0013 with `inputs` and its entries | as there | as there |
| `@` without a valid Project name after it | `invalid input '<entry>': expected @<project>, or './@...' for a path` | the entry |
| `!@` | `invalid input '<entry>': '!' cannot exclude a project, write '!./@...' for a path` | the entry |
| a Project's `inputs` names that Project | `project '<name>' cannot include its own inputs` | the entry |
| a Target names its own Project, which has no `inputs` key | `inputs names project '<name>', which has no inputs` | the entry |

Problems found when the Workspace is loaded, for every Member, also with exit code 3:

| Problem | Message | At |
|---------|---------|----|
| no Member has that name | `inputs names unknown project '<name>'` | the entry |
| that Member has no `inputs` key | `inputs names project '<name>', which has no inputs` | the entry |
| Shared Inputs include each other | `inputs cycle: a -> b -> a` | the entry in the first Project that leads to the second |

A cycle starts with its alphabetically first Project, and there is at most one for each first Project, as
for bundles. The first two problems come with the other unknown names, the third with the other cycles.

### Which files it stands for

- Every entry is relative to the root of the Project whose file it is in, also when another Project
  includes it.
- An entry with `!` excludes from the whole list it is in, including what `@` entries in that list bring
  in, whatever the order. It has no effect on what other lists find. So a Target can add back a file
  that the Shared Inputs exclude.
- A Target's own Outputs are never its Inputs, also when they come from Shared Inputs. Outputs of other
  Targets do count, so Shared Inputs with `**` have to exclude them.
- A file that is found in several ways counts once.
- `.git` and `.notch` are looked for in the path from the root of the Project whose entry finds them.
- A folder that is excluded by the list that finds it, or by one that includes that list, isn't read.

An `@` entry only stands for files. It is not a Dependency: no Target of that Project runs because of it.

**Fingerprint.** It covers the files that are found, with their paths relative to the root of the Target's
Project, and not how they were found. So moving entries from a Target to its Project doesn't make
the Target run, as long as the files stay the same.

### When the Workspace is needed

- `@` with the Target's own Project needs no Workspace, unless that Project's Shared Inputs name another one.
- When a Target in the Run order reaches another Project through `@`, directly or through other lists,
  notch loads the Workspace, as for a `depends_on` in another Project. The current Project must be a
  Member, and names in the output are qualified.
- Without a Workspace file: `notch: target '<target>' takes the inputs of project '<project>', but no
  notch-workspace.toml was found in <root> or its parents`, exit code 3, before anything runs.
- Entries with `..` in Shared Inputs follow "Outside the Project" of spec 0013, with the root of their own
  Project. They are checked only when a Target in the Run order reaches that list. Each problem is
  given once.

### Output

| Line | When |
|------|------|
| `notch: warning: input '<entry>' of project '<project>' matches no file, so targets that use it always run` | for each entry without `!` in Shared Inputs that matches nothing, after the exclusions of its own list |

- This line comes at most once in a run for each entry. Every Target that reaches the entry has no Fingerprint,
  except one for which the next point holds.
- Whether an entry in Shared Inputs matches is decided by its own list. When a Target excludes
  all that such an entry found, there is no warning. What a Target or another including list excludes isn't
  checked at all: an entry that leads there counts as matching for that Target, whether or not something is there.
- An `@` entry of a Target from which its own exclusions and Outputs leave nothing gives the warning
  of spec 0013, with `@<project>` as the entry.
- The warning about an Input that can't be read stays as it is, with a path relative to the root of
  the Target's Project.

### C++ interface

- **`project.h`**: `Project` gets `inputs`, entries with their position like those of a Target. An entry
  can tell whether it names a Project.
- **`workspace.h`**: `loadWorkspace` guarantees that every named Project exists and has Shared Inputs, and that
  they form no cycle.
- **`runner.h`**: the search for what a run needs from outside its Project also looks at `@` entries.
- **`outside_entries.h`**: also checks the Shared Inputs that the run reaches.
- **`input_files.h`**: gives the files of a Target from its own list and the Shared Inputs it reaches, and
  says of each entry without a match whose list it is in.
- **`fingerprint.h`, `up_to_date_check.h`**: get the Projects of the run, to look up Shared Inputs.
- **`step_report.h`**: gets the new warning.

## Decisions

- **One list per Project**, not several with names. A Project is already the unit that has files of its
  own, and one list leaves nothing to choose. The cost is that a repository with many apps in one `notch.toml`
  has to split it to benefit.
- **In the Project file, not the Workspace file**, so that a run within one Project still works
  without a Workspace, and a Project's files are described next to its Targets.
- **Targets ask for it.** If every Target got the Shared Inputs, a second `serve` or `deploy` would be up to
  date and do nothing.
- **`@<project>` for every Project, also the own one**, so that there is one form and no reserved name.
- **Included by writing it down, not through `bundles`.** The list shows all that counts, a library that isn't
  bundled can be included, and `bundles` stays about Versions.
- **Patterns stay relative to their own Project.** `!**/*.spec.ts` in `server` doesn't exclude the tests of
  `contracts`. Applying it there too would give one pattern two meanings, and `server` couldn't count its own
  tests while leaving out those of its libraries.
- **An exclusion belongs to its list**, so that a list means the same wherever it is included.
- **Entries that start with `@` change meaning.** A Project that has such a path in `inputs` now gets an
  error or has to write `./@`. That is rare enough to land as `feat`.
- **Assumption:** the new problems in the Workspace are found for all Members at once, as for `depends_on`.
- **Known limitation:** Shared Inputs that are too narrow give a wrong "up to date" for every Target
  that uses them. In return, there is one place to correct.
- An older notch refuses a Project file with `inputs` in `[project]`, as it does with every unknown key.
- **What is excluded isn't checked.** With `e2e/**/*.spec.ts` in the Shared Inputs and `!e2e` in a Target, notch doesn't
  look in `e2e` for that Target, so the entry can't make it warn or always run. A Target that doesn't exclude
  `e2e` still gets the warning when nothing there matches. Where a pattern lists a folder, the type in that listing decides
  what an excluded name can match: a file never stands for something below it, nor a folder for a file. Below `**` only
  names that are there count, so `**/gone.ts` with `!gone.ts` and no such file does give the warning.

Readings made while planning, where the text above leaves room:

- **Problems in the Project file.** As in spec 0013, an entry gives at most one problem. A repeated entry comes
  first, then the problems of the first table above in its order, then those of an invalid path. A Target that
  names its own Project gets no problem when `[project]` has an `inputs` key with a wrong value, since
  that has its own. When the file gives no `name`, notch can't tell which Project is its own.
- **`@` only means something in `inputs`.** In `outputs` it stays part of the name.
- **An `@` entry without files** gives its warning whatever the reason, so also when the Shared Inputs it
  stands for are already empty. For one in Shared Inputs that is the new warning, with `@<project>` as the entry.
- **Order of the warnings.** Entries are followed in the order of their list, and an `@` entry through the list
  that it stands for. The warnings of that list come before the one about the `@` entry itself.
- **A list that is reached in several ways** leaves a folder unread only when every way to it excludes
  that folder.
- **Which Project a missing Workspace file is about.** It is the first one that is found missing, with the Target
  whose `inputs` lead to it. The `depends_on` of a Target come before its `inputs`.
- **Order of the problems with `..`.** The Projects come in the order in which the run reaches them: that of a Target
  first, and then those whose Shared Inputs it reaches. Within a Project, they are sorted by position.

## Acceptance criteria

Shared Inputs in one Project:

- [x] A Target with `inputs = ["@app"]` in Project `app` is up to date the second time. Changing, adding or
      removing a file of the Shared Inputs makes it run.
- [x] With `["@app", "!**/*.spec.ts"]`, a changed `a.spec.ts` doesn't make the Target run, and a changed `a.ts` does.
- [x] With `["@app", "extra.txt"]`, a changed `extra.txt` makes it run, and not a Target with only `["@app"]`.
- [x] A Target can add back a file that the Shared Inputs exclude.
- [x] A Target without `inputs` runs every time, also when its Project has Shared Inputs.
- [x] A changed file in the Target's own Outputs that also matches the Shared Inputs doesn't make it run.
- [x] Moving entries from a Target to `[project]` and writing `@app` in their place leaves it up to date.
- [x] All of this works without a Workspace file, and below a broken one when no entry starts with `..`.

Other Projects:

- [x] When `server` includes `@contracts`, a changed file of `contracts` makes a Target with `@server` run. The
      same holds through a third Project, and for a Target that names `@contracts` itself.
- [x] Entries of `contracts` find the files of `contracts`, also when `server` has files with the same names.
- [x] `!../../libs/**/*.spec.ts` in the Shared Inputs of `server` leaves out the tests of `contracts` for the
      Targets of `server`, and not for those of `contracts`.
- [x] `!**/*.spec.ts` in a Target of `server` doesn't leave out the tests of `contracts`.
- [x] When two included Projects include the same third one, its files count once, and an exclusion in one
      of the two doesn't leave out what the other one brings in.
- [x] No Target of `contracts` runs because of `@contracts`.
- [x] A run that reaches another Project through `@` has qualified names. Without a Workspace file it gives its
      message, runs nothing and exits 3. When the current Project isn't a Member, it exits 3 too.
- [x] A run of a Target that reaches no other Project works without a Workspace file, also when another
      Target in the same Project needs it.

Paths:

- [x] `./@file` is a path and `!./@file` excludes it.
- [x] An entry with `..` in Shared Inputs that leads above the Workspace root gives the message of
      spec 0013 at its position, once, only when the run reaches it.
- [x] A folder without read permission gives no warning when the Shared Inputs exclude it, nor when only the
      Target does.

Warnings:

- [x] An entry of Shared Inputs that matches nothing gives its warning once in a run with two Targets that
      use it, with and without `-j`. Both run every time.
- [x] When a Target excludes all that an entry of the Shared Inputs finds, there is no warning about that entry.
- [x] When an entry of the Shared Inputs matches nothing and leads to a folder that a Target excludes, that Target gives
      no warning about it and can be up to date, also when the folder doesn't exist. Another Target with `@app` does warn.
- [x] When a Target excludes everything that `@app` brings in, it gives the warning of spec 0013 for `@app`.

Problems:

- [x] Every problem in the two tables gives its message at its position, with exit code 3.
- [x] `inputs = []` in `[project]`, and one with only `!` entries, give the messages of spec 0013.
- [x] A Project's `inputs` with only `@` entries is accepted.
- [x] A cycle of two Projects and one of three are each reported once.

Existing behaviour and documentation:

- [x] Without `inputs` in `[project]` and entries with `@`, every acceptance criterion of spec 0013 still holds.
- [x] The README explains Shared Inputs, `@<project>`, and that exclusions are relative to their own Project.
