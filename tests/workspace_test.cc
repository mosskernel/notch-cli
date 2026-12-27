#include "notch/workspace.h"

#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "notch/project.h"

namespace notch {
namespace {

TEST(WorkspaceTest, WorkspaceErrorKeepsTheDiagnosticsInTheGivenOrder) {
    const WorkspaceError error({
            {"/w/b/notch.toml", 9, 1, "one"},
            {"/w/a/notch.toml", 2, 7, "two"},
            {"/w/a/notch.toml", 0, 0, "three"},
    });

    std::vector<std::string> messages;
    for (const Diagnostic &diagnostic : error.diagnostics()) {
        messages.push_back(diagnostic.message);
    }

    EXPECT_EQ(messages, (std::vector<std::string>{"one", "two", "three"}));
}

TEST(WorkspaceTest, WorkspaceErrorWhatIsTheFirstGivenDiagnosticFormatted) {
    const WorkspaceError error({
            {"/w/notch-workspace.toml", 7, 12, "member 'app' has no notch.toml"},
            {"/w/notch-workspace.toml", 2, 1, "unknown key 'x' in [workspace]"},
    });

    EXPECT_STREQ(error.what(), "/w/notch-workspace.toml:7:12: member 'app' has no notch.toml");
}

TEST(WorkspaceTest, WorkspaceErrorWithNoDiagnosticsThrowsInvalidArgument) {
    EXPECT_THROW(WorkspaceError(std::vector<Diagnostic>{}), std::invalid_argument);
}

}  // namespace
}  // namespace notch
