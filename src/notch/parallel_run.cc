#include "notch/parallel_run.h"

#include <chrono>
#include <cstddef>
#include <ostream>
#include <span>

#include "notch/cli.h"
#include "notch/process.h"

namespace notch {

int runParallel(std::span<const ListedTarget> /*targets*/, std::size_t /*name_width*/, const Shell & /*shell*/,
                std::ostream & /*out*/, std::ostream & /*log*/, std::chrono::milliseconds /*grace_period*/) {
    return kExitOk;
}

}  // namespace notch
