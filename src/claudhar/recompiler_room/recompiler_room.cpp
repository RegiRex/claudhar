// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Who gets tables of code by address, and the look at how much address space is free. See
// recompiler_room.h.

#include <algorithm>
#include <array>

#ifdef __linux__
#include <sys/mman.h>
#endif

#include "claudhar/recompiler_room/recompiler_room.h"

namespace Claudhar {

namespace {

/// The most free tables that are ever counted: as many as 512 GiB hold
constexpr std::size_t MOST_COUNTED = 32;

/// Reserves pieces of a table's size until `most` are there or no more fits, and gives them all
/// back: the system itself says what fits, whatever the size of its address space and however
/// what is in use is spread. Nothing is written, so it takes no memory. Emulation thread; where
/// recompilers have no such tables (not Linux or Android) everything fits.
std::size_t CountFreeTables(std::size_t most) {
#ifdef __linux__
    std::array<void*, MOST_COUNTED> pieces;
    most = std::min(most, pieces.size());
    std::size_t count = 0;
    while (count < most) {
        void* const piece = mmap(nullptr, RecompilerRoom::Thresholds::TABLE_SIZE, PROT_NONE,
                                 MAP_ANONYMOUS | MAP_PRIVATE | MAP_NORESERVE, -1, 0);
        if (piece == MAP_FAILED) {
            break;
        }
        pieces[count++] = piece;
    }
    for (std::size_t i = 0; i < count; i++) {
        munmap(pieces[i], RecompilerRoom::Thresholds::TABLE_SIZE);
    }
    return count;
#else
    return most;
#endif
}

} // Anonymous namespace

RecompilerRoom::Share RecompilerRoom::Ask(ProgramKind kind) {
    using T = Thresholds;
    if (kind == ProgramKind::Module) {
        // They run little code, and there are many of them
        return {};
    }
    // All of its own, and what those that have tables may still add to their first one
    std::size_t needed = T::TABLES_EACH + holders * (T::TABLES_EACH - 1) + T::KEPT_FREE;
    if (kind == ProgramKind::System) {
        needed += T::KEPT_FOR_APPLICATION;
    }
    if (needed > MOST_COUNTED || count_free(needed) < needed) {
        return {};
    }
    holders++;
    return Share{this};
}

RecompilerRoom& RecompilerRoom::Instance() {
    static RecompilerRoom room{&CountFreeTables};
    return room;
}

} // namespace Claudhar
