# 0008. Version several Projects

- **Status:** Implemented
- **Date:** 2026-12-26

Builds on [spec 0007](0007-workspaces.md), which defines the Workspace, its
Members and how the Workspace file is found.

## Problem

Every Version tag is `v<Version>`. When several Projects share a git repository,
their tags collide: `app` and `core` both want `v1.2.0`. notch then counts
commits from the wrong place, or refuses the Release because the tag exists. A
Project at the repository root also counts the commits of the Projects in its
subfolders.

In any Workspace, with one repository or many, a developer has to run
`notch version` once per Project and find out themselves which ones changed.

Done means that each Project keeps its own Version, Changelog and Version tags,
and that one command versions or releases every Project that has something to
release.

## Behaviour

**Tags.** A Project can set its **Tag pattern** in `notch.toml`. Without one it
is `v{version}`, as today:

```toml
[project]
name = "core"
version = "1.2.0"
tag = "core@{version}"
```

Its Version tags are now `core@1.2.0`, `core@1.3.0` and so on, whether it is
versioned alone or with others.

**Several Projects.** `notch version --all` versions every Member of the
Workspace, and `notch version core net` only those two. Plain `notch version`
stays the current Project's and never reads the Workspace.

```
$ notch version --all --release
notch: net: no releasable commits since net@0.4.0
app: 1.4.0 -> 1.4.1
core: 1.2.0 -> 1.3.0
committed 3f2a91c chore(release): 2 projects
tagged app@1.4.1
tagged core@1.3.0
```

A Project without anything to release is left alone. Each Version follows only
the Project's own commits: a new Version of `core` gives `app` none, even when
a Target of `app` depends on one of `core`.

Projects that share a repository are released in one commit, which carries a
Version tag for each. Separate repositories are released one after the other.
Everything that can be checked is checked before the first write. If a
repository still fails, its files are restored, the Releases already made stay,
and notch stops and lists both. Running the command again does the rest.

**Nested Projects.** A commit no longer counts for a Project when it changes
only files of Projects in its subfolders. This also holds for plain
`notch version`.

**Switching to a Tag pattern.** When `core@1.2.0` doesn't exist but `v1.2.0`
does, notch warns, gives the command that creates the missing tag, and carries
on as for a first release.

## Out of scope

- Raising a Project's Version because a Project it depends on got a new one.
- One Version or one Changelog shared by several Projects.
- A Tag pattern for the whole Workspace, or placeholders other than `{version}`.
- Undoing finished Releases in other repositories after a failure, and
  continuing past a failure.
- Pushing, publishing, and changes to notch's own release workflow. notch's
  repository holds one Project and keeps its `v<Version>` tags.
- Configuring the release commit's message.

## Contract

### File format: `notch.toml`

| Key           | Type   | Required | Rule |
|---------------|--------|----------|------|
| `project.tag` | string | no       | the Tag pattern: holds `{version}` exactly once; the rest is ASCII letters, digits and `. _ - / @ +`; with a Version filled in, it is a name git accepts for a tag, and doesn't start with `-` |

A pattern that breaks the rule gives, at the value and with exit 3:
`invalid tag '<value>': expected a git tag name with {version} in it, such as core@{version}`.
A value that isn't a string gives `tag must be a string`.

`notch project` prints `tag: <pattern>` after `version:` when the key is set.

### Command line

```
  version [--all] [--dry-run] [--release] [<project>...]
                      bump the Version from Conventional Commits;
                      <project>... or --all versions those projects, or
                      every project, of the workspace;
                      --release also commits and tags
```

Options and names may come in any order. A run with `--all` or with names is a
**Workspace run**. It finds and loads the Workspace as in spec 0007, with the
same messages and exit 3, and needs no current Project. It handles Projects in
Member order, and a name given twice counts once.

| Problem | Message | Exit |
|---------|---------|------|
| unknown or repeated option | `notch: version takes only --all, --dry-run and --release as options, got '<arg>'`, then usage | 2 |
| not a valid Project name, such as `2.0.0` | `notch: version takes only project names, got '<arg>'`, then usage | 2 |
| `--all` with names | `notch: version takes --all or project names, not both`, then usage | 2 |
| a name no Member has, each once | `notch: unknown project '<name>'` | 2 |

