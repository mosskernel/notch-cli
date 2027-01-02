#include <chrono>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

#include "notch/project.h"
#include "test_support.h"

namespace notch {
namespace {

// The smallest valid [project] table, on lines 1 to 3.
constexpr std::string_view kProjectTable =
        "[project]\n"
        "name = \"notch\"\n"
        "version = \"0.1.0\"\n";

// The smallest valid [project] table of a private Project, on lines 1 to 3.
constexpr std::string_view kPrivateProjectTable =
        "[project]\n"
        "name = \"contracts\"\n"
        "version = \"private\"\n";

// The problems that a private Project gets for a key that it can't have, without their position.
constexpr std::string_view kPrivateTag = "tag cannot be used in a private project, which has no version tags";
constexpr std::string_view kPrivateMain = "main cannot be used in a private project, which has no releases";
constexpr std::string_view kPrivateBundles = "bundles cannot be used in a private project, which has no version to raise";

// Writes content as notch.toml in temp and loads it.
Project loadContent(const TempDir &temp, std::string_view content) {
    return loadProject(temp.write("notch.toml", content));
}

// Writes content as notch.toml in temp, loads it, and returns its diagnostics
// as "<line>:<column>: <message>", in the order ProjectError gives them. Every
// diagnostic must name the file. Fails the test when loading succeeds.
std::vector<std::string> problemsIn(const TempDir &temp, std::string_view content) {
    const auto file = temp.write("notch.toml", content);

    try {
        loadProject(file);
    } catch (const ProjectError &error) {
        std::vector<std::string> problems;
        for (const Diagnostic &diagnostic : error.diagnostics()) {
            EXPECT_EQ(diagnostic.file, file);
            problems.push_back(std::to_string(diagnostic.line) + ":" + std::to_string(diagnostic.column) + ": " + diagnostic.message);
        }
        return problems;
    }

    ADD_FAILURE() << "loadProject accepted:\n"
                  << content;
    return {};
}

// Loads kProjectTable followed by one Target table, starting on line 5.
std::vector<std::string> targetProblems(const TempDir &temp, std::string_view target) {
    return problemsIn(temp, std::string(kProjectTable) + "\n" + std::string(target));
}

// Loads kProjectTable followed by one Target table, starting on line 5.
Project loadTarget(const TempDir &temp, std::string_view target) {
    return loadContent(temp, std::string(kProjectTable) + "\n" + std::string(target));
}

// The names in depends_on, in order. Every entry must be in the same Project.
std::vector<std::string> targetNames(const std::vector<TargetReference> &depends_on) {
    std::vector<std::string> names;
    for (const TargetReference &dependency : depends_on) {
        EXPECT_EQ(dependency.project, "");
        names.push_back(dependency.target);
    }

    return names;
}

// The entries of bundles or uses as "<line>:<column>: <project> <version>", in order.
std::vector<std::string> relationshipLines(const std::vector<Relationship> &relationships) {
    std::vector<std::string> lines;
    for (const Relationship &relationship : relationships) {
        lines.push_back(std::to_string(relationship.line) + ":" + std::to_string(relationship.column) + ": " + relationship.project + " " + relationship.version);
    }

    return lines;
}

// The entries of inputs or outputs as "<line>:<column>: <text>", in order.
std::vector<std::string> pathLines(const std::vector<PathEntry> &entries) {
    std::vector<std::string> lines;
    for (const PathEntry &entry : entries) {
        lines.push_back(std::to_string(entry.line) + ":" + std::to_string(entry.column) + ": " + entry.text);
    }

    return lines;
}

// The entries of depends_on or parallel as "<line>:<column>: <project>|<target>", in order.
std::vector<std::string> referenceLines(const std::vector<TargetReference> &references) {
    std::vector<std::string> lines;
    for (const TargetReference &reference : references) {
        lines.push_back(std::to_string(reference.line) + ":" + std::to_string(reference.column) + ": " + reference.project + "|" + reference.target);
    }

    return lines;
}

// Valid files

TEST(ProjectLoaderTest, LoadsTheBehaviourExample) {
    const TempDir temp;
    const auto file = temp.write("notch.toml",
                                 "[project]\n"
                                 "name = \"notch\"\n"
                                 "version = \"0.1.0\"\n"
                                 "description = \"Project-agnostic project manager\"\n"
                                 "\n"
                                 "[targets.build]\n"
                                 "description = \"Debug build, warnings as errors\"\n"
                                 "command = [\n"
                                 "    \"cmake -S . -B build/debug -DCMAKE_BUILD_TYPE=Debug\",\n"
                                 "    \"cmake --build build/debug\",\n"
                                 "]\n"
                                 "\n"
                                 "[targets.test]\n"
                                 "description = \"Run every test\"\n"
                                 "command = \"ctest --test-dir build/debug --output-on-failure\"\n"
                                 "depends_on = [\"build\"]\n"
                                 "\n"
                                 "[targets.\"test:unit\"]\n"
                                 "command = \"ctest --test-dir build/debug -L unit\"\n"
                                 "cwd = \"tests\"\n"
                                 "env = { GTEST_COLOR = \"yes\" }\n"
                                 "depends_on = [\"build\"]\n");

    const Project project = loadProject(file);

    EXPECT_EQ(project.file, file);
    EXPECT_EQ(project.root, temp.path());
    EXPECT_EQ(project.name, "notch");
    EXPECT_EQ(project.version, "0.1.0");
    EXPECT_EQ(project.description, "Project-agnostic project manager");
    ASSERT_EQ(project.targets.size(), 3U);

    const Target &build = project.targets.at("build");
    EXPECT_EQ(build.name, "build");
    EXPECT_EQ(build.description, "Debug build, warnings as errors");
    EXPECT_EQ(build.steps, (std::vector<std::string>{"cmake -S . -B build/debug -DCMAKE_BUILD_TYPE=Debug", "cmake --build build/debug"}));
    EXPECT_EQ(build.cwd, std::filesystem::path());
    EXPECT_TRUE(build.env.empty());
    EXPECT_TRUE(build.depends_on.empty());

    const Target &test = project.targets.at("test");
    EXPECT_EQ(test.description, "Run every test");
    EXPECT_EQ(test.steps, std::vector<std::string>{"ctest --test-dir build/debug --output-on-failure"});
    EXPECT_EQ(targetNames(test.depends_on), std::vector<std::string>{"build"});

    const Target &unit = project.targets.at("test:unit");
    EXPECT_EQ(unit.name, "test:unit");
    EXPECT_EQ(unit.description, "");
    EXPECT_EQ(unit.steps, std::vector<std::string>{"ctest --test-dir build/debug -L unit"});
    EXPECT_EQ(unit.cwd, std::filesystem::path("tests"));
    EXPECT_EQ(unit.env, (std::map<std::string, std::string>{{"GTEST_COLOR", "yes"}}));
    EXPECT_EQ(targetNames(unit.depends_on), std::vector<std::string>{"build"});
}

TEST(ProjectLoaderTest, LoadsAProjectTableAloneWithNoTargets) {
    const TempDir temp;

    const Project project = loadContent(temp, kProjectTable);

    EXPECT_EQ(project.name, "notch");
    EXPECT_EQ(project.version, "0.1.0");
    EXPECT_EQ(project.description, "");
    EXPECT_TRUE(project.targets.empty());
}

TEST(ProjectLoaderTest, MakesARelativePathAbsoluteFromTheCurrentFolder) {
    const TempDir temp;
    const auto file = temp.write("other/notch.toml", kProjectTable);
    const ScopedCurrentPath current(temp.path());

    const Project project = loadProject("./other/../other/notch.toml");

    EXPECT_EQ(project.file, file);
    EXPECT_EQ(project.root, temp.path() / "other");
}

TEST(ProjectLoaderTest, ACommandStringIsOneStep) {
    const TempDir temp;

    const Project project = loadTarget(temp, "[targets.build]\ncommand = \"make\"\n");

    EXPECT_EQ(project.targets.at("build").steps, std::vector<std::string>{"make"});
}

TEST(ProjectLoaderTest, ACommandArrayIsItsStepsInOrder) {
    const TempDir temp;

    const Project project = loadTarget(temp, "[targets.build]\ncommand = [\"a\", \"b\"]\n");

    EXPECT_EQ(project.targets.at("build").steps, (std::vector<std::string>{"a", "b"}));
}

TEST(ProjectLoaderTest, NormalizesCwd) {
    const std::vector<std::pair<std::string, std::filesystem::path>> cases = {
            {"tests/../src", "src"},
            {".", ""},
            {"build", "build"},
    };

    for (const auto &[cwd, expected] : cases) {
        SCOPED_TRACE(cwd);
        const TempDir temp;

        const Project project = loadTarget(temp, "[targets.build]\ncommand = \"make\"\ncwd = \"" + cwd + "\"\n");

        EXPECT_EQ(project.targets.at("build").cwd, expected);
    }
}

TEST(ProjectLoaderTest, ReadsCwdAsUtf8) {
    const TempDir temp;

    // Spelled as bytes and as u8 text, so that neither depends on a code page.
    const Project project = loadTarget(temp, "[targets.build]\ncommand = \"make\"\ncwd = \"gr\xC3\xB6\xC3\x9F\"\n");

    EXPECT_EQ(project.targets.at("build").cwd, std::filesystem::path(u8"gr\u00f6\u00df"));
}

TEST(ProjectLoaderTest, AcceptsAnEmptyCwdAsTheProjectRoot) {
    const TempDir temp;

    const Project project = loadTarget(temp, "[targets.build]\ncommand = \"make\"\ncwd = \"\"\n");

    EXPECT_EQ(project.targets.at("build").cwd, std::filesystem::path());
}

TEST(ProjectLoaderTest, AcceptsSemVerVersions) {
    for (const std::string version : {"0.0.0", "1.2.3", "1.0.0-rc.1", "1.0.0+build.5"}) {
        SCOPED_TRACE(version);
        const TempDir temp;

        const Project project = loadContent(temp, "[project]\nname = \"notch\"\nversion = \"" + version + "\"\n");

        EXPECT_EQ(project.version, version);
    }
}

TEST(ProjectLoaderTest, WithoutATagTheTagPatternIsTheDefault) {
    const TempDir temp;

    const Project project = loadContent(temp, kProjectTable);

    EXPECT_EQ(project.tag_pattern, "v{version}");
    EXPECT_FALSE(project.sets_tag_pattern);
}

TEST(ProjectLoaderTest, LoadsTheTagPatternAsWritten) {
    for (const std::string pattern : {"core@{version}", "core/v{version}", "{version}", "v{version}"}) {
        SCOPED_TRACE(pattern);
        const TempDir temp;

        const Project project = loadContent(temp, std::string(kProjectTable) + "tag = \"" + pattern + "\"\n");

        EXPECT_EQ(project.tag_pattern, pattern);
        EXPECT_TRUE(project.sets_tag_pattern);
    }
}

TEST(ProjectLoaderTest, WithoutMainAProjectIsNotMain) {
    const TempDir temp;

    const Project project = loadContent(temp, kProjectTable);

    EXPECT_FALSE(project.is_main);
}

TEST(ProjectLoaderTest, LoadsMainAsABoolean) {
    const TempDir temp;

    EXPECT_TRUE(loadContent(temp, std::string(kProjectTable) + "main = true\n").is_main);
    EXPECT_FALSE(loadContent(temp, std::string(kProjectTable) + "main = false\n").is_main);
}

TEST(ProjectLoaderTest, AcceptsValidTargetNames) {
    const TempDir temp;

    const Project project = loadTarget(temp,
                                       "[targets.a]\ncommand = \"x\"\n"
                                       "[targets.0]\ncommand = \"x\"\n"
                                       "[targets.\"test:unit\"]\ncommand = \"x\"\n"
                                       "[targets.build_debug-2]\ncommand = \"x\"\n");

    std::vector<std::string> names;
    for (const auto &[name, target] : project.targets) {
        names.push_back(target.name);
    }
    EXPECT_EQ(names, (std::vector<std::string>{"0", "a", "build_debug-2", "test:unit"}));
}

TEST(ProjectLoaderTest, AcceptsAValidEnvironmentVariableName) {
    const TempDir temp;

    const Project project = loadTarget(temp, "[targets.build]\ncommand = \"x\"\nenv = { _A1 = \"a\" }\n");

    EXPECT_EQ(project.targets.at("build").env, (std::map<std::string, std::string>{{"_A1", "a"}}));
}

TEST(ProjectLoaderTest, AcceptsDependenciesWithoutACycle) {
    const TempDir temp;

    const Project project = loadTarget(temp,
                                       "[targets.c]\ncommand = \"x\"\ndepends_on = [\"b\", \"a\"]\n"
                                       "[targets.b]\ncommand = \"x\"\ndepends_on = [\"a\"]\n"
                                       "[targets.a]\ncommand = \"x\"\n");

    EXPECT_EQ(targetNames(project.targets.at("c").depends_on), (std::vector<std::string>{"b", "a"}));
}

TEST(ProjectLoaderTest, LoadsAQualifiedDependencyWithoutCheckingThatItExists) {
    const TempDir temp;

    const Project project = loadTarget(temp, "[targets.build]\ncommand = \"x\"\ndepends_on = [\"core/test:unit\"]\n");

    const std::vector<TargetReference> &depends_on = project.targets.at("build").depends_on;
    ASSERT_EQ(depends_on.size(), 1u);
    EXPECT_EQ(depends_on[0].project, "core");
    EXPECT_EQ(depends_on[0].target, "test:unit");
}

TEST(ProjectLoaderTest, EveryDependencyCarriesThePositionOfItsEntry) {
    const TempDir temp;

    const Project project = loadTarget(temp,
                                       "[targets.build]\ncommand = \"x\"\n"
                                       "depends_on = [\"generate\", \"core/build\",\n"
                                       "    \"net/build\",\n"
                                       "  \"lint\",\n"
                                       "]\n"
                                       "[targets.generate]\ncommand = \"x\"\n"
                                       "[targets.lint]\ncommand = \"x\"\n");

    std::vector<std::string> entries;
    for (const TargetReference &dependency : project.targets.at("build").depends_on) {
        entries.push_back(std::to_string(dependency.line) + ":" + std::to_string(dependency.column) + ": " + dependency.project + "|" + dependency.target);
    }
    EXPECT_EQ(entries, (std::vector<std::string>{"7:15: |generate", "7:27: core|build", "8:5: net|build", "9:3: |lint"}));
}

TEST(ProjectLoaderTest, TheSameTargetNameInDifferentProjectsIsNotARepeatedDependency) {
    const TempDir temp;

    const Project project = loadTarget(temp,
                                       "[targets.all]\ncommand = \"x\"\ndepends_on = [\"build\", \"core/build\", \"net/build\"]\n"
                                       "[targets.build]\ncommand = \"x\"\n");

    EXPECT_EQ(project.targets.at("all").depends_on.size(), 3u);
}

TEST(ProjectLoaderTest, AQualifiedDependencyIsNoPartOfACycleInItsOwnProject) {
    const TempDir temp;

    const Project project = loadTarget(temp,
                                       "[targets.a]\ncommand = \"x\"\ndepends_on = [\"core/a\", \"core/b\"]\n"
                                       "[targets.b]\ncommand = \"x\"\ndepends_on = [\"a\"]\n");

    EXPECT_EQ(project.targets.size(), 2u);
}

TEST(ProjectLoaderTest, LoadsAParallelTarget) {
    const TempDir temp;

    const Project project = loadTarget(temp,
                                       "[targets.dev]\n"
                                       "description = \"Run both\"\n"
                                       "depends_on = [\"build\"]\n"
                                       "parallel = [\"frontend\", \"backend\"]\n"
                                       "[targets.build]\ncommand = \"x\"\n"
                                       "[targets.backend]\ncommand = \"x\"\ndepends_on = [\"build\"]\n"
                                       "[targets.frontend]\ncommand = \"x\"\n");

    const Target &dev = project.targets.at("dev");
    EXPECT_EQ(dev.name, "dev");
    EXPECT_EQ(dev.description, "Run both");
    EXPECT_TRUE(dev.steps.empty());
    EXPECT_TRUE(dev.cwd.empty());
    EXPECT_TRUE(dev.env.empty());
    EXPECT_EQ(targetNames(dev.depends_on), std::vector<std::string>{"build"});
    EXPECT_EQ(referenceLines(dev.parallel), (std::vector<std::string>{"8:13: |frontend", "8:25: |backend"}));
    EXPECT_TRUE(project.targets.at("backend").parallel.empty());
}

TEST(ProjectLoaderTest, AcceptsAParallelTargetWithOneEntryAndNothingElse) {
    const TempDir temp;

    const Project project = loadTarget(temp, "[targets.dev]\nparallel = [\"a\"]\n[targets.a]\ncommand = \"x\"\n");

    EXPECT_EQ(targetNames(project.targets.at("dev").parallel), std::vector<std::string>{"a"});
}

TEST(ProjectLoaderTest, LoadsQualifiedParallelEntriesWithoutCheckingThatTheyExist) {
    const TempDir temp;

    const Project project = loadTarget(temp,
                                       "[targets.dev]\nparallel = [\"api/dev\", \"dev:web\", \"web/dev\"]\n"
                                       "[targets.\"dev:web\"]\ncommand = \"x\"\n");

    EXPECT_EQ(referenceLines(project.targets.at("dev").parallel), (std::vector<std::string>{"6:13: api|dev", "6:24: |dev:web", "6:35: web|dev"}));
}

TEST(ProjectLoaderTest, ADependencyMayBeAParallelTarget) {
    const TempDir temp;

    const Project project = loadTarget(temp,
                                       "[targets.deploy]\ncommand = \"x\"\ndepends_on = [\"checks\"]\n"
                                       "[targets.checks]\nparallel = [\"lint\", \"test\"]\n"
                                       "[targets.lint]\ncommand = \"x\"\n"
                                       "[targets.test]\ncommand = \"x\"\n");

    EXPECT_EQ(targetNames(project.targets.at("deploy").depends_on), std::vector<std::string>{"checks"});
}

TEST(ProjectLoaderTest, LoadsRelationshipsFromRegularTablesSortedByName) {
    const TempDir temp;

    const Project project = loadTarget(temp,
                                       "[project.bundles]\n"
                                       "types = \"1.2.0\"\n"
                                       "  core = \"2.0.0-rc.1+build.5\"\n"
                                       "\n"
                                       "[project.uses]\n"
                                       "web = \"12\"\n"
                                       "\"api\" = \"0\"\n");

    EXPECT_EQ(relationshipLines(project.bundles), (std::vector<std::string>{"7:3: core 2.0.0-rc.1+build.5", "6:1: types 1.2.0"}));
    EXPECT_EQ(relationshipLines(project.uses), (std::vector<std::string>{"11:1: api 0", "10:1: web 12"}));
}

TEST(ProjectLoaderTest, LoadsRelationshipsFromInlineTables) {
    const TempDir temp;

    const Project project = loadContent(temp, std::string(kProjectTable) +
                                                      "bundles = { types = \"1.2.0\", core = \"2.0.0\" }\n"
                                                      "uses = { api = \"1\" }\n");

    EXPECT_EQ(relationshipLines(project.bundles), (std::vector<std::string>{"4:30: core 2.0.0", "4:13: types 1.2.0"}));
    EXPECT_EQ(relationshipLines(project.uses), std::vector<std::string>{"5:10: api 1"});
}

TEST(ProjectLoaderTest, LoadsRelationshipsFromDottedKeys) {
    const TempDir temp;

    const Project project = loadContent(temp, std::string(kProjectTable) +
                                                      "bundles.types = \"1.2.0\"\n"
                                                      "uses.api = \"1\"\n"
                                                      "bundles.core = \"2.0.0\"\n");

    EXPECT_EQ(relationshipLines(project.bundles), (std::vector<std::string>{"6:9: core 2.0.0", "4:9: types 1.2.0"}));
    EXPECT_EQ(relationshipLines(project.uses), std::vector<std::string>{"5:6: api 1"});
}

TEST(ProjectLoaderTest, EmptyAndAbsentRelationshipTablesGiveNoRelationships) {
    for (const std::string tables : {"", "bundles = {}\nuses = {}\n", "[project.bundles]\n[project.uses]\n"}) {
        SCOPED_TRACE(tables);
        const TempDir temp;

        const Project project = loadContent(temp, std::string(kProjectTable) + tables);

        EXPECT_TRUE(project.bundles.empty());
        EXPECT_TRUE(project.uses.empty());
    }
}

// Files that cannot be read or parsed

TEST(ProjectLoaderTest, AMissingFileCannotBeRead) {
    const TempDir temp;
    const ScopedCurrentPath current(temp.path());

    try {
        loadProject("missing.toml");
        FAIL() << "loadProject accepted a missing file";
    } catch (const ProjectError &error) {
        ASSERT_EQ(error.diagnostics().size(), 1U);
        const Diagnostic &diagnostic = error.diagnostics().front();
        EXPECT_EQ(diagnostic.file, std::filesystem::path());
        EXPECT_EQ(diagnostic.line, 0);
        EXPECT_EQ(diagnostic.column, 0);
        // The reason is the platform's wording: "No such file or directory" on POSIX.
        const std::string reason = std::make_error_code(std::errc::no_such_file_or_directory).message();
        EXPECT_EQ(diagnostic.message, "cannot read missing.toml: " + reason);
        EXPECT_EQ(std::string(error.what()), "notch: cannot read missing.toml: " + reason);
    }
}

TEST(ProjectLoaderTest, AFolderCannotBeRead) {
    const TempDir temp;
    temp.mkdir("folder");
    const ScopedCurrentPath current(temp.path());

    try {
        loadProject("folder");
        FAIL() << "loadProject accepted a folder";
    } catch (const ProjectError &error) {
        ASSERT_EQ(error.diagnostics().size(), 1U);
        EXPECT_EQ(error.diagnostics().front().file, std::filesystem::path());
        // The reason is the platform's wording: "Is a directory" on POSIX.
        const std::string reason = std::make_error_code(std::errc::is_a_directory).message();
        EXPECT_EQ(error.diagnostics().front().message, "cannot read folder: " + reason);
    }
}

TEST(ProjectLoaderTest, ASyntaxErrorGivesOneDiagnosticAtItsPosition) {
    const TempDir temp;
    const auto file = temp.write("notch.toml", "[project]\nname = \nversion = \"0.1.0\"\nversion = \n");

    try {
        loadProject(file);
        FAIL() << "loadProject accepted a syntax error";
    } catch (const ProjectError &error) {
        ASSERT_EQ(error.diagnostics().size(), 1U);
        const Diagnostic &diagnostic = error.diagnostics().front();
        EXPECT_EQ(diagnostic.file, file);
        EXPECT_EQ(diagnostic.line, 2);
        EXPECT_EQ(diagnostic.column, 8);
        EXPECT_NE(diagnostic.message.find("expected value"), std::string::npos) << diagnostic.message;
    }
}

// The [project] table

TEST(ProjectLoaderTest, AFileWithoutAProjectTableHasNoPosition) {
    const TempDir temp;
    const auto file = temp.write("notch.toml", "[targets.build]\ncommand = \"make\"\n");

    try {
        loadProject(file);
        FAIL() << "loadProject accepted a file without [project]";
    } catch (const ProjectError &error) {
        ASSERT_EQ(error.diagnostics().size(), 1U);
        EXPECT_STREQ(error.what(), (file.string() + ": missing required table [project]").c_str());
    }
}

TEST(ProjectLoaderTest, AnEmptyFileHasNoProjectTable) {
    const TempDir temp;

    EXPECT_EQ(problemsIn(temp, ""), std::vector<std::string>{"0:0: missing required table [project]"});
}

TEST(ProjectLoaderTest, AProjectWithoutANameIsReportedAtItsHeader) {
    const TempDir temp;

    EXPECT_EQ(problemsIn(temp, "\n[project]\nversion = \"0.1.0\"\n"),
              std::vector<std::string>{"2:1: [project] is missing required key 'name'"});
}

TEST(ProjectLoaderTest, AProjectWithoutAVersionIsReportedAtItsHeader) {
    const TempDir temp;

    EXPECT_EQ(problemsIn(temp, "[project]\nname = \"notch\"\n"),
              std::vector<std::string>{"1:1: [project] is missing required key 'version'"});
}

TEST(ProjectLoaderTest, ReportsUnknownKeysAtTheirOwnPosition) {
    const TempDir temp;

    const auto problems = problemsIn(temp,
                                     "colour = 1\n"
                                     "[project]\n"
                                     "name = \"notch\"\n"
                                     "version = \"0.1.0\"\n"
                                     "  licence = \"MIT\"\n"
                                     "[targets.build]\n"
                                     "command = \"make\"\n"
                                     "comand = \"make\"\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "1:1: unknown key 'colour' in the top level",
                                "5:3: unknown key 'licence' in [project]",
                                "8:1: unknown key 'comand' in [targets.build]",
                        }));
}

