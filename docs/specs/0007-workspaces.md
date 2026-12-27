# 0007. Workspaces

- **Status:** Implemented
- **Date:** 2026-12-26

## Problem

notch handles one Project at a time. A developer whose work spans several
Projects, in separate git repositories cloned side by side or in one shared
repository, has to go into each folder and run notch there, in an order they
have to remember. A Target can only depend on Targets in its own `notch.toml`,
so nothing records that `app` needs `lib` built first. Forgetting it gives a
stale build or a confusing compile error.

Done means that one command, from anywhere in the group, runs a Target in every
Project or in a chosen one, with Dependencies in other Projects run first. Each
Project still works on its own.

## Behaviour

A **Workspace** is a group of Projects, its **Members**, declared in a
**Workspace file**, `notch-workspace.toml`, in a folder above them:

```toml
[workspace]
members = ["app", "libs/*"]
```

```
work/                      not a repository, or the root of a shared one
  notch-workspace.toml
  app/notch.toml           name = "app"
  libs/core/notch.toml     name = "core"
  libs/net/notch.toml      name = "net"
```

A Target in another Project is written `<project>/<target>`, a **qualified
name**, using the Project's name and not its folder. In `app/notch.toml`:

```toml
[targets.build]
command = "make"
depends_on = ["generate", "core/build"]
```

- `notch run build` in `app` runs `app/generate`, `core/build`, then `app/build`.
- `notch run core/test` runs that one Target, from anywhere in the Workspace.
- `notch run --all test` runs `test` in every Member that has it.
- `notch workspace` prints the Workspace.

Each Target runs in its own Project's folder. As in spec 0002, a Target runs at
most once, one at a time, and the first failure ends the run.

**notch reads the Workspace only when it needs it**: for `notch workspace`,
`--all`, a qualified name on the command line, or a Run order that reaches a
Dependency in another Project. Every other command behaves as before, whatever
state the Workspace is in. So someone who cloned only `app` can still use
`notch project`, `notch version` and any Target that needs no other Project.
`notch run build` fails there before any Step runs.

**Finding the Workspace file.** notch searches the Project root, or the folder
it was started in when the command uses no current Project, then each parent.
The nearest `notch-workspace.toml` wins. Unlike Discovery, the search does
*not* stop at a git repository's root, because Members can be repositories of
their own.

## Out of scope

- Versioning or releasing several Projects together, and Version tags per
  Project. That is the next spec. Until then, two Projects in one repository
  still compete for the same `v<Version>` tags.
- Cloning, fetching or showing the git status of repositories.
- Running Projects in parallel, and continuing after a failure (`--keep-going`).
- Filtering `--all` by Project, folder or changed files.
- Targets, environment variables or settings in the Workspace file, and
  inheriting them from it.
- An option that names the Workspace file, and Workspaces inside Workspaces.
  The nearest file is the only one used.
- Optional Members, and excluding a folder from a pattern.

## Contract

### File format: `notch-workspace.toml`

TOML 1.0 in UTF-8. Any other key or table is an error, as in spec 0001.

| Key                 | Type             | Required | Rule                                         |
|---------------------|------------------|----------|----------------------------------------------|
| `workspace`         | table            | yes      |                                              |
| `workspace.members` | array of strings | yes      | each entry is a path or a pattern; may be empty |

- An entry is a relative path with `/` separators that, normalized, stays inside
  the folder of the Workspace file (the **Workspace root**). `"."` is allowed.
- An entry without `*` is a path. Its folder must hold a `notch.toml`.
- An entry with `*` is a pattern. `*` matches any run of characters within one
  folder name, but not a leading `.`. The pattern takes the matching folders
  that hold a `notch.toml` and ignores the rest. Matching none is fine.
- **Member order** is the order of the entries; one pattern's matches are sorted
  by path. A folder matched more than once counts once, at its first place.
- Members have different Project names.

### File format: `notch.toml`

An entry of `depends_on` may also be `<project>/<target>`, both valid names by
spec 0001. Whether they exist is checked when the Workspace is loaded, not when
the Project is.

### Error messages

Diagnostics use spec 0001's format. All of these exit 3.

