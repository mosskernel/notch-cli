# 0009. Relationships between Projects

- **Status:** Implemented
- **Date:** 2026-12-27

Builds on [spec 0008](0008-version-several-projects.md), which defines Workspace
runs and their steps.

## Problem

`notch version` looks only at each Project's own commits. That is wrong for two
kinds of Projects that rely on another one:

- `api` ships the code of `types`. When `types` changes, `api` ships something
  else under the same Version.
- `web` sends requests to `api`. A minor or patch Version of `api` keeps `web`
  working, but a major one may break it, and nobody is told.

`depends_on` can't express this. It links Targets, and says what runs first.

Done means that a Project declares which Projects it bundles and which it only
uses. A new Version of a bundled Project then raises the bundler at least as
much, also through a chain. A new major Version of a used Project gives a warning
until the user confirms it.

## Behaviour

In `api/notch.toml`:

```toml
[project]
name = "api"
version = "1.4.0"
tag = "api@{version}"

[project.bundles]
types = "1.2.0"      # the Version of types that api last shipped
```

In `web/notch.toml`:

```toml
[project.uses]
api = "1"            # the major Version of api that web works with
```

**Bundles.** `types` gets a `feat`; `api` and `web` have no commits:

```
$ notch version --all
notch: api: bundles types 1.2.0 -> 1.3.0
notch: web: no releasable commits since web@2.0.0
types: 1.2.0 -> 1.3.0
api: 1.4.0 -> 1.5.0
```

notch also writes `types = "1.3.0"` in `api`'s Project file. Because that Version is
recorded, `api` also catches up when `types` was released earlier, on its own or
from another repository.

**Uses.** When `api` goes to 2.0.0, `web` keeps its Version, and this is printed on
each run that versions either of them, until the user writes `api = "2"`:

```
notch: warning: web uses api 1, but api is at 2.0.0; once web works with it, set api = "2" in its [project.uses]
```

**Named Projects.** `notch version types` versions only `types`, and says what it
leaves behind:

```
notch: api still bundles types 1.2.0; run: notch version api
types: 1.2.0 -> 1.3.0
```

**One Project.** Plain `notch version` in a Project that declares a relationship
reads the Workspace, so it gives the same Version as a Workspace run that names
the Project. Any other Project still never reads it.

## Out of scope

- Changing what `notch run` does. A bundler that needs `types` built first still
  says so in `depends_on`.
- Raising the Version of a Project that uses another one.
- Version ranges, such as "at least 2.3", and refusing to release because a used
  Project's major Version is not confirmed.
- Versioning related Projects that were not named.
- Relationships with anything that is not a Member, and finding relationships in
  `package.json`, `CMakeLists.txt` and the like.
- Updating the Version of `types` in other files of `api`.

## Contract

### File format: `notch.toml`

| Key                      | Type   | Required | Rule |
|--------------------------|--------|----------|------|
| `project.bundles`        | table  | no       | may be empty |
| `project.bundles.<name>` | string | no       | `<name>` is another Project; the value is a SemVer Version, the one this Project last shipped |
| `project.uses`           | table  | no       | may be empty |
| `project.uses.<name>`    | string | no       | `<name>` is another Project; the value is a major Version: digits without a leading zero, or `0` |

The user writes each entry once. notch updates the Versions in `bundles`, and
never changes `uses`. Inline tables and dotted keys work too.

All problems exit 3. Found when loading a Project, at the key or the value:

| Problem | Message |
|---------|---------|
| not a table | `bundles must be a table`, `uses must be a table` |
| value not a string | `<name> must be a string` |
| name not a valid Project name | `invalid project name '<name>': ...`, as for `project.name` |
| the Project itself | `project '<name>' cannot bundle itself`, `project '<name>' cannot use itself` |
| a name in both tables, at the one in `uses` | `project '<name>' is in both bundles and uses` |
| invalid Version | `invalid version '<value>': expected a SemVer version such as 1.2.0` |
| invalid major Version | `invalid major version '<value>': expected a number such as 2` |