### Which commits count

As in spec 0003, now without the paths under each **nested Project**: a
subfolder of the Project root in which git tracks a `notch.toml`. A commit that
changes files in both counts for both. [Spec 0017](0017-private-projects.md) makes
an exception for private nested Projects, whose files do count.

### One Project: `notch version`

As in specs 0003 and 0004, with the Tag pattern's tag wherever they say
`v<Version>`, including the messages and the release commit
(`chore(release): core@1.3.0`). With the default pattern nothing changes.

New is a warning on stderr when the Tag pattern isn't `v{version}`, its tag for
the current Version names no commit, and `v<Version>` does:

```
notch: warning: no tag core@1.2.0, but v1.2.0 exists; counting every commit
notch: if v1.2.0 is this project's tag, create the missing one first: git tag core@1.2.0 "v1.2.0^{commit}"
```

`--dry-run` prints it too. The exit code doesn't change.

### Workspace runs

A problem or notice about one Project reads `notch: <project>: <message>`, with
the message as for one Project. One about a repository names its top folder.
Two Projects share a repository when they have the same work tree.

The steps, in order. Steps 1 to 5 write nothing, and each reports every problem
it finds before notch stops:

1. **Tag patterns.** No two Members in the repository of a chosen Project may
   have the same Tag pattern:
   `notch: projects 'app' and 'core' share the tag pattern 'v{version}' in one repository; set tag in notch.toml`, exit 3.
2. **git.** Each chosen Project is in a repository with commits. If not, exit 5.
3. **Release checks**, with `--release`, once for each repository of a chosen
   Project: `notch: cannot release in <top folder>: <reason>`, with the first
   reason of spec 0004 that applies, exit 7.
4. **Bumps.** A Project without a releasable commit gets
   `notch: <project>: no releasable commits since <tag>` (or `since the first
   commit`) and is left out. If none is left, exit 4.
5. **New tags**, with `--release`: when one exists,
   `notch: <project>: cannot release: tag <tag> already exists`, exit 7.
6. **Report.** `<project>: <old> -> <new>` on stdout for each Project. With
   `--dry-run`, a blank line and its Changelog section follow each line. With
   `--release` too, `would commit <subject>` and its `would tag <tag>` lines
   end the output for each repository. A dry run stops here with exit 0.
7. **Write.** Without `--release`, all Changelogs and Project files are written.
   When a write fails, `notch: cannot write <path>: <reason>` is printed, every
   file written in this run is restored, and notch exits 6.
8. **Release**, with `--release`, one repository at a time, in the order of
   their first chosen Member: write its files, commit exactly those, then
   create an annotated tag for each Project, with the tag as its message.

The release commit's message is `chore(release): <tag>` for one Project. For
more it is `chore(release): <n> projects`, a blank line, and `- <tag>` for each.
On success notch prints `committed <hash7> <subject>` and a `tagged <tag>` line
for each tag.

**When step 8 fails**, git's own output and the error come first, as in spec 0004:

- A failed write or commit restores that repository's files and index entries.
  Exit 6 or 5.
- A failed tag leaves the commit and the tags made so far. For it and each tag
  still to be made in that repository, notch prints `notch: <tag> is committed
  but not tagged; finish with: git -C "<top folder>" tag -a <tag> -m <tag> <full hash>`.
  Exit 5.

Later repositories are not touched. Then, when more than one repository was to
be released, stderr gets `notch: released: <tag>, <tag>` for the finished tags
and `notch: not released: <project>, <project>` for the Projects without a
release commit. An empty line of the two is left out.

A file or index entry that can't be restored is reported as in spec 0004, and
the exit code stays that of the first failure. No new exit codes.

### C++ interface

- **`project.h`**: `Project` gains `tag_pattern`, which holds `v{version}` when the
  key is absent.
- **`versioning.h`**: `versionTag` takes the Tag pattern and the Version.
  `releaseCommitMessage` takes the list of tags. Both stay pure.
- **`git.h`**: `commitsSince` also takes the folders to leave out. New are a
  function for the nested Project folders git tracks below a Project root, and one
  for a folder's work tree top.
