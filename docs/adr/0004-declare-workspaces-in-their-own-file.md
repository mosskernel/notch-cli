# 0004. Declare Workspaces in their own file

- **Status:** Accepted
- **Date:** 2026-12-26

## Context

notch needs to know which Projects belong together, so it can run a Target
across them and resolve Dependencies between them
([spec 0007](../specs/0007-workspaces.md)). The Projects may be separate git
repositories cloned side by side, or share one repository. In the first case
their common parent folder is neither a Project nor a repository. The file
users write to declare the group is hard to change once they have it.

## Decision

We declare a Workspace in its own file, `notch-workspace.toml`, which lists its
Members by path or pattern. notch finds it by searching upwards, past git
repository roots, and only when a command needs the Workspace.

## Alternatives

- **A `[workspace]` table in `notch.toml`**, as Cargo does: one file format to
  learn. It lost because `[project]` would become optional, so every reader of a
  Project file would have to handle one without a Project, and Discovery would
  have to tell the two kinds apart.
- **Scanning for every `notch.toml` below a folder**: nothing to maintain. It lost
  because it is slow in large trees, picks up vendored Projects, and leaves
  no marker for finding the group from inside a Member.

## Consequences

- `notch.toml` keeps meaning exactly one Project, and Discovery doesn't change.
- A Project in the Workspace root has two files side by side.
- With separate repositories, the Workspace file lies outside all of them. Teams
  that want to share it have to keep it somewhere themselves.
- The upward search leaves the repository, so it can find a file the user forgot
  about. Reading it only when needed limits the surprise.