Found when loading the Workspace, in the stages of spec 0007:

| Stage | Problem | Message | Position |
|-------|---------|---------|----------|
| 4 | no Member has the name | `bundles names unknown project '<name>'`, `uses names unknown project '<name>'` | the key |
| 5 | Projects that bundle each other | `bundle cycle: api -> types -> api` | the key in the first Project that leads to the second |

A bundle cycle is reported once and starts with its alphabetically first Project.
Projects may use each other.

### The Version of a bundler

The **current Version** of a Project in a run is its new Version when the run gives
it one, and the Version in its Project file otherwise.

A bundled Project asks for a level by comparing its recorded Version with its
current one:

| Recorded -> current | Level |
|---------------------|-------|
| the major number is higher | major |
| same major, the minor number is higher | minor |
| same major and minor, the patch number is higher | patch |
| same numbers, only the prerelease is later | patch |
| equal by SemVer precedence | none |
| current is lower | none, with a warning |

The bundler's Bump is the highest level asked for by its own commits and its
bundled Projects. Its next Version follows from that Bump as in spec 0003. Bundled
Projects are worked out before their bundlers, so a Bump travels through a chain.

When a Project gets a new Version, every recorded Version that is lower than
the current one is updated with it, in the same write.

### Changelog

The section ends with a group for the recorded Versions that change, by name:

```markdown
### Bundled projects

- types 1.2.0 -> 1.3.0
```

It is the only group when the bundler has no commits of its own.

### Command line

No new options or exit codes. A Project with only a raised bundle counts as having
something to release, so exit 4 now means that no commit and no bundled Project
asks for a Bump.

**Step 4 of a Workspace run** (Bumps) now also prints, on stderr. The lines of each
Project come together, in Member order, then the notices and warnings that
concern two Projects:

| When | Message |
|------|---------|
| a recorded Version is raised | `notch: <project>: bundles <name> <old> -> <new>` |
| a recorded Version is ahead | `notch: <project>: warning: records <name> <recorded>, but <name> is at <version>` |
| a chosen Project bundles, directly or through a chain, one that wasn't chosen and has something to release | `notch: <name> is bundled by <project> and has something to release; run: notch version <name>` |
| a Project that wasn't chosen bundles a chosen one, and its recorded Version is lower than the current one | `notch: <project> still bundles <name> <recorded>; run: notch version <project>` |
| a Project uses one whose current major Version differs from the declared one, and either was chosen | `notch: warning: <project> uses <name> <declared>, but <name> is at <version>; once <project> works with it, set <name> = "<major>" in its [project.uses]` |

They are printed in every run that reaches step 4, also with `--dry-run` and when
there is nothing to release. They never change the exit code.

**Step 8** (Release) takes repositories in a new order: one that holds a bundled
Project comes before one that holds its bundler. Only Projects that get a new Version in the
run count. Otherwise, and when two repositories bundle from each other, the order stays
that of their first chosen Member.

**Plain `notch version`** in a Project with an entry in `bundles` or `uses` searches
for the Workspace from the Project root, before it runs git:

- Found: the Version, notices and warnings are those of a Workspace run that names
  only this Project. Other output keeps its form for one Project, without `<project>: `.
  An invalid Workspace, or one that this Project is not a Member of, gives the
  messages of spec 0007 and exit 3.
- Not found: this warning, and then only the Project's own commits count. Recorded
  Versions stay as they are.
  `notch: warning: no notch-workspace.toml found in <root> or its parents; not checking bundled and used projects`

**`notch project`** prints `bundles: types 1.2.0` and `uses: api 1, auth 3` after
`description:`, sorted by name, each only when it has entries.

**`notch workspace`** adds them after the folder, on the Project's line:

```
  api    1.4.0  api  (bundles types 1.2.0)
  web    2.0.0  web  (uses api 1)
  admin  0.3.0  admin  (bundles types 1.2.0; uses api 1, auth 3)
```

### C++ interface

