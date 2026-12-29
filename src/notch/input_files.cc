#include "notch/input_files.h"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "notch/entry_path.h"
#include "notch/project.h"

namespace notch {
namespace {

// Names are compared as the platform stores them, since converting one to
// std::string can throw on Windows.
using NativeChar = std::filesystem::path::value_type;
using NativeString = std::filesystem::path::string_type;

constexpr NativeChar kStar = '*';

const NativeString &star() {
    static const NativeString text(1, kStar);
    return text;
}

const NativeString &doubleStar() {
    static const NativeString text(2, kStar);
    return text;
}

bool hasStar(const NativeString &part) {
    return part.find(kStar) != NativeString::npos;
}

// True when pattern, where '*' stands for any run of characters, matches all
// of name. On a mismatch, the last '*' takes one more character.
bool matchesStars(const NativeString &pattern, const NativeString &name) {
    std::size_t p = 0;
    std::size_t n = 0;
    std::size_t last_star = NativeString::npos;
    std::size_t star_end = 0;  // where in name the run of the last '*' ends

    while (n < name.size()) {
        if (p < pattern.size() && pattern[p] == kStar) {
            last_star = p++;
            star_end = n;
        } else if (p < pattern.size() && pattern[p] == name[n]) {
            ++p;
            ++n;
        } else if (last_star != NativeString::npos) {
            p = last_star + 1;
            n = ++star_end;
        } else {
            return false;
        }
    }

    return pattern.find_first_not_of(kStar, p) == NativeString::npos;
}

// Patterns.

// An entry of inputs without its '!', or one of outputs.
struct Pattern {
    std::filesystem::path start;      // the Project root, or the folder above it that the ".." parts lead to
    std::vector<NativeString> parts;  // the parts below start
    bool takes_folder = false;        // whether a folder that matches stands for everything in it
};

// How far a path has got in a Pattern: the indexes of the parts that can come next. The
// index after the last part means that the path is in a folder that matched as a whole.
// Empty when nothing below the path can match.
using Progress = std::vector<std::size_t>;

// What one more name does to a Progress.
struct Advance {
    Progress progress;               // for what is below the name
    Progress literal_progress;       // the same, but only through a part without '*'
    bool matches = false;            // whether the path up to the name matches by itself
    bool matches_with_star = false;  // whether it does so other than through a part without '*'
};

Pattern parsePattern(const std::filesystem::path &root, std::string_view text) {
    Pattern pattern{root, {}, true};

    // A path made from a plain string would be read in the ANSI code page on Windows.
    const std::filesystem::path path(std::u8string(text.begin(), text.end()));
    for (const std::filesystem::path &part : path.lexically_normal()) {
        if (part.empty() || part == ".") continue;

        if (part == "..") {
            pattern.start = pattern.start.parent_path();
        } else {
            pattern.parts.push_back(part.native());
        }
    }

    pattern.takes_folder = pattern.parts.empty() || !hasStar(pattern.parts.back());

    // "a/**/*" is every file below a, so the same as "a/**", which shows that more easily.
    while (pattern.parts.size() >= 2 && pattern.parts.back() == star() && pattern.parts[pattern.parts.size() - 2] == doubleStar()) {
        pattern.parts.pop_back();
    }

    return pattern;
}

// Whether index is that of a "**" at the end, which matches everything below.
bool isFinalDoubleStar(const Pattern &pattern, std::size_t index) {
    return index + 1 == pattern.parts.size() && pattern.parts[index] == doubleStar();
}

// Adds index to progress, with those that follow because "**" also matches no folder.
void addIndex(const Pattern &pattern, std::size_t index, Progress &progress) {
    if (index == pattern.parts.size() && !pattern.takes_folder) return;
    if (std::find(progress.begin(), progress.end(), index) != progress.end()) return;

    progress.push_back(index);
    if (index + 1 < pattern.parts.size() && pattern.parts[index] == doubleStar()) {
        addIndex(pattern, index + 1, progress);
    }
}

// The Progress in the start folder of pattern.
Progress startOf(const Pattern &pattern) {
    Progress progress;
    addIndex(pattern, 0, progress);

    return progress;
}

Advance advance(const Pattern &pattern, const Progress &progress, const NativeString &name) {
    Advance next;
    for (const std::size_t index : progress) {
        if (index == pattern.parts.size() || pattern.parts[index] == doubleStar()) {
            addIndex(pattern, index, next.progress);
            if (index == pattern.parts.size() || isFinalDoubleStar(pattern, index)) {
                next.matches = true;
                next.matches_with_star = true;
            }
            continue;
        }

        const NativeString &part = pattern.parts[index];
        if (!matchesStars(part, name)) continue;

        const bool is_last = index + 1 == pattern.parts.size();
        addIndex(pattern, index + 1, next.progress);
        next.matches = next.matches || is_last;
        if (hasStar(part)) {
            next.matches_with_star = next.matches_with_star || is_last;
        } else {
            addIndex(pattern, index + 1, next.literal_progress);
        }
    }

    return next;
}

// Whether everything below a folder with this Progress matches.
bool matchesAllBelow(const Pattern &pattern, const Progress &progress) {
    return std::any_of(progress.begin(), progress.end(), [&pattern](std::size_t index) {
        return index == pattern.parts.size() || isFinalDoubleStar(pattern, index);
    });
}

// Whether a folder with this Progress has to be listed to find what matches.
bool needsListing(const Pattern &pattern, const Progress &progress) {
    return std::any_of(progress.begin(), progress.end(), [&pattern](std::size_t index) {
        return index == pattern.parts.size() || hasStar(pattern.parts[index]);
    });
}

// The disk.

bool isNotThere(const std::error_code &error) {
    return error == std::errc::no_such_file_or_directory || error == std::errc::not_a_directory;
}

bool isSymlinkLoop(const std::error_code &error) {
#ifdef _WIN32
    constexpr int kCantResolveFilename = 1921;  // ERROR_CANT_RESOLVE_FILENAME, which has no std::errc everywhere
    if (error == std::error_code(kCantResolveFilename, std::system_category())) return true;
#endif
    return error == std::errc::too_many_symbolic_link_levels;
}

// Whether type, from symlink_status, is that of a symlink. A junction on Windows is a
// symlink to a folder in all but name.
bool isLink(std::filesystem::file_type type) {
#ifdef _MSC_VER
    if (type == std::filesystem::file_type::junction) return true;
#endif
    return type == std::filesystem::file_type::symlink;
}

// Whether folder lists name with exactly this spelling, which looking it up doesn't tell
// on a file system that ignores case. True when folder can't be listed.
bool isSpelledAsOnDisk(const std::filesystem::path &folder, const NativeString &name) {
    std::error_code error;
    std::filesystem::directory_iterator entry(folder, error);
    for (; !error && entry != std::filesystem::directory_iterator(); entry.increment(error)) {
        if (entry->path().filename().native() == name) return true;
    }

    return static_cast<bool>(error);
}

// path in UTF-8 with '/'. Throws std::system_error on Windows when it isn't valid Unicode.
std::string genericText(const std::filesystem::path &path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

// path with U+FFFD for whatever isn't valid Unicode on Windows, to show it.
std::filesystem::path showable(const std::filesystem::path &path) {
#ifdef _WIN32
    const auto is_high = [](wchar_t unit) { return unit >= 0xD800 && unit <= 0xDBFF; };
    const auto is_low = [](wchar_t unit) { return unit >= 0xDC00 && unit <= 0xDFFF; };

    std::wstring text = path.native();
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (is_high(text[i]) && i + 1 < text.size() && is_low(text[i + 1])) {
            ++i;
        } else if (is_high(text[i]) || is_low(text[i])) {
            text[i] = 0xFFFD;
        }
    }

    return std::filesystem::path(text);
#else
    return path;
#endif
}

// Finds the Inputs of one Target. Used once.
class InputFinder {
public:
    // root is absolute and lexically normal.
    InputFinder(const std::filesystem::path &root, std::span<const PathEntry> inputs, std::span<const PathEntry> outputs)
        : root_(resolveEntry(root, ".")), inputs_(inputs) {
        for (const PathEntry &input : inputs) {
            if (input.text.starts_with('!')) {
                left_out_.push_back(parsePattern(root_, std::string_view(input.text).substr(1)));
            }
        }

        // An Output has no '*', so as a pattern it is that path and everything in it.
        for (const PathEntry &output : outputs) {
            left_out_.push_back(parsePattern(root_, output.text));
        }
    }