TEST(ProjectLoaderTest, ReportsAWrongTypeForEachProjectKey) {
    const TempDir temp;

    const auto problems = problemsIn(temp,
                                     "[project]\n"
                                     "name = 1\n"
                                     "version = 1\n"
                                     "description = [\"a\"]\n"
                                     "tag = 1\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "2:8: name must be a string",
                                "3:11: version must be a string",
                                "4:15: description must be a string",
                                "5:7: tag must be a string",
                        }));
}

TEST(ProjectLoaderTest, AProjectThatIsNotATableIsAWrongType) {
    const TempDir temp;

    EXPECT_EQ(problemsIn(temp, "project = \"notch\"\n"), std::vector<std::string>{"1:11: project must be a table"});
}

TEST(ProjectLoaderTest, TargetsThatAreNotATableAreAWrongType) {
    const TempDir temp;

    EXPECT_EQ(problemsIn(temp, "targets = [\"build\"]\n" + std::string(kProjectTable)),
              std::vector<std::string>{"1:11: targets must be a table"});
}

TEST(ProjectLoaderTest, RejectsInvalidProjectNamesAtTheValue) {
    for (const std::string name : {"Notch", "-notch", "my notch", ""}) {
        SCOPED_TRACE(name);
        const TempDir temp;

        const auto problems = problemsIn(temp, "[project]\nname = \"" + name + "\"\nversion = \"0.1.0\"\n");

        EXPECT_EQ(problems, std::vector<std::string>{"2:8: invalid project name '" + name +
                                                     "': use lowercase letters, digits, '-' and '_', starting with a letter or digit"});
    }
}

