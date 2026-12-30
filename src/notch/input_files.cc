#include "notch/input_files.h"

#include <algorithm>
#include <cassert>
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
#include "notch/star_pattern.h"

namespace notch {
namespace {

// Names are compared as the platform stores them, since converting one to
// std::string can throw on Windows.
using NativeString = std::filesystem::path::string_type;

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

// The type of entry as listing its folder gave it: symlink, regular, directory, or unknown for
// anything else. Doesn't look at entry again, unless the file system lists names without types.
std::filesystem::file_type listedType(const std::filesystem::directory_entry &entry) {
    std::error_code error;
#ifdef _MSC_VER
    // This is what the listing gave, and it tells a junction from the folder that it leads to.
    const std::filesystem::file_type type = entry.symlink_status(error).type();
    if (isLink(type)) return std::filesystem::file_type::symlink;
    if (type == std::filesystem::file_type::regular || type == std::filesystem::file_type::directory) return type;
#else
    // The other two follow a symlink, so this comes first.
    if (entry.is_symlink(error)) return std::filesystem::file_type::symlink;
    if (error) return std::filesystem::file_type::unknown;
    if (entry.is_regular_file(error)) return std::filesystem::file_type::regular;
    if (entry.is_directory(error)) return std::filesystem::file_type::directory;
#endif

    return std::filesystem::file_type::unknown;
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

// The lists.

// An entry of a list that names a Project.
struct Include {
    std::size_t list = 0;    // the index of the Shared Inputs that it stands for
    bool has_match = false;  // whether something that those found is left after this list's own exclusions
};

// One list of inputs: the Target's own, or the Shared Inputs of a Project.
struct List {
    std::string project;         // the Project whose Shared Inputs it is, or empty for the Target's own list
    std::filesystem::path root;  // where its entries start
    std::span<const PathEntry> inputs;
    std::vector<Pattern> left_out;  // its entries with '!', and for the Target's own list the Outputs
    std::vector<Include> includes;  // for its entries that name a Project, in their order
    bool is_followed = false;
};

// Puts the list of a Target and all Shared Inputs that it reaches in one vector, each once and
// after every list that it includes. So the Target's own list is the last one.
class ListCollector {
public:
    explicit ListCollector(std::span<const Project> projects)
        : projects_(projects) {}

    std::vector<List> collect(const std::filesystem::path &root, std::span<const PathEntry> inputs, std::span<const PathEntry> outputs) {
        add("", root, inputs);

        // An Output has no '*', so as a pattern it is that path and everything in it.
        List &own = lists_.back();
        for (const PathEntry &output : outputs) {
            own.left_out.push_back(parsePattern(own.root, output.text));
        }

        return std::move(lists_);
    }

private:
    // Returns the index of the list, after adding those that it includes.
    std::size_t add(const std::string &project, const std::filesystem::path &root, std::span<const PathEntry> inputs) {
        List list{project, resolveEntry(root, "."), inputs, {}, {}};
        for (const PathEntry &input : inputs) {
            const std::string_view name = namedProject(input);
            if (!name.empty()) {
                list.includes.push_back({indexOf(name)});
            } else if (input.text.starts_with('!')) {
                list.left_out.push_back(parsePattern(list.root, std::string_view(input.text).substr(1)));
            }
        }

        lists_.push_back(std::move(list));
        return lists_.size() - 1;
    }

    std::size_t indexOf(std::string_view name) {
        const auto known = indexes_.find(name);
        if (known != indexes_.end()) return known->second;

        const Project *project = projectNamed(projects_, name);
        assert(project != nullptr);
        const std::size_t index = add(project->name, project->root, project->inputs);
        indexes_.emplace(name, index);

        return index;
    }

    std::span<const Project> projects_;
    std::vector<List> lists_;
    std::map<std::string_view, std::size_t> indexes_;  // by the name of the Project
};

// What the exclusions of one list say about one path.
struct LeftOut {
    std::vector<Progress> progress;  // for each of List::left_out, empty above its start too
    bool itself = false;             // whether the path is left out, if it isn't a folder
    bool all_below = false;          // whether everything in it is, if it is a folder
};

// For folder, wherever it is.
LeftOut leftOutAt(const List &list, const std::filesystem::path &folder) {
    LeftOut left_out;
    for (const Pattern &pattern : list.left_out) {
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
LeftOut leftOutBelow(const List &list, const LeftOut &above, const std::filesystem::path &path, const NativeString &name) {
    LeftOut left_out;
    for (std::size_t i = 0; i < list.left_out.size(); ++i) {
        const Pattern &pattern = list.left_out[i];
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

// Finds the Inputs of one Target. Used once.
//
// It follows each list once. For every path it keeps what all lists on the ways from there up
// to the Target leave out, so that it knows at once which of them the path gets to.
class InputFinder {
public:
    // lists is what ListCollector gives.
    explicit InputFinder(std::vector<List> lists)
        : lists_(std::move(lists)) {}

    InputFiles find() {
        followList(lists_.size() - 1);
        if (unreadable_) return InputFiles{{}, {}, std::move(unreadable_)};

        InputFiles found{{}, std::move(unmatched_), std::nullopt};
        for (auto &[name, file] : files_) {
            found.files.push_back(std::move(file));
        }

        return found;
    }

private:
    // One list on the ways from the list that is followed now up to the Target.
    struct Stop {
        struct Way {
            std::size_t from = 0;     // the index in stops_ of the list that is included
            std::size_t include = 0;  // the index in List::includes of the entry that does
        };

        std::size_t list = 0;
        std::vector<Way> ways;  // empty for the list that is followed
    };

    // What each list in stops_ leaves out.
    using LeftOuts = std::vector<LeftOut>;

    // A path that the pattern that is followed can match, before looking at the disk.
    struct Candidate {
        std::filesystem::path path;
        Advance next;
        LeftOuts left_outs;

        // What the pattern and its own list want of it: the path itself if it isn't a folder, and
        // what is in it if it is one.
        bool wants_itself = false;
        bool wants_below = false;

        // Whether every way up to the Target leaves that out, so that it isn't looked at.
        bool is_itself_cut_off = false;
        bool is_below_cut_off = false;

        bool needsLook() const { return (wants_itself && !is_itself_cut_off) || (wants_below && !is_below_cut_off); }
    };

    // The lists on the ways from the one at index up to the Target: that one first and the
    // Target's own last, each after those that it includes.
    std::vector<Stop> stopsFrom(std::size_t index) const {
        std::vector<Stop> stops{{index, {}}};
        std::map<std::size_t, std::size_t> places{{index, 0}};  // indexes in stops, by those in lists_
        for (std::size_t i = index + 1; i < lists_.size(); ++i) {
            Stop stop{i, {}};
            for (std::size_t include = 0; include < lists_[i].includes.size(); ++include) {
                const auto place = places.find(lists_[i].includes[include].list);
                if (place != places.end()) {
                    stop.ways.push_back({place->second, include});
                }
            }
            if (stop.ways.empty()) continue;

            places.emplace(i, stops.size());
            stops.push_back(std::move(stop));
        }

        return stops;
    }

    // Follows the entries of the list at index in their order, and first those of the lists that they name.
    // Stops as soon as something is unreadable, as everything below does.
    void followList(std::size_t index) {
        List &list = lists_[index];
        if (list.is_followed) return;

        list.is_followed = true;
        std::size_t include = 0;
        for (const PathEntry &input : list.inputs) {
            if (input.text.starts_with('!')) continue;

            bool has_match = false;
            if (namedProject(input).empty()) {
                has_match = followPattern(index, parsePattern(list.root, input.text));
            } else {
                followList(list.includes[include].list);
                has_match = list.includes[include].has_match;
                ++include;
            }
            if (unreadable_) return;

            if (!has_match) {
                unmatched_.push_back({list.project, input.text});
            }
        }
    }

    // Finds what pattern, an entry of the list at index, matches. Returns whether that is anything.
    bool followPattern(std::size_t index, const Pattern &pattern) {
        // Following another list in between has changed them.
        if (stops_.empty() || stops_.front().list != index) {
            stops_ = stopsFrom(index);
        }
        has_match_ = false;

        LeftOuts left_outs;
        for (const Stop &stop : stops_) {
            left_outs.push_back(leftOutAt(lists_[stop.list], pattern.start));
        }
        if (left_outs.front().all_below) return false;

        if (isCutOff(left_outs, &LeftOut::all_below)) {
            countMatch(left_outs, &LeftOut::all_below);
        } else {
            enter(pattern, pattern.start, startOf(pattern), left_outs);
        }

        return has_match_;
    }

    // For each of stops_, whether a path gets there and is left after its exclusions. aspect says
    // whether that is about the path itself or everything in it.
    std::vector<bool> arrivals(const LeftOuts &left_outs, bool LeftOut::*aspect) const {
        std::vector<bool> arrives(stops_.size());
        for (std::size_t i = 0; i < stops_.size(); ++i) {
            const std::vector<Stop::Way> &ways = stops_[i].ways;
            const bool is_brought = ways.empty() || std::ranges::any_of(ways, [&arrives](const Stop::Way &way) { return arrives[way.from]; });
            arrives[i] = is_brought && !(left_outs[i].*aspect);
        }

        return arrives;
    }

    // Whether a path that its own list doesn't leave out never gets to the Target because of the
    // lists that include it. What the Target's own list leaves out of its own entries isn't
    // wanted in the first place.
    bool isCutOff(const LeftOuts &left_outs, bool LeftOut::*aspect) const {
        return !arrivals(left_outs, aspect).back();
    }

    // Counts a path as a match of the entry that is followed, and of every entry that brings it
    // further up.
    void countMatch(const LeftOuts &left_outs, bool LeftOut::*aspect) {
        has_match_ = true;

        const std::vector<bool> arrives = arrivals(left_outs, aspect);
        for (std::size_t i = 0; i < stops_.size(); ++i) {
            if (left_outs[i].*aspect) continue;

            for (const Stop::Way &way : stops_[i].ways) {
                if (arrives[way.from]) {
                    lists_[stops_[i].list].includes[way.include].has_match = true;
                }
            }
        }
    }

    // Finds what pattern matches in folder.
    void enter(const Pattern &pattern, const std::filesystem::path &folder, const Progress &progress, const LeftOuts &left_outs) {
        if (needsListing(pattern, progress)) {
            for (const auto &[name, entry] : entriesIn(folder)) {
                if (unreadable_) return;

                visit(pattern, folder, name, &entry, progress, left_outs);
            }
            return;
        }

        for (const NativeString &name : literalNames(pattern, progress)) {
            if (unreadable_) return;

            visit(pattern, folder, name, nullptr, progress, left_outs);
        }
    }

    // The names that the parts without '*' give, for a Progress that needs no listing.
    static std::set<NativeString> literalNames(const Pattern &pattern, const Progress &progress) {
        std::set<NativeString> names;
        for (const std::size_t index : progress) {
            names.insert(pattern.parts[index]);
        }

        return names;
    }

    // Works out what name in folder is to pattern. Empty when neither it nor anything below it is wanted.
    std::optional<Candidate> candidateAt(const Pattern &pattern, const std::filesystem::path &folder, const NativeString &name, const Progress &progress, const LeftOuts &folder_left_outs) const {
        Candidate candidate{folder / name, advance(pattern, progress, name), {}};
        if (!candidate.next.matches && candidate.next.progress.empty()) return std::nullopt;

        const std::filesystem::path &path = candidate.path;
        const bool is_git = path.filename() == ".git" && !leadsToRoot(path);
        const bool is_notch = path.filename() == ".notch" && !leadsToRoot(path);
        if (is_git) return std::nullopt;

        for (std::size_t i = 0; i < stops_.size(); ++i) {
            candidate.left_outs.push_back(leftOutBelow(lists_[stops_[i].list], folder_left_outs[i], path, name));
        }

        const LeftOut &own = candidate.left_outs.front();
        candidate.wants_itself = candidate.next.matches && !own.itself;
        candidate.wants_below = !candidate.next.progress.empty() && !own.all_below && !is_notch;
        if (!candidate.wants_itself && !candidate.wants_below) return std::nullopt;

        candidate.is_itself_cut_off = isCutOff(candidate.left_outs, &LeftOut::itself);
        candidate.is_below_cut_off = isCutOff(candidate.left_outs, &LeftOut::all_below);

        return candidate;
    }

    // Whether path is the root of the list that is followed or a folder above it. The names in those don't count.
    bool leadsToRoot(const std::filesystem::path &path) const { return isSameOrInside(lists_[stops_.front().list].root, path); }

    // Counts what is cut off of candidate as a match, for a path that isn't looked at or isn't there.
    // type is what listing its folder gave: a folder doesn't match by itself, and nothing is below
    // a file. Anything else can be both.
    void countCutOff(const Candidate &candidate, std::filesystem::file_type type = std::filesystem::file_type::unknown) {
        if (candidate.wants_itself && candidate.is_itself_cut_off && type != std::filesystem::file_type::directory) {
            countMatch(candidate.left_outs, &LeftOut::itself);
        }
        if (candidate.wants_below && candidate.is_below_cut_off && type != std::filesystem::file_type::regular) {
            countMatch(candidate.left_outs, &LeftOut::all_below);
        }
    }

    // Follows the parts without '*' below candidate, which is no folder, to what is cut off there:
    // that counts whether or not it exists.
    void leadOn(const Pattern &pattern, const Candidate &candidate, const Progress &progress) {
        if (!candidate.wants_below || candidate.is_below_cut_off || needsListing(pattern, progress)) return;

        for (const NativeString &name : literalNames(pattern, progress)) {
            const std::optional<Candidate> below = candidateAt(pattern, candidate.path, name, progress, candidate.left_outs);
            if (!below) continue;

            countCutOff(*below);
            leadOn(pattern, *below, below->next.progress);
        }
    }

    // Looks at name in folder, if pattern can match it or something below it. listed
    // is what listing folder gave for the name, or nullptr when it comes from the pattern.
    void visit(const Pattern &pattern, const std::filesystem::path &folder, const NativeString &name, const std::filesystem::directory_entry *listed, const Progress &progress, const LeftOuts &folder_left_outs) {
        const std::optional<Candidate> found = candidateAt(pattern, folder, name, progress, folder_left_outs);
        if (!found) return;
        if (!found->needsLook()) return countCutOff(*found, listed != nullptr ? listedType(*listed) : std::filesystem::file_type::unknown);

        const std::filesystem::path &path = found->path;
        std::error_code error;
        std::filesystem::file_type type = std::filesystem::symlink_status(path, error).type();
        const bool is_there = type != std::filesystem::file_type::not_found;
        if (is_there && error) return fail(path, error);
        if (!is_there || (listed == nullptr && !isSpelledAsOnDisk(folder, name))) {
            countCutOff(*found);
            return leadOn(pattern, *found, found->next.progress);
        }

        const bool is_link = isLink(type);
        bool counts_as_link = false;
        if (is_link) {
            type = std::filesystem::status(path, error).type();
            const bool is_broken = type == std::filesystem::file_type::not_found || isSymlinkLoop(error);
            if (!is_broken && error) return fail(path, error);

            const bool is_unentered = type == std::filesystem::file_type::directory && found->next.matches_with_star;
            counts_as_link = is_broken || is_unentered;
        }

        if (found->wants_itself && (counts_as_link || type == std::filesystem::file_type::regular)) {
            addItself(*found, counts_as_link);
        }
        if (unreadable_) return;

        // Only a part without '*' follows a symlink, so a loop of them ends with the pattern.
        const Progress &below = is_link ? found->next.literal_progress : found->next.progress;
        if (!found->wants_below || below.empty()) return;

        if (type != std::filesystem::file_type::directory) {
            leadOn(pattern, *found, below);
        } else if (found->is_below_cut_off) {
            countMatch(found->left_outs, &LeftOut::all_below);
        } else {
            enter(pattern, path, below, found->left_outs);
        }
    }

    // What is in folder by name, in the order of the bytes of the names, or of their UTF-16
    // units on Windows. Nothing when it is gone by now.
    std::map<NativeString, std::filesystem::directory_entry> entriesIn(const std::filesystem::path &folder) {
        std::map<NativeString, std::filesystem::directory_entry> entries;
        std::error_code error;
        std::filesystem::directory_iterator entry(folder, error);
        for (; !error && entry != std::filesystem::directory_iterator(); entry.increment(error)) {
            entries.emplace(entry->path().filename().native(), *entry);
        }

        if (!error) return entries;

        if (!isNotThere(error)) {
            fail(folder, error);
        }

        return {};
    }

    // Adds the file or symlink at candidate, unless it is cut off. A symlink counts as the path it
    // holds when counts_as_link is set.
    void addItself(const Candidate &candidate, bool counts_as_link) {
        const std::filesystem::path &file = candidate.path;
        if (!candidate.is_itself_cut_off) {
            std::error_code error;
            const std::filesystem::path target = counts_as_link ? std::filesystem::read_symlink(file, error) : std::filesystem::path();
            if (isNotThere(error)) return;
            if (error) return fail(file, error);

            try {
                const std::string name = relativeText(file, targetRoot());
                files_.try_emplace(name, InputFile{file, name, counts_as_link ? std::optional(genericText(target)) : std::nullopt});
            } catch (const std::system_error &invalid) {
                return fail(file, invalid.code());
            }
        }

        countMatch(candidate.left_outs, &LeftOut::itself);
    }

    void fail(const std::filesystem::path &path, const std::error_code &error) {
        unreadable_ = UnreadableInput{relativeText(showable(path), showable(targetRoot())), error.message()};
    }

    // The root of the Target's Project, which the names in the result start from.
    const std::filesystem::path &targetRoot() const { return lists_.back().root; }

    std::vector<List> lists_;  // each after those that it includes, so the Target's own is the last
    std::vector<Stop> stops_;  // from the list that is followed now
    bool has_match_ = false;   // whether the entry that is followed now has a match

    std::map<std::string, InputFile> files_;  // by name
    std::vector<UnmatchedInput> unmatched_;
    std::optional<UnreadableInput> unreadable_;
};

}  // namespace

InputFiles findInputFiles(std::span<const Project> projects, const std::filesystem::path &root, std::span<const PathEntry> inputs,
                          std::span<const PathEntry> outputs) {
    return InputFinder(ListCollector(projects).collect(root, inputs, outputs)).find();
}

}  // namespace notch
