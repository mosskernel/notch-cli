#include "notch/cli.h"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "notch/files.h"
#include "notch/outside_entries.h"
#include "notch/process.h"
#include "notch/processor_count.h"
#include "notch/project.h"
#include "notch/project_printer.h"
#include "notch/project_rules.h"
#include "notch/qualified_name.h"
#include "notch/runner.h"
#include "notch/target_arguments.h"
#include "notch/target_selection.h"
#include "notch/version.h"
#include "notch/version_command.h"
#include "notch/workspace.h"
#include "notch/workspace_printer.h"

namespace notch {
namespace {

// The highest number of Jobs that `run --jobs` takes, also for `auto`.
constexpr std::size_t kMaxJobs = 1024;

constexpr std::string_view kUsage =
        "Usage: notch [--help] [--version] [-f|--file <path>] <subcommand>\n"
        "\n"
        "Project-agnostic project manager: run targets and version from Conventional Commits.\n"
        "\n"
        "Options:\n"
        "  -h, --help          print this help and exit\n"
        "  -V, --version       print the version and exit\n"
        "  -f, --file <path>   load this Project file instead of searching for notch.toml\n"
        "\n"
        "Subcommands:\n"
        "  project             print the Project as notch understands it\n"
        "  run [--all] [-j|--jobs <n>] [--keep-going] [--force] <target>... [-- <arg>...]\n"
        "                      run targets and their dependencies;\n"
        "                      <project>/<target> names a target in another project;\n"
        "                      --all runs them in every project of the workspace;\n"
        "                      arguments after -- go to the target's last step;\n"
        "                      --jobs runs up to <n> of them at the same time,\n"
        "                      or one per processor core with 'auto';\n"
        "                      --keep-going goes on after a failure with every\n"
        "                      target that doesn't depend on the failed one;\n"
        "                      --force also runs targets that are up to date\n"
        "  workspace           print the Workspace as notch understands it\n"
        "  version [--all] [--dry-run] [--json] [--release] [<project>...]\n"
        "                      bump the Version from Conventional Commits;\n"
        "                      <project>... or --all versions those projects, or\n"
        "                      every project that isn't private, of the workspace;\n"
        "                      --json prints the result as JSON;\n"
        "                      --release also commits and tags\n";

int usageError(std::string_view message, std::ostream &err) {
    err << "notch: " << message << "\n\n"
        << kUsage;
    return kExitUsage;
}

int unknownArgument(std::string_view argument, std::ostream &err) {
    err << "notch: unknown option or command '" << argument << "'\n\n"
        << kUsage;
    return kExitUsage;
}

void printDiagnostics(std::span<const Diagnostic> diagnostics, std::ostream &err) {
    for (const Diagnostic &diagnostic : diagnostics) {
        err << formatDiagnostic(diagnostic) << '\n';
    }
}

// Loads the Project from file, or by Discovery from the current folder when
// file is std::nullopt. On failure, prints the not-found error or the
// Project file's diagnostics to err and returns std::nullopt.
std::optional<Project> loadProjectFor(const std::optional<std::filesystem::path> &file, std::ostream &err) {
    std::filesystem::path project_file;
    if (file) {
        project_file = *file;
    } else {
        const std::filesystem::path start = std::filesystem::current_path();
        const std::optional<std::filesystem::path> found = findProjectFile(start);
        if (!found) {
            err << "notch: no notch.toml found in " << start.string() << " or its parents\n";
            return std::nullopt;
        }

        project_file = *found;
    }

    try {
        return loadProject(project_file);
    } catch (const ProjectError &error) {
        printDiagnostics(error.diagnostics(), err);
        return std::nullopt;
    }
}

// The folder where the search for the Workspace file starts when no current
// Project is used: the folder of file, which need not exist, or the current
// folder when file is std::nullopt or empty.
std::filesystem::path workspaceSearchStart(const std::optional<std::filesystem::path> &file) {
    if (!file || file->empty()) return std::filesystem::current_path();

    // The search takes parents from the path's text, so no ".." may be left.
    return std::filesystem::absolute(*file).lexically_normal().parent_path();
}

// Loads the Workspace file at file. On failure, prints its diagnostics to err
// and returns std::nullopt.
std::optional<Workspace> loadWorkspaceFile(const std::filesystem::path &file, std::ostream &err) {
    try {
        return loadWorkspace(file);
    } catch (const WorkspaceError &error) {
        printDiagnostics(error.diagnostics(), err);
        return std::nullopt;
    }
}

// Finds the Workspace file from start and loads it. On failure, prints the
// not-found error or the diagnostics to err and returns std::nullopt.
std::optional<Workspace> loadWorkspaceFrom(const std::filesystem::path &start, std::ostream &err) {
    const std::optional<std::filesystem::path> file = findWorkspaceFile(start);
    if (!file) {
        err << "notch: no " << kWorkspaceFileName << " found in " << start.string() << " or its parents\n";
        return std::nullopt;
    }

    return loadWorkspaceFile(*file, err);
}

// Runs `notch project`: loads the Project and prints it.
int runProject(const std::optional<std::filesystem::path> &file, std::ostream &out, std::ostream &err) {
    const std::optional<Project> project = loadProjectFor(file, err);
    if (!project) return kExitProject;

    printProject(*project, out);
    return kExitOk;
}

// Runs `notch workspace`: loads the Workspace and prints it.
int runWorkspace(const std::optional<std::filesystem::path> &file, std::ostream &out, std::ostream &err) {
    const std::optional<Workspace> workspace = loadWorkspaceFrom(workspaceSearchStart(file), err);
    if (!workspace) return kExitProject;

    printWorkspace(*workspace, out);
    return kExitOk;
}

// The Shell for this run, or nullopt after writing why it can't be found to
// err.
std::optional<Shell> shellFor(std::ostream &err) {
    try {
        return findShell();
    } catch (const std::exception &error) {
        err << "notch: " << error.what() << '\n';
        return std::nullopt;
    }
}

// What the command line of `notch run` asks for.
struct RunRequest {
    bool all = false;
    std::vector<std::string_view> names;  // at least one; all plain when all is set
    std::vector<std::string> args;        // the Target arguments; only with exactly one name
    RunOptions options;
};

// A name that holds a '/' is qualified, also when it is malformed.
bool isQualified(std::string_view name) {
    return name.find('/') != std::string_view::npos;
}

// The number of Jobs that value, that of --jobs, stands for, or std::nullopt when
// it is neither a number from 1 to kMaxJobs nor `auto`.
std::optional<std::size_t> parseJobs(std::string_view value) {
    if (value == "auto") return std::min(processorCount(), kMaxJobs);

    std::size_t jobs = 0;
    for (const char character : value) {
        if (character < '0' || character > '9') return std::nullopt;

        // Checked for every digit, so that a long number can't overflow.
        jobs = jobs * 10 + static_cast<std::size_t>(character - '0');
        if (jobs > kMaxJobs) return std::nullopt;
    }

    if (jobs == 0) return std::nullopt;

    return jobs;
}

// Splits args at the first `--` into names, with the options among them, and Target
// arguments. Prints the first usage error to err and returns std::nullopt when
// there is one.
std::optional<RunRequest> parseRunRequest(std::span<const std::string_view> args, std::ostream &err) {
    const auto fail = [&err](std::string_view message) {
        usageError(message, err);
        return std::nullopt;
    };

    const auto separator = std::ranges::find(args, "--");
    RunRequest request;
    request.args.assign(separator == args.end() ? separator : separator + 1, args.end());

    const std::span<const std::string_view> before(args.begin(), separator);
    for (std::size_t index = 0; index < before.size(); ++index) {
        const std::string_view arg = before[index];

        if (arg == "--all") {
            if (request.all) return fail("--all given more than once");

            request.all = true;
            continue;
        }

        if (arg == "--jobs" || arg == "-j") {
            const std::string problem = "--jobs needs a number from 1 to " + std::to_string(kMaxJobs) + " or 'auto'";
            if (request.options.jobs) return fail("--jobs given more than once");
            if (index + 1 == before.size()) return fail(problem);

            const std::string_view value = before[++index];
            request.options.jobs = parseJobs(value);
            if (!request.options.jobs) return fail(problem + ", got '" + std::string(value) + "'");

            continue;
        }

        if (arg == "--keep-going") {
            if (request.options.keep_going) return fail("--keep-going given more than once");

            request.options.keep_going = true;
            continue;
        }

        if (arg == "--force") {
            if (request.options.force) return fail("--force given more than once");

            request.options.force = true;
            continue;
        }

        if (arg.starts_with('-')) return fail("run takes only target names before '--', got '" + std::string(arg) + "'");

        request.names.push_back(arg);
    }

    if (request.names.empty()) return fail("run needs at least one target");

    if (request.all) {
        const auto qualified = std::ranges::find_if(request.names, isQualified);
        if (qualified != request.names.end()) {
            return fail("run --all takes only plain target names, got '" + std::string(*qualified) + "'");
        }

        if (!request.args.empty()) return fail("arguments after '--' cannot be used with --all");
    }

    if (!request.args.empty() && request.names.size() != 1) {
        return fail("arguments after '--' need exactly one target, got " + std::to_string(request.names.size()));
    }

    return request;
}

// The Member of workspace that is project, the current one: the one with the same
// Project file on disk. Points into workspace.projects. Prints the error to err
// and returns nullptr when there is none.
const Project *findMember(const Project &project, const Workspace &workspace, std::ostream &err) {
    const auto member = std::ranges::find_if(workspace.projects, [&project](const Project &candidate) {
        std::error_code error;
        return std::filesystem::equivalent(project.file, candidate.file, error);
    });
    if (member != workspace.projects.end()) return &*member;

    err << "notch: " << project.file.string() << " is not a member of " << workspace.file.string() << '\n';
    return nullptr;
}

// Whether name, one that projects has, is a Parallel Target.
bool isParallelTarget(const QualifiedName &name, std::span<const Project> projects) {
    return !projectNamed(projects, name.project)->targets.at(name.target).parallel.empty();
}

// What the Target of dependency does with what it names, for an error message.
std::string relationOf(const OutsideDependency &dependency) {
    if (dependency.kind == EntryKind::kInputs) return "takes the inputs of project '" + dependency.dependency.project + "'";

    const std::string entry = "'" + formatQualifiedName(dependency.dependency) + "'";
    return dependency.kind == EntryKind::kParallel ? "runs " + entry + " in parallel" : "depends on " + entry;
}

// Loads the Workspace that dependency of project, the current one, needs. On
// failure, prints why to err and returns std::nullopt.
std::optional<Workspace> loadWorkspaceFor(const OutsideDependency &dependency, const Project &project, std::ostream &err) {
    const std::optional<std::filesystem::path> file = findWorkspaceFile(project.root);
    if (!file) {
        err << "notch: target '" << dependency.target.target << "' " << relationOf(dependency) << ", but no " << kWorkspaceFileName
            << " was found in " << project.root.string() << " or its parents\n";
        return std::nullopt;
    }

    return loadWorkspaceFile(*file, err);
}

// Runs `notch run [--all] [-j|--jobs <n>] [--keep-going] [--force] <target>... [-- <arg>...]`:
// checks args, loads the current Project and the Workspace, each only when the run
// needs it, checks the names against their Targets, the Inputs and Outputs outside
// their Project, without -j the Run order for a Service that would keep it from going
// on, and the arguments against the Target and the Shell, then runs the Targets and
// their Dependencies.
int runRun(const std::optional<std::filesystem::path> &file, std::span<const std::string_view> args,
           std::ostream &out, std::ostream &err) {
    const std::optional<RunRequest> request = parseRunRequest(args, err);
    if (!request) return kExitUsage;

    const bool uses_project = !request->all && !std::ranges::all_of(request->names, isQualified);
    std::optional<Project> project;
    if (uses_project) {
        project = loadProjectFor(file, err);
        if (!project) return kExitProject;
    }

    std::optional<Workspace> workspace;
    if (request->all || std::ranges::any_of(request->names, isQualified)) {
        workspace = loadWorkspaceFrom(project ? project->root : workspaceSearchStart(file), err);
        if (!workspace) return kExitProject;
        if (project && findMember(*project, *workspace, err) == nullptr) return kExitProject;
    }

    // The Workspace's own copy of the current Project replaces it.
    std::span<const Project> projects;
    if (workspace) {
        projects = workspace->projects;
    } else {
        projects = {&*project, 1};
    }

    const std::string_view current = project ? std::string_view(project->name) : std::string_view();
    const Selection selection = request->all ? selectFromAll(request->names, projects) : selectTargets(request->names, current, projects);
    for (const std::string &problem : selection.problems) {
        err << "notch: " << problem << '\n';
    }

    if (!selection.problems.empty()) return kExitUsage;

    // With Target arguments there is exactly one name, and so one Target.
    if (!request->args.empty() && isParallelTarget(selection.targets.front(), projects)) {
        err << "notch: arguments after '--' cannot be used with parallel target '" << request->names.front() << "'\n";
        return kExitUsage;
    }

    if (!workspace) {
        const std::optional<OutsideDependency> outside = findOutsideDependency(projects, selection.targets);
        if (outside) {
            workspace = loadWorkspaceFor(*outside, *project, err);
            if (!workspace || findMember(*project, *workspace, err) == nullptr) return kExitProject;

            projects = workspace->projects;
        }
    }

    const std::vector<Diagnostic> outside_entries = findOutsideEntries(projects, selection.targets);
    if (!outside_entries.empty()) {
        printDiagnostics(outside_entries, err);
        return kExitProject;
    }

    const NameStyle style = workspace ? NameStyle::kQualified : NameStyle::kPlain;
    if (!request->options.jobs) {
        const std::optional<EndlessService> endless = findEndlessService(projects, runOrder(projects, selection.targets));
        if (endless) {
            err << "notch: service '" << shownName(endless->service, style) << "' keeps running, so '" << shownName(endless->next, style)
                << "' would never start: use -j, or list both in 'parallel'\n";
            return kExitUsage;
        }
    }

    const std::optional<Shell> shell = shellFor(err);
    if (!shell) return kExitTargetFailed;

    for (const std::string &arg : request->args) {
        if (canPassArgument(shell->kind, arg)) continue;

        err << "notch: cmd.exe cannot pass the argument '" << arg << "': it contains '\"', '%' or a line break\n";
        return kExitUsage;
    }

    // Nothing of notch's own may interleave with the Steps' output.
    out.flush();
    return runTargets(projects, selection.targets, request->args, request->options, style, *shell, out, err);
}

// Today's date for the Changelog, or nullopt after writing why it can't be
// read to err.
std::optional<std::string> dateFor(std::ostream &err) {
    try {
        return localDate();
    } catch (const std::exception &error) {
        err << "notch: " << error.what() << '\n';
        return std::nullopt;
    }
}

// What the command line of `notch version` asks for.
struct VersionRequest {
    bool all = false;
    std::vector<std::string_view> names;  // valid Project names; empty when all is set
    VersionOptions options;
};

// Reads the options and Project names in args. Prints the first usage error to
// err and returns std::nullopt when there is one.
std::optional<VersionRequest> parseVersionRequest(std::span<const std::string_view> args, std::ostream &err) {
    const auto fail = [&err](std::string_view message) {
        usageError(message, err);
        return std::nullopt;
    };

    VersionRequest request;
    for (const std::string_view arg : args) {
        if (arg == "--all" && !request.all) {
            request.all = true;
        } else if (arg == "--dry-run" && !request.options.dry_run) {
            request.options.dry_run = true;
        } else if (arg == "--json" && !request.options.json) {
            request.options.json = true;
        } else if (arg == "--release" && !request.options.release) {
            request.options.release = true;
        } else if (arg.starts_with('-')) {
            return fail("version takes only --all, --dry-run, --json and --release as options, got '" + std::string(arg) + "'");
        } else if (!isValidProjectName(arg)) {
            return fail("version takes only project names, got '" + std::string(arg) + "'");
        } else {
            request.names.push_back(arg);
        }
    }

    if (request.all && !request.names.empty()) return fail("version takes --all or project names, not both");

    return request;
}

// Runs `notch version` for the current Project: works out its next Version and
// writes it with its Changelog section. With --release, also commits and tags
// them. Only a Project that bundles or uses another one needs the Workspace. A
// private Project is an error, before anything else is looked for.
int runProjectVersion(const std::optional<std::filesystem::path> &file, const VersionOptions &options,
                      std::ostream &out, std::ostream &err) {
    const std::optional<Project> project = loadProjectFor(file, err);
    if (!project) return kExitProject;

    if (project->isPrivate()) {
        err << "notch: " << privateProjectProblem(*project) << '\n';
        return kExitProject;
    }

    std::optional<Workspace> workspace;
    const Project *member = nullptr;
    if (!project->bundles.empty() || !project->uses.empty()) {
        const std::optional<std::filesystem::path> workspace_file = findWorkspaceFile(project->root);
        if (workspace_file) {
            workspace = loadWorkspaceFile(*workspace_file, err);
            if (!workspace) return kExitProject;

            member = findMember(*project, *workspace, err);
            if (member == nullptr) return kExitProject;
        } else {
            err << "notch: warning: no " << kWorkspaceFileName << " found in " << project->root.string()
                << " or its parents; not checking bundled and used projects\n";
        }
    }

    // Without a date there is no Changelog section to write.
    const std::optional<std::string> date = dateFor(err);
    if (!date) return kExitWrite;
    if (member != nullptr) return runVersion(*member, &*workspace, options, *date, writeFileAtomically, out, err);

    return runVersion(*project, nullptr, options, *date, writeFileAtomically, out, err);
}

// Runs `notch version` with --all or Project names: loads the Workspace, without
// a current Project, checks the names against its Members, then versions those
// or, without names, every Member that isn't private.
int runChosenVersions(const std::optional<std::filesystem::path> &file, const VersionRequest &request,
                      std::ostream &out, std::ostream &err) {
    const std::optional<Workspace> workspace = loadWorkspaceFrom(workspaceSearchStart(file), err);
    if (!workspace) return kExitProject;

    const ProjectSelection selection = selectProjects(request.names, workspace->projects);
    for (const std::string &problem : selection.problems) {
        err << "notch: " << problem << '\n';
    }

    if (!selection.problems.empty()) return kExitUsage;

    const std::optional<std::string> date = dateFor(err);
    if (!date) return kExitWrite;

    return runWorkspaceVersion(*workspace, selection.projects, request.options, *date, writeFileAtomically, out, err);
}

// Runs `notch version [--all] [--dry-run] [--json] [--release] [<project>...]`: checks
// args, then versions the current Project or, with --all or names, Projects of
// the Workspace.
int runVersionSubcommand(const std::optional<std::filesystem::path> &file, std::span<const std::string_view> args,
                         std::ostream &out, std::ostream &err) {
    const std::optional<VersionRequest> request = parseVersionRequest(args, err);
    if (!request) return kExitUsage;

    if (request->all || !request->names.empty()) return runChosenVersions(file, *request, out, err);

    return runProjectVersion(file, request->options, out, err);
}

}  // namespace

int run(std::span<const std::string_view> args, std::ostream &out, std::ostream &err) {
    std::optional<std::filesystem::path> file;
    std::size_t index = 0;

    for (; index < args.size(); ++index) {
        const std::string_view option = args[index];

        if (option == "--version" || option == "-V") {
            out << "notch " << kVersion << '\n';
            return kExitOk;
        }

        if (option == "--help" || option == "-h") {
            out << kUsage;
            return kExitOk;
        }

        if (option == "--file" || option == "-f") {
            if (file) return usageError("--file given more than once", err);
            if (index + 1 == args.size()) return usageError("--file needs a path", err);

            file = std::filesystem::path(args[++index]);
            continue;
        }

        break;
    }

    if (index == args.size()) {
        out << kUsage;
        return kExitOk;
    }

    const std::string_view subcommand = args[index];
    const std::span<const std::string_view> rest = args.subspan(index + 1);

    if (subcommand == "project") {
        if (!rest.empty()) return usageError("project takes no arguments, got '" + std::string(rest.front()) + "'", err);

        return runProject(file, out, err);
    }

    if (subcommand == "run") return runRun(file, rest, out, err);

    if (subcommand == "workspace") {
        if (!rest.empty()) return usageError("workspace takes no arguments, got '" + std::string(rest.front()) + "'", err);

        return runWorkspace(file, out, err);
    }

    if (subcommand == "version") return runVersionSubcommand(file, rest, out, err);

    return unknownArgument(subcommand, err);
}

}  // namespace notch
