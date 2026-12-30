# 0017. Private Projects

- **Status:** Implemented
- **Date:** 2026-12-30

Builds on [spec 0008](0008-version-several-projects.md) and
[spec 0009](0009-relationships-between-projects.md).

## Problem

Every Project needs a Version, also one that is never released:

- `contracts` is an internal package whose code only ships inside `api`. It still gets its own Version,
  Version tags and Changelog, which nobody reads, and each change to it makes an extra Release.
- `e2e` holds end-to-end tests, and the root of a repository may only hold Targets. Nobody ships them,
  yet `notch version --all` releases them.

Done means that such a Project says it is private. It then keeps its Targets, Shared Inputs and place in the
Workspace, and versioning leaves it alone: no Version, Version tag, Changelog or Release.

## Behaviour

```toml
# libs/contracts/notch.toml
[project]
name = "contracts"
version = "private"
```

`notch run` treats it like any other Project: others can depend on its Targets and include `@contracts`.

`notch version --all` leaves it out without a message. Naming it is a mistake, so that is an error:

```
$ notch version contracts
notch: project 'contracts' is private and has no version
```

**Its changes count only for the Project it is in.** When `contracts` is in the folder of `api`, a commit that
only changes `contracts` counts for `api`, like any other file of `api`. Anywhere else, such a commit gives no
Project a Bump and is in no Changelog, also when `api` ships that code. A package outside `api` whose changes must
raise it needs a Version and an entry in the `bundles` of `api`, as in spec 0009.

## Out of scope

- Raising the Projects that ship a private one from outside their folder, or telling that it changed.
- Leaving out `version` to mean private. The key stays required.
- Changes to `notch run`.

## Contract

### File format: `notch.toml`

`project.version` is a SemVer Version, or exactly `private`. A private Project may have `uses`, but not `tag` or
`bundles`. No Project can name a private one in `bundles` or `uses`.

Problems in one Project file, all with exit 3:

| Problem | Message | At |
|---------|---------|----|
| `project.version` is neither | `invalid version '<value>': expected a SemVer version such as 1.2.0, or 'private'` | the value |
| a private Project has `tag` | `tag cannot be used in a private project, which has no version tags` | the key |
| a private Project has `bundles`, also an empty one | `bundles cannot be used in a private project, which has no version to raise` | the key |

The last two replace any other problem with the value of that key. The message for an invalid Version in `bundles`
stays that of spec 0009, also for `private`.

Problems found when loading the Workspace, in stage 4 (spec 0007), also with exit 3:

| Problem | Message | At |
|---------|---------|----|
| `bundles` names a private Project | `bundles names project '<name>', which is private and has no version` | the entry's key |
| `uses` names a private Project | `uses names project '<name>', which is private and has no version` | the entry's key |

### Command line

No new options or exit codes.

| Run | Result | Exit |
|-----|--------|------|
| `notch version` in a private Project | `notch: project '<name>' is private and has no version` | 3 |
| `notch version <name>...` that names a private one | the same line for each, once, with those about unknown names, in the order given | 2 |
| `notch version --all` | private Projects are left out without a message | as before |
| `notch version --all` where every Member is private | `notch: every project of the workspace is private` | 4 |

- The two errors come before any git call, write nothing, and print nothing on stdout, also with `--json`. The
  first one also comes before the search for the Workspace.
- In the last row, `--json` prints `{"projects":[]}`, as in spec 0010.
- Private Members don't count in step 1 of a Workspace run, so they never share a Tag pattern with another
  Member. In step 2, nothing asks for a git repository for them.
- When a private Project uses one that is versioned, it gets the warning of spec 0009 about a new major Version.

A private Project in the folder of another one is an exception to spec 0008: its files count for the closest
enclosing Project that isn't private. Those of a versioned Project inside a private one still count only for that
versioned one. This also holds for plain `notch version`. Whether a nested Project is private follows from its
Project file on disk, as it is now, for the whole history. One that can't be read or parsed isn't private.

`notch project` and `notch workspace` print `private` where they print a Version:

```
  api        1.4.0    apps/api
  contracts  private  libs/contracts
```

### C++ interface

- **`project.h`**: a `Project` can tell whether it is private. Code that needs a SemVer Version asks that first;
  the functions of `versioning.h` never get `private`.
- **`project_rules.h`**: the rule for a SemVer Version stays as it is. `private` is a separate value.
- **`workspace.h`**: `loadWorkspace` guarantees that no `bundles` or `uses` names a private Project.
- **`target_selection.h`**: selecting Projects to version leaves out private ones, or gives a problem for one that
  was named.
