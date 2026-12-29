#include "notch/input_files.h"

#include <filesystem>
#include <span>

#include "notch/project.h"

namespace notch {

InputFiles findInputFiles(const std::filesystem::path & /*root*/, std::span<const PathEntry> /*inputs*/, std::span<const PathEntry> /*outputs*/) {
    return {};
}

}  // namespace notch