    InputFiles find() {
        InputFiles found;
        for (const PathEntry &input : inputs_) {
            if (input.text.starts_with('!')) continue;

            const Pattern pattern = parsePattern(root_, input.text);
            const LeftOut left_out = leftOutAt(pattern.start);
            has_match_ = false;
            if (!left_out.all_below) {
                enter(pattern, pattern.start, startOf(pattern), left_out);
            }

            if (unreadable_) return InputFiles{{}, {}, std::move(unreadable_)};

            if (!has_match_) {
                found.unmatched.push_back(input.text);
            }
        }

        for (auto &[name, file] : files_) {
            found.files.push_back(std::move(file));
        }

        return found;
    }

private:
    // What left_out_ says about one path.
    struct LeftOut {
        std::vector<Progress> progress;  // for each of left_out_, empty above its start too
        bool itself = false;             // whether the path is left out, if it isn't a folder
        bool all_below = false;          // whether everything in it is, if it is a folder
    };

    // Whether path is the Project root or a folder above it. The names in those don't count.
    bool leadsToRoot(const std::filesystem::path &path) const { return isSameOrInside(root_, path); }

    // For folder, the Project root or one above it.
    LeftOut leftOutAt(const std::filesystem::path &folder) const {
        LeftOut left_out;
        for (const Pattern &pattern : left_out_) {
            Progress progress;
            if (isSameOrInside(folder, pattern.start)) {
                progress = startOf(pattern);
                for (const std::filesystem::path &part : folder.lexically_relative(pattern.start)) {
                    if (part != ".") {
                        progress = advance(pattern, progress, part.native()).progress;
                    }
                }
            }

            left_out.all_below = left_out.all_below || matchesAllBelow(pattern, progress);
            left_out.progress.push_back(std::move(progress));
        }

        return left_out;
    }

