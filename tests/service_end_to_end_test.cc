// End-to-end tests of Services, through the notch binary on real folders. The Steps use
// sh syntax, so nothing runs here when the Shell is cmd.exe. Tests in which notch has to
// stop a Service that goes on are for Unix only, as in parallel_run_services_test.cc.

#ifndef _WIN32
#include <errno.h>
#include <signal.h>
#include <sys/types.h>
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "notch/cli.h"
#include "notch/process.h"
#include "parallel_run_test_support.h"
#include "test_support.h"

#ifndef _WIN32
#include "running_notch_test_support.h"
#endif

namespace notch {
namespace {

using namespace std::chrono_literals;

using Lines = std::vector<std::string>;

// The ways to give the number of Jobs. A run that needs a Service goes the same way for each.
const Lines kEveryJobs = {"", "-j 1 ", "-j 2 "};

// A Project file for the Project name with the given [targets.*] tables.
std::string projectFile(std::string_view name, std::string_view targets) {
    return "[project]\nname = \"" + std::string(name) + "\"\nversion = \"1.0.0\"\n" + std::string(targets);
}

// The table of a Target with one Step, which may hold any quotes. more holds
// further lines of the table.
std::string target(const std::string &name, const std::string &step, const std::string &more = "") {
    return "[targets." + name + "]\ncommand = '''" + step + "'''\n" + more;
}

// The line of a table with the ready check, which may hold any quotes.
std::string ready(const std::string &check) {
    return "ready = '''" + check + "'''\n";
}

// The line of a table that gives a Target its Dependencies. entries is the list as TOML.
std::string needs(const std::string &entries) {
    return "depends_on = [" + entries + "]\n";
}

// The table of a Parallel Target. entries is the list as TOML.
std::string parallel(const std::string &name, const std::string &entries) {
    return "[targets." + name + "]\nparallel = [" + entries + "]\n";
}

// The lines of text that start with prefix, without it.
Lines linesAfter(const std::string &text, std::string_view prefix) {
    std::istringstream stream(text);
    Lines lines;
    for (std::string line; std::getline(stream, line);) {
        if (line.starts_with(prefix)) {
            lines.push_back(line.substr(prefix.size()));
        }
    }

    return lines;
}

// The first example of the spec and the README.
const std::string kSeedExample = R"([targets.mail]
command = "node dist/main.js"
ready = "curl -fsS http://127.0.0.1:3001/health"

[targets.seed]
command = "tsx src/dev/seed.ts"
depends_on = ["mail"]
)";

// Their example with a parallel list.
const std::string kBundlerExample = R"([targets.bundler]
command = ["rm -rf dist", "node esbuild.config.cjs --watch"]
ready = "test -f dist/server.js"

[targets.server]
command = "node --watch-path=dist dist/server.js"
depends_on = ["bundler"]

[targets.dev]
parallel = ["bundler", "server"]
)";

// Each test gets a Project folder in a TempDir. notch runs there with its stdout
// and stderr redirected into out.txt and err.txt.
class ServiceEndToEndTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (findShell().kind == ShellKind::kCmd) GTEST_SKIP() << "these Steps use sh syntax";
    }

    void writeProject(std::string_view targets) const { dir_.write("notch.toml", projectFile("demo", targets)); }

    // Runs a line of sh in folder, inside the TempDir, and returns its exit code.
    int runLine(const std::string &line, const std::filesystem::path &folder = {}) const {
        const StepResult result = runStep(findShell(), line, dir_.path() / folder, {});
        EXPECT_EQ(result.end, StepResult::End::kExited);

        return result.code;
    }

    // Runs notch with args in folder until it ends, and returns its exit code.
    int runBinary(const std::string &args, const std::filesystem::path &folder = {}) const {
        return runLine(kNotch + args + " > \"" + file("out.txt") + "\" 2> \"" + file("err.txt") + "\"", folder);
    }

    // The path of name in the TempDir, as sh takes it.
    std::string file(const std::string &name) const { return (dir_.path() / name).generic_string(); }

    std::string read(const std::string &name) const {
        std::ifstream stream(dir_.path() / name, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }

    bool exists(const std::string &name) const { return std::filesystem::exists(dir_.path() / name); }

    // Removes files that an earlier run in the same test left.
    void remove(const Lines &names) const {
        for (const std::string &name : names) {
            std::filesystem::remove(dir_.path() / name);
        }
    }

    std::string out() const { return read("out.txt"); }

    // notch writes some of its stderr in text mode, which ends lines with \r\n on
    // Windows.
    std::string err() const {
        std::string text = read("err.txt");
        std::erase(text, '\r');
        return text;
    }

    // What notch itself wrote, besides the echo lines.
    Lines notices() const { return linesAfter(err(), "notch: "); }

    // The names of the Targets whose Steps were echoed, one for each Step, in order.
    Lines echoedNames() const {
        Lines names;
        for (const std::string &line : linesAfter(err(), "> ")) {
            names.push_back(line.substr(0, line.find(':')));
        }

        return names;
    }

    inline static const std::string kNotch = "\"" + std::string(NOTCH_BINARY) + "\" ";

    TempDir dir_;
};

// Project file