TEST(ProjectLoaderTest, RejectsInvalidVersionsAtTheValue) {
    for (const std::string version : {"v1.0.0", "1.0", "01.0.0", "1.0.0-", "", "1.2", "Private", "private "}) {
        SCOPED_TRACE(version);
        const TempDir temp;

        const auto problems = problemsIn(temp, "[project]\nname = \"notch\"\nversion = \"" + version + "\"\n");

        EXPECT_EQ(problems, std::vector<std::string>{"3:11: invalid version '" + version + "': expected a SemVer version such as 1.2.0, or 'private'"});
    }
}

TEST(ProjectLoaderTest, RejectsInvalidTagPatternsAtTheValue) {
    for (const std::string pattern : {"", "core", "{version}{version}", "a b{version}", "-{version}", "/{version}", "a..{version}", "{version}/", "{version}.lock"}) {
        SCOPED_TRACE(pattern);
        const TempDir temp;

        const auto problems = problemsIn(temp, std::string(kProjectTable) + "tag = \"" + pattern + "\"\n");

        EXPECT_EQ(problems, std::vector<std::string>{"4:7: invalid tag '" + pattern + "': expected a git tag name with {version} in it, such as core@{version}"});
    }
}

TEST(ProjectLoaderTest, RejectsNonBooleanMainValuesAtTheValue) {
    for (const std::string value : {"\"true\"", "1", "[true]"}) {
        SCOPED_TRACE(value);
        const TempDir temp;

        const auto problems = problemsIn(temp, std::string(kProjectTable) + "main = " + value + "\n");

        EXPECT_EQ(problems, std::vector<std::string>{"4:8: main must be true or false"});
    }
}

TEST(ProjectLoaderTest, ReportsMainBetweenTagAndBundlesWhenAllThreeAreWrong) {
    const TempDir temp;

    const auto problems = problemsIn(temp, std::string(kProjectTable) +
                                                   "tag = \"core\"\n"
                                                   "main = \"true\"\n"
                                                   "bundles = 1\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "4:7: invalid tag 'core': expected a git tag name with {version} in it, such as core@{version}",
                                "5:8: main must be true or false",
                                "6:11: bundles must be a table",
                        }));
}

// The relationships in [project]

TEST(ProjectLoaderTest, RelationshipsThatAreNotATableAreAWrongType) {
    const TempDir temp;

    const auto problems = problemsIn(temp, std::string(kProjectTable) + "bundles = \"types\"\nuses = [\"api\"]\n");

    EXPECT_EQ(problems, (std::vector<std::string>{"4:11: bundles must be a table", "5:8: uses must be a table"}));
}

TEST(ProjectLoaderTest, AnArrayOfRelationshipTablesIsAWrongType) {
    const TempDir temp;

    const auto problems = targetProblems(temp, "[[project.bundles]]\ntypes = \"1.2.0\"\n[[project.uses]]\napi = \"1\"\n");

    EXPECT_EQ(problems, (std::vector<std::string>{"5:1: bundles must be a table", "7:1: uses must be a table"}));
}

TEST(ProjectLoaderTest, ARelationshipThatIsNotAStringIsAWrongType) {
    const TempDir temp;

    const auto problems = targetProblems(temp,
                                         "[project.bundles]\n"
                                         "types = 1\n"
                                         "core = { version = \"1.2.0\" }\n"
                                         "[project.uses]\n"
                                         "api = 1\n"
                                         "auth = [\"1\"]\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "6:9: types must be a string",
                                "7:8: core must be a string",
                                "9:7: api must be a string",
                                "10:8: auth must be a string",
                        }));
}

TEST(ProjectLoaderTest, RejectsInvalidRelationshipNamesAtTheKey) {
    const TempDir temp;

    const auto problems = targetProblems(temp, "[project.bundles]\nTypes = \"1.2.0\"\n[project.uses]\n  \"a/b\" = \"1\"\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "6:1: invalid project name 'Types': use lowercase letters, digits, '-' and '_', starting with a letter or digit",
                                "8:3: invalid project name 'a/b': use lowercase letters, digits, '-' and '_', starting with a letter or digit",
                        }));
}

TEST(ProjectLoaderTest, RejectsAProjectThatBundlesOrUsesItself) {
    const TempDir temp;

    const auto problems = targetProblems(temp, "[project.bundles]\nnotch = \"1.2.0\"\n[project.uses]\nnotch = \"1\"\n");

    EXPECT_EQ(problems, (std::vector<std::string>{"6:1: project 'notch' cannot bundle itself", "8:1: project 'notch' cannot use itself"}));
}

TEST(ProjectLoaderTest, AProjectThatBundlesItselfIsFoundBeforeItsNameInTheFile) {
    const TempDir temp;

    const auto problems = problemsIn(temp, "[project.bundles]\nnotch = \"1.2.0\"\n[project]\nname = \"notch\"\nversion = \"0.1.0\"\n");

    EXPECT_EQ(problems, std::vector<std::string>{"2:1: project 'notch' cannot bundle itself"});
}

TEST(ProjectLoaderTest, AMissingProjectNameAddsNoProblemsForRelationships) {
    const TempDir temp;

    const auto problems = problemsIn(temp, "[project]\nversion = \"0.1.0\"\nbundles = { types = \"1.2.0\" }\nuses = { api = \"1\" }\n");

    EXPECT_EQ(problems, std::vector<std::string>{"1:1: [project] is missing required key 'name'"});
}

TEST(ProjectLoaderTest, RejectsANameInBothTablesAtTheOneInUses) {
    const TempDir temp;

    const auto problems = targetProblems(temp, "[project.uses]\napi = \"1\"\ntypes = \"1\"\n[project.bundles]\ntypes = \"1.2.0\"\n");

    EXPECT_EQ(problems, std::vector<std::string>{"7:1: project 'types' is in both bundles and uses"});
}

TEST(ProjectLoaderTest, ANameInBothTablesIsReportedAlsoWhenItsBundledValueIsInvalid) {
    const TempDir temp;

    const auto problems = targetProblems(temp, "[project.bundles]\ntypes = 1\n[project.uses]\ntypes = \"1\"\n");

    EXPECT_EQ(problems, (std::vector<std::string>{"6:9: types must be a string", "8:1: project 'types' is in both bundles and uses"}));
}

TEST(ProjectLoaderTest, AnInvalidNameInBothTablesIsOnlyReportedAsInvalid) {
    const TempDir temp;

    const auto problems = targetProblems(temp, "[project.bundles]\nTypes = \"1.2.0\"\n[project.uses]\nTypes = \"1\"\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "6:1: invalid project name 'Types': use lowercase letters, digits, '-' and '_', starting with a letter or digit",
                                "8:1: invalid project name 'Types': use lowercase letters, digits, '-' and '_', starting with a letter or digit",
                        }));
}

TEST(ProjectLoaderTest, RejectsInvalidBundledVersionsAtTheValue) {
    for (const std::string version : {"", "1", "1.2", "v1.2.0", "01.2.0", "private"}) {
        SCOPED_TRACE(version);
        const TempDir temp;

        const auto problems = targetProblems(temp, "[project.bundles]\ntypes = \"" + version + "\"\n");

        EXPECT_EQ(problems, std::vector<std::string>{"6:9: invalid version '" + version + "': expected a SemVer version such as 1.2.0"});
    }
}

