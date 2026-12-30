# Plan: Shared Inputs

- **Spec:** [0016](../specs/0016-shared-inputs.md)
- **Branch:** `feat/shared-inputs`
- **Status:** Draft

## Tree

```
core ─┬─► A. Project file problems ──────┐
      ├─► B. Workspace problems ─────────┤
      ├─► C. Loading the Workspace ──────┤
      ├─► D. Entries with ".." ──────────┼─► integration
      ├─► E. Finding the files ─► F. ────┤
      │      Warnings and Fingerprints   │
      └─► G. README ─────────────────────┘
```

F needs E because its tests run on what `findInputFiles` really finds; there is no fake for it.

## Open question

The spec has two rules that meet: whether an entry of Shared Inputs matches "is decided by its own list", but
a folder that an including list excludes "isn't read". So when a Target excludes a folder in which such an entry
could match, notch can't know whether it does. Task E follows this reading, which **the user has to agree to
before it goes into the spec's Decisions**, since it makes an exception to "every Target that reaches the entry
has no Fingerprint":

> An entry of Shared Inputs that could match in a folder that exists, but that is left unread because of an
> including list or the Target's Outputs, counts as matching. The same holds for a file excluded that way that
> can't be looked at.

- [ ] Agreed, and added to the spec

## Core contract

**Frozen files.** No task edits these:

| File | Change |
|------|--------|
| `src/notch/project.h`, `project.cc` | `std::vector<PathEntry> inputs` at the end of `Project`: the Shared Inputs, empty when the key is absent. `std::string_view namedProject(const PathEntry &input)`: the name after `@` of an entry of `inputs`, or empty when it is a path; the view points into the entry. The contract of `loadProject` gets the new problems and what holds for the result. |
| `src/notch/shared_inputs.h`, `shared_inputs.cc` (new, internal) | `struct ReachedInputs { std::vector<const Project *> projects; std::optional<std::string> missing; }` and `ReachedInputs reachedInputs(std::span<const Project> projects, std::span<const PathEntry> inputs)`: the Projects whose Shared Inputs a list reaches, each once, depth-first in entry order, a Project before those that its own list names. `missing` is the first name that `projects` lacks; the walk stops there. |
| `src/notch/workspace.h`, `dependency_graph.h` | comments only: the new guarantees, the messages in stages 4 and 5 of `loadWorkspace`, and a third kind of graph |
| `src/notch/runner.h` | `EntryKind::kInputs`. `OutsideDependency::dependency` then has an empty `target`. The contract of `findOutsideDependency`: it also looks at `inputs`, after the `depends_on` of the same Target, also for listed Targets. |
| `src/notch/outside_entries.h` | comment only: the Shared Inputs that the run reaches, each list once, and the order of the problems |
| `src/notch/input_files.h` | `struct UnmatchedInput { std::string project; std::string entry; }`, where `project` is empty for the Target's own list. `InputFiles::unmatched` holds those. `findInputFiles(projects, root, inputs, outputs)`, with `std::span<const Project> projects` first. Its contract has the rules of "Which files it stands for". |
| `src/notch/fingerprint.h`, `fingerprint.cc` | `fingerprintOf(projects, root, target, ...)`, and `UnmatchedInput` in `FingerprintResult`. Passes `projects` on. `kFormat` stays 1: existing entries find the same files. |
| `src/notch/up_to_date_check.h`, `runner.cc` | `UpToDateCheck(std::span<const Project> projects, targets, force, shell, log)`; the Projects outlive it. `runTargets` passes its own. |
| `src/notch/step_report.h`, `step_report.cc` | `writeUnmatchedSharedInput(log, project, entry)`: the new line of the spec |
| `CMakeLists.txt`, `tests/CMakeLists.txt` | register `shared_inputs.cc`, `shared_inputs_test.cc` and `shared_inputs_end_to_end_test.cc` |

`shared_inputs.cc`, `namedProject` and `writeUnmatchedSharedInput` are finished here, with their tests in
`tests/shared_inputs_test.cc`, `tests/project_test.cc` and `tests/step_report_test.cc`.

**Stubs.** The core changes these only as far as needed to compile and to let tasks test alone. After
that, each belongs to its task:

- `project_loader.cc` (A): accepts `inputs` in `[project]` and reads it with the existing `readInputs`. No checks
  of `@` yet, so such an entry loads as if it were a path.
- `input_files.cc` (E): takes `projects` and ignores it.
- `up_to_date_check.cc` (F): keeps `projects`, passes it on and writes every unmatched entry with the existing warning.
- `cli.cc` (C): unchanged, unless a warning about the new enumerator stops the build.
- `tests/input_files_test.cc`, `tests/fingerprint_test.cc`, `tests/up_to_date_check_test.cc`: the new parameters.
- `tests/shared_inputs_end_to_end_test.cc` (integration): includes and an empty fixture.