TEST_F(ServiceEndToEndTest, TheExamplesOfTheSpecAndTheReadmeLoad) {
    writeProject(kSeedExample + "\n" + kBundlerExample);

    const int code = runBinary("project");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(err(), "");
    for (const std::string name : {"mail", "seed", "bundler", "server", "dev"}) {
        EXPECT_NE(out().find("\n  " + name), std::string::npos) << name << '\n'
                                                                << out();
    }
}

TEST_F(ServiceEndToEndTest, AProblemWithAServiceHasItsPositionAndExit3) {
    writeProject("[targets.mail]\ncommand = \"x\"\nready = \"x\"\nready_timeout = 0\n");

    const int code = runBinary("run mail");

    EXPECT_EQ(code, kExitProject);
    EXPECT_TRUE(err().ends_with("notch.toml:7:17: ready_timeout must be a whole number of seconds from 1 to 86400\n")) << err();
}

// Runs without a Service that goes on

TEST_F(ServiceEndToEndTest, AServiceAloneIsConnectedToNotchsStdioAndIsNotChecked) {
    writeProject(target("mail", "cat; exit $(cat code.txt)", ready("touch checked.txt")));

    for (const int expected : {0, 3}) {
        dir_.write("code.txt", std::to_string(expected));

        const int code = runLine("echo typed | " + kNotch + "run mail > out.txt 2> err.txt");

        EXPECT_EQ(code, expected == 0 ? kExitOk : kExitTargetFailed);
        EXPECT_EQ(out(), "typed\n");
        EXPECT_EQ(linesAfter(err(), "> "), Lines{"mail: cat; exit $(cat code.txt)"});
        EXPECT_EQ(notices(), expected == 0 ? Lines{} : Lines{"target 'mail' failed: step 1 exited with 3"});
        EXPECT_FALSE(exists("checked.txt"));
    }
}

TEST_F(ServiceEndToEndTest, ARunThatAServiceWouldKeepFromGoingOnIsRefused) {
    const std::string mark = "echo x >> \"" + file("ran.txt") + "\"";
    dir_.write("notch-workspace.toml", "[workspace]\nmembers = [\"api\", \"web\"]\n");
    dir_.write("api/notch.toml", projectFile("api", target("serve", mark, ready("true")) + target("api", mark, ready("true")) +
                                                            target("web", mark, ready("true")) + target("test", mark) + target("build", mark)));
    dir_.write("web/notch.toml", projectFile("web", target("serve", mark, ready("true"))));

    struct Case {
        std::string args;
        std::string service;
        std::string next;
    };
    const std::vector<Case> refused = {
            {"run api web", "api", "web"},
            {"run api test", "api", "test"},
            {"run --all serve", "api/serve", "web/serve"},
    };
    for (const Case &tested : refused) {
        EXPECT_EQ(runBinary(tested.args, "api"), kExitUsage) << tested.args;
        EXPECT_EQ(err(), "notch: service '" + tested.service + "' keeps running, so '" + tested.next + "' would never start: use -j, or list both in 'parallel'\n");
        EXPECT_EQ(out(), "");
        EXPECT_FALSE(exists("ran.txt")) << tested.args;
    }

    for (const std::string args : {"run build api", "run -j 2 api web", "run -j 2 --all serve"}) {
        EXPECT_EQ(runBinary(args, "api"), kExitOk) << args << '\n'
                                                   << err();
        EXPECT_EQ(notices(), Lines{}) << args;
        EXPECT_EQ(read("ran.txt"), "x\nx\n") << args;
        remove({"ran.txt"});
    }
}

TEST_F(ServiceEndToEndTest, AServiceThatEndsBeforeItIsReadyFailsTheRunAtOnce) {
    for (const std::string &jobs : kEveryJobs) {
        for (const int step_code : {0, 3}) {
            SCOPED_TRACE(jobs + std::to_string(step_code));
            writeProject(target("mail", "exit " + std::to_string(step_code), ready("false")) + target("seed", "touch seed.txt", needs("\"mail\"")));
            const auto start = std::chrono::steady_clock::now();

            const int code = runBinary("run " + jobs + "seed");

            EXPECT_EQ(code, kExitTargetFailed);
            // Long before the time limit of 60 seconds.
            EXPECT_LT(std::chrono::steady_clock::now() - start, 30s);
            EXPECT_EQ(notices(), Lines{step_code == 0 ? "target 'mail' failed: it ended while other targets need it" : "target 'mail' failed: step 1 exited with 3"});
            EXPECT_FALSE(exists("seed.txt"));
        }
    }
}

TEST_F(ServiceEndToEndTest, AServiceThatCannotStartFailsTheRun) {
    writeProject(target("mail", "true", ready("true") + "cwd = \"missing\"\n") + target("seed", "touch seed.txt", needs("\"mail\"")));

    const int code = runBinary("run seed");

    EXPECT_EQ(code, kExitTargetFailed);
    ASSERT_EQ(notices().size(), 1U) << err();
    EXPECT_TRUE(notices().front().starts_with("target 'mail' failed: cannot run step 1: ")) << err();
    EXPECT_FALSE(exists("seed.txt"));
}

