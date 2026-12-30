// Tests of UpToDateCheck, on real files and with real stored Fingerprints. No Step runs
// here: the tests say how each Target ended.

#include "notch/up_to_date_check.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "notch/process.h"
#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/target_check.h"
#include "test_support.h"

namespace notch {
namespace {

using Names = std::vector<std::string>;

// The entries of inputs or outputs with the given texts.
std::vector<PathEntry> entries(const Names &texts) {
    std::vector<PathEntry> result;
    for (const std::string &text : texts) {
        result.push_back({text});
    }

    return result;
}

// How often part is in text.
std::size_t countOf(const std::string &text, const std::string &part) {
    std::size_t count = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) {
        ++count;
    }

    return count;
}

// Two Projects, app and core, each rooted in a TempDir of its own, and runs of their
// Targets. A Target is called by its name in app, or by "core/<name>".
class UpToDateCheckTest : public ::testing::Test {
protected:
    void SetUp() override {
        app_.name = "app";
        app_.root = app_root_.path();
        core_.name = "core";
        core_.root = core_root_.path();
    }

    // Adds a Target. It has no inputs or outputs when those are empty.
    void addTarget(const std::string &name, const Names &inputs, const Names &outputs = {}, const Names &depends_on = {}) {
        const QualifiedName qualified = nameOf(name);

        Target target{qualified.target, "", {"true"}, {}, {}, {}};
        target.inputs = entries(inputs);
        target.outputs = entries(outputs);
        for (const std::string &dependency : depends_on) {
            const QualifiedName other = nameOf(dependency);
            target.depends_on.push_back(TargetReference{other.project, other.target});
        }
        projectOf(name).targets[qualified.target] = target;
    }

    // Starts a run of the Targets called names, which get no Target arguments.
    std::unique_ptr<UpToDateCheck> startRun(const Names &names, bool force = false) {
        std::vector<CheckedTarget> checked;
        for (const std::string &name : names) {
            const Target &target = targetCalled(name);
            CheckedTarget entry{nameOf(name), "<" + name + ">", &projectOf(name), &target, {}, {}};
            for (const TargetReference &dependency : target.depends_on) {
                entry.dependencies.push_back({dependency.project, dependency.target});
            }
            checked.push_back(entry);
        }

        return std::make_unique<UpToDateCheck>(projects_, checked, force, ShellKind::kSh, log_);
    }

    // Runs the Targets called names, one after another. All succeed. Returns those that
    // weren't up to date.
    Names run(const Names &names, bool force = false) {
        const std::unique_ptr<UpToDateCheck> check = startRun(names, force);

        Names ran;
        for (const std::string &name : names) {
            if (check->begin(targetCalled(name)) == TargetTurn::kUpToDate) continue;

            check->finish(targetCalled(name), true);
            ran.push_back(name);
        }

        return ran;
    }

    const Target &targetCalled(const std::string &name) { return projectOf(name).targets.at(nameOf(name).target); }

    // Puts a folder that can't be removed or replaced where the only stored Fingerprint
    // of app is. Returns its path.
    std::filesystem::path blockStoredFingerprint() const {
        std::filesystem::path stored;
        for (const auto &entry : std::filesystem::directory_iterator(app_root_.path() / ".notch")) {
            if (entry.path().filename() != ".gitignore") {
                stored = entry.path();
            }
        }
        std::filesystem::remove(stored);
        std::filesystem::create_directory(stored);
        app_root_.write(stored.lexically_relative(app_root_.path()) / "file", "");

        return stored;
    }

    TempDir app_root_;
    TempDir core_root_;
    std::array<Project, 2> projects_;
    Project &app_ = projects_[0];
    Project &core_ = projects_[1];
    std::ostringstream log_;

private:
    static QualifiedName nameOf(const std::string &name) {
        const std::string prefix = "core/";
        if (name.starts_with(prefix)) return {"core", name.substr(prefix.size())};

        return {"app", name};
    }

