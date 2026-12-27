#include "notch/versioning.h"

#include <algorithm>
#include <compare>
#include <cstddef>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace notch {
namespace {

constexpr std::string_view kWhitespace = " \t\r\n\v\f";

// Where the Version goes in a Tag pattern.
constexpr std::string_view kVersionPlaceholder = "{version}";

// The character checks are ASCII-only, unlike <cctype>, which follows the locale.
bool isLetter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool isDigit(char c) {
    return c >= '0' && c <= '9';
}

bool isFooterTokenCharacter(char c) {
    return isLetter(c) || isDigit(c) || c == '-';
}

std::string toLowercase(std::string_view letters) {
    std::string lowercase(letters);
    for (char &c : lowercase) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }

    return lowercase;
}

std::string_view trim(std::string_view text) {
    const std::size_t first = text.find_first_not_of(kWhitespace);
    if (first == std::string_view::npos) return {};

    return text.substr(first, text.find_last_not_of(kWhitespace) - first + 1);
}

// Removes prefix from the front of text. Returns false, leaving text as it
// is, when text doesn't start with it.
bool consume(std::string_view &text, std::string_view prefix) {
    if (!text.starts_with(prefix)) return false;

    text.remove_prefix(prefix.size());
    return true;
}

// Removes the first line, with its newline, from text and returns it without
// the newline.
std::string_view takeLine(std::string_view &text) {
    const std::string_view line = text.substr(0, text.find('\n'));
    text.remove_prefix(std::min(line.size() + 1, text.size()));

    return line;
}

// Parses a message's first line. The result has no hash and no breaking note.
std::optional<ConventionalCommit> parseHeader(std::string_view line) {
    const auto type_end = std::find_if_not(line.begin(), line.end(), isLetter);
    const std::string_view type = line.substr(0, static_cast<std::size_t>(type_end - line.begin()));
    if (type.empty()) return std::nullopt;

    line.remove_prefix(type.size());

    std::string_view scope;
    if (consume(line, "(")) {
        scope = line.substr(0, line.find_first_of("()"));
        line.remove_prefix(scope.size());
        if (scope.empty() || !consume(line, ")")) return std::nullopt;
    }

    const bool breaking = consume(line, "!");
    if (!consume(line, ": ")) return std::nullopt;

    const std::string_view subject = trim(line);
    if (subject.empty()) return std::nullopt;

    return ConventionalCommit{"", toLowercase(type), std::string(scope), std::string(subject), breaking, ""};
}

bool isFooterLine(std::string_view line) {
    if (!consume(line, "BREAKING CHANGE")) {
        const auto token_end = std::find_if_not(line.begin(), line.end(), isFooterTokenCharacter);
        if (token_end == line.begin()) return false;

        line.remove_prefix(static_cast<std::size_t>(token_end - line.begin()));
    }

    return line.starts_with(": ") || line.starts_with(" #");
}

// Appends text to note, after one space when both hold something.
void appendToNote(std::string &note, std::string_view text) {
    if (text.empty()) return;

    if (!note.empty()) {
        note += ' ';
    }
    note += text;
}

// Reads the breaking-change footers in body, the message after its first
// line, into commit.
void parseBreakingFooters(std::string_view body, ConventionalCommit &commit) {
    bool after_blank_line = false;
    bool in_note = false;
    while (!body.empty()) {
        std::string_view line = takeLine(body);
        if (trim(line).empty()) {
            after_blank_line = true;
            in_note = false;
            continue;
        }
        if (!after_blank_line) continue;

        if (isFooterLine(line)) {
            in_note = consume(line, "BREAKING CHANGE: ") || consume(line, "BREAKING-CHANGE: ");
            commit.breaking = commit.breaking || in_note;
        }
        if (in_note) {
            appendToNote(commit.breaking_note, trim(line));
        }
    }
}

// The numbers of a SemVer string, as decimal strings so that any length works.
struct VersionNumbers {
    std::string major;
    std::string minor;
    std::string patch;
};

// Splits "X.Y.Z", without prerelease or build metadata.
VersionNumbers splitNumbers(std::string_view core) {
    const std::size_t first_dot = core.find('.');
    const std::size_t second_dot = core.find('.', first_dot + 1);

    return {
            std::string(core.substr(0, first_dot)),
            std::string(core.substr(first_dot + 1, second_dot - first_dot - 1)),
            std::string(core.substr(second_dot + 1)),
    };
}

// The parts of a SemVer string that count for precedence.
struct VersionParts {
    std::string_view core;         // "X.Y.Z"
    std::string_view pre_release;  // without the "-"; empty when there is none
};

VersionParts splitVersion(std::string_view version) {
    // Build metadata goes first: it may hold a "-" that starts no prerelease.
    const std::string_view without_build = version.substr(0, version.find('+'));
    const std::string_view core = without_build.substr(0, without_build.find('-'));
    if (core.size() == without_build.size()) return {core, {}};

    return {core, without_build.substr(core.size() + 1)};
}

// Compares two decimal numbers without leading zeros.
std::strong_ordering compareNumbers(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) return left.size() <=> right.size();

    return left.compare(right) <=> 0;
}

bool isNumeric(std::string_view identifier) {
    return std::all_of(identifier.begin(), identifier.end(), isDigit);
}