TEST_F(ServiceEndToEndTest, KeepGoingSkipsWhatDependsOnAFailedServiceAndRunsTheRest) {
    writeProject(
            target("mail", "exit 3", ready("false")) + target("seed", "touch never.txt", needs("\"mail\"")) +
            target("report", "touch never.txt", needs("\"seed\"")) + target("other", "touch other.txt"));

    for (const std::string &jobs : kEveryJobs) {
        SCOPED_TRACE(jobs);
        remove({"other.txt"});

        const int code = runBinary("run --keep-going " + jobs + "report other");

        EXPECT_EQ(code, kExitTargetFailed);
        EXPECT_EQ(notices(), (Lines{"target 'mail' failed: step 1 exited with 3", "failed: 'mail'", "skipped: 'seed', 'report'"}));
        EXPECT_TRUE(exists("other.txt"));
        EXPECT_FALSE(exists("never.txt"));
    }
}

#ifndef _WIN32

// Services that go on

// A Step of a Service that writes its process id in <name>.pid and a line in <name>.runs,
// and goes on until it is stopped.
std::string serve(const std::string &name) {
    return "echo $$ > " + name + ".pid; echo x >> " + name + ".runs; " + kIdle;
}

// A ready check for serve that leaves <name>.passed when it passes.
std::string whenServing(const std::string &name) {
    return ready("[ -f " + name + ".runs ] && touch " + name + ".passed");
}

// A Step that fails unless the ready check of the Service name passed and it still runs.
std::string usesService(const std::string &name) {
    return "[ -f " + name + ".passed ] && kill -0 $(cat " + name + ".pid)";
}

// A command for a ready check of which only the first run does step, which exits. Each later
// one goes on without output until it is stopped, so at the time limit the first is the last
// that has something to show. The process id of the latest is in check.pid.
std::string onlyFirstCheck(const std::string &step) {
    return "echo $$ > check.pid; [ ! -f checked.txt ] || exec sleep 60; touch checked.txt; " + step;
}

// Whether output is that of the seed example when mail isn't ready in time. A check that was
// about to exit at that moment is shown as still running, with what it wrote.
bool isSeedExampleNotReadyInTime(const std::string &output) {
    const auto shows = [&](const std::string &how_the_check_ended) {
        // A Shell may add that its program was terminated.
        return output.starts_with(
                "> mail: node dist/main.js\n"
                "notch: target 'mail' failed: not ready after 2 seconds\n"
                "notch: the last ready check of 'mail' " +
                how_the_check_ended +
                "\n"
                "mail | curl: (7) Failed to connect to 127.0.0.1 port 3001\n");
    };

    return shows("exited with 7") || shows("was still running");
}

// The Steps and checks of these tests write their process ids in *.pid files. After
// each test, none of those may be left, however notch ended.
class RunningServiceEndToEndTest : public ServiceEndToEndTest {
protected:
    void TearDown() override {
        for (const std::filesystem::directory_entry &entry : std::filesystem::recursive_directory_iterator(dir_.path())) {
            pid_t pid = 0;
            // One that was killed while it wrote its id has no id there.
            if (entry.path().extension() != ".pid" || !(std::ifstream(entry.path()) >> pid)) continue;

            EXPECT_TRUE(eventually([&] { return kill(pid, 0) != 0 && errno == ESRCH; })) << entry.path().filename() << " still runs";
        }
    }

    // Puts programs called node, curl and tsx in bin/, which do what those in the
    // examples would do, without a network. The server is ready a moment after its line,
    // so that notch has shown that line before anything else runs.
    void writeToolsOfTheExamples() const {
        writeTool("node",
                  "echo $$ > \"node.$$.pid\"\n"
                  "case \"$*\" in\n"
                  "'dist/main.js') echo 'listening on :3001'; sleep 0.2; touch listening.txt ;;\n"
                  "'esbuild.config.cjs --watch') [ ! -d dist ] || exit 9; mkdir dist; echo built > dist/server.js ;;\n"
                  "'--watch-path=dist dist/server.js') [ \"$(cat dist/server.js)\" = built ] || exit 9; echo serving; [ ! -f end.txt ] || exit 0 ;;\n"
                  "*) exit 9 ;;\n"
                  "esac\n"
                  "exec sleep 60\n");
        writeTool("curl",
                  "[ \"$*\" = '-fsS http://127.0.0.1:3001/health' ] || exit 9\n"
                  "[ ! -f listening.txt ] || exit 0\n"
                  "echo 'curl: (7) Failed to connect to 127.0.0.1 port 3001' >&2\n"
                  "exit 7\n");
        writeTool("tsx", "[ -f listening.txt ] && [ \"$*\" = src/dev/seed.ts ] && echo '40 rows added'\n");
    }

    void writeTool(const std::string &name, const std::string &script) const {
        const std::filesystem::path tool = dir_.write("bin/" + name, "#!/bin/sh\n" + script);
        std::filesystem::permissions(tool, std::filesystem::perms::owner_all);
    }

    void waitForText(const std::string &name) const {
        ASSERT_TRUE(eventually([&] { return !read(name).empty(); })) << name << '\n'
                                                                     << err();
    }

    // The line of sh that becomes notch with args.
    static std::string lineFor(const std::string &args) { return "exec " + kNotch + args + " > out.txt 2> err.txt < /dev/null"; }

    // Goes before notch, so that it finds the programs in bin/ first.
    inline static const std::string kWithTools = "PATH=\"$PWD/bin:$PATH\"; export PATH; ";
};

