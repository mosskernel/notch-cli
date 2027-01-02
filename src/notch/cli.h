#ifndef NOTCH_CLI_H_
#define NOTCH_CLI_H_

#include <ostream>
#include <span>
#include <string_view>

namespace notch {

// Exit code for a successful run.
constexpr int kExitOk = 0;

// Exit code for `run` when a Step fails or cannot be started, also when --keep-going
// let the run go on after it, when a Service that the run needs fails, or when the
// output of a Parallel Target, or of a run with --jobs or that needs a Service, can't be
// written. With --keep-going, also when notch's own lines can't be.
constexpr int kExitTargetFailed = 1;

// Exit code for a command line notch does not understand, which includes a missing,
// invalid or repeated option value, such as that of `run --jobs`, a Target argument the
// Shell can't pass on, Target arguments for a Parallel Target, or a name that
// selects no Target: a Target the Project lacks, a malformed qualified name, or,
// with `run --all`, a Target that no Member has. Also for a name, of `run` or
// `version`, whose Project the Workspace lacks, for a name of `version` whose Project is
// private, and for a `run` without --jobs in which a Service would keep a later Target
// from ever starting.
constexpr int kExitUsage = 2;

// Exit code for any Project file or Workspace file problem. That includes no
// Project file found, no Workspace file found when the command needs one, an
// invalid Member, a current Project that is not a Member of the Workspace it is
// used with, for `run`, an Input or Output outside its Project without a Workspace
// file or outside the Workspace root, for `version` without --all or names, a
// private current Project, and, for `version` with --all or names, two Members in
// one repository with the same Tag pattern, private ones not counted, or both
// marked as main.
constexpr int kExitProject = 3;

// Exit code for `version` when no commit since the Version tag and no bundled
// Project asks for a Bump, with --all or names in any of the Projects, or when the
// Workspace has no Projects or only private ones. Notices and warnings about bundled
// and used Projects don't change it. Nothing was written.
constexpr int kExitNothingToRelease = 4;

// Exit code for `version` when git is missing, a Project to version is not in a
// repository, the repository has no commits, or a git command failed, also
// when `version --release` can't commit or tag.
constexpr int kExitGit = 5;

// Exit code for `version` when notch.toml or CHANGELOG.md could not be
// written, or the local date could not be read.
constexpr int kExitWrite = 6;

// Exit code for `version --release` when a release check failed: a shallow
// clone, a detached HEAD, uncommitted changes to tracked files, or a tag for
// a new Version that already exists. Nothing was written.
constexpr int kExitReleaseRefused = 7;

// Exit code for `run` when a Step was ended by an interrupt, or when Ctrl-C stopped a
// Parallel Target, or a run with --jobs or that needs a Service, however its
// processes ended (128 + SIGINT). With --keep-going, a Ctrl-C during any Step gives
// it, however the Step ended, and also when a Target had failed before.
constexpr int kExitInterrupted = 130;

// Runs the notch command line.
//
// args holds the arguments without the program name. Normal output goes to out
// and diagnostics to err. A subcommand that needs the Project loads the file
// named by --file, or finds one by Discovery from
// std::filesystem::current_path(). Returns the process exit code: kExitOk on
// success, kExitUsage for a command line notch does not understand, a name that
// selects no Target or Project, a private Project named for version, a Target
// argument the Shell can't pass on, Target arguments for a Parallel Target, or a run
// that a Service would keep from going on, and kExitProject when the Project file, or a
// Workspace file the command needs, is missing, unreadable or invalid, when an Input or
// Output is outside its Project where it can't be, when plain version runs in a private
// Project, when Members that aren't private share a Tag pattern, or when two
// Members in one repository are both marked as main.
//
// The run subcommand runs Targets and their Dependencies, passing the arguments
// after the first `--` to the last Step of the one Target named before it. A
// plain name is a Target of the current Project, and a qualified name,
// <project>/<target>, one of any Project in the Workspace. With --all, which may
// stand anywhere before the `--`, each name must be plain and stands for the
// Target with that name in every Member that has it; there can be no Target
// arguments. It writes its echo and failure lines to err, with qualified names
// when the run uses the Workspace, and returns kExitTargetFailed when a Step
// fails or cannot be started, and kExitInterrupted when a Step was ended by an
// interrupt.
//
// A Parallel Target runs the Targets it lists at the same time. Their output goes
// to out and err, line by line, with the Target's name in front. A failure, a
// Ctrl-C or output that can't be written stops all of them, as runTargets in
// runner.h describes, and on Unix so does SIGTERM, SIGHUP or SIGQUIT, after which
// notch ends by that signal instead of returning. Target arguments for a Parallel
// Target are refused once the names are checked, before anything runs: "notch:
// arguments after '--' cannot be used with parallel target '<name>'", with the
// name as given in args, and kExitUsage.
//
// A run needs a Service when a Target in the Run order depends on one. It then runs as
// with --jobs 1 when --jobs isn't given: every Target has its name in front of its
// output, and what depends on the Service starts once that is ready. A Service that ends
// while it is needed, or isn't ready in time, has failed. The Services that still run are
// stopped at the end of the run. runTargets in runner.h describes this.
//
// run also takes these options, anywhere before the first `--` and in any order with
// --all and the names. Target arguments work with all of them. runTargets in runner.h
// describes what they do.
// - -j <n> or --jobs <n> runs up to <n> Targets at the same time, where a Parallel
//   Target counts as one, each once its Dependencies have succeeded, or are ready when
//   they are Services. The output of every Target then goes to out and err with its
//   name in front, also with 1. <n> is a number from 1 to 1024 in decimal digits only,
//   leading zeros allowed, or exactly `auto`: processorCount() of processor_count.h, at
//   most 1024. The next argument is always the value, also when it looks like an option
//   or a name.
// - --keep-going goes on after a failure with every Target that doesn't depend on the
//   failed one, and ends with a summary of what failed and what was skipped. The exit
//   code is then kExitTargetFailed.
// - --force also runs Targets that are up to date.
//
// These are errors, each followed by the usage, with kExitUsage. They are found from
// left to right, in one pass with a repeated --all and unknown options, before the
// names and Target arguments are checked and before anything is loaded:
// - "notch: --jobs given more than once", for either spelling, before the second value
//   is looked at.
// - "notch: --jobs needs a number from 1 to 1024 or 'auto'", when the arguments or the
//   part before the first `--` end after it.
// - "notch: --jobs needs a number from 1 to 1024 or 'auto', got '<value>'", for any
//   other value.
// - "notch: --keep-going given more than once".
// - "notch: --force given more than once".
//
// A Target that is up to date doesn't run again: err gets "> <name>: up to date", and
// it has succeeded. Before anything runs, also with --force, and after the names are
// checked and any Workspace is loaded, run prints the problems that findOutsideEntries
// in outside_entries.h finds in the inputs and outputs of the Targets in the Run order
// to err, and returns kExitProject.
//
// After that, and also before anything runs, run without --jobs refuses a Run order in
// which findEndlessService in runner.h finds a Service that would keep a later Target from
// ever starting: "notch: service '<name>' keeps running, so '<next>' would never start: use
// -j, or list both in 'parallel'", on one line and with the names as the run would show
// them, and kExitUsage. <next> can be a Dependency that args doesn't name.
//
// The workspace subcommand takes no arguments and prints the Workspace.
//
// The Workspace is read only for the workspace subcommand, --all, a qualified
// name, version with Project names, a run that reaches an entry of depends_on or
// parallel in another Project, or plain version when the current Project isn't
// private and has an entry in project.bundles or project.uses. Any other plain
// version never searches for it, also when both tables are there but empty, or when
// a private Project has an entry in project.uses. Its file is
// searched from the current Project's root. A command that uses no current
// Project (workspace, --all, only qualified names, or version with Project names)
// doesn't load one, and searches from the folder of the file named by --file,
// which need not exist, or else from std::filesystem::current_path(). A current
// Project that is used with the Workspace must be one of its Members.
// For an entry of inputs or outputs that starts with "..", run searches from the root of
// the Project that has it and doesn't read the file, so a broken one doesn't matter.
//
// Plain version searches before it runs git. When it finds no Workspace file, it
// prints "notch: warning: no notch-workspace.toml found in <root> or its parents;
// not checking bundled and used projects" to err, with <root> the Project root, and
// goes on with only the Project's own commits; the exit code doesn't change. An
// invalid Workspace, or one that the Project is not a Member of, is kExitProject,
// and nothing is written.
//
// The version subcommand works out the next Version of the current Project and
// writes it with its Changelog section, and with --release also commits and tags
// them. The Projects it bundles count too, and with a Workspace it prints notices
// about bundled and used Projects. With --all, it does so for every Member of the
// Workspace that isn't private, leaving out the others without a message, and with
// Project names for those Members, in Member order, a name given twice counting once.
// A private Project can't be versioned: plain version in one is kExitProject, before it
// searches for the Workspace or runs git, and naming one is kExitUsage. Both print
// "notch: project '<name>' is private and has no version" to err and write nothing.
// --all, --dry-run, --json and --release may each be given once. Options and names
// may come in any order, but --all and names exclude each other. It returns
// kExitNothingToRelease, kExitGit, kExitWrite or kExitReleaseRefused when it
// cannot.
//
// With --json, version does the same, with the same diagnostics and exit code, but
// prints one JSON document to out instead of text, as runVersion and
// runWorkspaceVersion in version_command.h describe. That includes
// kExitNothingToRelease, with a document without Projects, and a Release that fails
// after its checks. out stays empty for kExitUsage and for every other failure.
int run(std::span<const std::string_view> args, std::ostream &out, std::ostream &err);

}  // namespace notch

#endif  // NOTCH_CLI_H_