- **`version_command.h`**: `runVersion` and `runWorkspaceVersion` never get a private Project to version.

## Decisions

- **Changes in a private Project outside a Project's folder don't affect its Version.** Counting its commits for the Projects
  that bundle it was considered. Through a chain of private Projects, a Changelog would then hold commits from far
  away, and one commit would be in several Changelogs. The cost is that a fix made only in `contracts` doesn't
  release `api`, unless `contracts` is in its folder.
- **A nested private Project counts for the outer one.** At first it didn't, as for every nested Project. But
  its files have no Version of their own, so their changes were in no Release at all. Counting them keeps each
  commit in the folder where it was made, without the chains above.
- **So `bundles` can't name a private Project.** Its only purpose is raising the bundler, and an entry that does
  nothing would suggest that it does. The error also shows up when a bundled Project is made private.
- **`version = "private"`, not a missing key or a separate one.** A forgotten Version stays an error, and there
  is no Project with both a Version and a mark that it is private.
- **`uses` can't name a private Project either**, since it only warns about a new major Version. The other way round
  works: `e2e` can declare `uses.api = "1"` and gets the warning when `api` is versioned.
- **Versioning a private Project directly is an error**, not "nothing to release", so that a mistake in a CI
  script shows.
- **Assumption:** a wrong name on the command line exits 2 and a wrong current Project exits 3, as unknown
  names and problems with the Project file do now.
- **Assumption:** existing Version tags and the `CHANGELOG.md` of a Project that becomes private stay. notch
  ignores them.
- **Known limitation:** an older notch reports `private` as an invalid Version.

Readings made while planning, where the text above leaves room:

- **A name in both `uses` and the forbidden `bundles`** still gets the problem of spec 0009, at the entry in `uses`,
  next to the one about `bundles`. Only problems inside `bundles` itself are replaced.
- **Naming a private Project needs a valid Workspace.** notch can only tell that `contracts` is private once the
  Workspace is loaded, so a missing or broken one is reported instead, with exit 3, as for every name.
- **The warning about a new major Version** appears when spec 0009 has notch read the Workspace: with `--all`, with
  names, and in plain `notch version` when the current Project itself has `bundles` or `uses`. That `e2e` uses `api` doesn't make
  plain `notch version` in `api` look for a Workspace.

Added after the review:

- **`notch --help` says that `--all` leaves private Projects out.** It versions "every project that isn't private, of the
  workspace", since the old text, "every project", was no longer true.

## Acceptance criteria

Project file:

- [x] `version = "private"` loads. `""`, `"Private"`, `"private "` and `"1.2"` give the invalid version message. A
      missing `version` is still an error.
- [x] Each problem in the two tables gives its message at its position and exit 3, and several are all reported.
- [x] `contracts = "private"` in `bundles` gives the invalid version message of spec 0009.
- [x] A private Project with `uses`, `inputs` and Targets loads. `notch run` runs its Targets, also as a Dependency of
      another Project and with `--all`, and another Project can include its Shared Inputs.
- [x] `notch project` and `notch workspace` print `private` as above, with aligned columns.

Versioning:

- [x] `notch version` in a private Project, and `notch version contracts`, give their message and exit 3 and 2, also
      with `--json`, `--dry-run` and `--release`, with an empty stdout.
- [x] `notch version` in a private Project gives its message outside a git repository and below a broken Workspace
      file too.
- [x] `notch version api contracts` versions neither. With an unknown name as well, both are reported.
- [x] `notch version --all` with two private Projects and one versioned one with the default Tag pattern, in one
      repository, versions that one and says nothing about the others. No file of a private Project changes.
- [x] `notch version --all` works when a private Member is in no git repository.
- [x] A `feat` that only changes private `contracts` outside the folder of `api` gives no Project a Bump, and
      `--all` exits 4. A `feat` that changes both raises `api`.
- [x] A `feat` that only changes private `contracts` in the folder of `api` raises `api`, with `--all` and with plain
      `notch version`. One in a versioned Project inside `contracts` doesn't, nor one in a private Project inside
      that versioned one.
- [x] A nested Project file that doesn't parse isn't private, so its folder doesn't count.
- [x] `--all` with only private Members gives its message and exits 4, and `{"projects":[]}` with `--json`.
- [x] `e2e`, private, with `uses.api = "1"`, gives the warning of spec 0009 when `api` goes to 2.0.0.

Existing behaviour and documentation:

- [x] Without `private` in any Project file, every acceptance criterion of specs 0008, 0009 and 0010 still holds,
      apart from the longer message for an invalid `project.version`.
- [x] The README explains private Projects, and which Projects their changes count for.