// The examples of the spec and the README

TEST_F(RunningServiceEndToEndTest, TheSeedExampleGivesTheOutputThatIsShown) {
    writeToolsOfTheExamples();
    writeProject(kSeedExample);

    const int code = runLine(kWithTools + kNotch + "run seed > out.txt 2>&1");

    EXPECT_EQ(code, kExitOk);
    // A Shell may add that its program was terminated.
    EXPECT_TRUE(out().starts_with(
            "> mail: node dist/main.js\n"
            "mail | listening on :3001\n"
            "> seed: tsx src/dev/seed.ts\n"
            "seed | 40 rows added\n"))
            << out();
    EXPECT_EQ(linesAfter(out(), "notch: "), Lines{});
}

TEST_F(RunningServiceEndToEndTest, TheSeedExampleShowsTheLastCheckWhenItIsNotReadyInTime) {
    writeToolsOfTheExamples();
    writeTool("node", "echo $$ > node.pid; exec sleep 60\n");
    writeProject("[targets.mail]\nready_timeout = 2\n" + kSeedExample.substr(kSeedExample.find('\n') + 1));

    const int code = runLine(kWithTools + kNotch + "run seed > out.txt 2>&1");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_TRUE(isSeedExampleNotReadyInTime(out())) << out();

    // The comparison takes both ways in which the check can be shown, and no other.
    const auto with_check = [](const std::string &how_it_ended) {
        return "> mail: node dist/main.js\n"
               "notch: target 'mail' failed: not ready after 2 seconds\n"
               "notch: the last ready check of 'mail' " +
               how_it_ended + "\nmail | curl: (7) Failed to connect to 127.0.0.1 port 3001\n";
    };
    EXPECT_TRUE(isSeedExampleNotReadyInTime(with_check("exited with 7")));
    EXPECT_TRUE(isSeedExampleNotReadyInTime(with_check("was still running")));
    EXPECT_FALSE(isSeedExampleNotReadyInTime(with_check("exited with 9")));
}

TEST_F(RunningServiceEndToEndTest, TheReadmeExampleOfARefusalHasTheTwoWaysOutThatItNames) {
    writeToolsOfTheExamples();
    // Ends the run by its failure, since mail goes on.
    writeProject(kSeedExample + target("test", waitFor("listening.txt") + "; exit 3") + parallel("both", "\"mail\", \"test\""));

    EXPECT_EQ(runLine(kWithTools + kNotch + "run mail test > out.txt 2> err.txt"), kExitUsage);
    EXPECT_EQ(err(), "notch: service 'mail' keeps running, so 'test' would never start: use -j, or list both in 'parallel'\n");

    for (const std::string args : {"run -j 2 mail test", "run both"}) {
        remove({"listening.txt"});

        EXPECT_EQ(runLine(kWithTools + kNotch + args + " > out.txt 2> err.txt"), kExitTargetFailed) << args;
        EXPECT_EQ(notices(), (Lines{"target 'test' failed: step 1 exited with 3", "stopping 'mail'"})) << args;
    }
}

TEST_F(RunningServiceEndToEndTest, TheBundlerExampleEndsWhenItsServerDoes) {
    writeToolsOfTheExamples();
    writeProject(kBundlerExample);
    dir_.write("dist/server.js", "old\n");
    dir_.write("end.txt", "");

    const int code = runLine(kWithTools + kNotch + "run dev > out.txt 2> err.txt");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(out(), "server  | serving\n");
    EXPECT_EQ(echoedNames(), (Lines{"bundler", "bundler", "server"}));
    EXPECT_EQ(notices(), Lines{});
}

TEST_F(RunningServiceEndToEndTest, CtrlCStopsBothOfTheBundlerExample) {
    writeToolsOfTheExamples();
    writeProject(kBundlerExample);
    RunningNotch notch(kWithTools + lineFor("run dev"), dir_.path());
    waitForText("out.txt");

    notch.send(SIGINT);

    EXPECT_EQ(notch.wait(), kExitInterrupted);
    EXPECT_EQ(out(), "server  | serving\n");
    EXPECT_EQ(notices(), Lines{"interrupted"});
}

// Waiting

TEST_F(RunningServiceEndToEndTest, WhatDependsOnAServiceStartsAfterItsCheckPassedAndSharesIt) {
    writeProject(
            target("mail", serve("mail"), whenServing("mail")) + target("seed", usesService("mail") + " && touch seed.txt", needs("\"mail\"")) +
            target("test", usesService("mail") + " && touch test.txt", needs("\"mail\"")));

    for (const std::string &jobs : kEveryJobs) {
        for (const std::string targets : {"seed test", "mail seed test"}) {
            SCOPED_TRACE(jobs + targets);
            remove({"mail.passed", "mail.runs", "seed.txt", "test.txt"});

            const int code = runBinary("run " + jobs + targets);

            EXPECT_EQ(code, kExitOk) << err();
            EXPECT_EQ(notices(), Lines{});
            EXPECT_EQ(read("mail.runs"), "x\n");
            EXPECT_TRUE(exists("seed.txt"));
            EXPECT_TRUE(exists("test.txt"));
        }
    }
}