- **`project.h`**: `Project` gains `bundles` and `uses`, sorted by name. An entry holds
  the other Project's name, the recorded Version or the declared major Version, and
  its line and column. `withVersion` also takes the recorded Versions to change, and
  still keeps every other byte.
- **`versioning.h`**, all pure: a new function gives the Bump between two Versions.
  `changelogSection` also takes the bundled Projects that changed: name, old and new
  Version.
- **`version_steps.h`**: `PendingVersion` also holds the recorded Versions to write.
  Working out a Version takes the levels that bundled Projects ask for.
- **`version_command.h`**: `runVersion` also takes the Workspace, or none.
- **`dependency_graph.h`**: also finds bundle cycles.

## Decisions

- **`bundles` and `uses`**, not hard and soft dependencies. A Dependency is already
  one Target running before another.
- **The bundled Version is recorded in the bundler's Project file**
  ([ADR 0005](../adr/0005-record-bundled-versions-in-the-project-file.md)).
- **A new major Version of a used Project warns, and doesn't refuse or bump.** `api`
  must be releasable before `web` is ready, and a Bump of `web` would claim a change
  that nobody made. The declared major Version keeps the warning alive until then.
- **Only the chosen Projects are versioned.** Pulling in `api` would also release its
  own unreleased commits. The recorded Version makes leaving it safe.
- **Plain `notch version` reads the Workspace only for Projects that declare a
  relationship**, so both commands agree. Without a Workspace file it warns
  instead of refusing, so a lone clone still works.
- **The Changelog names the bundled Versions** and leaves the details to the bundled
  Project's own Changelog.
- **Assumption:** levels come from comparing Versions, not from commits, so the
  result is the same whether `types` was released before or in this run. For
  1.0.0-rc.1 -> 1.0.0 that is patch.
- **Assumption:** a recorded Version that is ahead isn't lowered. It is left over from
  an undone Release or written by hand, and only the user knows which.
- **Assumption:** unknown names are errors for the whole Workspace, as in `depends_on`.
  A typo would otherwise hide a Bump.
- **Assumption:** `web` isn't warned by a plain `notch version` in `api`, because `api`
  itself declares nothing. The next run that versions `web`, or a Workspace run that
  includes `api`, does warn.
- **Assumption:** a chain of `uses` means nothing, nor does using a Project that
  bundles another.
- **Known limitation:** when git can't read an unchosen bundled Project's history, notch
  can't tell whether it has something to release, and leaves that notice out.
- **Known limitation:** an older notch reports the two new tables as unknown keys.
- **Reading, one entry with several problems:** a name and its value are checked
  separately, so both can be reported. For the name only the first of these is: invalid,
  the Project itself, in both tables.
- **Reading, stages 4 and 5:** the new problems are sorted in with those of `depends_on`, by
  Member order, then position.
- **Reading, the lines of one Project in step 4** come in this order: the missing tag warning,
  skipped commits, then a line for each recorded Version that is raised or ahead, by name.
  `no releasable commits` comes last, and only when no bundled Project asks for a Bump either.
- **Reading, the notices** come in the order of the table: something to release, still bundles,
  then uses. Each kind goes by the Member order of `<project>`, then by `<name>`, with one line
  for each pair.
- **Reading, "has something to release":** the Project's own commits or its recorded Versions ask
  for a Bump, given the current Versions in this run. If `types` has a `feat` waiting and `sdk`
  bundles it through `api`, `notch version sdk` therefore names `types` but not `api`.
- **Reading, a git failure in step 4** for a chosen Project ends the run with exit 5 after the
  lines of every Project, without notices. Its bundlers are compared with the Version in its
  Project file.
- **Reading, a shared Tag pattern** is still checked only by Workspace runs with `--all` or
  names, also when plain `notch version` reads the Workspace.
- **Reading, a recorded Version that is gone** from the Project file when notch writes it is
  handled like a Version that is gone, exit 3:
  `cannot set the version: the Project file has no project.bundles.<name> string`.
  When several are gone, only the first by name is reported, after any problem with the
  Version itself.
- **Reading, a table that isn't one** (`bundles must be a table`, `uses must be a table`) is
  reported at the value.