TEST(ProjectLoaderTest, RejectsInvalidMajorVersionsAtTheValue) {
    for (const std::string version : {"", "01", "1.2", "^1", "-1"}) {
        SCOPED_TRACE(version);
        const TempDir temp;

        const auto problems = targetProblems(temp, "[project.uses]\napi = \"" + version + "\"\n");

        EXPECT_EQ(problems, std::vector<std::string>{"6:7: invalid major version '" + version + "': expected a number such as 2"});
    }
}

TEST(ProjectLoaderTest, ReportsEveryRelationshipProblemWithTheOthersInTheFile) {
    const TempDir temp;

    const auto problems = problemsIn(temp,
                                     "[project]\n"
                                     "name = \"api\"\n"
                                     "version = \"1\"\n"
                                     "bundles = { Types = \"1.2\", core = \"1.0.0\" }\n"
                                     "uses.api = \"^1\"\n"
                                     "uses.core = 2\n"
                                     "[targets.build]\n"
                                     "command = \"\"\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "3:11: invalid version '1': expected a SemVer version such as 1.2.0, or 'private'",
                                "4:13: invalid project name 'Types': use lowercase letters, digits, '-' and '_', starting with a letter or digit",
                                "4:21: invalid version '1.2': expected a SemVer version such as 1.2.0",
                                "5:6: project 'api' cannot use itself",
                                "5:12: invalid major version '^1': expected a number such as 2",
                                "6:6: project 'core' is in both bundles and uses",
                                "6:13: core must be a string",
                                "8:11: command must not be empty",
                        }));
}

// Private Projects

TEST(ProjectLoaderTest, LoadsAPrivateProject) {
    const TempDir temp;

    const Project project = loadContent(temp, kPrivateProjectTable);

    EXPECT_EQ(project.version, "private");
    EXPECT_TRUE(project.isPrivate());
    EXPECT_FALSE(project.sets_tag_pattern);
    EXPECT_FALSE(project.is_main);
    EXPECT_EQ(project.tag_pattern, "v{version}");
    EXPECT_TRUE(project.bundles.empty());
}

TEST(ProjectLoaderTest, AProjectWithASemVerVersionIsNotPrivate) {
    const TempDir temp;

    EXPECT_FALSE(loadContent(temp, kProjectTable).isPrivate());
}

TEST(ProjectLoaderTest, APrivateProjectCanHaveUsesInputsAndTargets) {
    const TempDir temp;

    const Project project = loadContent(temp, std::string(kPrivateProjectTable) +
                                                      "uses.api = \"1\"\n"
                                                      "inputs = [\"src\"]\n"
                                                      "[targets.build]\n"
                                                      "command = \"make\"\n"
                                                      "inputs = [\"@contracts\"]\n");

    EXPECT_TRUE(project.isPrivate());
    EXPECT_EQ(relationshipLines(project.uses), std::vector<std::string>{"4:6: api 1"});
    EXPECT_EQ(pathLines(project.inputs), std::vector<std::string>{"5:11: src"});
    EXPECT_EQ(project.targets.at("build").steps, std::vector<std::string>{"make"});
}

TEST(ProjectLoaderTest, RejectsATagInAPrivateProjectAtTheKeyWhateverItsValue) {
    for (const std::string value : {"\"core@{version}\"", "\"core\"", "1"}) {
        SCOPED_TRACE(value);
        const TempDir temp;

        const auto problems = problemsIn(temp, std::string(kPrivateProjectTable) + "tag = " + value + "\n");

        EXPECT_EQ(problems, std::vector<std::string>{"4:1: " + std::string(kPrivateTag)});
    }
}

TEST(ProjectLoaderTest, RejectsMainInAPrivateProjectAtTheKeyWhateverItsValue) {
    for (const std::string value : {"true", "false", "\"x\""}) {
        SCOPED_TRACE(value);
        const TempDir temp;

        const auto problems = problemsIn(temp, std::string(kPrivateProjectTable) + "main = " + value + "\n");

        EXPECT_EQ(problems, std::vector<std::string>{"4:1: " + std::string(kPrivateMain)});
    }
}

TEST(ProjectLoaderTest, RejectsBundlesInAPrivateProjectAtTheKeyWhateverTheirValue) {
    for (const std::string value : {"{ types = \"1.2.0\" }", "{}", "1", "{ Types = \"1.2\", contracts = 1 }"}) {
        SCOPED_TRACE(value);
        const TempDir temp;

        const auto problems = problemsIn(temp, std::string(kPrivateProjectTable) + "bundles = " + value + "\n");

        EXPECT_EQ(problems, std::vector<std::string>{"4:1: " + std::string(kPrivateBundles)});
    }
}

TEST(ProjectLoaderTest, RejectsBundlesInAPrivateProjectAlsoAsATableOrDottedKeys) {
    const TempDir temp;

    EXPECT_EQ(problemsIn(temp, std::string(kPrivateProjectTable) + "[project.bundles]\n"),
              std::vector<std::string>{"4:10: " + std::string(kPrivateBundles)});
    EXPECT_EQ(problemsIn(temp, std::string(kPrivateProjectTable) + "bundles.types = \"1.2.0\"\nbundles.core = \"1.0.0\"\n"),
              std::vector<std::string>{"4:1: " + std::string(kPrivateBundles)});
}

TEST(ProjectLoaderTest, APrivateProjectIsRecognisedWhenItsVersionComesLast) {
    const TempDir temp;

    const auto problems = problemsIn(temp,
                                     "[project]\n"
                                     "tag = \"v{version}\"\n"
                                     "bundles = {}\n"
                                     "name = \"contracts\"\n"
                                     "version = \"private\"\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "2:1: " + std::string(kPrivateTag),
                                "3:1: " + std::string(kPrivateBundles),
                        }));
}

TEST(ProjectLoaderTest, ReportsTheProblemsOfAPrivateProjectWithTheOthersInTheFile) {
    const TempDir temp;

    const auto problems = problemsIn(temp, std::string(kPrivateProjectTable) +
                                                   "tag = \"core\"\n"
                                                   "main = \"x\"\n"
                                                   "bundles = { api = \"1.2\" }\n"
                                                   "uses = { api = \"^1\", contracts = \"1\" }\n"
                                                   "[targets.build]\n"
                                                   "command = \"\"\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "4:1: " + std::string(kPrivateTag),
                                "5:1: " + std::string(kPrivateMain),
                                "6:1: " + std::string(kPrivateBundles),
                                "7:10: project 'api' is in both bundles and uses",
                                "7:16: invalid major version '^1': expected a number such as 2",
                                "7:22: project 'contracts' cannot use itself",
                                "9:11: command must not be empty",
                        }));
}

// Targets

TEST(ProjectLoaderTest, ATargetWithoutACommandIsReportedAtItsHeader) {
    const TempDir temp;

    EXPECT_EQ(targetProblems(temp, "[targets.build]\ndescription = \"x\"\n"),
              std::vector<std::string>{"5:1: [targets.build] is missing required key 'command'"});
}

TEST(ProjectLoaderTest, ATargetThatIsNotATableIsAWrongType) {
    const TempDir temp;

    EXPECT_EQ(problemsIn(temp, "targets.build = 1\n" + std::string(kProjectTable)),
              std::vector<std::string>{"1:17: build must be a table"});
}

TEST(ProjectLoaderTest, RejectsInvalidTargetNamesAtTheKey) {
    for (const std::string name : {"Build", ":test", "-x", "a.b"}) {
        SCOPED_TRACE(name);
        const TempDir temp;

        const auto problems = targetProblems(temp, "[targets.\"" + name + "\"]\ncommand = \"x\"\n");

        EXPECT_EQ(problems, std::vector<std::string>{"5:10: invalid target name '" + name +
                                                     "': use lowercase letters, digits, '-', '_' and ':', starting with a letter or digit"});
    }
}

TEST(ProjectLoaderTest, ChecksTheKeysOfATargetWithAnInvalidName) {
    const TempDir temp;

    const auto problems = targetProblems(temp, "[targets.Build]\ncwd = \"..\"\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "5:1: [targets.Build] is missing required key 'command'",
                                "5:10: invalid target name 'Build': use lowercase letters, digits, '-', '_' and ':', starting with a letter or digit",
                                "6:7: cwd must be a relative path inside the project root",
                        }));
}

TEST(ProjectLoaderTest, ReportsAWrongTypeForEachTargetKey) {
    const TempDir temp;

    const auto problems = targetProblems(temp,
                                         "[targets.build]\n"
                                         "description = 1\n"
                                         "command = 1\n"
                                         "cwd = 1\n"
                                         "env = \"A=1\"\n"
                                         "depends_on = \"build\"\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "6:15: description must be a string",
                                "7:11: command must be a string or an array of strings",
                                "8:7: cwd must be a string",
                                "9:7: env must be a table of strings",
                                "10:14: depends_on must be an array of strings",
                        }));
}

TEST(ProjectLoaderTest, ArraysWithANonStringEntryAreAWrongType) {
    const TempDir temp;

    const auto problems = targetProblems(temp,
                                         "[targets.build]\n"
                                         "command = [\"make\", 1]\n"
                                         "depends_on = [true]\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "6:11: command must be a string or an array of strings",
                                "7:14: depends_on must be an array of strings",
                        }));
}

TEST(ProjectLoaderTest, AnEnvValueThatIsNotAStringIsAWrongType) {
    const TempDir temp;

    EXPECT_EQ(targetProblems(temp, "[targets.build]\ncommand = \"x\"\nenv = { A = 1 }\n"),
              std::vector<std::string>{"7:13: A must be a string"});
}

TEST(ProjectLoaderTest, RejectsEmptyCommands) {
    const std::vector<std::pair<std::string, std::string>> cases = {
            {"command = \"\"", "6:11"},
            {"command = \"   \"", "6:11"},
            {"command = []", "6:11"},
            {"command = [\"ok\", \"\"]", "6:18"},
    };

    for (const auto &[command, position] : cases) {
        SCOPED_TRACE(command);
        const TempDir temp;

        const auto problems = targetProblems(temp, "[targets.build]\n" + command + "\n");

        EXPECT_EQ(problems, std::vector<std::string>{position + ": command must not be empty"});
    }
}

TEST(ProjectLoaderTest, ReportsEachEmptyStep) {
    const TempDir temp;

    EXPECT_EQ(targetProblems(temp, "[targets.build]\ncommand = [\" \", \"ok\", \"\\t\"]\n"),
              (std::vector<std::string>{"6:12: command must not be empty", "6:23: command must not be empty"}));
}

TEST(ProjectLoaderTest, RejectsCwdOutsideTheProjectRoot) {
    for (const std::string cwd : {"/abs", "..", "a/../../b"}) {
        SCOPED_TRACE(cwd);
        const TempDir temp;

        const auto problems = targetProblems(temp, "[targets.build]\ncommand = \"x\"\ncwd = \"" + cwd + "\"\n");

        EXPECT_EQ(problems, std::vector<std::string>{"7:7: cwd must be a relative path inside the project root"});
    }
}

TEST(ProjectLoaderTest, RejectsInvalidEnvironmentVariableNamesAtTheKey) {
    for (const std::string name : {"1X", "A-B"}) {
        SCOPED_TRACE(name);
        const TempDir temp;

        const auto problems = targetProblems(temp, "[targets.build]\ncommand = \"x\"\nenv = { \"" + name + "\" = \"a\" }\n");

        EXPECT_EQ(problems, std::vector<std::string>{"7:9: invalid environment variable name '" + name + "'"});
    }
}

