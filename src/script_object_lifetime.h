// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

class Entry;

namespace freej_show {
std::uint64_t native_binding_generation(const Entry &);
bool native_binding_alive(const Entry *, std::uint64_t generation);
}
