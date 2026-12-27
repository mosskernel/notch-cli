# 0010. Version output as JSON

- **Status:** Implemented
- **Date:** 2026-12-27

## Problem

`notch version` prints text for people, and CI has to take it apart. notch's own
`release-pr.yml` cuts the new Version out of `0.1.0 -> 0.2.0`, reads the Changelog
section back out of `CHANGELOG.md` with `awk`, and builds the tag itself as
`v$version`, which is wrong for a Project with its own Tag pattern. For a Workspace
run it is worse: the lines of several Projects, their Changelog sections and the
`would tag` lines share one stream.

## Behaviour

`notch version --json` does the same as `notch version`, but prints one JSON document
on stdout instead of text. It works with every other option and with Project names.

A release job opens a pull request:

```sh
result=$(notch version --json) || [ $? -eq 4 ]
if [ "$(jq '.projects | length' <<< "$result")" -gt 0 ]; then
    tag=$(jq -r '.projects[0].tag' <<< "$result")
    jq -r '.projects[0].changelog' <<< "$result" > body.md
fi
```

Another job works out what would be released, as the matrix of the jobs after it:

```sh
result=$(notch version --all --dry-run --json) || [ $? -eq 4 ]
echo "projects=$(jq -c '[.projects[] | {name, folder, version}]' <<< "$result")" >> "$GITHUB_OUTPUT"
```

Problems, warnings and notices still go to stderr as text, and the exit code is the
same as without `--json`.

## Out of scope

- JSON from `notch project`, `notch workspace` or `notch run`.
- Problems, warnings and notices as JSON.
- Other formats, such as `key=value` lines.
- The current Version of Projects that have nothing to release.
- Using `--json` in notch's own workflows. CI installs the latest released notch, so
  that can only follow once a release has it.

## Contract

### Command line

```
  version [--all] [--dry-run] [--json] [--release] [<project>...]
                      bump the Version from Conventional Commits;
                      <project>... or --all versions those projects, or
                      every project, of the workspace;
                      --json prints the result as JSON;
                      --release also commits and tags
```

`--json` may be given once, in any place among the options and names. The message for
an unknown or repeated option becomes
`notch: version takes only --all, --dry-run, --json and --release as options, got '<arg>'`.

### When there is a document

| Run | stdout | Exit |
|-----|--------|------|
| succeeds, also with `--dry-run` | the document | 0 |
| has nothing to release | `{"projects":[]}` | 4 |
| with `--release`, fails while reading, writing, committing or tagging | the document, with what was done | 3, 5 or 6 |
| fails in any other way | empty | as without `--json` |

The third row starts where the text output has printed its `<old> -> <new>` lines: step 7
of specs 0004 and 0008.

The document is printed once, at the end. Nothing else goes to stdout: no `->`,
`would`, `committed` or `tagged` lines. stderr is the same as without `--json`.

### The document

UTF-8 on one line, ended with a newline. Shown here over several lines:

```json
{
  "projects": [
    {
      "name": "api",
      "folder": "services/api",
      "previous_version": "1.4.0",
      "version": "1.5.0",
      "bump": "minor",
      "tag": "api@1.5.0",
      "changelog": "## 1.5.0 (2026-12-27)\n\n### Features\n\n- **auth:** add tokens (1a2b3c4)\n\n### Bundled projects\n\n- types 1.2.0 -> 1.3.0\n\n",
      "commits": [
        {
          "hash": "1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d",
          "type": "feat",
          "scope": "auth",
          "subject": "add tokens",
          "breaking": false,
          "breaking_note": null
        }
      ],
      "bundles": [
        { "name": "types", "previous_version": "1.2.0", "version": "1.3.0" }
      ],
      "release_commit": null,
      "tagged": false
    }
  ]
}
```

`projects` holds each Project that gets a new Version, in Member order. A plain
`notch version` gives at most one. Every key is always present:

| Key | Type | Meaning |
|-----|------|---------|
| `name` | string | the Project's name |
| `folder` | string | the Project root, relative to the current folder, with `/` between folders; `.` when they are the same; absolute when no relative path exists, as between Windows drives |
| `previous_version` | string | the Version before this run |
| `version` | string | the new Version |
| `bump` | string | the Bump: `major`, `minor` or `patch` |
| `tag` | string | the new Version tag, whether or not this run creates it |
| `changelog` | string | the Changelog section, exactly as written to the Changelog |
| `commits` | array | the Conventional Commits in the Changelog section, newest first; may be empty |
| `bundles` | array | the bundled Projects whose recorded Version is raised, by name; may be empty |
| `release_commit` | string or null | the full hash of the release commit this run made |
| `tagged` | boolean | whether this run created `tag` |

In `commits`, `hash` is the full hash, `type` is lowercase, and `scope` and
`breaking_note` are null when absent. In `bundles`, `previous_version` is the recorded
Version and `version` the one that replaces it.

Without `--release`, and with `--dry-run`, `release_commit` is null and `tagged` false
everywhere. After a failed Release:

| `release_commit` | `tagged` | Meaning |
|------------------|----------|---------|
| hash | true | released |
| hash | false | committed but not tagged; stderr has the command that finishes it |
| null | false | not released |

Text is escaped as JSON requires, and other characters are kept as they are. Bytes
that aren't valid UTF-8 are replaced with U+FFFD.

A later notch may add keys, so readers must ignore ones they don't know. Removing or
renaming a key, or changing its type or meaning, is a breaking change.

### C++ interface

- **`version_command.h`**: `VersionOptions` gains `json`. The signatures of
  `runVersion` and `runWorkspaceVersion` stay as they are.