TEST_F(RunningServiceEndToEndTest, ACheckThatFailsTwiceRunsThreeTimesAndNotAfterThat) {
    writeProject(
            target("mail", serve("mail"), ready("echo x >> checks.txt; [ $(wc -l < checks.txt) -ge 3 ]")) +
            target("seed", "cp checks.txt before.txt; sleep 0.8", needs("\"mail\"")));

    const int code = runBinary("run seed");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(read("before.txt"), "x\nx\nx\n");
    EXPECT_EQ(read("checks.txt"), "x\nx\nx\n");
}

TEST_F(RunningServiceEndToEndTest, AnOldFileThatTheFirstStepRemovesDoesNotMakeTheServiceReady) {
    dir_.write("bundle.js", "old\n");
    writeProject(
            "[targets.bundler]\ncommand = [\"sleep 0.5; rm bundle.js\", '''echo $$ > bundler.pid; sleep 0.3; echo new > bundle.js; " + kIdle + "''']\n" +
            ready("test -s bundle.js") + target("server", "cp bundle.js served.txt", needs("\"bundler\"")));

    const int code = runBinary("run server");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(read("served.txt"), "new\n");
}

TEST_F(RunningServiceEndToEndTest, TheCheckHasTheFolderAndEnvOfItsServiceAndIsNotShown) {
    dir_.mkdir("sub");
    writeProject(
            target("mail", serve("mail"),
                   ready("echo noise; echo noise >&2; [ -f mail.runs ] && [ \"$PORT\" = 3001 ] && touch checked.txt") +
                           "cwd = \"sub\"\nenv = { PORT = \"3001\" }\n") +
            target("seed", "true", needs("\"mail\"")));

    const int code = runBinary("run seed");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_TRUE(exists("sub/checked.txt"));
    EXPECT_EQ(out(), "");
    EXPECT_EQ(err().find("noise"), std::string::npos) << err();
    EXPECT_EQ(echoedNames(), (Lines{"mail", "seed"}));
}

TEST_F(RunningServiceEndToEndTest, ACheckThatReadsStdinGetsNeitherInputNorItsEnd) {
    writeProject(
            target("mail", serve("mail"), ready("echo $$ > check.pid; cat > got.txt; touch ended.txt") + "ready_timeout = 2\n") +
            target("seed", "true", needs("\"mail\"")));

    const int code = runLine("echo typed | " + kNotch + "run seed > out.txt 2> err.txt");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(notices(), (Lines{"target 'mail' failed: not ready after 2 seconds", "the last ready check of 'mail' was still running"}));
    EXPECT_EQ(read("got.txt"), "");
    EXPECT_FALSE(exists("ended.txt"));
}

TEST_F(RunningServiceEndToEndTest, AServiceStartsAfterTheServiceThatItDependsOnIsReady) {
    writeProject(
            target("db", serve("db"), whenServing("db")) +
            target("mail", usesService("db") + " || exit 9; " + serve("mail"), whenServing("mail") + needs("\"db\"")) +
            target("seed", usesService("db") + " && " + usesService("mail"), needs("\"mail\"")));

    for (const std::string &jobs : kEveryJobs) {
        remove({"db.runs", "db.passed", "mail.runs", "mail.passed"});

        EXPECT_EQ(runBinary("run " + jobs + "seed"), kExitOk) << jobs << err();
    }
}

TEST_F(RunningServiceEndToEndTest, WhatDependsOnAParallelTargetStartsWhenBothItsServicesAreReady) {
    // web gets ready after api, for certain.
    writeProject(
            target("api", serve("api"), whenServing("api")) + target("web", waitFor("api.passed") + " || exit 9; " + serve("web"), whenServing("web")) +
            parallel("dev", "\"api\", \"web\"") + target("e2e", usesService("api") + " && " + usesService("web"), needs("\"dev\"")));

    for (const std::string &jobs : kEveryJobs) {
        remove({"api.runs", "api.passed", "web.runs", "web.passed"});

        EXPECT_EQ(runBinary("run " + jobs + "e2e"), kExitOk) << jobs << err();
    }
}

TEST_F(RunningServiceEndToEndTest, AServiceInAnotherProjectHasQualifiedNamesInEveryLine) {
    dir_.write("notch-workspace.toml", "[workspace]\nmembers = [\"app\", \"api\"]\n");
    dir_.write("app/notch.toml", projectFile("app", target("seed", "[ -f ../api/serve.passed ] && echo added", needs("\"api/serve\""))));
    const std::string step = "echo up; sleep 0.2; " + serve("serve");
    dir_.write("api/notch.toml", projectFile("api", target("serve", step, whenServing("serve"))));

    EXPECT_EQ(runBinary("run seed", "app"), kExitOk) << err();
    EXPECT_EQ(out(), "api/serve | up\napp/seed  | added\n");
    EXPECT_EQ(linesAfter(err(), "> "), (Lines{"api/serve: " + step, "app/seed: [ -f ../api/serve.passed ] && echo added"}));
    EXPECT_EQ(notices(), Lines{});

    dir_.write("api/notch.toml", projectFile("api", target("serve", step, ready(onlyFirstCheck("echo no; exit 7")) + "ready_timeout = 2\n")));

    EXPECT_EQ(runBinary("run --keep-going seed", "app"), kExitTargetFailed);
    EXPECT_EQ(notices(), (Lines{
                                 "target 'api/serve' failed: not ready after 2 seconds",
                                 "the last ready check of 'api/serve' exited with 7",
                                 "failed: 'api/serve'",
                                 "skipped: 'app/seed'",
                         }));
    EXPECT_EQ(linesAfter(err(), "api/serve | no").size(), 1U) << err();
    EXPECT_NE(read("api/check.pid"), "");
}