- **`version_command.h`**: `runVersion` stays the entry for one Project. A new
  entry takes the `Workspace`, the chosen Projects, `VersionOptions`, the date and
  the `FileWriter`. Both share the steps for working out, writing and restoring.

## Decisions

- **The Tag pattern is the Project's own.** Plain `notch version`, a Workspace run
  and CI without the Workspace file then always agree on the tags. Deriving it
  from the Workspace would change `app`'s tags the day `core` joins its repository.
- **`v{version}` stays the default**, so existing Projects keep their tags.
- **Own commits only.** `depends_on` says what runs first, not what a Project ships.
- **One commit per repository.** Its Projects are released together or not at
  all, and the history stays short.
- **Warn about a missing tag, don't refuse or fall back.** In a shared repository
  `v1.2.0` may be another Project's, so neither using it nor blocking a real
  first release is right.
- **Nested Projects are left out**, which narrows spec 0003's rule. They are found
  through git, not the Workspace, so every kind of run gives the same Version.
  Only tracked files count, so installed packages don't.
- **Known limitation:** a tracked test fixture with a `notch.toml` counts as a
  nested Project too.
- **Finished Releases stay** when a later repository fails. Undoing them would
  rewrite history that a hook may already have shared.
- **Assumption:** leaving out nested Projects lands as `feat`, not as a breaking
  change, because spec 0003 put several Projects in one repository out of scope.
  A breaking change would take notch from 0.x to 1.0.0.
- **Assumption:** the release checks cover the repositories of all chosen
  Projects, also those that turn out to have nothing to release. In a shallow
  clone that answer can't be trusted. Naming Projects avoids an unready one.
- **Assumption:** without `--release`, a failed write in a Workspace run restores
  everything. A Version written without its tag would make the next run count
  every commit.
- **Assumption:** plain `notch version` can't see that another Project has the
  same Tag pattern. Only Workspace runs check it.
- **Reading, the `tag:` line:** it follows whether the key is in the file, so
  `tag = "v{version}"` is printed too. `Project` therefore also records that the key
  was set, next to `tag_pattern`.
- **Reading, a valid Tag pattern** is judged with the sample Version `1.2.0` filled in,
  by git's rules for tag names, without running git.
- **Reading, tracked:** git tracks a file that is in the index, so a `notch.toml` that is
  added but not committed already makes a nested Project. The folder is then left out for
  the whole history, also for commits from before it had one. A submodule's files are
  tracked by the submodule, so its folder isn't left out of the outer Project.
- **Reading, the warning** comes before the skipped commits. In a Workspace run both of its
  lines start with `notch: <project>: `, as do the lines for skipped commits.
- **Reading, usage errors:** arguments are checked left to right for unknown or repeated
  options and invalid names, then for `--all` with names. Unknown names are reported after
  the Workspace loads, in the order given.
- **Reading, a Workspace without Members:** `--all` prints
  `notch: the workspace has no projects` and exits 4.
- **Reading, a shared Tag pattern:** patterns are compared as text. Each later Member is
  reported with the first one that has its pattern, in Member order. A Member whose work
  tree git can't find is passed over in step 1; step 2 reports it if it was chosen.
  When git itself is missing, that comes before step 1, as `notch: git not found on PATH`.
- **Reading, several problems in one step:** the exit code is that of the first one
  printed. Step 2 is about Projects, so two in one empty repository are both reported. A
  git failure in steps 2, 4 or 5 names the Project, and one in steps 3 or 8 the
  repository's top folder: `notch: <top folder>: git commit failed: exit code 1`.
- **Reading, dry run with `--release`:** the `would commit` and `would tag` lines come
  after the last Project's section, repository by repository in the order of step 8.
  `<subject>` is the first line of the commit message.
- **Reading, reading before writing:** every file of the run is read, and its new content
  worked out, before the first write, also across repositories. A file that can't be
  read stops the run there, with `cannot write` and exit 6, and so does a Project file
  that lost its Version, with exit 3. With `--release` this counts as a failure of step 8,
  so the summary lines follow.
- **Reading, the summary lines:** a repository was to be released when it holds a Project
  that is left after step 4. A Project whose commit was made but whose tag was not is in
  neither line, because the finishing command names it.
  The "not released" line lists the Projects in the order their repositories would have
  been released.
