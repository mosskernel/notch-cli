## 0.5.0 (2027-01-02)

### Features

- mark a project as the main project of its repository (#23) (77b99a1)

## 0.4.0 (2026-12-30)

### Features

- **version:** count private sub-projects for the project around them (23bb427)
- let a project be private so that it is never versioned (#22) (9170593)
- share a project's inputs between its targets and other projects (#20) (99fa4a7)

## 0.3.0 (2026-12-30)

### Features

- let targets depend on running services (#18) (7cc1ca2)
- don't run targets again while their declared inputs are unchanged (#17) (1eadab0)
- run independent targets at the same time with -j and keep going after a failure (#16) (2fe1763)
- run targets at the same time with parallel (#14) (61d7e43)

### Bug fixes

- name only what was really skipped in the summary (51d3a08)

### Performance

- free finished steps on windows and run tests in parallel (#19) (1d7e2c2)

### Refactoring

- share the matcher for patterns with * (db6c8f1)

### Tests

- share the helpers of the end-to-end tests (ceeb12e)

## 0.2.0 (2026-12-27)

### Features

- **version:** print the result as json with --json (#13) (a3ceff9)
- version projects by what they bundle and use (#12) (8aae23f)
- version and release several projects with their own tags (#11) (248e73f)
- run targets across projects with workspaces (#9) (8bc4ce9)

### Documentation

- use the installed notch to pass arguments after -- (a847e97)

## 0.1.0 (2026-12-24)

### Features

- pass arguments after -- to a target's last step (#7) (9245d0e)

### Documentation

- map the codebase in ARCHITECTURE.md (1d881bf)

### Build

- build, test and release notch with notch itself (#6) (15f02c4)

## 0.0.1 (2026-12-24)

### 🚀 Features

- add notch executable with --help and --version ([bae82e4](https://github.com/twanman1412/notch-cli/commit/bae82e4))
- add the project file and the notch project command ([#2](https://github.com/twanman1412/notch-cli/pull/2))
- run targets and their dependencies with notch run ([#3](https://github.com/twanman1412/notch-cli/pull/3))
- add notch version to bump from conventional commits ([#4](https://github.com/twanman1412/notch-cli/pull/4))
- commit and tag the new version with notch version --release ([#5](https://github.com/twanman1412/notch-cli/pull/5))

### ❤️ Thank You

- Twan Kuipers @twanman1412