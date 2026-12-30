#include "notch/fingerprint.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <share.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "notch/input_files.h"
#include "notch/process.h"
#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/sha256.h"

#ifdef _WIN32
#include "notch/process_windows_support.h"
#endif

namespace notch {
namespace {

// Goes up whenever the bytes below get another meaning or order, so that a Fingerprint
// of an earlier notch never equals one of this notch.
constexpr std::uint64_t kFormat = 1;

// The operating system and processor architecture that notch was built for.
#if defined(_WIN32)
constexpr std::string_view kOperatingSystem = "windows";
#elif defined(__APPLE__)
constexpr std::string_view kOperatingSystem = "macos";
#elif defined(__linux__)
constexpr std::string_view kOperatingSystem = "linux";
#else
constexpr std::string_view kOperatingSystem = "other";
#endif

#if defined(__x86_64__) || defined(_M_X64)
constexpr std::string_view kArchitecture = "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
constexpr std::string_view kArchitecture = "arm64";
#elif defined(__i386__) || defined(_M_IX86)
constexpr std::string_view kArchitecture = "x86";
#elif defined(__arm__) || defined(_M_ARM)
constexpr std::string_view kArchitecture = "arm";
#else
constexpr std::string_view kArchitecture = "other";
#endif

// What follows the name of an Input or of a variable. The numbers are part of the format.
enum class Tag : std::uint64_t {
    kFile = 1,
    kSymlink = 2,
    kUnset = 3,
    kSet = 4,
};

// Hashes values so that different values never give the same bytes: a number and a hash
// have a fixed size, and a text comes after its length. Whoever adds a list adds its
// size first.
class FingerprintHash {
public:
    void addNumber(std::uint64_t number) {
        std::array<char, 8> bytes;
        for (char &byte : bytes) {
            byte = static_cast<char>(number & 0xff);
            number >>= 8;
        }

        hash_.update({bytes.data(), bytes.size()});
    }

    void addTag(Tag tag) { addNumber(static_cast<std::uint64_t>(tag)); }

    void addText(std::string_view text) {
        addNumber(text.size());
        hash_.update(text);
    }

    void addTexts(std::span<const std::string> texts) {
        addNumber(texts.size());
        for (const std::string &text : texts) {
            addText(text);
        }
    }

    void addDigest(const Sha256Digest &digest) {
        hash_.update({reinterpret_cast<const char *>(digest.data()), digest.size()});
    }

