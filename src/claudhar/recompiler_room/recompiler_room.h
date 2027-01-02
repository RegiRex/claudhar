// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Shares out the host's address space among the recompilers. On arm64 a recompiler is fastest
// with tables of code by address, each of which reserves 16 GiB of address space (not memory),
// and there is one recompiler for every emulated process on every emulated core. Android gives
// an app 512 GiB in all. With the 3DS's own system modules running there were enough of them to
// use that up, and the recompiler ends the app when a table it needs does not fit (seen when
// creating a Pretendo Network ID). Here a recompiler is given tables only while there is room for
// all it may ever ask for; the others look code up the slower way, which needs no such room.

#pragma once

#include <cstddef>
#include <utility>

namespace Claudhar {

/// What a process is, by how much its speed matters
enum class ProgramKind {
    Application, ///< A game or another application
    System,      ///< The HOME Menu and applets
    Module,      ///< A system module that runs in the background
};

/// Counts the recompilers that have tables and decides whether another may. Used only on the
/// emulation thread, which makes and ends every recompiler.
class RecompilerRoom {
public:
    struct Thresholds {
        /// The size of one table in the recompiler (EntryTable::SIZE in dynarmic's arm64 backend)
        static constexpr std::size_t TABLE_SIZE = std::size_t{1} << 34;
        /// The most tables one recompiler makes: MOST_TABLES and the shared one
        /// (A32AddressSpace::EntryTableFor in dynarmic)
        static constexpr std::size_t TABLES_EACH = 4;
        /// Left free for everything else, mostly the 12 GiB view of each process's memory: room
        /// for eight more processes
        static constexpr std::size_t KEPT_FREE = 6;
        /// Left free besides by the HOME Menu and applets: two recompilers of an application
        static constexpr std::size_t KEPT_FOR_APPLICATION = 2 * TABLES_EACH;
    };

    /// Counts how many tables fit into the address space now, up to the number it is given
    using CountFree = std::size_t (*)(std::size_t most);

    /// A recompiler's permission to have tables. Gives its room back when it is destroyed.
    class Share {
    public:
        Share() = default;
        explicit Share(RecompilerRoom* room_) : room{room_} {}
        Share(Share&& other) noexcept : room{std::exchange(other.room, nullptr)} {}
        Share& operator=(Share&& other) noexcept {
            std::swap(room, other.room);
            return *this;
        }
        Share(const Share&) = delete;
        Share& operator=(const Share&) = delete;
        ~Share() {
            if (room) {
                room->holders--;
            }
        }
        /// Whether the recompiler may have tables
        explicit operator bool() const {
            return room != nullptr;
        }

    private:
        RecompilerRoom* room = nullptr;
    };

    explicit RecompilerRoom(CountFree count_free_) : count_free{count_free_} {}

    /// Asks for tables for a new recompiler of a program of this kind. Emulation thread, when a
    /// process first runs on a core.
    Share Ask(ProgramKind kind);

    /// How many recompilers have tables
    std::size_t Holders() const {
        return holders;
    }

    /// The one of this app, which looks at its real address space
    static RecompilerRoom& Instance();

private:
    CountFree count_free;
    std::size_t holders = 0;
};

} // namespace Claudhar