// Dependencies

TEST(ProjectLoaderTest, RejectsAnUnknownDependencyAtTheEntry) {
    const TempDir temp;

    EXPECT_EQ(targetProblems(temp, "[targets.build]\ncommand = \"x\"\ndepends_on = [\"nope\"]\n"),
              std::vector<std::string>{"7:15: depends_on names unknown target 'nope'"});
}

TEST(ProjectLoaderTest, RejectsATargetThatDependsOnItself) {
    const TempDir temp;

    EXPECT_EQ(targetProblems(temp, "[targets.build]\ncommand = \"x\"\ndepends_on = [\"build\"]\n"),
              std::vector<std::string>{"7:15: target 'build' cannot depend on itself"});
}

TEST(ProjectLoaderTest, RejectsADependencyListedTwiceAtTheSecondEntry) {
    const TempDir temp;

    const auto problems = targetProblems(temp,
                                         "[targets.a]\ncommand = \"x\"\n"
                                         "[targets.b]\ncommand = \"x\"\ndepends_on = [\"a\", \"a\"]\n");

    EXPECT_EQ(problems, std::vector<std::string>{"9:20: depends_on lists 'a' more than once"});
}

TEST(ProjectLoaderTest, RejectsMalformedQualifiedDependenciesAtTheEntry) {
    const TempDir temp;

    for (const std::string entry : {"/build", "core/", "/", "a/b/c", "core/Build", "Core/build"}) {
        EXPECT_EQ(targetProblems(temp, "[targets.build]\ncommand = \"x\"\ndepends_on = [\"" + entry + "\"]\n"),
                  std::vector<std::string>{"7:15: invalid dependency '" + entry + "': expected <target> or <project>/<target>"});
    }
}

TEST(ProjectLoaderTest, AnInvalidDependencyWithoutASlashIsAnUnknownTarget) {
    const TempDir temp;

    EXPECT_EQ(targetProblems(temp, "[targets.build]\ncommand = \"x\"\ndepends_on = [\"\", \"No Pe\"]\n"),
              (std::vector<std::string>{"7:15: depends_on names unknown target ''", "7:19: depends_on names unknown target 'No Pe'"}));
}

TEST(ProjectLoaderTest, RejectsAQualifiedDependencyOnItsOwnProject) {
    const TempDir temp;

    // An existing Target, the Target itself, and one that doesn't exist.
    const auto problems = targetProblems(temp,
                                         "[targets.test]\ncommand = \"x\"\ndepends_on = [\"notch/build\", \"notch/test\", \"notch/nope\"]\n"
                                         "[targets.build]\ncommand = \"x\"\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "7:15: depends_on names this project's own target 'notch/build': write 'build'",
                                "7:30: depends_on names this project's own target 'notch/test': write 'test'",
                                "7:44: depends_on names this project's own target 'notch/nope': write 'nope'",
                        }));
}

TEST(ProjectLoaderTest, ARepeatedQualifiedDependencyIsOnlyReportedAsRepeated) {
    const TempDir temp;

    const auto problems = targetProblems(temp,
                                         "[targets.test]\ncommand = \"x\"\n"
                                         "depends_on = [\n\"core/build\",\n\"core/build\",\n\"core/\",\n\"core/\",\n\"notch/x\",\n\"notch/x\",\n]\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "9:1: depends_on lists 'core/build' more than once",
                                "10:1: invalid dependency 'core/': expected <target> or <project>/<target>",
                                "11:1: depends_on lists 'core/' more than once",
                                "12:1: depends_on names this project's own target 'notch/x': write 'x'",
                                "13:1: depends_on lists 'notch/x' more than once",
                        }));
}

TEST(ProjectLoaderTest, AMissingProjectNameAddsNoProblemsForQualifiedDependencies) {
    const TempDir temp;

    EXPECT_EQ(problemsIn(temp, "[project]\nversion = \"0.1.0\"\n[targets.build]\ncommand = \"x\"\ndepends_on = [\"core/build\"]\n"),
              std::vector<std::string>{"1:1: [project] is missing required key 'name'"});
}

TEST(ProjectLoaderTest, AnInvalidProjectNameAddsNoProblemsForQualifiedDependencies) {
    const TempDir temp;

    EXPECT_EQ(problemsIn(temp, "[project]\nname = \"App\"\nversion = \"0.1.0\"\n[targets.build]\ncommand = \"x\"\ndepends_on = [\"app/build\"]\n"),
              std::vector<std::string>{"2:8: invalid project name 'App': use lowercase letters, digits, '-' and '_', starting with a letter or digit"});
}

TEST(ProjectLoaderTest, ATargetWithAnInvalidNameCountsAsDeclared) {
    const TempDir temp;

    const auto problems = targetProblems(temp,
                                         "[targets.Build]\ncommand = \"x\"\n"
                                         "[targets.test]\ncommand = \"x\"\ndepends_on = [\"Build\"]\n");

    EXPECT_EQ(problems, std::vector<std::string>{
                                "5:10: invalid target name 'Build': use lowercase letters, digits, '-', '_' and ':', starting with a letter or digit"});
}

TEST(ProjectLoaderTest, ReportsATwoTargetCycleOnceAtTheFirstTargetsDependsOn) {
    const TempDir temp;

    const auto problems = targetProblems(temp,
                                         "[targets.b]\ncommand = \"x\"\ndepends_on = [\"a\"]\n"
                                         "[targets.a]\ncommand = \"x\"\ndepends_on = [\"b\"]\n");

    EXPECT_EQ(problems, std::vector<std::string>{"10:14: dependency cycle: a -> b -> a"});
}

TEST(ProjectLoaderTest, ReportsAThreeTargetCycleOnce) {
    const TempDir temp;

    const auto problems = targetProblems(temp,
                                         "[targets.a]\ncommand = \"x\"\ndepends_on = [\"c\"]\n"
                                         "[targets.b]\ncommand = \"x\"\ndepends_on = [\"a\"]\n"
                                         "[targets.c]\ncommand = \"x\"\ndepends_on = [\"b\"]\n");

    EXPECT_EQ(problems, std::vector<std::string>{"7:14: dependency cycle: a -> c -> b -> a"});
}

TEST(ProjectLoaderTest, ReportsOverlappingCyclesEachAtItsFirstTargetsDependsOn) {
    const TempDir temp;

    const auto problems = targetProblems(temp,
                                         "[targets.a]\ncommand = \"x\"\ndepends_on = [\"b\"]\n"
                                         "[targets.b]\ncommand = \"x\"\ndepends_on = [\"a\", \"c\"]\n"
                                         "[targets.c]\ncommand = \"x\"\ndepends_on = [\"b\"]\n");

    EXPECT_EQ(problems, (std::vector<std::string>{"7:14: dependency cycle: a -> b -> a", "10:14: dependency cycle: b -> c -> b"}));
}

// Parallel Targets

// Two valid Targets with Steps to list, a and b, in four lines.
constexpr std::string_view kListedTargets =
        "[targets.a]\ncommand = \"x\"\n"
        "[targets.b]\ncommand = \"x\"\n";

// The problems of a file with dev on line 5, whose keys are on line 6 and on, and
// then the Targets in kListedTargets.
std::vector<std::string> devProblems(const TempDir &temp, std::string_view keys) {
    return targetProblems(temp, "[targets.dev]\n" + std::string(keys) + std::string(kListedTargets));
}

TEST(ProjectLoaderTest, RejectsCommandWithParallelAtTheParallelKey) {
    const TempDir temp;

    EXPECT_EQ(devProblems(temp, "command = \"x\"\n  parallel = [\"a\"]\n"),
              std::vector<std::string>{"7:3: [targets.dev] has both 'command' and 'parallel': use one of them"});
}

TEST(ProjectLoaderTest, ChecksTheEntriesOfParallelAlsoWithACommand) {
    const TempDir temp;

    EXPECT_EQ(devProblems(temp, "parallel = [\"a\", \"nope\"]\ncommand = \"x\"\n"),
              (std::vector<std::string>{
                      "6:1: [targets.dev] has both 'command' and 'parallel': use one of them",
                      "6:18: parallel names unknown target 'nope'",
              }));
}

TEST(ProjectLoaderTest, RejectsCwdAndEnvWithParallelAtTheirKeys) {
    const TempDir temp;

    EXPECT_EQ(devProblems(temp, "parallel = [\"a\"]\n cwd = \"web\"\nenv = { A = \"1\" }\n"),
              (std::vector<std::string>{
                      "7:2: 'cwd' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists",
                      "8:1: 'env' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists",
              }));
}

TEST(ProjectLoaderTest, RejectsAnEnvTableWithParallelAtItsKey) {
    const TempDir temp;

    EXPECT_EQ(devProblems(temp, "parallel = [\"a\"]\n[targets.dev.env]\nA = \"1\"\n"),
              std::vector<std::string>{"7:14: 'env' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists"});
}

TEST(ProjectLoaderTest, ParallelThatIsNotAnArrayOfStringsIsAWrongType) {
    const TempDir temp;

    for (const std::string value : {"\"a\"", "1", "[1]", "[\"a\", 2]", "{ a = \"b\" }"}) {
        EXPECT_EQ(devProblems(temp, "parallel = " + value + "\n"), std::vector<std::string>{"6:12: parallel must be an array of strings"}) << value;
    }
}

TEST(ProjectLoaderTest, RejectsAnEmptyParallelList) {
    const TempDir temp;

    EXPECT_EQ(devProblems(temp, "parallel = []\n"), std::vector<std::string>{"6:12: parallel must not be empty"});
}

TEST(ProjectLoaderTest, RejectsEveryBadParallelEntryAtTheEntry) {
    const TempDir temp;

    const auto problems = devProblems(temp,
                                      "parallel = [\n"
                                      "\"dev\",\n"
                                      "\"a\",\n"
                                      "\"a\",\n"
                                      "\"core/\",\n"
                                      "\"a/b/c\",\n"
                                      "\"notch/b\",\n"
                                      "\"nope\",\n"
                                      "\"\",\n"
                                      "]\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "7:1: target 'dev' cannot run itself in parallel",
                                "9:1: parallel lists 'a' more than once",
                                "10:1: invalid parallel target 'core/': expected <target> or <project>/<target>",
                                "11:1: invalid parallel target 'a/b/c': expected <target> or <project>/<target>",
                                "12:1: parallel names this project's own target 'notch/b': write 'b'",
                                "13:1: parallel names unknown target 'nope'",
                                "14:1: parallel names unknown target ''",
                        }));
}

TEST(ProjectLoaderTest, AParallelEntryOnlyGetsTheFirstProblemThatApplies) {
    const TempDir temp;

    // Repeated entries that are also the Target itself, malformed, qualified with
    // this Project, unknown, a Parallel Target, or blocked.
    const auto problems = targetProblems(temp,
                                         "[targets.dev]\n"
                                         "depends_on = [\"a\", \"nested\"]\n"
                                         "parallel = [\n"
                                         "\"dev\",\n\"dev\",\n"
                                         "\"core/\",\n\"core/\",\n"
                                         "\"notch/a\",\n\"notch/a\",\n"
                                         "\"nope\",\n\"nope\",\n"
                                         "\"nested\",\n\"nested\",\n"
                                         "\"a\",\n\"a\",\n"
                                         "]\n"
                                         "[targets.nested]\nparallel = [\"b\"]\n" +
                                                 std::string(kListedTargets));

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "8:1: target 'dev' cannot run itself in parallel",
                                "9:1: target 'dev' cannot run itself in parallel",
                                "10:1: invalid parallel target 'core/': expected <target> or <project>/<target>",
                                "11:1: parallel lists 'core/' more than once",
                                "12:1: parallel names this project's own target 'notch/a': write 'a'",
                                "13:1: parallel lists 'notch/a' more than once",
                                "14:1: parallel names unknown target 'nope'",
                                "15:1: parallel lists 'nope' more than once",
                                "16:1: parallel lists 'nested', which has a 'parallel' list itself",
                                "17:1: parallel lists 'nested' more than once",
                                "18:1: parallel lists 'a', but 'dev' depends on it",
                                "19:1: parallel lists 'a' more than once",
                        }));
}

