# 0018. Main Project

- **Status:** Implemented
- **Date:** 2027-01-02

Builds on [spec 0008](0008-version-several-projects.md), [spec 0010](0010-version-output-as-json.md) and
[spec 0017](0017-private-projects.md).

## Problem

GitHub marks one release per repository as the latest. Its page shows that one first, and `/releases/latest`, which
install scripts use, leads to it. In a Workspace, several Projects get a GitHub release at the same time, and
nothing says which of them is the product. `notch-action` therefore marks none, so `/releases/latest` doesn't
work in such a repository.

Done means that a developer marks one Project as the main one, and that CI can read the mark from
`notch version --json` to choose the latest release.

## Behaviour

```toml
# kernel/notch.toml
[project]
name = "axon"
version = "0.2.0"
main = true
```

`notch version --all --json` then says which of the released Projects is the main one, and a release job uses it:

```sh
jq -r '.projects[] | "\(.tag) --latest=\(.main)"' <<< "$result"
```

```
axon@0.3.0 --latest=true
cursor@0.2.0 --latest=false
```

When only `cursor` has something to release, no Project in the document is the main one. The job then leaves the
latest release as it was.

Two marked Projects in one repository are a mistake, which notch reports before it writes anything:

```
$ notch version --all
notch: projects 'axon' and 'cursor' are both marked as main in one repository; remove main from one notch.toml
```

The mark changes nothing else: not the Version, Version tag, Changelog or Bump of any Project, and not `notch run`.

## Out of scope

- Publishing GitHub releases. notch still never talks to a git host.
- Using the mark in `notch-action`, which needs its own spec there: copying `main` into the `Notch-Release` trailer and
  the `projects` output, and marking that release as the latest when it is published.
- Choosing a main Project when none is marked, also when only one Member has a Version.
- A warning when a repository with several Projects has no main one.

## Contract

### File format: `notch.toml`

| Key | Type | Required | Meaning |
|-----|------|----------|---------|
| `project.main` | boolean | no | whether this is the Main Project of its repository; `false` when absent |

Problems in one Project file, both with exit 3:

| Problem | Message | At |
|---------|---------|----|
| `main` is not a boolean | `main must be true or false` | the value |
| a private Project has `main`, whatever its value | `main cannot be used in a private project, which has no releases` | the key |

The second replaces the first.

### Command line

No new options or exit codes.

**Two Main Projects.** Step 1 of a Workspace run (spec 0008) also checks that no two Members in the repository of a
chosen Project have `main = true`:
`notch: projects '<first>' and '<other>' are both marked as main in one repository; remove main from one notch.toml`,
exit 3.

- It follows the rules for a shared Tag pattern. Members that weren't chosen count too, every later Member is
  reported against the first, and nothing is written or printed on stdout, also with `--json` and `--dry-run`.
- When Members also share a Tag pattern, those problems come first, and both kinds are reported.
- Members in different repositories may each be the main one.
- Plain `notch version`, `notch run`, `notch project` and `notch workspace` don't check it.

**`notch version --json`.** Each object in `projects` gets one more key, after `tag`:

| Key | Type | Meaning |
|-----|------|---------|
| `main` | boolean | whether the Project file has `main = true` |

It is always present, and only repeats the Project file. An unmarked Project that is alone in its repository gives
`false`. The text output of `notch version` stays the same.

**`notch project`** prints `main: true` for a marked Project, after `version` and `tag`:

```
name: axon
version: 0.2.0
tag: axon@{version}
main: true
```

**`notch workspace`** puts `main` first in what follows the folder:

```
  axon    0.2.0  kernel  (main)
  cursor  0.1.0  plugins/cursor  (uses axon 0)
  app     1.4.0  app  (main; bundles types 1.2.0; uses api 1)
```

Both print nothing about it for other Projects, also with `main = false`.

### C++ interface

- **`project.h`**: a `Project` says whether it is marked as main; never true for a private one that `loadProject` returned.
- **`version_report.h`**: `ReportedProject` has the same mark, and `printVersionReport` prints it as `main`.
- **`version_command.h`**: step 1 of `runWorkspaceVersion` includes the new check. No signature changes.

## Decisions

- **In `notch.toml`, not as `main = "axon"` in `notch-workspace.toml`.** It is then next to `version` and `tag`, plain
  `notch version --json` can report it without looking for a Workspace, and a Workspace over several repositories can
  have one in each. The cost is that two Projects can be marked, which needs a check.
- **Only an explicit mark counts.** If the only Project with a Version were the main one by itself, giving a
  second one a Version would silently stop updating the latest release.
- **One per repository, checked only when versioning a Workspace**, as for Tag patterns. The mark only matters for releases, so a
  mistake in it never stops `notch run`.
- **`main` says what the Project is, not what to do with its release.** So notch says nothing about a prerelease, which
  GitHub refuses as the latest: whoever publishes decides that from the Version.
- **A key for each Project in the JSON**, not one name next to `projects`. It means the same with and without a
  Workspace, and a script that handles one Project at a time has it at hand.
- **No ADR.** The key and the JSON field are small, and follow from specs 0008, 0010 and 0017.
- **Assumption:** `main = false` is allowed, and means the same as no key. In a private Project it is still an error, as
  an empty `bundles` is.
- **Assumption:** when a run covers several repositories, the Tag pattern problems of all of them come before the first
  problem with two Main Projects. Both are in Member order.
- **Assumption:** in a Project file with several problems, the one with `main` comes after that with `tag` and before those
  with `bundles`.
- **Known limitation:** an older notch reports `main` as an unknown key, so CI must have a notch with this feature
  before a Project file uses it.

## Acceptance criteria

Project file:

- [x] `main = true` and `main = false` load, and so does a Project file without `main`.
- [x] `main = "true"` and `main = 1` give `main must be true or false` at the value, and exit 3.
- [x] `main = true`, `main = false` and `main = "x"` in a private Project each give only the message about private
      projects, at the key, and exit 3.

Printing:

- [x] `notch project` prints `main: true` after `version`, and after `tag` when that is set. With `main = false` or
      without the key it prints what it did before.
- [x] `notch workspace` prints `(main)`, and `(main; bundles ...; uses ...)` with relationships. Lines of other Projects
      don't change.

Versioning:

- [x] `notch version --all --json` with a marked `axon` and an unmarked `cursor`, both with something to release, gives
      `"main":true` and `"main":false`, right after `tag`. So it does with `--dry-run` and with `--release`.
- [x] When only `cursor` has something to release, the document holds only `cursor`, with `"main":false`.
- [x] Plain `notch version --json` gives `"main":true` in a marked Project, also without a Workspace file, and
      `"main":false` in an unmarked one.
- [x] Two marked Members in one repository give the message and exit 3 with `--all`, and with the name of a third
      Member in that repository. No file changes, no commit or tag is made, and stdout is empty, also with `--json`.
- [x] Three marked Members give two lines, each naming the first one.
- [x] Two marked Members that also share a Tag pattern give both messages, the Tag pattern first.
- [x] Two marked Members in different repositories are versioned with `--all`, each with `"main":true`.
- [x] Two marked Members in one repository don't stop `notch run --all`, `notch workspace`, or plain `notch version`
      in one of them.
- [x] Without `--json`, marking a Project changes nothing in the output, Version, Changelog or tags of `notch version`.

Documentation:

- [x] The README explains how to mark the Main Project, and that publishing its release as the latest is up to CI.
