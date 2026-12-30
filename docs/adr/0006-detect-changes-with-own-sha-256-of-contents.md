# 0006. Detect changes with notch's own SHA-256 of file contents

- **Status:** Accepted
- **Date:** 2026-12-29

## Context

A Target with `inputs` doesn't run again while its Inputs are the same
([spec 0013](../specs/0013-up-to-date-targets.md)). notch has to compare them
with those of the last success, which may have been weeks ago and by another
build of notch. A missed change means that notch reports old results as good,
so two different states must never look equal. Changing branches and fresh
checkouts give files new times without new contents. The code has no hash
function, and the result of `std::hash` may differ between builds.

## Decision

We compare contents. notch reads every Input and works out one SHA-256 over all
that a Target declared, with its own implementation in a small module,
`src/notch/sha256.h`, tested against the published test vectors. We use it
to notice changes, not for security.

## Alternatives

- **File time and size**, as make does: very fast, and no hash of contents. It lost
  because every checkout makes everything run again, and an edit that keeps
  both goes unnoticed.
- **A pinned library** through FetchContent, for SHA-256 or a faster hash such as
  BLAKE3 or xxHash: no hash code of our own. It lost because a second dependency
  to fetch and update costs more than about 100 lines that never have to change.
- **The platform's own hash functions**: they differ on Linux, macOS and Windows, and on
  Linux need OpenSSL.

## Consequences

- No new dependency, and the same result on every platform.
- Each run reads all Inputs of its Targets. Portable SHA-256 is slower than BLAKE3,
  so very large Inputs cost time. When that hurts, remembering file times and sizes can
  avoid reading unchanged files.
- Another hash only makes every Target run once more, since stored Fingerprints
  are never shared.