- **`version_steps.h`**: `PendingVersion` also holds the Bump and the Conventional
  Commits of its section. Committing and tagging can be done without printing to stdout.
- **New `version_report.h`**, internal to `notch_core`: the result of a run, with an
  entry for each Project as in the table above, and a function that prints it as JSON.
  Both entries of `notch version` fill it.

## Decisions

- **`--json`, not `--format json`.** No other format is needed, and `jq` is on every
  GitHub runner.
- **One shape for every run.** A script that handles a Workspace run also handles a
  plain one, at the cost of `.projects[0]`.
- **`--json` never changes the exit code**, so nothing to release stays exit 4. The
  document is still printed, so a script can parse stdout first.
- **Projects with nothing to release are left out**, so the list works as a job matrix
  without filtering.
- **`folder` is relative to the current folder.** One rule then covers runs with and
  without a Workspace, and `cd "$folder"` always works. A plain run must not search for
  a Workspace unless the Project declares a relationship.
- **A failed Release still prints the document.** Finished Releases stay, and a second run
  no longer lists them, so this is the only time CI can learn which tags to push.
- **notch writes the JSON itself**, without a library. It only writes, never reads, and
  the document has one fixed shape, so a dependency would cost more than the escaping
  and UTF-8 check it saves.
- **Assumption:** `bundles` is included because a bundler can get a new Version without
  commits of its own, and `bump` would then have no visible reason.
- **Assumption:** `bump` is the level asked for, not the difference between the Versions.
  `1.0.0-rc.1` with a `fix` gives `1.0.0` and `patch`.
- **Assumption:** the document is on one line, because `key=value` in `$GITHUB_OUTPUT`
  allows no newline in the value.
- **Assumption:** keys are in snake_case, like `depends_on` in the Project file.
- **Assumption:** a failed write without `--release` gives no document. A Workspace run
  restores every file, and for one Project stderr names the file that was written.
- **`folder` has symlinks resolved**, as the current folder does. So it is `.` whenever the two
  are the same folder on disk, but a Member reached through a symlink gives the folder that the
  link leads to. It is also absolute when the current folder can't be read.
- **Each invalid byte gives one U+FFFD**: every byte that isn't part of a valid UTF-8 sequence.
  Overlong forms, surrogates and code points above U+10FFFF are invalid.
- **The document has no spaces between tokens.** Control characters below U+0020 are escaped, as
  `\n`, `\t` or `\u001b`; `/` and characters outside ASCII are not.
- **On Windows the document ends with `\r\n`**, like every line notch prints there. JSON readers
  skip it.
- **Known limitation:** a folder whose name isn't valid UTF-8 can't be given exactly.

## Acceptance criteria

Command line:

- [x] `notch --help` shows the new `version` lines.
- [x] `--json` works before and after other options and names. `--json --json` and
      `--foo` give the new message and usage, exit 2, and leave stdout empty.
- [x] Without `--json`, stdout, stderr and exit codes are as before, except for the usage
      text and that message.

The document:

- [x] `notch version --json` with a `feat` since `v1.2.0` writes the same files as without
      `--json`, exits 0, and prints one line of valid JSON with one Project: 1.2.0,
      1.3.0, `minor`, `v1.3.0`, null and false.
- [x] `changelog` is exactly the text added to `CHANGELOG.md`.
- [x] A breaking commit gives `major`, a `feat` gives `minor`, and a `fix` gives `patch`.
      `1.0.0-rc.1` with a `fix` gives `1.0.0` and `patch`.
- [x] `commits` lists `docs` and `chore` commits too, newest first, and leaves out commits
      that aren't Conventional Commits. `scope` and `breaking_note` are strings when
      present and null when absent.
- [x] With `tag = "core@{version}"`, `tag` is `core@1.3.0`.
- [x] A bundler without commits of its own has an empty `commits`, and `bundles` with the
      recorded and the new Version. This holds for a plain and a Workspace run.
- [x] A subject with `"`, `\`, a tab, another control character, `é` and an emoji comes
      back unchanged from a JSON parser. An invalid UTF-8 byte comes back as U+FFFD.

Folder:

- [x] It is `.` in the Project root, `libs/core` from the Workspace root, `../core` from a
      sibling folder, and `..` from a folder directly below the Project root.
- [x] With `--file libs/core/notch.toml` it is `libs/core`.

Workspace runs:

- [x] `--all --json` lists each Project with a new Version in Member order, and leaves out
      the others. Named Projects give only those, also in Member order.
- [x] With nothing to release, in a plain and a Workspace run, and in a Workspace without
      Members, stdout is `{"projects":[]}` and notch exits 4.
- [x] `--dry-run --json`, with and without `--release`, prints the document with null and
      false, and changes no file, index, commit or tag.

Releases:

- [x] After `--release --json`, `release_commit` is the hash that `tag` points to, and
      `tagged` is true, in a plain and a Workspace run. Two Projects in one repository have
      the same `release_commit`.
- [x] When a hook rejects the commit in the second of three repositories, the first
      Project has its hash and true, the others null and false, and notch exits 5.
- [x] When creating the second of two tags in one repository fails, both Projects have the
      hash, the first true and the second false, and notch exits 5.
- [x] When the Changelog can't be written with `--release`, the document has null and
      false, and notch exits 6.

Errors:

- [x] stdout is empty for an invalid Project file (exit 3), a folder outside any
      repository (5), a refused Release (7), and a failed write without `--release` (6).
- [x] Warnings and notices, such as those about bundled and used Projects, are on stderr
      with the same text as without `--json`.

Documentation:

- [x] `README.md` shows how to use `--json` in CI, with the exit code 4 case.