**Verify:** `notch run test lint`: everything compiles without warnings and all existing tests pass.

- [ ] Done

## Tasks

Every task: follow `CODING_STANDARDS.md`, write tests first, and read the header contract of the module as well as the
spec, including its Decisions. Problems and warnings use the exact texts of the spec. **Verify** also includes
`notch run test lint` for each task.

### A. The Project file gives every problem that it shows by itself

- **Needs:** core
- **Owns:** `src/notch/project_loader.cc`, `tests/project_loader_test.cc`
- **Brief:** Extend `inputProblem` and `readInputs` for the first table under "File format". Both `[project]` and
  Targets use them, so all problems of spec 0013 hold for `[project]` too (`inputs = []`, only `!` entries, a
  wrong type, repeated entries). For each entry, the first problem in the order of the Decisions counts.
  - An entry that starts with `@` needs exactly a valid Project name after it (`isValidProjectName`), so `@`,
    `@Core`, `@core/src` and `@angular/core/**` are problems. Every entry that starts with `!@` gives the `!@`
    problem, whatever follows. `./@x` and `!./@x` are paths.
  - In `[project]`, naming this Project is a problem. In a Target it is one only when `[project]` has no
    `inputs` key: look at the key, not at whether `Project::inputs` is empty. Without a valid `name`, neither applies.
  - Another Project's name is not checked: that is for `loadWorkspace`. Only `@` entries is a valid list. `@` in
    `outputs` has no meaning.
- **Verify:** `notch run test -- -R ProjectLoaderTest`
- [ ] Done

### B. The Workspace gives every problem between Projects

- **Needs:** core
- **Owns:** `src/notch/workspace_loader.cc`, `tests/workspace_loader_test.cc`
- **Brief:** The second table under "File format", for `[project]` and all Targets of every Member.
  - Stage 4 (`checkReferences`): an unknown Project, and a Member whose `inputs` is empty, which after loading means
    that it has no such key. Sorted by position with the other problems of that file.
  - Stage 5 (`checkListsAndCycles`): `inputs cycle: a -> b -> a` over the `@` entries of `Project::inputs`, built with
    `cyclesByFirstName` like the bundle cycles, at the entry in the first Project that names the second. Targets
    can't be in a cycle. Test cycles of two and of three Projects, each reported once, and a diamond, which is no cycle.
  - The core's loader already loads `@` entries, so this doesn't wait for A. Don't test what A reports.
- **Verify:** `notch run test -- -R WorkspaceLoaderTest`
- [ ] Done

### C. A run loads the Workspace when its Inputs need it

- **Needs:** core
- **Owns:** `src/notch/run_order.cc`, `src/notch/cli.cc`, `tests/run_order_test.cc`, `tests/run_command_test.cc`
- **Brief:** `findOutsideDependency` also returns the first Project that the `inputs` of a Target reach and that `projects`
  lacks, as `EntryKind::kInputs`, using `reachedInputs`. It looks right after the `depends_on` of that Target, for named
  Targets, Dependencies and listed Targets. `runOrder` shares that walk but must not look at `inputs`: an `@` entry is
  no Dependency, adds no stage and may not trip its assert.
  - `loadWorkspaceFor` in `cli.cc` gets the message of "When the Workspace is needed", with the plain Target name. The
    rest of `runRun` already does what is asked: names become qualified, the current Project must be a Member, exit code 3.
  - Test: directly and through the Project's own Shared Inputs, no Workspace file, not a Member, and a Target that reaches
    no other Project while another Target in the file does, also below a broken Workspace file.
- **Verify:** `notch run test -- -R 'RunOrder|OutsideDependency|RunCommand'`
- [ ] Done

### D. Entries with ".." in Shared Inputs are checked

- **Needs:** core
- **Owns:** `src/notch/outside_entries.cc`, `tests/outside_entries_test.cc`
- **Brief:** `findOutsideEntries` also checks the Shared Inputs that Targets in the Run order reach, found with
  `reachedInputs`. Each list counts once, however many Targets reach it. Entries are taken from the root of their own
  Project, and the Workspace file is searched from there. A Project can now be reached only through `@`. The
  problems come in the order of the Decisions. A list that no Target in the run reaches gives nothing.
- **Verify:** `notch run test -- -R OutsideEntriesTest`
- [ ] Done

### E. The files of a list with Shared Inputs are found