// Running

TEST_F(RunningServiceEndToEndTest, WithoutJobsEveryLineHasANameAndOnlyServicesRunNextToATarget) {
    const std::string count = kCountRunning + "; sleep 0.2; echo out; echo err >&2";
    writeProject(
            target("other", whileRunning("other", count)) + target("mail", "echo up; sleep 0.2; " + serve("mail"), whenServing("mail")) +
            target("a", whileRunning("a", count), needs("\"mail\"")) + target("b", whileRunning("b", count), needs("\"mail\"")));

    for (const std::string jobs : {"", "-j 1 "}) {
        SCOPED_TRACE(jobs);
        remove({"counts.txt", "mail.runs", "mail.passed"});

        const int code = runBinary("run " + jobs + "other a b");

        EXPECT_EQ(code, kExitOk) << err();
        EXPECT_EQ(out(), "other | out\nmail  | up\na     | out\nb     | out\n");
        EXPECT_EQ(linesAfter(err(), "other | "), Lines{"err"});
        EXPECT_EQ(linesAfter(err(), "a     | "), Lines{"err"});
        EXPECT_EQ(linesAfter(err(), "b     | "), Lines{"err"});
        EXPECT_EQ(echoedNames(), (Lines{"other", "mail", "a", "b"}));
        EXPECT_EQ(read("counts.txt"), "1\n1\n1\n");
    }
}

TEST_F(RunningServiceEndToEndTest, AReadyServiceLeavesBothJobsToOthers) {
    writeProject(
            target("mail", serve("mail"), whenServing("mail")) + target("a", "touch a.txt; " + waitFor("b.txt"), needs("\"mail\"")) +
            target("b", "touch b.txt; " + waitFor("a.txt"), needs("\"mail\"")));

    const int code = runBinary("run -j 2 a b");

    EXPECT_EQ(code, kExitOk) << err();
}

TEST_F(RunningServiceEndToEndTest, AServiceTakesAJobUntilItIsReady) {
    // mail counts as running until it is ready, which it only is once b has ended.
    const std::string count = waitFor("run.mail") + " || exit 9; " + kCountRunning + "; sleep 0.3; " + kCountRunning;
    writeProject(
            target("mail", "touch run.mail; " + serve("mail"), ready("[ -f b.done ] && rm run.mail")) + target("seed", "touch seed.txt", needs("\"mail\"")) +
            target("a", whileRunning("a", count)) + target("b", whileRunning("b", count) + "; touch b.done"));

    const int code = runBinary("run -j 2 seed a b");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(read("counts.txt"), "2\n2\n2\n2\n");
    EXPECT_TRUE(exists("seed.txt"));
}

TEST_F(RunningServiceEndToEndTest, WhatDependsOnAServiceRunsAgainWithoutChangedInputs) {
    dir_.write("in.txt", "1");
    writeProject(
            target("mail", serve("mail"), whenServing("mail")) + target("lint", "echo x >> lint.runs", "inputs = [\"in.txt\"]\n") +
            target("seed", "echo x >> seed.runs", "inputs = [\"in.txt\"]\n" + needs("\"mail\"")));

    EXPECT_EQ(runBinary("run lint seed"), kExitOk) << err();
    EXPECT_EQ(runBinary("run lint seed"), kExitOk) << err();

    EXPECT_EQ(read("lint.runs"), "x\n");
    EXPECT_EQ(read("seed.runs"), "x\nx\n");
}

// Failure

TEST_F(RunningServiceEndToEndTest, AReadyServiceThatEndsWhileItIsNeededStopsWhatNeedsIt) {
    for (const int step_code : {0, 3}) {
        SCOPED_TRACE(step_code);
        remove({"mail.txt", "seeding.txt"});
        writeProject(
                target("mail", "touch mail.txt; " + waitFor("seeding.txt") + "; exit " + std::to_string(step_code), ready("test -f mail.txt")) +
                target("seed", "echo $$ > seed.pid; touch seeding.txt; " + kIdle + "; touch never.txt", needs("\"mail\"")));

        const int code = runBinary("run seed");

        EXPECT_EQ(code, kExitTargetFailed);
        EXPECT_EQ(notices(), (Lines{step_code == 0 ? "target 'mail' failed: it ended while other targets need it" : "target 'mail' failed: step 1 exited with 3",
                                    "stopping 'seed'"}));
        EXPECT_FALSE(exists("never.txt"));
    }
}

TEST_F(RunningServiceEndToEndTest, AServiceThatCrashesWhenNothingNeedsItAnyMoreChangesNothing) {
    // Once after_seed runs, notch knows that seed has ended.
    writeProject(
            target("mail", "echo $$ > mail.pid; touch mail.txt; " + waitFor("after_seed.txt") + "; touch crashing.txt; exit 3", ready("test -f mail.txt")) +
            target("seed", "true", needs("\"mail\"")) + target("after_seed", "touch after_seed.txt", needs("\"seed\"")) +
            target("other", waitFor("crashing.txt") + " && sleep 0.5 && touch other.txt"));

    const int code = runBinary("run -j 2 after_seed other");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(notices(), Lines{});
    EXPECT_TRUE(exists("crashing.txt"));
    EXPECT_TRUE(exists("other.txt"));
}

