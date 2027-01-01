// Copyright 2024-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#pragma once

#include <array>
#include <functional>
#include <memory>
#include "common/common_types.h"
#include "common/swap.h"
#include "core/core.h"
#include "core/file_sys/ncch_container.h"
#include "core/hle/service/fs/fs_user.h"
#include "core/loader/loader.h"
#include "network/artic_base/artic_base_client.h"

namespace Loader {

/// Loads an NCCH file (e.g. from a CCI, or the first NCCH in a CXI)
class Apploader_Artic final : public AppLoader {
public:
    enum class ArticInitMode {
        NONE,
        O3DS,
        N3DS,
    };
    Apploader_Artic(Core::System& system_, const std::string& server_addr, u16 server_port,
                    ArticInitMode init_mode);

    ~Apploader_Artic() override;

    /// Claudhar: what Prefetch is doing, or why it failed. The app's text for each goes by these
    /// numbers (ArticLoad.kt).
    enum class PrefetchStage : int {
        Connecting = 0,   ///< Reaching the 3DS, until it is ready
        SystemData = 1,   ///< The console's files and the program's headers; for the setup only
        Program = 2,      ///< The program's code
        Starting = 3,     ///< All is there
        Incompatible = 4, ///< Failed: Artic Setup Tool is of another version
        Refused = 5,      ///< Failed: the 3DS answered with an error, which its screen shows
    };
    /// Told each step: the stage, what of it is done and what it has in all (0 for unknown).
    using PrefetchProgress = std::function<void(PrefetchStage, int, int)>;

    /**
     * Claudhar: fetches all that Load needs from the 3DS, which took a minute in Load, with the
     * display surfaces held and nothing on screen. Load then finds it here. Called by the
     * emulation thread, before the surfaces are taken. Returns false if the 3DS can't be reached,
     * refuses or is given up on (see GetClient); the connection is closed then.
     */
    bool Prefetch(const PrefetchProgress& progress);

    /// Claudhar: the connection, for another thread to cancel while Prefetch runs.
    std::shared_ptr<Network::ArticBase::Client> GetClient() const {
        return client;
    }

    /**
     * Returns the type of the file
     * @param file FileUtil::IOFile open file
     * @return FileType found, or FileType::Error if this loader doesn't know it
     */
    static FileType IdentifyType(FileUtil::IOFileBase* file);

    FileType GetFileType() override {
        return IdentifyType(file.get());
    }

    [[nodiscard]] std::span<const u32> GetPreferredRegions() const override {
        return preferred_regions;
    }

    ResultStatus Load(std::shared_ptr<Kernel::Process>& process) override;

    std::pair<std::optional<u32>, ResultStatus> LoadCoreVersion() override;

    /**
     * Loads the Exheader and returns the system mode for this application.
     * @returns A pair with the optional system mode, and and the status.
     */
    std::pair<std::optional<Kernel::MemoryMode>, ResultStatus> LoadKernelMemoryMode() override;

    std::pair<std::optional<Kernel::New3dsHwCapabilities>, ResultStatus> LoadNew3dsHwCapabilities()
        override;

    bool IsN3DSExclusive() override;

    ResultStatus IsExecutable(bool& out_executable) override;

    ResultStatus ReadCode(std::vector<u8>& buffer) override;

    ResultStatus ReadIcon(std::vector<u8>& buffer, bool prefer_update_icon) override;

    ResultStatus ReadBanner(std::vector<u8>& buffer) override;

    ResultStatus ReadLogo(std::vector<u8>& buffer) override;

    ResultStatus ReadProgramId(u64& out_program_id) override;

    ResultStatus ReadExtdataId(u64& out_extdata_id) override;

    ResultStatus ReadRomFS(std::shared_ptr<FileSys::RomFSReader>& romfs_file) override;

    ResultStatus ReadUpdateRomFS(std::shared_ptr<FileSys::RomFSReader>& romfs_file) override;

    ResultStatus DumpRomFS(const std::string& target_path) override;

    ResultStatus DumpUpdateRomFS(const std::string& target_path) override;

    ResultStatus ReadTitle(std::string& title, bool prefer_update_icon) override;

    bool SupportsSaveStates() override {
        return false;
    }

    bool SupportsMultipleInstancesForSameFile() override {
        return false;
    }

    bool DoingInitialSetup() override {
        return is_initial_setup;
    }

private:
    static constexpr u32 SETUP_TOOL_VERSION = 2;
    /**
     * Loads .code section into memory for booting
     * @param process The newly created process
     * @return ResultStatus result of function
     */
    ResultStatus LoadExec(std::shared_ptr<Kernel::Process>& process);

    ResultStatus LoadExecImpl(std::shared_ptr<Kernel::Process>& process, u64_le program_id,
                              const ExHeader_Header& exheader, std::vector<u8>& code);

    /// Reads the region lockout info in the SMDH and send it to CFG service
    /// If an SMDH is not present, the program ID is compared against a list
    /// of known system titles to determine the region.
    void ParseRegionLockoutInfo(u64 program_id);

    bool LoadExheader();

    ResultStatus LoadProductInfo(Service::FS::FS_USER::ProductInfo& out);

    void EnsureClientConnected();

    // Claudhar: these ask the 3DS, or take what Prefetch has asked for already
    using Response = Network::ArticBase::Client::Response;
    bool PrefetchAll(const PrefetchProgress& progress);
    bool CheckLinkedConsole();
    std::optional<Response> GetSystemFile(u8 index);
    std::optional<Response> GetNIM();

    static constexpr u8 NUM_SYSTEM_FILES = 6;
    bool linked_console_checked = false;
    bool incompatible = false; ///< Artic Setup Tool's version is another
    std::array<std::optional<Response>, NUM_SYSTEM_FILES> prefetched_files;
    std::optional<Response> prefetched_nim;
    std::vector<u8> prefetched_code;
    PrefetchProgress code_progress; ///< Set while Prefetch reads the code

    ExHeader_Header program_exheader{};
    bool program_exheader_loaded = false;
    bool is_initial_setup = false;
    ArticInitMode artic_init_mode = ArticInitMode::NONE;

    std::optional<u64> cached_title_id = std::nullopt;
    std::optional<Service::FS::FS_USER::ProductInfo> cached_product_info = std::nullopt;
    std::vector<u8> cached_icon;
    std::vector<u8> cached_banner;
    std::vector<u8> cached_logo;

    std::vector<u32> preferred_regions;

    std::string server_address;
    std::shared_ptr<Network::ArticBase::Client> client;
    bool client_connected = false;

    std::shared_ptr<FileSys::RomFSReader> main_romfs_reader = nullptr;
    std::shared_ptr<FileSys::RomFSReader> update_romfs_reader = nullptr;
};

} // namespace Loader