TEST(ProjectLoaderTest, ATargetWithAWrongParallelValueCountsAsAParallelTarget) {
    const TempDir temp;

    const auto problems = devProblems(temp,
                                      "parallel = [\"a\", \"nested\"]\n"
                                      "[targets.nested]\nparallel = 1\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "6:18: parallel lists 'nested', which has a 'parallel' list itself",
                                "8:12: parallel must be an array of strings",
                        }));
}

TEST(ProjectLoaderTest, RejectsAnEntryThatTheParallelTargetDependsOn) {
    const TempDir temp;

    EXPECT_EQ(devProblems(temp, "depends_on = [\"b\"]\nparallel = [\"a\", \"b\"]\n"),
              std::vector<std::string>{"7:18: parallel lists 'b', but 'dev' depends on it"});
}

TEST(ProjectLoaderTest, RejectsAnEntryThatIsDependedOnThroughAThirdTarget) {
    const TempDir temp;

    const auto by_dev = devProblems(temp,
                                    "depends_on = [\"setup\"]\nparallel = [\"a\", \"b\"]\n"
                                    "[targets.setup]\ncommand = \"x\"\ndepends_on = [\"b\"]\n");
    const auto by_entry = devProblems(temp,
                                      "parallel = [\"b\", \"core/x\", \"c\"]\n"
                                      "[targets.c]\ncommand = \"x\"\ndepends_on = [\"setup\"]\n"
                                      "[targets.setup]\nparallel = [\"b\"]\n");

    EXPECT_EQ(by_dev, std::vector<std::string>{"7:18: parallel lists 'b', but 'dev' depends on it"});
    EXPECT_EQ(by_entry, std::vector<std::string>{"6:13: parallel lists 'b', but 'c' depends on it"});
}

TEST(ProjectLoaderTest, ReportsACycleThroughAParallelEntryAtTheListThatLeadsOn) {
    const TempDir temp;

    // dev lists server, which depends on dev again.
    const auto from_parallel = targetProblems(temp,
                                              "[targets.dev]\nparallel = [\"server\"]\n"
                                              "[targets.server]\ncommand = \"x\"\ndepends_on = [\"dev\"]\n");
    const auto from_depends_on = targetProblems(temp,
                                                "[targets.dev]\nparallel = [\"api\"]\n"
                                                "[targets.api]\ncommand = \"x\"\ndepends_on = [\"dev\"]\n");

    EXPECT_EQ(from_parallel, std::vector<std::string>{"6:12: dependency cycle: dev -> server -> dev"});
    EXPECT_EQ(from_depends_on, std::vector<std::string>{"9:14: dependency cycle: api -> dev -> api"});
}

TEST(ProjectLoaderTest, ACycleThatBothListsLeadToIsReportedAtDependsOn) {
    const TempDir temp;

    const auto problems = targetProblems(temp,
                                         "[targets.dev]\nparallel = [\"server\"]\ndepends_on = [\"server\"]\n"
                                         "[targets.server]\ncommand = \"x\"\ndepends_on = [\"dev\"]\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "6:13: parallel lists 'server', but 'dev' depends on it",
                                "7:14: dependency cycle: dev -> server -> dev",
                        }));
}

TEST(ProjectLoaderTest, ACycleOfParallelTargetsIsReportedNextToTheirNesting) {
    const TempDir temp;

    const auto problems = targetProblems(temp, "[targets.x]\nparallel = [\"y\"]\n[targets.y]\nparallel = [\"x\"]\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "6:12: dependency cycle: x -> y -> x",
                                "6:13: parallel lists 'y', which has a 'parallel' list itself",
                                "8:13: parallel lists 'x', which has a 'parallel' list itself",
                        }));
}

// Inputs and Outputs

// The problems of a file with the Target build, whose keys after command are on line
// 7 and on.
std::vector<std::string> buildProblems(const TempDir &temp, std::string_view keys) {
    return targetProblems(temp, "[targets.build]\ncommand = \"x\"\n" + std::string(keys));
}

// The Target build of a file in which it has a command and keys, on line 7 and on.
Target loadBuild(const TempDir &temp, std::string_view keys) {
    return loadTarget(temp, "[targets.build]\ncommand = \"x\"\n" + std::string(keys)).targets.at("build");
}

TEST(ProjectLoaderTest, LoadsInputsAndOutputsAsWrittenWithTheirPositions) {
    const TempDir temp;

    const Target target = loadBuild(temp,
                                    "inputs = [\"src/**\", \"!src/**/*.spec.ts\",\n"
                                    "  \"./../../package-lock.json\"]\n"
                                    "inputs_env = [\"NODE_ENV\", \"CI\"]\n"
                                    "outputs = [\"dist/\", \"!a\"]\n");

    EXPECT_EQ(pathLines(target.inputs), (std::vector<std::string>{"7:11: src/**", "7:21: !src/**/*.spec.ts", "8:3: ./../../package-lock.json"}));
    EXPECT_EQ(target.inputs_env, (std::vector<std::string>{"NODE_ENV", "CI"}));
    EXPECT_EQ(pathLines(target.outputs), (std::vector<std::string>{"10:12: dist/", "10:21: !a"}));
}

TEST(ProjectLoaderTest, ATargetWithoutInputsAndOutputsHasNone) {
    const TempDir temp;

    const Target target = loadBuild(temp, "");

    EXPECT_TRUE(target.inputs.empty());
    EXPECT_TRUE(target.inputs_env.empty());
    EXPECT_TRUE(target.outputs.empty());
}

TEST(ProjectLoaderTest, AcceptsEmptyInputsEnvAndOutputs) {
    const TempDir temp;

    const Target target = loadBuild(temp, "inputs = [\"src\"]\ninputs_env = []\noutputs = []\n");

    EXPECT_EQ(pathLines(target.inputs), std::vector<std::string>{"7:11: src"});
    EXPECT_TRUE(target.inputs_env.empty());
    EXPECT_TRUE(target.outputs.empty());
}

TEST(ProjectLoaderTest, AcceptsOutputsWithoutInputs) {
    const TempDir temp;

    EXPECT_EQ(pathLines(loadBuild(temp, "outputs = [\"dist\"]\n").outputs), std::vector<std::string>{"7:12: dist"});
}

TEST(ProjectLoaderTest, AcceptsTheProjectRootAndAFolderAboveItAsInputs) {
    const TempDir temp;

    EXPECT_EQ(pathLines(loadBuild(temp, "inputs = [\".\", \"..\"]\n").inputs), (std::vector<std::string>{"7:11: .", "7:16: .."}));
}

TEST(ProjectLoaderTest, DifferentTextsForTheSamePathAreNotRepeated) {
    const TempDir temp;

    const Target target = loadBuild(temp, "inputs = [\"src\", \"src/\", \"!src\"]\noutputs = [\"dist\", \"./dist\"]\n");

    EXPECT_EQ(target.inputs.size(), 3U);
    EXPECT_EQ(target.outputs.size(), 2U);
}

TEST(ProjectLoaderTest, InputsAndOutputsThatAreNotArraysOfStringsAreAWrongType) {
    const TempDir temp;

    for (const std::string value : {"\"a\"", "1", "[1]", "[\"a\", 2]", "{ a = \"b\" }"}) {
        EXPECT_EQ(buildProblems(temp, "inputs = " + value + "\ninputs_env = " + value + "\noutputs = " + value + "\n"),
                  (std::vector<std::string>{
                          "7:10: inputs must be an array of strings",
                          "8:14: inputs_env must be an array of strings",
                          "9:11: outputs must be an array of strings",
                  }))
                << value;
    }
}

TEST(ProjectLoaderTest, RejectsEmptyInputs) {
    const TempDir temp;

    EXPECT_EQ(buildProblems(temp, "inputs = []\n"), std::vector<std::string>{"7:10: inputs must not be empty"});
}

TEST(ProjectLoaderTest, RejectsInputsThatOnlyExclude) {
    const TempDir temp;

    EXPECT_EQ(buildProblems(temp, "inputs = [\"!a\", \"!b\"]\n"), std::vector<std::string>{"7:10: inputs needs an entry without '!'"});
}

TEST(ProjectLoaderTest, InputsThatOnlyExcludeAreReportedNextToTheProblemsOfTheEntries) {
    const TempDir temp;

    EXPECT_EQ(buildProblems(temp, "inputs = [\"!\"]\n"),
              (std::vector<std::string>{
                      "7:10: inputs needs an entry without '!'",
                      "7:11: invalid input '!': expected a relative path or pattern, with '..' only at the start",
              }));
}

TEST(ProjectLoaderTest, RejectsARepeatedInputOrOutputAtTheRepeatedEntry) {
    const TempDir temp;

    EXPECT_EQ(buildProblems(temp, "inputs = [\"a\", \"b\", \"a\"]\ninputs_env = [\"A\", \"A\"]\noutputs = [\"c\", \"c\"]\n"),
              (std::vector<std::string>{
                      "7:21: inputs lists 'a' more than once",
                      "8:20: inputs_env lists 'A' more than once",
                      "9:17: outputs lists 'c' more than once",
              }));
}

TEST(ProjectLoaderTest, ARepeatedInvalidEntryIsOnlyReportedAsRepeated) {
    const TempDir temp;

    EXPECT_EQ(buildProblems(temp, "inputs = [\"/a\", \"/a\"]\ninputs_env = [\"1\", \"1\"]\noutputs = [\"*\", \"*\"]\n"),
              (std::vector<std::string>{
                      "7:11: invalid input '/a': expected a relative path or pattern, with '..' only at the start",
                      "7:17: inputs lists '/a' more than once",
                      "8:15: invalid environment variable name '1'",
                      "8:20: inputs_env lists '1' more than once",
                      "9:12: invalid output '*': expected a relative path without '*', with '..' only at the start",
                      "9:17: outputs lists '*' more than once",
              }));
}

TEST(ProjectLoaderTest, RejectsInvalidInputPathsAtTheEntry) {
    const TempDir temp;

    for (const std::string entry : {"", "!", "/abs", "!/abs", "a/..", "!a/../b", "../a/../b", "/src**"}) {
        EXPECT_EQ(buildProblems(temp, "inputs = [\"ok\", \"" + entry + "\"]\n"),
                  std::vector<std::string>{"7:17: invalid input '" + entry + "': expected a relative path or pattern, with '..' only at the start"});
    }
}

TEST(ProjectLoaderTest, RejectsADoubleStarNextToOtherCharactersAtTheEntry) {
    const TempDir temp;

    for (const std::string entry : {"src**", "!src/**.ts", "a/***/b"}) {
        EXPECT_EQ(buildProblems(temp, "inputs = [\"ok\", \"" + entry + "\"]\n"),
                  std::vector<std::string>{"7:17: invalid input '" + entry + "': '**' must be a whole folder name"});
    }
}

