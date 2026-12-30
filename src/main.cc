#include <cstdlib>
#include <iostream>
#include <string_view>
#include <vector>

#include "notch/cli.h"

int main(int argc, char **argv) {
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    const int exit_code = notch::run(args, std::cout, std::cerr);

    // Output that couldn't be written may still be in a buffer, as on macOS. An
    // ordinary exit would write it again, and on a closed pipe SIGPIPE would then
    // end notch instead of exit_code.
    std::cout.flush();
    if (!std::cout || !std::cerr) {
        std::_Exit(exit_code);
    }

    return exit_code;
}