TEST_F(RunningServiceEndToEndTest, AServiceThatIsNeverReadyFailsAfterItsTimeLimitWithItsLastCheck) {
    writeProject(
            target("mail", serve("mail"), ready(onlyFirstCheck("echo why >&2; echo no; exit 7")) + "ready_timeout = 2\n") +
            target("seed", "touch seed.txt", needs("\"mail\"")) + target("other", "echo $$ > other.pid; " + kIdle));
    const auto start = std::chrono::steady_clock::now();

    const int code = runBinary("run -j 2 seed other");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_GE(std::chrono::steady_clock::now() - start, 2s);
    EXPECT_NE(err().find("notch: target 'mail' failed: not ready after 2 seconds\n"
                         "notch: the last ready check of 'mail' exited with 7\n"
                         "mail  | no\n"
                         "mail  | why\n"
                         "notch: stopping 'other'\n"),
              std::string::npos)
            << err();
    EXPECT_EQ(out(), "");
    EXPECT_FALSE(exists("seed.txt"));
    EXPECT_NE(read("check.pid"), "");
}

TEST_F(RunningServiceEndToEndTest, ACheckKilledByASignalIsShownAsSuch) {
    writeProject(target("mail", serve("mail"), ready("kill -KILL $$") + "ready_timeout = 2\n") + target("seed", "true", needs("\"mail\"")));

    EXPECT_EQ(runBinary("run seed"), kExitTargetFailed);
    EXPECT_EQ(notices(), (Lines{"target 'mail' failed: not ready after 2 seconds", "the last ready check of 'mail' was killed by signal 9"}));
}

TEST_F(RunningServiceEndToEndTest, AHangingCheckDoesNotExtendTheTimeLimit) {
    writeProject(
            target("mail", serve("mail"), ready("trap '' INT TERM; echo $$ > check.pid; echo hanging; " + kIdle) + "ready_timeout = 2\n") +
            target("seed", "true", needs("\"mail\"")));
    const auto start = std::chrono::steady_clock::now();

    const int code = runBinary("run seed");

    EXPECT_EQ(code, kExitTargetFailed);
    // The check would go on for a minute.
    EXPECT_LT(std::chrono::steady_clock::now() - start, 30s);
    EXPECT_NE(err().find("notch: target 'mail' failed: not ready after 2 seconds\n"
                         "notch: the last ready check of 'mail' was still running\n"
                         "mail | hanging\n"),
              std::string::npos)
            << err();
    EXPECT_NE(read("check.pid"), "");
}

TEST_F(RunningServiceEndToEndTest, ASlowFirstStepDoesNotCountTowardsTheTimeLimit) {
    writeProject(
            "[targets.mail]\ncommand = [\"sleep 4\", '''" + serve("mail") + "''']\nready_timeout = 3\n" + whenServing("mail") +
            target("seed", usesService("mail"), needs("\"mail\"")));

    const int code = runBinary("run seed");

    EXPECT_EQ(code, kExitOk) << err();
}

TEST_F(RunningServiceEndToEndTest, ACheckThatCannotStartFailsItsService) {
    dir_.mkdir("sub");
    writeProject(
            target("mail", "echo $$ > ../mail.pid; cd ..; rmdir sub; " + kIdle, ready("false") + "cwd = \"sub\"\n") +
            target("seed", "touch seed.txt", needs("\"mail\"")));

    const int code = runBinary("run seed");

    EXPECT_EQ(code, kExitTargetFailed);
    ASSERT_EQ(notices().size(), 1U) << err();
    EXPECT_TRUE(notices().front().starts_with("target 'mail' failed: cannot run its ready check: ")) << err();
    EXPECT_FALSE(exists("seed.txt"));
}

TEST_F(RunningServiceEndToEndTest, TheStoppingLineNamesTheServiceOfATargetThatFails) {
    writeProject(target("mail", serve("mail"), whenServing("mail")) + target("seed", "exit 3", needs("\"mail\"")));

    for (const std::string &jobs : kEveryJobs) {
        remove({"mail.runs", "mail.passed"});

        EXPECT_EQ(runBinary("run " + jobs + "seed"), kExitTargetFailed) << jobs;
        EXPECT_EQ(notices(), (Lines{"target 'seed' failed: step 1 exited with 3", "stopping 'mail'"})) << jobs;
    }
}

// Stopping

// A Step or a check that creates <name>.txt once it waits for a child that goes on, and
// both have written their process ids. Ctrl-C ends the child, which isn't in the background,
// where it would ignore that. The Shell then ends too, also when it missed the Ctrl-C itself,
// as bash 3.2 can. So nothing here needs a trap, and no other program runs once the file is there.
std::string withChild(const std::string &name) {
    return "echo $$ > " + name + ".pid; sh -c 'echo $$ > " + name + "-child.pid; : > " + name + ".txt; exec sleep 60'; exit 5";
}

