#include "notch/project_printer.h"

#include <filesystem>
#include <sstream>
#include <string>

#include <gtest/gtest.h>

#include "notch/project.h"

namespace notch {
namespace {

Target target(const std::string &name, const std::string &description) {
    Target result;
    result.name = name;
    result.description = description;
    result.steps = {"make " + name};

    return result;
}

Project project(const std::string &description) {
    Project result;
    result.file = std::filesystem::path("/home/dev/notch/notch.toml");
    result.root = result.file.parent_path();
    result.name = "notch";
    result.version = "0.1.0";
    result.description = description;

    return result;
}

void add(Project &project, const Target &target) {
    project.targets.emplace(target.name, target);
}

std::string print(const Project &project) {
    std::ostringstream out;
    printProject(project, out);

    return out.str();
}

TEST(ProjectPrinterTest, PrintsTheSpecExampleExactly) {
    Project example = project("Project-agnostic project manager");
    add(example, target("test:unit", ""));
    add(example, target("test", "Run every test"));
    add(example, target("build", "Debug build, warnings as errors"));

    const std::string output = print(example);

    EXPECT_EQ(output,
              "name: notch\n"
              "version: 0.1.0\n"
              "description: Project-agnostic project manager\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets:\n"
              "  build      Debug build, warnings as errors\n"
              "  test       Run every test\n"
              "  test:unit\n");
}

TEST(ProjectPrinterTest, WithoutADescriptionLeavesOutTheDescriptionLine) {
    Project bare = project("");
    add(bare, target("build", "Build it"));

    const std::string output = print(bare);

    EXPECT_EQ(output,
              "name: notch\n"
              "version: 0.1.0\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets:\n"
              "  build  Build it\n");
}

TEST(ProjectPrinterTest, PrintsPrivateAsTheVersionOfAPrivateProject) {
    Project contracts = project("");
    contracts.version = "private";

    const std::string output = print(contracts);

    EXPECT_EQ(output,
              "name: notch\n"
              "version: private\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets: none\n");
}

TEST(ProjectPrinterTest, PrintsATagPatternThatIsSetAfterTheVersion) {
    for (const std::string pattern : {"core@{version}", "v{version}"}) {
        SCOPED_TRACE(pattern);
        Project tagged = project("Core library");
        tagged.tag_pattern = pattern;
        tagged.sets_tag_pattern = true;

        const std::string output = print(tagged);

        EXPECT_EQ(output,
                  "name: notch\n"
                  "version: 0.1.0\n"
                  "tag: " +
                          pattern +
                          "\n"
                          "description: Core library\n"
                          "root: /home/dev/notch\n"
                          "file: /home/dev/notch/notch.toml\n"
                          "\n"
                          "targets: none\n");
    }
}

TEST(ProjectPrinterTest, PrintsMainAfterTagAndBeforeDescription) {
    Project main_project = project("Core kernel");
    main_project.name = "axon";
    main_project.version = "0.2.0";
    main_project.tag_pattern = "axon@{version}";
    main_project.sets_tag_pattern = true;
    main_project.is_main = true;

    const std::string output = print(main_project);

    EXPECT_EQ(output,
              "name: axon\n"
              "version: 0.2.0\n"
              "tag: axon@{version}\n"
              "main: true\n"
              "description: Core kernel\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets: none\n");
}

TEST(ProjectPrinterTest, PrintsMainAfterTagWithoutDescription) {
    Project main_project = project("");
    main_project.name = "axon";
    main_project.version = "0.2.0";
    main_project.tag_pattern = "axon@{version}";
    main_project.sets_tag_pattern = true;
    main_project.is_main = true;

    const std::string output = print(main_project);

    EXPECT_EQ(output,
              "name: axon\n"
              "version: 0.2.0\n"
              "tag: axon@{version}\n"
              "main: true\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets: none\n");
}

TEST(ProjectPrinterTest, PrintsMainAfterVersionWithoutTagWithDescription) {
    Project main_project = project("Core kernel");
    main_project.is_main = true;

    const std::string output = print(main_project);

    EXPECT_EQ(output,
              "name: notch\n"
              "version: 0.1.0\n"
              "main: true\n"
              "description: Core kernel\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets: none\n");
}

TEST(ProjectPrinterTest, PrintsMainAfterVersionWithoutTagOrDescription) {
    Project main_project = project("");
    main_project.is_main = true;

    const std::string output = print(main_project);

    EXPECT_EQ(output,
              "name: notch\n"
              "version: 0.1.0\n"
              "main: true\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets: none\n");
}

TEST(ProjectPrinterTest, ProjectNotMarkedAsMainPrintsNothingAboutMain) {
    Project regular = project("Core kernel");
    regular.tag_pattern = "axon@{version}";
    regular.sets_tag_pattern = true;
    regular.is_main = false;

    const std::string output = print(regular);

    EXPECT_EQ(output,
              "name: notch\n"
              "version: 0.1.0\n"
              "tag: axon@{version}\n"
              "description: Core kernel\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets: none\n");
}

TEST(ProjectPrinterTest, PrintsBundledProjectsAfterTheDescription) {
    Project related = project("Core library");
    related.bundles = {{"types", "1.2.0"}};

    const std::string output = print(related);

    EXPECT_EQ(output,
              "name: notch\n"
              "version: 0.1.0\n"
              "description: Core library\n"
              "bundles: types 1.2.0\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets: none\n");
}

TEST(ProjectPrinterTest, PrintsUsedProjectsAfterTheDescription) {
    Project related = project("Core library");
    related.uses = {{"api", "1"}, {"auth", "3"}};

    const std::string output = print(related);

    EXPECT_EQ(output,
              "name: notch\n"
              "version: 0.1.0\n"
              "description: Core library\n"
              "uses: api 1, auth 3\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets: none\n");
}

TEST(ProjectPrinterTest, PrintsBundledProjectsBeforeUsedOnes) {
    Project related = project("Core library");
    related.bundles = {{"types", "1.2.0"}};
    related.uses = {{"api", "1"}, {"auth", "3"}};

    const std::string output = print(related);

    EXPECT_EQ(output,
              "name: notch\n"
              "version: 0.1.0\n"
              "description: Core library\n"
              "bundles: types 1.2.0\n"
              "uses: api 1, auth 3\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets: none\n");
}

TEST(ProjectPrinterTest, WithoutADescriptionRelationshipsFollowTheTagPattern) {
    Project related = project("");
    related.tag_pattern = "core@{version}";
    related.sets_tag_pattern = true;
    related.bundles = {{"types", "1.2.0"}};
    related.uses = {{"api", "1"}, {"auth", "3"}};

    const std::string output = print(related);

    EXPECT_EQ(output,
              "name: notch\n"
              "version: 0.1.0\n"
              "tag: core@{version}\n"
              "bundles: types 1.2.0\n"
              "uses: api 1, auth 3\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets: none\n");
}

TEST(ProjectPrinterTest, WithoutTargetsPrintsTargetsNone) {
    const Project bare = project("");

    const std::string output = print(bare);

    EXPECT_EQ(output,
              "name: notch\n"
              "version: 0.1.0\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets: none\n");
}

TEST(ProjectPrinterTest, TargetsWithoutDescriptionsArePrintedAsNamesAlone) {
    Project plain = project("");
    add(plain, target("a", ""));
    add(plain, target("build_debug-2", ""));

    const std::string output = print(plain);

    EXPECT_EQ(output,
              "name: notch\n"
              "version: 0.1.0\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets:\n"
              "  a\n"
              "  build_debug-2\n");
}

TEST(ProjectPrinterTest, PadsNamesToTheLongestNameAmongAllTargets) {
    Project mixed = project("");
    add(mixed, target("a", "First"));
    add(mixed, target("lint:format", ""));
    add(mixed, target("zz", "Last"));

    const std::string output = print(mixed);

    EXPECT_EQ(output,
              "name: notch\n"
              "version: 0.1.0\n"
              "root: /home/dev/notch\n"
              "file: /home/dev/notch/notch.toml\n"
              "\n"
              "targets:\n"
              "  a            First\n"
              "  lint:format\n"
              "  zz           Last\n");
}

TEST(ProjectPrinterTest, TargetLinesStartWithTheIndentAndPadToTheLongestName) {
    Project mixed = project("");
    add(mixed, target("generate", ""));
    add(mixed, target("build", "Build the app"));

    std::ostringstream out;
    printTargetLines(mixed, "    ", out);

    EXPECT_EQ(out.str(),
              "    build     Build the app\n"
              "    generate\n");
}

TEST(ProjectPrinterTest, TargetLinesOfAProjectWithoutTargetsAreEmpty) {
    std::ostringstream out;
    printTargetLines(project(""), "    ", out);

    EXPECT_EQ(out.str(), "");
}

}  // namespace
}  // namespace notch