Found when loading a Project:

| Problem | Message |
|---------|---------|
| malformed qualified name | `invalid dependency '<entry>': expected <target> or <project>/<target>` |
| qualified name of the Project itself | `depends_on names this project's own target '<entry>': write '<target>'` |

Found when loading the Workspace. The stages run in order, and a stage with
problems reports them all and ends the load:

| Stage | Problem | Message | Position |
|-------|---------|---------|----------|
| 1 | syntax, unknown key, missing key, wrong type | as in spec 0001 | as in spec 0001 |
| 1 | absolute, empty, or outside the Workspace root | `member '<entry>' must be a relative path inside the workspace root` | the entry |
| 1 | `**` in an entry | `member '<entry>' must not contain '**'` | the entry |
| 1 | a path without a `notch.toml` | `member '<entry>' has no notch.toml` | the entry |
| 2 | a Member's Project file is invalid | that Project's own diagnostics | in that file |
| 3 | two Members share a name | `project name '<name>' is already used by <path of the first notch.toml>` | none; the later Member's file |
| 4 | unknown Project in `depends_on` | `depends_on names unknown project '<project>'` | the entry |
| 4 | unknown Target in `depends_on` | `depends_on names unknown target '<project>/<target>'` | the entry |
| 5 | cycle across Projects | `dependency cycle: app/build -> core/build -> app/build` | the entry in the first Target that leads to the second |

A cycle is reported once and starts with its alphabetically first qualified name.
Diagnostics from several Members come in Member order.

Found when a command needs the Workspace:

| Problem | Message |
|---------|---------|
| no Workspace file, for `workspace`, `--all` or a qualified name | `notch: no notch-workspace.toml found in <start> or its parents` |
| no Workspace file, for a Dependency | `notch: target '<target>' depends on '<project>/<target>', but no notch-workspace.toml was found in <root> or its parents` |
| the current Project is used but is not a Member | `notch: <notch.toml path> is not a member of <Workspace file path>` |
| the Workspace file can't be read | `notch: cannot read <path>: <reason>` |

### Command line

```
  run [--all] <target>... [-- <arg>...]
                      run targets and their dependencies;
                      <project>/<target> names a target in another project;
                      --all runs them in every project of the workspace;
                      arguments after -- go to the target's last step
  workspace           print the Workspace as notch understands it
```

**`notch run`**

- Plain names belong to the current Project, found by Discovery or `--file`.
  With `--all`, or with only qualified names, no current Project is needed or
  loaded. The search for the Workspace file then starts in the current folder,
  or in the folder of the file `--file` names.
- Plain and qualified names can be mixed.
- `--all` may stand anywhere before `--`. For each name, in the order given,
  the Run order takes every Member that has the Target, in Member order.
  Dependencies still come first. Members without the Target are skipped silently.
- Target arguments work with one qualified name, but not with `--all`.

These usage errors come before anything is loaded, print the usage and exit 2:

| Problem | Message |
|---------|---------|
| `--all` twice | `notch: --all given more than once` |
| a qualified name with `--all` | `notch: run --all takes only plain target names, got '<name>'` |
| arguments with `--all` | `notch: arguments after '--' cannot be used with --all` |

These come after loading, for every such name, once each, and exit 2:

| Problem | Message |
|---------|---------|
| unknown Project | `notch: unknown project '<project>'` |
| unknown Target in a known Project, or a malformed qualified name | `notch: unknown target '<name>'` |
| `--all` with a Target no Member has | `notch: no project in the workspace has target '<name>'` |

In a run that uses the Workspace, every echo and failure line has the qualified
name, also for the current Project: `> core/build: make`,
`notch: target 'core/build' failed: step 1 exited with 2`. Other runs keep the
plain name. Exit codes don't change.

**`notch workspace`** takes no arguments; one is a usage error. It prints to
stdout, and nothing when loading fails:

```
root: /home/me/work
file: /home/me/work/notch-workspace.toml

projects:
  app   1.4.0   app
    build     Build the app
    generate
  core  0.12.1  libs/core
    build
```

