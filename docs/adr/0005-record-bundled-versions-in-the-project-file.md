# 0005. Record bundled Versions in the Project file

- **Status:** Accepted
- **Date:** 2026-12-27

## Context

A Project can bundle another one: `api` ships the code of `types`. A new Version of
`types` must then raise `api` at least as much
([spec 0009](../specs/0009-relationships-between-projects.md)). The two may be
released at different moments and may live in different git repositories, so notch
has to know which `types` the last `api` shipped. The format is hard to change once
users have it in their files.

## Decision

We record the Version of each bundled Project in the bundler's own `notch.toml`,
under `[project.bundles]`. The Bump it asks for follows from comparing that Version
with the bundled Project's current one. notch updates the record whenever it
gives the bundler a new Version.

## Alternatives

- **Counting the bundled Project's commits since the bundler's Version tag**:
  nothing to store. It lost because the tag exists only in the bundler's repository,
  so it can't work across repositories.
- **Raising bundlers only in the run that versions the bundled Project**: the
  simplest. It lost because releasing `types` alone would leave `api` behind without
  a trace.
- **A lock file in the Workspace root**: keeps `notch.toml` free of generated values.
  It lost because, with separate repositories, that folder is in none of them, so
  the record could not be part of the Release commit.

## Consequences

- A bundler catches up whenever it is next versioned, also after a failed or partial
  Release.
- The record is committed and tagged with the Version it belongs to.
- notch now rewrites more than one value in a file that users edit by hand.
- A user must write the first Version themselves, and can write a wrong one.