TEST(ProjectLoaderTest, RejectsInvalidOutputPathsAtTheEntry) {
    const TempDir temp;

    for (const std::string entry : {"", "/abs", "a/..", "dist/*", "**"}) {
        EXPECT_EQ(buildProblems(temp, "outputs = [\"ok\", \"" + entry + "\"]\n"),
                  std::vector<std::string>{"7:18: invalid output '" + entry + "': expected a relative path without '*', with '..' only at the start"});
    }
}

TEST(ProjectLoaderTest, RejectsAnOutputThatHoldsTheWholeProject) {
    const TempDir temp;

    const std::vector<std::string> entries = {".", "./", "..", "../..", "../" + temp.path().filename().string()};
    for (const std::string &entry : entries) {
        EXPECT_EQ(buildProblems(temp, "outputs = [\"" + entry + "\"]\n"),
                  std::vector<std::string>{"7:12: invalid output '" + entry + "': it holds the whole project"});
    }
}

TEST(ProjectLoaderTest, AcceptsAnOutputNextToTheProject) {
    const TempDir temp;

    EXPECT_EQ(pathLines(loadBuild(temp, "outputs = [\"../dist\"]\n").outputs), std::vector<std::string>{"7:12: ../dist"});
}

TEST(ProjectLoaderTest, RejectsInvalidNamesInInputsEnvAtTheEntry) {
    const TempDir temp;

    EXPECT_EQ(buildProblems(temp, "inputs = [\"a\"]\ninputs_env = [\"OK\", \"1X\", \"\"]\n"),
              (std::vector<std::string>{
                      "8:21: invalid environment variable name '1X'",
                      "8:27: invalid environment variable name ''",
              }));
}

TEST(ProjectLoaderTest, RejectsInputsEnvWithoutInputsAtTheKey) {
    const TempDir temp;

    for (const std::string value : {"[\"A\"]", "[]"}) {
        EXPECT_EQ(buildProblems(temp, " inputs_env = " + value + "\n"), std::vector<std::string>{"7:2: 'inputs_env' needs 'inputs' in [targets.build]"}) << value;
    }
}

TEST(ProjectLoaderTest, InputsWithAProblemStillCountForInputsEnv) {
    const TempDir temp;

    EXPECT_EQ(buildProblems(temp, "inputs = []\ninputs_env = [\"A\"]\n"), std::vector<std::string>{"7:10: inputs must not be empty"});
}

TEST(ProjectLoaderTest, RejectsInputsAndOutputsWithParallelAtTheirKeys) {
    const TempDir temp;

    EXPECT_EQ(devProblems(temp, "parallel = [\"a\"]\ninputs = [\"src\"]\n inputs_env = [\"A\"]\noutputs = [\"dist\"]\n"),
              (std::vector<std::string>{
                      "7:1: 'inputs' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists",
                      "8:2: 'inputs_env' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists",
                      "9:1: 'outputs' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists",
              }));
}

TEST(ProjectLoaderTest, InputsEnvWithParallelDoesNotAlsoNeedInputs) {
    const TempDir temp;

    EXPECT_EQ(devProblems(temp, "parallel = [\"a\"]\ninputs_env = [\"A\"]\n"),
              std::vector<std::string>{"7:1: 'inputs_env' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists"});
}

TEST(ProjectLoaderTest, ChecksTheValuesOfInputsAndOutputsAlsoWithParallel) {
    const TempDir temp;

    EXPECT_EQ(devProblems(temp, "parallel = [\"a\"]\ninputs = []\noutputs = [\".\"]\n"),
              (std::vector<std::string>{
                      "7:1: 'inputs' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists",
                      "7:10: inputs must not be empty",
                      "8:1: 'outputs' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists",
                      "8:12: invalid output '.': it holds the whole project",
              }));
}

// Shared Inputs

// kProjectTable with inputs, a TOML value that starts at 4:10, and a Target build whose
// inputs, which start at 8:10, are target_inputs.
std::string sharedInputsFile(std::string_view inputs, std::string_view target_inputs = "[\"src\"]") {
    return std::string(kProjectTable) + "inputs = " + std::string(inputs) + "\n[targets.build]\ncommand = \"x\"\n\ninputs = " + std::string(target_inputs) + "\n";
}

TEST(ProjectLoaderTest, LoadsSharedInputsAsWrittenWithTheirPositions) {
    const TempDir temp;

    const Project project = loadContent(temp, sharedInputsFile("[\"**\", \"!node_modules\",\n  \"@contracts\"]"));

    EXPECT_EQ(pathLines(project.inputs), (std::vector<std::string>{"4:11: **", "4:17: !node_modules", "5:3: @contracts"}));
}

TEST(ProjectLoaderTest, AProjectWithoutInputsHasNoSharedInputs) {
    const TempDir temp;

    EXPECT_TRUE(loadContent(temp, kProjectTable).inputs.empty());
}

TEST(ProjectLoaderTest, AcceptsSharedInputsThatOnlyNameProjects) {
    const TempDir temp;

    const Project project = loadContent(temp, sharedInputsFile("[\"@core\", \"@2_b-c\"]"));

    EXPECT_EQ(pathLines(project.inputs), (std::vector<std::string>{"4:11: @core", "4:20: @2_b-c"}));
}

TEST(ProjectLoaderTest, ATargetCanNameItsOwnProjectAndOthersInInputs) {
    const TempDir temp;

    const Project project = loadContent(temp, sharedInputsFile("[\"src\"]", "[\"@notch\", \"@core\"]"));

    EXPECT_EQ(pathLines(project.targets.at("build").inputs), (std::vector<std::string>{"8:11: @notch", "8:21: @core"}));
}

TEST(ProjectLoaderTest, ATargetCanNameAnotherProjectWhenItsOwnHasNoInputs) {
    const TempDir temp;

    EXPECT_EQ(pathLines(loadBuild(temp, "inputs = [\"@core\"]\n").inputs), std::vector<std::string>{"7:11: @core"});
}

TEST(ProjectLoaderTest, AnEntryIsAPathWhenItsAtSignIsNotAtTheStart) {
    const TempDir temp;

    const Project project = loadContent(temp, sharedInputsFile("[\"./@x\", \"!./@x\", \"src/@Core/**\"]", "[\"./@x\", \"!./@x\", \"src/@Core/**\"]"));

    EXPECT_EQ(project.inputs.size(), 3U);
    EXPECT_EQ(project.targets.at("build").inputs.size(), 3U);
}

TEST(ProjectLoaderTest, AnAtSignHasNoMeaningInOutputs) {
    const TempDir temp;

    EXPECT_EQ(pathLines(loadBuild(temp, "outputs = [\"@notch\", \"@Core/x\", \"!@a\"]\n").outputs),
              (std::vector<std::string>{"7:12: @notch", "7:22: @Core/x", "7:33: !@a"}));
}

TEST(ProjectLoaderTest, SharedInputsHaveTheSameProblemsAsThoseOfATarget) {
    const TempDir temp;
    const std::string bad_path = "': expected a relative path or pattern, with '..' only at the start";

    EXPECT_EQ(problemsIn(temp, sharedInputsFile("\"src\"")), std::vector<std::string>{"4:10: inputs must be an array of strings"});
    EXPECT_EQ(problemsIn(temp, sharedInputsFile("[]")), std::vector<std::string>{"4:10: inputs must not be empty"});
    EXPECT_EQ(problemsIn(temp, sharedInputsFile("[\"!a\"]")), std::vector<std::string>{"4:10: inputs needs an entry without '!'"});
    EXPECT_EQ(problemsIn(temp, sharedInputsFile("[\"a\", \"a\", \"/b\", \"c**\"]")),
              (std::vector<std::string>{
                      "4:16: inputs lists 'a' more than once",
                      "4:21: invalid input '/b" + bad_path,
                      "4:27: invalid input 'c**': '**' must be a whole folder name",
              }));
}

TEST(ProjectLoaderTest, RejectsAnAtSignWithoutExactlyAProjectNameAfterIt) {
    const TempDir temp;

    for (const std::string entry : {"@", "@Core", "@core/src", "@angular/core/**", "@@core", "@-a", "@/..", "@a**"}) {
        const std::string list = "[\"ok\", \"" + entry + "\"]";
        const std::string problem = "invalid input '" + entry + "': expected @<project>, or './@...' for a path";

        EXPECT_EQ(problemsIn(temp, sharedInputsFile(list)), std::vector<std::string>{"4:17: " + problem});
        EXPECT_EQ(problemsIn(temp, sharedInputsFile("[\"src\"]", list)), std::vector<std::string>{"8:17: " + problem});
    }
}

TEST(ProjectLoaderTest, RejectsExcludingAProject) {
    const TempDir temp;

    for (const std::string entry : {"!@", "!@core", "!@notch", "!@Core/**", "!@a/.."}) {
        const std::string list = "[\"ok\", \"" + entry + "\"]";
        const std::string problem = "invalid input '" + entry + "': '!' cannot exclude a project, write '!./@...' for a path";

        EXPECT_EQ(problemsIn(temp, sharedInputsFile(list)), std::vector<std::string>{"4:17: " + problem});
        EXPECT_EQ(problemsIn(temp, sharedInputsFile("[\"src\"]", list)), std::vector<std::string>{"8:17: " + problem});
    }
}

TEST(ProjectLoaderTest, RejectsSharedInputsThatIncludeTheirOwnProject) {
    const TempDir temp;

    EXPECT_EQ(problemsIn(temp, sharedInputsFile("[\"src\", \"@notch\"]")), std::vector<std::string>{"4:18: project 'notch' cannot include its own inputs"});
}

TEST(ProjectLoaderTest, SharedInputsMayComeBeforeTheNameOfTheirProject) {
    const TempDir temp;

    EXPECT_EQ(problemsIn(temp, "[project]\ninputs = [\"@notch\"]\nname = \"notch\"\nversion = \"0.1.0\"\n"),
              std::vector<std::string>{"2:11: project 'notch' cannot include its own inputs"});
}

TEST(ProjectLoaderTest, RejectsATargetThatNamesItsOwnProjectWithoutInputs) {
    const TempDir temp;

    EXPECT_EQ(buildProblems(temp, "inputs = [\"src\", \"@notch\"]\n"), std::vector<std::string>{"7:18: inputs names project 'notch', which has no inputs"});
}

TEST(ProjectLoaderTest, ATargetMayNameItsOwnProjectWhenThatHasAnInputsKeyWithAProblem) {
    const TempDir temp;

    EXPECT_EQ(problemsIn(temp, sharedInputsFile("[]", "[\"@notch\"]")), std::vector<std::string>{"4:10: inputs must not be empty"});
    EXPECT_EQ(problemsIn(temp, sharedInputsFile("1", "[\"@notch\"]")), std::vector<std::string>{"4:10: inputs must be an array of strings"});
}

TEST(ProjectLoaderTest, ARepeatedEntryThatNamesAProjectIsOnlyReportedAsRepeated) {
    const TempDir temp;

    EXPECT_EQ(problemsIn(temp, sharedInputsFile("[\"@notch\", \"@notch\", \"@\", \"@\", \"!@a\", \"!@a\"]")),
              (std::vector<std::string>{
                      "4:11: project 'notch' cannot include its own inputs",
                      "4:21: inputs lists '@notch' more than once",
                      "4:31: invalid input '@': expected @<project>, or './@...' for a path",
                      "4:36: inputs lists '@' more than once",
                      "4:41: invalid input '!@a': '!' cannot exclude a project, write '!./@...' for a path",
                      "4:48: inputs lists '!@a' more than once",
              }));
}

