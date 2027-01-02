# Specs

| Spec | Status | Summary |
|------|--------|---------|
| [0001 Project file](0001-project-file.md) | Implemented | Lets a developer declare a project's name, version and targets in `notch.toml`, which notch finds, validates and prints with `notch project`. |
| [0002 Run Targets](0002-run-targets.md) | Implemented | Lets a developer run any Target and its Dependencies with `notch run <target>...`, stopping at the first failing Step. |
| [0003 Version from Conventional Commits](0003-version-from-conventional-commits.md) | Implemented | Lets a developer bump the Version in `notch.toml` and update `CHANGELOG.md` from the Conventional Commits since the last Version tag, with `notch version`. |
| [0004 Release with `notch version --release`](0004-release-with-notch-version.md) | Implemented | Lets a developer bump the Version, commit it and create its Version tag in one step, with `notch version --release`. |
| [0005 Self-hosting](0005-self-hosting.md) | Implemented | Lets contributors and CI build, test and release notch with notch itself, without Nx or Node. |
| [0006 Pass arguments to a Target](0006-pass-arguments-to-a-target.md) | Implemented | Lets a developer pass arguments to the program a Target runs, with `notch run <target> -- <arg>...`. |
| [0007 Workspaces](0007-workspaces.md) | Implemented | Lets a developer run Targets across several Projects, in one git repository or many, and make a Target depend on one in another Project. |
| [0008 Version several Projects](0008-version-several-projects.md) | Implemented | Lets a developer give each Project its own Version tags, and version or release every changed Project of a Workspace with `notch version --all`. |
| [0009 Relationships between Projects](0009-relationships-between-projects.md) | Implemented | Lets a developer declare which Projects a Project bundles or uses, so that a bundled Project's new Version raises its bundler and a used Project's new major Version gives a warning. |
| [0010 Version output as JSON](0010-version-output-as-json.md) | Implemented | Lets CI read what `notch version` did, or would do, from one JSON document with `notch version --json`. |
| [0011 Parallel Targets](0011-parallel-targets.md) | Implemented | Lets a developer start several Targets at the same time, such as a backend and a frontend, with one `notch run`. |
| [0012 Parallel runs](0012-parallel-runs.md) | Implemented | Lets a developer run independent Targets at the same time with `notch run -j <n>`, and see every failure in one run with `--keep-going`. |
| [0013 Up-to-date Targets](0013-up-to-date-targets.md) | Implemented | Lets a developer declare what a Target reads and makes, so that `notch run` doesn't run it again while nothing changed. |
| [0014 Services](0014-services.md) | Implemented | Lets a developer make a Target depend on a running server or watcher, which notch starts, waits for until it is ready, and stops when the run ends. |
| [0015 Windows and CI improvements](0015-windows-and-ci-improvements.md) | Implemented | Gives contributors faster and steadier CI, with builds and tests on all cores, and keeps the memory of long runs on Windows from growing with every Step. |
| [0016 Shared Inputs](0016-shared-inputs.md) | Implemented | Lets a developer write down the files of a Project once, and use that list in its Targets and in Projects that depend on its code. |
| [0017 Private Projects](0017-private-projects.md) | Implemented | Lets a developer mark a Project that is never released as private, so that `notch version` leaves it alone while its Targets keep working. |
| [0018 Main Project](0018-main-project.md) | Implemented | Lets a developer mark the main Project of a repository, so that CI can make its release the latest one on GitHub. |