    Fingerprint finish() { return hash_.finish(); }

private:
    Sha256 hash_;
};

struct FileCloser {
    void operator()(FILE *file) const { fclose(file); }
};

using OpenFile = std::unique_ptr<FILE, FileCloser>;

// Opens file to read its bytes. Returns nullptr and sets errno when it can't.
OpenFile openFile(const std::filesystem::path &file) {
#ifdef _WIN32
    // Other programs may go on writing to it, as on Unix.
    return OpenFile(_wfsopen(file.c_str(), L"rb", _SH_DENYNO));
#else
    return OpenFile(fopen(file.c_str(), "rb"));
#endif
}

// The error that errno holds, or a general one when the C library didn't set it.
std::error_code lastError() {
    return {errno != 0 ? errno : EIO, std::generic_category()};
}

// Returns the hash of the contents of file, or std::nullopt with the reason in error.
//
// Reads with the C library, since not every C++ library tells a file stream's read error
// from the end of the file.
std::optional<Sha256Digest> hashContents(const std::filesystem::path &file, std::error_code &error) {
    // It was a regular file when it was found. Opening what may have taken its place,
    // such as a named pipe, might never end.
    const std::filesystem::file_status status = std::filesystem::status(file, error);
    if (error) return std::nullopt;
    if (!std::filesystem::is_regular_file(status)) {
        const bool is_gone = status.type() == std::filesystem::file_type::not_found;
        error = std::make_error_code(is_gone ? std::errc::no_such_file_or_directory : std::errc::invalid_argument);
        return std::nullopt;
    }

    errno = 0;
    const OpenFile stream = openFile(file);
    if (stream == nullptr) {
        error = lastError();
        return std::nullopt;
    }

    Sha256 hash;
    std::vector<char> buffer(std::size_t{64} * 1024);
    std::size_t size = 0;
    do {
        errno = 0;
        size = fread(buffer.data(), 1, buffer.size(), stream.get());
        hash.update({buffer.data(), size});
    } while (size == buffer.size());

    if (ferror(stream.get()) != 0) {
        error = lastError();
        return std::nullopt;
    }

    return hash.finish();
}

// The bytes of the value of the variable called name in notch's environment, or
// std::nullopt when it is unset. name is UTF-8. On Windows they are those of the UTF-16
// value, since that needn't be valid Unicode.
std::optional<std::string> environmentValue(const std::string &name) {
#ifdef _WIN32
    const std::wstring wide_name = widen(name);
    std::wstring value(256, L'\0');

    while (true) {
        // An empty value gives 0 too, but then no error.
        SetLastError(ERROR_SUCCESS);
        const DWORD size = GetEnvironmentVariableW(wide_name.c_str(), value.data(), static_cast<DWORD>(value.size()));
        if (size == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND) return std::nullopt;
        if (size < value.size()) {
            return std::string(reinterpret_cast<const char *>(value.data()), size * sizeof(wchar_t));
        }

        value.resize(size);  // it was too small, and size counts the final null
    }
#else
    const char *value = getenv(name.c_str());
    if (value == nullptr) return std::nullopt;

    return std::string(value);
#endif
}

// Adds the path and contents of every Input. Returns the first that can't be read, after
// which hash is of no use.
std::optional<UnreadableInput> addInputs(FingerprintHash &hash, const std::vector<InputFile> &files) {
    hash.addNumber(files.size());
    for (const InputFile &file : files) {
        hash.addText(file.name);
        if (file.link) {
            hash.addTag(Tag::kSymlink);
            hash.addText(*file.link);
            continue;
        }

        std::error_code error;
        const std::optional<Sha256Digest> contents = hashContents(file.file, error);
        if (!contents) return UnreadableInput{file.name, error.message()};

        hash.addTag(Tag::kFile);
        hash.addDigest(*contents);
    }

    return std::nullopt;
}

// Adds what the Project file says about how target runs, and the Target arguments.
void addTarget(FingerprintHash &hash, const Target &target, std::span<const std::string> args) {
    hash.addTexts(target.steps);

    const std::u8string cwd = target.cwd.generic_u8string();
    hash.addText(std::string(cwd.begin(), cwd.end()));

    hash.addNumber(target.env.size());
    for (const auto &[name, value] : target.env) {
        hash.addText(name);
        hash.addText(value);
    }

    hash.addTexts(args);
}

// Adds the variables called names in notch's environment, in any order.
void addEnvironment(FingerprintHash &hash, std::vector<std::string> names) {
    std::sort(names.begin(), names.end());

    hash.addNumber(names.size());
    for (const std::string &name : names) {
        hash.addText(name);

        const std::optional<std::string> value = environmentValue(name);
        hash.addTag(value ? Tag::kSet : Tag::kUnset);
        if (value) {
            hash.addText(*value);
        }
    }
}

void addPlatform(FingerprintHash &hash, ShellKind shell) {
    hash.addText(shell == ShellKind::kSh ? "sh" : "cmd");
    hash.addText(kOperatingSystem);
    hash.addText(kArchitecture);
}

// Adds the names and Fingerprints of dependencies, in any order.
void addDependencies(FingerprintHash &hash, std::span<const DependencyFingerprint> dependencies) {
    std::vector<DependencyFingerprint> sorted(dependencies.begin(), dependencies.end());
    std::sort(sorted.begin(), sorted.end(), [](const DependencyFingerprint &a, const DependencyFingerprint &b) { return a.name < b.name; });

    hash.addNumber(sorted.size());
    for (const DependencyFingerprint &dependency : sorted) {
        hash.addText(formatQualifiedName(dependency.name));
        hash.addDigest(dependency.fingerprint);
    }
}

}  // namespace

FingerprintResult fingerprintOf(std::span<const Project> projects, const std::filesystem::path &root, const Target &target,
                                std::span<const std::string> args, ShellKind shell, std::span<const DependencyFingerprint> dependencies) {
    InputFiles inputs = findInputFiles(projects, root, target.inputs, target.outputs);
    if (inputs.unreadable || !inputs.unmatched.empty()) {
        return {std::nullopt, std::move(inputs.unmatched), std::move(inputs.unreadable)};
    }

    FingerprintHash hash;
    hash.addNumber(kFormat);
    if (std::optional<UnreadableInput> unreadable = addInputs(hash, inputs.files)) return {std::nullopt, {}, std::move(unreadable)};

    addTarget(hash, target, args);
    addEnvironment(hash, target.inputs_env);
    addPlatform(hash, shell);
    addDependencies(hash, dependencies);

    return {hash.finish(), {}, std::nullopt};
}

}  // namespace notch
