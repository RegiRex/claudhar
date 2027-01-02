// Copyright 2014-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include "common/settings.h"

class INIReader;

class Config {
private:
    std::unique_ptr<INIReader> android_config;
    std::string android_config_loc;
    std::unique_ptr<INIReader> per_game_config;
    std::string per_game_config_loc;
    bool for_home_menu{}; ///< Claudhar: these are the settings of the 3DS HOME Menu
    bool while_running{}; ///< Claudhar: see the constructor
    inline static std::map<std::string, std::string> default_android_values;

    bool LoadINI(const std::string& default_contents = "", bool retry = true);
    void ReadValues();

public:
    /// Claudhar: `while_running` is for settings changed while a program runs: those it takes only
    /// at its start stay as they are in the core, and are read at the next start.
    Config(u64 title_id = 0L, bool while_running = false);
    ~Config();
    static void AddDefaultSettingValue(const std::string& key, const std::string& value);
    void Reload();
    // Load a per-game config overlay by title id. Does not create files.
    void LoadPerGameConfig(u64 title_id);
    /// Claudhar: puts the 3DS HOME Menu's own picture settings in place of the general ones.
    void ApplyHomeMenuSettings();
    void ApplyOnlineModules(u64 title_id);

    /// Claudhar: the settings that differ between the 3DS HOME Menu and the game paused beside
    /// it, which are exchanged while both run. The rest stays the game's.
    struct Picture {
        float resolution;
        float bottom_resolution;
        Settings::TextureFilter filter;
        bool integer_scaling;
        bool wide_top;
        bool spread_bottom;
        bool whole_bottom;
        Settings::LatencyMode latency_mode;
        int run_ahead_frames;

        /// Those in use now. Any thread.
        static Picture Current();
        /// Puts these in use. Any thread; the renderer reads them with its next frame.
        void Use() const;
    };

private:
    /**
     * Applies a value read from the android_config to a Setting.
     *
     * @param group The name of the INI group
     * @param setting The setting to modify
     */
    template <typename Type, bool ranged>
    void ReadSetting(const std::string& group, Settings::Setting<Type, ranged>& setting);

    /**
     * Reads a value honoring per_game config, and returns it.
     * Does not modify the setting.
     *
     * @param group The name of the INI group
     * @param setting The setting to modify
     */
    template <typename Type, bool ranged>
    Type GetSetting(const std::string& group, Settings::Setting<Type, ranged>& setting);

    template <typename Type>
    Type GetSettingFromKey(const std::string& group, const std::string& key,
                           std::optional<Type> default_value = std::nullopt);
};
