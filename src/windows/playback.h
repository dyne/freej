#pragma once
#include <string>

namespace freej_windows {
// UTF-8 media paths, as required by MovieDecoder and SDL.
int play(const std::string &base, const std::string &second, const std::string &overlay = "");
}