    // For path, which is name in the folder that above is for.
    LeftOut leftOutBelow(const LeftOut &above, const std::filesystem::path &path, const NativeString &name) const {
        LeftOut left_out;
        for (std::size_t i = 0; i < left_out_.size(); ++i) {
            const Pattern &pattern = left_out_[i];
            Advance next = advance(pattern, above.progress[i], name);
            if (path.native() == pattern.start.native()) {
                next.progress = startOf(pattern);
            }

            left_out.itself = left_out.itself || next.matches;
            left_out.all_below = left_out.all_below || matchesAllBelow(pattern, next.progress);
            left_out.progress.push_back(std::move(next.progress));
        }

        return left_out;
    }

    // Finds what pattern matches in folder. Stops as soon as something is unreadable, as
    // everything below does.
    void enter(const Pattern &pattern, const std::filesystem::path &folder, const Progress &progress, const LeftOut &left_out) {
        const bool is_listed = needsListing(pattern, progress);
        std::set<NativeString> names;
        if (is_listed) {
            names = namesIn(folder);
        } else {
            for (const std::size_t index : progress) {
                names.insert(pattern.parts[index]);
            }
        }

        for (const NativeString &name : names) {
            if (unreadable_) return;

            visit(pattern, folder, name, is_listed, progress, left_out);
        }
    }