std::strong_ordering compareIdentifiers(std::string_view left, std::string_view right) {
    const bool left_is_numeric = isNumeric(left);
    const bool right_is_numeric = isNumeric(right);
    if (left_is_numeric && right_is_numeric) return compareNumbers(left, right);
    if (left_is_numeric) return std::strong_ordering::less;
    if (right_is_numeric) return std::strong_ordering::greater;

    return left.compare(right) <=> 0;
}

// Removes the first identifier, with the dot after it, from pre_release and
// returns it without the dot.
std::string_view takeIdentifier(std::string_view &pre_release) {
    const std::string_view identifier = pre_release.substr(0, pre_release.find('.'));
    pre_release.remove_prefix(std::min(identifier.size() + 1, pre_release.size()));

    return identifier;
}

// Compares two prereleases, neither of which is empty.
std::strong_ordering comparePrereleases(std::string_view left, std::string_view right) {
    while (!left.empty() && !right.empty()) {
        const std::strong_ordering order = compareIdentifiers(takeIdentifier(left), takeIdentifier(right));
        if (order != 0) return order;
    }

    // The one that still has identifiers comes last.
    return right.empty() <=> left.empty();
}

// Adds one to a decimal number.
std::string increment(std::string number) {
    const std::size_t last_non_nine = number.find_last_not_of('9');
    if (last_non_nine == std::string::npos) return "1" + std::string(number.size(), '0');

    ++number[last_non_nine];
    std::fill(number.begin() + static_cast<std::ptrdiff_t>(last_non_nine) + 1, number.end(), '0');
    return number;
}

// The level a prerelease of these numbers already stands for.
Bump prereleaseLevel(const VersionNumbers &numbers) {
    if (numbers.patch != "0") return Bump::kPatch;
    if (numbers.minor != "0") return Bump::kMinor;

    return Bump::kMajor;
}

}  // namespace

std::optional<ConventionalCommit> parseConventionalCommit(const Commit &commit) {
    std::string_view rest = commit.message;
    std::optional<ConventionalCommit> parsed = parseHeader(takeLine(rest));
    if (!parsed) return std::nullopt;

    parsed->hash = commit.hash;
    parseBreakingFooters(rest, *parsed);

    return parsed;
}

Bump bumpFor(const ConventionalCommit &commit) {
    if (commit.breaking) return Bump::kMajor;
    if (commit.type == "feat") return Bump::kMinor;
    if (commit.type == "fix" || commit.type == "perf") return Bump::kPatch;

    return Bump::kNone;
}

std::string nextVersion(std::string_view version, Bump bump) {
    if (bump == Bump::kNone) throw std::invalid_argument("nextVersion needs a Bump other than kNone");

    const auto [core, pre_release] = splitVersion(version);
    const VersionNumbers numbers = splitNumbers(core);
    if (!pre_release.empty() && bump <= prereleaseLevel(numbers)) return std::string(core);

    if (bump == Bump::kMajor) return increment(numbers.major) + ".0.0";
    if (bump == Bump::kMinor) return numbers.major + "." + increment(numbers.minor) + ".0";

    return numbers.major + "." + numbers.minor + "." + increment(numbers.patch);
}

std::weak_ordering compareVersions(std::string_view left, std::string_view right) {
    const VersionParts left_parts = splitVersion(left);
    const VersionParts right_parts = splitVersion(right);
    const VersionNumbers left_numbers = splitNumbers(left_parts.core);
    const VersionNumbers right_numbers = splitNumbers(right_parts.core);

    for (const auto number : {&VersionNumbers::major, &VersionNumbers::minor, &VersionNumbers::patch}) {
        const std::strong_ordering order = compareNumbers(left_numbers.*number, right_numbers.*number);
        if (order != 0) return order;
    }

    // A Version without a prerelease comes after every prerelease of it.
    if (left_parts.pre_release.empty() || right_parts.pre_release.empty()) {
        return left_parts.pre_release.empty() <=> right_parts.pre_release.empty();
    }

    return comparePrereleases(left_parts.pre_release, right_parts.pre_release);
}

Bump bumpBetween(std::string_view from, std::string_view to) {
    if (compareVersions(from, to) >= 0) return Bump::kNone;

    const VersionNumbers old_numbers = splitNumbers(splitVersion(from).core);
    const VersionNumbers new_numbers = splitNumbers(splitVersion(to).core);
    if (new_numbers.major != old_numbers.major) return Bump::kMajor;
    if (new_numbers.minor != old_numbers.minor) return Bump::kMinor;

    return Bump::kPatch;
}

std::string majorVersion(std::string_view version) {
    return splitNumbers(splitVersion(version).core).major;
}

std::string versionTag(std::string_view tag_pattern, std::string_view version) {
    std::string tag(tag_pattern);
    tag.replace(tag.find(kVersionPlaceholder), kVersionPlaceholder.size(), version);

    return tag;
}

std::string releaseCommitMessage(std::span<const std::string> tags) {
    if (tags.empty()) throw std::invalid_argument("releaseCommitMessage needs a tag");
    if (tags.size() == 1) return "chore(release): " + tags.front();

    std::string message = "chore(release): " + std::to_string(tags.size()) + " projects\n";
    for (const std::string &tag : tags) {
        message += "\n- " + tag;
    }

    return message;
}

}  // namespace notch
