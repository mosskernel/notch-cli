# Glossary

## Bump

The step from the current Version to the next one, at one of three levels:
major, minor or patch. Each Conventional Commit since the Version tag asks for a
level: a breaking change asks for major, `feat` for minor, and `fix` or `perf`
for patch. A bundled Project with a new Version asks its bundler for a level too. The
Bump is the highest level asked for. When nothing asks for one, there is nothing to
release.

- **Avoid:** increment, release type
- **In code:** `Bump`, `bumpFor`, `nextVersion` in `src/notch/versioning.h`
- **See also:** [Bundle](#bundle), [Conventional Commit](#conventional-commit), [Version](#version)

## Bundle

A relationship between two Projects: one, the bundler, ships the other's code as
part of itself. A new Version of the bundled Project raises the bundler at least
as much. The bundler's Project file records the Version it last shipped.
A [Private Project](#private-project) can't be part of one.

- **Avoid:** hard dependency, include, embed
- **In code:** the `[project.bundles]` table of `notch.toml`; `Relationship`, `Project::bundles` in
  `src/notch/project.h`; `BundledVersion`, `bumpBetween` in `src/notch/versioning.h`
- **See also:** [Bump](#bump), [Dependency](#dependency), [Use](#use)

## Changelog

The `CHANGELOG.md` file at the Project root. It has one section per Version,
newest first, listing the Conventional Commits that went into it.

- **Avoid:** release notes, history
- **In code:** `changelogSection`, `insertChangelogSection` in `src/notch/versioning.h`
- **See also:** [Conventional Commit](#conventional-commit)

## Conventional Commit

A commit whose message follows Conventional Commits 1.0.0: a header
`<type>[(<scope>)][!]: <subject>`, then optional body and footers. A `!` or a
`BREAKING CHANGE:` footer marks a breaking change. Commits whose message
doesn't follow it are skipped when versioning.

- **Avoid:** semantic commit, CC
- **In code:** `ConventionalCommit`, `parseConventionalCommit` in `src/notch/versioning.h`
- **See also:** [Bump](#bump), [Changelog](#changelog)

## Dependency

A Target that must finish, or for a [Service](#service) be ready, before another Target starts. A Target lists its Dependencies in
`depends_on`, by name, or by qualified name when they are in another Project of
the Workspace.

- **Avoid:** prerequisite, requirement, an entry of `parallel` (see [Parallel Target](#parallel-target)), a relationship between Projects (that is a [Bundle](#bundle) or a [Use](#use))
- **In code:** `TargetReference`, `Target::depends_on` in `src/notch/project.h`
- **See also:** [Qualified name](#qualified-name), [Target](#target)

## Discovery

How notch finds the Project file when none is named. It searches the folder
notch was started in, then each parent folder. The search stops at the first
folder that holds a `notch.toml`, or at a git repository's root (a folder that
holds `.git`), or at the filesystem root.

- **Avoid:** lookup, resolution
- **In code:** `findProjectFile` in `src/notch/project.h`
- **See also:** [Project file](#project-file), [Project root](#project-root)

## Fingerprint

A short value that stands for everything a Target declared: its Inputs, its Steps and their
settings, and the Fingerprints of its Dependencies. notch stores the one of a Target's last
success. A Target without Inputs, or with a Dependency that has no Fingerprint, has none.

- **Avoid:** hash, checksum, cache key
- **In code:** `Fingerprint`, `fingerprintOf`, `storeFingerprint` in `src/notch/fingerprint.h`; stored in `.notch/` in the
  Project root
- **See also:** [Input](#input), [Up to date](#up-to-date)

## Input

A file that a Target reads and that can change its result. A Target declares its Inputs
with paths and patterns in `inputs`, and can include [Shared Inputs](#shared-inputs) there.

- **Avoid:** source, a Dependency (that is a Target), what a Step reads from the terminal (stdin)
- **In code:** `Target::inputs` in `src/notch/project.h`; `InputFile`, `findInputFiles` in `src/notch/input_files.h`
- **See also:** [Fingerprint](#fingerprint), [Output](#output), [Shared Inputs](#shared-inputs)

## Job

One of the places in a run with `-j` where a Target can run. `-j 4` gives four. A run
that needs a [Service](#service) has one when `-j` isn't given. A Target, or a whole
Parallel Target, takes a free Job when it starts and gives it back when it ends. A Service
that the run needs gives it back once it is ready.

- **Avoid:** worker, slot, thread, a Target itself (a Target runs in a Job)
- **In code:** `RunOptions::jobs` in `src/notch/runner.h`, `ParallelOptions::jobs` in
  `src/notch/parallel_run.h`. The "job" in `src/notch/process_group_windows.cc` is a Windows job
  object, not this
- **See also:** [Parallel Target](#parallel-target), [Run order](#run-order), [Target](#target)

## Main Project

The Project that a repository is mainly about, such as the product among its plugins. Its
newest GitHub release is meant to be the repository's latest. A repository has at most one,
and only when a Project file says so.

- **Avoid:** primary project, root project (the one in the Workspace root need not be it), latest
- **In code:** the `main` key of `notch.toml`; `Project::is_main` in `src/notch/project.h`
- **See also:** [Project](#project), [Release](#release)

## Member

A Project that belongs to a Workspace, because the Workspace file lists its folder
or a pattern that matches it. Member order is the order the file gives them.

- **Avoid:** package, subproject, child
- **In code:** `Workspace::projects` in `src/notch/workspace.h`, `memberFolders` in `src/notch/workspace_members.h`
- **See also:** [Project](#project), [Workspace](#workspace)

## Output

A file or folder that a Target makes, declared in `outputs`. In lower case, output is the
text that a Step prints.

- **Avoid:** artifact, result
- **In code:** `Target::outputs` in `src/notch/project.h`
- **See also:** [Input](#input), [Up to date](#up-to-date)

## Parallel Target

A Target that starts other Targets together, such as a backend and a frontend. It
lists them in `parallel` and has no Steps of its own. The Targets it lists are not
its Dependencies: they don't have to finish before it starts. One of them may depend on
another only when that is a Service. With `-j`, other Targets
can run at the same time too, but only a Parallel Target runs several in one Job.

- **Avoid:** group, composite target, concurrent target
- **In code:** the `parallel` key of `notch.toml`; `Target::parallel` in `src/notch/project.h`; `runParallel` in
  `src/notch/parallel_run.h`, which also runs every Target of a run with `-j`; `ProcessGroup` in
  `src/notch/process.h`
- **See also:** [Dependency](#dependency), [Job](#job), [Run order](#run-order), [Target](#target)

## Private Project

A Project that is never released, such as an internal package that others ship, or
end-to-end tests. It has no Version, Version tags or Changelog. Its changes count
for the closest Project with a Version whose folder it is in, and for no other Project.

- **Avoid:** internal project, unversioned project, unreleased (a Project with a Version that has no Release yet)
- **In code:** `version = "private"` in `notch.toml`; `Project::isPrivate` in `src/notch/project.h`
- **See also:** [Bundle](#bundle), [Project](#project), [Version](#version)

## Project

A codebase that notch manages. It has a name, a Version unless it is a
[Private Project](#private-project), and a set of Targets, all declared in its Project file.

- **Avoid:** workspace (a [Workspace](#workspace) is a group of Projects), repo (a git
  repository can hold a Project but is not one)
- **In code:** `Project` in `src/notch/project.h`
- **See also:** [Project file](#project-file), [Target](#target)

## Project file

The `notch.toml` file that declares a Project: its `[project]` table and its
`[targets.<name>]` tables.

- **Avoid:** config, manifest, metadata file
- **In code:** `kProjectFileName`, `loadProject` in `src/notch/project.h`
- **See also:** [Discovery](#discovery), [Project](#project)

## Project root

The folder that holds the Project file. A Target's `cwd` is relative to the
Project root.

- **Avoid:** base dir, workspace root (the folder that holds the Workspace file)
- **In code:** `Project::root` in `src/notch/project.h`
- **See also:** [Project file](#project-file)

## Qualified name

A Target's name with its Project's name in front, `<project>/<target>`, such as
`core/build`. It names a Target in any Project of the Workspace.

- **Avoid:** full name, path, target reference
- **In code:** `QualifiedName`, `parseQualifiedName` in `src/notch/qualified_name.h`
- **See also:** [Target](#target), [Workspace](#workspace)

## Release

A Version recorded in git: the commit that holds it carries its Version tag.
`notch version --release` makes one by committing the new Version and its
Changelog section, then tagging that commit. Pushing it, or publishing it on a
git host, is not part of a Release.

- **Avoid:** publish, deploy, GitHub release (a page on the git host made from a Release)
- **In code:** `VersionOptions::release`, `runVersion`, `runWorkspaceVersion` in `src/notch/version_command.h`;
  `releaseCommitMessage` in `src/notch/versioning.h`
- **See also:** [Bump](#bump), [Version](#version), [Version tag](#version-tag)

## Run order

The sequence in which one `notch run` places its Targets. Each named Target comes
after its Dependencies, which come depth-first in `depends_on` order. The named
Targets come in the order given on the command line, and every Target appears
at most once. The Targets that a Parallel Target lists share its place in the order,
except those that already have an earlier one. Each place waits for the
one before it. With `-j`, or when the run needs a [Service](#service), a place waits only
for its Dependencies and a free Job instead, and the Run order decides which of those that
can start goes first.

- **Avoid:** schedule, plan (a plan is a build document), pipeline
- **In code:** `runOrder`, `RunStage` in `src/notch/runner.h`
- **See also:** [Dependency](#dependency), [Job](#job), [Parallel Target](#parallel-target), [Target](#target)

## Service

A Target that keeps running while others depend on it, such as a server or a bundler in watch
mode. Its ready check, the command in `ready`, tells when they can start. notch stops it
at the end of the run. In a run where nothing depends on it, it is an ordinary Target.

- **Avoid:** daemon, server (one kind of Service), background target, continuous target
- **In code:** the `ready` key of `notch.toml`; `Target::ready` in `src/notch/project.h`
- **See also:** [Dependency](#dependency), [Job](#job), [Parallel Target](#parallel-target), [Target](#target)

## Shared Inputs

The Inputs that a Project declares once, in `inputs` of its `[project]` table. The entry
`@<project>` includes them in the `inputs` of a Target or of another Project. They do nothing
for a Target that doesn't include them.

- **Avoid:** default inputs, input set, project inputs
- **In code:** `Project::inputs`, `namedProject` in `src/notch/project.h`; `ReachedInputs`,
  `reachedInputs` in `src/notch/shared_inputs.h`
- **See also:** [Input](#input), [Project](#project)

## Shell

The program that runs each Step: `/bin/sh -c <step>` on Unix. On Windows it is
`sh.exe -c <step>` when `sh.exe` is on the `PATH`, and `cmd.exe /d /s /c` otherwise.

- **Avoid:** interpreter, terminal
- **In code:** `Shell`, `findShell` in `src/notch/process.h`
- **See also:** [Step](#step)

## Step

One shell command line that a Target runs. A Target's `command` key holds one
Step, as a string, or several Steps, as an array, which run in order.

- **Avoid:** command (it is the TOML key, but in prose it gets confused with
  Subcommand), action, script
- **In code:** `Target::steps` in `src/notch/project.h`
- **See also:** [Target](#target)

## Subcommand

A verb on notch's own command line, such as `notch project`.

- **Avoid:** command, verb
- **In code:** `run` in [`src/notch/cli.cc`](src/notch/cli.cc) dispatches on it
- **See also:** [Step](#step)

## Tag pattern

What a Project's Version tags look like, with `{version}` where the Version goes,
such as `core@{version}`. A Project sets it with `tag` in its Project file;
the default is `v{version}`.

- **Avoid:** tag format, tag prefix
- **In code:** `Project::tag_pattern`, `kDefaultTagPattern` in `src/notch/project.h`; `isValidTagPattern` in
  `src/notch/project_rules.h`
- **See also:** [Version tag](#version-tag)

## Target

A named task that a Project defines, such as `build`, `test` or `test:unit`.
It runs one or more Steps, and it can have a description, a working folder,
environment variables and Dependencies. A Parallel Target runs other Targets instead, and a
Service keeps running while others use it.

- **Avoid:** task, script, job (a [Job](#job) is a place where a Target runs)
- **In code:** `Target` in `src/notch/project.h`
- **See also:** [Dependency](#dependency), [Parallel Target](#parallel-target), [Step](#step)

## Target arguments

The arguments after the first `--` in `notch run <target> -- <arg>...`. notch
appends them, unchanged, to the last Step of the named Target. Its Dependencies
don't get them.

- **Avoid:** extra args, passthrough, parameters
- **In code:** `appendArguments` in `src/notch/target_arguments.h`
- **See also:** [Step](#step), [Target](#target)

## Up to date

What a Target is when it doesn't have to run: its Fingerprint equals the one of its last
success and all its Outputs exist. It counts as succeeded.

- **Avoid:** skipped (a skipped Target couldn't run, because a Dependency failed), cached, fresh
- **In code:** `isUpToDate` in `src/notch/fingerprint.h`; `TargetTurn::kUpToDate` in `src/notch/target_check.h`;
  `UpToDateCheck` in `src/notch/up_to_date_check.h`
- **See also:** [Fingerprint](#fingerprint), [Output](#output)

## Use

A relationship between two Projects: one works with the other while both run, for
example by sending it requests, but doesn't ship its code. It names the major Version
it works with. A new Version of the used Project never changes that of its user.

- **Avoid:** soft dependency, external dependency, requires
- **In code:** the `[project.uses]` table of `notch.toml`; `Relationship`, `Project::uses` in
  `src/notch/project.h`; `majorVersion` in `src/notch/versioning.h`
- **See also:** [Bundle](#bundle), [Dependency](#dependency), [Version](#version)

## Version

The Project's current release number, a SemVer 2.0.0 string such as `1.2.0` or
`1.0.0-rc.1`, written without a leading `v`. It is stored in the Project file,
and `notch version` rewrites it.

- **Avoid:** release (a [Release](#release) is a Version recorded in git), tag
- **In code:** `Project::version` in `src/notch/project.h`
- **See also:** [Bump](#bump), [Project file](#project-file), [Release](#release), [Version tag](#version-tag)

## Version tag

The git tag that marks the commit a Version was released from, such as `v1.2.0`.
The Project's Tag pattern gives its name. The Version tag of the current Version
is where versioning starts counting commits; without one, every commit counts.

- **Avoid:** release tag, baseline
- **In code:** `versionTag` in `src/notch/versioning.h`, `createTags` in `src/notch/version_steps.h`
- **See also:** [Release](#release), [Tag pattern](#tag-pattern), [Version](#version)

## Workspace

A group of Projects that notch can run together and whose Targets can depend on
each other. The Projects may share a git repository or each have their own.

- **Avoid:** monorepo, multirepo (both describe repositories, not the group), solution
- **In code:** `Workspace` in `src/notch/workspace.h`
- **See also:** [Member](#member), [Workspace file](#workspace-file)

## Workspace file

The `notch-workspace.toml` file that declares a Workspace by listing its Members.
The folder that holds it is the Workspace root.

- **Avoid:** workspace config, manifest
- **In code:** `kWorkspaceFileName`, `findWorkspaceFile`, `loadWorkspace` in `src/notch/workspace.h`
- **See also:** [Project file](#project-file), [Workspace](#workspace)
