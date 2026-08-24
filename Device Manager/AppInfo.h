#pragma once

// Central place for app identity strings. Change these freely.
namespace AppInfo
{
// The "?" button in the title bar opens this URL.
inline constexpr const char* kRepoUrl = "https://github.com/LemonSoupQ";

inline constexpr const char* kAppName = "Dvc Manager";
inline constexpr const char* kOrgName = "polin";
inline constexpr const char* kVersion = "0.1.0";

// Previous identity; used for one-time settings/theme migrations.
inline constexpr const char* kLegacyAppName = "Device Manager";
}
