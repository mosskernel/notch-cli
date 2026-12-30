#ifndef NOTCH_TESTS_END_TO_END_TEST_SUPPORT_H_
#define NOTCH_TESTS_END_TO_END_TEST_SUPPORT_H_

// Header-only helpers for the end-to-end tests that run Targets through the built notch:
// the text of Project files, and a fixture. Steps are in parallel_run_test_support.h.

#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "notch/process.h"
#include "test_support.h"

#ifndef _WIN32
#include "running_notch_test_support.h"
#endif

namespace notch {

using Lines = std::vector<std::string>;

// A Project file for the Project name with the given [targets.*] tables.
inline std::string projectFile(std::string_view name, std::string_view targets) {
    return "[project]\nname = \"" + std::string(name) + "\"\nversion = \"1.0.0\"\n" + std::string(targets);
}

// The table of a Target with one Step, which may hold any quotes. more holds
// further lines of the table.
inline std::string target(const std::string &name, const std::string &step, const std::string &more = "") {
    return "[targets.\"" + name + "\"]\ncommand = '''" + step + "'''\n" + more;
}

// The line of a table that gives a Target its Dependencies. entries is the list as TOML.
inline std::string needs(const std::string &entries) {
    return "depends_on = [" + entries + "]\n";
}

// The table of a Parallel Target. entries is the list as TOML.
inline std::string parallel(const std::string &name, const std::string &entries) {
    return "[targets." + name + "]\nparallel = [" + entries + "]\n";
}

// The lines of text that start with prefix, without it.
inline Lines linesAfter(const std::string &text, std::string_view prefix) {
    std::istringstream stream(text);
    Lines lines;
    for (std::string line; std::getline(stream, line);) {
        if (line.starts_with(prefix)) {
            lines.push_back(line.substr(prefix.size()));
        }
    }

    return lines;
}

// Each test gets a Project folder in a TempDir. notch runs there with its stdout
// and stderr redirected into out.txt and err.txt. The Steps use sh syntax.
class EndToEndTest : public ::testing::Test {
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

    std::string read(const std::string &name) const { return contentOf(dir_.path() / name); }

    bool exists(const std::string &name) const { return std::filesystem::exists(dir_.path() / name); }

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

#ifndef _WIN32
    // Waits until something was written to the file, which may exist before that.
    void waitForText(const std::string &name) const {
        ASSERT_TRUE(eventually([&] { return !read(name).empty(); })) << name << '\n'
                                                                     << err();
    }

    // The line of sh that becomes notch with args.
    static std::string lineFor(const std::string &args) { return "exec " + kNotch + args + " > out.txt 2> err.txt < /dev/null"; }
#endif

    inline static const std::string kNotch = "\"" + std::string(NOTCH_BINARY) + "\" ";

    TempDir dir_;
};

}  // namespace notch

#endif  // NOTCH_TESTS_END_TO_END_TEST_SUPPORT_H_