Members come in Member order, with name and Version padded to the longest and
the folder relative to the Workspace root, with `/` separators (`.` for the
root itself). Their Targets follow in name order, laid out as in
`notch project` but indented four spaces. No line ends in a space. Without
Members, the header is `projects: none`.

### C++ interface

- **`workspace.h`** (new): `Workspace` holds `file`, `root` and `projects` (each a
  `Project`, in Member order). `findWorkspaceFile(start)` returns the nearest
  Workspace file or none. `loadWorkspace(file)` returns a valid `Workspace` or
  throws `WorkspaceError`, which carries `Diagnostic`s from one or more files in
  the order above.
- **`project.h`**: `Target::depends_on` becomes a list of `Dependency`: `project`
  (empty for the same Project), `target`, and the entry's `line` and `column`,
  so that problems found later can point at it.
- **`runner.h`**: `runOrder` and `runTargets` work on a set of Projects and on
  Targets identified by Project and Target name. A run without a Workspace is
  the case of one Project. `runTargets` is told whether to print qualified names.
- **`workspace_printer.h`** (new): `printWorkspace(workspace, out)`.

## Decisions

- **A separate Workspace file**, not a table in `notch.toml` or a scan
  ([ADR 0004](../adr/0004-declare-workspaces-in-their-own-file.md)).
- **Two specs.** Running comes first and is useful alone; versioning follows.
- **`/` separates Project and Target.** Neither name can contain it, while `:`
  is already used in names such as `test:unit`.
- **Plain names keep their meaning.** `notch run build` is always the current
  Project's, wherever it is run. Only `--all` widens it.
- **A missing Workspace fails only the runs that need it.** Skipping the
  Dependency would hide that something wasn't built.
- **Paths must exist, patterns may match nothing.** A typo in a path is caught,
  and patterns allow partial checkouts.
- **Stop at the first failure**, as in spec 0002.
- **Assumption:** the whole Workspace must be valid once it is needed. A broken
  Member blocks a run that doesn't touch it, as a broken Target blocks its Project.
- **Assumption:** with several names, `--all` goes name by name, so
  `--all build test` builds everything before testing anything.
- **Assumption:** `--all` refuses Target arguments, following spec 0006, where
  arguments go to exactly one Target.
- **Assumption:** a Project below a Workspace file but not a Member can't use the
  Workspace, so its name can't clash with a Member's.
- **Reading, `*`:** as in a shell, a folder name that starts with `.` matches only a
  pattern part that itself starts with `.`. Matching is case-sensitive, matches
  are sorted folder name by folder name, and a folder that can't be listed
  matches nothing.
- **Reading, one folder:** entries that lead to the same folder on disk count once,
  also through a symlink, so a link next to a Member in `libs/*` isn't a name clash.
  The first spelling is the one printed.
- **Reading, one problem per entry:** a `members` entry gets only the first message
  that applies, in the order of the table. In `depends_on`, spec 0001's self and
  repeated checks come first, then malformed, then the Project's own name, then
  unknown Target. An entry without `/` is never a malformed qualified name.
- **Reading, cycles:** spec 0001's rule of one cycle per first Target applies. "First"
  compares qualified names as text, byte by byte. Cycles are reported in the
  Member order of their first Target, then by position.
- **Reading, unknown names come before a Dependency's Workspace.** With only plain
  names, an unknown one exits 2 without the Workspace being read, even when another
  name needs it. With a qualified name, the Workspace is loaded first, then every
  unknown name is reported in the order given.
- **Reading, not a Member:** this is checked after the Workspace loads, so the
  Workspace's own problems come first. The current Project is a Member when its
  Project file is a Member's `notch.toml`, compared on disk; another file in a
  Member's folder, given with `--file`, is not.
- **Reading, the missing Workspace message** names only the first Dependency in another
  Project that the depth-first walk of the Run order reaches, and the Target that lists it.
  When `test` depends on `["core/test", "build"]` and `build` on `core/build`, it names
  `test` and `core/test`, although `build` would run before `test`.
- **Reading, `--file` without a current Project:** only its folder is used, also for
  `notch workspace`. The file itself isn't read and need not exist.
