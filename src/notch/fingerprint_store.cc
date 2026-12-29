// notch/fingerprint.h is this file's own header. clang-format would move it
// into the project group, since its name differs from this file's.
// clang-format off
#include "notch/fingerprint.h"
// clang-format on

#include <algorithm>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include "notch/entry_path.h"
#include "notch/files.h"
#include "notch/project.h"

namespace notch {
namespace {

// The file that holds the stored Fingerprint of the Target called target_name.
//
// The prefix keeps the name of a device, such as "con", from being the file name, which
// Windows doesn't allow. Nor does it allow ':', and no Target name has a '+', so names
// stay different.
std::filesystem::path storedFile(const std::filesystem::path &root, std::string_view target_name) {
    std::string name = "target-" + std::string(target_name);
    std::replace(name.begin(), name.end(), ':', '+');

    return root / ".notch" / name;
}

// The whole content of a file that stores fingerprint: a line that names the format,
// and one with the Fingerprint in hexadecimal digits.
std::string storedContent(const Fingerprint &fingerprint) {
    constexpr std::string_view kDigits = "0123456789abcdef";

    std::string content = "notch fingerprint 1\n";
    for (const std::uint8_t byte : fingerprint) {
        content += kDigits[byte >> 4];
        content += kDigits[byte & 0xf];
    }
    content += '\n';

    return content;
}

// Whether file is stored content for fingerprint. Throws std::system_error when it can't
// be read.
bool holds(const std::filesystem::path &file, const Fingerprint &fingerprint) {
    // Reading something else, such as a named pipe, might never end.
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error)) return false;

    return readFile(file) == storedContent(fingerprint);
}

// Whether path exists, with symlinks followed. False when that can't be found out.
bool outputExists(const std::filesystem::path &path) {
    std::error_code error;
    const std::filesystem::file_status status = std::filesystem::status(path, error);

    return !error && std::filesystem::exists(status);
}

// Whether there is nothing at path, not even a broken symlink.
bool isMissing(const std::filesystem::path &path) {
    std::error_code error;
    return std::filesystem::symlink_status(path, error).type() == std::filesystem::file_type::not_found;
}

// Empties file, so that it holds no Fingerprint, as far as that can be done. Leaves
// anything but a regular file alone, so that nothing is written through a symlink.
void emptyInPlace(const std::filesystem::path &file) {
    std::error_code ignored;
    if (std::filesystem::symlink_status(file, ignored).type() != std::filesystem::file_type::regular) return;

    std::filesystem::resize_file(file, 0, ignored);
}

// Creates folder, and the .gitignore in it, when they are missing. Throws
// std::system_error when it can't.
void prepareFolder(const std::filesystem::path &folder) {
    std::error_code error;
    std::filesystem::create_directory(folder, error);
    if (error) throw std::system_error(error);

    const std::filesystem::path gitignore = folder / ".gitignore";
    if (isMissing(gitignore)) {
        writeFileAtomically(gitignore, "*\n");
    }
}

}  // namespace

bool isUpToDate(const std::filesystem::path &root, const Target &target, const Fingerprint &fingerprint) {
    try {
        if (!holds(storedFile(root, target.name), fingerprint)) return false;

        return std::all_of(target.outputs.begin(), target.outputs.end(), [&](const PathEntry &output) { return outputExists(resolveEntry(root, output.text)); });
    } catch (const std::bad_alloc &) {
        throw;
    } catch (const std::exception &) {
        return false;
    }
}

std::optional<StoreProblem> storeFingerprint(const std::filesystem::path &root, std::string_view target_name, const Fingerprint &fingerprint) {
    const std::filesystem::path file = storedFile(root, target_name);

    try {
        prepareFolder(file.parent_path());
        writeFileAtomically(file, storedContent(fingerprint));
    } catch (const std::bad_alloc &) {
        throw;
    } catch (const std::system_error &error) {
        return StoreProblem{file, error.code().message()};
    } catch (const std::exception &error) {
        // Such as when there are no random numbers for the name of a temporary file.
        return StoreProblem{file, error.what()};
    }

    return std::nullopt;
}

std::optional<StoreProblem> removeFingerprint(const std::filesystem::path &root, std::string_view target_name) {
    const std::filesystem::path file = storedFile(root, target_name);

    // Some platforms report an error when .notch isn't a folder. Then there is none either.
    std::error_code error;
    std::filesystem::remove(file, error);
    if (!error || isMissing(file)) return std::nullopt;

    // Such as when .notch can't be written. The file itself often still can.
    emptyInPlace(file);

    return StoreProblem{file, error.message()};
}

}  // namespace notch