TEST(ProjectLoaderTest, WithoutAValidProjectNameNoEntryNamesTheOwnProject) {
    const TempDir temp;
    const std::string inputs = "inputs = [\"@notch\"]\n";
    const std::string target = "[targets.build]\ncommand = \"x\"\n" + inputs;

    EXPECT_EQ(problemsIn(temp, "[project]\nversion = \"0.1.0\"\n" + inputs + target), std::vector<std::string>{"1:1: [project] is missing required key 'name'"});
    EXPECT_EQ(problemsIn(temp, "[project]\nversion = \"0.1.0\"\n" + target), std::vector<std::string>{"1:1: [project] is missing required key 'name'"});
    EXPECT_EQ(problemsIn(temp, target), std::vector<std::string>{"0:0: missing required table [project]"});
}

// Services

TEST(ProjectLoaderTest, LoadsAServiceWithTheDefaultTimeLimit) {
    const TempDir temp;

    const Target target = loadBuild(temp, "ready = \" test -f a \"\n");

    EXPECT_EQ(target.ready, " test -f a ");
    EXPECT_EQ(target.ready_timeout, std::chrono::seconds(60));
    EXPECT_EQ(target.steps, std::vector<std::string>{"x"});
}

TEST(ProjectLoaderTest, ATargetWithoutReadyIsNoService) {
    const TempDir temp;

    EXPECT_EQ(loadBuild(temp, "").ready, "");
}

TEST(ProjectLoaderTest, AcceptsTheFirstAndLastReadyTimeout) {
    const TempDir temp;

    EXPECT_EQ(loadBuild(temp, "ready = \"x\"\nready_timeout = 1\n").ready_timeout, std::chrono::seconds(1));
    EXPECT_EQ(loadBuild(temp, "ready = \"x\"\nready_timeout = 86400\n").ready_timeout, std::chrono::seconds(86400));
}

TEST(ProjectLoaderTest, RejectsAReadyTimeoutThatIsNoWholeNumberInRange) {
    const TempDir temp;

    for (const std::string value : {"0", "86401", "-1", "9223372036854775807", "1.5", "60.0", "\"60\"", "true", "[60]"}) {
        EXPECT_EQ(buildProblems(temp, "ready = \"x\"\nready_timeout = " + value + "\n"),
                  std::vector<std::string>{"8:17: ready_timeout must be a whole number of seconds from 1 to 86400"})
                << value;
    }
}

TEST(ProjectLoaderTest, RejectsAReadyThatIsNotAString) {
    const TempDir temp;

    for (const std::string value : {"1", "true", "[\"x\"]", "{ url = \"x\" }"}) {
        EXPECT_EQ(buildProblems(temp, "ready = " + value + "\n"), std::vector<std::string>{"7:9: ready must be a string"}) << value;
    }
}

TEST(ProjectLoaderTest, RejectsABlankReady) {
    const TempDir temp;

    for (const std::string value : {"\"\"", "\"  \"", "\"\\t\\n\""}) {
        EXPECT_EQ(buildProblems(temp, "ready = " + value + "\n"), std::vector<std::string>{"7:9: ready must not be empty"}) << value;
    }
}

TEST(ProjectLoaderTest, RejectsReadyTimeoutWithoutReadyAtTheKey) {
    const TempDir temp;

    EXPECT_EQ(buildProblems(temp, " ready_timeout = 5\n"), std::vector<std::string>{"7:2: 'ready_timeout' needs 'ready' in [targets.build]"});
    EXPECT_EQ(buildProblems(temp, " ready_timeout = 0\n"),
              (std::vector<std::string>{
                      "7:2: 'ready_timeout' needs 'ready' in [targets.build]",
                      "7:18: ready_timeout must be a whole number of seconds from 1 to 86400",
              }));
}

TEST(ProjectLoaderTest, RejectsInputsWithReadyAtTheInputsKey) {
    const TempDir temp;

    EXPECT_EQ(buildProblems(temp, "ready = \"x\"\n inputs = [\"src\"]\ninputs_env = [\"A\"]\n"),
              std::vector<std::string>{"8:2: 'inputs' cannot be used with 'ready' in [targets.build]: a service is never up to date"});
    EXPECT_EQ(buildProblems(temp, "inputs = []\nready = \"x\"\n"),
              (std::vector<std::string>{
                      "7:1: 'inputs' cannot be used with 'ready' in [targets.build]: a service is never up to date",
                      "7:10: inputs must not be empty",
              }));
}

TEST(ProjectLoaderTest, AServiceMayHaveOutputs) {
    const TempDir temp;

    EXPECT_EQ(pathLines(loadBuild(temp, "ready = \"x\"\noutputs = [\"dist\"]\n").outputs), std::vector<std::string>{"8:12: dist"});
}

TEST(ProjectLoaderTest, AServiceNeedsACommand) {
    const TempDir temp;

    EXPECT_EQ(targetProblems(temp, "[targets.mail]\nready = \"x\"\n"), std::vector<std::string>{"5:1: [targets.mail] is missing required key 'command'"});
}

TEST(ProjectLoaderTest, RejectsReadyAndReadyTimeoutWithParallelAtTheirKeys) {
    const TempDir temp;

    EXPECT_EQ(devProblems(temp, "parallel = [\"a\"]\n ready = \"x\"\nready_timeout = 5\n"),
              (std::vector<std::string>{
                      "7:2: 'ready' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists",
                      "8:1: 'ready_timeout' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists",
              }));
}

TEST(ProjectLoaderTest, KeysOfAServiceNextToParallelOnlyGetTheParallelProblem) {
    const TempDir temp;

    EXPECT_EQ(devProblems(temp, "parallel = [\"a\"]\nready_timeout = 5\n"),
              std::vector<std::string>{"7:1: 'ready_timeout' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists"});
    EXPECT_EQ(devProblems(temp, "parallel = [\"a\"]\ninputs = [\"src\"]\nready = \"x\"\n"),
              (std::vector<std::string>{
                      "7:1: 'inputs' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists",
                      "8:1: 'ready' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists",
              }));
}

TEST(ProjectLoaderTest, ChecksTheValuesOfAServiceAlsoWithParallel) {
    const TempDir temp;

    EXPECT_EQ(devProblems(temp, "parallel = [\"a\"]\nready = \"\"\nready_timeout = 0\n"),
              (std::vector<std::string>{
                      "7:1: 'ready' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists",
                      "7:9: ready must not be empty",
                      "8:1: 'ready_timeout' cannot be used with 'parallel' in [targets.dev]: set it on the targets it lists",
                      "8:17: ready_timeout must be a whole number of seconds from 1 to 86400",
              }));
}

TEST(ProjectLoaderTest, AnEntryThatIsDependedOnMayBeAService) {
    const TempDir temp;

    const Project project = loadTarget(temp,
                                       "[targets.dev]\ndepends_on = [\"mail\"]\nparallel = [\"bundler\", \"server\", \"mail\"]\n"
                                       "[targets.bundler]\ncommand = \"x\"\nready = \"x\"\n"
                                       "[targets.mail]\ncommand = \"x\"\nready = \"x\"\n"
                                       "[targets.server]\ncommand = \"x\"\ndepends_on = [\"bundler\"]\n");

    EXPECT_EQ(targetNames(project.targets.at("dev").parallel), (std::vector<std::string>{"bundler", "server", "mail"}));
}

TEST(ProjectLoaderTest, RejectsAnEntryThatAServiceDependsOnUnlessItIsAService) {
    const TempDir temp;

    EXPECT_EQ(devProblems(temp,
                          "parallel = [\"a\", \"mail\"]\n"
                          "[targets.mail]\ncommand = \"x\"\nready = \"x\"\ndepends_on = [\"a\"]\n"),
              std::vector<std::string>{"6:13: parallel lists 'a', but 'mail' depends on it"});
}

TEST(ProjectLoaderTest, ATargetWithAWrongReadyValueCountsAsAService) {
    const TempDir temp;

    EXPECT_EQ(devProblems(temp,
                          "depends_on = [\"empty\", \"number\"]\nparallel = [\"empty\", \"number\"]\n"
                          "[targets.empty]\ncommand = \"x\"\nready = \"\"\nready_timeout = 5\n"
                          "[targets.number]\ncommand = \"x\"\nready = 1\nready_timeout = 5\n"),
              (std::vector<std::string>{
                      "10:9: ready must not be empty",
                      "14:9: ready must be a string",
              }));
}

TEST(ProjectLoaderTest, RejectsACycleThroughAService) {
    const TempDir temp;

    EXPECT_EQ(targetProblems(temp,
                             "[targets.mail]\ncommand = \"x\"\nready = \"x\"\ndepends_on = [\"seed\"]\n"
                             "[targets.seed]\ncommand = \"x\"\ndepends_on = [\"mail\"]\n"),
              std::vector<std::string>{"8:14: dependency cycle: mail -> seed -> mail"});
}

// Collecting every problem

TEST(ProjectLoaderTest, ReportsTheBrokenBehaviourExample) {
    const TempDir temp;
    const auto file = temp.write("notch.toml",
                                 "[project]\n"
                                 "name = \"notch\"\n"
                                 "version = \"0.1.0\"\n"
                                 "description = \"Project-agnostic project manager\"\n"
                                 "\n"
                                 "[targets.build]\n"
                                 "comand = \"cmake --build build/debug\"\n"
                                 "\n"
                                 "[targets.test]\n"
                                 "description = \"Run every test\"\n"
                                 "command = \"ctest --test-dir build/debug --output-on-failure\"\n"
                                 "depends_on = [\"bulid\"]\n");

    try {
        loadProject(file);
        FAIL() << "loadProject accepted the broken example";
    } catch (const ProjectError &error) {
        std::vector<std::string> lines;
        for (const Diagnostic &diagnostic : error.diagnostics()) {
            lines.push_back(formatDiagnostic(diagnostic));
        }
        const std::string prefix = file.string();
        EXPECT_EQ(lines, (std::vector<std::string>{
                                 prefix + ":6:1: [targets.build] is missing required key 'command'",
                                 prefix + ":7:1: unknown key 'comand' in [targets.build]",
                                 prefix + ":12:15: depends_on names unknown target 'bulid'",
                         }));
    }
}

TEST(ProjectLoaderTest, ReportsThreeIndependentProblemsInLineOrder) {
    const TempDir temp;

    const auto problems = problemsIn(temp,
                                     "[targets.zeta]\n"
                                     "command = \"\"\n"
                                     "\n"
                                     "[project]\n"
                                     "name = \"Notch\"\n"
                                     "version = \"0.1.0\"\n"
                                     "[targets.alpha]\n"
                                     "command = \"x\"\n"
                                     "depends_on = [\"nope\"]\n");

    EXPECT_EQ(problems, (std::vector<std::string>{
                                "2:11: command must not be empty",
                                "5:8: invalid project name 'Notch': use lowercase letters, digits, '-' and '_', starting with a letter or digit",
                                "9:15: depends_on names unknown target 'nope'",
                        }));
}

}  // namespace
}  // namespace notch