- **Needs:** core, and the open question answered
- **Owns:** `src/notch/input_files.cc`, `tests/input_files_test.cc`
- **Brief:** Implement "Which files it stands for" in `findInputFiles`. The lists form a graph without cycles, with the
  Target's own list on top. Follow each list **once**, not once for each way to it: with layers of libraries, the number of
  ways grows exponentially. A design that does this:
  1. Collect the reached lists and who includes whom. For each, parse its own `!` entries from its own root. For the
     Target's list, add its Outputs.
  2. Follow the entries of a list from its own root. Leave out what its own exclusions match. A folder that they don't
     exclude, but that every way up to the Target does, isn't opened. If it exists, it becomes a stand-in: it makes
     the entry match, but is no file. The same goes for a file excluded that way that can't be looked at.
  3. What a list stands for is what its paths found, plus what its `@` entries stand for, minus what its own exclusions
     match. The result of the Target's list, without stand-ins, is the result.
  4. An entry without `!`, also an `@` entry, is unmatched when nothing of what it found is left after the
     exclusions of the list that it is in.
  - Exclusions are decided on the text of the path, as now. They may start in another folder than the entry, such as
    `!../../libs/**/*.spec.ts` of `server` on files found from the root of `contracts`; `leftOutAt` assumes the
    Project root or one above it, so check that.
  - `.git` and `.notch` count from the root of the Project whose entry finds the file. `InputFile::name` and
    `UnreadableInput::path` are relative to `root`, the one of the Target. A file that is found twice is in the result once.
  - Unmatched entries come in the order of the Decisions, each once. After something unreadable, `files` and `unmatched` are empty.
  - Test every criterion under "Other Projects" that is about files, the diamond with an exclusion on one side,
    adding back a file, `./@file` and `!./@file`, folders that can't be read (excluded by the Shared Inputs, only by the
    Target, and by one of two ways, which does read it), and about 20 stacked diamonds, which must finish at once. All
    existing tests keep passing: without `@`, nothing changes.
- **Verify:** `notch run test -- -R InputFilesTest`
- [ ] Done

### F. Warnings come once, and Fingerprints don't depend on where entries are

- **Needs:** E
- **Owns:** `src/notch/up_to_date_check.cc`, `tests/up_to_date_check_test.cc`, `tests/fingerprint_test.cc`
- **Brief:** In `workOut`, an unmatched entry with a `project` goes to `writeUnmatchedSharedInput`, at most once for each
  Project and entry in the life of the `UpToDateCheck`. One without goes to `writeUnmatchedInput`, for every Target. A Target
  has no Fingerprint in both cases, also when the line was already written for another one.
  - Test in `up_to_date_check_test.cc`: two Targets with the same unmatched shared entry; a Target that excludes all that
    a shared entry finds; one that excludes all of `@app`, which gives the warning of spec 0013 with `@app`.
  - Test in `fingerprint_test.cc`: moving entries, with and without `!`, from a Target to its Project gives the same
    Fingerprint, and a changed file of an included Project gives another.
- **Verify:** `notch run test -- -R 'UpToDateCheckTest|Fingerprint'`
- [ ] Done

### G. The README explains Shared Inputs

- **Needs:** core
- **Owns:** `README.md`
- **Brief:** A subsection of "Running only what changed", after "Declaring enough inputs", in the style around it. Based on the
  `contracts` and `server` example of the spec: `inputs` in `[project]`, that only Targets with `@<project>` use it, that
  another Project can include it, and that this needs a Workspace. Say that exclusions are relative to their own Project, with
  `!**/*.spec.ts` against `!../../libs/**/*.spec.ts`; that a Target can add a file back; and that `outputs` of other Targets
  need excluding when the list has `**`. Add `@<project>` and `./@<path>` to the table of entries, and link spec 0016.
- **Verify:** read against the spec; every TOML example is valid by its rules.
- [ ] Done

## Integration

- **Wires:** nothing is left to connect in the code. Write `tests/shared_inputs_end_to_end_test.cc`, on the built notch, with the
  fixture of `end_to_end_test_support.h` and the Projects of the spec's example. Update `ARCHITECTURE.md`: `shared_inputs.h`, the
  changed modules, when the Workspace is loaded, and the "Verified against" line. Tick the criteria, and set the spec to
  `Implemented`, also in `docs/specs/README.md`.
- **Verify:** `notch run test lint`, and for the acceptance criteria:

| Criteria | Proof |
|----------|-------|
| Shared Inputs in one Project | `notch run test -- -R SharedInputsEndToEndTest`: a test for each criterion, including no Workspace file and a broken one |
| Other Projects | the same: a test for each, with the four statements under the spec's example as one test |
| Paths | the same, and `-R 'InputFilesTest\|OutsideEntriesTest'`. Skips where a folder can't be closed. |
| Warnings | the same, with and without `-j`, and `-R UpToDateCheckTest` |
| Problems | `-R 'ProjectLoaderTest\|WorkspaceLoaderTest'` for every row; end to end, one from each table with exit code 3 |
| Spec 0013 still holds | `-R UpToDateEndToEndTest`, without changes to that file |
| README | read it against the spec, and run its example with `build/debug/notch` in a temporary folder |

- [ ] Done

## Deviations