    Project &projectOf(const std::string &name) { return nameOf(name).project == "core" ? core_ : app_; }
};

TEST_F(UpToDateCheckTest, ATargetIsUpToDateAfterASuccessAndSaysSoWithItsShownName) {
    app_root_.write("in", "1");
    addTarget("build", {"in"});

    EXPECT_EQ(run({"build"}), Names{"build"});
    EXPECT_EQ(log_.str(), "");
    EXPECT_EQ(run({"build"}), Names{});
    EXPECT_EQ(log_.str(), "> <build>: up to date\n");
}

TEST_F(UpToDateCheckTest, AChangedInputMakesTheTargetRunOnce) {
    app_root_.write("in", "1");
    addTarget("build", {"in"});
    run({"build"});

    app_root_.write("in", "2");

    EXPECT_EQ(run({"build"}), Names{"build"});
    EXPECT_EQ(run({"build"}), Names{});
}

TEST_F(UpToDateCheckTest, AMissingOutputMakesTheTargetRun) {
    app_root_.write("in", "1");
    app_root_.write("out", "");
    addTarget("build", {"in"}, {"out"});
    run({"build"});
    ASSERT_EQ(run({"build"}), Names{});

    std::filesystem::remove(app_root_.path() / "out");

    EXPECT_EQ(run({"build"}), Names{"build"});
}

TEST_F(UpToDateCheckTest, ATargetWithoutInputsAlwaysRunsAndStoresNothing) {
    addTarget("build", {}, {"out"});

    EXPECT_EQ(run({"build"}), Names{"build"});
    EXPECT_EQ(run({"build"}), Names{"build"});
    EXPECT_FALSE(std::filesystem::exists(app_root_.path() / ".notch"));
    EXPECT_EQ(log_.str(), "");
}

TEST_F(UpToDateCheckTest, ATargetThatLostItsInputsRemovesItsStoredFingerprint) {
    app_root_.write("in", "1");
    addTarget("build", {"in"});
    run({"build"});

    addTarget("build", {});
    run({"build"});
    addTarget("build", {"in"});

    EXPECT_EQ(run({"build"}), Names{"build"});
}

TEST_F(UpToDateCheckTest, AFailureStoresNothingAlsoWhenTheInputsAreThoseOfAnEarlierSuccess) {
    app_root_.write("in", "1");
    addTarget("build", {"in"});
    run({"build"});
    app_root_.write("in", "2");
    const std::unique_ptr<UpToDateCheck> check = startRun({"build"});
    ASSERT_EQ(check->begin(targetCalled("build")), TargetTurn::kRun);
    check->finish(targetCalled("build"), false);

    app_root_.write("in", "1");

    EXPECT_EQ(run({"build"}), Names{"build"});
}

TEST_F(UpToDateCheckTest, TheStoredFingerprintIsGoneWhileTheTargetRuns) {
    app_root_.write("in", "1");
    addTarget("build", {"in"});
    run({"build"});

    // As when notch is killed: finish is never called.
    app_root_.write("in", "2");
    startRun({"build"})->begin(targetCalled("build"));
    app_root_.write("in", "1");

    EXPECT_EQ(run({"build"}), Names{"build"});
}

TEST_F(UpToDateCheckTest, AnInputThatChangesWhileTheTargetRunsCountsAsChangedNextTime) {
    app_root_.write("in", "1");
    addTarget("build", {"in"});
    const std::unique_ptr<UpToDateCheck> check = startRun({"build"});
    check->begin(targetCalled("build"));

    app_root_.write("in", "2");
    check->finish(targetCalled("build"), true);

    EXPECT_EQ(run({"build"}), Names{"build"});
}

TEST_F(UpToDateCheckTest, ForceRunsWhatIsUpToDateAndStoresIt) {
    app_root_.write("in", "1");
    addTarget("build", {"in"});
    addTarget("test", {"in"}, {}, {"build"});

    EXPECT_EQ(run({"build", "test"}, true), (Names{"build", "test"}));
    EXPECT_EQ(run({"build", "test"}, true), (Names{"build", "test"}));
    EXPECT_EQ(log_.str(), "");
    EXPECT_EQ(run({"build", "test"}), Names{});
}

TEST_F(UpToDateCheckTest, AChangedInputOfADependencyMakesEverythingAfterItRun) {
    core_root_.write("in", "1");
    app_root_.write("in", "1");
    addTarget("core/build", {"in"});
    addTarget("build", {"in"}, {}, {"core/build"});
    addTarget("test", {"in"}, {}, {"build"});
    addTarget("lint", {"in"});
    const Names all = {"core/build", "build", "test", "lint"};
    run(all);
    ASSERT_EQ(run(all), Names{});

    core_root_.write("in", "2");

    EXPECT_EQ(run(all), (Names{"core/build", "build", "test"}));
}

TEST_F(UpToDateCheckTest, ADependencyThatOnlyMissedItsOutputLeavesWhatDependsOnItUpToDate) {
    app_root_.write("in", "1");
    app_root_.write("out", "");
    addTarget("build", {"in"}, {"out"});
    addTarget("test", {"in"}, {}, {"build"});
    run({"build", "test"});

    std::filesystem::remove(app_root_.path() / "out");

    EXPECT_EQ(run({"build", "test"}), Names{"build"});
}

TEST_F(UpToDateCheckTest, ADependencyWithoutInputsMakesEverythingAfterItRunWithoutLookingAtInputs) {
    addTarget("up", {});
    addTarget("build", {"missing"}, {}, {"up"});
    addTarget("test", {"missing"}, {}, {"build"});

    EXPECT_EQ(run({"up", "build", "test"}), (Names{"up", "build", "test"}));
    EXPECT_EQ(run({"up", "build", "test"}), (Names{"up", "build", "test"}));
    EXPECT_EQ(log_.str(), "");
}

TEST_F(UpToDateCheckTest, NothingBuildsOnADependencyThatDidNotSucceed) {
    app_root_.write("in", "1");
    addTarget("build", {"in"});
    addTarget("test", {"in"}, {}, {"build"});
    const std::unique_ptr<UpToDateCheck> check = startRun({"build", "test"});
    check->begin(targetCalled("build"));
    check->finish(targetCalled("build"), false);
    check->begin(targetCalled("test"));
    check->finish(targetCalled("test"), true);

    EXPECT_EQ(run({"build", "test"}), (Names{"build", "test"}));
}

TEST_F(UpToDateCheckTest, EveryUnmatchedInputGivesAWarningAndTheTargetAndItsDependantsRun) {
    app_root_.write("in", "1");
    addTarget("build", {"in", "a*", "!b", "c"});
    addTarget("test", {"in"}, {}, {"build"});
    run({"build", "test"});
    log_.str("");

    EXPECT_EQ(run({"build", "test"}), (Names{"build", "test"}));
    EXPECT_EQ(log_.str(),
              "notch: warning: input 'a*' of target '<build>' matches no file, so it always runs\n"
              "notch: warning: input 'c' of target '<build>' matches no file, so it always runs\n");
}

TEST_F(UpToDateCheckTest, AnUnmatchedSharedInputGivesOneWarningInARunAndEveryTargetThatUsesItRuns) {
    app_root_.write("in", "1");
    app_.inputs = entries({"in", "none"});
    addTarget("build", {"@app"});
    addTarget("test", {"@app"});
    const std::string warning = "notch: warning: input 'none' of project 'app' matches no file, so targets that use it always run\n";

    EXPECT_EQ(run({"build", "test"}), (Names{"build", "test"}));
    EXPECT_EQ(log_.str(), warning);
    EXPECT_EQ(run({"build", "test"}), (Names{"build", "test"}));
    EXPECT_EQ(log_.str(), warning + warning);
}

TEST_F(UpToDateCheckTest, AnUnmatchedSharedInputGivesOneWarningAlsoForTargetsThatRunAtOnce) {
    app_root_.write("in", "1");
    app_.inputs = entries({"in", "none"});
    addTarget("build", {"@app"});
    addTarget("test", {"@app"});

    const std::unique_ptr<UpToDateCheck> check = startRun({"build", "test"});
    EXPECT_EQ(check->begin(targetCalled("build")), TargetTurn::kRun);
    EXPECT_EQ(check->begin(targetCalled("test")), TargetTurn::kRun);
    check->finish(targetCalled("test"), true);
    check->finish(targetCalled("build"), true);

    EXPECT_EQ(countOf(log_.str(), "\n"), 1u) << log_.str();
    EXPECT_EQ(run({"build", "test"}), (Names{"build", "test"}));
}

TEST_F(UpToDateCheckTest, WhatDependsOnATargetWithAnUnmatchedSharedInputRunsAlsoWithoutAWarningForIt) {
    app_root_.write("in", "1");
    app_.inputs = entries({"in", "none"});
    addTarget("lint", {"@app"});
    addTarget("build", {"@app"});
    addTarget("test", {"in"}, {}, {"build"});
    const Names all = {"lint", "build", "test"};
    run(all);

    EXPECT_EQ(run(all), all);
}

TEST_F(UpToDateCheckTest, EveryUnmatchedSharedInputGivesItsOwnWarningWithItsProject) {
    app_root_.write("in", "1");
    core_root_.write("in", "1");
    app_.inputs = entries({"in", "none", "@core", "none2"});
    core_.inputs = entries({"in", "none"});
    addTarget("build", {"@app"});
    addTarget("core/build", {"@core"});

    EXPECT_EQ(run({"build", "core/build"}), (Names{"build", "core/build"}));

    EXPECT_EQ(log_.str(),
              "notch: warning: input 'none' of project 'app' matches no file, so targets that use it always run\n"
              "notch: warning: input 'none' of project 'core' matches no file, so targets that use it always run\n"
              "notch: warning: input 'none2' of project 'app' matches no file, so targets that use it always run\n");
}

TEST_F(UpToDateCheckTest, TheSameUnmatchedEntryOfTargetsThemselvesGivesAWarningForEach) {
    app_root_.write("in", "1");
    app_.inputs = entries({"in", "none"});
    addTarget("build", {"@app", "none"});
    addTarget("test", {"@app", "none"});

    run({"build", "test"});

    EXPECT_EQ(log_.str(),
              "notch: warning: input 'none' of project 'app' matches no file, so targets that use it always run\n"
              "notch: warning: input 'none' of target '<build>' matches no file, so it always runs\n"
              "notch: warning: input 'none' of target '<test>' matches no file, so it always runs\n");
}

TEST_F(UpToDateCheckTest, ATargetThatExcludesAllThatASharedInputFindsCanBeUpToDate) {
    app_root_.write("in", "1");
    app_root_.write("a.spec.ts", "1");
    app_.inputs = entries({"in", "*.spec.ts"});
    addTarget("build", {"@app", "!*.spec.ts"});

    EXPECT_EQ(run({"build"}), Names{"build"});
    EXPECT_EQ(log_.str(), "");
    EXPECT_EQ(run({"build"}), Names{});
}

TEST_F(UpToDateCheckTest, OnlyATargetThatDoesNotExcludeTheFolderOfAnUnmatchedSharedInputWarnsAndRuns) {
    app_root_.write("in", "1");
    app_.inputs = entries({"in", "e2e/**/*.spec.ts"});
    addTarget("build", {"@app", "!e2e"});
    addTarget("test", {"@app"});

    for (const bool exists : {false, true}) {
        SCOPED_TRACE(exists);
        if (exists) {
            app_root_.write("e2e/other", "");
        }
        run({"build", "test"});
        log_.str("");

        EXPECT_EQ(run({"build", "test"}), Names{"test"});
        EXPECT_EQ(log_.str(),
                  "> <build>: up to date\n"
                  "notch: warning: input 'e2e/**/*.spec.ts' of project 'app' matches no file, so targets that use it always run\n");
    }
}

TEST_F(UpToDateCheckTest, ATargetThatExcludesAllOfItsProjectGivesTheWarningForItsOwnEntry) {
    app_root_.write("in", "1");
    app_root_.write("extra", "1");
    app_.inputs = entries({"in"});
    addTarget("build", {"@app", "extra", "!in"});
    addTarget("test", {"@app", "extra", "!in"});
    run({"build", "test"});
    log_.str("");

    EXPECT_EQ(run({"build", "test"}), (Names{"build", "test"}));
    EXPECT_EQ(log_.str(),
              "notch: warning: input '@app' of target '<build>' matches no file, so it always runs\n"
              "notch: warning: input '@app' of target '<test>' matches no file, so it always runs\n");
}

TEST_F(UpToDateCheckTest, AnUnreadableInputGivesAWarningAndTheTargetRuns) {
#ifdef _WIN32
    GTEST_SKIP() << "permissions don't stop reading on Windows";
#else
    const std::filesystem::path input = app_root_.write("in", "1");
    std::filesystem::permissions(input, std::filesystem::perms::none);
    if (std::ifstream(input).is_open()) GTEST_SKIP() << "root can read everything";
    addTarget("build", {"in"});

    EXPECT_EQ(run({"build"}), Names{"build"});
    EXPECT_EQ(run({"build"}, true), Names{"build"});
    const std::string warning = "notch: warning: cannot read input 'in' of target '<build>': Permission denied\n";
    EXPECT_EQ(log_.str(), warning + warning);
#endif
}

TEST_F(UpToDateCheckTest, ATargetWithAnOverlappingOutputMakesTheOtherRunAgain) {
    app_root_.write("in", "1");
    app_root_.write("dist/web/a", "");
    app_root_.write("dist2", "");

    for (const std::string output : {"dist", "dist/web", "./dist/", "dist/web/a"}) {
        SCOPED_TRACE(output);
        app_.targets.clear();
        addTarget("build", {"in"}, {"dist2", "dist/web"});
        addTarget("build:prod", {"in"}, {output});
        run({"build"});
        ASSERT_EQ(run({"build"}), Names{});

        // build isn't in this run.
        ASSERT_EQ(run({"build:prod"}), Names{"build:prod"});

        EXPECT_EQ(run({"build"}), Names{"build"});
    }
}

TEST_F(UpToDateCheckTest, AnOverlappingTargetCountsAlsoWithoutInputsAndWhenItFails) {
    app_root_.write("in", "1");
    app_root_.mkdir("dist");
    addTarget("build", {"in"}, {"dist"});
    addTarget("clean", {}, {"dist"});
    run({"build"});

    const std::unique_ptr<UpToDateCheck> check = startRun({"clean"});
    check->begin(targetCalled("clean"));
    check->finish(targetCalled("clean"), false);

    EXPECT_EQ(run({"build"}), Names{"build"});
}

TEST_F(UpToDateCheckTest, OverlappingFingerprintsAreGoneWhileTheTargetRuns) {
    app_root_.write("in", "1");
    app_root_.mkdir("dist");
    addTarget("build", {"in"}, {"dist"});
    addTarget("clean", {}, {"dist"});
    run({"build"});

    // As when notch is killed: finish is never called.
    startRun({"clean"})->begin(targetCalled("clean"));

    EXPECT_EQ(run({"build"}), Names{"build"});
}

TEST_F(UpToDateCheckTest, OutputsThatDoNotOverlapLeaveEachOtherAlone) {
    app_root_.write("in", "1");
    core_root_.write("in", "1");
    for (const TempDir *root : {&app_root_, &core_root_}) {
        root->mkdir("dist");
        root->mkdir("dist2");
    }
    addTarget("a", {"in"}, {"dist"});
    addTarget("b", {"in"}, {"dist2"});
    addTarget("c", {"in"});
    addTarget("core/a", {"in"}, {"dist"});
    const Names all = {"a", "b", "c", "core/a"};

    EXPECT_EQ(run(all), all);
    EXPECT_EQ(run(all), Names{});
}

TEST_F(UpToDateCheckTest, AnUpToDateTargetLeavesOverlappingFingerprintsAlone) {
    app_root_.write("in", "1");
    app_root_.mkdir("dist");
    addTarget("a", {"in"}, {"dist"});
    addTarget("b", {"in"});
    run({"a", "b"});

    // A Fingerprint doesn't cover outputs, so both are still stored.
    addTarget("b", {"in"}, {"dist"});

    EXPECT_EQ(run({"a", "b"}), Names{});
    EXPECT_EQ(run({"a", "b"}), Names{});
}

TEST_F(UpToDateCheckTest, OfTwoOverlappingTargetsAtOnceOnlyTheLastToSucceedIsUpToDate) {
    app_root_.write("in", "1");
    app_root_.mkdir("dist");
    addTarget("a", {"in"}, {"dist"});
    addTarget("b", {"in"}, {"dist"});

    const std::unique_ptr<UpToDateCheck> check = startRun({"a", "b"});
    check->begin(targetCalled("a"));
    check->begin(targetCalled("b"));
    check->finish(targetCalled("a"), true);
    check->finish(targetCalled("b"), true);

    // b is asked first, since a removes what is stored for b.
    EXPECT_EQ(run({"b", "a"}), Names{"a"});
}

TEST_F(UpToDateCheckTest, AnOverlappingTargetThatFailsLastLeavesNeitherUpToDate) {
    app_root_.write("in", "1");
    app_root_.mkdir("dist");
    addTarget("a", {"in"}, {"dist"});
    addTarget("b", {"in"}, {"dist"});

    const std::unique_ptr<UpToDateCheck> check = startRun({"a", "b"});
    check->begin(targetCalled("a"));
    check->begin(targetCalled("b"));
    check->finish(targetCalled("a"), true);
    check->finish(targetCalled("b"), false);

    EXPECT_EQ(startRun({"a"})->begin(targetCalled("a")), TargetTurn::kRun);
}

TEST_F(UpToDateCheckTest, WhatDependsOnAnOverwrittenOutputRunsAndStoresNothing) {
    app_root_.write("in", "1");
    app_root_.mkdir("dist");
    addTarget("build", {"in"}, {"dist"});
    addTarget("build:prod", {"in"}, {"dist"});
    addTarget("test", {"in"}, {}, {"build"});

    EXPECT_EQ(run({"build", "build:prod", "test"}), (Names{"build", "build:prod", "test"}));

    EXPECT_EQ(run({"build", "test"}), (Names{"build", "test"}));
    EXPECT_EQ(run({"build", "test"}), Names{});
}

TEST_F(UpToDateCheckTest, AnOverwrittenOutputCountsAlsoWhenItsTargetWasUpToDate) {
    app_root_.write("in", "1");
    app_root_.mkdir("dist");
    addTarget("build", {"in"}, {"dist"});
    addTarget("clean", {}, {"dist"});
    addTarget("test", {"in"}, {}, {"build"});
    run({"build", "test"});

    EXPECT_EQ(run({"build", "clean", "test"}), (Names{"clean", "test"}));

    EXPECT_EQ(run({"build", "test"}), (Names{"build", "test"}));
}

TEST_F(UpToDateCheckTest, AnOverwrittenOutputCountsForWhatDependsOnItInAnotherProject) {
    app_root_.write("in", "1");
    core_root_.write("in", "1");
    core_root_.mkdir("dist");
    addTarget("core/build", {"in"}, {"dist"});
    addTarget("core/clean", {}, {"dist"});
    addTarget("test", {"in"}, {}, {"core/build"});
    run({"core/build", "core/clean", "test"});

    EXPECT_EQ(run({"core/build", "test"}), (Names{"core/build", "test"}));
}

TEST_F(UpToDateCheckTest, AnOverwrittenOutputCountsForWhatDependsOnItThroughAnother) {
    app_root_.write("in", "1");
    app_root_.mkdir("dist");
    addTarget("build", {"in"}, {"dist"});
    addTarget("build:prod", {"in"}, {"dist"});
    addTarget("lint", {"in"}, {}, {"build"});
    addTarget("test", {"in"}, {}, {"lint"});
    run({"build", "lint", "build:prod", "test"});

    // lint ended before its Dependency's Output was overwritten.
    EXPECT_EQ(run({"build", "lint", "test"}), (Names{"build", "test"}));
}

TEST_F(UpToDateCheckTest, WhatRunsWhileAnOutputItNeedsIsOverwrittenStoresNothing) {
    app_root_.write("in", "1");
    app_root_.mkdir("dist");
    addTarget("build", {"in"}, {"dist"});
    addTarget("build:prod", {"in"}, {"dist"});
    addTarget("test", {"in"}, {}, {"build"});
    addTarget("report", {"in"}, {}, {"test"});

    const std::unique_ptr<UpToDateCheck> check = startRun({"build", "build:prod", "test", "report"});
    check->begin(targetCalled("build"));
    check->finish(targetCalled("build"), true);
    check->begin(targetCalled("test"));
    check->begin(targetCalled("build:prod"));
    check->finish(targetCalled("test"), true);
    check->begin(targetCalled("report"));
    check->finish(targetCalled("build:prod"), true);
    check->finish(targetCalled("report"), true);

    EXPECT_EQ(run({"build", "test", "report"}), (Names{"build", "test", "report"}));
}

TEST_F(UpToDateCheckTest, ATargetThatSucceedsWhileAnotherWritesItsOutputHasNoFingerprintForItsDependants) {
    app_root_.write("in", "1");
    app_root_.mkdir("dist");
    addTarget("build", {"in"}, {"dist"});
    addTarget("clean", {}, {"dist"});
    addTarget("test", {"in"}, {}, {"build"});

    for (const Names &begun : {Names{"build", "clean"}, Names{"clean", "build"}}) {
        SCOPED_TRACE(begun.front());
        const std::unique_ptr<UpToDateCheck> check = startRun({"build", "clean", "test"});
        for (const std::string &name : begun) {
            check->begin(targetCalled(name));
        }
        check->finish(targetCalled("build"), true);
        check->begin(targetCalled("test"));
        check->finish(targetCalled("test"), true);
        check->finish(targetCalled("clean"), false);

        EXPECT_EQ(run({"build", "test"}), (Names{"build", "test"}));
    }
}

TEST_F(UpToDateCheckTest, WhatEndedBeforeAnOutputIsOverwrittenStaysUpToDate) {
    app_root_.write("in", "1");
    app_root_.mkdir("dist");
    addTarget("build", {"in"}, {"dist"});
    addTarget("build:prod", {"in"}, {"dist"});
    addTarget("test", {"in"}, {}, {"build"});
    run({"build", "test", "build:prod"});

    EXPECT_EQ(run({"build", "test"}), Names{"build"});
}

TEST_F(UpToDateCheckTest, ATargetThatRunsAfterTheOverlappingOneHasAFingerprintForItsDependants) {
    app_root_.write("in", "1");
    app_root_.mkdir("dist");
    addTarget("build", {"in"}, {"dist"});
    addTarget("build:prod", {"in"}, {"dist"});
    addTarget("test", {"in"}, {}, {"build"});
    run({"build:prod", "build", "test"});

    EXPECT_EQ(run({"build", "test"}), Names{});
}

TEST_F(UpToDateCheckTest, ATargetThatRewritesTheOutputOfItsOwnDependencyKeepsItsFingerprint) {
    app_root_.write("in", "1");
    app_root_.mkdir("dist");
    addTarget("build", {"in"}, {"dist"});
    addTarget("strip", {"in"}, {"dist"}, {"build"});
    addTarget("test", {"in"}, {}, {"strip"});
    run({"build", "strip", "test"});

    EXPECT_EQ(run({"build", "strip", "test"}), (Names{"build", "strip"}));
}

TEST_F(UpToDateCheckTest, AFingerprintThatCannotBeRemovedOrStoredGivesOneWarningForItsPath) {
    app_root_.write("in", "1");
    app_root_.mkdir("dist");
    addTarget("a", {"in"}, {"dist"});
    addTarget("b", {"in"}, {"dist"});
    run({"a"});
    const std::filesystem::path stored = blockStoredFingerprint();

    // a fails to remove and to store it, and b fails to remove it twice.
    EXPECT_EQ(run({"a", "b"}), (Names{"a", "b"}));

    EXPECT_EQ(countOf(log_.str(), "\n"), 1u) << log_.str();
    EXPECT_TRUE(log_.str().starts_with("notch: warning: cannot update " + stored.string() + ": ")) << log_.str();
}

TEST_F(UpToDateCheckTest, EveryPathThatCannotBeWrittenGivesItsOwnWarning) {
    app_root_.write("in", "1");
    app_root_.write(".notch", "a file in the way");
    addTarget("a", {"in"});
    addTarget("b", {"in"});

    EXPECT_EQ(run({"a", "b"}), (Names{"a", "b"}));

    EXPECT_EQ(countOf(log_.str(), "notch: warning: cannot update "), 2u) << log_.str();
    EXPECT_EQ(countOf(log_.str(), "\n"), 2u) << log_.str();
}

TEST_F(UpToDateCheckTest, ATargetThatCannotBeStoredStillHasItsFingerprintInThisRun) {
    core_root_.write("in", "1");
    core_root_.write(".notch", "a file in the way");
    app_root_.write("in", "1");
    addTarget("core/build", {"in"});
    addTarget("test", {"in"}, {}, {"core/build"});

    EXPECT_EQ(run({"core/build", "test"}), (Names{"core/build", "test"}));
    EXPECT_EQ(run({"core/build", "test"}), Names{"core/build"});
}

}  // namespace
}  // namespace notch