- **Only Projects that get a new Version order the repositories.** A relationship of any other
  Project could make two repositories seem to bundle from each other, and `api` could then
  be released before `types`.
- **Reading, the order of repositories** also follows a chain of the repositories to release. The
  `would` lines of a dry run have the same order. Repositories in a longer loop count as
  bundling from each other.

## Acceptance criteria

Project file:

- [x] Both tables load as regular tables, inline tables and dotted keys. Empty and
      absent tables change nothing.
- [x] Each problem in the first table above gives its message at its position and exit 3,
      and several are all reported. For `uses`, `"0"` and `"12"` are valid, and `""`,
      `"01"`, `"1.2"`, `"^1"` and `"-1"` are not.
- [x] An unknown name in either table, and bundle cycles of two and three Projects, give
      their message and exit 3. Two Projects that use each other are valid.
- [x] `notch project` and `notch workspace` print the relationships as above, and print
      exactly what they did before for Projects without any.

Bundles:

- [x] With `api` bundling `types` and having no commits, a `fix`, a `feat` and a breaking
      change in `types` give `api` a patch, minor and major Bump under `--all`.
- [x] With a `feat` in `api` and a `fix` in `types`, `api` gets a minor Bump. With a `fix` in
      `api` and a `feat` in `types`, also a minor one.
- [x] A `docs` commit in `types` gives neither a Bump.
- [x] When `sdk` bundles `api` and `api` bundles `types`, a `feat` in `types` gives all three a
      minor Bump, whatever their Member order. Output stays in Member order.
- [x] After `types` was released alone twice, 1.2.0 -> 1.2.1 -> 1.3.0, `notch version --all`
      gives `api` one minor Bump and records 1.3.0. This also holds when `types` has its
      own repository.
- [x] Each row of the level table gives its level.
- [x] Only the values of the Version and of the raised recorded Versions change in the
      Project file. Comments, spacing and line endings stay.
- [x] `api`'s Changelog section ends with the `Bundled projects` group, and holds only that
      group when `api` has no commits.
- [x] Running `notch version --all --release` again exits 4.
- [x] A recorded Version that is ahead gives its warning, no Bump, and stays, also when
      `api` gets a new Version from its own commits.
- [x] `--dry-run` prints the same lines and changes no file.

Uses:

- [x] A minor or patch Version of `api` gives `web` no Bump and no warning.
- [x] A new major Version of `api` gives the warning and leaves `web`'s files alone. It comes
      back on later runs that choose `api` or `web`, also when they exit 4, and stops once
      `web` declares the new major Version.
- [x] A declared major Version above the current one gives the warning too.
- [x] A run that chooses neither `api` nor `web` gives no warning.

Chosen Projects:

- [x] `notch version types` leaves `api`'s files alone and prints the "still bundles" notice.
      `notch version types api` versions both, without the notice.
- [x] `notch version api`, with a `feat` waiting in `types`, leaves `types` alone, doesn't
      raise `api` for it, and prints the "has something to release" notice. The same
      notice appears for `notch version sdk` in the chain above.

One Project:

- [x] After `types` was released, `notch version` in `api` gives the same Version, files and
      Changelog as `notch version api`, and stdout is `1.4.0 -> 1.5.0`.
- [x] Without a Workspace file it prints the warning, counts only `api`'s own commits and
      keeps the recorded Version. Without such commits it exits 4.
- [x] With an invalid Workspace, or one that `api` is no Member of, it exits 3 and writes
      nothing.
- [x] In a Project without relationships, `notch version` works below an invalid Workspace
      file, and its output doesn't change.

Releases:

- [x] With `types` and `api` in one repository, `notch version --all --release` makes one
      commit with their four files and two tags.
- [x] With `api` before `types` in Member order and each in its own repository, `types` is
      released first. When that fails, `api`'s repository is untouched.
- [x] When `api`'s Release fails after that of `types`, running again releases `api` with the
      Version it would have had.
- [x] Two repositories that bundle from each other are released in the order of their
      first chosen Member.