- **Reading, a Project file that lost its Version** in a Workspace run is reported as
  `notch: <project>: <message>`, like any problem about one Project.
- **Known limitation:** two different Tag patterns in one repository can give the same new
  tag: `a{version}` at 11.0.0 and `a1{version}` at 1.0.0. Step 5 only looks for existing
  tags, so the second tag fails after the commit.
- **Known limitation:** when one chosen repository is a submodule of another, releasing it
  leaves the outer one with an uncommitted change. Running again then exits 7 until the
  submodule's new commit is committed there.
- **Known limitation:** the command in the missing tag warning doesn't name the repository.
  It must run in the Project's own.

## Acceptance criteria

Tag pattern:

- [x] Without `tag`, `notch version` and `notch version --release` behave and
      print exactly as before.
- [x] With `tag = "core@{version}"` at 1.2.0, only commits since `core@1.2.0`
      count, and `--release` commits `chore(release): core@1.3.0` and creates the
      annotated tag `core@1.3.0`.
- [x] `core/v{version}` and `{version}` are valid.
- [x] `""`, `core`, `{version}{version}`, `a b{version}`, `-{version}`, `/{version}`,
      `a..{version}`, `{version}/` and `{version}.lock` each give the invalid tag
      message at the value and exit 3. `tag = 1` gives `tag must be a string`.
- [x] `notch project` prints the `tag:` line only when the key is set.
- [x] With `v1.2.0` but no `core@1.2.0`, both warning lines appear, every commit
      counts, and the exit code is 0. After the printed command, the warning is
      gone and only commits since `v1.2.0` count.
- [x] With neither tag there is no warning.

Commits that count:

- [x] A `feat` that changes only `libs/core`, which holds a tracked `notch.toml`,
      gives the Project at the repository root no Bump.
- [x] A `feat` that changes `libs/core` and a file outside it counts for both.
- [x] An untracked `notch.toml` in a subfolder leaves nothing out.

Workspace runs:

- [x] `notch version --all` writes the Version and Changelog of each Member with a
      releasable commit, prints their lines in Member order, leaves other Members'
      files alone, and commits nothing.
- [x] `notch version net core` handles only those two, in Member order.
      `notch version core core` handles `core` once.
- [x] When `core` gets a new Version and `app`, which depends on it, has no
      commits, `app` keeps its Version.
- [x] With nothing to release anywhere, it prints a line for each Project, writes
      nothing and exits 4. With one Project to release it exits 0.
- [x] Both work in a Workspace root without a `notch.toml`.
- [x] `--dry-run`, with and without `--release`, prints the output of step 6 and
      changes no file, index, commit or tag.
- [x] When the last file can't be written, all files are as before and it exits 6.

Workspace releases:

- [x] Two Projects in one repository give one commit with exactly their four
      files, the message above, and two annotated tags on it.
- [x] One Project to release gives `chore(release): <tag>`.
- [x] Projects in two repositories give one commit in each, with only its own
      Projects' tags.
- [x] Running the same command again exits 4.
- [x] A dirty, shallow or detached second repository gives its message and exit 7,
      and nothing is written in either. Two unready repositories are both reported.
- [x] An existing new tag gives its message and exit 7, and nothing is written.
- [x] When a hook rejects the commit in the second of three repositories, the
      first keeps its Release, the second is restored, the third is untouched,
      both summary lines are printed, and it exits 5. Once the hook passes, running
      again releases the other two.
- [x] When creating the second of two tags fails, the commit and first tag stay,
      the finishing command is printed, running it completes the Release, and
      notch exits 5.

Errors:

- [x] Two Members with one Tag pattern in one repository give the message and
      exit 3, also when only one was named. In separate repositories they are fine.
- [x] A chosen Project outside any repository gives
      `notch: <project>: <root> is not in a git repository` and exits 5, with
      nothing written.
- [x] `--all core`, `--all --all`, `--foo` and `2.0.0` are usage errors with exit 2,
      and `nope` gives `unknown project` with exit 2.
- [x] Without a Workspace file, `--all` and names exit 3, and plain `notch version`
      still works.
- [x] `notch --help` shows the new `version` lines.
