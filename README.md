# notch

A project-agnostic project manager. notch runs a project's targets (build,
test, lint, and anything else you define) the same way in every repository,
whatever its language, and versions releases automatically from
[Conventional Commits](https://www.conventionalcommits.org/).

## Getting started

You need CMake 3.25 or later, Ninja, a C++20 compiler, and clang-format 23.

```sh
make dev-setup
notch run build
notch run dev -- --version
```

`make dev-setup` installs the latest released notch in `~/.local/bin`, which must
be on your `PATH`, and sets up the git hooks. `notch project` lists the targets
you can run.

`notch run dev -- <arg>...` builds notch and runs it with those arguments. This
needs notch 0.1.0 or later; `make dev-setup` updates an older one.

Any target takes arguments this way: everything after `--` is added, unchanged, to
the last step of the target. For example, `notch run test -- -R Version` runs only
the tests whose name matches `Version`.

Building doesn't need notch itself. Plain CMake works too:

```sh
cmake -S . -B build/plain
cmake --build build/plain
```

## Workspaces

A workspace groups projects, in one git repository or in several cloned side by
side, so that notch can run them together. List them in a `notch-workspace.toml`
in a folder above them:

```toml
[workspace]
members = ["app", "libs/*"]
```

A target can then depend on one in another project, by that project's name:

```toml
[targets.build]
command = "make"
depends_on = ["generate", "core/build"]
```

```sh
notch run build        # the current project's build, after core/build
notch run core/test    # one target of another project
notch run --all test   # test in every project that has it
notch workspace        # list the projects and their targets
```

notch reads the workspace only when a command needs it, so each project still
works on its own. [Spec 0007](docs/specs/0007-workspaces.md) has the exact rules.

### Versioning several projects

Projects that share a git repository each need their own version tags. Set the
pattern in each project's `notch.toml`; without `tag` it is `v{version}`:

```toml
[project]
name = "core"
version = "1.2.0"
tag = "core@{version}"
```

```sh
notch version                          # the current project only
notch version --all --dry-run          # show the next version of every project
notch version core net                 # update the versions and changelogs of these two
notch version --all --release          # also commit and tag
```

Each project's version follows its own commits, without those of projects in its
subfolders, and a project with nothing to release is left alone. `--release` makes one
commit per repository, with a tag for each project in it.

If a project already has `v<version>` tags, notch warns when you give it a pattern and
prints the command that creates the missing tag.
[Spec 0008](docs/specs/0008-version-several-projects.md) has the exact rules.

## Installing a release

Download the archive for your platform from
[GitHub releases](https://github.com/twanman1412/notch-cli/releases), check it
against its `.sha256` file, and put `bin/notch` on your `PATH`.

## License

[MIT](LICENSE)