TEST_F(RunningServiceEndToEndTest, ASignalWhileNotchWaitsForAServiceStopsItAndItsCheck) {
    writeProject(target("mail", withChild("mail"), ready(withChild("check"))) + target("seed", "touch seed.txt", needs("\"mail\"")));

    for (const int signal : {SIGINT, SIGTERM}) {
        SCOPED_TRACE(signal);
        remove({"mail.txt", "check.txt"});
        RunningNotch notch(lineFor("run seed"), dir_.path());
        ASSERT_TRUE(eventually([&] { return exists("mail.txt") && exists("check.txt"); })) << err();

        notch.send(signal);

        EXPECT_EQ(notch.wait(), signal == SIGINT ? kExitInterrupted : -SIGTERM);
        EXPECT_EQ(notices(), signal == SIGINT ? Lines{"interrupted"} : Lines{});
        EXPECT_FALSE(exists("seed.txt"));
        TearDown();
    }
}

TEST_F(RunningServiceEndToEndTest, ASignalWhileAServiceIsUsedStopsEverything) {
    writeProject(target("mail", withChild("mail"), ready("test -f mail.txt")) + target("seed", withChild("seed"), needs("\"mail\"")));

    for (const int signal : {SIGINT, SIGTERM}) {
        SCOPED_TRACE(signal);
        remove({"mail.txt", "seed.txt"});
        RunningNotch notch(lineFor("run seed"), dir_.path());
        ASSERT_TRUE(eventually([&] { return exists("seed.txt"); })) << err();

        notch.send(signal);

        EXPECT_EQ(notch.wait(), signal == SIGINT ? kExitInterrupted : -SIGTERM);
        EXPECT_EQ(notices(), signal == SIGINT ? Lines{"interrupted"} : Lines{});
        TearDown();
    }
}

TEST_F(RunningServiceEndToEndTest, AfterSuccessAndFailureNoChildOfAServiceIsLeft) {
    for (const int step_code : {0, 3}) {
        remove({"mail.txt"});
        writeProject(target("mail", withChild("mail"), ready("test -f mail.txt")) + target("seed", "exit " + std::to_string(step_code), needs("\"mail\"")));

        EXPECT_EQ(runBinary("run seed"), step_code == 0 ? kExitOk : kExitTargetFailed) << err();
        EXPECT_NE(read("mail-child.pid"), "");
        TearDown();
    }
}

TEST_F(RunningServiceEndToEndTest, HowAServiceEndsWhenItIsStoppedAfterSuccessDoesNotCount) {
    writeProject(
            target("mail", kSilent + "trap 'echo bye; exit 1' TERM; echo $$ > mail.pid; touch mail.txt; " + kIdle, ready("test -f mail.txt")) +
            target("seed", "true", needs("\"mail\"")));

    const int code = runBinary("run seed");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(out(), "mail | bye\n");
    EXPECT_EQ(notices(), Lines{});
}

TEST_F(RunningServiceEndToEndTest, AServiceThatIgnoresTheRequestToStopIsKilledAfter5Seconds) {
    writeProject(
            target("mail", "trap '' INT TERM; echo $$ > mail.pid; touch mail.txt; " + kIdle, ready("test -f mail.txt")) +
            target("seed", "true", needs("\"mail\"")));
    const auto start = std::chrono::steady_clock::now();

    const int code = runBinary("run seed");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_GE(std::chrono::steady_clock::now() - start, 5s);
    EXPECT_EQ(notices(), Lines{"killed 'mail': still running after 5 seconds"});
}

TEST_F(RunningServiceEndToEndTest, WhatACheckLeavesBehindIsGoneBeforeTheNextOne) {
    // A killed process gets a moment to disappear.
    writeProject(
            target("mail", serve("mail"),
                   ready("if [ -f left.pid ]; then n=0; while kill -0 $(cat left.pid) && [ $n -lt 200 ]; do sleep 0.05; n=$((n+1)); done; "
                         "[ $n -lt 200 ] || touch alive.txt; exit 0; fi; sleep 60 & echo $! > left.pid; exit 1")) +
            target("seed", "true", needs("\"mail\"")));

    const int code = runBinary("run seed");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_NE(read("left.pid"), "");
    EXPECT_FALSE(exists("alive.txt"));
}

#ifdef __linux__
TEST_F(RunningServiceEndToEndTest, EndedChecksLeaveNoZombiesWhileTheRunGoesOn) {
    // Writes the state of every child of notch, which is the parent of this Shell.
    const std::string list_children =
            "for stat in /proc/[0-9]*/stat; do line=; read -r line 2>/dev/null < $stat || continue; set -- ${line##*) }; "
            "[ \"$2\" != $PPID ] || echo $1 >> children.txt; done; true";
    writeProject(
            target("mail", serve("mail"), ready("echo x >> checks.txt; [ $(wc -l < checks.txt) -ge 6 ]")) +
            target("seed", "exec 2>/dev/null; " + list_children, needs("\"mail\"")));

    const int code = runBinary("run seed");

    EXPECT_EQ(code, kExitOk) << err();
    const Lines states = linesAfter(read("children.txt"), "");
    // The Shells of mail and seed.
    EXPECT_EQ(states.size(), 2U) << read("children.txt");
    EXPECT_EQ(std::count(states.begin(), states.end(), "Z"), 0);
}
#endif

#endif

}  // namespace
}  // namespace notch