- **Reading, usage errors:** arguments are checked left to right for unknown options
  and a second `--all`, then for a missing name, then the other `--all` errors.
  With `--all`, any name that holds `/` counts as qualified.
- **Reading, `notch workspace`** pads Target names per Project, as `notch project` does.
- **Paths are UTF-8 on every platform.** A `members` entry and a Target's `cwd` are read as
  UTF-8, also on Windows, where they used to be read in the system code page.
- **Known limitation, Windows:** a Member whose path has characters outside the system code
  page is found, but notch can't load or print it yet and stops without a message. The
  cause is older than Workspaces: notch turns paths into narrow text in several places.

## Acceptance criteria

Workspace file:

- [x] `members = ["app", "libs/*"]` gives `app`, then the Projects in `libs/` by path.
- [x] A folder matched by a path and a pattern appears once, at its first place.
- [x] `libs/*` ignores folders without `notch.toml` and folders starting with `.`,
      and is valid when `libs` is empty or missing. `lib-*` matches `lib-a`, not `app`.
- [x] `members = []` is valid, and `notch workspace` prints `projects: none`.
- [x] `"."` makes the Project in the Workspace root a Member.
- [x] `""`, `"/abs"`, `"../x"`, `"a/**"` and a path without `notch.toml` each give
      their message at the entry's position and exit 3; several are all reported.
- [x] A missing `[workspace]`, a missing or mistyped `members` and an unknown key
      each give spec 0001's message and exit 3.
- [x] Problems in two Members' files are all reported, in Member order.
- [x] Two Members with one name give the duplicate name message and exit 3.

Finding it:

- [x] It is found from a Member that is its own git repository, and from a
      subfolder of that Member.
- [x] With two Workspace files above the start, the nearest is used.
- [x] `notch run --all`, `notch run core/build` and `notch workspace` work in the
      Workspace root when it holds no `notch.toml`.
- [x] `notch --file work/app/notch.toml run --all build`, started outside the
      Workspace, uses the Workspace in `work`.
- [x] Without a Workspace file, those three commands print the not-found message and exit 3.

Dependencies:

- [x] `notch run build` in `app` runs `core/build` before `app/build`, each in its
      own Project's folder with its own `env`.
- [x] A Target that two Projects depend on runs once.
- [x] Without a Workspace, `notch run build` in `app` prints the Dependency
      message, runs no Step and exits 3. `notch project`, `notch version` and a
      Target without outside Dependencies still work.
- [x] The same holds when the outside Dependency is reached through another
      Target of `app`.
- [x] With an invalid Workspace file, a Target without outside Dependencies still runs.
- [x] `"/build"`, `"core/"`, `"a/b/c"` and `"app/build"` in `app`'s own
      `depends_on` each give their message at the entry and exit 3.
- [x] An unknown Project, an unknown Target and a cycle across two Projects each
      give their message at the right entry and exit 3, and no Step runs.
- [x] In a Project that is not a Member, `notch run build` with an outside
      Dependency prints the not-a-member message and exits 3.

Command line:

- [x] `notch run --all test` runs `test` in every Member that has it, in Member
      order, and skips the others silently.
- [x] `notch run --all build test` runs every `build` before the first `test`,
      when no Dependency says otherwise.
- [x] A failing Step under `--all` ends the run with exit 1, and later Members don't run.
- [x] `--all` works before and after the names; `--all` after `--` is a Target argument.
- [x] `notch run build core/test` runs the current Project's `build`, then `core/test`.
- [x] `notch run core/test -- -v` passes `-v` to `core/test`'s last Step only.
- [x] `--all` without a name, `--all` twice, `--all core/build` and
      `--all test -- -v` are usage errors with exit 2.
- [x] `nope/build`, `core/nope`, `core/` and `--all nope` give their messages, run
      nothing and exit 2.
- [x] Runs that use the Workspace echo qualified names; others echo plain ones.
- [x] `notch workspace` prints the layout above exactly; with an extra argument it
      exits 2.
- [x] `notch --help` shows `--all`, qualified names and `workspace`.
- [x] Every earlier acceptance criterion for a single Project still holds.
