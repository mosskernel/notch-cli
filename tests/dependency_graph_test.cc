#include "notch/dependency_graph.h"

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace notch {
namespace {

using Graph = std::map<std::string, std::vector<std::string>>;
using Cycles = std::vector<std::vector<std::string>>;

TEST(DependencyGraphTest, EmptyGraphHasNoCycles) {
    EXPECT_EQ(findDependencyCycles({}), Cycles{});
}

TEST(DependencyGraphTest, TargetsWithoutEdgesHaveNoCycles) {
    const Graph graph = {{"a", {}}, {"b", {}}};

    EXPECT_EQ(findDependencyCycles(graph), Cycles{});
}

TEST(DependencyGraphTest, ChainHasNoCycles) {
    const Graph graph = {{"a", {"b"}}, {"b", {"c"}}, {"c", {}}};

    EXPECT_EQ(findDependencyCycles(graph), Cycles{});
}

TEST(DependencyGraphTest, DiamondHasNoCycles) {
    const Graph graph = {{"a", {"b", "c"}}, {"b", {"d"}}, {"c", {"d"}}, {"d", {}}};

    EXPECT_EQ(findDependencyCycles(graph), Cycles{});
}

TEST(DependencyGraphTest, TwoTargetCycleStartsWithTheFirstTarget) {
    const Graph graph = {{"a", {"b"}}, {"b", {"a"}}};

    EXPECT_EQ(findDependencyCycles(graph), (Cycles{{"a", "b", "a"}}));
}

TEST(DependencyGraphTest, ThreeTargetCycleStartsWithTheAlphabeticallyFirstTarget) {
    const Graph graph = {{"b", {"c"}}, {"c", {"a"}}, {"a", {"b"}}};

    EXPECT_EQ(findDependencyCycles(graph), (Cycles{{"a", "b", "c", "a"}}));
}

TEST(DependencyGraphTest, CycleReachedFromOutsideExcludesTheOutsideTarget) {
    const Graph graph = {{"a", {"c"}}, {"c", {"d"}}, {"d", {"c"}}};

    EXPECT_EQ(findDependencyCycles(graph), (Cycles{{"c", "d", "c"}}));
}

TEST(DependencyGraphTest, DisjointCyclesAreBothReportedSortedByFirstTarget) {
    const Graph graph = {{"x", {"y"}}, {"y", {"x"}}, {"b", {"a"}}, {"a", {"b"}}};

    EXPECT_EQ(findDependencyCycles(graph), (Cycles{{"a", "b", "a"}, {"x", "y", "x"}}));
}

TEST(DependencyGraphTest, TwoCyclesThroughTheSameFirstTargetAreReportedOnceFollowingFileOrder) {
    const Graph graph = {{"a", {"b", "c"}}, {"b", {"a"}}, {"c", {"a"}}};

    EXPECT_EQ(findDependencyCycles(graph), (Cycles{{"a", "b", "a"}}));
}

TEST(DependencyGraphTest, OverlappingCyclesAreEachReportedAtTheirFirstTarget) {
    const Graph graph = {{"a", {"b"}}, {"b", {"a", "c"}}, {"c", {"b"}}};

    EXPECT_EQ(findDependencyCycles(graph), (Cycles{{"a", "b", "a"}, {"b", "c", "b"}}));
}

TEST(DependencyGraphTest, CycleOfALaterTargetSkipsEdgesToEarlierTargets) {
    const Graph graph = {{"a", {"b"}}, {"b", {"a", "c"}}, {"c", {"a", "b"}}};

    EXPECT_EQ(findDependencyCycles(graph), (Cycles{{"a", "b", "a"}, {"b", "c", "b"}}));
}

TEST(DependencyGraphTest, CycleOnlyThroughAnEarlierTargetIsNotReportedAgain) {
    const Graph graph = {{"a", {"b"}}, {"b", {"c"}}, {"c", {"a", "d"}}, {"d", {"a"}}};

    EXPECT_EQ(findDependencyCycles(graph), (Cycles{{"a", "b", "c", "a"}}));
}

TEST(DependencyGraphTest, CyclePathFollowsTheFirstDeclaredEdgeInsideTheComponent) {
    const Graph graph = {{"a", {"c", "b"}}, {"b", {"c"}}, {"c", {"a"}}};

    EXPECT_EQ(findDependencyCycles(graph), (Cycles{{"a", "c", "a"}}));
}

TEST(DependencyGraphTest, CyclePathSkipsEdgesLeavingTheComponent) {
    const Graph graph = {{"a", {"x", "b"}}, {"b", {"a"}}, {"x", {}}};

    EXPECT_EQ(findDependencyCycles(graph), (Cycles{{"a", "b", "a"}}));
}

TEST(DependencyGraphTest, CyclePathBacktracksOutOfAnInnerLoop) {
    const Graph graph = {{"a", {"b"}}, {"b", {"c", "d"}}, {"c", {"b"}}, {"d", {"a"}}};

    EXPECT_EQ(findDependencyCycles(graph), (Cycles{{"a", "b", "d", "a"}, {"b", "c", "b"}}));
}

TEST(DependencyGraphTest, EdgesToNamesAbsentAsKeysAreTolerated) {
    const Graph graph = {{"a", {"ghost", "b"}}, {"b", {"a"}}};

    EXPECT_EQ(findDependencyCycles(graph), (Cycles{{"a", "b", "a"}}));
}

std::string targetName(int index) {
    std::string name = std::to_string(index);

    return std::string(6 - name.size(), '0') + name;
}

TEST(DependencyGraphTest, LongChainDoesNotOverflowTheStack) {
    constexpr int kLength = 200000;
    Graph graph;
    for (int i = 0; i < kLength - 1; ++i) {
        graph[targetName(i)] = {targetName(i + 1)};
    }
    graph[targetName(kLength - 1)] = {};

    EXPECT_EQ(findDependencyCycles(graph), Cycles{});
}

TEST(DependencyGraphTest, LongCycleIsReportedWhole) {
    constexpr int kLength = 200000;
    Graph graph;
    for (int i = 0; i < kLength; ++i) {
        graph[targetName(i)] = {targetName((i + 1) % kLength)};
    }

    const Cycles cycles = findDependencyCycles(graph);

    ASSERT_EQ(cycles.size(), 1u);
    ASSERT_EQ(cycles[0].size(), static_cast<std::size_t>(kLength + 1));
    EXPECT_EQ(cycles[0].front(), targetName(0));
    EXPECT_EQ(cycles[0][1], targetName(1));
    EXPECT_EQ(cycles[0].back(), targetName(0));
}

TEST(DependencyGraphTest, LongCycleAgainstAlphabeticalOrderIsReportedWhole) {
    constexpr int kLength = 200000;
    Graph graph;
    for (int i = 0; i < kLength; ++i) {
        graph[targetName(i)] = {targetName((i + kLength - 1) % kLength)};
    }

    const Cycles cycles = findDependencyCycles(graph);

    ASSERT_EQ(cycles.size(), 1u);
    ASSERT_EQ(cycles[0].size(), static_cast<std::size_t>(kLength + 1));
    EXPECT_EQ(cycles[0].front(), targetName(0));
    EXPECT_EQ(cycles[0][1], targetName(kLength - 1));
    EXPECT_EQ(cycles[0].back(), targetName(0));
}

// Blocked entries

using TargetGraph = std::map<std::string, TargetEdges>;

// The blocked entries of dev as "<entry> by <dependent>", in the order given. The
// indexes are written as the names they stand for, and the Parallel Target as "dev".
std::vector<std::string> blockedInDev(const TargetGraph &graph) {
    const std::vector<std::string> &list = graph.at("dev").parallel;

    std::vector<std::string> blocked;
    for (const BlockedEntry &found : findBlockedEntries(graph, "dev")) {
        blocked.push_back(list.at(found.entry) + " by " + (found.dependent ? list.at(*found.dependent) : "dev"));
    }

    return blocked;
}

using Blocked = std::vector<std::string>;

TEST(DependencyGraphTest, IndependentEntriesAreNotBlocked) {
    const TargetGraph graph = {{"dev", {{"build"}, {"a", "b"}}}, {"a", {{"build"}, {}}}, {"b", {{"build"}, {}}}, {"build", {}}};

    EXPECT_EQ(blockedInDev(graph), Blocked{});
}

TEST(DependencyGraphTest, AnEmptyListHasNoBlockedEntries) {
    EXPECT_EQ(blockedInDev({{"dev", {{"a"}, {}}}, {"a", {}}}), Blocked{});
}

TEST(DependencyGraphTest, AnEntryTheParallelTargetDependsOnIsBlockedByIt) {
    EXPECT_EQ(blockedInDev({{"dev", {{"a"}, {"a"}}}, {"a", {}}}), Blocked{"a by dev"});
}

TEST(DependencyGraphTest, AnEntryAnotherEntryDependsOnIsBlockedByThatEntry) {
    const TargetGraph graph = {{"dev", {{}, {"a", "b"}}}, {"a", {}}, {"b", {{"a"}, {}}}};

    const std::vector<BlockedEntry> blocked = findBlockedEntries(graph, "dev");

    ASSERT_EQ(blocked.size(), 1u);
    EXPECT_EQ(blocked[0].entry, 0u);
    EXPECT_EQ(blocked[0].dependent, std::optional<std::size_t>(1));
}

TEST(DependencyGraphTest, AnEntryIsBlockedThroughOtherTargets) {
    const TargetGraph through_dev = {{"dev", {{"x"}, {"a"}}}, {"x", {{"y"}, {}}}, {"y", {{"a"}, {}}}, {"a", {}}};
    const TargetGraph through_entry = {{"dev", {{}, {"a", "b"}}}, {"b", {{"x"}, {}}}, {"x", {{"a"}, {}}}, {"a", {}}};

    EXPECT_EQ(blockedInDev(through_dev), Blocked{"a by dev"});
    EXPECT_EQ(blockedInDev(through_entry), Blocked{"a by b"});
}

TEST(DependencyGraphTest, AnEntryIsBlockedThroughTheListOfAParallelTargetInBetween) {
    const TargetGraph through_dev = {{"dev", {{"checks"}, {"a"}}}, {"checks", {{}, {"a"}}}, {"a", {}}};
    const TargetGraph through_entry = {{"dev", {{}, {"a", "b"}}}, {"b", {{"checks"}, {}}}, {"checks", {{}, {"a"}}}, {"a", {}}};

    EXPECT_EQ(blockedInDev(through_dev), Blocked{"a by dev"});
    EXPECT_EQ(blockedInDev(through_entry), Blocked{"a by b"});
}

TEST(DependencyGraphTest, TheListOfAnEntryItselfBlocksNothing) {
    const TargetGraph graph = {{"dev", {{}, {"a", "nested"}}}, {"nested", {{}, {"a"}}}, {"a", {}}};

    EXPECT_EQ(blockedInDev(graph), Blocked{});
}

TEST(DependencyGraphTest, TheParallelTargetGoesBeforeAnotherEntryAndEntriesGoInListOrder) {
    const TargetGraph both = {{"dev", {{"a"}, {"b", "a"}}}, {"b", {{"a"}, {}}}, {"a", {}}};
    const TargetGraph several = {{"dev", {{}, {"a", "c", "b"}}}, {"b", {{"a"}, {}}}, {"c", {{"a"}, {}}}, {"a", {}}};

    EXPECT_EQ(blockedInDev(both), Blocked{"a by dev"});
    EXPECT_EQ(blockedInDev(several), Blocked{"a by c"});
}

TEST(DependencyGraphTest, EveryBlockedEntryIsGivenOnceInListOrder) {
    const TargetGraph graph = {{"dev", {{"c"}, {"c", "b", "a"}}}, {"a", {{"b"}, {}}}, {"b", {{"c"}, {}}}, {"c", {}}};

    EXPECT_EQ(blockedInDev(graph), (Blocked{"c by dev", "b by a"}));
}

TEST(DependencyGraphTest, AWayBackThroughTheParallelTargetBlocksNothing) {
    const TargetGraph graph = {{"dev", {{"x"}, {"a", "b"}}}, {"x", {{"dev"}, {}}}, {"a", {{"dev"}, {}}}, {"b", {}}};

    EXPECT_EQ(blockedInDev(graph), Blocked{});
}

TEST(DependencyGraphTest, AnEntryIsNotBlockedByItselfOrByItsRepetition) {
    const TargetGraph graph = {{"dev", {{}, {"a", "a"}}}, {"a", {{"x"}, {}}}, {"x", {{"a"}, {}}}};

    EXPECT_EQ(blockedInDev(graph), Blocked{});
}

TEST(DependencyGraphTest, EntriesInACycleBlockEachOther) {
    const TargetGraph graph = {{"dev", {{}, {"a", "b"}}}, {"a", {{"b"}, {}}}, {"b", {{"a"}, {}}}};

    EXPECT_EQ(blockedInDev(graph), (Blocked{"a by b", "b by a"}));
}

TEST(DependencyGraphTest, UnknownNamesAndTheParallelTargetItselfAreIgnoredButCounted) {
    const TargetGraph graph = {{"dev", {{"ghost"}, {"ghost", "dev", "a", "b"}}}, {"a", {}}, {"b", {{"ghost", "dev", "a"}, {}}}};

    EXPECT_EQ(blockedInDev(graph), Blocked{"a by b"});
}

TEST(DependencyGraphTest, AServiceIsNeverBlocked) {
    const TargetGraph by_dev = {{"dev", {{"a"}, {"a", "b"}}}, {"a", {{}, {}, true}}, {"b", {}}};
    const TargetGraph by_entry = {{"dev", {{}, {"a", "b"}}}, {"a", {{}, {}, true}}, {"b", {{"a"}, {}}}};
    const TargetGraph through_another = {{"dev", {{}, {"a", "b"}}}, {"a", {{}, {}, true}}, {"b", {{"x"}, {}}}, {"x", {{"a"}, {}}}};

    EXPECT_EQ(blockedInDev(by_dev), Blocked{});
    EXPECT_EQ(blockedInDev(by_entry), Blocked{});
    EXPECT_EQ(blockedInDev(through_another), Blocked{});
}

TEST(DependencyGraphTest, AnEntryThatAServiceDependsOnIsBlocked) {
    const TargetGraph by_listed_service = {{"dev", {{}, {"a", "service"}}}, {"service", {{"a"}, {}, true}}, {"a", {}}};
    const TargetGraph through_service = {{"dev", {{}, {"a", "service", "b"}}}, {"b", {{"service"}, {}}}, {"service", {{"a"}, {}, true}}, {"a", {}}};
    const TargetGraph through_unlisted_service = {{"dev", {{"service"}, {"a"}}}, {"service", {{"a"}, {}, true}}, {"a", {}}};

    EXPECT_EQ(blockedInDev(by_listed_service), Blocked{"a by service"});
    EXPECT_EQ(blockedInDev(through_service), Blocked{"a by service"});
    EXPECT_EQ(blockedInDev(through_unlisted_service), Blocked{"a by dev"});
}

TEST(DependencyGraphTest, ALongChainToAnEntryDoesNotOverflowTheStack) {
    constexpr int kLength = 200000;
    TargetGraph graph = {{"dev", {{targetName(0)}, {targetName(kLength - 1)}}}};
    for (int i = 0; i < kLength - 1; ++i) {
        graph[targetName(i)].depends_on = {targetName(i + 1)};
    }
    graph[targetName(kLength - 1)] = {};

    EXPECT_EQ(blockedInDev(graph), Blocked{targetName(kLength - 1) + " by dev"});
}

}  // namespace
}  // namespace notch
