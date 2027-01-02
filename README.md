# notch

A project-agnostic project manager. notch runs a project's targets (build,
test, lint, and anything else you define) the same way in every repository,
whatever its language, and versions releases automatically from
[Conventional Commits](https://www.conventionalcommits.org/).

## Getting started

You need CMake 3.29 or later, Ninja, a C++20 compiler, and clang-format 23.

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

Any target with a `command` takes arguments this way: everything after `--` is added,
unchanged, to the last step of the target. For example, `notch run test -- -R Version`
runs only the tests whose name matches `Version`.

Building doesn't need notch itself. Plain CMake works too:

```sh
cmake -S . -B build/plain
cmake --build build/plain
```

## Running targets at the same time

A target with `parallel` instead of `command` runs the targets it lists at the same
time, such as the servers you need while developing:

```toml
[targets.backend]
command = "./build/server --port 8080"
depends_on = ["build"]

[targets.frontend]
command = "npm run dev"
cwd = "web"

[targets.dev]
parallel = ["backend", "frontend"]
```

`notch run dev` first runs `build`, then starts both. Each line of output gets the name
of its target in front:

```
backend  | listening on :8080
frontend | ready on http://localhost:5173
```

Ctrl-C stops everything, and so does a failure of one of them. A target with `parallel`
takes no arguments after `--`. [Spec 0011](docs/specs/0011-parallel-targets.md) has the
exact rules.

### Using more cores

With `-j <n>`, any run can have up to `<n>` targets running at once, and `-j auto` allows
one per processor core. A target with `parallel` counts as one, however many it lists.

A run normally stops at the first failure. With `--keep-going`, it skips only the targets
that depend on the failed one, and ends with a summary. Here `test` depends on `build`:

```
$ notch run -j 2 --keep-going lint test
> lint: npm run lint
> build: make
build | error: expected ';'
notch: target 'build' failed: step 1 exited with 2
lint  | no problems found
notch: failed: 'build'
notch: skipped: 'test'
```

You can use each option without the other. With `-j`, every line a target prints gets
its name in front, and targets can't read from the terminal.

With `-j`, only `depends_on` gives an order: `notch run -j 4 clean build` may run both at
once. When the order matters, use `notch run clean && notch run -j 4 build`.
[Spec 0012](docs/specs/0012-parallel-runs.md) has the exact rules.

### Waiting for a server

A target can depend on one that keeps running, such as a server. Give the server a `ready`
command that succeeds once it can be used, which makes it a service:

```toml
[targets.mail]
command = "node dist/main.js"
ready = "curl -fsS http://127.0.0.1:3001/health"

[targets.seed]
command = "tsx src/dev/seed.ts"
depends_on = ["mail"]
```

`notch run seed` starts `mail`, repeats its `ready` command until that succeeds, and then
runs `seed`. At the end of the run, notch stops `mail`:

```
$ notch run seed
> mail: node dist/main.js
mail | listening on :3001
> seed: tsx src/dev/seed.ts
seed | 40 rows added
```

In a run that waits for a service, every line a target prints gets its name in front, and no
target can read from the terminal. `notch run mail` just runs the server, connected to the
terminal and without the `ready` command, because nothing waits for it.

A target in a `parallel` list may depend on another one in that list when that is a service.
Here `server` starts once the bundle is there, and Ctrl-C stops both:

```toml
[targets.bundler]
command = ["rm -rf dist", "node esbuild.config.cjs --watch"]
ready = "test -f dist/server.js"

[targets.server]
command = "node --watch-path=dist dist/server.js"
depends_on = ["bundler"]

[targets.dev]
parallel = ["bundler", "server"]
```

**`ready` can succeed too soon**, because it can't tell who made the file or who answers:

- An old file from an earlier run counts too. Remove it in an earlier step, as `bundler` does:
  notch starts checking only when the last step starts.
- So does an old server that still uses the port. Stop it before you start the run.

A service has 60 seconds to get ready, counted from the start of its last step. Set
`ready_timeout`, in seconds, next to `ready` to change that. When the time is up, the run
fails and shows what the last check printed:

```
notch: target 'mail' failed: not ready after 60 seconds
notch: the last ready check of 'mail' exited with 7
mail | curl: (7) Failed to connect to 127.0.0.1 port 3001
```

A service that ends while another target still needs it has failed too, even with exit code 0.

Without `-j`, notch refuses a run in which a service that nothing depends on would keep the
next target waiting forever. With a `test` that doesn't depend on `mail`:

```
$ notch run mail test
notch: service 'mail' keeps running, so 'test' would never start: use -j, or list both in 'parallel'
```

Both ways out run them at the same time: `notch run -j 2 mail test`, or a target with
`parallel = ["mail", "test"]`. Neither waits until `mail` is ready. If `test` needs that, add
`mail` to its `depends_on` instead. [Spec 0014](docs/specs/0014-services.md) has the exact rules.

## Running only what changed

A target that declares what it reads doesn't run again while none of that has changed:

```toml
[targets.build]
command = "node esbuild.config.cjs"
inputs = ["src/**", "!src/**/*.test.ts", "esbuild.config.cjs", "package-lock.json"]
inputs_env = ["NODE_ENV"]
outputs = ["dist"]

[targets.test]
command = "npx jest"
depends_on = ["build"]
inputs = ["src/**", "jest.config.js"]
```

After a successful `notch run test`, a second one has nothing to do:

```
$ notch run test
> build: up to date
> test: up to date
```

When you then change only a test file, `build` is still up to date and `test` runs. A
change to any input of `build` makes both run.

- **`inputs`** are the files the target reads. A target without them always runs.
- **`inputs_env`** names the environment variables that change what it does.
- **`outputs`** are the files and folders it makes. When one is missing, the target runs.
  They are plain paths, without `*`.

notch also runs a target again when its command, `cwd`, `env` or the arguments after `--`
change.

Paths are relative to the folder of `notch.toml`:

| Entry in `inputs`     | Stands for                                                          |
|-----------------------|---------------------------------------------------------------------|
| `src` or `src/**`     | every file in `src`, at any depth                                   |
| `src/*`               | only the files directly in `src`                                    |
| `src/**/*.ts`         | every `.ts` file in `src`, at any depth                             |
| `!src/generated`      | leaves these files out, wherever it is in the list                  |
| `../../tsconfig.json` | a file outside the project, but inside its [workspace](#workspaces) |
| `@core`               | the [shared inputs](#sharing-inputs) of the project `core`          |
| `./@types/**`         | a path that starts with `@`; `!./@types` leaves it out              |

An entry that matches no file gives a warning, and the target then always runs.

### Declaring enough inputs

**When you forget an input, notch says "up to date" when it isn't**, such as for tests of
code that was never tested. So:

- List lock files and shared configuration too, not only sources.
- With a pattern such as `**` in a folder that holds `node_modules`, add `"!node_modules"`.
  Patterns also match hidden files and files that git ignores.
- Use `notch run --force <target>` where the result must be certain, as in CI. It runs every
  target of the run, also those that are up to date. Use it too after a change that notch
  can't see, such as a new compiler.

Two things make a target run although its own inputs are the same:

- It depends on a target without `inputs`, directly or through another one. notch can't tell
  what that one changed, so everything that depends on it always runs.
- Another target in the project with the same output, or one inside it, ran since. If `build`
  and `build:prod` both have `dist` in `outputs`, each makes the other run again. In
  `notch run build build:prod test`, a `test` that depends on `build` used the `dist` of
  `build:prod`, so it runs again the next time too.

notch keeps what it needs to compare in `.notch/`, next to `notch.toml`. Git ignores that
folder without any setup, and you can always delete it: every target then runs once.
[Spec 0013](docs/specs/0013-up-to-date-targets.md) has the exact rules.

### Sharing inputs

Targets of one project mostly read the same files. List those once, as `inputs` in `[project]`,
and include them in a target with `@` and the name of the project. In `libs/contracts/notch.toml`:

```toml
[project]
name = "contracts"
version = "1.0.2"
inputs = ["**", "!node_modules", "../../package-lock.json", "../../tsconfig.base.json"]

[targets.test]
command = "npx jest"
inputs = ["@contracts"]
```

Another project can include that list too. In `apps/server/notch.toml`, for a project that uses
the code of `contracts`:

```toml
[project]
name = "server"
version = "1.0.2"
inputs = ["**", "!node_modules", "@contracts", "!../../libs/**/*.spec.ts"]

[targets.build]
command = "node esbuild.config.cjs"
inputs = ["@server", "!**/*.spec.ts"]
outputs = ["../../dist/apps/server"]

[targets.test]
command = "npx jest"
inputs = ["@server"]

[targets.serve]
command = "node ../../dist/apps/server/server.js"
depends_on = ["build"]
```

A changed source file of `contracts` now makes `build` and `test` of `server` run. A changed test
of `server` makes only its `test` run, and a changed test of `contracts` makes neither run.

- **Only targets that ask use the list.** `serve` has no `inputs`, so it always runs.
- **Entries are relative to the project that lists them**, also those with `!`. In `server`,
  `!**/*.spec.ts` leaves out only the tests of `server` itself. To leave out those of `contracts`
  too, it needs `!../../libs/**/*.spec.ts`.
- **An entry with `!` counts only for the list it is in**, and for what `@` brings into that list.
  The tests of `contracts` still count for its own `test`, and a target can add back a file that
  the shared inputs leave out.
- **Outputs of other targets count as inputs.** With `**` in the list, leave them out, such as
  with `"!dist"`. Only a target's own `outputs` are left out by themselves.
- **`@contracts` stands only for files.** To run a target of `contracts` first, add it to `depends_on`.

Including another project needs a [workspace](#workspaces) that has both as members. A project that
includes only its own list works without one, unless an entry starts with `..`.
[Spec 0016](docs/specs/0016-shared-inputs.md) has the exact rules.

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

### Projects that rely on each other

A project can declare how it relies on others in the workspace. In `api/notch.toml`,
for a project that ships the code of `types`:

```toml
[project.bundles]
types = "1.2.0"      # the version of types that api last shipped
```

In `web/notch.toml`, for a project that only sends requests to `api`:

```toml
[project.uses]
api = "1"            # the major version of api that web works with
```

- **Bundles:** a new version of `types` raises `api` at least as much, also when `api`
  has no commits of its own. notch then updates the version in `bundles` and lists it
  in the changelog of `api`.
- **Uses:** a new version of `api` never changes that of `web`. When the major version
  differs from the one in `uses`, notch warns until you update it.

When you name projects, only those are versioned, and notch tells you which related
ones still need it. `notch version` without names reads the workspace too when the
project declares a relationship.
[Spec 0009](docs/specs/0009-relationships-between-projects.md) has the exact rules.

### Projects that are never released

Some projects are never released on their own, such as end-to-end tests or an internal
package that only ships inside another project. Make such a project private, with `private`
as its version. In `contracts/notch.toml`:

```toml
[project]
name = "contracts"
version = "private"
```

Its targets and [shared inputs](#sharing-inputs) work as in any other project, but it gets no
version, tags or changelog. `notch version --all` leaves it out, and versioning it by name is
an error:

```
$ notch version contracts
notch: project 'contracts' is private and has no version
```

**Changes in a private project count for the project whose folder it is in.** With `contracts`
in `api/contracts`, a fix in `contracts` gives `api` a new version and is in its changelog. If a
project with a version of its own sits between the two, the fix counts for that one instead.

A private project anywhere else releases nothing: with `contracts` next to `api`, a fix in
`contracts` only gives `api` no new version, even if it ships that code. If such a fix must
release `api`, move `contracts` into the folder of `api`, or give it a version and list it in
the `bundles` of `api`.

A private project can have `uses`, to be warned about a new major version of another
project, but no `tag` or `bundles`. No project can name a private one in its own `bundles`
or `uses`. [Spec 0017](docs/specs/0017-private-projects.md) has the exact rules.

### The main project

Mark a project as the main one when its newest release should be the repository's latest. In
`kernel/notch.toml`:

```toml
[project]
name = "axon"
version = "0.2.0"
main = true
```

A repository can have at most one main project. `notch version` with `--all` or project names
refuses two in the same repository, before it writes anything. A private project can't be the
main one, and marking a project changes no version, tag or changelog.

notch publishes nothing itself: CI reads `main` from `--json` (see
[Versioning in CI](#versioning-in-ci)) and decides which release becomes the latest:

```sh
jq -r '.projects[] | "\(.tag) --latest=\(.main)"' <<< "$result"
```

```
axon@0.3.0 --latest=true
cursor@0.2.0 --latest=false
```

When the main project isn't in the document, CI should leave the latest release as it was. CI
needs a notch that knows `main`, since an older one reports it as an unknown key.
[Spec 0018](docs/specs/0018-main-project.md) has the exact rules.

### Versioning in CI

With `--json`, `notch version` prints one JSON document instead of text, for a script to
read. It works with every other option and with project names:

```sh
set -e
result=$(notch version --all --json) || [ $? -eq 4 ]   # 4: nothing to release

if [ "$(jq '.projects | length' <<< "$result")" -gt 0 ]; then
    jq -r '.projects[] | "\(.folder): \(.previous_version) -> \(.version), tag \(.tag)"' <<< "$result"
    jq -r '.projects[].changelog' <<< "$result" > body.md
fi
```

The exit code is the same as without `--json`. When there is nothing to release, notch exits
with 4 and still prints a document, with an empty `projects`. Any other failure stops this
script. Warnings and problems go to stderr as text.

When `--release` fails halfway, the document shows what was done: `release_commit` and
`tagged` say which projects were released.
[Spec 0010](docs/specs/0010-version-output-as-json.md) lists every key.

## Installing a release

Download the archive for your platform from
[GitHub releases](https://github.com/twanman1412/notch-cli/releases), check it
against its `.sha256` file, and put `bin/notch` on your `PATH`.

## License

[MIT](LICENSE)