    // Looks at name in folder, if pattern can match it or something below it. is_listed
    // tells whether the name comes from the disk.
    void visit(const Pattern &pattern, const std::filesystem::path &folder, const NativeString &name, bool is_listed, const Progress &progress, const LeftOut &folder_left_out) {
        const Advance next = advance(pattern, progress, name);
        if (!next.matches && next.progress.empty()) return;

        const std::filesystem::path path = folder / name;
        const bool is_git = path.filename() == ".git" && !leadsToRoot(path);
        const bool is_notch = path.filename() == ".notch" && !leadsToRoot(path);
        if (is_git) return;

        const LeftOut left_out = leftOutBelow(folder_left_out, path, name);
        const bool wants_itself = next.matches && !left_out.itself;
        const bool wants_below = !next.progress.empty() && !left_out.all_below && !is_notch;
        if (!wants_itself && !wants_below) return;

        std::error_code error;
        std::filesystem::file_type type = std::filesystem::symlink_status(path, error).type();
        if (type == std::filesystem::file_type::not_found) return;
        if (error) return fail(path, error);
        if (!is_listed && !isSpelledAsOnDisk(folder, name)) return;

        const bool is_link = isLink(type);
        if (is_link) {
            type = std::filesystem::status(path, error).type();
            const bool is_broken = type == std::filesystem::file_type::not_found || isSymlinkLoop(error);
            if (!is_broken && error) return fail(path, error);

            const bool is_unentered = type == std::filesystem::file_type::directory && next.matches_with_star;
            if (wants_itself && (is_broken || is_unentered)) {
                addLink(path);
            }
            if (is_broken) return;
        }

        if (type == std::filesystem::file_type::regular && wants_itself) {
            add(path, std::nullopt);
        }

        // Only a part without '*' follows a symlink, so a loop of them ends with the pattern.
        const Progress &below = is_link ? next.literal_progress : next.progress;
        if (type == std::filesystem::file_type::directory && wants_below && !below.empty() && !unreadable_) {
            enter(pattern, path, below, left_out);
        }
    }

    // The names in folder, in the order of their bytes, or of their UTF-16 units on
    // Windows. None when it is gone by now.
    std::set<NativeString> namesIn(const std::filesystem::path &folder) {
        std::set<NativeString> names;
        std::error_code error;
        std::filesystem::directory_iterator entry(folder, error);
        for (; !error && entry != std::filesystem::directory_iterator(); entry.increment(error)) {
            names.insert(entry->path().filename().native());
        }

        if (!error) return names;

        if (!isNotThere(error)) {
            fail(folder, error);
        }

        return {};
    }

    // Adds the symlink file as the path it holds.
    void addLink(const std::filesystem::path &file) {
        std::error_code error;
        const std::filesystem::path target = std::filesystem::read_symlink(file, error);
        if (isNotThere(error)) return;
        if (error) return fail(file, error);

        try {
            add(file, genericText(target));
        } catch (const std::system_error &invalid) {
            fail(file, invalid.code());
        }
    }

    void add(const std::filesystem::path &file, std::optional<std::string> link) {
        try {
            const std::string name = relativeText(file, root_);
            files_.try_emplace(name, InputFile{file, name, std::move(link)});
            has_match_ = true;
        } catch (const std::system_error &invalid) {
            fail(file, invalid.code());
        }
    }

    void fail(const std::filesystem::path &path, const std::error_code &error) {
        unreadable_ = UnreadableInput{relativeText(showable(path), showable(root_)), error.message()};
    }

    std::filesystem::path root_;
    std::span<const PathEntry> inputs_;
    std::vector<Pattern> left_out_;  // the entries with '!' and the Outputs

    std::map<std::string, InputFile> files_;  // by name
    std::optional<UnreadableInput> unreadable_;
    bool has_match_ = false;  // whether the entry that is followed now matches an Input
};

}  // namespace

InputFiles findInputFiles(const std::filesystem::path &root, std::span<const PathEntry> inputs, std::span<const PathEntry> outputs) {
    return InputFinder(root, inputs, outputs).find();
}

}  // namespace notch
