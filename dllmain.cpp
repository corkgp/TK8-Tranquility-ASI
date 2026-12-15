#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <new>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "MinHook.h"
#include "kiero.h"
#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx12.h"

#include "CppSDK/SDK/Engine_classes.hpp"
#include "CppSDK/SDK/UMG_classes.hpp"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "winhttp.lib")

// ------------------------- Mod Metadata -------------------------

static constexpr const char* kModName = "Tranquility";
static constexpr const char* kModVersion = "1.2.0"; // Update this for each release
static constexpr bool kIsTestBuild = false;         // Set to true for internal test builds, false for public release
static constexpr const char* kDefaultUpdateApiUrl = "https://api.github.com/repos/corkgp/TK8-Tranquility-ASI/releases/latest";
static constexpr const char* kDefaultReleasePageUrl = "https://github.com/corkgp/TK8-Tranquility-ASI/releases/latest";
static constexpr const char* kReleaseAssetName = "Tranquility.asi";
static constexpr const char* kBackupPrefix = "Tranquility";
static constexpr double kDefaultPanelPosX = 625.0;
static constexpr double kDefaultPanelPosY = 362.0;
static constexpr int kDefaultPanelOffset = 285;

// Cross-ASI UnrealWindow properties for bidirectional HUD Disabler coordination
static constexpr wchar_t kHudFlagsPropName[] = L"TK8_ASI_HUD_FLAGS_V1";
enum SharedHudFlags : uint32_t {
    SHF_None = 0,
    SHF_HideCharNameL = 1u << 0,
    SHF_HideCharNameR = 1u << 1
};

static constexpr wchar_t kTranqFlagsPropName[] = L"TK8_ASI_TRANQ_FLAGS_V1";
enum SharedTranqFlags : uint32_t {
    STF_None = 0,
    STF_HideNameL = 1u << 0,
    STF_HideNameR = 1u << 1
};

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// ------------------------- Keybinds, Config & Auto-INI -------------------------

enum ModFlags : uint32_t {
    MOD_NONE = 0,
    MOD_LCTRL = 1u << 0,
    MOD_RCTRL = 1u << 1,
    MOD_LSHIFT = 1u << 2,
    MOD_RSHIFT = 1u << 3,
    MOD_LALT = 1u << 4,
    MOD_RALT = 1u << 5
};

enum class BadgeAnchor : int {
    BottomLeft = 0,
    BottomRight = 1,
    TopLeft = 2,
    TopRight = 3,
    Custom = 4
};

enum class StatusToastAnchor : int {
    SameAsStartupBadge = 0,
    BottomLeft = 1,
    BottomRight = 2,
    TopLeft = 3,
    TopRight = 4,
    Custom = 5
};

struct KeyBind {
    int vk = 0;
    uint32_t mods = MOD_NONE;

    bool operator==(const KeyBind& o) const { return vk == o.vk && mods == o.mods; }
    bool operator!=(const KeyBind& o) const { return !(*this == o); }
};

enum class RebindTarget : int {
    None = 0,
    ToggleModKey = 1,
    MenuKey = 2
};

struct TranquilityConfig {
    KeyBind toggleModBind{ VK_F7, MOD_NONE };
    KeyBind menuBind{ VK_F7, MOD_LCTRL };
    bool keybindsConfigured = false;
    bool enableToggleKeybind = true;
    bool enableOnLaunch = true;

    // Tranquility options (Target values: 1=Left/P1, 2=Right/P2, 3=Both)
    bool hidePlayerNames = false;
    int targetPlayer = 3;
    bool hidePlayerRanks = true;
    int targetRanks = 3;
    bool hideMainMenuRank = true;
    bool hidePlayerMatchRank = true;
    bool hideSessionListRank = true;
    bool hideRankChanceHud = false;
    int targetRankChanceHud = 3;
    bool hidePlayerPanels = true;
    int targetPanel = 3;
    int panelOffset = kDefaultPanelOffset;
    bool hideTekkenPower = true;
    int targetPower = 3;
    bool hideWinStreaks = true;
    int targetWins = 3;
    bool hideTopStats = true;
    int targetTopStats = 3;
    bool hideProgressBar = true;
    bool hideRankPromotions = true;
    bool hideRankPrompts = true;
    bool hideRankPoints = true;
    bool hideInitialRankPopup = true;

    // Startup confirmation badge
    bool showStartupBadge = true;
    int startupBadgeSeconds = 5;
    int badgeAnchor = static_cast<int>(BadgeAnchor::BottomLeft);
    int badgeCustomX = -1;
    int badgeCustomY = -1;

    // Enable/Disable status notification overlay
    bool showStatusToast = true;
    int statusToastSeconds = 3;
    int statusToastAnchor = static_cast<int>(StatusToastAnchor::SameAsStartupBadge);
    int statusToastCustomX = -1;
    int statusToastCustomY = -1;

    // In-game update checker
    bool checkForUpdatesOnLaunch = true;
    bool keepOldBackups = true;
    std::string customUpdateUrl; // Optional [Updates] UpdateUrl= override for local testing (kIsTestBuild only)
};

static std::wstring g_modulePathW;
static std::wstring g_iniPathW;
static std::mutex g_cfgMutex;
static std::mutex g_diskWriteMutex;
static TranquilityConfig g_cfg;
static TranquilityConfig g_appliedCfg;
static bool g_appliedEnabled = false;
static uint32_t g_everHidFlags = 0;

static std::mutex g_charCodesMutex;
static std::unordered_map<std::string, std::string> g_charCodes;
static std::unordered_map<std::string, std::string> g_charTextIds;
static std::mutex g_firstRankTemplatesMutex;
static std::vector<std::vector<std::string>> g_firstRankTemplates;
static std::atomic<int> g_liveCharCodesCount{ 0 };
static std::atomic<bool> g_autoCharScanDone{ false };
static std::atomic<bool> g_rescanCharNamesRequested{ false };
static ULONGLONG g_lastCharScanAttemptTick = 0;

enum class CharScanUiState : int {
    Waiting = 0,
    Scanning = 1,
    Ready = 2,
    ZeroResolved = 3,
    MissingRefs = 4,
    LocNotReady = 5,
    HookInactive = 6
};

static std::atomic<int> g_charScanUiState{ static_cast<int>(CharScanUiState::Waiting) };
static std::atomic<ULONGLONG> g_rescanFeedbackUntilTick{ 0 };

static std::atomic<void*> g_peHookAddr{ nullptr };
static std::atomic<bool> g_peIsHost{ false };
static std::atomic<bool> g_peGameThreadSeen{ false };
static std::atomic<bool> g_peRecoverRunning{ false };
static std::atomic<bool> g_shuttingDown{ false };

static void TriggerProcessEventRecoveryAsync();

static std::atomic<bool> g_modEnabled{ false };
static std::atomic<bool> g_applyRequested{ false };
static std::atomic<bool> g_fastToggleDirty{ false };
static std::atomic<bool> g_urgentHideSweep{ false };
static HANDLE g_configSaveEvent = nullptr;
static std::atomic<bool> g_configDirty{ false };
static std::atomic<bool> g_menuOpen{ false };
static std::atomic<bool> g_firstTimeSetupOpen{ false };
static std::atomic<int> g_rebindTarget{ static_cast<int>(RebindTarget::None) };

static std::atomic<DWORD> g_gameThreadId{ 0 };
static std::atomic<HWND> g_unrealHwnd{ nullptr };
static std::atomic<uint64_t> g_statusToastSeq{ 0 };
static std::atomic<bool> g_showStartupBadgeFast{ true };
static std::atomic<uint64_t> g_cfgVersion{ 1 };
static std::atomic<uint64_t> g_menuBindPacked{ 0 };
static std::atomic<uint64_t> g_toggleBindPacked{ 0 };
static std::atomic<bool> g_enableToggleKeybindFast{ true };

static uint32_t g_lastSharedHudFlags = SHF_None;
static ULONGLONG g_lastHudFlagCheckTick = 0;

static inline uint64_t PackKeyBind(const KeyBind& kb) {
    return static_cast<uint64_t>(static_cast<uint32_t>(kb.vk)) |
        (static_cast<uint64_t>(kb.mods) << 32);
}

static inline int UnpackKeyBindVk(uint64_t packed) {
    return static_cast<int>(static_cast<uint32_t>(packed & 0xFFFFFFFFULL));
}

static inline uint32_t UnpackKeyBindMods(uint64_t packed) {
    return static_cast<uint32_t>(packed >> 32);
}

static void SyncFastConfigAtomicsLocked(const TranquilityConfig& cfg) {
    g_showStartupBadgeFast.store(cfg.showStartupBadge, std::memory_order_relaxed);
    g_menuBindPacked.store(PackKeyBind(cfg.menuBind), std::memory_order_relaxed);
    g_toggleBindPacked.store(PackKeyBind(cfg.toggleModBind), std::memory_order_relaxed);
    g_enableToggleKeybindFast.store(cfg.enableToggleKeybind, std::memory_order_relaxed);
    g_cfgVersion.fetch_add(1, std::memory_order_release);
}

static inline void SyncFastConfigAtomicsLocked() {
    SyncFastConfigAtomicsLocked(g_cfg);
}

static inline uint32_t GetSharedHudFlagsFast() {
    HWND hwnd = g_unrealHwnd.load(std::memory_order_relaxed);
    if (!hwnd) return SHF_None;
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(GetPropW(hwnd, kHudFlagsPropName)));
}

static std::mutex g_tranqFlagsMutex;
static uint32_t g_lastPublishedTranqFlags = UINT32_MAX;
static HWND g_lastPublishedTranqHwnd = nullptr;

static void PublishSharedTranqFlags(const TranquilityConfig& cfg, bool enabled) {
    HWND hwnd = g_unrealHwnd.load(std::memory_order_relaxed);
    if (!hwnd) return;

    uint32_t flags = STF_None;
    if (enabled && cfg.hidePlayerNames) {
        if (cfg.targetPlayer == 1 || cfg.targetPlayer == 3) flags |= STF_HideNameL;
        if (cfg.targetPlayer == 2 || cfg.targetPlayer == 3) flags |= STF_HideNameR;
    }

    std::lock_guard<std::mutex> lock(g_tranqFlagsMutex);
    if (g_lastPublishedTranqFlags == flags && g_lastPublishedTranqHwnd == hwnd) return;
    g_lastPublishedTranqFlags = flags;
    g_lastPublishedTranqHwnd = hwnd;

    if (flags == STF_None) {
        RemovePropW(hwnd, kTranqFlagsPropName);
    }
    else {
        SetPropW(hwnd, kTranqFlagsPropName, reinterpret_cast<HANDLE>(static_cast<uintptr_t>(flags)));
    }
}

enum HideFastFlags : uint32_t {
    HF_None = 0,
    HF_WinsL = 1u << 0,
    HF_WinsR = 1u << 1,
    HF_PowerL = 1u << 2,
    HF_PowerR = 1u << 3,
    HF_RanksL = 1u << 4,
    HF_RanksR = 1u << 5,
    HF_PanelL = 1u << 6,
    HF_PanelR = 1u << 7,
    HF_GhostL = 1u << 8,
    HF_GhostR = 1u << 9,
    HF_HideNameL = 1u << 10,
    HF_HideNameR = 1u << 11,
    HF_RankPoints = 1u << 12,
    HF_InitialRank = 1u << 13,
    HF_RankChanceL = 1u << 14,
    HF_RankChanceR = 1u << 15,
    HF_RankPromotions = 1u << 16,
    HF_ProgressBar = 1u << 17,
    HF_MainMenuRank = 1u << 18,
    HF_PlayerMatchRank = 1u << 19,
    HF_SessionListRank = 1u << 20,
    HF_TopStatsL = 1u << 21,
    HF_TopStatsR = 1u << 22,
    HF_RankPrompts = 1u << 23,
    HF_CharSelectRank = 1u << 24
};

static constexpr uint32_t HF_MenuRankMask =
HF_MainMenuRank | HF_PlayerMatchRank | HF_SessionListRank | HF_CharSelectRank;

static std::atomic<uint32_t> g_hideFlagsFast{ HF_None };
static std::atomic<int> g_panelOffsetFast{ kDefaultPanelOffset };

static void SyncHideFlagsFast(const TranquilityConfig& cfg, bool enabled) {
    uint32_t flags = HF_None;
    if (enabled) {
        if (cfg.hideWinStreaks && (cfg.targetWins == 1 || cfg.targetWins == 3))      flags |= HF_WinsL;
        if (cfg.hideWinStreaks && (cfg.targetWins == 2 || cfg.targetWins == 3))      flags |= HF_WinsR;
        if (cfg.hideTekkenPower && (cfg.targetPower == 1 || cfg.targetPower == 3))   flags |= HF_PowerL;
        if (cfg.hideTekkenPower && (cfg.targetPower == 2 || cfg.targetPower == 3))   flags |= HF_PowerR;
        if (cfg.hideTopStats && (cfg.targetTopStats == 1 || cfg.targetTopStats == 3)) flags |= HF_TopStatsL;
        if (cfg.hideTopStats && (cfg.targetTopStats == 2 || cfg.targetTopStats == 3)) flags |= HF_TopStatsR;
        if (cfg.hidePlayerRanks && (cfg.targetRanks == 1 || cfg.targetRanks == 3))   flags |= HF_RanksL;
        if (cfg.hidePlayerRanks && (cfg.targetRanks == 2 || cfg.targetRanks == 3))   flags |= HF_RanksR;
        if (cfg.hidePlayerRanks && cfg.hideMainMenuRank)                             flags |= HF_MainMenuRank;
        if (cfg.hidePlayerRanks && cfg.hidePlayerMatchRank)                          flags |= HF_PlayerMatchRank;
        if (cfg.hidePlayerRanks && cfg.hideSessionListRank)                          flags |= HF_SessionListRank;
        if (cfg.hidePlayerRanks)                                                     flags |= HF_CharSelectRank;
        if (cfg.hideRankChanceHud && (cfg.targetRankChanceHud == 1 || cfg.targetRankChanceHud == 3)) flags |= HF_RankChanceL;
        if (cfg.hideRankChanceHud && (cfg.targetRankChanceHud == 2 || cfg.targetRankChanceHud == 3)) flags |= HF_RankChanceR;
        if (cfg.hidePlayerPanels && (cfg.targetPanel == 1 || cfg.targetPanel == 3))  flags |= HF_PanelL;
        if (cfg.hidePlayerPanels && (cfg.targetPanel == 2 || cfg.targetPanel == 3))  flags |= HF_PanelR;
        if (cfg.hidePlayerNames && (cfg.targetPlayer == 1 || cfg.targetPlayer == 3)) flags |= (HF_GhostL | HF_HideNameL);
        if (cfg.hidePlayerNames && (cfg.targetPlayer == 2 || cfg.targetPlayer == 3)) flags |= (HF_GhostR | HF_HideNameR);
        if (cfg.hideProgressBar)                                                     flags |= HF_ProgressBar;
        if (cfg.hideRankPromotions)                                                  flags |= HF_RankPromotions;
        if (cfg.hideRankPrompts)                                                     flags |= HF_RankPrompts;
        if (cfg.hideRankPoints)                                                      flags |= HF_RankPoints;
        if (cfg.hideInitialRankPopup)                                                flags |= HF_InitialRank;
    }
    g_hideFlagsFast.store(flags, std::memory_order_relaxed);
    g_panelOffsetFast.store(cfg.panelOffset, std::memory_order_relaxed);
    PublishSharedTranqFlags(cfg, enabled);
}

// Cross-ASI coordination handles (badge/toast stacking, setup cascade, rebind lock)
static ULONGLONG g_badgeStartTick = 0;
static bool g_badgeExpired = false;
static HANDLE g_badgeSlotHandle = nullptr;
static int g_badgeSlotIndex = -1;
static int g_badgeSlotCorner = -1;

static uint64_t g_lastHandledToastSeq = 0;
static ULONGLONG g_toastStartTick = 0;
static bool g_toastActive = false;
static HANDLE g_toastSlotHandle = nullptr;
static int g_toastSlotIndex = -1;
static int g_toastSlotCorner = -1;

static HANDLE g_setupSlotHandle = nullptr;
static int g_setupSlotIndex = -1;
static HANDLE g_updateSlotHandle = nullptr;
static int g_updateSlotIndex = -1;
static std::mutex g_rebindMutex;
static HANDLE g_rebindLockHandle = nullptr;

static bool g_wasMenuOpen = false;
static bool g_wasSetupOpen = false;
static bool g_wasUpdatePopupOpen = false;
static bool g_applyBadgeCustomPosOnce = true;
static bool g_badgePosDirty = false;
static bool g_applyToastCustomPosOnce = true;
static bool g_toastPosDirty = false;

static std::string TrimWhitespace(const char* raw) {
    if (!raw) return {};
    size_t start = 0;
    size_t end = std::strlen(raw);
    while (start < end && std::isspace(static_cast<unsigned char>(raw[start]))) ++start;
    while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1]))) --end;
    return std::string(raw + start, end - start);
}

static std::string TrimString(const std::string& s) {
    return TrimWhitespace(s.c_str());
}

static std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (static_cast<unsigned char>(c) < 0x80) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }
    return s;
}

static std::string ToUpperAscii(std::string s) {
    for (char& c : s) {
        if (static_cast<unsigned char>(c) < 0x80) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
    }
    return s;
}

static std::wstring Utf8ToWide(const char* s) {
    if (!s || !*s) return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (len <= 1) return {};
    std::wstring out(static_cast<size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), len);
    return out;
}

static std::wstring Utf8ToWide(const std::string& s) {
    return Utf8ToWide(s.c_str());
}

static std::string WideToUtf8(const wchar_t* s, int len = -1) {
    if (!s || (len == 0) || (len < 0 && !*s)) return {};
    const int outLen = WideCharToMultiByte(CP_UTF8, 0, s, len, nullptr, 0, nullptr, nullptr);
    if (outLen <= 0) return {};
    const size_t resultLen = (len < 0) ? static_cast<size_t>(outLen - 1) : static_cast<size_t>(outLen);
    std::string out(resultLen, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, len, out.data(), outLen, nullptr, nullptr);
    return out;
}

static std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return {};
    return WideToUtf8(s.c_str(), static_cast<int>(s.size()));
}

static bool IsHttpOrHttpsUrl(const std::string& url, bool allowHttp = true) {
    if (url.size() >= 8 && ToLowerAscii(url.substr(0, 8)) == "https://") return true;
    if (allowHttp && url.size() >= 7 && ToLowerAscii(url.substr(0, 7)) == "http://") return true;
    return false;
}

static void ReleaseSlotHandle(HANDLE& handle, int& slotIndex, int& slotCorner) {
    if (handle) {
        CloseHandle(handle);
        handle = nullptr;
    }
    slotIndex = -1;
    slotCorner = -1;
}

static int AcquireSlotHandle(int corner, HANDLE& handle, int& slotIndex, int& slotCorner) {
    if (handle && slotCorner == corner && slotIndex >= 0) {
        return slotIndex;
    }
    ReleaseSlotHandle(handle, slotIndex, slotCorner);

    const DWORD pid = GetCurrentProcessId();
    for (int slot = 0; slot < 16; ++slot) {
        wchar_t evName[128]{};
        std::swprintf(evName, sizeof(evName) / sizeof(evName[0]),
            L"Local\\TK8_ASI_BadgeSlot_%lu_%d_%d", pid, corner, slot);

        SetLastError(0);
        HANDLE h = CreateEventW(nullptr, TRUE, FALSE, evName);
        if (h) {
            if (GetLastError() != ERROR_ALREADY_EXISTS) {
                handle = h;
                slotIndex = slot;
                slotCorner = corner;
                return slot;
            }
            CloseHandle(h);
        }
    }

    slotIndex = 0;
    slotCorner = corner;
    return 0;
}

static void ReleaseBadgeSlot() { ReleaseSlotHandle(g_badgeSlotHandle, g_badgeSlotIndex, g_badgeSlotCorner); }
static int AcquireBadgeSlot(int corner) { return AcquireSlotHandle(corner, g_badgeSlotHandle, g_badgeSlotIndex, g_badgeSlotCorner); }
static void ReleaseToastSlot() { ReleaseSlotHandle(g_toastSlotHandle, g_toastSlotIndex, g_toastSlotCorner); }
static int AcquireToastSlot(int corner) { return AcquireSlotHandle(corner, g_toastSlotHandle, g_toastSlotIndex, g_toastSlotCorner); }

static void ReleaseNamedSlot(HANDLE& handle, int& slotIndex) {
    if (handle) {
        CloseHandle(handle);
        handle = nullptr;
    }
    slotIndex = -1;
}

static int AcquireNamedSlot(const wchar_t* prefix, HANDLE& handle, int& slotIndex) {
    if (handle && slotIndex >= 0) {
        return slotIndex;
    }
    const DWORD pid = GetCurrentProcessId();
    for (int slot = 0; slot < 16; ++slot) {
        wchar_t evName[128]{};
        std::swprintf(evName, sizeof(evName) / sizeof(evName[0]),
            L"Local\\%ls_%lu_%d", prefix, pid, slot);

        SetLastError(0);
        HANDLE h = CreateEventW(nullptr, TRUE, FALSE, evName);
        if (h) {
            if (GetLastError() != ERROR_ALREADY_EXISTS) {
                handle = h;
                slotIndex = slot;
                return slot;
            }
            CloseHandle(h);
        }
    }
    slotIndex = 0;
    return 0;
}

static void ReleaseSetupSlot() { ReleaseNamedSlot(g_setupSlotHandle, g_setupSlotIndex); }
static int AcquireSetupSlot() { return AcquireNamedSlot(L"TK8_ASI_SetupSlot", g_setupSlotHandle, g_setupSlotIndex); }
static void ReleaseUpdateSlot() { ReleaseNamedSlot(g_updateSlotHandle, g_updateSlotIndex); }
static int AcquireUpdateSlot() { return AcquireNamedSlot(L"TK8_ASI_UpdateSlot", g_updateSlotHandle, g_updateSlotIndex); }

static void SetRebindTarget(RebindTarget target) {
    std::lock_guard<std::mutex> lock(g_rebindMutex);
    g_rebindTarget.store(static_cast<int>(target), std::memory_order_release);
    if (target != RebindTarget::None) {
        if (!g_rebindLockHandle) {
            wchar_t evName[96]{};
            std::swprintf(evName, sizeof(evName) / sizeof(evName[0]),
                L"Local\\TK8_ASI_Rebinding_%lu", GetCurrentProcessId());
            SetLastError(0);
            HANDLE h = CreateEventW(nullptr, TRUE, FALSE, evName);
            if (h) {
                if (GetLastError() != ERROR_ALREADY_EXISTS) {
                    g_rebindLockHandle = h;
                }
                else {
                    CloseHandle(h);
                }
            }
        }
    }
    else if (g_rebindLockHandle) {
        CloseHandle(g_rebindLockHandle);
        g_rebindLockHandle = nullptr;
    }
}

static bool IsAnotherModRebinding() {
    {
        std::lock_guard<std::mutex> lock(g_rebindMutex);
        if (g_rebindLockHandle) return false;
    }
    wchar_t evName[96]{};
    std::swprintf(evName, sizeof(evName) / sizeof(evName[0]),
        L"Local\\TK8_ASI_Rebinding_%lu", GetCurrentProcessId());
    HANDLE h = OpenEventW(SYNCHRONIZE, FALSE, evName);
    if (h) {
        CloseHandle(h);
        return true;
    }
    return false;
}

static bool IsModifierKey(WPARAM vk) {
    return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
        vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
        vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU;
}

static uint32_t GetCurrentModifiers(bool useMessageQueueState = false) {
    auto isDown = [useMessageQueueState](int vk) -> bool {
        return ((useMessageQueueState ? GetKeyState(vk) : GetAsyncKeyState(vk)) & 0x8000) != 0;
        };
    uint32_t m = MOD_NONE;
    if (isDown(VK_LCONTROL)) m |= MOD_LCTRL;
    if (isDown(VK_RCONTROL)) m |= MOD_RCTRL;
    if (isDown(VK_LSHIFT))   m |= MOD_LSHIFT;
    if (isDown(VK_RSHIFT))   m |= MOD_RSHIFT;
    if (isDown(VK_LMENU))    m |= MOD_LALT;
    if (isDown(VK_RMENU))    m |= MOD_RALT;
    return m;
}

static std::string GetKeyName(int vk) {
    UINT sc = MapVirtualKeyA(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
    switch (vk) {
    case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END:
    case VK_PRIOR: case VK_NEXT: case VK_LEFT: case VK_RIGHT:
    case VK_UP: case VK_DOWN: case VK_DIVIDE: case VK_NUMLOCK:
        sc |= 0x100;
        break;
    default:
        break;
    }
    char name[64]{};
    if (GetKeyNameTextA(static_cast<LONG>(sc << 16), name, sizeof(name)) > 0) {
        return std::string(name);
    }
    char fallback[16]{};
    std::snprintf(fallback, sizeof(fallback), "VK_%02X", vk);
    return std::string(fallback);
}

static std::string FormatModifiers(uint32_t mods) {
    std::string s;
    if (mods & MOD_LCTRL)  s += "L-Ctrl + ";
    if (mods & MOD_RCTRL)  s += "R-Ctrl + ";
    if (mods & MOD_LSHIFT) s += "L-Shift + ";
    if (mods & MOD_RSHIFT) s += "R-Shift + ";
    if (mods & MOD_LALT)   s += "L-Alt + ";
    if (mods & MOD_RALT)   s += "R-Alt + ";
    return s;
}

static std::string FormatKeyBind(const KeyBind& kb) {
    return FormatModifiers(kb.mods) + GetKeyName(kb.vk);
}

static int CountEnabledOptions(const TranquilityConfig& cfg) {
    int count = 0;
    if (cfg.hidePlayerNames)      ++count;
    if (cfg.hidePlayerRanks)      ++count;
    if (cfg.hideRankChanceHud)    ++count;
    if (cfg.hidePlayerPanels)     ++count;
    if (cfg.hideTekkenPower)      ++count;
    if (cfg.hideWinStreaks)       ++count;
    if (cfg.hideTopStats)         ++count;
    if (cfg.hideProgressBar)      ++count;
    if (cfg.hideRankPromotions)   ++count;
    if (cfg.hideRankPrompts)      ++count;
    if (cfg.hideRankPoints)       ++count;
    if (cfg.hideInitialRankPopup) ++count;
    return count;
}

static std::string BuildEnabledStatusText(const TranquilityConfig& cfg, bool enabled) {
    if (!enabled) return "DISABLED";
    const int count = CountEnabledOptions(cfg);
    if (count == 0) return "ENABLED | None";
    if (count == 1) return "ENABLED (1 option active)";
    char buf[48]{};
    std::snprintf(buf, sizeof(buf), "ENABLED (%d options active)", count);
    return std::string(buf);
}

static std::string LookupCharacterName(const std::string& code) {
    if (code.empty()) return "???";
    const std::string key = ToLowerAscii(code);
    std::lock_guard<std::mutex> lock(g_charCodesMutex);
    const auto it = g_charCodes.find(key);
    if (it != g_charCodes.end()) {
        return it->second; // Stored already uppercased
    }
    return "???";
}

static std::string LookupCharacterTextId(const std::string& code) {
    if (code.empty()) return {};
    const std::string key = ToLowerAscii(code);
    std::lock_guard<std::mutex> lock(g_charCodesMutex);
    const auto it = g_charTextIds.find(key);
    if (it != g_charTextIds.end()) {
        return it->second;
    }
    return {};
}

static void InitIniPath(HMODULE mod) {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(mod, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            g_modulePathW.clear();
            g_iniPathW.clear();
            return;
        }
        if (len < buf.size() - 1) {
            buf.resize(len);
            break;
        }
        if (buf.size() >= 32768) {
            buf.resize(len);
            break;
        }
        buf.resize(buf.size() * 2);
    }

    g_modulePathW = buf;
    std::wstring wbase = buf;
    const size_t wdot = wbase.find_last_of(L'.');
    const size_t wslash = wbase.find_last_of(L"\\/");
    if (wdot != std::wstring::npos && (wslash == std::wstring::npos || wdot > wslash)) {
        wbase.resize(wdot);
    }
    g_iniPathW = wbase + L".ini";
}

static void LoadConfig() {
    if (g_iniPathW.empty()) return;
    const wchar_t* p = g_iniPathW.c_str();
    std::lock_guard<std::mutex> lock(g_cfgMutex);

    const int cfgFlag = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"KeybindsConfigured", -1, p));
    const int savedToggleKey = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"ToggleModKey", -1, p));
    const int savedMenuKey = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"MenuKey", -1, p));

    if (cfgFlag == 1) {
        g_cfg.keybindsConfigured = true;
    }
    else if (cfgFlag == 0) {
        g_cfg.keybindsConfigured = false;
    }
    else {
        g_cfg.keybindsConfigured = (savedToggleKey != -1 && savedMenuKey != -1);
    }

    g_cfg.toggleModBind.vk = (savedToggleKey != -1) ? savedToggleKey : VK_F7;
    g_cfg.toggleModBind.mods = static_cast<uint32_t>(GetPrivateProfileIntW(L"Settings", L"ToggleModMods", 0, p));
    g_cfg.menuBind.vk = (savedMenuKey != -1) ? savedMenuKey : VK_F7;
    g_cfg.menuBind.mods = static_cast<uint32_t>(
        GetPrivateProfileIntW(L"Settings", L"MenuMods", (savedMenuKey == -1) ? static_cast<int>(MOD_LCTRL) : 0, p)
        );
    g_cfg.enableToggleKeybind = GetPrivateProfileIntW(L"Settings", L"EnableToggleKeybind", 1, p) != 0;
    g_cfg.enableOnLaunch = GetPrivateProfileIntW(L"Settings", L"EnableOnLaunch", 1, p) != 0;

    g_cfg.hidePlayerNames = GetPrivateProfileIntW(L"Settings", L"HidePlayerNames", 0, p) != 0;
    g_cfg.targetPlayer = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"TargetPlayer", 3, p));
    g_cfg.hidePlayerRanks = GetPrivateProfileIntW(L"Settings", L"HidePlayerRanks", 1, p) != 0;
    g_cfg.targetRanks = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"TargetRanks", 3, p));
    g_cfg.hideMainMenuRank = GetPrivateProfileIntW(L"Settings", L"HideMainMenuRank", 1, p) != 0;
    g_cfg.hidePlayerMatchRank = GetPrivateProfileIntW(L"Settings", L"HidePlayerMatchRank", 1, p) != 0;
    g_cfg.hideSessionListRank = GetPrivateProfileIntW(L"Settings", L"HideSessionListRank", 1, p) != 0;
    g_cfg.hideRankChanceHud = GetPrivateProfileIntW(L"Settings", L"HideRankChanceHud", 0, p) != 0;
    g_cfg.targetRankChanceHud = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"TargetRankChanceHud", 3, p));
    g_cfg.hidePlayerPanels = GetPrivateProfileIntW(L"Settings", L"HidePlayerPanels", 1, p) != 0;
    g_cfg.targetPanel = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"TargetPanel", 3, p));
    g_cfg.panelOffset = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"PanelOffset", kDefaultPanelOffset, p));
    g_cfg.hideTekkenPower = GetPrivateProfileIntW(L"Settings", L"HideTekkenPower", 1, p) != 0;
    g_cfg.targetPower = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"TargetPower", 3, p));
    g_cfg.hideWinStreaks = GetPrivateProfileIntW(L"Settings", L"HideWinStreaks", 1, p) != 0;
    g_cfg.targetWins = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"TargetWins", 3, p));
    g_cfg.hideTopStats = GetPrivateProfileIntW(L"Settings", L"HideTopStats", 1, p) != 0;
    g_cfg.targetTopStats = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"TargetTopStats", 3, p));
    g_cfg.hideProgressBar = GetPrivateProfileIntW(L"Settings", L"HideProgressBar", 1, p) != 0;
    g_cfg.hideRankPromotions = GetPrivateProfileIntW(L"Settings", L"HideRankPromotions", 1, p) != 0;
    g_cfg.hideRankPrompts = GetPrivateProfileIntW(L"Settings", L"HideRankPrompts", 1, p) != 0;
    g_cfg.hideRankPoints = GetPrivateProfileIntW(L"Settings", L"HideRankPoints", 1, p) != 0;
    g_cfg.hideInitialRankPopup = GetPrivateProfileIntW(L"Settings", L"HideInitialRankPopup", 1, p) != 0;

    g_cfg.showStartupBadge = GetPrivateProfileIntW(L"Settings", L"ShowStartupBadge", 1, p) != 0;
    g_cfg.startupBadgeSeconds = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"StartupBadgeSeconds", 5, p));
    g_cfg.badgeAnchor = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"BadgeAnchor", static_cast<int>(BadgeAnchor::BottomLeft), p));
    g_cfg.badgeCustomX = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"BadgePosX", -1, p));
    g_cfg.badgeCustomY = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"BadgePosY", -1, p));

    g_cfg.showStatusToast = GetPrivateProfileIntW(L"Settings", L"ShowStatusToast", 1, p) != 0;
    g_cfg.statusToastSeconds = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"StatusToastSeconds", 3, p));
    g_cfg.statusToastAnchor = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"StatusToastAnchor", static_cast<int>(StatusToastAnchor::SameAsStartupBadge), p));
    g_cfg.statusToastCustomX = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"StatusToastPosX", -1, p));
    g_cfg.statusToastCustomY = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"StatusToastPosY", -1, p));

    g_cfg.checkForUpdatesOnLaunch = GetPrivateProfileIntW(L"Settings", L"CheckForUpdatesOnLaunch", 1, p) != 0;
    g_cfg.keepOldBackups = GetPrivateProfileIntW(L"Settings", L"KeepOldBackups", 1, p) != 0;
    wchar_t customUrlBuf[512]{};
    GetPrivateProfileStringW(L"Updates", L"UpdateUrl", L"", customUrlBuf, 512, p);
    g_cfg.customUpdateUrl = TrimWhitespace(WideToUtf8(customUrlBuf).c_str());

    auto clampTarget = [](int& v) { if (v < 1 || v > 3) v = 3; };
    clampTarget(g_cfg.targetPlayer);
    clampTarget(g_cfg.targetRanks);
    clampTarget(g_cfg.targetRankChanceHud);
    clampTarget(g_cfg.targetPanel);
    clampTarget(g_cfg.targetPower);
    clampTarget(g_cfg.targetWins);
    clampTarget(g_cfg.targetTopStats);
    g_cfg.panelOffset = std::clamp(g_cfg.panelOffset, 0, 625);
    g_cfg.startupBadgeSeconds = std::clamp(g_cfg.startupBadgeSeconds, 1, 15);
    if (g_cfg.badgeAnchor < 0 || g_cfg.badgeAnchor > static_cast<int>(BadgeAnchor::Custom)) {
        g_cfg.badgeAnchor = static_cast<int>(BadgeAnchor::BottomLeft);
    }
    g_cfg.statusToastSeconds = std::clamp(g_cfg.statusToastSeconds, 1, 15);
    if (g_cfg.statusToastAnchor < 0 || g_cfg.statusToastAnchor > static_cast<int>(StatusToastAnchor::Custom)) {
        g_cfg.statusToastAnchor = static_cast<int>(StatusToastAnchor::SameAsStartupBadge);
    }

    g_modEnabled.store(g_cfg.enableOnLaunch, std::memory_order_relaxed);
    g_firstTimeSetupOpen.store(!g_cfg.keybindsConfigured, std::memory_order_relaxed);
    SyncFastConfigAtomicsLocked(g_cfg);
    SyncHideFlagsFast(g_cfg, g_cfg.enableOnLaunch);
}

static bool AtomicWriteUtf16Ini(const std::wstring& path, const std::wstring& content) {
    if (path.empty()) return false;
    const std::wstring tmpPath = path + L".tmp";
    HANDLE hFile = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    const WORD bom = 0xFEFF;
    DWORD written = 0;
    bool ok = (WriteFile(hFile, &bom, sizeof(bom), &written, nullptr) && written == sizeof(bom));
    if (ok && !content.empty()) {
        const BYTE* ptr = reinterpret_cast<const BYTE*>(content.data());
        size_t remaining = content.size() * sizeof(wchar_t);
        while (remaining > 0) {
            const DWORD chunk = static_cast<DWORD>((std::min)(remaining, static_cast<size_t>(1024 * 1024)));
            DWORD chunkWritten = 0;
            if (!WriteFile(hFile, ptr, chunk, &chunkWritten, nullptr) || chunkWritten != chunk) {
                ok = false;
                break;
            }
            ptr += chunkWritten;
            remaining -= chunkWritten;
        }
    }
    if (ok) FlushFileBuffers(hFile);
    CloseHandle(hFile);

    if (!ok) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

static std::wstring SerializeConfigToIni(const TranquilityConfig& snap) {
    std::wstring out;
    out.reserve(2048);

    auto appendKV = [&out](const wchar_t* key, const std::wstring& val) {
        out.append(key);
        out.push_back(L'=');
        out.append(val);
        out.append(L"\r\n");
        };
    auto appendBool = [&appendKV](const wchar_t* key, bool v) {
        appendKV(key, v ? L"1" : L"0");
        };
    auto appendInt = [&appendKV](const wchar_t* key, int v) {
        appendKV(key, std::to_wstring(v));
        };
    auto appendUInt = [&appendKV](const wchar_t* key, uint32_t v) {
        appendKV(key, std::to_wstring(v));
        };

    out.append(L"[Settings]\r\n");
    appendBool(L"KeybindsConfigured", snap.keybindsConfigured);
    appendBool(L"EnableToggleKeybind", snap.enableToggleKeybind);
    appendBool(L"EnableOnLaunch", snap.enableOnLaunch);
    appendInt(L"ToggleModKey", snap.toggleModBind.vk);
    appendUInt(L"ToggleModMods", snap.toggleModBind.mods);
    appendInt(L"MenuKey", snap.menuBind.vk);
    appendUInt(L"MenuMods", snap.menuBind.mods);

    appendBool(L"HidePlayerNames", snap.hidePlayerNames);
    appendInt(L"TargetPlayer", snap.targetPlayer);
    appendBool(L"HidePlayerRanks", snap.hidePlayerRanks);
    appendInt(L"TargetRanks", snap.targetRanks);
    appendBool(L"HideMainMenuRank", snap.hideMainMenuRank);
    appendBool(L"HidePlayerMatchRank", snap.hidePlayerMatchRank);
    appendBool(L"HideSessionListRank", snap.hideSessionListRank);
    appendBool(L"HideRankChanceHud", snap.hideRankChanceHud);
    appendInt(L"TargetRankChanceHud", snap.targetRankChanceHud);
    appendBool(L"HidePlayerPanels", snap.hidePlayerPanels);
    appendInt(L"TargetPanel", snap.targetPanel);
    appendInt(L"PanelOffset", snap.panelOffset);
    appendBool(L"HideTekkenPower", snap.hideTekkenPower);
    appendInt(L"TargetPower", snap.targetPower);
    appendBool(L"HideWinStreaks", snap.hideWinStreaks);
    appendInt(L"TargetWins", snap.targetWins);
    appendBool(L"HideTopStats", snap.hideTopStats);
    appendInt(L"TargetTopStats", snap.targetTopStats);
    appendBool(L"HideProgressBar", snap.hideProgressBar);
    appendBool(L"HideRankPromotions", snap.hideRankPromotions);
    appendBool(L"HideRankPrompts", snap.hideRankPrompts);
    appendBool(L"HideRankPoints", snap.hideRankPoints);
    appendBool(L"HideInitialRankPopup", snap.hideInitialRankPopup);

    appendBool(L"ShowStartupBadge", snap.showStartupBadge);
    appendInt(L"StartupBadgeSeconds", snap.startupBadgeSeconds);
    appendInt(L"BadgeAnchor", snap.badgeAnchor);
    appendInt(L"BadgePosX", snap.badgeCustomX);
    appendInt(L"BadgePosY", snap.badgeCustomY);

    appendBool(L"ShowStatusToast", snap.showStatusToast);
    appendInt(L"StatusToastSeconds", snap.statusToastSeconds);
    appendInt(L"StatusToastAnchor", snap.statusToastAnchor);
    appendInt(L"StatusToastPosX", snap.statusToastCustomX);
    appendInt(L"StatusToastPosY", snap.statusToastCustomY);

    appendBool(L"CheckForUpdatesOnLaunch", snap.checkForUpdatesOnLaunch);
    appendBool(L"KeepOldBackups", snap.keepOldBackups);

    if (!snap.customUpdateUrl.empty()) {
        out.append(L"\r\n[Updates]\r\n");
        appendKV(L"UpdateUrl", Utf8ToWide(snap.customUpdateUrl));
    }

    return out;
}

static void SnapshotAndWriteConfigLocked() {
    if (g_iniPathW.empty()) return;
    std::lock_guard<std::mutex> diskLock(g_diskWriteMutex);
    TranquilityConfig snap{};
    {
        std::lock_guard<std::mutex> lock(g_cfgMutex);
        snap = g_cfg;
    }
    AtomicWriteUtf16Ini(g_iniPathW, SerializeConfigToIni(snap));
}

static DWORD WINAPI ConfigWriterThread(LPVOID) {
    while (g_configSaveEvent && WaitForSingleObject(g_configSaveEvent, INFINITE) == WAIT_OBJECT_0) {
        if (g_shuttingDown.load(std::memory_order_acquire)) {
            if (g_configDirty.exchange(false, std::memory_order_acq_rel)) {
                SnapshotAndWriteConfigLocked();
            }
            break;
        }
        Sleep(200); // Coalesce rapid clicks into a single off-thread disk write
        ResetEvent(g_configSaveEvent);
        if (!g_configDirty.exchange(false, std::memory_order_acq_rel)) continue;
        SnapshotAndWriteConfigLocked();
    }
    return 0;
}

static void SaveConfig() {
    TranquilityConfig snap{};
    {
        std::lock_guard<std::mutex> lock(g_cfgMutex);
        SyncFastConfigAtomicsLocked(g_cfg);
        snap = g_cfg;
    }
    SyncHideFlagsFast(snap, g_modEnabled.load(std::memory_order_relaxed));

    if (g_configSaveEvent) {
        g_configDirty.store(true, std::memory_order_release);
        SetEvent(g_configSaveEvent);
        return;
    }
    SnapshotAndWriteConfigLocked();
}

static void FlushPendingConfigSync() {
    if (!g_configDirty.exchange(false, std::memory_order_acq_rel)) return;
    SnapshotAndWriteConfigLocked();
}

// ------------------------- In-Game GitHub Releases Update Checker -------------------------

enum class UpdateState : int {
    Idle = 0,
    Checking = 1,
    UpToDate = 2,
    Available = 3,
    Downloading = 4,
    Installed = 5,
    Error = 6
};

struct UpdateInfo {
    UpdateState state = UpdateState::Idle;
    std::string latestVersion;
    std::string changelog;
    std::string downloadUrl;
    std::string releasePageUrl;
    std::string statusMessage;
    std::string backupAsiName;
    std::string backupIniName;
    uint64_t bytesDownloaded = 0;
    uint64_t totalBytes = 0;
};

static std::mutex g_updateMutex;
static UpdateInfo g_updateInfo;
static std::atomic<bool> g_updatePopupOpen{ false };
static std::atomic<bool> g_updateWorkerRunning{ false };
static std::atomic<bool> g_updateInstalledInSession{ false };
static std::atomic<uint64_t> g_updateInfoVersion{ 1 };

static std::wstring GetParentDirW(const std::wstring& fullPath) {
    const size_t slash = fullPath.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return L"";
    return fullPath.substr(0, slash + 1);
}

static std::string NormalizeVersionTag(const std::string& raw) {
    std::string s = TrimWhitespace(raw.c_str());
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) {
        s.erase(s.begin());
    }
    return s;
}

static bool ParseSemVer(const std::string& raw, int outParts[3], bool* outHasPrerelease = nullptr) {
    outParts[0] = outParts[1] = outParts[2] = 0;
    if (outHasPrerelease) *outHasPrerelease = false;
    const std::string s = NormalizeVersionTag(raw);
    if (s.empty()) return false;

    int part = 0;
    bool hasDigitsInPart = false;
    bool anyDigits = false;
    for (size_t i = 0; i < s.size() && part < 3; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (std::isdigit(c)) {
            if (outParts[part] > 100000000) return false; // Prevent signed overflow
            outParts[part] = outParts[part] * 10 + static_cast<int>(c - '0');
            hasDigitsInPart = true;
            anyDigits = true;
        }
        else if (c == '.') {
            if (!hasDigitsInPart) return false;
            ++part;
            hasDigitsInPart = false;
        }
        else if (c == '-') {
            if (outHasPrerelease) *outHasPrerelease = true;
            break;
        }
        else {
            break;
        }
    }
    return anyDigits && hasDigitsInPart;
}

static bool IsRemoteVersionNewer(const std::string& remoteVer, const std::string& localVer) {
    int r[3]{}, l[3]{};
    bool rPre = false, lPre = false;
    if (!ParseSemVer(remoteVer, r, &rPre) || !ParseSemVer(localVer, l, &lPre)) return false;
    for (int i = 0; i < 3; ++i) {
        if (r[i] != l[i]) return r[i] > l[i];
    }
    // Stable release (e.g. 1.2.0) is newer than prerelease (e.g. 1.2.0-beta)
    return lPre && !rPre;
}

static bool ParseHex4(const std::string& s, size_t pos, size_t end, uint32_t& outVal) {
    if (pos + 4 > end) return false;
    uint32_t code = 0;
    for (int k = 0; k < 4; ++k) {
        const char hc = s[pos + static_cast<size_t>(k)];
        code <<= 4;
        if (hc >= '0' && hc <= '9') code |= static_cast<uint32_t>(hc - '0');
        else if (hc >= 'a' && hc <= 'f') code |= static_cast<uint32_t>(10 + hc - 'a');
        else if (hc >= 'A' && hc <= 'F') code |= static_cast<uint32_t>(10 + hc - 'A');
        else return false;
    }
    outVal = code;
    return true;
}

static void AppendUtf8Codepoint(std::string& out, uint32_t cp) {
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

static bool ExtractJsonStringAt(const std::string& json, size_t startPos, size_t endPos, std::string& outVal, size_t* outEndPos = nullptr) {
    const size_t limit = (endPos < json.size()) ? endPos : json.size();
    if (startPos >= limit || json[startPos] != '"') return false;
    std::string res;
    size_t i = startPos + 1;
    while (i < limit) {
        const char c = json[i++];
        if (c == '"') {
            outVal = std::move(res);
            if (outEndPos) *outEndPos = i;
            return true;
        }
        if (c == '\\' && i < limit) {
            const char esc = json[i++];
            switch (esc) {
            case '"':  res.push_back('"'); break;
            case '\\': res.push_back('\\'); break;
            case '/':  res.push_back('/'); break;
            case 'b':  res.push_back('\b'); break;
            case 'f':  res.push_back('\f'); break;
            case 'n':  res.push_back('\n'); break;
            case 'r':  break; // Normalize CRLF to LF for ImGui display
            case 't':  res.push_back('\t'); break;
            case 'u': {
                uint32_t code = 0;
                if (ParseHex4(json, i, limit, code)) {
                    i += 4;
                    // Decode UTF-16 surrogate pairs (e.g. emojis in GitHub release notes)
                    if (code >= 0xD800u && code <= 0xDBFFu &&
                        i + 6 <= limit && json[i] == '\\' && json[i + 1] == 'u') {
                        uint32_t low = 0;
                        if (ParseHex4(json, i + 2, limit, low) && low >= 0xDC00u && low <= 0xDFFFu) {
                            i += 6;
                            code = 0x10000u + (((code - 0xD800u) << 10) | (low - 0xDC00u));
                        }
                    }
                    if (code < 0xD800u || code > 0xDFFFu) {
                        AppendUtf8Codepoint(res, code);
                    }
                }
                break;
            }
            default:
                res.push_back(esc);
                break;
            }
        }
        else if (c != '\r') {
            res.push_back(c);
        }
    }
    return false;
}

static size_t SkipJsonWhitespace(const std::string& json, size_t pos, size_t end) {
    while (pos < end && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    return pos;
}

static size_t SkipJsonString(const std::string& json, size_t pos, size_t end) {
    if (pos >= end || json[pos] != '"') return pos;
    ++pos;
    while (pos < end) {
        const char c = json[pos++];
        if (c == '\\') {
            if (pos < end) ++pos;
        }
        else if (c == '"') {
            return pos;
        }
    }
    return end;
}

static size_t SkipJsonValue(const std::string& json, size_t pos, size_t end) {
    pos = SkipJsonWhitespace(json, pos, end);
    if (pos >= end) return end;

    const char c = json[pos];
    if (c == '"') {
        return SkipJsonString(json, pos, end);
    }
    if (c == '{' || c == '[') {
        int depth = 0;
        while (pos < end) {
            const char ch = json[pos];
            if (ch == '"') {
                pos = SkipJsonString(json, pos, end);
                continue;
            }
            if (ch == '{' || ch == '[') ++depth;
            else if (ch == '}' || ch == ']') {
                --depth;
                ++pos;
                if (depth == 0) return pos;
                continue;
            }
            ++pos;
        }
        return end;
    }
    while (pos < end && json[pos] != ',' && json[pos] != '}' && json[pos] != ']' &&
        !std::isspace(static_cast<unsigned char>(json[pos]))) {
        ++pos;
    }
    return pos;
}

static bool FindJsonObjectFieldValue(
    const std::string& json,
    size_t objStart,
    size_t objEnd,
    const char* targetKey,
    size_t& outValStart,
    size_t& outValEnd
) {
    size_t p = SkipJsonWhitespace(json, objStart, objEnd);
    if (p >= objEnd || json[p] != '{') return false;
    ++p;

    while (p < objEnd) {
        p = SkipJsonWhitespace(json, p, objEnd);
        if (p >= objEnd || json[p] == '}') return false;
        if (json[p] != '"') return false;

        std::string key;
        size_t afterKey = 0;
        if (!ExtractJsonStringAt(json, p, objEnd, key, &afterKey)) return false;

        p = SkipJsonWhitespace(json, afterKey, objEnd);
        if (p >= objEnd || json[p] != ':') return false;
        p = SkipJsonWhitespace(json, p + 1, objEnd);

        const size_t valStart = p;
        const size_t valEnd = SkipJsonValue(json, valStart, objEnd);
        if (key == targetKey) {
            outValStart = valStart;
            outValEnd = valEnd;
            return true;
        }

        p = SkipJsonWhitespace(json, valEnd, objEnd);
        if (p < objEnd && json[p] == ',') ++p;
    }
    return false;
}

static bool ExtractJsonObjectFieldString(
    const std::string& json,
    size_t objStart,
    size_t objEnd,
    const char* key,
    std::string& outVal
) {
    size_t valStart = 0, valEnd = 0;
    if (!FindJsonObjectFieldValue(json, objStart, objEnd, key, valStart, valEnd)) return false;
    if (valStart >= valEnd || json[valStart] != '"') return false;
    return ExtractJsonStringAt(json, valStart, valEnd, outVal);
}

static std::string ExtractReleaseAssetDownloadUrl(const std::string& json) {
    size_t assetsStart = 0, assetsEnd = 0;
    if (!FindJsonObjectFieldValue(json, 0, json.size(), "assets", assetsStart, assetsEnd)) return {};
    if (assetsStart >= assetsEnd || json[assetsStart] != '[') return {};

    const std::string wantedLower = ToLowerAscii(kReleaseAssetName);
    std::string fallbackAsiUrl;
    size_t p = assetsStart + 1;

    while (p < assetsEnd) {
        p = SkipJsonWhitespace(json, p, assetsEnd);
        if (p >= assetsEnd || json[p] == ']') break;

        const size_t itemStart = p;
        const size_t itemEnd = SkipJsonValue(json, itemStart, assetsEnd);
        if (itemStart < itemEnd && json[itemStart] == '{') {
            std::string assetName;
            std::string dlUrl;
            if (ExtractJsonObjectFieldString(json, itemStart, itemEnd, "name", assetName) &&
                ExtractJsonObjectFieldString(json, itemStart, itemEnd, "browser_download_url", dlUrl) &&
                IsHttpOrHttpsUrl(dlUrl, kIsTestBuild)) {
                const std::string nameLower = ToLowerAscii(assetName);
                if (nameLower == wantedLower) {
                    return dlUrl;
                }
                if (fallbackAsiUrl.empty() && nameLower.size() >= 4 &&
                    nameLower.compare(nameLower.size() - 4, 4, ".asi") == 0) {
                    fallbackAsiUrl = dlUrl;
                }
            }
        }

        p = SkipJsonWhitespace(json, itemEnd, assetsEnd);
        if (p < assetsEnd && json[p] == ',') ++p;
    }
    return fallbackAsiUrl;
}

static void SetUpdateErrorState(bool isManual, const std::string& err) {
    {
        std::lock_guard<std::mutex> lock(g_updateMutex);
        if (isManual) {
            g_updateInfo.state = UpdateState::Error;
            g_updateInfo.statusMessage = err;
        }
        else {
            g_updateInfo.state = UpdateState::Idle;
            g_updateInfo.statusMessage.clear();
        }
        g_updateInfoVersion.fetch_add(1, std::memory_order_release);
    }
    g_updateWorkerRunning.store(false, std::memory_order_release);
}

// Uses https:// for GitHub Releases (and allows http:// only when kIsTestBuild is true)
static bool WinHttpRequestToMemoryOrFile(
    const std::string& urlUtf8,
    std::string* outBody,
    const std::wstring* outFilePath,
    bool trackDownloadProgress,
    std::string& outError
) {
    if (!IsHttpOrHttpsUrl(urlUtf8, kIsTestBuild)) {
        outError = "Unsupported or invalid update URL scheme.";
        return false;
    }
    const std::wstring urlW = Utf8ToWide(urlUtf8);
    if (urlW.empty()) {
        outError = "Invalid URL.";
        return false;
    }

    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    wchar_t extraBuf[2048]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = static_cast<DWORD>(sizeof(hostBuf) / sizeof(hostBuf[0]));
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = static_cast<DWORD>(sizeof(pathBuf) / sizeof(pathBuf[0]));
    uc.lpszExtraInfo = extraBuf;
    uc.dwExtraInfoLength = static_cast<DWORD>(sizeof(extraBuf) / sizeof(extraBuf[0]));

    if (!WinHttpCrackUrl(urlW.c_str(), static_cast<DWORD>(urlW.size()), 0, &uc)) {
        outError = "Failed to parse update URL.";
        return false;
    }
    if (uc.nScheme != INTERNET_SCHEME_HTTPS && !(kIsTestBuild && uc.nScheme == INTERNET_SCHEME_HTTP)) {
        outError = "Unsupported URL scheme.";
        return false;
    }

    const bool isHttps = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    const std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (path.empty()) path = L"/";
    if (uc.dwExtraInfoLength > 0) {
        path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    }

    const std::wstring userAgent = L"TK8-CustomTitle-ASI/" + Utf8ToWide(kModVersion);
    HINTERNET hSession = WinHttpOpen(
        userAgent.c_str(),
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0
    );
    if (!hSession) {
        outError = "WinHTTP session failed.";
        return false;
    }

    WinHttpSetTimeouts(hSession, 6000, 8000, 10000, 20000);
    DWORD redirectPolicy = kIsTestBuild
        ? WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS
        : WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(hSession, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    bool ok = false;
    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), uc.nPort, 0);
    if (hConnect) {
        const DWORD reqFlags = isHttps ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hRequest = WinHttpOpenRequest(
            hConnect,
            L"GET",
            path.c_str(),
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            reqFlags
        );
        if (hRequest) {
            const wchar_t* headers = outFilePath
                ? L"Accept: application/octet-stream\r\n"
                : L"Accept: application/vnd.github+json\r\n";

            if (WinHttpSendRequest(hRequest, headers, static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hRequest, nullptr)) {
                DWORD statusCode = 0;
                DWORD statusSize = sizeof(statusCode);
                WinHttpQueryHeaders(
                    hRequest,
                    WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX,
                    &statusCode,
                    &statusSize,
                    WINHTTP_NO_HEADER_INDEX
                );

                if (statusCode == 200) {
                    wchar_t lenBuf[64]{};
                    DWORD lenBufBytes = sizeof(lenBuf);
                    uint64_t contentLen = 0;
                    if (WinHttpQueryHeaders(
                        hRequest,
                        WINHTTP_QUERY_CONTENT_LENGTH,
                        WINHTTP_HEADER_NAME_BY_INDEX,
                        lenBuf,
                        &lenBufBytes,
                        WINHTTP_NO_HEADER_INDEX
                    )) {
                        contentLen = std::wcstoull(lenBuf, nullptr, 10);
                    }
                    constexpr uint64_t kMaxDiskDownloadBytes = 64ull * 1024ull * 1024ull;
                    if (outFilePath && contentLen > kMaxDiskDownloadBytes) {
                        outError = "Update file exceeds maximum allowed size.";
                    }
                    else {
                        if (trackDownloadProgress) {
                            std::lock_guard<std::mutex> lock(g_updateMutex);
                            g_updateInfo.bytesDownloaded = 0;
                            g_updateInfo.totalBytes = contentLen;
                            g_updateInfoVersion.fetch_add(1, std::memory_order_release);
                        }

                        HANDLE hFile = INVALID_HANDLE_VALUE;
                        if (outFilePath) {
                            hFile = CreateFileW(
                                outFilePath->c_str(),
                                GENERIC_WRITE,
                                0,
                                nullptr,
                                CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL,
                                nullptr
                            );
                        }

                        if (!outFilePath || hFile != INVALID_HANDLE_VALUE) {
                            bool readOk = true;
                            uint64_t totalRead = 0;
                            std::vector<char> chunk(16384);

                            while (!g_shuttingDown.load(std::memory_order_acquire)) {
                                DWORD avail = 0;
                                if (!WinHttpQueryDataAvailable(hRequest, &avail)) {
                                    readOk = false;
                                    break;
                                }
                                if (avail == 0) break;

                                DWORD toRead = (avail > chunk.size()) ? static_cast<DWORD>(chunk.size()) : avail;
                                DWORD didRead = 0;
                                if (!WinHttpReadData(hRequest, chunk.data(), toRead, &didRead)) {
                                    readOk = false;
                                    break;
                                }
                                if (didRead == 0) break;

                                totalRead += didRead;
                                if (outBody) {
                                    if (totalRead > 2u * 1024u * 1024u) {
                                        readOk = false;
                                        outError = "Release response too large.";
                                        break;
                                    }
                                    outBody->append(chunk.data(), didRead);
                                }
                                if (hFile != INVALID_HANDLE_VALUE) {
                                    if (totalRead > kMaxDiskDownloadBytes) {
                                        readOk = false;
                                        outError = "Update download exceeded maximum allowed size.";
                                        break;
                                    }
                                    DWORD written = 0;
                                    if (!WriteFile(hFile, chunk.data(), didRead, &written, nullptr) || written != didRead) {
                                        readOk = false;
                                        outError = "Failed writing temporary update file.";
                                        break;
                                    }
                                }
                                if (trackDownloadProgress) {
                                    std::lock_guard<std::mutex> lock(g_updateMutex);
                                    g_updateInfo.bytesDownloaded = totalRead;
                                    g_updateInfoVersion.fetch_add(1, std::memory_order_release);
                                }
                            }

                            if (hFile != INVALID_HANDLE_VALUE) {
                                if (readOk) FlushFileBuffers(hFile);
                                CloseHandle(hFile);
                            }
                            if (g_shuttingDown.load(std::memory_order_acquire)) {
                                outError = "Download cancelled on shutdown.";
                            }
                            else if (readOk && totalRead > 0 && (contentLen == 0 || totalRead == contentLen)) {
                                ok = true;
                            }
                            else if (outError.empty()) {
                                outError = (contentLen > 0 && totalRead != contentLen)
                                    ? "Download truncated before completion."
                                    : "Download interrupted or empty response.";
                            }
                        }
                        else {
                            outError = "Could not create temporary update file.";
                        }
                    }
                }
                else {
                    char msg[64]{};
                    std::snprintf(msg, sizeof(msg), "Server returned HTTP %lu.", statusCode);
                    outError = msg;
                }
            }
            else {
                outError = "Unable to reach update server.";
            }
            WinHttpCloseHandle(hRequest);
        }
        else {
            outError = "Failed to create HTTP request.";
        }
        WinHttpCloseHandle(hConnect);
    }
    else {
        outError = "Failed to connect to update server.";
    }

    WinHttpCloseHandle(hSession);
    return ok;
}

static void CleanupStaleUpdateFilesOnLaunch() {
    if (g_modulePathW.empty()) return;

    DeleteFileW((g_modulePathW + L".tmp").c_str());
    DeleteFileW((g_modulePathW + L".old_tmp").c_str());

    bool keepBackups = true;
    {
        std::lock_guard<std::mutex> lock(g_cfgMutex);
        keepBackups = g_cfg.keepOldBackups;
    }
    if (keepBackups) return;

    const std::wstring dir = GetParentDirW(g_modulePathW);
    const std::wstring prefixW = Utf8ToWide(kBackupPrefix);
    const std::wstring patterns[2] = {
        dir + prefixW + L"_v*.asi.old",
        dir + prefixW + L"_v*.ini.old"
    };
    for (const auto& pat : patterns) {
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW(pat.c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                    DeleteFileW((dir + fd.cFileName).c_str());
                }
            } while (FindNextFileW(hFind, &fd));
            FindClose(hFind);
        }
    }
}

static DWORD WINAPI UpdateCheckThread(LPVOID param) {
    const bool isManual = (param != nullptr);

    if (g_updateInstalledInSession.load(std::memory_order_acquire)) {
        {
            std::lock_guard<std::mutex> lock(g_updateMutex);
            g_updateInfo.state = UpdateState::Installed;
            g_updateInfo.statusMessage = "Update already installed (v" + g_updateInfo.latestVersion + "). Restart Tekken 8 to apply.";
            g_updateInfoVersion.fetch_add(1, std::memory_order_release);
        }
        g_updateWorkerRunning.store(false, std::memory_order_release);
        return 0;
    }

    std::string targetUrl = kDefaultUpdateApiUrl;
    if constexpr (kIsTestBuild) {
        std::lock_guard<std::mutex> lock(g_cfgMutex);
        if (!g_cfg.customUpdateUrl.empty()) {
            targetUrl = g_cfg.customUpdateUrl;
        }
    }

    std::string body;
    std::string err;
    if (!WinHttpRequestToMemoryOrFile(targetUrl, &body, nullptr, false, err)) {
        SetUpdateErrorState(isManual, err);
        return 0;
    }

    std::string tagName;
    if (!ExtractJsonObjectFieldString(body, 0, body.size(), "tag_name", tagName) || tagName.empty()) {
        SetUpdateErrorState(isManual, "Invalid release metadata (missing tag_name).");
        return 0;
    }

    std::string changelog;
    ExtractJsonObjectFieldString(body, 0, body.size(), "body", changelog);
    if (changelog.empty()) changelog = "No changelog provided for this release.";

    std::string htmlUrl;
    if (!ExtractJsonObjectFieldString(body, 0, body.size(), "html_url", htmlUrl) ||
        !IsHttpOrHttpsUrl(htmlUrl, kIsTestBuild)) {
        htmlUrl = kDefaultReleasePageUrl;
    }

    const std::string assetUrl = ExtractReleaseAssetDownloadUrl(body);
    const std::string cleanRemote = NormalizeVersionTag(tagName);

    if (IsRemoteVersionNewer(cleanRemote, kModVersion)) {
        {
            std::lock_guard<std::mutex> lock(g_updateMutex);
            g_updateInfo.state = UpdateState::Available;
            g_updateInfo.latestVersion = cleanRemote;
            g_updateInfo.changelog = changelog;
            g_updateInfo.downloadUrl = assetUrl;
            g_updateInfo.releasePageUrl = htmlUrl;
            g_updateInfo.statusMessage = "Update available: v" + cleanRemote;
            g_updateInfo.bytesDownloaded = 0;
            g_updateInfo.totalBytes = 0;
            g_updateInfoVersion.fetch_add(1, std::memory_order_release);
        }
        g_updatePopupOpen.store(true, std::memory_order_release);
    }
    else {
        std::lock_guard<std::mutex> lock(g_updateMutex);
        g_updateInfo.state = UpdateState::UpToDate;
        g_updateInfo.latestVersion = cleanRemote;
        g_updateInfo.statusMessage = "Up to date (v" + std::string(kModVersion) + ")";
        g_updateInfoVersion.fetch_add(1, std::memory_order_release);
    }

    g_updateWorkerRunning.store(false, std::memory_order_release);
    return 0;
}

static bool VerifyDownloadedBinaryHeader(const std::wstring& tmpPath, std::string& outError) {
    HANDLE h = CreateFileW(tmpPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        outError = "Could not open downloaded file for verification.";
        return false;
    }

    LARGE_INTEGER fileSize{};
    const bool gotSize = GetFileSizeEx(h, &fileSize) != 0;
    unsigned char buf[4096]{};
    DWORD bytesRead = 0;
    const bool readOk = ReadFile(h, buf, sizeof(buf), &bytesRead, nullptr) != 0;
    CloseHandle(h);

    const LONGLONG minBytes = kIsTestBuild ? 2 : 4096;
    if (!gotSize || fileSize.QuadPart < minBytes || !readOk || bytesRead < 2 || buf[0] != 'M' || buf[1] != 'Z') {
        outError = "Downloaded file failed PE (MZ) verification.";
        return false;
    }

    if constexpr (!kIsTestBuild) {
        if (bytesRead < sizeof(IMAGE_DOS_HEADER)) {
            outError = "Downloaded file has truncated DOS header.";
            return false;
        }
        IMAGE_DOS_HEADER dos{};
        std::memcpy(&dos, buf, sizeof(dos));
        if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 ||
            static_cast<size_t>(dos.e_lfanew) + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) > bytesRead) {
            outError = "Downloaded file failed PE header layout verification.";
            return false;
        }
        DWORD ntSig = 0;
        IMAGE_FILE_HEADER fileHdr{};
        std::memcpy(&ntSig, buf + dos.e_lfanew, sizeof(ntSig));
        std::memcpy(&fileHdr, buf + dos.e_lfanew + sizeof(DWORD), sizeof(fileHdr));
        if (ntSig != IMAGE_NT_SIGNATURE ||
            fileHdr.Machine != IMAGE_FILE_MACHINE_AMD64 ||
            (fileHdr.Characteristics & IMAGE_FILE_DLL) == 0) {
            outError = "Downloaded file is not a valid x64 DLL/ASI binary.";
            return false;
        }
    }

    return true;
}

static DWORD WINAPI UpdateDownloadThread(LPVOID) {
    if (g_updateInstalledInSession.load(std::memory_order_acquire)) {
        g_updateWorkerRunning.store(false, std::memory_order_release);
        return 0;
    }

    std::string dlUrl;
    std::string targetVer;
    {
        std::lock_guard<std::mutex> lock(g_updateMutex);
        dlUrl = g_updateInfo.downloadUrl;
        targetVer = g_updateInfo.latestVersion;
        g_updateInfo.state = UpdateState::Downloading;
        g_updateInfo.statusMessage = "Downloading v" + targetVer + "...";
        g_updateInfo.bytesDownloaded = 0;
        g_updateInfo.totalBytes = 0;
        g_updateInfoVersion.fetch_add(1, std::memory_order_release);
    }

    if (dlUrl.empty() || g_modulePathW.empty()) {
        SetUpdateErrorState(true, "Release asset download URL not found.");
        return 0;
    }

    const std::wstring tmpPath = g_modulePathW + L".tmp";
    std::string err;
    if (!WinHttpRequestToMemoryOrFile(dlUrl, nullptr, &tmpPath, true, err)) {
        DeleteFileW(tmpPath.c_str());
        SetUpdateErrorState(true, err);
        return 0;
    }

    if (!VerifyDownloadedBinaryHeader(tmpPath, err)) {
        DeleteFileW(tmpPath.c_str());
        SetUpdateErrorState(true, err);
        return 0;
    }

    bool keepBackups = true;
    {
        std::lock_guard<std::mutex> lock(g_cfgMutex);
        keepBackups = g_cfg.keepOldBackups;
    }

    FlushPendingConfigSync();

    const std::wstring dir = GetParentDirW(g_modulePathW);
    const std::string verTag = NormalizeVersionTag(kModVersion);
    const std::string backupAsiUtf8 = std::string(kBackupPrefix) + "_v" + verTag + ".asi.old";
    const std::string backupIniUtf8 = std::string(kBackupPrefix) + "_v" + verTag + ".ini.old";

    const std::wstring backupAsiPath = keepBackups
        ? (dir + Utf8ToWide(backupAsiUtf8))
        : (g_modulePathW + L".old_tmp");

    if (!MoveFileExW(g_modulePathW.c_str(), backupAsiPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmpPath.c_str());
        SetUpdateErrorState(true, "Failed to rename active .asi (check folder permissions).");
        return 0;
    }

    if (!MoveFileExW(tmpPath.c_str(), g_modulePathW.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        MoveFileExW(backupAsiPath.c_str(), g_modulePathW.c_str(), MOVEFILE_REPLACE_EXISTING);
        DeleteFileW(tmpPath.c_str());
        SetUpdateErrorState(true, "Failed to install downloaded .asi; original restored.");
        return 0;
    }

    bool iniBackedUp = false;
    if (keepBackups && !g_iniPathW.empty()) {
        const std::wstring backupIniPath = dir + Utf8ToWide(backupIniUtf8);
        std::lock_guard<std::mutex> diskLock(g_diskWriteMutex);
        iniBackedUp = (CopyFileW(g_iniPathW.c_str(), backupIniPath.c_str(), FALSE) != 0);
    }

    g_updateInstalledInSession.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(g_updateMutex);
        g_updateInfo.state = UpdateState::Installed;
        g_updateInfo.statusMessage = "Update installed (v" + targetVer + "). Restart Tekken 8 to apply.";
        g_updateInfo.backupAsiName = keepBackups ? backupAsiUtf8 : "";
        g_updateInfo.backupIniName = (keepBackups && iniBackedUp) ? backupIniUtf8 : "";
        g_updateInfoVersion.fetch_add(1, std::memory_order_release);
    }

    g_updateWorkerRunning.store(false, std::memory_order_release);
    return 0;
}

static void StartUpdateCheckAsync(bool isManual) {
    if (g_shuttingDown.load(std::memory_order_acquire)) return;
    if (g_updateWorkerRunning.exchange(true, std::memory_order_acq_rel)) return;
    {
        std::lock_guard<std::mutex> lock(g_updateMutex);
        g_updateInfo.state = UpdateState::Checking;
        g_updateInfo.statusMessage = "Checking for updates...";
        g_updateInfoVersion.fetch_add(1, std::memory_order_release);
    }
    HANDLE h = CreateThread(nullptr, 0, UpdateCheckThread, isManual ? reinterpret_cast<LPVOID>(1) : nullptr, 0, nullptr);
    if (h) CloseHandle(h);
    else SetUpdateErrorState(isManual, "Failed to start update check thread.");
}

static void StartUpdateDownloadAsync() {
    if (g_shuttingDown.load(std::memory_order_acquire)) return;
    if (g_updateInstalledInSession.load(std::memory_order_acquire)) return;
    if (g_updateWorkerRunning.exchange(true, std::memory_order_acq_rel)) return;
    HANDLE h = CreateThread(nullptr, 0, UpdateDownloadThread, nullptr, 0, nullptr);
    if (h) CloseHandle(h);
    else SetUpdateErrorState(true, "Failed to start update download thread.");
}

// ------------------------- Patch-Resistant UE5 Runtime Resolver -------------------------

template <typename T>
struct GObjectsPtrTraits { using PtrType = decltype(std::declval<T&>().operator->()); };

template <typename T>
struct GObjectsPtrTraits<T*> { using PtrType = T*; };

using GObjectsPtr = typename GObjectsPtrTraits<decltype(SDK::UObject::GObjects)>::PtrType;

struct FChunkedArrayHeader {
    uintptr_t Objects;
    uintptr_t PreAllocated;
    int32_t MaxElements;
    int32_t NumElements;
    int32_t MaxChunks;
    int32_t NumChunks;
};

struct FNamePoolHeader {
    uint64_t Lock;
    uint32_t CurrentBlock;
    uint32_t CurrentByteCursor;
    uint8_t* Blocks[1];
};

static GObjectsPtr g_gobjects = nullptr;
static FNamePoolHeader* g_namePool = nullptr;

// Core Engine / UMG runtime references
static SDK::UClass* g_widgetClass = nullptr;
static SDK::UClass* g_imageClass = nullptr;
static SDK::UClass* g_matInstDynamicClass = nullptr;
static SDK::UClass* g_canvasSlotClass = nullptr;
static SDK::UClass* g_textBlockClass = nullptr;
static SDK::UClass* g_widgetAnimClass = nullptr;
static SDK::UFunction* g_textBlockGetTextFunc = nullptr;
static SDK::UObject* g_widgetLayoutLibCDO = nullptr;
static SDK::UObject* g_kismetStringLibCDO = nullptr;
static SDK::UObject* g_kismetTextLibCDO = nullptr;

static SDK::UFunction* g_getVisibilityFunc = nullptr;
static SDK::UFunction* g_setVisibilityFunc = nullptr;
static SDK::UFunction* g_setBrushFromTextureFunc = nullptr;
static SDK::UFunction* g_setBrushResourceObjectFunc = nullptr;
static SDK::UFunction* g_setBrushFunc = nullptr;
static SDK::UFunction* g_setBrushFromSoftTextureFunc = nullptr;
static SDK::UFunction* g_setTexParamFunc = nullptr;
static SDK::UFunction* g_setRenderOpacityFunc = nullptr;
static SDK::UFunction* g_stopAnimationFunc = nullptr;
static SDK::UFunction* g_playAnimationFunc = nullptr;
static SDK::UFunction* g_isAnimPlayingFunc = nullptr;
static SDK::UFunction* g_slotAsCanvasSlotFunc = nullptr;
static SDK::UFunction* g_canvasSlotSetPosFunc = nullptr;
static SDK::UFunction* g_k2GetTexParamFunc = nullptr;
static SDK::UFunction* g_setVecParamFunc = nullptr;
static SDK::UFunction* g_k2GetVecParamFunc = nullptr;
static SDK::UFunction* g_convStringToNameFunc = nullptr;
static SDK::UFunction* g_convTextToStringFunc = nullptr;

// Polaris auto-character-name resolution libraries
static SDK::UObject* g_polarisTextLibCDO = nullptr;
static SDK::UObject* g_polarisUmgLibCDO = nullptr;
static SDK::UObject* g_profileLibCDO = nullptr;
static SDK::UObject* g_hudViewerCDO = nullptr;

static SDK::UFunction* g_isLocalizeReadyFunc = nullptr;
static SDK::UFunction* g_getLocalizeTextFunc = nullptr;
static SDK::UFunction* g_getCharShortNameTextIdFunc = nullptr;
static SDK::UFunction* g_getCharStringIdFunc = nullptr;
static SDK::UFunction* g_getFighterNameFunc = nullptr;

// Polaris screen classes
static SDK::UClass* g_makuaiClass = nullptr;
static SDK::UClass* g_resultNewClass = nullptr;
static SDK::UClass* g_battleResultRankClass = nullptr;
static SDK::UClass* g_battleResultClass = nullptr;
static SDK::UClass* g_appearStageClass = nullptr;
static SDK::UClass* g_dialogClass = nullptr;
static SDK::UClass* g_mainMenuClass = nullptr;
static SDK::UClass* g_playerMatchRoomClass = nullptr;
static SDK::UClass* g_playerMatchListClass = nullptr;
static SDK::UClass* g_sessionListClass = nullptr;
static SDK::UClass* g_charSelectClass = nullptr;
static SDK::UFunction* g_dialogIsPlayAnimInFunc = nullptr;
static SDK::UFunction* g_dialogInvokeDecideFunc = nullptr;
static SDK::UFunction* g_resultNewSetPlayerNameFunc = nullptr;
static SDK::UFunction* g_resultNewSetIsGhostFunc = nullptr;

// Wwise & Polaris audio classes/functions (GoD 1-8 rank promotion & gauge muting)
static SDK::UClass* g_akAudioEventClass = nullptr;
static SDK::UFunction* g_akLoadDataFunc = nullptr;
static SDK::UFunction* g_akUnloadDataFunc = nullptr;
static SDK::UFunction* g_akPostEventFunc = nullptr;
static SDK::UFunction* g_akPostEventAtLocFunc = nullptr;
static SDK::UFunction* g_akPostEventByNameFunc = nullptr;
static SDK::UFunction* g_akPostEventAtLocByNameFunc = nullptr;
static SDK::UFunction* g_akObjPostAkEventFunc = nullptr;
static SDK::UFunction* g_akObjPostAkEventAsyncFunc = nullptr;
static SDK::UFunction* g_akPostEventAsyncFunc = nullptr;
static SDK::UFunction* g_akPostEventAtLocAsyncFunc = nullptr;
static SDK::UFunction* g_polarisKeyOnFromActorFunc = nullptr;
static SDK::UFunction* g_polarisKeyOnFromAkCompFunc = nullptr;

static std::atomic<uint32_t> g_setZoneChainVisNameIdx{ 0 };
static std::atomic<uint32_t> g_setOnlineIdNameIdx{ 0 };
static std::atomic<uint32_t> g_changeOnlineIdNameIdx{ 0 };
static std::atomic<uint32_t> g_constructNameIdx{ 0 };
static std::atomic<uint32_t> g_destructNameIdx{ 0 };
static std::atomic<uint32_t> g_setFighterNameTex2NameIdx{ 0 };
static std::atomic<uint32_t> g_makuaiOnSetPlayerInfoNameIdx{ 0 };
static std::atomic<uint32_t> g_makuaiSetPlayerNameIdx{ 0 };
static std::atomic<uint32_t> g_setPlatformIconNameIdx{ 0 };
static std::atomic<uint32_t> g_updateButtonNameIdx{ 0 };
static std::atomic<uint32_t> g_playAnimInNameIdx{ 0 };
static std::atomic<uint32_t> g_setDescNameIdx{ 0 };
static std::atomic<uint32_t> g_setRankNameIdx{ 0 };
static std::atomic<uint32_t> g_setRankNoticeNameIdx{ 0 };
static std::atomic<uint32_t> g_resultNewSetMenuSideNameIdx{ 0 };
static std::atomic<uint32_t> g_resultNewSetFighterIconNameIdx{ 0 };
static std::atomic<uint32_t> g_resultNewSetIsGhostNameIdx{ 0 };
static std::atomic<uint32_t> g_mainMenuInitPlayerInfoNameIdx{ 0 };
static std::atomic<uint32_t> g_pmAddPlayerNameIdx{ 0 };
static std::atomic<uint32_t> g_pmMoveGroupNameIdx{ 0 };
static std::atomic<uint32_t> g_pmSetBattleGroupNameIdx{ 0 };
static std::atomic<uint32_t> g_pmListShowNameIdx{ 0 };
static std::atomic<uint32_t> g_sessionListSetDatasNameIdx{ 0 };
static std::atomic<uint32_t> g_onListItemObjectSetNameIdx{ 0 };
static std::atomic<uint32_t> g_charSelectSetCurrentRankNameIdx{ 0 };
static bool g_nameIdsInitialized = false;

enum WidgetNameTag : uint8_t {
    WT_None = 0,
    WT_WinsL, WT_WinsR,
    WT_PowerL, WT_PowerR,
    WT_RnkL, WT_RnkR,
    WT_ShogoL, WT_ShogoR,
    WT_GhostL, WT_GhostR,
    WT_Name1L, WT_Name2L, WT_Name1R, WT_Name2R,
    WT_NamePlate2L, WT_NamePlate2R,
    WT_OnlineIdTextL, WT_OnlineIdTextR,
    WT_PlatformIconL, WT_PlatformIconR,
    WT_CharIconL, WT_CharIconR,
    WT_ResultBonusMenuRP,
    WT_RnkNoticeL, WT_RnkNoticeR,
    WT_RnkBadgeL, WT_RnkBadgeR
};

struct NameIdSlot {
    uint32_t compIdx = 0;
    uint8_t tag = WT_None;
};

static NameIdSlot g_widgetNameTable[128]{};

static bool g_mainTexFNameCached = false;
static SDK::FName g_mainTexFName{};
static bool g_rimColorFNameCached = false;
static SDK::FName g_rimColorFName{};

static bool g_gobjectsMatchedStatic = false;
static std::atomic<bool> g_resolverReady{ false };
static std::atomic<bool> g_resolverDone{ false };
static std::mutex g_resolverStatusMutex;
static char g_resolverStatus[256] = "Initializing...";

static void SetResolverStatus(const char* text) {
    std::lock_guard<std::mutex> lock(g_resolverStatusMutex);
    std::snprintf(g_resolverStatus, sizeof(g_resolverStatus), "%s", text ? text : "");
}

static std::string GetResolverStatusCopy() {
    std::lock_guard<std::mutex> lock(g_resolverStatusMutex);
    return std::string(g_resolverStatus);
}

using ProcessEventFn = void(__fastcall*)(SDK::UObject*, SDK::UFunction*, void*);
static ProcessEventFn oProcessEvent = nullptr;

static inline void CallEngineFunc(SDK::UObject* obj, SDK::UFunction* fn, void* params) {
    if (!obj || !fn || !oProcessEvent) return;
    oProcessEvent(obj, fn, params);
}

// Used ONLY during one-time startup discovery / bus validation (never in hot ProcessEvent / sweep loops)
static bool IsReadableMemory(const void* ptr, size_t size) {
    if (!ptr || size == 0) return false;
    const uintptr_t start = reinterpret_cast<uintptr_t>(ptr);
    if (start < 0x10000 || start > UINTPTR_MAX - size) return false;
    const uintptr_t end = start + size;

    const DWORD readableMask = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
        PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

    uintptr_t cur = start;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<const void*>(cur), &mbi, sizeof(mbi)) == 0) return false;
        if (mbi.State != MEM_COMMIT) return false;
        if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
        if ((mbi.Protect & readableMask) == 0) return false;

        const uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (regionEnd <= cur) return false;
        cur = regionEnd;
    }
    return true;
}

static inline bool IsLikelyValidPtr(const void* ptr) {
    const uintptr_t p = reinterpret_cast<uintptr_t>(ptr);
    return p >= 0x10000 && p < 0x00007FFFFFFFFFFFULL;
}

static constexpr uint32_t kDestroyedObjFlags = 0x00008000u | 0x00010000u; // RF_BeginDestroyed | RF_FinishDestroyed

static inline bool IsLikelyValidUObjectPtr(const void* ptr) {
    const uintptr_t p = reinterpret_cast<uintptr_t>(ptr);
    return p >= 0x10000 && p < 0x00007FFFFFFFFFFFULL && (p & 0x7u) == 0;
}

// Pure-POD SEH read helpers (no C++ objects with destructors -> MSVC C2712 safe)
static bool SafeReadUObjectMetaSEH(const SDK::UObject* obj, int32_t* outIndex, uint32_t* outFlags, const SDK::UClass** outClass) {
    __try {
        *outIndex = obj->Index;
        *outFlags = static_cast<uint32_t>(obj->Flags);
        *outClass = obj->Class;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool SafeReadPtrSEH(const void* addr, void** outPtr) {
    __try {
        *outPtr = *reinterpret_cast<void* const*>(addr);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        *outPtr = nullptr;
        return false;
    }
}

static bool SafeReadInt32SEH(const void* addr, int32_t* outVal) {
    __try {
        *outVal = *reinterpret_cast<const int32_t*>(addr);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        *outVal = 0;
        return false;
    }
}

static inline bool IsLiveUObjectFast(const SDK::UObject* obj) {
    if (!IsLikelyValidUObjectPtr(obj) || !g_gobjects) return false;
    int32_t idx = -1;
    uint32_t flags = 0;
    const SDK::UClass* cls = nullptr;
    if (!SafeReadUObjectMetaSEH(obj, &idx, &flags, &cls)) return false;
    if (idx < 0 || idx >= g_gobjects->Num()) return false;
    if (g_gobjects->GetByIndex(idx) != obj) return false;
    if ((flags & kDestroyedObjFlags) != 0) return false;
    return IsLikelyValidUObjectPtr(cls);
}

static bool IsValidGObjectsCandidate(uintptr_t addr, bool headerAlreadyVerified = false) {
    if (!headerAlreadyVerified && !IsReadableMemory(reinterpret_cast<void*>(addr), sizeof(FChunkedArrayHeader))) return false;
    const auto* hdr = reinterpret_cast<const FChunkedArrayHeader*>(addr);

    if (hdr->MaxElements < 0x10000 || hdr->MaxElements > 0x2000000) return false;
    if ((hdr->MaxElements % 0x10000) != 0) return false;
    if (hdr->NumElements < 5000 || hdr->NumElements > hdr->MaxElements) return false;
    if (hdr->MaxChunks != (hdr->MaxElements / 0x10000)) return false;
    if (hdr->NumChunks <= 0 || hdr->NumChunks > hdr->MaxChunks) return false;
    if (hdr->NumChunks != ((hdr->NumElements + 0xFFFF) / 0x10000)) return false;

    const size_t ptrTableBytes = static_cast<size_t>(hdr->MaxChunks) * sizeof(uintptr_t);
    if (!IsReadableMemory(reinterpret_cast<void*>(hdr->Objects), ptrTableBytes)) return false;

    const auto* chunks = reinterpret_cast<const uintptr_t*>(hdr->Objects);
    if (!IsReadableMemory(reinterpret_cast<void*>(chunks[0]), 64)) return false;
    if (!IsReadableMemory(reinterpret_cast<void*>(chunks[hdr->NumChunks - 1]), 64)) return false;
    if (hdr->NumChunks < hdr->MaxChunks && chunks[hdr->NumChunks] != 0) return false;

    auto* candidate = reinterpret_cast<GObjectsPtr>(addr);
    SDK::UObject* o0 = candidate->GetByIndex(0);
    if (!IsReadableMemory(o0, sizeof(SDK::UObject))) return false;
    if (!IsReadableMemory(o0->Class, sizeof(SDK::UObject))) return false;
    return true;
}

static bool IsValidFNamePoolCandidate(uintptr_t addr, bool headerAlreadyVerified = false) {
    if (!headerAlreadyVerified && !IsReadableMemory(reinterpret_cast<void*>(addr), 0x18)) return false;
    const auto* hdr = reinterpret_cast<const FNamePoolHeader*>(addr);

    if (hdr->CurrentBlock >= 8192) return false;
    if (hdr->CurrentByteCursor == 0 || hdr->CurrentByteCursor > 0x20000) return false;

    const uint8_t* block0 = hdr->Blocks[0];
    if (!IsLikelyValidPtr(block0) || !IsReadableMemory(block0, 32)) return false;

    const uint16_t h0 = *reinterpret_cast<const uint16_t*>(block0);
    if ((h0 & 1) != 0 || (h0 >> 6) != 4) return false;
    if (std::memcmp(block0 + 2, "None", 4) != 0) return false;

    const uint16_t h1 = *reinterpret_cast<const uint16_t*>(block0 + 6);
    if ((h1 & 1) != 0 || (h1 >> 6) != 12) return false;
    if (std::memcmp(block0 + 8, "ByteProperty", 12) != 0) return false;

    if (hdr->CurrentBlock > 0) {
        const size_t blocksEndOffset = offsetof(FNamePoolHeader, Blocks) +
            (static_cast<size_t>(hdr->CurrentBlock) + 1) * sizeof(uint8_t*);
        if (!IsReadableMemory(reinterpret_cast<void*>(addr), blocksEndOffset)) return false;
        if (!IsReadableMemory(hdr->Blocks[hdr->CurrentBlock], 16)) return false;
    }
    return true;
}

template <typename Predicate>
static uintptr_t ScanWritableSections(size_t minSectionSize, size_t headerSize, Predicate&& pred) {
    const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    if (!base) return 0;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;

    const DWORD readableMask = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
        PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if ((sec->Characteristics & IMAGE_SCN_MEM_WRITE) == 0) continue;
        const size_t size = sec->Misc.VirtualSize ? sec->Misc.VirtualSize : sec->SizeOfRawData;
        if (size < minSectionSize || size < headerSize) continue;

        const uintptr_t secStart = base + sec->VirtualAddress;
        const uintptr_t secEnd = secStart + size;

        // Query memory protection once per VirtualQuery region instead of per 8-byte step
        uintptr_t regionCur = secStart;
        while (regionCur < secEnd) {
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQuery(reinterpret_cast<const void*>(regionCur), &mbi, sizeof(mbi)) == 0) break;
            const uintptr_t regionEnd = (std::min)(
                secEnd,
                reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize
                );
            if (regionEnd <= regionCur) break;

            const bool readable = (mbi.State == MEM_COMMIT) &&
                ((mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0) &&
                ((mbi.Protect & readableMask) != 0);

            if (readable && (regionEnd - regionCur) >= headerSize) {
                const uintptr_t scanStart = (regionCur + 7u) & ~static_cast<uintptr_t>(7u);
                const uintptr_t scanEnd = regionEnd - headerSize;
                for (uintptr_t cur = scanStart; cur <= scanEnd; cur += 8) {
                    if (pred(cur)) return cur;
                }
            }
            regionCur = regionEnd;
        }
    }
    return 0;
}

static GObjectsPtr FindGObjects() {
    const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    const uintptr_t staticAddr = base + static_cast<uintptr_t>(SDK::Offsets::GObjects);
    if (IsValidGObjectsCandidate(staticAddr)) {
        g_gobjectsMatchedStatic = true;
        return reinterpret_cast<GObjectsPtr>(staticAddr);
    }

    g_gobjectsMatchedStatic = false;
    const uintptr_t found = ScanWritableSections(
        sizeof(FChunkedArrayHeader),
        sizeof(FChunkedArrayHeader),
        [](uintptr_t cur) { return IsValidGObjectsCandidate(cur, true); }
    );
    return reinterpret_cast<GObjectsPtr>(found);
}

static FNamePoolHeader* FindFNamePool() {
    const uintptr_t found = ScanWritableSections(
        0x100,
        0x18,
        [](uintptr_t cur) { return IsValidFNamePoolCandidate(cur, true); }
    );
    return reinterpret_cast<FNamePoolHeader*>(found);
}

static inline uint32_t GetFNameCompIdx(const SDK::FName& name) {
    uint32_t compIdx = 0;
    std::memcpy(&compIdx, &name, sizeof(uint32_t));
    return compIdx;
}

struct FNameEntryView {
    const uint8_t* data = nullptr;
    uint16_t len = 0;
    bool isWide = false;
};

static inline bool ReadFNameEntry(const SDK::FName& name, FNameEntryView* out) {
    if (!g_namePool || !out) return false;

    const uint32_t compIdx = GetFNameCompIdx(name);
    const uint32_t blockIdx = compIdx >> 16;
    const uint32_t byteOffset = (compIdx & 0xFFFFu) * 2u;
    const uint32_t curBlock = g_namePool->CurrentBlock;
    if (blockIdx >= 8192 || blockIdx > curBlock) return false;

    const uint32_t maxBlockBytes = (blockIdx == curBlock) ? g_namePool->CurrentByteCursor : 0x20000u;
    if (byteOffset + 2u > maxBlockBytes) return false;

    const uint8_t* block = g_namePool->Blocks[blockIdx];
    if (!IsLikelyValidPtr(block)) return false;

    const uint8_t* entry = block + byteOffset;
    const uint16_t header = *reinterpret_cast<const uint16_t*>(entry);
    const bool isWide = (header & 1u) != 0;
    const uint16_t len = header >> 6;
    const uint32_t byteLen = static_cast<uint32_t>(len) * (isWide ? 2u : 1u);
    if (byteOffset + 2u + byteLen > maxBlockBytes) return false;

    out->data = entry + 2;
    out->len = len;
    out->isWide = isWide;
    return true;
}

// Zero-allocation FName comparison
static bool FNameEquals(const SDK::FName& name, const char* target, size_t targetLen) {
    FNameEntryView view{};
    if (!ReadFNameEntry(name, &view) || view.len != targetLen) return false;
    if (!view.isWide) return std::memcmp(view.data, target, targetLen) == 0;

    const auto* wideChars = reinterpret_cast<const wchar_t*>(view.data);
    for (size_t i = 0; i < targetLen; ++i) {
        if (wideChars[i] != static_cast<wchar_t>(static_cast<unsigned char>(target[i]))) return false;
    }
    return true;
}

static bool FNameStartsWith(const SDK::FName& name, const char* prefix, size_t prefixLen) {
    FNameEntryView view{};
    if (!ReadFNameEntry(name, &view) || view.len < prefixLen) return false;
    if (!view.isWide) return std::memcmp(view.data, prefix, prefixLen) == 0;

    const auto* wideChars = reinterpret_cast<const wchar_t*>(view.data);
    for (size_t i = 0; i < prefixLen; ++i) {
        if (wideChars[i] != static_cast<wchar_t>(static_cast<unsigned char>(prefix[i]))) return false;
    }
    return true;
}

static std::string ResolveFName(const SDK::FName& name) {
    FNameEntryView view{};
    if (!ReadFNameEntry(name, &view) || view.len == 0 || view.len > 1024) return {};
    if (!view.isWide) return std::string(reinterpret_cast<const char*>(view.data), view.len);
    return WideToUtf8(reinterpret_cast<const wchar_t*>(view.data), static_cast<int>(view.len));
}

static std::string GetObjName(const SDK::UObject* obj) {
    if (!obj) return {};
    if (g_namePool) return ResolveFName(obj->Name);
    if (g_gobjectsMatchedStatic) return obj->GetName();
    return {};
}

template <size_t N>
static bool ObjNameEquals(const SDK::UObject* obj, const char(&literal)[N]) {
    if (!obj) return false;
    if (g_namePool) return FNameEquals(obj->Name, literal, N - 1);
    if (g_gobjectsMatchedStatic) return obj->GetName() == literal;
    return false;
}

template <size_t N>
static bool ObjNameStartsWith(const SDK::UObject* obj, const char(&prefix)[N]) {
    if (!obj) return false;
    if (g_namePool) return FNameStartsWith(obj->Name, prefix, N - 1);
    if (g_gobjectsMatchedStatic) return obj->GetName().rfind(prefix, 0) == 0;
    return false;
}

static bool FNameStartsWithAsciiI(const SDK::FName& name, const char* prefix, size_t prefixLen) {
    FNameEntryView view{};
    if (!ReadFNameEntry(name, &view) || view.len < prefixLen) return false;

    auto lowerAscii = [](unsigned char c) -> unsigned char {
        return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
        };

    if (!view.isWide) {
        for (size_t i = 0; i < prefixLen; ++i) {
            if (lowerAscii(view.data[i]) != lowerAscii(static_cast<unsigned char>(prefix[i]))) return false;
        }
        return true;
    }

    const auto* wideChars = reinterpret_cast<const wchar_t*>(view.data);
    for (size_t i = 0; i < prefixLen; ++i) {
        if (static_cast<uint32_t>(wideChars[i]) > 0x7Fu) return false;
        if (lowerAscii(static_cast<unsigned char>(wideChars[i])) !=
            lowerAscii(static_cast<unsigned char>(prefix[i]))) return false;
    }
    return true;
}

template <size_t N>
static bool ObjNameStartsWithAsciiI(const SDK::UObject* obj, const char(&prefix)[N]) {
    if (!obj) return false;
    if (g_namePool) return FNameStartsWithAsciiI(obj->Name, prefix, N - 1);
    if (g_gobjectsMatchedStatic) {
        return ToLowerAscii(obj->GetName()).rfind(ToLowerAscii(std::string(prefix, N - 1)), 0) == 0;
    }
    return false;
}

static void InsertWidgetNameId(uint32_t compIdx, uint8_t tag) {
    if (compIdx == 0) return;
    uint32_t slot = (compIdx * 2654435761u) & 127u;
    for (uint32_t n = 0; n < 128u; ++n) {
        if (g_widgetNameTable[slot].compIdx == 0 || g_widgetNameTable[slot].compIdx == compIdx) {
            g_widgetNameTable[slot].compIdx = compIdx;
            g_widgetNameTable[slot].tag = tag;
            return;
        }
        slot = (slot + 1u) & 127u;
    }
}

static inline uint8_t LookupWidgetNameTag(uint32_t compIdx) {
    if (compIdx == 0) return WT_None;
    uint32_t slot = (compIdx * 2654435761u) & 127u;
    for (uint32_t n = 0; n < 128u; ++n) {
        if (g_widgetNameTable[slot].compIdx == 0) return WT_None;
        if (g_widgetNameTable[slot].compIdx == compIdx) return g_widgetNameTable[slot].tag;
        slot = (slot + 1u) & 127u;
    }
    return WT_None;
}

static void EnsureCachedNameIds() {
    if (g_nameIdsInitialized) return;
    if (!g_kismetStringLibCDO || !g_convStringToNameFunc || !oProcessEvent) return;

    auto resolveIdx = [](const wchar_t* s) -> uint32_t {
        struct ConvStringToNameParams {
            SDK::FString InString;
            SDK::FName ReturnValue;
            uint8_t ExtraPad[0x20];
        } params{};
        params.InString = SDK::FString(s);
        CallEngineFunc(g_kismetStringLibCDO, g_convStringToNameFunc, &params);
        return GetFNameCompIdx(params.ReturnValue);
        };

    g_setZoneChainVisNameIdx.store(resolveIdx(L"SetZoneChainVisibility"), std::memory_order_relaxed);
    g_setOnlineIdNameIdx.store(resolveIdx(L"SetOnlineId"), std::memory_order_relaxed);
    g_changeOnlineIdNameIdx.store(resolveIdx(L"ChangeOnlineID"), std::memory_order_relaxed);
    g_constructNameIdx.store(resolveIdx(L"Construct"), std::memory_order_relaxed);
    g_destructNameIdx.store(resolveIdx(L"Destruct"), std::memory_order_relaxed);
    g_setFighterNameTex2NameIdx.store(resolveIdx(L"SetFighterNameTexture2"), std::memory_order_relaxed);
    g_makuaiOnSetPlayerInfoNameIdx.store(resolveIdx(L"OnSetPlayerInformation"), std::memory_order_relaxed);
    g_makuaiSetPlayerNameIdx.store(resolveIdx(L"SetPlayerName"), std::memory_order_relaxed);
    g_setPlatformIconNameIdx.store(resolveIdx(L"SetPlatformIcon"), std::memory_order_relaxed);
    g_updateButtonNameIdx.store(resolveIdx(L"UpdateButton"), std::memory_order_relaxed);
    g_playAnimInNameIdx.store(resolveIdx(L"PlayAnimIn"), std::memory_order_relaxed);
    g_setDescNameIdx.store(resolveIdx(L"SetDescription"), std::memory_order_relaxed);
    g_setRankNameIdx.store(resolveIdx(L"SetRank"), std::memory_order_relaxed);
    g_setRankNoticeNameIdx.store(resolveIdx(L"SetRankNotice"), std::memory_order_relaxed);
    g_resultNewSetMenuSideNameIdx.store(resolveIdx(L"OnSetSelectMenuSide"), std::memory_order_relaxed);
    g_resultNewSetFighterIconNameIdx.store(resolveIdx(L"SetFighterIconTexture"), std::memory_order_relaxed);
    g_resultNewSetIsGhostNameIdx.store(resolveIdx(L"SetIsGhost"), std::memory_order_relaxed);
    g_mainMenuInitPlayerInfoNameIdx.store(resolveIdx(L"OnInitPlayerInformation"), std::memory_order_relaxed);
    g_pmAddPlayerNameIdx.store(resolveIdx(L"AddPlayer"), std::memory_order_relaxed);
    g_pmMoveGroupNameIdx.store(resolveIdx(L"MoveGroup"), std::memory_order_relaxed);
    g_pmSetBattleGroupNameIdx.store(resolveIdx(L"SetBattleGroup"), std::memory_order_relaxed);
    g_pmListShowNameIdx.store(resolveIdx(L"Show"), std::memory_order_relaxed);
    g_sessionListSetDatasNameIdx.store(resolveIdx(L"SetSessionListDatas"), std::memory_order_relaxed);
    g_onListItemObjectSetNameIdx.store(resolveIdx(L"OnListItemObjectSet"), std::memory_order_relaxed);
    g_charSelectSetCurrentRankNameIdx.store(resolveIdx(L"OnSetCurrentRank"), std::memory_order_relaxed);

    std::memset(g_widgetNameTable, 0, sizeof(g_widgetNameTable));
    InsertWidgetNameId(resolveIdx(L"WINS_L"), WT_WinsL);
    InsertWidgetNameId(resolveIdx(L"WINS_R"), WT_WinsR);
    InsertWidgetNameId(resolveIdx(L"TekkenPower_Root_L"), WT_PowerL);
    InsertWidgetNameId(resolveIdx(L"TekkenPower_Root_R"), WT_PowerR);
    InsertWidgetNameId(resolveIdx(L"RNK_Root_L"), WT_RnkL);
    InsertWidgetNameId(resolveIdx(L"RNK_Root_R"), WT_RnkR);
    InsertWidgetNameId(resolveIdx(L"WBP_UI_ShogoPanel_L"), WT_ShogoL);
    InsertWidgetNameId(resolveIdx(L"WBP_UI_ShogoPanel_R"), WT_ShogoR);
    InsertWidgetNameId(resolveIdx(L"Ghost_Icon_L"), WT_GhostL);
    InsertWidgetNameId(resolveIdx(L"Gh_Icon_R"), WT_GhostR);
    InsertWidgetNameId(resolveIdx(L"Rep_T_UI_HUD_Character_Name_L"), WT_Name1L);
    InsertWidgetNameId(resolveIdx(L"Rep_T_UI_HUD_Character_Name_L2"), WT_Name2L);
    InsertWidgetNameId(resolveIdx(L"Rep_T_UI_HUD_Character_Name_R"), WT_Name1R);
    InsertWidgetNameId(resolveIdx(L"Rep_T_UI_HUD_Character_Name_R2"), WT_Name2R);
    InsertWidgetNameId(resolveIdx(L"CH_Name_Plate2_L"), WT_NamePlate2L);
    InsertWidgetNameId(resolveIdx(L"CH_Name_Plate2_R"), WT_NamePlate2R);
    InsertWidgetNameId(resolveIdx(L"TB_OnlIneID_L2"), WT_OnlineIdTextL);
    InsertWidgetNameId(resolveIdx(L"TB_OnlIneID_R2"), WT_OnlineIdTextR);
    InsertWidgetNameId(resolveIdx(L"Rep_T_UI_CMN_Platform_Lobby_L"), WT_PlatformIconL);
    InsertWidgetNameId(resolveIdx(L"Rep_T_UI_CMN_Platform_Lobby_R"), WT_PlatformIconR);
    InsertWidgetNameId(resolveIdx(L"Rep_T_UI_HUD_CH_ICON_L"), WT_CharIconL);
    InsertWidgetNameId(resolveIdx(L"Rep_T_UI_HUD_CH_ICON_R"), WT_CharIconR);
    InsertWidgetNameId(resolveIdx(L"WBP_UI_Result_BonusMenu_RP"), WT_ResultBonusMenuRP);
    InsertWidgetNameId(resolveIdx(L"TB_RNK_Notice_L"), WT_RnkNoticeL);
    InsertWidgetNameId(resolveIdx(L"TB_RNK_Notice_R"), WT_RnkNoticeR);
    InsertWidgetNameId(resolveIdx(L"Rep_RNK_M_L"), WT_RnkBadgeL);
    InsertWidgetNameId(resolveIdx(L"Rep_RNK_M_R"), WT_RnkBadgeR);

    g_nameIdsInitialized = true;
}

static inline bool IsCachedFuncName(const SDK::UFunction* fn, const std::atomic<uint32_t>& cachedIdx) {
    if (!fn) return false;
    const uint32_t cached = cachedIdx.load(std::memory_order_relaxed);
    return cached != 0 && GetFNameCompIdx(fn->Name) == cached;
}

static inline bool IsSetZoneChainVisFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_setZoneChainVisNameIdx); }
static inline bool IsConstructFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_constructNameIdx); }
static inline bool IsDestructFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_destructNameIdx); }
static inline bool IsSetFighterNameTex2Func(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_setFighterNameTex2NameIdx); }
static inline bool IsMakuaiOnSetPlayerInfoFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_makuaiOnSetPlayerInfoNameIdx); }
static inline bool IsMakuaiSetPlayerNameFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_makuaiSetPlayerNameIdx); }
static inline bool IsSetPlatformIconFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_setPlatformIconNameIdx); }
static inline bool IsSetRankFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_setRankNameIdx); }
static inline bool IsSetRankNoticeFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_setRankNoticeNameIdx); }
static inline bool IsResultNewSetMenuSideFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_resultNewSetMenuSideNameIdx); }
static inline bool IsResultNewSetFighterIconFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_resultNewSetFighterIconNameIdx); }
static inline bool IsResultNewSetIsGhostFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_resultNewSetIsGhostNameIdx); }
static inline bool IsMainMenuInitPlayerInfoFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_mainMenuInitPlayerInfoNameIdx); }
static inline bool IsPlayerMatchSetBattleGroupFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_pmSetBattleGroupNameIdx); }
static inline bool IsPlayerMatchListShowFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_pmListShowNameIdx); }
static inline bool IsSessionListSetDatasFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_sessionListSetDatasNameIdx); }
static inline bool IsOnListItemObjectSetFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_onListItemObjectSetNameIdx); }
static inline bool IsCharSelectSetCurrentRankFunc(const SDK::UFunction* fn) { return IsCachedFuncName(fn, g_charSelectSetCurrentRankNameIdx); }

static inline bool IsOnlineIdSetterFunc(const SDK::UFunction* fn) {
    if (!fn) return false;
    const uint32_t idx = GetFNameCompIdx(fn->Name);
    const uint32_t id1 = g_setOnlineIdNameIdx.load(std::memory_order_relaxed);
    const uint32_t id2 = g_changeOnlineIdNameIdx.load(std::memory_order_relaxed);
    return (id1 != 0 && idx == id1) || (id2 != 0 && idx == id2);
}

static inline bool IsPlayerMatchSinglePlayerFunc(const SDK::UFunction* fn) {
    if (!fn) return false;
    const uint32_t idx = GetFNameCompIdx(fn->Name);
    const uint32_t idAdd = g_pmAddPlayerNameIdx.load(std::memory_order_relaxed);
    const uint32_t idMove = g_pmMoveGroupNameIdx.load(std::memory_order_relaxed);
    return (idAdd != 0 && idx == idAdd) || (idMove != 0 && idx == idMove);
}

static bool HasMissingRuntimeRefs() {
    return !g_widgetClass || !g_imageClass || !g_matInstDynamicClass || !g_canvasSlotClass ||
        !g_textBlockClass || !g_widgetAnimClass || !g_textBlockGetTextFunc || !g_widgetLayoutLibCDO ||
        !g_kismetStringLibCDO || !g_kismetTextLibCDO || !g_getVisibilityFunc ||
        !g_setVisibilityFunc || !g_setBrushFromTextureFunc || !g_setBrushFromSoftTextureFunc ||
        !g_setBrushResourceObjectFunc || !g_setBrushFunc || !g_setTexParamFunc ||
        !g_setRenderOpacityFunc || !g_stopAnimationFunc ||
        !g_playAnimationFunc || !g_isAnimPlayingFunc || !g_slotAsCanvasSlotFunc ||
        !g_canvasSlotSetPosFunc || !g_k2GetTexParamFunc || !g_setVecParamFunc ||
        !g_k2GetVecParamFunc || !g_convStringToNameFunc ||
        !g_convTextToStringFunc || !g_polarisTextLibCDO || !g_polarisUmgLibCDO ||
        !g_profileLibCDO || !g_hudViewerCDO || !g_isLocalizeReadyFunc ||
        !g_getLocalizeTextFunc || !g_getCharShortNameTextIdFunc || !g_getCharStringIdFunc ||
        !g_getFighterNameFunc || !g_makuaiClass || !g_resultNewClass ||
        !g_battleResultRankClass || !g_battleResultClass || !g_appearStageClass ||
        !g_dialogClass || !g_dialogIsPlayAnimInFunc || !g_dialogInvokeDecideFunc ||
        !g_akAudioEventClass || !g_akLoadDataFunc || !g_akUnloadDataFunc ||
        !g_akPostEventFunc || !g_akPostEventAtLocFunc ||
        !g_akPostEventByNameFunc || !g_akPostEventAtLocByNameFunc ||
        !g_akObjPostAkEventFunc || !g_akObjPostAkEventAsyncFunc ||
        !g_akPostEventAsyncFunc || !g_akPostEventAtLocAsyncFunc ||
        !g_polarisKeyOnFromActorFunc || !g_polarisKeyOnFromAkCompFunc ||
        !g_resultNewSetPlayerNameFunc || !g_resultNewSetIsGhostFunc ||
        !g_mainMenuClass || !g_playerMatchRoomClass ||
        !g_playerMatchListClass || !g_sessionListClass || !g_charSelectClass;
}

static ULONGLONG g_lastRuntimeRefRetryTick = 0;
static int g_runtimeRefRetryCount = 0;
static constexpr int kMaxRuntimeRefRetries = 10;

static void RefreshMissingRuntimeRefs() {
    if (!g_gobjects || !HasMissingRuntimeRefs()) return;

    const int32_t total = g_gobjects->Num();
    for (int32_t i = 0; i < total; ++i) {
        SDK::UObject* obj = g_gobjects->GetByIndex(i);
        if (!IsLikelyValidPtr(obj) || !IsLikelyValidPtr(obj->Class)) continue;

        if (ObjNameEquals(obj->Class, "Class")) {
            if (!g_widgetClass && ObjNameEquals(obj, "Widget")) g_widgetClass = static_cast<SDK::UClass*>(obj);
            else if (!g_imageClass && ObjNameEquals(obj, "Image")) g_imageClass = static_cast<SDK::UClass*>(obj);
            else if (!g_matInstDynamicClass && ObjNameEquals(obj, "MaterialInstanceDynamic")) g_matInstDynamicClass = static_cast<SDK::UClass*>(obj);
            else if (!g_canvasSlotClass && ObjNameEquals(obj, "CanvasPanelSlot")) g_canvasSlotClass = static_cast<SDK::UClass*>(obj);
            else if (!g_textBlockClass && ObjNameEquals(obj, "TextBlock")) g_textBlockClass = static_cast<SDK::UClass*>(obj);
            else if (!g_makuaiClass && ObjNameEquals(obj, "PolarisUMGMakuai")) g_makuaiClass = static_cast<SDK::UClass*>(obj);
            else if (!g_resultNewClass && ObjNameEquals(obj, "PolarisUMGResultNew")) g_resultNewClass = static_cast<SDK::UClass*>(obj);
            else if (!g_battleResultRankClass && ObjNameEquals(obj, "PolarisUMGBattleResultRank")) g_battleResultRankClass = static_cast<SDK::UClass*>(obj);
            else if (!g_battleResultClass && ObjNameEquals(obj, "PolarisUMGBattleResult")) g_battleResultClass = static_cast<SDK::UClass*>(obj);
            else if (!g_appearStageClass && ObjNameEquals(obj, "PolarisUMGAppearStage")) g_appearStageClass = static_cast<SDK::UClass*>(obj);
            else if (!g_dialogClass && ObjNameEquals(obj, "PolarisUMGDialog")) g_dialogClass = static_cast<SDK::UClass*>(obj);
            else if (!g_mainMenuClass && ObjNameEquals(obj, "PolarisUMGMainMenu")) g_mainMenuClass = static_cast<SDK::UClass*>(obj);
            else if (!g_playerMatchRoomClass && ObjNameEquals(obj, "PolarisUMGPlayerMatchSessionRoom")) g_playerMatchRoomClass = static_cast<SDK::UClass*>(obj);
            else if (!g_playerMatchListClass && ObjNameEquals(obj, "PolarisUMGPlayerMatchPlayerList")) g_playerMatchListClass = static_cast<SDK::UClass*>(obj);
            else if (!g_sessionListClass && ObjNameEquals(obj, "PolarisUMGSessionList")) g_sessionListClass = static_cast<SDK::UClass*>(obj);
            else if (!g_charSelectClass && ObjNameEquals(obj, "PolarisUMGCharSelect")) g_charSelectClass = static_cast<SDK::UClass*>(obj);
            else if (!g_akAudioEventClass && ObjNameEquals(obj, "AkAudioEvent")) g_akAudioEventClass = static_cast<SDK::UClass*>(obj);
            else if (!g_widgetAnimClass && ObjNameEquals(obj, "WidgetAnimation")) g_widgetAnimClass = static_cast<SDK::UClass*>(obj);
        }
        else if (IsLikelyValidPtr(obj->Outer) && ObjNameEquals(obj->Class, "Function")) {
            if (!g_getVisibilityFunc && ObjNameEquals(obj, "GetVisibility") && ObjNameEquals(obj->Outer, "Widget")) {
                g_getVisibilityFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_setVisibilityFunc && ObjNameEquals(obj, "SetVisibility") && ObjNameEquals(obj->Outer, "Widget")) {
                g_setVisibilityFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_setBrushFromTextureFunc && ObjNameEquals(obj, "SetBrushFromTexture") && ObjNameEquals(obj->Outer, "Image")) {
                g_setBrushFromTextureFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_setBrushFromSoftTextureFunc && ObjNameEquals(obj, "SetBrushFromSoftTexture") && ObjNameEquals(obj->Outer, "Image")) {
                g_setBrushFromSoftTextureFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_setBrushResourceObjectFunc && ObjNameEquals(obj, "SetBrushResourceObject") && ObjNameEquals(obj->Outer, "Image")) {
                g_setBrushResourceObjectFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_setBrushFunc && ObjNameEquals(obj, "SetBrush") && ObjNameEquals(obj->Outer, "Image")) {
                g_setBrushFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_setTexParamFunc && ObjNameEquals(obj, "SetTextureParameterValue") && ObjNameEquals(obj->Outer, "MaterialInstanceDynamic")) {
                g_setTexParamFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_setRenderOpacityFunc && ObjNameEquals(obj, "SetRenderOpacity") && ObjNameEquals(obj->Outer, "Widget")) {
                g_setRenderOpacityFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_stopAnimationFunc && ObjNameEquals(obj, "StopAnimation") && ObjNameEquals(obj->Outer, "UserWidget")) {
                g_stopAnimationFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_playAnimationFunc && ObjNameEquals(obj, "PlayAnimation") && ObjNameEquals(obj->Outer, "UserWidget")) {
                g_playAnimationFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_isAnimPlayingFunc && ObjNameEquals(obj, "IsAnimationPlaying") && ObjNameEquals(obj->Outer, "UserWidget")) {
                g_isAnimPlayingFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_textBlockGetTextFunc && ObjNameEquals(obj, "GetText") && ObjNameEquals(obj->Outer, "TextBlock")) {
                g_textBlockGetTextFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_slotAsCanvasSlotFunc && ObjNameEquals(obj, "SlotAsCanvasSlot") && ObjNameEquals(obj->Outer, "WidgetLayoutLibrary")) {
                g_slotAsCanvasSlotFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_canvasSlotSetPosFunc && ObjNameEquals(obj, "SetPosition") && ObjNameEquals(obj->Outer, "CanvasPanelSlot")) {
                g_canvasSlotSetPosFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_k2GetTexParamFunc && ObjNameEquals(obj, "K2_GetTextureParameterValue") &&
                (ObjNameEquals(obj->Outer, "MaterialInstanceDynamic") || ObjNameEquals(obj->Outer, "MaterialInstance"))) {
                g_k2GetTexParamFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_setVecParamFunc && ObjNameEquals(obj, "SetVectorParameterValue") && ObjNameEquals(obj->Outer, "MaterialInstanceDynamic")) {
                g_setVecParamFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_k2GetVecParamFunc && ObjNameEquals(obj, "K2_GetVectorParameterValue") &&
                (ObjNameEquals(obj->Outer, "MaterialInstanceDynamic") || ObjNameEquals(obj->Outer, "MaterialInstance"))) {
                g_k2GetVecParamFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_convStringToNameFunc && ObjNameEquals(obj, "Conv_StringToName") && ObjNameEquals(obj->Outer, "KismetStringLibrary")) {
                g_convStringToNameFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_convTextToStringFunc && ObjNameEquals(obj, "Conv_TextToString") && ObjNameEquals(obj->Outer, "KismetTextLibrary")) {
                g_convTextToStringFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_isLocalizeReadyFunc && ObjNameEquals(obj, "IsLocalizeReady") && ObjNameEquals(obj->Outer, "PolarisTextFunctionLibrary")) {
                g_isLocalizeReadyFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_getLocalizeTextFunc && ObjNameEquals(obj, "GetLocalizeText") && ObjNameEquals(obj->Outer, "PolarisUMGFunctionLibrary")) {
                g_getLocalizeTextFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_getCharShortNameTextIdFunc && ObjNameEquals(obj, "GetCharacterShortNameTextId") && ObjNameEquals(obj->Outer, "ProfileBlueprintFunctionLibrary")) {
                g_getCharShortNameTextIdFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_getCharStringIdFunc && ObjNameEquals(obj, "GetCharacterStringIdentifier") && ObjNameEquals(obj->Outer, "ProfileBlueprintFunctionLibrary")) {
                g_getCharStringIdFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_getFighterNameFunc && ObjNameEquals(obj, "GetFighterName") && ObjNameEquals(obj->Outer, "PolarisUMGHudViewer")) {
                g_getFighterNameFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_dialogIsPlayAnimInFunc && ObjNameEquals(obj, "IsPlayAnimIn") && ObjNameEquals(obj->Outer, "PolarisUMGDialog")) {
                g_dialogIsPlayAnimInFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_dialogInvokeDecideFunc && ObjNameEquals(obj, "InvokeDecideCallback") && ObjNameEquals(obj->Outer, "PolarisUMGDialog")) {
                g_dialogInvokeDecideFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_resultNewSetPlayerNameFunc && ObjNameEquals(obj, "SetPlayerName") && ObjNameEquals(obj->Outer, "PolarisUMGResultNew")) {
                g_resultNewSetPlayerNameFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_resultNewSetIsGhostFunc && ObjNameEquals(obj, "SetIsGhost") && ObjNameEquals(obj->Outer, "PolarisUMGResultNew")) {
                g_resultNewSetIsGhostFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_akLoadDataFunc && ObjNameEquals(obj, "LoadData") && ObjNameEquals(obj->Outer, "AkAudioType")) {
                g_akLoadDataFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_akUnloadDataFunc && ObjNameEquals(obj, "UnloadData") && ObjNameEquals(obj->Outer, "AkAudioType")) {
                g_akUnloadDataFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_akPostEventFunc && ObjNameEquals(obj, "PostEvent") && ObjNameEquals(obj->Outer, "AkGameplayStatics")) {
                g_akPostEventFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_akPostEventAtLocFunc && ObjNameEquals(obj, "PostEventAtLocation") && ObjNameEquals(obj->Outer, "AkGameplayStatics")) {
                g_akPostEventAtLocFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_akPostEventByNameFunc && ObjNameEquals(obj, "PostEventByName") && ObjNameEquals(obj->Outer, "AkGameplayStatics")) {
                g_akPostEventByNameFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_akPostEventAtLocByNameFunc && ObjNameEquals(obj, "PostEventAtLocationByName") && ObjNameEquals(obj->Outer, "AkGameplayStatics")) {
                g_akPostEventAtLocByNameFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_akObjPostAkEventFunc && ObjNameEquals(obj, "PostAkEvent") && ObjNameEquals(obj->Outer, "AkGameObject")) {
                g_akObjPostAkEventFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_akObjPostAkEventAsyncFunc && ObjNameEquals(obj, "PostAkEventAsync") && ObjNameEquals(obj->Outer, "AkGameObject")) {
                g_akObjPostAkEventAsyncFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_akPostEventAsyncFunc && ObjNameEquals(obj, "PostEventAsync") && ObjNameEquals(obj->Outer, "PostEventAsync")) {
                g_akPostEventAsyncFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_akPostEventAtLocAsyncFunc && ObjNameEquals(obj, "PostEventAtLocationAsync") && ObjNameEquals(obj->Outer, "PostEventAtLocationAsync")) {
                g_akPostEventAtLocAsyncFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_polarisKeyOnFromActorFunc && ObjNameEquals(obj, "KeyOnSoundFromActor") && ObjNameEquals(obj->Outer, "PolarisSoundBlueprintFunctionLibrary")) {
                g_polarisKeyOnFromActorFunc = static_cast<SDK::UFunction*>(obj);
            }
            else if (!g_polarisKeyOnFromAkCompFunc && ObjNameEquals(obj, "KeyOnSoundFromAkComponent") && ObjNameEquals(obj->Outer, "PolarisSoundBlueprintFunctionLibrary")) {
                g_polarisKeyOnFromAkCompFunc = static_cast<SDK::UFunction*>(obj);
            }
        }
        else if (obj->IsDefaultObject()) {
            if (!g_widgetLayoutLibCDO && ObjNameEquals(obj->Class, "WidgetLayoutLibrary")) g_widgetLayoutLibCDO = obj;
            else if (!g_kismetStringLibCDO && ObjNameEquals(obj->Class, "KismetStringLibrary")) g_kismetStringLibCDO = obj;
            else if (!g_kismetTextLibCDO && ObjNameEquals(obj->Class, "KismetTextLibrary")) g_kismetTextLibCDO = obj;
            else if (!g_polarisTextLibCDO && ObjNameEquals(obj->Class, "PolarisTextFunctionLibrary")) g_polarisTextLibCDO = obj;
            else if (!g_polarisUmgLibCDO && ObjNameEquals(obj->Class, "PolarisUMGFunctionLibrary")) g_polarisUmgLibCDO = obj;
            else if (!g_profileLibCDO && ObjNameEquals(obj->Class, "ProfileBlueprintFunctionLibrary")) g_profileLibCDO = obj;
            else if (!g_hudViewerCDO && ObjNameEquals(obj->Class, "PolarisUMGHudViewer")) g_hudViewerCDO = obj;
        }

        if (!HasMissingRuntimeRefs()) break;
    }
}

static bool ResolveUnrealRuntime(void** outProcessEventAddr) {
    if (!g_gobjects) g_gobjects = FindGObjects();
    if (!g_gobjects) {
        SetResolverStatus("Failed: GObjects not found");
        return false;
    }

    if (!g_namePool) g_namePool = FindFNamePool();
    if (!g_namePool && !g_gobjectsMatchedStatic) {
        SetResolverStatus("Failed: FNamePool not found");
        return false;
    }

    g_widgetClass = nullptr;
    g_imageClass = nullptr;
    g_matInstDynamicClass = nullptr;
    g_canvasSlotClass = nullptr;
    g_textBlockClass = nullptr;
    g_widgetAnimClass = nullptr;
    g_textBlockGetTextFunc = nullptr;
    g_widgetLayoutLibCDO = nullptr;
    g_kismetStringLibCDO = nullptr;
    g_kismetTextLibCDO = nullptr;
    g_getVisibilityFunc = nullptr;
    g_setVisibilityFunc = nullptr;
    g_setBrushFromTextureFunc = nullptr;
    g_setBrushFromSoftTextureFunc = nullptr;
    g_setBrushResourceObjectFunc = nullptr;
    g_setBrushFunc = nullptr;
    g_setTexParamFunc = nullptr;
    g_setRenderOpacityFunc = nullptr;
    g_stopAnimationFunc = nullptr;
    g_playAnimationFunc = nullptr;
    g_isAnimPlayingFunc = nullptr;
    g_slotAsCanvasSlotFunc = nullptr;
    g_canvasSlotSetPosFunc = nullptr;
    g_k2GetTexParamFunc = nullptr;
    g_setVecParamFunc = nullptr;
    g_k2GetVecParamFunc = nullptr;
    g_convStringToNameFunc = nullptr;
    g_convTextToStringFunc = nullptr;

    g_polarisTextLibCDO = nullptr;
    g_polarisUmgLibCDO = nullptr;
    g_profileLibCDO = nullptr;
    g_hudViewerCDO = nullptr;
    g_isLocalizeReadyFunc = nullptr;
    g_getLocalizeTextFunc = nullptr;
    g_getCharShortNameTextIdFunc = nullptr;
    g_getCharStringIdFunc = nullptr;
    g_getFighterNameFunc = nullptr;

    g_makuaiClass = nullptr;
    g_resultNewClass = nullptr;
    g_battleResultRankClass = nullptr;
    g_battleResultClass = nullptr;
    g_appearStageClass = nullptr;
    g_dialogClass = nullptr;
    g_mainMenuClass = nullptr;
    g_playerMatchRoomClass = nullptr;
    g_playerMatchListClass = nullptr;
    g_sessionListClass = nullptr;
    g_charSelectClass = nullptr;
    g_dialogIsPlayAnimInFunc = nullptr;
    g_dialogInvokeDecideFunc = nullptr;
    g_resultNewSetPlayerNameFunc = nullptr;
    g_resultNewSetIsGhostFunc = nullptr;

    g_akAudioEventClass = nullptr;
    g_akLoadDataFunc = nullptr;
    g_akUnloadDataFunc = nullptr;
    g_akPostEventFunc = nullptr;
    g_akPostEventAtLocFunc = nullptr;
    g_akPostEventByNameFunc = nullptr;
    g_akPostEventAtLocByNameFunc = nullptr;
    g_akObjPostAkEventFunc = nullptr;
    g_akObjPostAkEventAsyncFunc = nullptr;
    g_akPostEventAsyncFunc = nullptr;
    g_akPostEventAtLocAsyncFunc = nullptr;
    g_polarisKeyOnFromActorFunc = nullptr;
    g_polarisKeyOnFromAkCompFunc = nullptr;
    g_lastRuntimeRefRetryTick = 0;
    g_runtimeRefRetryCount = 0;

    RefreshMissingRuntimeRefs();

    if (!g_widgetClass || !g_setVisibilityFunc || !g_setRenderOpacityFunc) {
        SetResolverStatus("Failed: Core UMG classes/functions not found");
        return false;
    }

    void** vtable = *reinterpret_cast<void***>(g_widgetClass);
    if (!IsReadableMemory(vtable, (static_cast<size_t>(SDK::Offsets::ProcessEventIdx) + 1) * sizeof(void*))) {
        SetResolverStatus("Failed: ProcessEvent vtable invalid");
        return false;
    }

    *outProcessEventAddr = vtable[SDK::Offsets::ProcessEventIdx];
    return true;
}

static bool TryResolveUnrealRuntimeSEH(void** outProcessEventAddr) {
    __try {
        return ResolveUnrealRuntime(outProcessEventAddr);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ------------------------- Shared ProcessEvent Bus & Tranquility Logic -------------------------

static constexpr wchar_t kPeBusPropName[] = L"TK8_ASI_PE_BUS_V1";
static constexpr uint32_t kPeBusMagic = 0x544B3850u; // 'TK8P'
static constexpr uint32_t kPeBusVersion = 1u;

using SharedPeCallbackFn = bool(__fastcall*)(SDK::UObject*, SDK::UFunction*, void*, ProcessEventFn);

struct SharedProcessEventBus {
    uint32_t magic;
    uint32_t version;
    ProcessEventFn originalProcessEvent;
    volatile LONG callbackCount;
    SharedPeCallbackFn callbacks[32];
};

static SharedProcessEventBus* g_peBus = nullptr;

static void __fastcall SharedProcessEventDispatch(SDK::UObject* obj, SDK::UFunction* fn, void* params) {
    SharedProcessEventBus* bus = g_peBus;
    if (!bus || !bus->originalProcessEvent) return;

    const LONG count = ReadAcquire(&bus->callbackCount);
    for (LONG i = 0; i < count && i < 32; ++i) {
        SharedPeCallbackFn cb = bus->callbacks[i];
        if (cb && cb(obj, fn, params, bus->originalProcessEvent)) {
            return;
        }
    }
    bus->originalProcessEvent(obj, fn, params);
}

static bool AttachToSharedProcessEventBus(
    HWND hwnd,
    void* peAddr,
    HANDLE hInitMutex,
    SharedPeCallbackFn cb,
    bool* outIsHost,
    MH_STATUS* outStatus
) {
    if (!hwnd || !peAddr || !cb) return false;
    bool locked = false;
    if (hInitMutex) {
        const DWORD wr = WaitForSingleObject(hInitMutex, 15000);
        if (wr == WAIT_OBJECT_0 || wr == WAIT_ABANDONED) locked = true;
        else return false;
    }

    bool ok = false;
    bool isHost = false;
    MH_STATUS st = MH_OK;

    auto* bus = reinterpret_cast<SharedProcessEventBus*>(GetPropW(hwnd, kPeBusPropName));
    const bool validExisting = bus && IsReadableMemory(bus, sizeof(SharedProcessEventBus)) &&
        bus->magic == kPeBusMagic && bus->version == kPeBusVersion && bus->originalProcessEvent != nullptr;

    if (!validExisting) {
        bus = static_cast<SharedProcessEventBus*>(
            HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(SharedProcessEventBus))
            );
        if (bus) {
            bus->magic = kPeBusMagic;
            bus->version = kPeBusVersion;
            g_peBus = bus;

            bool hookCreated = false;
            st = MH_CreateHook(peAddr, reinterpret_cast<void*>(&SharedProcessEventDispatch),
                reinterpret_cast<void**>(&bus->originalProcessEvent));
            if (st == MH_OK) {
                hookCreated = true;
                st = MH_EnableHook(peAddr);
            }

            if (st == MH_OK && SetPropW(hwnd, kPeBusPropName, reinterpret_cast<HANDLE>(bus))) {
                isHost = true;
                ok = true;
            }
            else {
                if (hookCreated) {
                    MH_DisableHook(peAddr);
                    MH_RemoveHook(peAddr);
                }
                g_peBus = nullptr;
                HeapFree(GetProcessHeap(), 0, bus);
                bus = nullptr;
            }
        }
    }
    else {
        g_peBus = bus;
        ok = true;
    }

    if (ok && bus) {
        oProcessEvent = bus->originalProcessEvent;
        const LONG count = ReadAcquire(&bus->callbackCount);
        bool alreadyRegistered = false;
        for (LONG i = 0; i < count && i < 32; ++i) {
            if (bus->callbacks[i] == cb) {
                alreadyRegistered = true;
                break;
            }
        }
        if (!alreadyRegistered) {
            if (count >= 0 && count < 32) {
                bus->callbacks[count] = cb;
                MemoryBarrier();
                InterlockedIncrement(&bus->callbackCount);
            }
            else {
                ok = false;
            }
        }
    }

    if (locked) ReleaseMutex(hInitMutex);
    if (outIsHost) *outIsHost = isHost;
    if (outStatus) *outStatus = st;
    return ok;
}

static bool FindGameWindowAndThread(HWND* outHwnd, DWORD* outTid) {
    struct FindData { DWORD pid; HWND hwnd; DWORD tid; } data{ GetCurrentProcessId(), nullptr, 0 };
    EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
        auto* d = reinterpret_cast<FindData*>(lParam);
        DWORD pid = 0;
        DWORD tid = GetWindowThreadProcessId(hwnd, &pid);
        if (pid == d->pid) {
            char cls[64]{};
            if (GetClassNameA(hwnd, cls, sizeof(cls)) > 0 && std::strcmp(cls, "UnrealWindow") == 0) {
                d->hwnd = hwnd;
                d->tid = tid;
                return FALSE;
            }
        }
        return TRUE;
        }, reinterpret_cast<LPARAM>(&data));
    if (data.hwnd && data.tid != 0) {
        *outHwnd = data.hwnd;
        *outTid = data.tid;
        return true;
    }
    return false;
}

// --- Safe UE5 String, Live-Only Auto-Character-Lookup & Fast Widget Helpers ---

static std::wstring FStringToWide(const SDK::FString& fstr) {
    struct RawFString {
        const wchar_t* Data;
        int32_t Num;
        int32_t Max;
    } raw{};
    static_assert(sizeof(SDK::FString) >= sizeof(RawFString), "Unexpected SDK::FString layout");
    std::memcpy(&raw, &fstr, sizeof(RawFString));

    if (!IsLikelyValidPtr(raw.Data) || raw.Num <= 1 || raw.Num > 2048) return {};

    int wlen = raw.Num;
    while (wlen > 0 && raw.Data[wlen - 1] == L'\0') --wlen;
    if (wlen <= 0) return {};
    return std::wstring(raw.Data, static_cast<size_t>(wlen));
}

static std::string FStringToUtf8(const SDK::FString& fstr) {
    return WideToUtf8(FStringToWide(fstr));
}

static inline void CallNativeStatic(SDK::UObject* cdo, SDK::UFunction* fn, void* params) {
    CallEngineFunc(cdo, fn, params);
}

static bool IsPolarisLocalizeReady() {
    if (!g_polarisTextLibCDO || !g_isLocalizeReadyFunc || !oProcessEvent) return true;
    struct IsLocalizeReadyParams {
        bool ReturnValue;
        uint8_t ExtraPad[0x1F]{};
    } params{};
    CallNativeStatic(g_polarisTextLibCDO, g_isLocalizeReadyFunc, &params);
    return params.ReturnValue;
}

static bool IsInvalidLocalizedValue(const std::string& displayName, const std::string& rawKey) {
    if (displayName.empty()) return true;
    const std::string upper = ToUpperAscii(displayName);
    if (upper == "NULL" || upper == "NONE") return true;
    if (displayName == rawKey || upper.rfind("TEXT_", 0) == 0) return true;
    if (upper.rfind("ERR(", 0) == 0 || displayName.find("@@@@") != std::string::npos) return true;
    return false;
}

static void TryExtractThreeLetterCode(const std::string& raw, std::vector<std::string>& outCodes) {
    std::string s = ToLowerAscii(TrimString(raw));
    if (s.empty() || s == "null" || s == "none") return;

    const size_t us = s.find_last_of('_');
    if (s.size() > 3 && us != std::string::npos && (s.size() - us - 1) == 3) {
        std::string tail = s.substr(us + 1);
        const bool allDigits = std::all_of(tail.begin(), tail.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
        if (!allDigits) s = tail;
    }

    if (s.size() != 3) return;
    for (unsigned char c : s) {
        if (!std::isalnum(c)) return;
    }
    if (s == "nul") return;

    if (std::find(outCodes.begin(), outCodes.end(), s) == outCodes.end()) {
        outCodes.push_back(s);
    }
}

static std::string NormalizeNewlines(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c != '\r') out.push_back(c);
    }
    return out;
}

static std::vector<std::string> SplitTemplateChunks(const std::string& rawTmpl) {
    const std::string tmpl = NormalizeNewlines(rawTmpl);
    std::vector<std::string> chunks;
    size_t pos = 0;
    while (pos < tmpl.size()) {
        const size_t open = tmpl.find('{', pos);
        if (open == std::string::npos) {
            const std::string tail = tmpl.substr(pos);
            if (!tail.empty()) chunks.push_back(tail);
            break;
        }
        if (open > pos) {
            chunks.push_back(tmpl.substr(pos, open - pos));
        }
        const size_t close = tmpl.find('}', open);
        if (close == std::string::npos) {
            chunks.push_back(tmpl.substr(open));
            break;
        }
        pos = close + 1;
    }
    return chunks;
}

static void PopulateFirstRankTemplatesOnGameThread() {
    if (!oProcessEvent || !g_polarisUmgLibCDO || !g_getLocalizeTextFunc ||
        !g_kismetTextLibCDO || !g_convTextToStringFunc) {
        return;
    }
    if (!IsPolarisLocalizeReady()) return;

    static constexpr const wchar_t* kFirstRankTextIds[] = {
        L"TEXT_200_UI_DAN_RANK_001",
        L"TEXT_000_UI_DAN_RANK_038"
    };

    std::vector<std::vector<std::string>> templates;
    for (const wchar_t* wideId : kFirstRankTextIds) {
        struct GetLocalizeTextParams {
            SDK::FString ID;
            SDK::FText ReturnValue;
            uint8_t ExtraPad[0x20]{};
        } locParams{};
        locParams.ID = SDK::FString(wideId);
        CallNativeStatic(g_polarisUmgLibCDO, g_getLocalizeTextFunc, &locParams);

        struct ConvTextToStringParams {
            SDK::FText InText;
            SDK::FString ReturnValue;
            uint8_t ExtraPad[0x20]{};
        } convParams{};
        convParams.InText = locParams.ReturnValue;
        CallNativeStatic(g_kismetTextLibCDO, g_convTextToStringFunc, &convParams);

        const std::string localized = TrimString(FStringToUtf8(convParams.ReturnValue));
        const std::string rawKey = WideToUtf8(wideId);
        if (IsInvalidLocalizedValue(localized, rawKey)) continue;

        auto chunks = SplitTemplateChunks(localized);
        size_t literalLen = 0;
        for (const auto& c : chunks) literalLen += c.size();
        if (!chunks.empty() && literalLen >= 10) {
            templates.push_back(std::move(chunks));
        }
    }

    if (!templates.empty()) {
        std::lock_guard<std::mutex> lock(g_firstRankTemplatesMutex);
        g_firstRankTemplates = std::move(templates);
    }
}

static bool MatchesFirstRankDialogText(const std::string& rawText) {
    if (rawText.empty()) return false;
    const std::string text = NormalizeNewlines(rawText);

    std::lock_guard<std::mutex> lock(g_firstRankTemplatesMutex);
    for (const auto& chunks : g_firstRankTemplates) {
        if (chunks.empty()) continue;
        size_t searchPos = 0;
        bool allMatched = true;
        for (const auto& chunk : chunks) {
            const size_t found = text.find(chunk, searchPos);
            if (found == std::string::npos) {
                allMatched = false;
                break;
            }
            searchPos = found + chunk.size();
        }
        if (allMatched) return true;
    }
    return false;
}

static void AutoPopulateCharacterCodesOnGameThread(bool forceProbe) {
    if (!oProcessEvent) return;

    const ULONGLONG now = GetTickCount64();
    if (!forceProbe && (now - g_lastCharScanAttemptTick < 1000)) {
        return;
    }
    g_lastCharScanAttemptTick = now;

    auto checkHasNameLookup = []() -> bool {
        return (g_profileLibCDO && g_getCharShortNameTextIdFunc) &&
            (g_polarisUmgLibCDO && g_getLocalizeTextFunc) &&
            (g_kismetTextLibCDO && g_convTextToStringFunc) &&
            ((g_profileLibCDO && g_getCharStringIdFunc) || (g_hudViewerCDO && g_getFighterNameFunc));
        };

    if (!checkHasNameLookup() && (forceProbe || g_runtimeRefRetryCount < kMaxRuntimeRefRetries)) {
        if (!forceProbe) ++g_runtimeRefRetryCount;
        RefreshMissingRuntimeRefs();
    }

    if (!checkHasNameLookup()) {
        if (forceProbe) {
            g_charScanUiState.store(static_cast<int>(CharScanUiState::MissingRefs), std::memory_order_relaxed);
            g_rescanFeedbackUntilTick.store(GetTickCount64() + 2500, std::memory_order_relaxed);
        }
        return;
    }

    const bool locReady = IsPolarisLocalizeReady();
    if (!locReady && !forceProbe) {
        g_charScanUiState.store(static_cast<int>(CharScanUiState::Waiting), std::memory_order_relaxed);
        return;
    }

    std::unordered_map<std::string, std::string> liveMap;
    std::unordered_map<std::string, std::string> liveTextIds;
    int resolvedFighters = 0;

    for (int32_t fighterId = 0; fighterId < 128; ++fighterId) {
        struct GetShortNameTextIdParams {
            int32_t fighter_id;
            uint8_t Pad_4[0x4]{};
            SDK::FString ReturnValue;
            uint8_t ExtraPad[0x20]{};
        } textIdParams{};
        textIdParams.fighter_id = fighterId;
        CallNativeStatic(g_profileLibCDO, g_getCharShortNameTextIdFunc, &textIdParams);

        const std::wstring wideTextId = FStringToWide(textIdParams.ReturnValue);
        const std::string utf8TextId = TrimString(WideToUtf8(wideTextId));
        const std::string upperTextId = ToUpperAscii(utf8TextId);

        std::vector<std::string> codes;

        if (g_profileLibCDO && g_getCharStringIdFunc) {
            struct GetCharStringIdParams {
                int32_t fighter_id;
                bool is_upper;
                uint8_t Pad_5[0x3]{};
                SDK::FString ReturnValue;
                uint8_t ExtraPad[0x20]{};
            } strIdParams{};
            strIdParams.fighter_id = fighterId;
            strIdParams.is_upper = false;
            CallNativeStatic(g_profileLibCDO, g_getCharStringIdFunc, &strIdParams);
            TryExtractThreeLetterCode(FStringToUtf8(strIdParams.ReturnValue), codes);
        }

        if (g_hudViewerCDO && g_getFighterNameFunc) {
            struct GetFighterNameParams {
                int32_t fighter_id;
                uint8_t Pad_4[0x4]{};
                SDK::FString old_name;
                SDK::FString new_name;
                uint8_t ExtraPad[0x20]{};
            } fighterNameParams{};
            fighterNameParams.fighter_id = fighterId;
            CallNativeStatic(g_hudViewerCDO, g_getFighterNameFunc, &fighterNameParams);
            TryExtractThreeLetterCode(FStringToUtf8(fighterNameParams.old_name), codes);
            TryExtractThreeLetterCode(FStringToUtf8(fighterNameParams.new_name), codes);
        }

        const bool validKey = !wideTextId.empty() && upperTextId != "NULL" && upperTextId != "NONE" &&
            utf8TextId != "TEXT_000_UI_LEADERBOARDS_027";
        if (validKey) {
            for (const auto& code : codes) {
                liveTextIds[code] = utf8TextId;
            }
        }

        std::string displayName;
        if (validKey) {
            struct GetLocalizeTextParams {
                SDK::FString ID;
                SDK::FText ReturnValue;
                uint8_t ExtraPad[0x20]{};
            } locParams{};
            locParams.ID = SDK::FString(wideTextId.c_str());
            CallNativeStatic(g_polarisUmgLibCDO, g_getLocalizeTextFunc, &locParams);

            struct ConvTextToStringParams {
                SDK::FText InText;
                SDK::FString ReturnValue;
                uint8_t ExtraPad[0x20]{};
            } convParams{};
            convParams.InText = locParams.ReturnValue;
            CallNativeStatic(g_kismetTextLibCDO, g_convTextToStringFunc, &convParams);

            displayName = TrimString(FStringToUtf8(convParams.ReturnValue));
        }

        if (codes.empty() || IsInvalidLocalizedValue(displayName, utf8TextId)) {
            continue;
        }

        displayName = ToUpperAscii(displayName);
        for (const auto& code : codes) {
            liveMap[code] = displayName;
        }
        ++resolvedFighters;
    }

    if (!liveTextIds.empty()) {
        std::lock_guard<std::mutex> lock(g_charCodesMutex);
        g_charTextIds = std::move(liveTextIds);
    }

    if (resolvedFighters > 0) {
        {
            std::lock_guard<std::mutex> lock(g_charCodesMutex);
            g_charCodes = std::move(liveMap);
        }
        g_liveCharCodesCount.store(resolvedFighters, std::memory_order_relaxed);
        g_autoCharScanDone.store(true, std::memory_order_relaxed);
        g_charScanUiState.store(static_cast<int>(CharScanUiState::Ready), std::memory_order_relaxed);
        if (forceProbe) {
            g_rescanFeedbackUntilTick.store(GetTickCount64() + 2500, std::memory_order_relaxed);
        }
        g_applyRequested.store(true, std::memory_order_release);
    }
    else if (forceProbe) {
        // Keep g_autoCharScanDone false so automatic retries still succeed once localization loads
        g_charScanUiState.store(
            static_cast<int>(locReady ? CharScanUiState::ZeroResolved : CharScanUiState::LocNotReady),
            std::memory_order_relaxed
        );
        g_rescanFeedbackUntilTick.store(GetTickCount64() + 2500, std::memory_order_relaxed);
    }

    PopulateFirstRankTemplatesOnGameThread();
}

// Fast, zero-syscall archetype/CDO filter (safe on GameThread for live GObjects entries)
static bool IsArchetypeOrCDOFast(const SDK::UObject* obj) {
    const SDK::UObject* cur = obj;
    for (int d = 0; d < 8 && cur; ++d) {
        if (!IsLikelyValidPtr(cur)) return true;
        if (cur->IsDefaultObject()) return true;
        cur = cur->Outer;
    }
    return false;
}

struct CachedObjRef {
    SDK::UObject* ptr = nullptr;
    int32_t index = -1;

    void Clear() { ptr = nullptr; index = -1; }
    bool IsSet() const { return ptr != nullptr && index >= 0; }
};

static inline CachedObjRef MakeCachedObjRef(SDK::UObject* obj) {
    CachedObjRef ref{};
    if (!IsLikelyValidUObjectPtr(obj)) return ref;
    ref.ptr = obj;
    ref.index = obj->Index;
    return ref;
}

static inline bool IsCachedRefLive(const CachedObjRef& ref) {
    if (!IsLikelyValidUObjectPtr(ref.ptr) || ref.index < 0 || !g_gobjects) return false;
    if (ref.index >= g_gobjects->Num()) return false;
    if (g_gobjects->GetByIndex(ref.index) != ref.ptr) return false;
    if (!IsLikelyValidUObjectPtr(ref.ptr->Class)) return false;
    const SDK::UObject* cur = ref.ptr;
    for (int d = 0; d < 8 && IsLikelyValidUObjectPtr(cur); ++d) {
        if ((static_cast<uint32_t>(cur->Flags) & kDestroyedObjFlags) != 0) return false;
        cur = cur->Outer;
    }
    return true;
}

static bool HasAncestorObjectFast(const SDK::UObject* obj, const SDK::UObject* ancestor, int maxDepth = 10) {
    if (!obj || !ancestor) return false;
    const SDK::UObject* cur = obj->Outer;
    for (int d = 0; d < maxDepth && IsLikelyValidPtr(cur); ++d) {
        if (cur == ancestor) return true;
        cur = cur->Outer;
    }
    return false;
}

static SDK::UObject* FindPlayerHudAncestorFast(const SDK::UObject* obj) {
    if (!obj) return nullptr;
    SDK::UObject* cur = obj->Outer;
    for (int d = 0; d < 10 && IsLikelyValidPtr(cur); ++d) {
        if (IsLikelyValidPtr(cur->Class) && !cur->IsDefaultObject() &&
            ObjNameStartsWith(cur->Class, "WBP_UI_HUD_Player")) {
            return cur;
        }
        cur = cur->Outer;
    }
    return nullptr;
}

template <size_t N>
static bool HasAncestorNamedFast(const SDK::UObject* obj, const char(&targetName)[N], int maxDepth = 6) {
    if (!obj) return false;
    const SDK::UObject* cur = obj->Outer;
    for (int d = 0; d < maxDepth && IsLikelyValidPtr(cur); ++d) {
        if (ObjNameEquals(cur, targetName)) return true;
        cur = cur->Outer;
    }
    return false;
}

static SDK::UFunction* FindFunctionForObject(SDK::UObject* target, const char* funcName) {
    if (!target || !g_gobjects || !funcName) return nullptr;
    const size_t fnLen = std::strlen(funcName);
    SDK::UFunction* fallback = nullptr;
    const int32_t total = g_gobjects->Num();
    for (int32_t i = 0; i < total; ++i) {
        SDK::UObject* obj = g_gobjects->GetByIndex(i);
        if (!IsLikelyValidPtr(obj) || !IsLikelyValidPtr(obj->Class) || !IsLikelyValidPtr(obj->Outer)) continue;
        if (ObjNameEquals(obj->Class, "Function")) {
            const bool nameMatch = g_namePool ? FNameEquals(obj->Name, funcName, fnLen) : (GetObjName(obj) == funcName);
            if (nameMatch) {
                auto* ownerCls = static_cast<SDK::UClass*>(obj->Outer);
                if (IsLikelyValidPtr(ownerCls)) {
                    if (ownerCls == target->Class) {
                        return static_cast<SDK::UFunction*>(obj);
                    }
                    if (!fallback && target->IsA(ownerCls)) {
                        fallback = static_cast<SDK::UFunction*>(obj);
                    }
                }
            }
        }
    }
    return fallback;
}

static bool IsVisHiddenOrCollapsed(SDK::ESlateVisibility vis) {
    return vis == SDK::ESlateVisibility::Hidden || vis == SDK::ESlateVisibility::Collapsed;
}

static bool GetWidgetVis(SDK::UObject* obj, SDK::ESlateVisibility* outVis) {
    if (!outVis || !IsLikelyValidPtr(obj) || !g_widgetClass || !g_getVisibilityFunc || !oProcessEvent) return false;
    if (!IsLikelyValidPtr(obj->Class) || obj->IsDefaultObject() || !obj->IsA(g_widgetClass)) return false;

    struct GetVisParams {
        SDK::ESlateVisibility ReturnValue;
        uint8_t ExtraPad[0x1F]{};
    } params{};

    CallEngineFunc(obj, g_getVisibilityFunc, &params);
    *outVis = params.ReturnValue;
    return true;
}

static void SetWidgetVisRaw(SDK::UObject* obj, SDK::ESlateVisibility vis) {
    if (!IsLikelyValidPtr(obj) || !g_widgetClass || !g_setVisibilityFunc || !oProcessEvent) return;
    if (!IsLikelyValidPtr(obj->Class) || obj->IsDefaultObject() || !obj->IsA(g_widgetClass)) return;

    struct SetVisParams {
        SDK::ESlateVisibility InVisibility;
        uint8_t ExtraPad[0x1F]{};
    } params{};
    params.InVisibility = vis;
    CallEngineFunc(obj, g_setVisibilityFunc, &params);
}

// Hides a widget only if currently visible, saving its original ESlateVisibility so placeholders
// (like 0-streak WINS 999) are never forced visible on restore.
static void HideWidgetPreservingOrigVis(
    SDK::UObject* obj,
    std::unordered_map<uintptr_t, SDK::ESlateVisibility>& savedMap
) {
    if (!IsLikelyValidPtr(obj)) return;
    SDK::ESlateVisibility curVis = SDK::ESlateVisibility::Visible;
    if (GetWidgetVis(obj, &curVis)) {
        if (IsVisHiddenOrCollapsed(curVis)) {
            return;
        }
        const auto key = reinterpret_cast<uintptr_t>(obj);
        if (savedMap.find(key) == savedMap.end()) {
            savedMap[key] = curVis;
        }
    }
    SetWidgetVisRaw(obj, SDK::ESlateVisibility::Hidden);
}

static void RestoreWidgetOrigVis(
    SDK::UObject* obj,
    std::unordered_map<uintptr_t, SDK::ESlateVisibility>& savedMap
) {
    if (!IsLikelyValidPtr(obj)) return;
    const auto key = reinterpret_cast<uintptr_t>(obj);
    const auto it = savedMap.find(key);
    if (it == savedMap.end()) return;
    SetWidgetVisRaw(obj, it->second);
    savedMap.erase(it);
}

static void SetWidgetOpacity(SDK::UObject* obj, float opacity) {
    if (!IsLikelyValidPtr(obj) || !g_widgetClass || !g_setRenderOpacityFunc || !oProcessEvent) return;
    if (!IsLikelyValidPtr(obj->Class) || obj->IsDefaultObject() || !obj->IsA(g_widgetClass)) return;

    struct SetOpacityParams {
        float InOpacity;
        uint8_t ExtraPad[0x1C]{};
    } params{};
    params.InOpacity = opacity;
    CallEngineFunc(obj, g_setRenderOpacityFunc, &params);
}

// Fast-path guard: avoids redundant SetRenderOpacity calls when widget is already Hidden/Collapsed
static void HideWidgetWithZeroOpacityIfVisible(
    SDK::UObject* obj,
    std::unordered_map<uintptr_t, SDK::ESlateVisibility>& savedMap
) {
    if (!IsLikelyValidPtr(obj)) return;
    SDK::ESlateVisibility curVis = SDK::ESlateVisibility::Visible;
    if (GetWidgetVis(obj, &curVis) && IsVisHiddenOrCollapsed(curVis)) {
        return;
    }
    const auto key = reinterpret_cast<uintptr_t>(obj);
    if (savedMap.find(key) == savedMap.end()) {
        savedMap[key] = curVis;
    }
    SetWidgetOpacity(obj, 0.0f);
    SetWidgetVisRaw(obj, SDK::ESlateVisibility::Hidden);
}

static void SetCanvasSlotPosition(SDK::UObject* widget, double x, double y) {
    if (!IsLikelyValidPtr(widget) || !g_widgetLayoutLibCDO || !g_slotAsCanvasSlotFunc || !g_canvasSlotSetPosFunc || !oProcessEvent) return;
    if (widget->IsDefaultObject()) return;

    struct SlotAsCanvasSlotParams {
        SDK::UObject* Widget;
        SDK::UObject* ReturnValue;
        uint8_t ExtraPad[0x20]{};
    } slotParams{};
    slotParams.Widget = widget;

    CallNativeStatic(g_widgetLayoutLibCDO, g_slotAsCanvasSlotFunc, &slotParams);

    if (!IsLikelyValidPtr(slotParams.ReturnValue)) return;
    if (g_canvasSlotClass && !slotParams.ReturnValue->IsA(g_canvasSlotClass)) return;

    struct SetPosParams {
        SDK::FVector2D InPosition;
        uint8_t ExtraPad[0x20]{};
    } posParams{};
    posParams.InPosition.X = static_cast<decltype(posParams.InPosition.X)>(x);
    posParams.InPosition.Y = static_cast<decltype(posParams.InPosition.Y)>(y);

    CallEngineFunc(slotParams.ReturnValue, g_canvasSlotSetPosFunc, &posParams);
}

static bool EnsureMainTextureFName() {
    if (g_mainTexFNameCached) return true;
    if (!g_kismetStringLibCDO || !g_convStringToNameFunc || !oProcessEvent) return false;

    struct ConvStringToNameParams {
        SDK::FString InString;
        SDK::FName ReturnValue;
        uint8_t ExtraPad[0x20]{};
    } params{};
    params.InString = SDK::FString(L"MainTexture");

    CallNativeStatic(g_kismetStringLibCDO, g_convStringToNameFunc, &params);

    g_mainTexFName = params.ReturnValue;
    g_mainTexFNameCached = true;
    return true;
}

static SDK::UObject* GetTextureFromImageWidget(SDK::UObject* imgObj) {
    if (!IsLikelyValidPtr(imgObj) || !g_imageClass) return nullptr;
    if (!IsLikelyValidPtr(imgObj->Class) || imgObj->IsDefaultObject() || !imgObj->IsA(g_imageClass)) return nullptr;

    auto* img = static_cast<SDK::UImage*>(imgObj);
    SDK::UObject* resObj = img->Brush.ResourceObject;
    if (!IsLiveUObjectFast(resObj)) return nullptr;

    if (g_matInstDynamicClass && resObj->IsA(g_matInstDynamicClass) &&
        g_k2GetTexParamFunc && oProcessEvent && EnsureMainTextureFName()) {
        struct K2GetTexParamParams {
            SDK::FName ParameterName;
            SDK::UObject* ReturnValue;
            uint8_t ExtraPad[0x20]{};
        } params{};
        params.ParameterName = g_mainTexFName;

        CallEngineFunc(resObj, g_k2GetTexParamFunc, &params);
        return params.ReturnValue;
    }
    return resObj;
}

struct SavedRimColor {
    bool valid = false;
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

static std::unordered_map<uintptr_t, SavedRimColor> g_capturedRimColor;

static bool EnsureRimColorFName() {
    if (g_rimColorFNameCached) return true;
    if (!g_kismetStringLibCDO || !g_convStringToNameFunc || !oProcessEvent) return false;

    struct ConvStringToNameParams {
        SDK::FString InString;
        SDK::FName ReturnValue;
        uint8_t ExtraPad[0x20]{};
    } params{};
    params.InString = SDK::FString(L"Param_RimColor");

    CallNativeStatic(g_kismetStringLibCDO, g_convStringToNameFunc, &params);

    g_rimColorFName = params.ReturnValue;
    g_rimColorFNameCached = true;
    return true;
}

static SDK::UObject* GetImageDynamicMaterial(SDK::UObject* imgObj) {
    if (!IsLikelyValidPtr(imgObj) || !g_imageClass || !g_matInstDynamicClass) return nullptr;
    if (!IsLikelyValidPtr(imgObj->Class) || imgObj->IsDefaultObject() || !imgObj->IsA(g_imageClass)) return nullptr;

    auto* img = static_cast<SDK::UImage*>(imgObj);
    SDK::UObject* resObj = img->Brush.ResourceObject;
    if (!IsLiveUObjectFast(resObj)) return nullptr;
    if (!resObj->IsA(g_matInstDynamicClass)) return nullptr;
    return resObj;
}

static bool GetMaterialVectorParam(SDK::UObject* mid, const SDK::FName& paramName, float* outR, float* outG, float* outB, float* outA) {
    if (!IsLikelyValidPtr(mid) || !g_k2GetVecParamFunc || !oProcessEvent) return false;
    struct K2GetVecParamParams {
        SDK::FName ParameterName;
        float R;
        float G;
        float B;
        float A;
        uint8_t ExtraPad[0x20]{};
    } params{};
    params.ParameterName = paramName;

    CallEngineFunc(mid, g_k2GetVecParamFunc, &params);

    if (outR) *outR = params.R;
    if (outG) *outG = params.G;
    if (outB) *outB = params.B;
    if (outA) *outA = params.A;
    return true;
}

static void SetMaterialVectorParam(SDK::UObject* mid, const SDK::FName& paramName, float r, float g, float b, float a) {
    if (!IsLikelyValidPtr(mid) || !g_setVecParamFunc || !oProcessEvent) return;
    struct SetVecParamParams {
        SDK::FName ParameterName;
        float R;
        float G;
        float B;
        float A;
        uint8_t ExtraPad[0x20]{};
    } params{};
    params.ParameterName = paramName;
    params.R = r;
    params.G = g;
    params.B = b;
    params.A = a;

    CallEngineFunc(mid, g_setVecParamFunc, &params);
}

static bool ApplyRankBadgeAuraHide(SDK::UObject* imgObj) {
    if (!IsLikelyValidPtr(imgObj)) return false;
    SDK::UObject* mid = GetImageDynamicMaterial(imgObj);
    if (!mid || !EnsureRimColorFName()) return false;

    float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;
    if (GetMaterialVectorParam(mid, g_rimColorFName, &r, &g, &b, &a)) {
        if (r > 0.01f || g > 0.01f || b > 0.01f) {
            const auto key = reinterpret_cast<uintptr_t>(imgObj);
            if (g_capturedRimColor.find(key) == g_capturedRimColor.end()) {
                g_capturedRimColor[key] = { true, r, g, b, a };
            }
            SetMaterialVectorParam(mid, g_rimColorFName, 0.0f, 0.0f, 0.0f, 1.0f);
            return true;
        }
    }
    return false;
}

static void RestoreRankBadgeAura(SDK::UObject* imgObj) {
    if (!IsLikelyValidPtr(imgObj)) return;
    const auto key = reinterpret_cast<uintptr_t>(imgObj);
    const auto it = g_capturedRimColor.find(key);
    if (it == g_capturedRimColor.end() || !it->second.valid) return;

    SDK::UObject* mid = GetImageDynamicMaterial(imgObj);
    if (mid && EnsureRimColorFName()) {
        SetMaterialVectorParam(mid, g_rimColorFName, it->second.r, it->second.g, it->second.b, it->second.a);
    }
    g_capturedRimColor.erase(it);
}

static std::string GetCharCodeFromImageWidget(SDK::UObject* imgObj) {
    SDK::UObject* texObj = GetTextureFromImageWidget(imgObj);
    if (!IsLikelyValidPtr(texObj)) return {};
    const std::string texName = GetObjName(texObj);
    if (texName.size() < 3) return {};
    return ToLowerAscii(texName.substr(texName.size() - 3));
}

static SDK::UObject* FindCharacterNameTexture(const std::string& charCode) {
    if (!g_gobjects || charCode.empty()) return nullptr;
    const std::string targetLower = "t_ui_hud_character_name_" + ToLowerAscii(charCode);
    const int32_t total = g_gobjects->Num();
    for (int32_t i = 0; i < total; ++i) {
        SDK::UObject* obj = g_gobjects->GetByIndex(i);
        if (!IsLikelyValidPtr(obj) || !IsLikelyValidPtr(obj->Class) || obj->IsDefaultObject()) continue;
        if (!ObjNameStartsWithAsciiI(obj, "t_ui_hud_character_name_")) {
            continue;
        }
        if (ToLowerAscii(GetObjName(obj)) == targetLower) {
            return obj;
        }
    }
    return nullptr;
}

static void InvokeSetFighterNameTexture(SDK::UObject* playerHud, SDK::UFunction* fn, int32_t playerIndex, SDK::UObject* tex) {
    if (!playerHud || !fn || !oProcessEvent) return;
    struct SetFighterNameTexParams {
        int32_t Side;
        uint8_t Pad0[4]{};
        SDK::UObject* Texture;
        uint8_t ExtraPad[0x20]{};
    } params{};
    params.Side = playerIndex;
    params.Texture = tex;
    oProcessEvent(playerHud, fn, &params);
}

static void InvokeSetPlatformIcon(SDK::UObject* playerHud, SDK::UFunction* fn, int32_t playerIndex, SDK::UObject* tex) {
    if (!playerHud || !fn || !oProcessEvent) return;
    struct SetPlatformIconParams {
        int32_t Side;
        uint8_t Pad0[4]{};
        SDK::UObject* Texture;
        uint8_t ExtraPad[0x20]{};
    } params{};
    params.Side = playerIndex;
    params.Texture = tex;
    oProcessEvent(playerHud, fn, &params);
}

static void InvokeStopAnimation(SDK::UObject* userWidget, SDK::UObject* anim) {
    if (!IsLikelyValidPtr(userWidget) || !IsLikelyValidPtr(anim) ||
        !g_stopAnimationFunc || !oProcessEvent) return;
    if (userWidget->IsDefaultObject()) return;

    struct StopAnimParams {
        SDK::UObject* InAnimation;
        uint8_t ExtraPad[0x20]{};
    } params{};
    params.InAnimation = anim;
    CallEngineFunc(userWidget, g_stopAnimationFunc, &params);
}

static void InvokePlayAnimation(SDK::UObject* userWidget, SDK::UObject* anim, float startAtTime, int32_t numLoops) {
    if (!IsLikelyValidPtr(userWidget) || !IsLikelyValidPtr(anim) ||
        !g_playAnimationFunc || !oProcessEvent) return;
    if (userWidget->IsDefaultObject()) return;

    struct PlayAnimParams {
        SDK::UObject* InAnimation;   // 0x00
        float StartAtTime;           // 0x08
        int32_t NumLoopsToPlay;      // 0x0C
        uint8_t PlayMode;            // 0x10 (0 = Forward)
        uint8_t Pad_11[3]{};         // 0x11
        float PlaybackSpeed;         // 0x14
        bool bRestoreState;          // 0x18
        uint8_t Pad_19[7]{};         // 0x19
        SDK::UObject* ReturnValue;   // 0x20
        uint8_t ExtraPad[0x20]{};
    } params{};
    params.InAnimation = anim;
    params.StartAtTime = startAtTime;
    params.NumLoopsToPlay = numLoops;
    params.PlayMode = 0;
    params.PlaybackSpeed = 1.0f;
    params.bRestoreState = false;
    CallEngineFunc(userWidget, g_playAnimationFunc, &params);
}

static bool IsWidgetAnimPlaying(SDK::UObject* userWidget, SDK::UObject* anim) {
    if (!IsLikelyValidPtr(userWidget) || !IsLikelyValidPtr(anim) ||
        !g_isAnimPlayingFunc || !oProcessEvent) return false;
    if (userWidget->IsDefaultObject()) return false;

    struct IsAnimPlayingParams {
        SDK::UObject* InAnimation;
        bool ReturnValue;
        uint8_t Pad_9[7]{};
        uint8_t ExtraPad[0x20]{};
    } params{};
    params.InAnimation = anim;
    CallEngineFunc(userWidget, g_isAnimPlayingFunc, &params);
    return params.ReturnValue;
}

static bool HasImageResourceFast(SDK::UObject* imgObj) {
    if (!IsLikelyValidPtr(imgObj) || !g_imageClass) return false;
    if (!IsLikelyValidPtr(imgObj->Class) || imgObj->IsDefaultObject() || !imgObj->IsA(g_imageClass)) return false;
    auto* img = static_cast<SDK::UImage*>(imgObj);
    return IsLiveUObjectFast(img->Brush.ResourceObject);
}

static void InvokeSetOnlineId(SDK::UObject* playerHud, SDK::UFunction* fn, int32_t playerIndex, const std::string& utf8Id) {
    if (!playerHud || !fn || utf8Id.empty() || !oProcessEvent) return;
    const std::wstring wide = Utf8ToWide(utf8Id);
    if (wide.empty()) return;

    struct SetOnlineIdParams {
        int32_t side;
        uint8_t Pad_4[4]{};
        SDK::FString ID;
        uint8_t ExtraPad[0x30]{};
    } params{};
    params.side = playerIndex;
    params.ID = SDK::FString(wide.c_str());
    oProcessEvent(playerHud, fn, &params);
}

static std::string ReadTextBlockUtf8(SDK::UObject* textBlock) {
    if (!IsLikelyValidPtr(textBlock) || !g_textBlockClass || !g_textBlockGetTextFunc ||
        !g_kismetTextLibCDO || !g_convTextToStringFunc || !oProcessEvent) {
        return {};
    }
    if (!IsLikelyValidPtr(textBlock->Class) || textBlock->IsDefaultObject() || !textBlock->IsA(g_textBlockClass)) {
        return {};
    }

    struct GetTextParams {
        SDK::FText ReturnValue;
        uint8_t ExtraPad[0x20]{};
    } getParams{};
    CallEngineFunc(textBlock, g_textBlockGetTextFunc, &getParams);

    struct ConvTextToStringParams {
        SDK::FText InText;
        SDK::FString ReturnValue;
        uint8_t ExtraPad[0x20]{};
    } convParams{};
    convParams.InText = getParams.ReturnValue;
    CallNativeStatic(g_kismetTextLibCDO, g_convTextToStringFunc, &convParams);

    return TrimString(FStringToUtf8(convParams.ReturnValue));
}

static std::unordered_map<SDK::UClass*, CachedObjRef> g_cachedFnSetRawText;
static std::unordered_map<SDK::UClass*, CachedObjRef> g_cachedFnSetTextId;

static SDK::UFunction* GetCachedFunctionForObject(
    SDK::UObject* target,
    const char* funcName,
    std::unordered_map<SDK::UClass*, CachedObjRef>& cache
) {
    if (!IsLikelyValidPtr(target) || !IsLikelyValidPtr(target->Class)) return nullptr;
    auto& ref = cache[target->Class];
    if (ref.IsSet() && IsCachedRefLive(ref)) {
        return static_cast<SDK::UFunction*>(ref.ptr);
    }
    SDK::UFunction* fn = FindFunctionForObject(target, funcName);
    if (fn) ref = MakeCachedObjRef(fn);
    else ref.Clear();
    return fn;
}

static void InvokeSetRawText(SDK::UObject* textBlock, const std::string& utf8, bool flag) {
    if (!textBlock || !oProcessEvent) return;
    SDK::UFunction* fn = GetCachedFunctionForObject(textBlock, "SetRawText", g_cachedFnSetRawText);
    if (!fn) return;

    const std::wstring wide = Utf8ToWide(utf8);
    if (wide.empty()) return;

    struct SetRawTextParams {
        SDK::FString RawText;
        bool bFlag;
        uint8_t ExtraPad[0x20]{};
    } params{};
    params.RawText = SDK::FString(wide.c_str());
    params.bFlag = flag;
    oProcessEvent(textBlock, fn, &params);
}

static void InvokeSetTextID(SDK::UObject* textBlock, const std::string& utf8TextId) {
    if (!textBlock || utf8TextId.empty() || !oProcessEvent) return;
    SDK::UFunction* fn = GetCachedFunctionForObject(textBlock, "SetTextID", g_cachedFnSetTextId);
    if (!fn) return;

    const std::wstring wide = Utf8ToWide(utf8TextId);
    if (wide.empty()) return;

    struct SetTextIdParams {
        SDK::FString textId_0;
        uint8_t ExtraPad[0x20]{};
    } params{};
    params.textId_0 = SDK::FString(wide.c_str());
    oProcessEvent(textBlock, fn, &params);
}

// --- Delayed Game-Thread Task Queue, Visibility State & Combined Fast Sweep ---

enum class DelayedTaskKind {
    ApplyMakuaiEarly = 0,
    ApplyMakuaiMid = 1,
    ApplyMakuaiLate = 2,
    ApplyResultNew = 3,
    DismissInitialRank = 4,
    VerifyInitialRankDismiss = 5,
    ApplyMenuRanks = 6
};

struct DelayedTask {
    DelayedTaskKind kind;
    CachedObjRef target;
    ULONGLONG dueTick;
    int retryStage = 0;
};

struct SavedVisSlot {
    bool valid = false;
    SDK::ESlateVisibility vis = SDK::ESlateVisibility::Hidden;
};

struct HideNameSideSavedVis {
    SavedVisSlot name2;        // Rep_T_UI_HUD_Character_Name_L2 / R2
    SavedVisSlot namePlate2;   // CH_Name_Plate2_L / R
    SavedVisSlot onlineIdText; // TB_OnlIneID_L2 / R2
    SavedVisSlot platformIcon; // Rep_T_UI_CMN_Platform_Lobby_L / R
};

static std::vector<DelayedTask> g_delayedTasks;
static std::unordered_set<uintptr_t> g_seenMakuai;
static std::unordered_set<uintptr_t> g_seenResultNew;
static ULONGLONG g_lastSweepTick = 0;
static ULONGLONG g_lastFullSweepTick = 0;
static constexpr ULONGLONG kMinFullSweepIntervalMs = 300;
static constexpr ULONGLONG kFallbackSweepIntervalMs = 2500;
static ULONGLONG g_lastUrgentSweepTick = 0;
static constexpr ULONGLONG kUrgentSweepCoalesceMs = 16;
static std::unordered_map<uintptr_t, SDK::ESlateVisibility> g_battleSavedVis;
static std::unordered_map<uintptr_t, std::unordered_map<uintptr_t, SDK::ESlateVisibility>> g_makuaiSavedVis;
static std::unordered_map<uintptr_t, SDK::ESlateVisibility> g_resultNewSavedVis;
static std::unordered_map<uintptr_t, SDK::ESlateVisibility> g_menuRankSavedVis;

struct CachedMenuRankEntry {
    CachedObjRef ref;
    uint32_t flagBit = HF_None; // HF_MainMenuRank, HF_PlayerMatchRank, or HF_SessionListRank
    bool currentlyHidden = false;
};

static std::unordered_map<uintptr_t, CachedMenuRankEntry> g_cachedMenuRankHides;
static std::unordered_map<uintptr_t, CachedObjRef> g_capturedMenuRankTextures;

static void RecordCapturedMenuRankTexture(SDK::UObject* texObj) {
    if (!IsLikelyValidPtr(texObj) || texObj->IsDefaultObject()) return;
    if (g_capturedMenuRankTextures.size() > 256) {
        for (auto it = g_capturedMenuRankTextures.begin(); it != g_capturedMenuRankTextures.end(); ) {
            if (!IsCachedRefLive(it->second)) it = g_capturedMenuRankTextures.erase(it);
            else ++it;
        }
    }
    g_capturedMenuRankTextures[reinterpret_cast<uintptr_t>(texObj)] = MakeCachedObjRef(texObj);
}

static bool IsRankTextureObject(const SDK::UObject* texObj) {
    if (!IsLikelyValidPtr(texObj) || texObj->IsDefaultObject()) return false;
    const auto it = g_capturedMenuRankTextures.find(reinterpret_cast<uintptr_t>(texObj));
    if (it != g_capturedMenuRankTextures.end() && IsCachedRefLive(it->second)) {
        return true;
    }

    return ObjNameStartsWithAsciiI(texObj, "t_ui_cmn_rnk_") ||
        ObjNameStartsWithAsciiI(texObj, "t_ui_hud_rnk_") ||
        ObjNameStartsWithAsciiI(texObj, "t_ui_rnk_");
}

static bool IsMenuRankImageWidget(SDK::UObject* imgObj) {
    if (!IsLikelyValidPtr(imgObj) || !g_imageClass || imgObj->IsDefaultObject() || !imgObj->IsA(g_imageClass)) {
        return false;
    }
    if (ObjNameStartsWith(imgObj, "Rep_T_UI_CMN_RNK_") ||
        ObjNameStartsWith(imgObj, "Rep_RNK_") ||
        ObjNameStartsWith(imgObj, "T_UI_CMN_RNK_")) {
        return true;
    }
    SDK::UObject* texObj = GetTextureFromImageWidget(imgObj);
    return IsRankTextureObject(texObj);
}

static CachedObjRef g_cachedResultBonusRP{};
static CachedObjRef g_lastInitialRank{};
static int32_t g_initialRankOkId = 0;
static bool g_initialRankFired = false;
static bool g_initialRankRetried = false;
static std::unordered_map<uintptr_t, uint8_t> g_hideNameSideActive;
static std::unordered_map<uintptr_t, std::array<HideNameSideSavedVis, 2>> g_hideNameSavedVis;
static std::unordered_map<uintptr_t, std::array<std::string, 2>> g_capturedOnlineId;
static std::unordered_map<uintptr_t, uint8_t> g_hudOnlineSideMask;

static std::unordered_map<uintptr_t, std::array<CachedObjRef, 2>> g_stoppedRankAnim;

struct CachedRankAnims {
    bool scanned = false;
    CachedObjRef promote[2]{};
    CachedObjRef demote[2]{};

    void Clear() {
        scanned = false;
        for (int i = 0; i < 2; ++i) {
            promote[i].Clear();
            demote[i].Clear();
        }
    }
};

static std::unordered_map<SDK::UClass*, CachedRankAnims> g_rankAnimsByClass;

static CachedRankAnims* EnsureHudRankAnimsCached(SDK::UObject* playerHud) {
    if (!playerHud || !IsLikelyValidPtr(playerHud->Class) || !g_gobjects || !g_widgetAnimClass) return nullptr;

    SDK::UClass* cls = playerHud->Class;
    CachedRankAnims& entry = g_rankAnimsByClass[cls];
    if (entry.scanned) {
        const bool p0 = !entry.promote[0].IsSet() || IsCachedRefLive(entry.promote[0]);
        const bool p1 = !entry.promote[1].IsSet() || IsCachedRefLive(entry.promote[1]);
        const bool d0 = !entry.demote[0].IsSet() || IsCachedRefLive(entry.demote[0]);
        const bool d1 = !entry.demote[1].IsSet() || IsCachedRefLive(entry.demote[1]);
        if (p0 && p1 && d0 && d1) return &entry;
    }

    entry.Clear();
    entry.scanned = true;

    const int32_t total = g_gobjects->Num();
    for (int32_t i = 0; i < total; ++i) {
        SDK::UObject* obj = g_gobjects->GetByIndex(i);
        if (!IsLikelyValidPtr(obj) || !IsLikelyValidPtr(obj->Class)) continue;
        if (obj->Outer != cls && obj->Outer != playerHud) continue;
        if (!obj->IsA(g_widgetAnimClass)) continue;

        if (ObjNameStartsWith(obj, "Anim_RNK_Promote_L"))      entry.promote[0] = MakeCachedObjRef(obj);
        else if (ObjNameStartsWith(obj, "Anim_RNK_Promote_R")) entry.promote[1] = MakeCachedObjRef(obj);
        else if (ObjNameStartsWith(obj, "Anim_RNK_Demote_L"))  entry.demote[0] = MakeCachedObjRef(obj);
        else if (ObjNameStartsWith(obj, "Anim_RNK_Demote_R"))  entry.demote[1] = MakeCachedObjRef(obj);
    }
    return &entry;
}

static inline bool IsHudSideOnlineFast(const SDK::UObject* hud, int side) {
    if (!hud) return false;
    const auto it = g_hudOnlineSideMask.find(reinterpret_cast<uintptr_t>(hud));
    return it != g_hudOnlineSideMask.end() && ((it->second & (1u << side)) != 0);
}

static std::unordered_map<uintptr_t, std::array<std::string, 2>> g_capturedMakuaiName;
static std::unordered_map<uintptr_t, uint8_t> g_makuaiHideNameSideActive;
static std::unordered_map<uintptr_t, std::array<CachedObjRef, 2>> g_capturedNameTex2;
static std::unordered_map<uintptr_t, std::array<CachedObjRef, 2>> g_capturedPlatformTex;
static std::array<std::string, 2> g_lastMatchCharCodes;

struct CachedBattleHides {
    CachedObjRef wins[2]{};
    CachedObjRef rnk[2]{};
    CachedObjRef power[2]{};
    CachedObjRef shogo[2]{};
    std::vector<CachedObjRef> rnkNotice[2];
    std::vector<CachedObjRef> rnkBadge[2];
    CachedObjRef name1[2]{};
    CachedObjRef name2[2]{};
    CachedObjRef namePlate2[2]{};
    CachedObjRef onlineIdText[2]{};
    CachedObjRef platformIcon[2]{};
    CachedObjRef ghost[2]{};
};

static CachedBattleHides g_cachedBattleHides;
static ULONGLONG g_lastFastGuardTick = 0;

static void ClearCachedBattleHides() {
    g_cachedBattleHides = CachedBattleHides{};
}

static void AddUniqueCachedRef(std::vector<CachedObjRef>& list, SDK::UObject* obj) {
    const CachedObjRef ref = MakeCachedObjRef(obj);
    if (!ref.IsSet()) return;
    for (const auto& existing : list) {
        if (existing.ptr == ref.ptr && existing.index == ref.index) return;
    }
    if (list.size() < 8) list.push_back(ref);
}

static void CaptureVisSlot(SDK::UObject* widget, SavedVisSlot& slot) {
    if (!widget || slot.valid) return;
    SDK::ESlateVisibility v{};
    if (GetWidgetVis(widget, &v)) {
        slot.valid = true;
        slot.vis = v;
    }
}

static void EnsureVisVisibleIfHidden(SDK::UObject* widget, SDK::ESlateVisibility fallbackVis) {
    if (!widget) return;
    SDK::ESlateVisibility cur{};
    if (GetWidgetVis(widget, &cur) && IsVisHiddenOrCollapsed(cur)) {
        SetWidgetVisRaw(widget, fallbackVis);
    }
}

static void RestoreVisibleOrDefault(SDK::UObject* widget, const SavedVisSlot& slot, SDK::ESlateVisibility fallbackVis) {
    if (!widget) return;
    if (slot.valid && !IsVisHiddenOrCollapsed(slot.vis)) {
        SetWidgetVisRaw(widget, slot.vis);
    }
    else {
        EnsureVisVisibleIfHidden(widget, fallbackVis);
    }
}

// O(1) per-frame guard over CachedObjRef handles (zero pointer dereference if GC'd, zero GObjects scan)
static void EnforceCachedBattleHidesFast() {
    const uint32_t hf = g_hideFlagsFast.load(std::memory_order_relaxed);
    if (hf == HF_None) return;

    const ULONGLONG now = GetTickCount64();
    if (now - g_lastFastGuardTick < 16) return;
    g_lastFastGuardTick = now;

    for (int s = 0; s < 2; ++s) {
        if ((hf & (s == 0 ? HF_WinsL : HF_WinsR)) == 0) continue;
        CachedObjRef& ref = g_cachedBattleHides.wins[s];
        if (!ref.IsSet()) continue;
        if (!IsCachedRefLive(ref)) {
            ref.Clear();
            continue;
        }
        HideWidgetWithZeroOpacityIfVisible(ref.ptr, g_battleSavedVis);
    }

    for (int s = 0; s < 2; ++s) {
        if ((hf & (s == 0 ? HF_RanksL : HF_RanksR)) != 0) {
            CachedObjRef& ref = g_cachedBattleHides.rnk[s];
            if (ref.IsSet()) {
                if (!IsCachedRefLive(ref)) {
                    ref.Clear();
                }
                else {
                    HideWidgetWithZeroOpacityIfVisible(ref.ptr, g_battleSavedVis);
                }
            }
        }

        if ((hf & (s == 0 ? HF_PowerL : HF_PowerR)) != 0) {
            CachedObjRef& ref = g_cachedBattleHides.power[s];
            if (ref.IsSet()) {
                if (!IsCachedRefLive(ref)) {
                    ref.Clear();
                }
                else {
                    HideWidgetWithZeroOpacityIfVisible(ref.ptr, g_battleSavedVis);
                }
            }
        }

        if ((hf & (s == 0 ? HF_PanelL : HF_PanelR)) != 0) {
            CachedObjRef& ref = g_cachedBattleHides.shogo[s];
            if (ref.IsSet()) {
                if (!IsCachedRefLive(ref)) {
                    ref.Clear();
                }
                else {
                    HideWidgetWithZeroOpacityIfVisible(ref.ptr, g_battleSavedVis);
                }
            }
        }
    }

    for (int s = 0; s < 2; ++s) {
        if ((hf & (s == 0 ? HF_RankChanceL : HF_RankChanceR)) == 0) continue;
        if ((hf & (s == 0 ? HF_RanksL : HF_RanksR)) != 0) continue;

        auto& notices = g_cachedBattleHides.rnkNotice[s];
        for (auto it = notices.begin(); it != notices.end(); ) {
            if (!IsCachedRefLive(*it)) {
                it = notices.erase(it);
            }
            else {
                HideWidgetWithZeroOpacityIfVisible(it->ptr, g_battleSavedVis);
                ++it;
            }
        }

        auto& badges = g_cachedBattleHides.rnkBadge[s];
        for (auto it = badges.begin(); it != badges.end(); ) {
            if (!IsCachedRefLive(*it)) {
                it = badges.erase(it);
            }
            else {
                ApplyRankBadgeAuraHide(it->ptr);
                ++it;
            }
        }
    }

    if ((hf & (HF_HideNameL | HF_HideNameR)) != 0) {
        const uint32_t curSharedHudFlags = GetSharedHudFlagsFast();
        if (curSharedHudFlags != g_lastSharedHudFlags) {
            g_lastSharedHudFlags = curSharedHudFlags;
            g_applyRequested.store(true, std::memory_order_release);
        }
    }

    for (int s = 0; s < 2; ++s) {
        const uint32_t sFlag = (s == 0) ? HF_HideNameL : HF_HideNameR;
        if ((hf & sFlag) == 0) continue;

        CachedObjRef* targets[5] = {
            &g_cachedBattleHides.name2[s],
            &g_cachedBattleHides.namePlate2[s],
            &g_cachedBattleHides.onlineIdText[s],
            &g_cachedBattleHides.platformIcon[s],
            &g_cachedBattleHides.ghost[s]
        };
        for (CachedObjRef* ref : targets) {
            if (!ref->IsSet()) continue;
            if (!IsCachedRefLive(*ref)) {
                ref->Clear();
                continue;
            }
            HideWidgetWithZeroOpacityIfVisible(ref->ptr, g_battleSavedVis);
        }

        const bool externalHideCharName = (g_lastSharedHudFlags & ((s == 0) ? SHF_HideCharNameL : SHF_HideCharNameR)) != 0;
        if (!externalHideCharName) {
            CachedObjRef& name1Ref = g_cachedBattleHides.name1[s];
            if (name1Ref.IsSet()) {
                if (!IsCachedRefLive(name1Ref)) {
                    name1Ref.Clear();
                }
                else {
                    SDK::ESlateVisibility curVis{};
                    if (GetWidgetVis(name1Ref.ptr, &curVis) && IsVisHiddenOrCollapsed(curVis)) {
                        SetWidgetOpacity(name1Ref.ptr, 1.0f);
                        SetWidgetVisRaw(name1Ref.ptr, SDK::ESlateVisibility::Visible);
                    }
                }
            }
        }
    }

    if ((hf & HF_RankPoints) != 0 && g_cachedResultBonusRP.IsSet()) {
        if (!IsCachedRefLive(g_cachedResultBonusRP)) {
            g_cachedResultBonusRP.Clear();
        }
        else {
            HideWidgetWithZeroOpacityIfVisible(g_cachedResultBonusRP.ptr, g_resultNewSavedVis);
        }
    }

    if ((hf & HF_InitialRank) != 0 && g_lastInitialRank.IsSet()) {
        if (!IsCachedRefLive(g_lastInitialRank)) {
            g_lastInitialRank.Clear();
            g_initialRankFired = false;
            g_initialRankRetried = false;
        }
        else {
            SetWidgetOpacity(g_lastInitialRank.ptr, 0.0f);
        }
    }

    if ((hf & HF_MenuRankMask) != 0 && !g_cachedMenuRankHides.empty()) {
        for (auto it = g_cachedMenuRankHides.begin(); it != g_cachedMenuRankHides.end(); ) {
            if (!IsCachedRefLive(it->second.ref)) {
                g_menuRankSavedVis.erase(it->first);
                it = g_cachedMenuRankHides.erase(it);
                continue;
            }
            if ((it->second.flagBit & hf) != 0) {
                HideWidgetWithZeroOpacityIfVisible(it->second.ref.ptr, g_menuRankSavedVis);
                it->second.currentlyHidden = true;
            }
            ++it;
        }
    }
}

static void ApplyCachedToggleFast() {
    const uint32_t hf = g_hideFlagsFast.load(std::memory_order_relaxed);
    const int offset = g_panelOffsetFast.load(std::memory_order_relaxed);

    if ((hf & HF_InitialRank) == 0 && g_lastInitialRank.IsSet()) {
        if (IsCachedRefLive(g_lastInitialRank)) {
            SetWidgetOpacity(g_lastInitialRank.ptr, 1.0f);
        }
        g_lastInitialRank.Clear();
        g_initialRankOkId = 0;
        g_initialRankFired = false;
        g_initialRankRetried = false;
    }

    for (int s = 0; s < 2; ++s) {
        const uint32_t winsBit = (s == 0) ? HF_WinsL : HF_WinsR;
        const uint32_t rnkBit = (s == 0) ? HF_RanksL : HF_RanksR;
        const uint32_t chanceBit = (s == 0) ? HF_RankChanceL : HF_RankChanceR;
        const uint32_t powerBit = (s == 0) ? HF_PowerL : HF_PowerR;
        const uint32_t panelBit = (s == 0) ? HF_PanelL : HF_PanelR;

        CachedObjRef& winRef = g_cachedBattleHides.wins[s];
        if (winRef.IsSet() && IsCachedRefLive(winRef)) {
            if ((hf & winsBit) != 0) {
                g_everHidFlags |= winsBit;
                SetWidgetOpacity(winRef.ptr, 0.0f);
                HideWidgetPreservingOrigVis(winRef.ptr, g_battleSavedVis);
            }
            else {
                SetWidgetOpacity(winRef.ptr, 1.0f);
                RestoreWidgetOrigVis(winRef.ptr, g_battleSavedVis);
            }
        }

        const bool hideRanks = (hf & rnkBit) != 0;
        const bool hideChance = (hf & chanceBit) != 0;
        if (!hideRanks) {
            for (const auto& ref : g_cachedBattleHides.rnkNotice[s]) {
                if (!IsCachedRefLive(ref)) continue;
                if (hideChance) {
                    g_everHidFlags |= chanceBit;
                    SetWidgetOpacity(ref.ptr, 0.0f);
                    HideWidgetPreservingOrigVis(ref.ptr, g_battleSavedVis);
                }
                else {
                    SetWidgetOpacity(ref.ptr, 1.0f);
                    RestoreWidgetOrigVis(ref.ptr, g_battleSavedVis);
                }
            }
            for (const auto& ref : g_cachedBattleHides.rnkBadge[s]) {
                if (!IsCachedRefLive(ref)) continue;
                if (hideChance) {
                    g_everHidFlags |= chanceBit;
                    ApplyRankBadgeAuraHide(ref.ptr);
                }
                else RestoreRankBadgeAura(ref.ptr);
            }
        }

        CachedObjRef& rnkRef = g_cachedBattleHides.rnk[s];
        if (rnkRef.IsSet() && IsCachedRefLive(rnkRef)) {
            if (hideRanks) {
                g_everHidFlags |= rnkBit;
                SetWidgetOpacity(rnkRef.ptr, 0.0f);
                HideWidgetPreservingOrigVis(rnkRef.ptr, g_battleSavedVis);
            }
            else {
                SetWidgetOpacity(rnkRef.ptr, 1.0f);
                RestoreWidgetOrigVis(rnkRef.ptr, g_battleSavedVis);
            }
        }

        CachedObjRef& powerRef = g_cachedBattleHides.power[s];
        if (powerRef.IsSet() && IsCachedRefLive(powerRef)) {
            if ((hf & powerBit) != 0) {
                g_everHidFlags |= powerBit;
                SetWidgetOpacity(powerRef.ptr, 0.0f);
                HideWidgetPreservingOrigVis(powerRef.ptr, g_battleSavedVis);
            }
            else {
                SetWidgetOpacity(powerRef.ptr, 1.0f);
                RestoreWidgetOrigVis(powerRef.ptr, g_battleSavedVis);
            }
        }

        CachedObjRef& shogoRef = g_cachedBattleHides.shogo[s];
        if (shogoRef.IsSet() && IsCachedRefLive(shogoRef)) {
            const bool hidePanel = (hf & panelBit) != 0;
            if (hidePanel) {
                g_everHidFlags |= panelBit;
                SetWidgetOpacity(shogoRef.ptr, 0.0f);
                HideWidgetPreservingOrigVis(shogoRef.ptr, g_battleSavedVis);
            }
            else {
                SetWidgetOpacity(shogoRef.ptr, 1.0f);
                RestoreWidgetOrigVis(shogoRef.ptr, g_battleSavedVis);
                if (hideRanks) {
                    g_everHidFlags |= rnkBit;
                    const double xPos = kDefaultPanelPosX - static_cast<double>(offset);
                    SetCanvasSlotPosition(shogoRef.ptr, (s == 0) ? xPos : -xPos, kDefaultPanelPosY);
                }
                else if ((g_everHidFlags & rnkBit) != 0) {
                    SetCanvasSlotPosition(shogoRef.ptr, (s == 0) ? kDefaultPanelPosX : -kDefaultPanelPosX, kDefaultPanelPosY);
                }
            }
        }
    }

    for (auto it = g_cachedMenuRankHides.begin(); it != g_cachedMenuRankHides.end(); ) {
        if (!IsCachedRefLive(it->second.ref)) {
            g_menuRankSavedVis.erase(it->first);
            it = g_cachedMenuRankHides.erase(it);
            continue;
        }
        if ((it->second.flagBit & hf) != 0) {
            g_everHidFlags |= it->second.flagBit;
            SetWidgetOpacity(it->second.ref.ptr, 0.0f);
            HideWidgetPreservingOrigVis(it->second.ref.ptr, g_menuRankSavedVis);
            it->second.currentlyHidden = true;
        }
        else if (it->second.currentlyHidden) {
            SetWidgetOpacity(it->second.ref.ptr, 1.0f);
            RestoreWidgetOrigVis(it->second.ref.ptr, g_menuRankSavedVis);
            it->second.currentlyHidden = false;
        }
        ++it;
    }
}

// Short-lived per-HUD function & texture cache (GC-safe CachedObjRef)
static uintptr_t g_cachedHudKey = 0;
static CachedObjRef g_cachedFnTex1{};
static CachedObjRef g_cachedFnTex2{};
static CachedObjRef g_cachedFnSetOnlineId{};
static CachedObjRef g_cachedFnSetPlatformIcon{};
static std::unordered_map<std::string, CachedObjRef> g_cachedHudCharTex;

static void ScheduleDelayedTask(DelayedTaskKind kind, SDK::UObject* target, ULONGLONG delayMs, int retryStage = 0) {
    const CachedObjRef ref = MakeCachedObjRef(target);
    if (!ref.IsSet()) return;
    const ULONGLONG due = GetTickCount64() + delayMs;
    for (auto& t : g_delayedTasks) {
        if (t.kind == kind && t.target.ptr == ref.ptr && t.target.index == ref.index) {
            t.dueTick = due;
            t.retryStage = retryStage;
            return;
        }
    }
    g_delayedTasks.push_back({ kind, ref, due, retryStage });
}

// Preserves the customized panel frame and Area/Region while applying checked
// Loading Screen options (Hide Player Names, Ranks, Tekken Prowess, and Top Stats).
static void ApplyMakuaiOnGameThread(const CachedObjRef& makuaiRef, bool allowRestore) {
    if (!g_gobjects || !g_widgetClass || !IsCachedRefLive(makuaiRef) || IsArchetypeOrCDOFast(makuaiRef.ptr)) return;
    SDK::UObject* makuai = makuaiRef.ptr;

    const bool enabled = g_modEnabled.load(std::memory_order_relaxed);
    if (!enabled && !allowRestore) return;

    TranquilityConfig cfg{};
    {
        std::lock_guard<std::mutex> lock(g_cfgMutex);
        cfg = g_cfg;
    }

    const auto makuaiKey = reinterpret_cast<uintptr_t>(makuai);
    const bool hideNamesSide[2] = {
        enabled && cfg.hidePlayerNames && (cfg.targetPlayer == 1 || cfg.targetPlayer == 3),
        enabled && cfg.hidePlayerNames && (cfg.targetPlayer == 2 || cfg.targetPlayer == 3)
    };
    const bool restoreNames = allowRestore && (g_makuaiHideNameSideActive.find(makuaiKey) != g_makuaiHideNameSideActive.end());

    const bool hideRanksSide[2] = {
        enabled && cfg.hidePlayerRanks && (cfg.targetRanks == 1 || cfg.targetRanks == 3),
        enabled && cfg.hidePlayerRanks && (cfg.targetRanks == 2 || cfg.targetRanks == 3)
    };
    const bool hidePowerSide[2] = {
        enabled && cfg.hideTekkenPower && (cfg.targetPower == 1 || cfg.targetPower == 3),
        enabled && cfg.hideTekkenPower && (cfg.targetPower == 2 || cfg.targetPower == 3)
    };
    const bool restoreRanksSide[2] = {
        allowRestore && !hideRanksSide[0] && (((g_everHidFlags & HF_RanksL) != 0) || (g_appliedEnabled && g_appliedCfg.hidePlayerRanks && (g_appliedCfg.targetRanks == 1 || g_appliedCfg.targetRanks == 3))),
        allowRestore && !hideRanksSide[1] && (((g_everHidFlags & HF_RanksR) != 0) || (g_appliedEnabled && g_appliedCfg.hidePlayerRanks && (g_appliedCfg.targetRanks == 2 || g_appliedCfg.targetRanks == 3)))
    };
    const bool restorePowerSide[2] = {
        allowRestore && !hidePowerSide[0] && (((g_everHidFlags & HF_PowerL) != 0) || (g_appliedEnabled && g_appliedCfg.hideTekkenPower && (g_appliedCfg.targetPower == 1 || g_appliedCfg.targetPower == 3))),
        allowRestore && !hidePowerSide[1] && (((g_everHidFlags & HF_PowerR) != 0) || (g_appliedEnabled && g_appliedCfg.hideTekkenPower && (g_appliedCfg.targetPower == 2 || g_appliedCfg.targetPower == 3)))
    };
    const bool hideTopStatsSide[2] = {
        enabled && cfg.hideTopStats && (cfg.targetTopStats == 1 || cfg.targetTopStats == 3),
        enabled && cfg.hideTopStats && (cfg.targetTopStats == 2 || cfg.targetTopStats == 3)
    };
    const bool restoreTopStatsSide[2] = {
        allowRestore && !hideTopStatsSide[0] && (((g_everHidFlags & HF_TopStatsL) != 0) || (g_appliedEnabled && g_appliedCfg.hideTopStats && (g_appliedCfg.targetTopStats == 1 || g_appliedCfg.targetTopStats == 3))),
        allowRestore && !hideTopStatsSide[1] && (((g_everHidFlags & HF_TopStatsR) != 0) || (g_appliedEnabled && g_appliedCfg.hideTopStats && (g_appliedCfg.targetTopStats == 2 || g_appliedCfg.targetTopStats == 3)))
    };
    const bool needTopStats = hideTopStatsSide[0] || hideTopStatsSide[1] || restoreTopStatsSide[0] || restoreTopStatsSide[1];
    const bool needNames = hideNamesSide[0] || hideNamesSide[1] || restoreNames;

    if (!needNames &&
        !hideRanksSide[0] && !hideRanksSide[1] && !restoreRanksSide[0] && !restoreRanksSide[1] &&
        !hidePowerSide[0] && !hidePowerSide[1] && !restorePowerSide[0] && !restorePowerSide[1] &&
        !needTopStats) {
        return;
    }

    if ((hideNamesSide[0] || hideNamesSide[1]) && !g_autoCharScanDone.load(std::memory_order_relaxed)) {
        AutoPopulateCharacterCodesOnGameThread(false);
    }

    auto& savedVis = g_makuaiSavedVis[makuaiKey];

    SDK::UObject* infoL = nullptr;
    SDK::UObject* infoR = nullptr;
    SDK::UObject* charNameL = nullptr;
    SDK::UObject* charNameR = nullptr;
    std::vector<SDK::UObject*> rnkChildren;
    std::vector<SDK::UObject*> powerChildren;
    std::vector<SDK::UObject*> playerIdChildren;
    std::vector<SDK::UObject*> topStatsChildren;

    const int32_t total = g_gobjects->Num();
    for (int32_t i = 0; i < total; ++i) {
        SDK::UObject* obj = g_gobjects->GetByIndex(i);
        if (!IsLikelyValidPtr(obj) || !IsLikelyValidPtr(obj->Class) || obj->IsDefaultObject()) continue;

        if (ObjNameEquals(obj, "WBP_UI_PlayerInfo_L")) {
            if (obj->IsA(g_widgetClass) && HasAncestorObjectFast(obj, makuai)) infoL = obj;
        }
        else if (ObjNameEquals(obj, "WBP_UI_PlayerInfo_R")) {
            if (obj->IsA(g_widgetClass) && HasAncestorObjectFast(obj, makuai)) infoR = obj;
        }
        else if (needNames && ObjNameEquals(obj, "Rep_T_UI_Makuai_Character_Name_L")) {
            if (obj->IsA(g_widgetClass) && HasAncestorObjectFast(obj, makuai)) charNameL = obj;
        }
        else if (needNames && ObjNameEquals(obj, "Rep_T_UI_Makuai_Character_Name_R")) {
            if (obj->IsA(g_widgetClass) && HasAncestorObjectFast(obj, makuai)) charNameR = obj;
        }
        else if (ObjNameEquals(obj, "Rep_T_UI_CMN_RNK_S")) {
            if (obj->IsA(g_widgetClass) && HasAncestorObjectFast(obj, makuai)) rnkChildren.push_back(obj);
        }
        else if (ObjNameEquals(obj, "BG_TekkenPower") || ObjNameEquals(obj, "TB_TekkenPower") || ObjNameEquals(obj, "TB_TekkenPower_data")) {
            if (obj->IsA(g_widgetClass) && HasAncestorObjectFast(obj, makuai)) powerChildren.push_back(obj);
        }
        else if (needNames && ObjNameEquals(obj, "TB_PlayerID")) {
            if (obj->IsA(g_widgetClass) && HasAncestorObjectFast(obj, makuai)) playerIdChildren.push_back(obj);
        }
        else if (needTopStats && (ObjNameEquals(obj, "TB_TopStats") ||
            ObjNameStartsWith(obj, "WBP_UI_Makuai_PlayerInfo_Stats"))) {
            if (obj->IsA(g_widgetClass) && HasAncestorObjectFast(obj, makuai)) topStatsChildren.push_back(obj);
        }
    }

    SDK::UObject* infos[2] = { infoL, infoR };
    SDK::UObject* charNames[2] = { charNameL, charNameR };

    for (int side = 0; side < 2; ++side) {
        SDK::UObject* info = infos[side];
        if (!info) continue;

        if (hideRanksSide[side] || restoreRanksSide[side]) {
            if (hideRanksSide[side]) g_everHidFlags |= (side == 0 ? HF_RanksL : HF_RanksR);
            for (SDK::UObject* child : rnkChildren) {
                if (!HasAncestorObjectFast(child, info)) continue;
                if (hideRanksSide[side]) HideWidgetPreservingOrigVis(child, savedVis);
                else RestoreWidgetOrigVis(child, savedVis);
            }
        }
        if (hidePowerSide[side] || restorePowerSide[side]) {
            if (hidePowerSide[side]) g_everHidFlags |= (side == 0 ? HF_PowerL : HF_PowerR);
            for (SDK::UObject* child : powerChildren) {
                if (!HasAncestorObjectFast(child, info)) continue;
                if (hidePowerSide[side]) HideWidgetPreservingOrigVis(child, savedVis);
                else RestoreWidgetOrigVis(child, savedVis);
            }
        }
        if (hideTopStatsSide[side] || restoreTopStatsSide[side]) {
            if (hideTopStatsSide[side]) g_everHidFlags |= (side == 0 ? HF_TopStatsL : HF_TopStatsR);
            for (SDK::UObject* child : topStatsChildren) {
                if (!HasAncestorObjectFast(child, info)) continue;
                if (hideTopStatsSide[side]) {
                    SetWidgetOpacity(child, 0.0f);
                    HideWidgetPreservingOrigVis(child, savedVis);
                }
                else {
                    SetWidgetOpacity(child, 1.0f);
                    RestoreWidgetOrigVis(child, savedVis);
                }
            }
        }

        if (needNames) {
            uint8_t& activeMask = g_makuaiHideNameSideActive[makuaiKey];
            const uint8_t sideBit = static_cast<uint8_t>(1u << side);
            const size_t sIdx = static_cast<size_t>(side);

            if (hideNamesSide[side] && charNames[side]) {
                g_everHidFlags |= (side == 0 ? HF_HideNameL : HF_HideNameR);
                if ((activeMask & sideBit) == 0) {
                    if (g_capturedMakuaiName[makuaiKey][sIdx].empty()) {
                        for (SDK::UObject* child : playerIdChildren) {
                            if (!HasAncestorObjectFast(child, info)) continue;
                            const std::string curText = ReadTextBlockUtf8(child);
                            if (!curText.empty()) {
                                g_capturedMakuaiName[makuaiKey][sIdx] = curText;
                                break;
                            }
                        }
                    }
                    activeMask |= sideBit;
                }

                const std::string code = GetCharCodeFromImageWidget(charNames[side]);
                if (!code.empty()) g_lastMatchCharCodes[sIdx] = code;
                const std::string replacementName = LookupCharacterName(code);
                const std::string fallbackTextId = (replacementName == "???") ? LookupCharacterTextId(code) : "";

                for (SDK::UObject* child : playerIdChildren) {
                    if (!HasAncestorObjectFast(child, info)) continue;
                    if (replacementName != "???") {
                        InvokeSetRawText(child, replacementName, true);
                    }
                    else if (!fallbackTextId.empty()) {
                        InvokeSetTextID(child, fallbackTextId);
                    }
                    else {
                        InvokeSetRawText(child, "???", true);
                    }
                }
            }
            else if (allowRestore && (activeMask & sideBit) != 0) {
                const auto nameIt = g_capturedMakuaiName.find(makuaiKey);
                if (nameIt != g_capturedMakuaiName.end() && !nameIt->second[sIdx].empty()) {
                    for (SDK::UObject* child : playerIdChildren) {
                        if (!HasAncestorObjectFast(child, info)) continue;
                        InvokeSetRawText(child, nameIt->second[sIdx], true);
                    }
                }
                activeMask &= static_cast<uint8_t>(~sideBit);
            }
        }
    }

    const auto maskIt = g_makuaiHideNameSideActive.find(makuaiKey);
    if (maskIt != g_makuaiHideNameSideActive.end() && maskIt->second == 0) {
        g_makuaiHideNameSideActive.erase(maskIt);
    }
}

struct ResultNewPlayerState {
    int32_t ownerSide = 0; // 0 = Left (P1), 1 = Right (P2)
    bool ownerSideKnown = false;
    std::array<std::string, 2> origName{};   // [0] = Owner (true), [1] = Opponent (false)
    std::array<std::string, 2> charCode{};   // [0] = Owner (true), [1] = Opponent (false)
    std::array<CachedObjRef, 2> iconTex{};   // [0] = Owner (true), [1] = Opponent (false)
    std::array<bool, 2> hasGhost{ false, false };
    std::array<bool, 2> origGhost{ false, false };
    uint8_t hiddenSlotMask = 0;              // bit 0 = Owner hidden, bit 1 = Opponent hidden
};

static std::unordered_map<uintptr_t, ResultNewPlayerState> g_resultNewPlayerState;
static CachedObjRef g_cachedResultNewSetPlayerNameFunc{};
static CachedObjRef g_cachedResultNewSetIsGhostFunc{};

static std::string ExtractCharCodeFromTextureObj(const SDK::UObject* texObj) {
    if (!IsLikelyValidPtr(texObj)) return {};
    const std::string texName = GetObjName(texObj);
    if (texName.size() < 3) return {};

    const std::string tail = ToLowerAscii(texName.substr(texName.size() - 3));
    if (LookupCharacterName(tail) != "???") return tail;

    size_t end = texName.size();
    while (end > 0) {
        const size_t us = texName.find_last_of('_', end - 1);
        const size_t start = (us == std::string::npos) ? 0 : (us + 1);
        if (end - start == 3) {
            const std::string tok = ToLowerAscii(texName.substr(start, 3));
            if (LookupCharacterName(tok) != "???") return tok;
        }
        if (us == std::string::npos) break;
        end = us;
    }
    return tail;
}

static void InvokeResultNewSetPlayerName(SDK::UObject* result, SDK::UFunction* fn, bool owner, const std::string& utf8Name) {
    if (!IsLikelyValidPtr(result) || !IsLikelyValidPtr(fn) || !oProcessEvent) return;
    std::wstring wide;
    if (!utf8Name.empty()) {
        wide = Utf8ToWide(utf8Name);
        if (wide.empty()) return;
    }

    struct ResultNewSetPlayerNameParams {
        bool Owner;
        uint8_t Pad_1[7]{};
        SDK::FString player_name;
        uint8_t ExtraPad[0x20]{};
    } params{};
    params.Owner = owner;
    params.player_name = SDK::FString(wide.c_str());
    oProcessEvent(result, fn, &params);
}

static void InvokeResultNewSetIsGhost(SDK::UObject* result, SDK::UFunction* fn, bool isOwner, bool isGhost) {
    if (!IsLikelyValidPtr(result) || !IsLikelyValidPtr(fn) || !oProcessEvent) return;
    struct ResultNewSetIsGhostParams {
        bool is_owner;
        bool is_ghost;
        uint8_t ExtraPad[0x20]{};
    } params{};
    params.is_owner = isOwner;
    params.is_ghost = isGhost;
    oProcessEvent(result, fn, &params);
}

static void ApplyResultNewOnGameThread(const CachedObjRef& resultRef, bool allowRestore) {
    if (!g_gobjects || !g_widgetClass || !IsCachedRefLive(resultRef) || IsArchetypeOrCDOFast(resultRef.ptr)) return;
    SDK::UObject* result = resultRef.ptr;

    const bool enabled = g_modEnabled.load(std::memory_order_relaxed);
    if (!enabled && !allowRestore) return;

    TranquilityConfig cfg{};
    {
        std::lock_guard<std::mutex> lock(g_cfgMutex);
        cfg = g_cfg;
    }

    const bool hideRankPoints = enabled && cfg.hideRankPoints;
    const bool restoreRankPoints = allowRestore && !hideRankPoints &&
        (((g_everHidFlags & HF_RankPoints) != 0) || (g_appliedEnabled && g_appliedCfg.hideRankPoints));

    if (hideRankPoints || restoreRankPoints) {
        SDK::UObject* bonusMenuRP = nullptr;
        const int32_t total = g_gobjects->Num();
        for (int32_t i = 0; i < total; ++i) {
            SDK::UObject* obj = g_gobjects->GetByIndex(i);
            if (!IsLikelyValidPtr(obj) || !IsLikelyValidPtr(obj->Class) || obj->IsDefaultObject()) continue;

            if (ObjNameEquals(obj, "WBP_UI_Result_BonusMenu_RP")) {
                if (obj->IsA(g_widgetClass) && HasAncestorObjectFast(obj, result)) {
                    bonusMenuRP = obj;
                    break;
                }
            }
        }

        if (bonusMenuRP) {
            if (hideRankPoints) {
                g_everHidFlags |= HF_RankPoints;
                g_cachedResultBonusRP = MakeCachedObjRef(bonusMenuRP);
                SetWidgetOpacity(bonusMenuRP, 0.0f);
                HideWidgetPreservingOrigVis(bonusMenuRP, g_resultNewSavedVis);
            }
            else if (restoreRankPoints) {
                g_cachedResultBonusRP.Clear();
                SetWidgetOpacity(bonusMenuRP, 1.0f);
                RestoreWidgetOrigVis(bonusMenuRP, g_resultNewSavedVis);
            }
        }
    }

    const auto resultKey = reinterpret_cast<uintptr_t>(result);
    const auto stIt = g_resultNewPlayerState.find(resultKey);
    if (stIt == g_resultNewPlayerState.end()) return;

    ResultNewPlayerState& st = stIt->second;
    const bool hideNamesSide[2] = {
        enabled && cfg.hidePlayerNames && (cfg.targetPlayer == 1 || cfg.targetPlayer == 3),
        enabled && cfg.hidePlayerNames && (cfg.targetPlayer == 2 || cfg.targetPlayer == 3)
    };
    const bool needAnyNameWork = hideNamesSide[0] || hideNamesSide[1] || (st.hiddenSlotMask != 0);
    if (!needAnyNameWork) return;

    if ((hideNamesSide[0] || hideNamesSide[1]) && !g_autoCharScanDone.load(std::memory_order_relaxed)) {
        AutoPopulateCharacterCodesOnGameThread(false);
    }

    SDK::UFunction* setNameFn = IsCachedRefLive(g_cachedResultNewSetPlayerNameFunc)
        ? static_cast<SDK::UFunction*>(g_cachedResultNewSetPlayerNameFunc.ptr)
        : g_resultNewSetPlayerNameFunc;
    if (!setNameFn) {
        setNameFn = FindFunctionForObject(result, "SetPlayerName");
        if (setNameFn) g_cachedResultNewSetPlayerNameFunc = MakeCachedObjRef(setNameFn);
    }

    SDK::UFunction* setGhostFn = IsCachedRefLive(g_cachedResultNewSetIsGhostFunc)
        ? static_cast<SDK::UFunction*>(g_cachedResultNewSetIsGhostFunc.ptr)
        : g_resultNewSetIsGhostFunc;
    if (!setGhostFn) {
        setGhostFn = FindFunctionForObject(result, "SetIsGhost");
        if (setGhostFn) g_cachedResultNewSetIsGhostFunc = MakeCachedObjRef(setGhostFn);
    }

    for (int slot = 0; slot < 2; ++slot) {
        const bool owner = (slot == 0);
        const int side = owner ? st.ownerSide : (1 - st.ownerSide);
        const size_t sIdx = static_cast<size_t>(slot);
        const uint8_t slotBit = static_cast<uint8_t>(1u << slot);

        if (hideNamesSide[side]) {
            g_everHidFlags |= (side == 0 ? HF_HideNameL : HF_HideNameR);
            if (!st.origName[sIdx].empty()) {
                if (IsCachedRefLive(st.iconTex[sIdx])) {
                    const std::string freshCode = ExtractCharCodeFromTextureObj(st.iconTex[sIdx].ptr);
                    if (!freshCode.empty()) st.charCode[sIdx] = freshCode;
                }
                const std::string& code = !st.charCode[sIdx].empty()
                    ? st.charCode[sIdx]
                    : g_lastMatchCharCodes[static_cast<size_t>(side)];
                const std::string replacement = LookupCharacterName(code);

                if (setNameFn) {
                    InvokeResultNewSetPlayerName(result, setNameFn, owner, replacement);
                }
                st.hiddenSlotMask |= slotBit;
            }
            if (setGhostFn && st.hasGhost[sIdx] && st.origGhost[sIdx]) {
                InvokeResultNewSetIsGhost(result, setGhostFn, owner, false);
                st.hiddenSlotMask |= slotBit;
            }
        }
        else if ((st.hiddenSlotMask & slotBit) != 0) {
            if (setNameFn && !st.origName[sIdx].empty()) {
                InvokeResultNewSetPlayerName(result, setNameFn, owner, st.origName[sIdx]);
            }
            if (setGhostFn && st.hasGhost[sIdx]) {
                InvokeResultNewSetIsGhost(result, setGhostFn, owner, st.origGhost[sIdx]);
            }
            st.hiddenSlotMask &= static_cast<uint8_t>(~slotBit);
        }
    }
}

enum ScreenClassTag : uint8_t {
    SC_Other = 0,
    SC_HudPlayer,
    SC_HudRoot,
    SC_BattleResultRank,
    SC_BattleResult,
    SC_AppearStage,
    SC_Makuai,
    SC_ResultNew,
    SC_MainMenu,
    SC_PlayerMatchRoom,
    SC_PlayerMatchList,
    SC_SessionList,
    SC_CharSelect
};

struct ScreenClassSlot {
    SDK::UClass* cls = nullptr;
    uint8_t tag = SC_Other;
};

static ScreenClassSlot g_screenClassCache[1024]{};

static inline uint8_t ClassifyScreenClass(SDK::UObject* obj) {
    SDK::UClass* cls = obj->Class;
    const uint32_t slot = static_cast<uint32_t>((reinterpret_cast<uintptr_t>(cls) * 11400714819323198485ull) >> 54);
    if (g_screenClassCache[slot].cls == cls) {
        return g_screenClassCache[slot].tag;
    }

    uint8_t tag = SC_Other;
    if (ObjNameStartsWith(cls, "WBP_UI_")) {
        if (ObjNameStartsWith(cls, "WBP_UI_HUD_Player")) tag = SC_HudPlayer;
        else if (ObjNameEquals(cls, "WBP_UI_HUD_S2_C") || ObjNameEquals(cls, "WBP_UI_HUD_C")) tag = SC_HudRoot;
        else if (ObjNameEquals(cls, "WBP_UI_CharSelect_C")) tag = SC_CharSelect;
        else if (g_battleResultRankClass && obj->IsA(g_battleResultRankClass)) tag = SC_BattleResultRank;
        else if (g_battleResultClass && obj->IsA(g_battleResultClass)) tag = SC_BattleResult;
        else if (g_appearStageClass && obj->IsA(g_appearStageClass)) tag = SC_AppearStage;
        else if (g_makuaiClass && obj->IsA(g_makuaiClass)) tag = SC_Makuai;
        else if (g_resultNewClass && obj->IsA(g_resultNewClass)) tag = SC_ResultNew;
    }
    if (tag == SC_Other) {
        if (g_mainMenuClass && obj->IsA(g_mainMenuClass)) tag = SC_MainMenu;
        else if (g_playerMatchRoomClass && obj->IsA(g_playerMatchRoomClass)) tag = SC_PlayerMatchRoom;
        else if (g_playerMatchListClass && obj->IsA(g_playerMatchListClass)) tag = SC_PlayerMatchList;
        else if (g_sessionListClass && obj->IsA(g_sessionListClass)) tag = SC_SessionList;
        else if (g_charSelectClass && obj->IsA(g_charSelectClass)) tag = SC_CharSelect;
    }
    g_screenClassCache[slot].cls = cls;
    g_screenClassCache[slot].tag = tag;
    return tag;
}

static uint32_t FindMenuRankScreenFlagFast(const SDK::UObject* obj) {
    if (!obj) return HF_None;
    const SDK::UObject* cur = obj->Outer;
    for (int d = 0; d < 24 && IsLikelyValidPtr(cur); ++d) {
        if (IsLikelyValidPtr(cur->Class) && !cur->IsDefaultObject()) {
            const uint8_t sc = ClassifyScreenClass(const_cast<SDK::UObject*>(cur));
            if (sc == SC_MainMenu) return HF_MainMenuRank;
            if (sc == SC_PlayerMatchRoom || sc == SC_PlayerMatchList) return HF_PlayerMatchRank;
            if (sc == SC_SessionList) return HF_SessionListRank;
            if (sc == SC_CharSelect) return HF_CharSelectRank;
        }
        cur = cur->Outer;
    }
    return HF_None;
}

struct CachedSessionRow {
    bool scanned = false;
    std::vector<CachedObjRef> images;
};

static std::unordered_map<uintptr_t, CachedSessionRow> g_sessionRowRankImages;

static void HideAndCacheMenuRankWidget(SDK::UObject* imgObj, uint32_t screenFlag) {
    if (!IsLikelyValidPtr(imgObj)) return;
    g_everHidFlags |= screenFlag;
    const auto key = reinterpret_cast<uintptr_t>(imgObj);
    auto& entry = g_cachedMenuRankHides[key];
    entry.ref = MakeCachedObjRef(imgObj);
    entry.flagBit = screenFlag;
    entry.currentlyHidden = true;
    SetWidgetOpacity(imgObj, 0.0f);
    HideWidgetPreservingOrigVis(imgObj, g_menuRankSavedVis);
}

static void HideSessionRowRankImagesFast(SDK::UObject* rowObj) {
    if (!IsLikelyValidPtr(rowObj) || !g_gobjects || !g_imageClass) return;
    const auto rowKey = reinterpret_cast<uintptr_t>(rowObj);
    auto it = g_sessionRowRankImages.find(rowKey);
    if (it != g_sessionRowRankImages.end() && it->second.scanned && !it->second.images.empty()) {
        bool allLive = true;
        for (const auto& ref : it->second.images) {
            if (!IsCachedRefLive(ref)) {
                allLive = false;
                break;
            }
            HideAndCacheMenuRankWidget(ref.ptr, HF_SessionListRank);
        }
        if (allLive) return;
        it->second.images.clear();
        it->second.scanned = false;
    }

    // One-time synchronous scan per pooled UListView row widget so newly bound/wrapped rows
    // hide their rank UImage on the exact same frame before Slate renders (zero flash),
    // while subsequent scrolls/wraps on that pooled row hit the O(1) cache above.
    auto& entry = g_sessionRowRankImages[rowKey];
    entry.images.clear();
    const int32_t total = g_gobjects->Num();
    for (int32_t i = 0; i < total; ++i) {
        SDK::UObject* obj = g_gobjects->GetByIndex(i);
        if (!IsLikelyValidPtr(obj) || !IsLikelyValidPtr(obj->Class) || obj->IsDefaultObject()) continue;
        if (obj->Class != g_imageClass && !obj->IsA(g_imageClass)) continue;
        if (IsArchetypeOrCDOFast(obj)) continue;
        if (!HasAncestorObjectFast(obj, rowObj, 8)) continue;
        if (IsMenuRankImageWidget(obj)) {
            entry.images.push_back(MakeCachedObjRef(obj));
            HideAndCacheMenuRankWidget(obj, HF_SessionListRank);
        }
    }
    entry.scanned = !entry.images.empty();
}

static void HideMenuRanksUnderScreenFast(SDK::UObject* screenObj, uint32_t screenFlag) {
    if (!IsLikelyValidPtr(screenObj) || !g_gobjects || !g_imageClass) return;
    const int32_t total = g_gobjects->Num();
    for (int32_t i = 0; i < total; ++i) {
        SDK::UObject* obj = g_gobjects->GetByIndex(i);
        if (!IsLikelyValidPtr(obj) || !IsLikelyValidPtr(obj->Class) || obj->IsDefaultObject()) continue;
        if (!obj->IsA(g_imageClass) || IsArchetypeOrCDOFast(obj)) continue;
        if (!HasAncestorObjectFast(obj, screenObj, 24)) continue;
        if (IsMenuRankImageWidget(obj)) {
            HideAndCacheMenuRankWidget(obj, screenFlag);
        }
    }
}

static bool IsGoDPromotionSoundAsset(const SDK::UObject* obj) {
    if (!g_akAudioEventClass || !IsLiveUObjectFast(obj) || obj->IsDefaultObject()) return false;
    if (!obj->IsA(g_akAudioEventClass)) return false;
    if (!ObjNameStartsWith(obj, "Play_SE_UI_Promotion_Hakaishin_")) return false;

    return ObjNameEquals(obj, "Play_SE_UI_Promotion_Hakaishin_01") ||
        ObjNameEquals(obj, "Play_SE_UI_Promotion_Hakaishin_02") ||
        ObjNameEquals(obj, "Play_SE_UI_Promotion_Hakaishin_03") ||
        ObjNameEquals(obj, "Play_SE_UI_Promotion_Hakaishin_04") ||
        ObjNameEquals(obj, "Play_SE_UI_Promotion_Hakaishin_05") ||
        ObjNameEquals(obj, "Play_SE_UI_Promotion_Hakaishin_06") ||
        ObjNameEquals(obj, "Play_SE_UI_Promotion_Hakaishin_07") ||
        ObjNameEquals(obj, "Play_SE_UI_Promotion_Hakaishin_Ouroboros");
}

static bool IsGoDPromotionSoundName(const std::string& name) {
    if (name.find("Play_SE_UI_Promotion_Hakaishin_") == std::string::npos) return false;
    return name == "Play_SE_UI_Promotion_Hakaishin_01" ||
        name == "Play_SE_UI_Promotion_Hakaishin_02" ||
        name == "Play_SE_UI_Promotion_Hakaishin_03" ||
        name == "Play_SE_UI_Promotion_Hakaishin_04" ||
        name == "Play_SE_UI_Promotion_Hakaishin_05" ||
        name == "Play_SE_UI_Promotion_Hakaishin_06" ||
        name == "Play_SE_UI_Promotion_Hakaishin_07" ||
        name == "Play_SE_UI_Promotion_Hakaishin_Ouroboros";
}

static bool IsRankGaugeSoundAsset(const SDK::UObject* obj) {
    if (!g_akAudioEventClass || !IsLiveUObjectFast(obj) || obj->IsDefaultObject()) return false;
    if (!obj->IsA(g_akAudioEventClass)) return false;
    if (!ObjNameStartsWith(obj, "Play_SE_Sys_RankGauge_")) return false;

    return ObjNameEquals(obj, "Play_SE_Sys_RankGauge_Add_lp");
}

static bool IsRankGaugeSoundName(const std::string& name) {
    return name == "Play_SE_Sys_RankGauge_Add_lp";
}

// Safe Wwise muting via UE5's UAkAudioType::UnloadData / LoadData (zero raw-offset TMap mutation)
static std::unordered_map<uintptr_t, CachedObjRef> g_mutedGoDPromoEvents;
static std::unordered_map<uintptr_t, CachedObjRef> g_mutedRankGaugeEvents;

static void MuteAkEventAsset(SDK::UObject* akEvent, std::unordered_map<uintptr_t, CachedObjRef>& mutedMap) {
    if (!IsLiveUObjectFast(akEvent) || !g_akUnloadDataFunc || !oProcessEvent) return;
    const auto key = reinterpret_cast<uintptr_t>(akEvent);
    const auto it = mutedMap.find(key);
    if (it != mutedMap.end() && IsCachedRefLive(it->second)) {
        return;
    }

    struct UnloadDataParams {
        bool bAsync;
        uint8_t ExtraPad[0x1F]{};
    } params{};
    params.bAsync = false;
    CallEngineFunc(akEvent, g_akUnloadDataFunc, &params);
    mutedMap[key] = MakeCachedObjRef(akEvent);
}

static void RestoreAllMutedAkEventAssets(std::unordered_map<uintptr_t, CachedObjRef>& mutedMap) {
    if (mutedMap.empty()) return;
    if (g_akLoadDataFunc && oProcessEvent) {
        for (const auto& kv : mutedMap) {
            if (!IsCachedRefLive(kv.second)) continue;
            uint8_t emptyParams[0x20]{};
            CallEngineFunc(kv.second.ptr, g_akLoadDataFunc, emptyParams);
        }
    }
    mutedMap.clear();
}

// Combined single-pass GObjects sweep for Battle HUD + Match Screens
static void RunCombinedSweepOnGameThread(bool hideOnlyPass) {
    if (!g_gobjects || !g_widgetClass || !oProcessEvent) return;

    if (!hideOnlyPass) {
        std::memset(g_screenClassCache, 0, sizeof(g_screenClassCache));
    }

    const bool enabled = g_modEnabled.load(std::memory_order_relaxed);
    TranquilityConfig cfg{};
    {
        std::lock_guard<std::mutex> lock(g_cfgMutex);
        cfg = g_cfg;
    }

    const bool hideWinsL = enabled && cfg.hideWinStreaks && (cfg.targetWins == 1 || cfg.targetWins == 3);
    const bool hideWinsR = enabled && cfg.hideWinStreaks && (cfg.targetWins == 2 || cfg.targetWins == 3);
    const bool hidePowerL = enabled && cfg.hideTekkenPower && (cfg.targetPower == 1 || cfg.targetPower == 3);
    const bool hidePowerR = enabled && cfg.hideTekkenPower && (cfg.targetPower == 2 || cfg.targetPower == 3);
    const bool hideTopStatsL = enabled && cfg.hideTopStats && (cfg.targetTopStats == 1 || cfg.targetTopStats == 3);
    const bool hideTopStatsR = enabled && cfg.hideTopStats && (cfg.targetTopStats == 2 || cfg.targetTopStats == 3);
    const bool hideRanksL = enabled && cfg.hidePlayerRanks && (cfg.targetRanks == 1 || cfg.targetRanks == 3);
    const bool hideRanksR = enabled && cfg.hidePlayerRanks && (cfg.targetRanks == 2 || cfg.targetRanks == 3);
    const bool hideMainMenuRank = enabled && cfg.hidePlayerRanks && cfg.hideMainMenuRank;
    const bool hidePlayerMatchRank = enabled && cfg.hidePlayerRanks && cfg.hidePlayerMatchRank;
    const bool hideSessionListRank = enabled && cfg.hidePlayerRanks && cfg.hideSessionListRank;
    const bool hideCharSelectRank = enabled && cfg.hidePlayerRanks;
    const bool hideRankChanceL = enabled && cfg.hideRankChanceHud && (cfg.targetRankChanceHud == 1 || cfg.targetRankChanceHud == 3);
    const bool hideRankChanceR = enabled && cfg.hideRankChanceHud && (cfg.targetRankChanceHud == 2 || cfg.targetRankChanceHud == 3);
    const bool hidePanelL = enabled && cfg.hidePlayerPanels && (cfg.targetPanel == 1 || cfg.targetPanel == 3);
    const bool hidePanelR = enabled && cfg.hidePlayerPanels && (cfg.targetPanel == 2 || cfg.targetPanel == 3);
    const bool hideNamesOn = enabled && cfg.hidePlayerNames;
    const bool wantHideNameSide[2] = {
        hideNamesOn && (cfg.targetPlayer == 1 || cfg.targetPlayer == 3),
        hideNamesOn && (cfg.targetPlayer == 2 || cfg.targetPlayer == 3)
    };
    const bool hideProg = enabled && cfg.hideProgressBar;
    const bool hidePromo = enabled && cfg.hideRankPromotions;
    const bool hidePrompts = enabled && cfg.hideRankPrompts;
    const bool hideRankPoints = enabled && cfg.hideRankPoints;
    const bool hideInitialRank = enabled && cfg.hideInitialRankPopup;

    if (!hideOnlyPass && !hideInitialRank && g_lastInitialRank.IsSet()) {
        if (IsCachedRefLive(g_lastInitialRank)) {
            SetWidgetOpacity(g_lastInitialRank.ptr, 1.0f);
        }
        g_lastInitialRank.Clear();
        g_initialRankOkId = 0;
        g_initialRankFired = false;
        g_initialRankRetried = false;
    }

    const uint32_t curActiveFlags =
        (hideWinsL ? HF_WinsL : 0u) | (hideWinsR ? HF_WinsR : 0u) |
        (hidePowerL ? HF_PowerL : 0u) | (hidePowerR ? HF_PowerR : 0u) |
        (hideTopStatsL ? HF_TopStatsL : 0u) | (hideTopStatsR ? HF_TopStatsR : 0u) |
        (hideRanksL ? HF_RanksL : 0u) | (hideRanksR ? HF_RanksR : 0u) |
        (hideMainMenuRank ? HF_MainMenuRank : 0u) |
        (hidePlayerMatchRank ? HF_PlayerMatchRank : 0u) |
        (hideSessionListRank ? HF_SessionListRank : 0u) |
        (hideCharSelectRank ? HF_CharSelectRank : 0u) |
        (hideRankChanceL ? HF_RankChanceL : 0u) | (hideRankChanceR ? HF_RankChanceR : 0u) |
        (hidePanelL ? HF_PanelL : 0u) | (hidePanelR ? HF_PanelR : 0u) |
        (wantHideNameSide[0] ? HF_HideNameL : 0u) | (wantHideNameSide[1] ? HF_HideNameR : 0u) |
        (hideProg ? HF_ProgressBar : 0u) | (hidePromo ? HF_RankPromotions : 0u) |
        (hidePrompts ? HF_RankPrompts : 0u) | (hideRankPoints ? HF_RankPoints : 0u) |
        (hideInitialRank ? HF_InitialRank : 0u);

    const uint32_t everHid = g_everHidFlags;
    g_everHidFlags |= curActiveFlags;

    const bool restoreWinsL = !hideOnlyPass && !hideWinsL && (((everHid & HF_WinsL) != 0) || (g_appliedEnabled && g_appliedCfg.hideWinStreaks && (g_appliedCfg.targetWins == 1 || g_appliedCfg.targetWins == 3)));
    const bool restoreWinsR = !hideOnlyPass && !hideWinsR && (((everHid & HF_WinsR) != 0) || (g_appliedEnabled && g_appliedCfg.hideWinStreaks && (g_appliedCfg.targetWins == 2 || g_appliedCfg.targetWins == 3)));
    const bool restorePowerL = !hideOnlyPass && !hidePowerL && (((everHid & HF_PowerL) != 0) || (g_appliedEnabled && g_appliedCfg.hideTekkenPower && (g_appliedCfg.targetPower == 1 || g_appliedCfg.targetPower == 3)));
    const bool restorePowerR = !hideOnlyPass && !hidePowerR && (((everHid & HF_PowerR) != 0) || (g_appliedEnabled && g_appliedCfg.hideTekkenPower && (g_appliedCfg.targetPower == 2 || g_appliedCfg.targetPower == 3)));
    const bool restoreTopStatsL = !hideOnlyPass && !hideTopStatsL &&
        (((everHid & HF_TopStatsL) != 0) || (g_appliedEnabled && g_appliedCfg.hideTopStats && (g_appliedCfg.targetTopStats == 1 || g_appliedCfg.targetTopStats == 3)));
    const bool restoreTopStatsR = !hideOnlyPass && !hideTopStatsR &&
        (((everHid & HF_TopStatsR) != 0) || (g_appliedEnabled && g_appliedCfg.hideTopStats && (g_appliedCfg.targetTopStats == 2 || g_appliedCfg.targetTopStats == 3)));
    const bool restoreRanksL = !hideOnlyPass && !hideRanksL && (((everHid & HF_RanksL) != 0) || (g_appliedEnabled && g_appliedCfg.hidePlayerRanks && (g_appliedCfg.targetRanks == 1 || g_appliedCfg.targetRanks == 3)));
    const bool restoreRanksR = !hideOnlyPass && !hideRanksR && (((everHid & HF_RanksR) != 0) || (g_appliedEnabled && g_appliedCfg.hidePlayerRanks && (g_appliedCfg.targetRanks == 2 || g_appliedCfg.targetRanks == 3)));
    const bool restoreMainMenuRank = !hideOnlyPass && !hideMainMenuRank && (((everHid & HF_MainMenuRank) != 0) || (g_appliedEnabled && g_appliedCfg.hidePlayerRanks && g_appliedCfg.hideMainMenuRank));
    const bool restorePlayerMatchRank = !hideOnlyPass && !hidePlayerMatchRank && (((everHid & HF_PlayerMatchRank) != 0) || (g_appliedEnabled && g_appliedCfg.hidePlayerRanks && g_appliedCfg.hidePlayerMatchRank));
    const bool restoreSessionListRank = !hideOnlyPass && !hideSessionListRank && (((everHid & HF_SessionListRank) != 0) || (g_appliedEnabled && g_appliedCfg.hidePlayerRanks && g_appliedCfg.hideSessionListRank));
    const bool restoreCharSelectRank = !hideOnlyPass && !hideCharSelectRank && (((everHid & HF_CharSelectRank) != 0) || (g_appliedEnabled && g_appliedCfg.hidePlayerRanks));
    const bool restoreRankChanceL = !hideOnlyPass && !hideRankChanceL && (((everHid & HF_RankChanceL) != 0) || (g_appliedEnabled && g_appliedCfg.hideRankChanceHud && (g_appliedCfg.targetRankChanceHud == 1 || g_appliedCfg.targetRankChanceHud == 3)));
    const bool restoreRankChanceR = !hideOnlyPass && !hideRankChanceR && (((everHid & HF_RankChanceR) != 0) || (g_appliedEnabled && g_appliedCfg.hideRankChanceHud && (g_appliedCfg.targetRankChanceHud == 2 || g_appliedCfg.targetRankChanceHud == 3)));
    const bool restorePanelL = !hideOnlyPass && !hidePanelL && (((everHid & HF_PanelL) != 0) || (g_appliedEnabled && g_appliedCfg.hidePlayerPanels && (g_appliedCfg.targetPanel == 1 || g_appliedCfg.targetPanel == 3)));
    const bool restorePanelR = !hideOnlyPass && !hidePanelR && (((everHid & HF_PanelR) != 0) || (g_appliedEnabled && g_appliedCfg.hidePlayerPanels && (g_appliedCfg.targetPanel == 2 || g_appliedCfg.targetPanel == 3)));
    const bool restoreOffsetL = restoreRanksL;
    const bool restoreOffsetR = restoreRanksR;
    const bool restoreProg = !hideOnlyPass && !hideProg && (((everHid & HF_ProgressBar) != 0) || (g_appliedEnabled && g_appliedCfg.hideProgressBar));
    const bool restorePromo = !hideOnlyPass && !hidePromo && (((everHid & HF_RankPromotions) != 0) || (g_appliedEnabled && g_appliedCfg.hideRankPromotions));
    const bool restorePrompts = !hideOnlyPass && !hidePrompts && (((everHid & HF_RankPrompts) != 0) || (g_appliedEnabled && g_appliedCfg.hideRankPrompts));
    const bool restoreRankPoints = !hideOnlyPass && !hideRankPoints && (((everHid & HF_RankPoints) != 0) || (g_appliedEnabled && g_appliedCfg.hideRankPoints));

    const bool needHideNameScan =
        wantHideNameSide[0] || wantHideNameSide[1] || (!hideOnlyPass && !g_hideNameSideActive.empty());

    const bool needMenuRankWork =
        hideMainMenuRank || hidePlayerMatchRank || hideSessionListRank || hideCharSelectRank ||
        restoreMainMenuRank || restorePlayerMatchRank || restoreSessionListRank || restoreCharSelectRank ||
        (!hideOnlyPass && !g_cachedMenuRankHides.empty());
    const uint32_t activeMenuRankMask =
        (hideMainMenuRank ? HF_MainMenuRank : 0u) |
        (hidePlayerMatchRank ? HF_PlayerMatchRank : 0u) |
        (hideSessionListRank ? HF_SessionListRank : 0u) |
        (hideCharSelectRank ? HF_CharSelectRank : 0u);

    const bool needBattleWork =
        hideWinsL || hideWinsR || hidePowerL || hidePowerR || hideRanksL || hideRanksR ||
        hideRankChanceL || hideRankChanceR || restoreRankChanceL || restoreRankChanceR ||
        hidePanelL || hidePanelR || hideRankPoints || needHideNameScan ||
        restoreWinsL || restoreWinsR || restorePowerL || restorePowerR || restoreRanksL || restoreRanksR ||
        restorePanelL || restorePanelR || restoreOffsetL || restoreOffsetR || restoreRankPoints;
    const bool needScreenWork =
        enabled || restoreProg || restorePromo || restorePrompts || restoreRankPoints ||
        restoreRanksL || restoreRanksR || restorePowerL || restorePowerR ||
        restoreTopStatsL || restoreTopStatsR || needMenuRankWork ||
        (!hideOnlyPass && (!g_makuaiHideNameSideActive.empty() || !g_resultNewPlayerState.empty() ||
            !g_mutedGoDPromoEvents.empty() || !g_mutedRankGaugeEvents.empty()));

    if (!needBattleWork && !needScreenWork) {
        if (!hideOnlyPass) {
            g_appliedEnabled = enabled;
            g_appliedCfg = cfg;
            g_everHidFlags = curActiveFlags;
        }
        return;
    }

    struct HudWidgets {
        SDK::UObject* icon[2] = { nullptr, nullptr };
        bool iconExact[2] = { false, false };
        SDK::UObject* name1[2] = { nullptr, nullptr }; // Rep_T_UI_HUD_Character_Name_L / R
        SDK::UObject* name2[2] = { nullptr, nullptr }; // Rep_T_UI_HUD_Character_Name_L2 / R2
        SDK::UObject* namePlate2[2] = { nullptr, nullptr }; // CH_Name_Plate2_L / R
        SDK::UObject* onlineIdText[2] = { nullptr, nullptr }; // TB_OnlIneID_L2 / R2
        SDK::UObject* platformIcon[2] = { nullptr, nullptr }; // Rep_T_UI_CMN_Platform_Lobby_L / R
        SDK::UObject* ghost[2] = { nullptr, nullptr }; // Ghost_Icon_L / Gh_Icon_R
    };
    std::unordered_map<SDK::UObject*, HudWidgets> hudWidgetsByPlayerHud;
    std::unordered_set<uintptr_t> livePlayerHuds;
    std::vector<SDK::UObject*> activePlayerHuds;
    std::vector<SDK::UObject*> foundRankBadges[2];
    std::vector<SDK::UObject*> activeMakuais;
    std::vector<SDK::UObject*> activeResultNews;
    std::unordered_set<uintptr_t> liveMakuai;
    std::unordered_set<uintptr_t> liveResultNew;

    const int32_t total = g_gobjects->Num();

    for (int32_t i = 0; i < total; ++i) {
        SDK::UObject* obj = g_gobjects->GetByIndex(i);
        if (!IsLikelyValidPtr(obj) || !IsLikelyValidPtr(obj->Class) || obj->IsDefaultObject()) continue;

        if (needBattleWork) {
            const uint8_t tag = LookupWidgetNameTag(GetFNameCompIdx(obj->Name));
            if (tag != WT_None) {
                if (obj->IsA(g_widgetClass) && !IsArchetypeOrCDOFast(obj)) {
                    switch (tag) {
                    case WT_WinsL:
                        g_cachedBattleHides.wins[0] = MakeCachedObjRef(obj);
                        if (hideWinsL) {
                            SetWidgetOpacity(obj, 0.0f);
                            HideWidgetPreservingOrigVis(obj, g_battleSavedVis);
                        }
                        else if (restoreWinsL) {
                            SetWidgetOpacity(obj, 1.0f);
                            RestoreWidgetOrigVis(obj, g_battleSavedVis);
                        }
                        break;
                    case WT_WinsR:
                        g_cachedBattleHides.wins[1] = MakeCachedObjRef(obj);
                        if (hideWinsR) {
                            SetWidgetOpacity(obj, 0.0f);
                            HideWidgetPreservingOrigVis(obj, g_battleSavedVis);
                        }
                        else if (restoreWinsR) {
                            SetWidgetOpacity(obj, 1.0f);
                            RestoreWidgetOrigVis(obj, g_battleSavedVis);
                        }
                        break;
                    case WT_PowerL:
                        g_cachedBattleHides.power[0] = MakeCachedObjRef(obj);
                        if (hidePowerL) {
                            SetWidgetOpacity(obj, 0.0f);
                            HideWidgetPreservingOrigVis(obj, g_battleSavedVis);
                        }
                        else if (restorePowerL) {
                            SetWidgetOpacity(obj, 1.0f);
                            RestoreWidgetOrigVis(obj, g_battleSavedVis);
                        }
                        break;
                    case WT_PowerR:
                        g_cachedBattleHides.power[1] = MakeCachedObjRef(obj);
                        if (hidePowerR) {
                            SetWidgetOpacity(obj, 0.0f);
                            HideWidgetPreservingOrigVis(obj, g_battleSavedVis);
                        }
                        else if (restorePowerR) {
                            SetWidgetOpacity(obj, 1.0f);
                            RestoreWidgetOrigVis(obj, g_battleSavedVis);
                        }
                        break;
                    case WT_RnkL:
                        g_cachedBattleHides.rnk[0] = MakeCachedObjRef(obj);
                        if (hideRanksL) {
                            SetWidgetOpacity(obj, 0.0f);
                            HideWidgetPreservingOrigVis(obj, g_battleSavedVis);
                        }
                        else if (restoreRanksL) {
                            SetWidgetOpacity(obj, 1.0f);
                            RestoreWidgetOrigVis(obj, g_battleSavedVis);
                        }
                        break;
                    case WT_RnkR:
                        g_cachedBattleHides.rnk[1] = MakeCachedObjRef(obj);
                        if (hideRanksR) {
                            SetWidgetOpacity(obj, 0.0f);
                            HideWidgetPreservingOrigVis(obj, g_battleSavedVis);
                        }
                        else if (restoreRanksR) {
                            SetWidgetOpacity(obj, 1.0f);
                            RestoreWidgetOrigVis(obj, g_battleSavedVis);
                        }
                        break;
                    case WT_RnkNoticeL:
                        AddUniqueCachedRef(g_cachedBattleHides.rnkNotice[0], obj);
                        if (hideRankChanceL) {
                            SetWidgetOpacity(obj, 0.0f);
                            HideWidgetPreservingOrigVis(obj, g_battleSavedVis);
                        }
                        else if (restoreRankChanceL) {
                            SetWidgetOpacity(obj, 1.0f);
                            RestoreWidgetOrigVis(obj, g_battleSavedVis);
                        }
                        break;
                    case WT_RnkNoticeR:
                        AddUniqueCachedRef(g_cachedBattleHides.rnkNotice[1], obj);
                        if (hideRankChanceR) {
                            SetWidgetOpacity(obj, 0.0f);
                            HideWidgetPreservingOrigVis(obj, g_battleSavedVis);
                        }
                        else if (restoreRankChanceR) {
                            SetWidgetOpacity(obj, 1.0f);
                            RestoreWidgetOrigVis(obj, g_battleSavedVis);
                        }
                        break;
                    case WT_RnkBadgeL:
                        if (FindPlayerHudAncestorFast(obj)) {
                            AddUniqueCachedRef(g_cachedBattleHides.rnkBadge[0], obj);
                            foundRankBadges[0].push_back(obj);
                            if (restoreRankChanceL) RestoreRankBadgeAura(obj);
                        }
                        break;
                    case WT_RnkBadgeR:
                        if (FindPlayerHudAncestorFast(obj)) {
                            AddUniqueCachedRef(g_cachedBattleHides.rnkBadge[1], obj);
                            foundRankBadges[1].push_back(obj);
                            if (restoreRankChanceR) RestoreRankBadgeAura(obj);
                        }
                        break;
                    case WT_ShogoL:
                        if (FindPlayerHudAncestorFast(obj)) {
                            g_cachedBattleHides.shogo[0] = MakeCachedObjRef(obj);
                            if (hidePanelL) {
                                SetWidgetOpacity(obj, 0.0f);
                                HideWidgetPreservingOrigVis(obj, g_battleSavedVis);
                            }
                            else {
                                if (restorePanelL) {
                                    SetWidgetOpacity(obj, 1.0f);
                                    RestoreWidgetOrigVis(obj, g_battleSavedVis);
                                }
                                if (hideRanksL) {
                                    SetCanvasSlotPosition(obj, kDefaultPanelPosX - static_cast<double>(cfg.panelOffset), kDefaultPanelPosY);
                                }
                                else if (restoreOffsetL) {
                                    SetCanvasSlotPosition(obj, kDefaultPanelPosX, kDefaultPanelPosY);
                                }
                            }
                        }
                        break;
                    case WT_ShogoR:
                        if (FindPlayerHudAncestorFast(obj)) {
                            g_cachedBattleHides.shogo[1] = MakeCachedObjRef(obj);
                            if (hidePanelR) {
                                SetWidgetOpacity(obj, 0.0f);
                                HideWidgetPreservingOrigVis(obj, g_battleSavedVis);
                            }
                            else {
                                if (restorePanelR) {
                                    SetWidgetOpacity(obj, 1.0f);
                                    RestoreWidgetOrigVis(obj, g_battleSavedVis);
                                }
                                if (hideRanksR) {
                                    SetCanvasSlotPosition(obj, -(kDefaultPanelPosX - static_cast<double>(cfg.panelOffset)), kDefaultPanelPosY);
                                }
                                else if (restoreOffsetR) {
                                    SetCanvasSlotPosition(obj, -kDefaultPanelPosX, kDefaultPanelPosY);
                                }
                            }
                        }
                        break;
                    case WT_ResultBonusMenuRP:
                        if (hideRankPoints) {
                            g_cachedResultBonusRP = MakeCachedObjRef(obj);
                            SetWidgetOpacity(obj, 0.0f);
                            HideWidgetPreservingOrigVis(obj, g_resultNewSavedVis);
                        }
                        else if (restoreRankPoints) {
                            g_cachedResultBonusRP.Clear();
                            SetWidgetOpacity(obj, 1.0f);
                            RestoreWidgetOrigVis(obj, g_resultNewSavedVis);
                        }
                        break;
                    default:
                        if (needHideNameScan) {
                            SDK::UObject* ownerHud = FindPlayerHudAncestorFast(obj);
                            if (ownerHud) {
                                livePlayerHuds.insert(reinterpret_cast<uintptr_t>(ownerHud));
                                auto& entry = hudWidgetsByPlayerHud[ownerHud];
                                switch (tag) {
                                case WT_GhostL:
                                    entry.ghost[0] = obj;
                                    if (wantHideNameSide[0]) HideWidgetPreservingOrigVis(obj, g_battleSavedVis);
                                    break;
                                case WT_GhostR:
                                    entry.ghost[1] = obj;
                                    if (wantHideNameSide[1]) HideWidgetPreservingOrigVis(obj, g_battleSavedVis);
                                    break;
                                case WT_Name1L:        entry.name1[0] = obj; break;
                                case WT_Name2L:        entry.name2[0] = obj; break;
                                case WT_Name1R:        entry.name1[1] = obj; break;
                                case WT_Name2R:        entry.name2[1] = obj; break;
                                case WT_NamePlate2L:   entry.namePlate2[0] = obj; break;
                                case WT_NamePlate2R:   entry.namePlate2[1] = obj; break;
                                case WT_OnlineIdTextL: entry.onlineIdText[0] = obj; break;
                                case WT_OnlineIdTextR: entry.onlineIdText[1] = obj; break;
                                case WT_PlatformIconL: entry.platformIcon[0] = obj; break;
                                case WT_PlatformIconR: entry.platformIcon[1] = obj; break;
                                case WT_CharIconL:
                                    if (HasAncestorNamedFast(obj, "WBP_UI_HUD_Char_Icon_1P")) {
                                        entry.icon[0] = obj;
                                        entry.iconExact[0] = true;
                                    }
                                    else if (!entry.iconExact[0] && !HasAncestorNamedFast(obj, "WBP_UI_HUD_Char_Icon_2P")) {
                                        entry.icon[0] = obj;
                                    }
                                    break;
                                case WT_CharIconR:
                                    if (HasAncestorNamedFast(obj, "WBP_UI_HUD_Char_Icon_2P")) {
                                        entry.icon[1] = obj;
                                        entry.iconExact[1] = true;
                                    }
                                    else if (!entry.iconExact[1] && !HasAncestorNamedFast(obj, "WBP_UI_HUD_Char_Icon_1P")) {
                                        entry.icon[1] = obj;
                                    }
                                    break;
                                default:
                                    break;
                                }
                            }
                        }
                        break;
                    }
                }
                continue;
            }
        }

        if (hidePromo && IsGoDPromotionSoundAsset(obj)) {
            MuteAkEventAsset(obj, g_mutedGoDPromoEvents);
            continue;
        }
        if (hideProg && IsRankGaugeSoundAsset(obj)) {
            MuteAkEventAsset(obj, g_mutedRankGaugeEvents);
            continue;
        }

        if (needMenuRankWork && g_imageClass && obj->IsA(g_imageClass) && !IsArchetypeOrCDOFast(obj)) {
            const uint32_t menuRankFlag = FindMenuRankScreenFlagFast(obj);
            if (menuRankFlag != HF_None && IsMenuRankImageWidget(obj)) {
                const auto key = reinterpret_cast<uintptr_t>(obj);
                if ((menuRankFlag & activeMenuRankMask) != 0) {
                    auto& entry = g_cachedMenuRankHides[key];
                    entry.ref = MakeCachedObjRef(obj);
                    entry.flagBit = menuRankFlag;
                    entry.currentlyHidden = true;
                    SetWidgetOpacity(obj, 0.0f);
                    HideWidgetPreservingOrigVis(obj, g_menuRankSavedVis);
                }
                else if (!hideOnlyPass) {
                    const auto it = g_cachedMenuRankHides.find(key);
                    if (it != g_cachedMenuRankHides.end() && it->second.currentlyHidden) {
                        SetWidgetOpacity(obj, 1.0f);
                        RestoreWidgetOrigVis(obj, g_menuRankSavedVis);
                        it->second.currentlyHidden = false;
                    }
                }
                continue;
            }
        }

        const uint8_t scTag = ClassifyScreenClass(obj);
        if (scTag == SC_Other) continue;
        if (IsArchetypeOrCDOFast(obj)) continue;

        if (scTag == SC_HudPlayer) {
            livePlayerHuds.insert(reinterpret_cast<uintptr_t>(obj));
            activePlayerHuds.push_back(obj);
            continue;
        }
        if (!needScreenWork) continue;

        switch (scTag) {
        case SC_BattleResultRank:
            if (hideProg) SetWidgetOpacity(obj, 0.0f);
            else if (restoreProg) SetWidgetOpacity(obj, 1.0f);
            break;
        case SC_BattleResult:
            if (hidePromo) SetWidgetOpacity(obj, 0.0f);
            else if (restorePromo) SetWidgetOpacity(obj, 1.0f);
            break;
        case SC_AppearStage:
            if (hidePrompts) SetWidgetOpacity(obj, 0.0f);
            else if (restorePrompts) SetWidgetOpacity(obj, 1.0f);
            break;
        case SC_Makuai: {
            const auto key = reinterpret_cast<uintptr_t>(obj);
            liveMakuai.insert(key);
            activeMakuais.push_back(obj);
            if (enabled && g_seenMakuai.find(key) == g_seenMakuai.end()) {
                g_seenMakuai.insert(key);
                ScheduleDelayedTask(DelayedTaskKind::ApplyMakuaiEarly, obj, 50);
                ScheduleDelayedTask(DelayedTaskKind::ApplyMakuaiMid, obj, 250);
                ScheduleDelayedTask(DelayedTaskKind::ApplyMakuaiLate, obj, 550);
            }
            break;
        }
        case SC_ResultNew: {
            const auto key = reinterpret_cast<uintptr_t>(obj);
            liveResultNew.insert(key);
            activeResultNews.push_back(obj);
            if (enabled && (cfg.hideRankPoints || cfg.hidePlayerNames) && g_seenResultNew.find(key) == g_seenResultNew.end()) {
                g_seenResultNew.insert(key);
                ScheduleDelayedTask(DelayedTaskKind::ApplyResultNew, obj, 100);
            }
            break;
        }
        default:
            break;
        }
    }

    if (!hidePromo && !g_mutedGoDPromoEvents.empty()) {
        RestoreAllMutedAkEventAssets(g_mutedGoDPromoEvents);
    }
    if (!hideProg && !g_mutedRankGaugeEvents.empty()) {
        RestoreAllMutedAkEventAssets(g_mutedRankGaugeEvents);
    }

    // Apply or restore Hide Player Names per side on each active Battle HUD.
    if (needHideNameScan && !hudWidgetsByPlayerHud.empty()) {
        for (const auto& entry : hudWidgetsByPlayerHud) {
            SDK::UObject* playerHud = entry.first;
            const HudWidgets& widgets = entry.second;
            const auto hudKey = reinterpret_cast<uintptr_t>(playerHud);

            if (g_cachedHudKey != hudKey) {
                g_cachedHudKey = hudKey;
                g_cachedFnTex1 = MakeCachedObjRef(FindFunctionForObject(playerHud, "SetFighterNameTexture"));
                g_cachedFnTex2 = MakeCachedObjRef(FindFunctionForObject(playerHud, "SetFighterNameTexture2"));
                g_cachedFnSetOnlineId = MakeCachedObjRef(FindFunctionForObject(playerHud, "SetOnlineId"));
                g_cachedFnSetPlatformIcon = MakeCachedObjRef(FindFunctionForObject(playerHud, "SetPlatformIcon"));
                g_cachedHudCharTex.clear();
            }

            if (g_cachedFnTex1.IsSet() && !IsCachedRefLive(g_cachedFnTex1)) {
                g_cachedFnTex1 = MakeCachedObjRef(FindFunctionForObject(playerHud, "SetFighterNameTexture"));
            }
            if (g_cachedFnTex2.IsSet() && !IsCachedRefLive(g_cachedFnTex2)) {
                g_cachedFnTex2 = MakeCachedObjRef(FindFunctionForObject(playerHud, "SetFighterNameTexture2"));
            }
            if (g_cachedFnSetOnlineId.IsSet() && !IsCachedRefLive(g_cachedFnSetOnlineId)) {
                g_cachedFnSetOnlineId = MakeCachedObjRef(FindFunctionForObject(playerHud, "SetOnlineId"));
            }
            if (g_cachedFnSetPlatformIcon.IsSet() && !IsCachedRefLive(g_cachedFnSetPlatformIcon)) {
                g_cachedFnSetPlatformIcon = MakeCachedObjRef(FindFunctionForObject(playerHud, "SetPlatformIcon"));
            }

            const std::string codes[2] = {
                widgets.icon[0] ? GetCharCodeFromImageWidget(widgets.icon[0]) : "",
                widgets.icon[1] ? GetCharCodeFromImageWidget(widgets.icon[1]) : ""
            };
            if (!codes[0].empty()) g_lastMatchCharCodes[0] = codes[0];
            if (!codes[1].empty()) g_lastMatchCharCodes[1] = codes[1];

            auto resolveCharTex = [](const std::string& code) -> SDK::UObject* {
                if (code.empty()) return nullptr;
                const auto it = g_cachedHudCharTex.find(code);
                if (it != g_cachedHudCharTex.end() && IsCachedRefLive(it->second)) {
                    return it->second.ptr;
                }
                SDK::UObject* tex = FindCharacterNameTexture(code);
                if (tex) g_cachedHudCharTex[code] = MakeCachedObjRef(tex);
                return tex;
                };

            uint8_t& activeMask = g_hideNameSideActive[hudKey];

            for (int side = 0; side < 2; ++side) {
                const bool externalHideCharName = (g_lastSharedHudFlags & ((side == 0) ? SHF_HideCharNameL : SHF_HideCharNameR)) != 0;

                const uint8_t sideBit = static_cast<uint8_t>(1u << side);
                const size_t sIdx = static_cast<size_t>(side);

                std::string capturedId;
                const auto capIt = g_capturedOnlineId.find(hudKey);
                if (capIt != g_capturedOnlineId.end()) {
                    capturedId = capIt->second[sIdx];
                }
                const std::string liveId = widgets.onlineIdText[side] ? ReadTextBlockUtf8(widgets.onlineIdText[side]) : "";
                if (capturedId.empty() && !liveId.empty()) {
                    capturedId = liveId;
                    g_capturedOnlineId[hudKey][sIdx] = liveId;
                }

                // CPU / offline sides have no online ID text; never convert them to an online layout
                const bool isOnlineSide = !capturedId.empty() || !liveId.empty();
                if (isOnlineSide) {
                    g_hudOnlineSideMask[hudKey] |= sideBit;
                }
                else {
                    g_hudOnlineSideMask[hudKey] &= static_cast<uint8_t>(~sideBit);
                }

                SDK::UObject* platTex = nullptr;
                const auto platIt = g_capturedPlatformTex.find(hudKey);
                if (platIt != g_capturedPlatformTex.end() && IsCachedRefLive(platIt->second[sIdx])) {
                    platTex = platIt->second[sIdx].ptr;
                }

                SDK::UObject* liveName2Tex = widgets.name2[side] ? GetTextureFromImageWidget(widgets.name2[side]) : nullptr;
                SDK::UObject* capturedTex2 = nullptr;
                const auto tex2It = g_capturedNameTex2.find(hudKey);
                if (tex2It != g_capturedNameTex2.end() && IsCachedRefLive(tex2It->second[sIdx])) {
                    capturedTex2 = tex2It->second[sIdx].ptr;
                }

                SDK::UObject* onlineHideTargets[5] = {
                    widgets.name2[side],
                    widgets.namePlate2[side],
                    widgets.onlineIdText[side],
                    widgets.platformIcon[side],
                    widgets.ghost[side]
                };

                if (wantHideNameSide[side]) {
                    if (!isOnlineSide) {
                        g_cachedBattleHides.name1[side].Clear();
                        g_cachedBattleHides.name2[side].Clear();
                        g_cachedBattleHides.namePlate2[side].Clear();
                        g_cachedBattleHides.onlineIdText[side].Clear();
                        g_cachedBattleHides.platformIcon[side].Clear();
                        g_cachedBattleHides.ghost[side].Clear();
                        continue;
                    }

                    if ((activeMask & sideBit) == 0) {
                        auto& saved = g_hideNameSavedVis[hudKey][sIdx];
                        CaptureVisSlot(widgets.name2[side], saved.name2);
                        CaptureVisSlot(widgets.namePlate2[side], saved.namePlate2);
                        CaptureVisSlot(widgets.onlineIdText[side], saved.onlineIdText);
                        CaptureVisSlot(widgets.platformIcon[side], saved.platformIcon);
                        if (!capturedTex2 && liveName2Tex) {
                            g_capturedNameTex2[hudKey][sIdx] = MakeCachedObjRef(liveName2Tex);
                            capturedTex2 = liveName2Tex;
                        }
                        if (!platTex && widgets.platformIcon[side]) {
                            SDK::UObject* curPlat = GetTextureFromImageWidget(widgets.platformIcon[side]);
                            if (curPlat) {
                                g_capturedPlatformTex[hudKey][sIdx] = MakeCachedObjRef(curPlat);
                                platTex = curPlat;
                            }
                        }
                        activeMask |= sideBit;
                    }

                    g_cachedBattleHides.name1[side] = MakeCachedObjRef(widgets.name1[side]);
                    g_cachedBattleHides.name2[side] = MakeCachedObjRef(widgets.name2[side]);
                    g_cachedBattleHides.namePlate2[side] = MakeCachedObjRef(widgets.namePlate2[side]);
                    g_cachedBattleHides.onlineIdText[side] = MakeCachedObjRef(widgets.onlineIdText[side]);
                    g_cachedBattleHides.platformIcon[side] = MakeCachedObjRef(widgets.platformIcon[side]);
                    g_cachedBattleHides.ghost[side] = MakeCachedObjRef(widgets.ghost[side]);

                    // Hide online portrait name & player ID via opacity + visibility only (preserves native RenderScale)
                    for (SDK::UObject* w : onlineHideTargets) {
                        if (!w) continue;
                        SetWidgetOpacity(w, 0.0f);
                        HideWidgetPreservingOrigVis(w, g_battleSavedVis);
                    }

                    const std::string effectiveCode = !codes[side].empty() ? codes[side] : g_lastMatchCharCodes[side];
                    const bool name1Matches =
                        !effectiveCode.empty() && widgets.name1[side] &&
                        GetCharCodeFromImageWidget(widgets.name1[side]) == effectiveCode;
                    if (!name1Matches && g_cachedFnTex1.IsSet()) {
                        SDK::UObject* nameTex = resolveCharTex(codes[side]);
                        if (!nameTex) nameTex = liveName2Tex ? liveName2Tex : capturedTex2;
                        if (!nameTex && !g_lastMatchCharCodes[side].empty()) {
                            nameTex = resolveCharTex(g_lastMatchCharCodes[side]);
                        }
                        if (nameTex) {
                            InvokeSetFighterNameTexture(playerHud, static_cast<SDK::UFunction*>(g_cachedFnTex1.ptr), side, nameTex);
                        }
                    }

                    // Leave OnlineID_Base untouched so P1/P2 native slant & mirroring never break
                    if (widgets.name1[side] && !externalHideCharName) {
                        SetWidgetOpacity(widgets.name1[side], 1.0f);
                        EnsureVisVisibleIfHidden(widgets.name1[side], SDK::ESlateVisibility::Visible);
                    }
                }
                else if (!hideOnlyPass && (activeMask & sideBit) != 0) {
                    g_cachedBattleHides.name1[side].Clear();
                    g_cachedBattleHides.name2[side].Clear();
                    g_cachedBattleHides.namePlate2[side].Clear();
                    g_cachedBattleHides.onlineIdText[side].Clear();
                    g_cachedBattleHides.platformIcon[side].Clear();
                    g_cachedBattleHides.ghost[side].Clear();

                    if (!isOnlineSide) {
                        activeMask &= static_cast<uint8_t>(~sideBit);
                        continue;
                    }

                    const auto savedIt = g_hideNameSavedVis.find(hudKey);
                    const HideNameSideSavedVis saved =
                        (savedIt != g_hideNameSavedVis.end()) ? savedIt->second[sIdx] : HideNameSideSavedVis{};

                    if (widgets.name1[side]) {
                        SetWidgetVisRaw(widgets.name1[side], SDK::ESlateVisibility::Hidden);
                    }

                    for (int idx = 0; idx < 5; ++idx) {
                        if (!onlineHideTargets[idx]) continue;
                        if (externalHideCharName && (idx == 0 || idx == 1)) continue;
                        SetWidgetOpacity(onlineHideTargets[idx], 1.0f);
                    }

                    if (liveId.empty() && !capturedId.empty() && g_cachedFnSetOnlineId.IsSet()) {
                        InvokeSetOnlineId(playerHud, static_cast<SDK::UFunction*>(g_cachedFnSetOnlineId.ptr), side, capturedId);
                    }
                    if (!HasImageResourceFast(widgets.platformIcon[side]) && platTex && g_cachedFnSetPlatformIcon.IsSet()) {
                        InvokeSetPlatformIcon(playerHud, static_cast<SDK::UFunction*>(g_cachedFnSetPlatformIcon.ptr), side, platTex);
                    }
                    if (!liveName2Tex && g_cachedFnTex2.IsSet()) {
                        SDK::UObject* restoreTex2 = capturedTex2 ? capturedTex2 : resolveCharTex(codes[side]);
                        if (restoreTex2) {
                            InvokeSetFighterNameTexture(playerHud, static_cast<SDK::UFunction*>(g_cachedFnTex2.ptr), side, restoreTex2);
                        }
                    }

                    if (!externalHideCharName) {
                        RestoreVisibleOrDefault(widgets.name2[side], saved.name2, SDK::ESlateVisibility::Visible);
                        RestoreVisibleOrDefault(widgets.namePlate2[side], saved.namePlate2, SDK::ESlateVisibility::Visible);
                    }
                    RestoreVisibleOrDefault(widgets.onlineIdText[side], saved.onlineIdText, SDK::ESlateVisibility::Visible);

                    const bool hasPlatformIcon =
                        platTex != nullptr ||
                        HasImageResourceFast(widgets.platformIcon[side]) ||
                        (saved.platformIcon.valid && !IsVisHiddenOrCollapsed(saved.platformIcon.vis));
                    if (hasPlatformIcon) {
                        RestoreVisibleOrDefault(widgets.platformIcon[side], saved.platformIcon, SDK::ESlateVisibility::Visible);
                    }
                    if (widgets.ghost[side]) {
                        RestoreWidgetOrigVis(widgets.ghost[side], g_battleSavedVis);
                    }

                    activeMask &= static_cast<uint8_t>(~sideBit);
                }
            }

            if (activeMask == 0) {
                g_hideNameSideActive.erase(hudKey);
                g_hideNameSavedVis.erase(hudKey);
            }
        }
    }

    if ((hideRankChanceL || hideRankChanceR || restoreRankChanceL || restoreRankChanceR) && !activePlayerHuds.empty()) {
        const bool hideSide[2] = { hideRankChanceL && !hideRanksL, hideRankChanceR && !hideRanksR };
        const bool restoreSide[2] = { restoreRankChanceL, restoreRankChanceR };

        for (SDK::UObject* playerHud : activePlayerHuds) {
            const auto hudKey = reinterpret_cast<uintptr_t>(playerHud);
            CachedRankAnims* anims = EnsureHudRankAnimsCached(playerHud);

            for (int side = 0; side < 2; ++side) {
                const size_t sIdx = static_cast<size_t>(side);
                if (hideSide[side] && anims) {
                    SDK::UObject* promoteAnim = IsCachedRefLive(anims->promote[side]) ? anims->promote[side].ptr : nullptr;
                    SDK::UObject* demoteAnim = IsCachedRefLive(anims->demote[side]) ? anims->demote[side].ptr : nullptr;
                    if (promoteAnim && IsWidgetAnimPlaying(playerHud, promoteAnim)) {
                        InvokeStopAnimation(playerHud, promoteAnim);
                        g_stoppedRankAnim[hudKey][sIdx] = anims->promote[side];
                    }
                    if (demoteAnim && IsWidgetAnimPlaying(playerHud, demoteAnim)) {
                        InvokeStopAnimation(playerHud, demoteAnim);
                        g_stoppedRankAnim[hudKey][sIdx] = anims->demote[side];
                    }
                }
                else if (restoreSide[side]) {
                    const auto it = g_stoppedRankAnim.find(hudKey);
                    if (it != g_stoppedRankAnim.end() && IsCachedRefLive(it->second[sIdx])) {
                        SDK::UObject* animPtr = it->second[sIdx].ptr;
                        if (!IsWidgetAnimPlaying(playerHud, animPtr)) {
                            InvokePlayAnimation(playerHud, animPtr, 0.0f, 0);
                        }
                        it->second[sIdx].Clear();
                    }
                }
            }
        }

        for (int side = 0; side < 2; ++side) {
            if (!hideSide[side]) continue;
            for (SDK::UObject* badge : foundRankBadges[side]) {
                ApplyRankBadgeAuraHide(badge);
            }
        }
    }

    // Prune stale Battle HUD state once the match/replay HUD is unloaded
    if (livePlayerHuds.empty()) {
        ClearCachedBattleHides();
        g_battleSavedVis.clear();
        g_hideNameSideActive.clear();
        g_hideNameSavedVis.clear();
        g_capturedOnlineId.clear();
        g_hudOnlineSideMask.clear();
        g_capturedRimColor.clear();
        g_stoppedRankAnim.clear();
        g_rankAnimsByClass.clear();
        g_capturedNameTex2.clear();
        g_capturedPlatformTex.clear();
        g_cachedHudKey = 0;
        g_cachedFnTex1.Clear();
        g_cachedFnTex2.Clear();
        g_cachedFnSetOnlineId.Clear();
        g_cachedFnSetPlatformIcon.Clear();
        g_cachedHudCharTex.clear();
    }
    else {
        if (livePlayerHuds.find(g_cachedHudKey) == livePlayerHuds.end()) {
            g_cachedHudKey = 0;
            g_cachedFnTex1.Clear();
            g_cachedFnTex2.Clear();
            g_cachedFnSetOnlineId.Clear();
            g_cachedFnSetPlatformIcon.Clear();
            g_cachedHudCharTex.clear();
        }
        for (auto it = g_hideNameSideActive.begin(); it != g_hideNameSideActive.end(); ) {
            if (livePlayerHuds.find(it->first) == livePlayerHuds.end()) {
                g_hideNameSavedVis.erase(it->first);
                it = g_hideNameSideActive.erase(it);
            }
            else {
                ++it;
            }
        }
        for (auto it = g_capturedOnlineId.begin(); it != g_capturedOnlineId.end(); ) {
            if (livePlayerHuds.find(it->first) == livePlayerHuds.end()) it = g_capturedOnlineId.erase(it);
            else ++it;
        }
        for (auto it = g_hudOnlineSideMask.begin(); it != g_hudOnlineSideMask.end(); ) {
            if (livePlayerHuds.find(it->first) == livePlayerHuds.end()) it = g_hudOnlineSideMask.erase(it);
            else ++it;
        }
        for (auto it = g_capturedNameTex2.begin(); it != g_capturedNameTex2.end(); ) {
            if (livePlayerHuds.find(it->first) == livePlayerHuds.end()) it = g_capturedNameTex2.erase(it);
            else ++it;
        }
        for (auto it = g_capturedPlatformTex.begin(); it != g_capturedPlatformTex.end(); ) {
            if (livePlayerHuds.find(it->first) == livePlayerHuds.end()) it = g_capturedPlatformTex.erase(it);
            else ++it;
        }
        for (auto it = g_stoppedRankAnim.begin(); it != g_stoppedRankAnim.end(); ) {
            if (livePlayerHuds.find(it->first) == livePlayerHuds.end()) it = g_stoppedRankAnim.erase(it);
            else ++it;
        }
    }

    // Immediate refresh for any currently open Loading Screen or Rematch Screen when user toggles options
    if (!hideOnlyPass && !activeMakuais.empty()) {
        for (SDK::UObject* makuai : activeMakuais) {
            ApplyMakuaiOnGameThread(MakeCachedObjRef(makuai), true);
        }
    }
    if (!hideOnlyPass && !activeResultNews.empty()) {
        for (SDK::UObject* result : activeResultNews) {
            ApplyResultNewOnGameThread(MakeCachedObjRef(result), true);
        }
    }

    for (auto it = g_seenMakuai.begin(); it != g_seenMakuai.end(); ) {
        if (liveMakuai.find(*it) == liveMakuai.end()) {
            g_makuaiSavedVis.erase(*it);
            g_capturedMakuaiName.erase(*it);
            g_makuaiHideNameSideActive.erase(*it);
            it = g_seenMakuai.erase(it);
        }
        else {
            ++it;
        }
    }
    if (needScreenWork) {
        for (auto it = g_capturedMakuaiName.begin(); it != g_capturedMakuaiName.end(); ) {
            if (liveMakuai.find(it->first) == liveMakuai.end()) {
                g_makuaiHideNameSideActive.erase(it->first);
                it = g_capturedMakuaiName.erase(it);
            }
            else {
                ++it;
            }
        }
    }
    for (auto it = g_seenResultNew.begin(); it != g_seenResultNew.end(); ) {
        if (liveResultNew.find(*it) == liveResultNew.end()) {
            it = g_seenResultNew.erase(it);
        }
        else {
            ++it;
        }
    }
    if (needScreenWork) {
        for (auto it = g_resultNewPlayerState.begin(); it != g_resultNewPlayerState.end(); ) {
            if (liveResultNew.find(it->first) == liveResultNew.end()) {
                it = g_resultNewPlayerState.erase(it);
            }
            else {
                ++it;
            }
        }
    }
    if (needScreenWork && liveResultNew.empty()) {
        g_resultNewSavedVis.clear();
        g_resultNewPlayerState.clear();
        g_cachedResultBonusRP.Clear();
    }

    if (needMenuRankWork) {
        for (auto it = g_cachedMenuRankHides.begin(); it != g_cachedMenuRankHides.end(); ) {
            if (!IsCachedRefLive(it->second.ref)) {
                g_menuRankSavedVis.erase(it->first);
                it = g_cachedMenuRankHides.erase(it);
                continue;
            }
            if ((it->second.flagBit & activeMenuRankMask) == 0 && !hideOnlyPass && it->second.currentlyHidden) {
                SetWidgetOpacity(it->second.ref.ptr, 1.0f);
                RestoreWidgetOrigVis(it->second.ref.ptr, g_menuRankSavedVis);
                it->second.currentlyHidden = false;
            }
            ++it;
        }
    }

    if (!hideOnlyPass) {
        g_appliedEnabled = enabled;
        g_appliedCfg = cfg;
        g_everHidFlags = curActiveFlags;
    }
}

static void DismissInitialRankOnGameThread(const CachedObjRef& rankRef, int retryCount) {
    if (!oProcessEvent || !IsCachedRefLive(rankRef) || IsArchetypeOrCDOFast(rankRef.ptr)) return;
    if (g_lastInitialRank.ptr != rankRef.ptr) return;

    SDK::UObject* obj = rankRef.ptr;
    if ((g_hideFlagsFast.load(std::memory_order_relaxed) & HF_InitialRank) == 0) {
        SetWidgetOpacity(obj, 1.0f);
        g_lastInitialRank.Clear();
        g_initialRankOkId = 0;
        g_initialRankFired = false;
        g_initialRankRetried = false;
        return;
    }
    if (g_initialRankFired) return;

    SetWidgetOpacity(obj, 0.0f);

    if (!g_dialogIsPlayAnimInFunc) {
        g_dialogIsPlayAnimInFunc = FindFunctionForObject(obj, "IsPlayAnimIn");
    }
    bool playingAnimIn = false;
    if (g_dialogIsPlayAnimInFunc) {
        struct IsPlayAnimInParams {
            bool ReturnValue;
            uint8_t ExtraPad[0x1F]{};
        } animParams{};
        oProcessEvent(obj, g_dialogIsPlayAnimInFunc, &animParams);
        playingAnimIn = animParams.ReturnValue;
    }

    if (playingAnimIn && retryCount < 30) {
        ScheduleDelayedTask(DelayedTaskKind::DismissInitialRank, obj, 100, retryCount + 1);
        return;
    }

    if (!g_dialogInvokeDecideFunc) {
        g_dialogInvokeDecideFunc = FindFunctionForObject(obj, "InvokeDecideCallback");
    }
    if (!g_dialogInvokeDecideFunc) {
        SetWidgetOpacity(obj, 1.0f);
        g_lastInitialRank.Clear();
        g_initialRankOkId = 0;
        g_initialRankFired = false;
        g_initialRankRetried = false;
        return;
    }

    g_initialRankFired = true;
    struct InvokeDecideParams {
        int32_t ID;
        uint8_t ExtraPad[0x1C]{};
    } decideParams{};
    decideParams.ID = g_initialRankOkId;
    oProcessEvent(obj, g_dialogInvokeDecideFunc, &decideParams);

    ScheduleDelayedTask(DelayedTaskKind::VerifyInitialRankDismiss, obj, 1500, 0);
}

static void VerifyInitialRankDismissOnGameThread(const CachedObjRef& rankRef, int stage) {
    if (!oProcessEvent || !IsCachedRefLive(rankRef) || IsArchetypeOrCDOFast(rankRef.ptr)) return;
    if (g_lastInitialRank.ptr != rankRef.ptr) return;

    SDK::UObject* obj = rankRef.ptr;
    if (stage == 0 && !g_initialRankRetried && g_dialogInvokeDecideFunc &&
        (g_hideFlagsFast.load(std::memory_order_relaxed) & HF_InitialRank) != 0) {
        g_initialRankRetried = true;
        struct InvokeDecideParams {
            int32_t ID;
            uint8_t ExtraPad[0x1C]{};
        } decideParams{};
        decideParams.ID = g_initialRankOkId;
        oProcessEvent(obj, g_dialogInvokeDecideFunc, &decideParams);
        ScheduleDelayedTask(DelayedTaskKind::VerifyInitialRankDismiss, obj, 500, 1);
        return;
    }

    SetWidgetOpacity(obj, 1.0f);
    g_lastInitialRank.Clear();
    g_initialRankOkId = 0;
    g_initialRankFired = false;
    g_initialRankRetried = false;
}

static void ProcessDelayedTasksOnGameThread() {
    if (g_delayedTasks.empty()) return;
    const ULONGLONG now = GetTickCount64();

    std::vector<DelayedTask> ready;
    for (auto it = g_delayedTasks.begin(); it != g_delayedTasks.end(); ) {
        if (now >= it->dueTick) {
            ready.push_back(*it);
            it = g_delayedTasks.erase(it);
        }
        else {
            ++it;
        }
    }

    for (const auto& task : ready) {
        switch (task.kind) {
        case DelayedTaskKind::ApplyMakuaiEarly:
        case DelayedTaskKind::ApplyMakuaiMid:
        case DelayedTaskKind::ApplyMakuaiLate:
            ApplyMakuaiOnGameThread(task.target, false);
            break;
        case DelayedTaskKind::ApplyResultNew:
            ApplyResultNewOnGameThread(task.target, false);
            break;
        case DelayedTaskKind::DismissInitialRank:
            DismissInitialRankOnGameThread(task.target, task.retryStage);
            break;
        case DelayedTaskKind::VerifyInitialRankDismiss:
            VerifyInitialRankDismissOnGameThread(task.target, task.retryStage);
            break;
        case DelayedTaskKind::ApplyMenuRanks:
            g_urgentHideSweep.store(true, std::memory_order_release);
            break;
        }
    }
}

static thread_local bool t_inTranqHook = false;
static void TriggerProcessEventRecoveryAsync();

static bool OnTranquilityProcessEventBody(SDK::UObject* obj, SDK::UFunction* fn, void* params, ProcessEventFn origPE) {
    if (!g_nameIdsInitialized) {
        EnsureCachedNameIds();
    }

    const uint32_t hfFast = g_hideFlagsFast.load(std::memory_order_relaxed);

    // 0-sfx. Mute GoD 1-8 rank promotion and rank progress bar sound effects when enabled
    if ((hfFast & (HF_RankPromotions | HF_ProgressBar)) != 0 && fn && params && IsLikelyValidPtr(params)) {
        auto shouldMuteEventObj = [hfFast](SDK::UObject* ev) -> bool {
            if ((hfFast & HF_RankPromotions) != 0 && IsGoDPromotionSoundAsset(ev)) {
                MuteAkEventAsset(ev, g_mutedGoDPromoEvents);
                return true;
            }
            if ((hfFast & HF_ProgressBar) != 0 && IsRankGaugeSoundAsset(ev)) {
                MuteAkEventAsset(ev, g_mutedRankGaugeEvents);
                return true;
            }
            return false;
            };

        if (fn == g_polarisKeyOnFromActorFunc || fn == g_polarisKeyOnFromAkCompFunc ||
            fn == g_akPostEventFunc || fn == g_akPostEventAtLocFunc || fn == g_akObjPostAkEventFunc) {
            void* rawEvPtr = nullptr;
            if (SafeReadPtrSEH(params, &rawEvPtr)) {
                auto* evObj = reinterpret_cast<SDK::UObject*>(rawEvPtr);
                if (shouldMuteEventObj(evObj)) {
                    auto** eventPtr = reinterpret_cast<SDK::UObject**>(params);
                    SDK::UObject* origEvent = *eventPtr;
                    *eventPtr = nullptr;
                    origPE(obj, fn, params);
                    *eventPtr = origEvent;
                    return true;
                }
            }
        }
        else if (fn == g_akObjPostAkEventAsyncFunc || fn == g_akPostEventAsyncFunc || fn == g_akPostEventAtLocAsyncFunc) {
            void* rawEvPtr = nullptr;
            uint8_t* evAddr = reinterpret_cast<uint8_t*>(params) + 0x08;
            if (SafeReadPtrSEH(evAddr, &rawEvPtr)) {
                auto* evObj = reinterpret_cast<SDK::UObject*>(rawEvPtr);
                if (shouldMuteEventObj(evObj)) {
                    auto** eventPtr = reinterpret_cast<SDK::UObject**>(evAddr);
                    SDK::UObject* origEvent = *eventPtr;
                    *eventPtr = nullptr;
                    origPE(obj, fn, params);
                    *eventPtr = origEvent;
                    return true;
                }
            }
        }
        else if (fn == g_akPostEventByNameFunc || fn == g_akPostEventAtLocByNameFunc) {
            const std::string eventName = TrimString(FStringToUtf8(*reinterpret_cast<const SDK::FString*>(params)));
            if (((hfFast & HF_RankPromotions) != 0 && IsGoDPromotionSoundName(eventName)) ||
                ((hfFast & HF_ProgressBar) != 0 && IsRankGaugeSoundName(eventName))) {
                return true;
            }
        }
    }

    // 0-rank. Hide & auto-dismiss first-time rank milestone popup (PolarisUMGDialog)
    if (fn && obj && obj->Class && !obj->IsDefaultObject() && g_dialogClass &&
        ((hfFast & HF_InitialRank) != 0 || g_lastInitialRank.IsSet())) {
        const uint32_t fnIdx = GetFNameCompIdx(fn->Name);
        const uint32_t setDescIdx = g_setDescNameIdx.load(std::memory_order_relaxed);
        const bool isDestruct = (fnIdx != 0 && fnIdx == g_destructNameIdx.load(std::memory_order_relaxed));
        const bool isSetDesc = (setDescIdx != 0 && fnIdx == setDescIdx);
        const bool isUpdateBtn = (fnIdx != 0 && fnIdx == g_updateButtonNameIdx.load(std::memory_order_relaxed));
        const bool isPlayAnimIn = (fnIdx != 0 && fnIdx == g_playAnimInNameIdx.load(std::memory_order_relaxed));

        if ((isDestruct || isSetDesc || isUpdateBtn || isPlayAnimIn) && obj->IsA(g_dialogClass)) {
            if (isDestruct) {
                if (g_lastInitialRank.ptr == obj) {
                    g_lastInitialRank.Clear();
                    g_initialRankOkId = 0;
                    g_initialRankFired = false;
                    g_initialRankRetried = false;
                }
            }
            else if ((hfFast & HF_InitialRank) != 0 && !IsArchetypeOrCDOFast(obj)) {
                if (isSetDesc && params && IsLikelyValidPtr(params)) {
                    struct DialogSetDescParams {
                        SDK::FString Text;
                        bool is_raw_text;
                        bool use_centering;
                        uint8_t Pad_12[6];
                    };
                    const auto* p = reinterpret_cast<const DialogSetDescParams*>(params);
                    if (p->is_raw_text) {
                        bool needLoad = false;
                        {
                            std::lock_guard<std::mutex> lock(g_firstRankTemplatesMutex);
                            needLoad = g_firstRankTemplates.empty();
                        }
                        if (needLoad) {
                            PopulateFirstRankTemplatesOnGameThread();
                        }

                        const std::string txt = FStringToUtf8(p->Text);
                        if (MatchesFirstRankDialogText(txt)) {
                            g_everHidFlags |= HF_InitialRank;
                            g_lastInitialRank = MakeCachedObjRef(obj);
                            g_initialRankOkId = 0;
                            g_initialRankFired = false;
                            g_initialRankRetried = false;
                            SetWidgetOpacity(obj, 0.0f);
                            ScheduleDelayedTask(DelayedTaskKind::DismissInitialRank, obj, 300, 0);
                        }
                    }
                }
                else if (g_lastInitialRank.ptr == obj && IsCachedRefLive(g_lastInitialRank)) {
                    if (isUpdateBtn && params && IsLikelyValidPtr(params)) {
                        int32_t btnId = 0;
                        if (SafeReadInt32SEH(params, &btnId)) {
                            g_initialRankOkId = btnId;
                        }
                        SetWidgetOpacity(obj, 0.0f);
                    }
                    else if (isPlayAnimIn) {
                        SetWidgetOpacity(obj, 0.0f);
                        if (!g_initialRankFired) {
                            ScheduleDelayedTask(DelayedTaskKind::DismissInitialRank, obj, 150, 0);
                        }
                    }
                }
            }
        }
    }

    // 0-result. Capture & replace player names / ghost badges on Post-Match Screen (PolarisUMGResultNew)
    if (fn && params && IsLikelyValidPtr(params) && obj && obj->Class && !obj->IsDefaultObject() &&
        ClassifyScreenClass(obj) == SC_ResultNew && !IsArchetypeOrCDOFast(obj)) {
        const auto resKey = reinterpret_cast<uintptr_t>(obj);
        if (IsResultNewSetMenuSideFunc(fn)) {
            int32_t side = 0;
            if (SafeReadInt32SEH(params, &side)) {
                auto& st = g_resultNewPlayerState[resKey];
                st.ownerSide = (side == 1) ? 1 : 0;
                st.ownerSideKnown = true;
                if ((hfFast & (HF_HideNameL | HF_HideNameR)) != 0 || st.hiddenSlotMask != 0) {
                    ScheduleDelayedTask(DelayedTaskKind::ApplyResultNew, obj, 30);
                }
            }
        }
        else if (IsResultNewSetFighterIconFunc(fn)) {
            struct ResultNewSetFighterIconParams {
                bool Owner;
                uint8_t Pad_1[7];
                SDK::UObject* icon_tex;
            };
            const auto* p = reinterpret_cast<const ResultNewSetFighterIconParams*>(params);
            const size_t slot = p->Owner ? 0u : 1u;
            auto& st = g_resultNewPlayerState[resKey];
            if (IsLiveUObjectFast(p->icon_tex)) {
                st.iconTex[slot] = MakeCachedObjRef(p->icon_tex);
                const std::string code = ExtractCharCodeFromTextureObj(p->icon_tex);
                if (!code.empty()) st.charCode[slot] = code;
            }
            if ((hfFast & (HF_HideNameL | HF_HideNameR)) != 0) {
                ScheduleDelayedTask(DelayedTaskKind::ApplyResultNew, obj, 30);
            }
        }
        else if (IsMakuaiSetPlayerNameFunc(fn)) {
            struct ResultNewSetPlayerNameParams {
                bool Owner;
                uint8_t Pad_1[7];
                SDK::FString player_name;
            };
            const auto* p = reinterpret_cast<const ResultNewSetPlayerNameParams*>(params);
            g_cachedResultNewSetPlayerNameFunc = MakeCachedObjRef(fn);

            const int slot = p->Owner ? 0 : 1;
            const size_t sIdx = static_cast<size_t>(slot);
            const uint8_t slotBit = static_cast<uint8_t>(1u << slot);
            auto& st = g_resultNewPlayerState[resKey];

            const std::string origName = TrimString(FStringToUtf8(p->player_name));
            if (!origName.empty()) {
                st.origName[sIdx] = origName;
            }

            const int side = p->Owner ? st.ownerSide : (1 - st.ownerSide);
            const uint32_t sideFlag = (side == 0) ? HF_HideNameL : HF_HideNameR;
            const bool anyNameHideActive = (hfFast & (HF_HideNameL | HF_HideNameR)) != 0;
            const bool shouldHideNow = !origName.empty() &&
                (((hfFast & sideFlag) != 0) || (!st.ownerSideKnown && anyNameHideActive));
            if (shouldHideNow) {
                if (!g_autoCharScanDone.load(std::memory_order_relaxed)) {
                    AutoPopulateCharacterCodesOnGameThread(false);
                }
                if (st.charCode[sIdx].empty() && IsCachedRefLive(st.iconTex[sIdx])) {
                    st.charCode[sIdx] = ExtractCharCodeFromTextureObj(st.iconTex[sIdx].ptr);
                }
                const std::string& code = !st.charCode[sIdx].empty()
                    ? st.charCode[sIdx]
                    : g_lastMatchCharCodes[static_cast<size_t>(side)];
                const std::string replacement = LookupCharacterName(code);
                g_everHidFlags |= st.ownerSideKnown ? sideFlag : (HF_HideNameL | HF_HideNameR);
                st.hiddenSlotMask |= slotBit;
                InvokeResultNewSetPlayerName(obj, fn, p->Owner, replacement);
                if (!st.ownerSideKnown) {
                    ScheduleDelayedTask(DelayedTaskKind::ApplyResultNew, obj, 30);
                }
                return true;
            }
            else {
                st.hiddenSlotMask &= static_cast<uint8_t>(~slotBit);
            }
        }
        else if (IsResultNewSetIsGhostFunc(fn)) {
            struct ResultNewSetIsGhostParams {
                bool is_owner;
                bool is_ghost;
            };
            const auto* p = reinterpret_cast<const ResultNewSetIsGhostParams*>(params);
            g_cachedResultNewSetIsGhostFunc = MakeCachedObjRef(fn);

            const int slot = p->is_owner ? 0 : 1;
            const size_t sIdx = static_cast<size_t>(slot);
            const uint8_t slotBit = static_cast<uint8_t>(1u << slot);
            auto& st = g_resultNewPlayerState[resKey];
            st.hasGhost[sIdx] = true;
            st.origGhost[sIdx] = p->is_ghost;

            const int side = p->is_owner ? st.ownerSide : (1 - st.ownerSide);
            const uint32_t sideFlag = (side == 0) ? HF_HideNameL : HF_HideNameR;
            const bool anyNameHideActive = (hfFast & (HF_HideNameL | HF_HideNameR)) != 0;
            if (p->is_ghost && (((hfFast & sideFlag) != 0) || (!st.ownerSideKnown && anyNameHideActive))) {
                g_everHidFlags |= st.ownerSideKnown ? sideFlag : (HF_HideNameL | HF_HideNameR);
                st.hiddenSlotMask |= slotBit;
                InvokeResultNewSetIsGhost(obj, fn, p->is_owner, false);
                if (!st.ownerSideKnown) {
                    ScheduleDelayedTask(DelayedTaskKind::ApplyResultNew, obj, 30);
                }
                return true;
            }
        }
    }

    // 0-menu-rank. Capture rank textures & trigger sweeps on Main Menu, Player Match, and Session List
    if (fn && obj && obj->Class && !obj->IsDefaultObject() && !IsArchetypeOrCDOFast(obj)) {
        auto capturePlayerMatchArray = [](const void* arrParams) {
            void* rawData = nullptr;
            int32_t arrNum = 0;
            if (!SafeReadPtrSEH(arrParams, &rawData) ||
                !SafeReadInt32SEH(reinterpret_cast<const uint8_t*>(arrParams) + sizeof(void*), &arrNum)) {
                return;
            }
            if (!IsLikelyValidPtr(rawData) || arrNum <= 0 || arrNum > 64) return;
            const auto* dataBytes = reinterpret_cast<const uint8_t*>(rawData);
            for (int32_t i = 0; i < arrNum; ++i) {
                const uint8_t* elem = dataBytes + static_cast<size_t>(i) * 0xE0;
                void* rankS = nullptr;
                void* rankL = nullptr;
                if (SafeReadPtrSEH(elem + 0x70, &rankS) && IsLiveUObjectFast(reinterpret_cast<SDK::UObject*>(rankS))) {
                    RecordCapturedMenuRankTexture(reinterpret_cast<SDK::UObject*>(rankS));
                }
                if (SafeReadPtrSEH(elem + 0x78, &rankL) && IsLiveUObjectFast(reinterpret_cast<SDK::UObject*>(rankL))) {
                    RecordCapturedMenuRankTexture(reinterpret_cast<SDK::UObject*>(rankL));
                }
            }
            };

        const uint8_t scTag = ClassifyScreenClass(obj);
        if (scTag == SC_MainMenu && params && IsLikelyValidPtr(params) && IsMainMenuInitPlayerInfoFunc(fn)) {
            void* rawRankTex = nullptr;
            if (SafeReadPtrSEH(reinterpret_cast<const uint8_t*>(params) + 0x10, &rawRankTex) &&
                IsLiveUObjectFast(reinterpret_cast<SDK::UObject*>(rawRankTex))) {
                RecordCapturedMenuRankTexture(reinterpret_cast<SDK::UObject*>(rawRankTex));
            }
            if ((hfFast & HF_MainMenuRank) != 0) {
                ScheduleDelayedTask(DelayedTaskKind::ApplyMenuRanks, obj, 80);
            }
        }
        else if (scTag == SC_CharSelect && params && IsLikelyValidPtr(params) && IsCharSelectSetCurrentRankFunc(fn)) {
            void* rawRankTex = nullptr;
            if (SafeReadPtrSEH(reinterpret_cast<const uint8_t*>(params) + 0x08, &rawRankTex) &&
                IsLiveUObjectFast(reinterpret_cast<SDK::UObject*>(rawRankTex))) {
                RecordCapturedMenuRankTexture(reinterpret_cast<SDK::UObject*>(rawRankTex));
            }
            if ((hfFast & HF_CharSelectRank) != 0) {
                origPE(obj, fn, params);
                HideMenuRanksUnderScreenFast(obj, HF_CharSelectRank);
                ScheduleDelayedTask(DelayedTaskKind::ApplyMenuRanks, obj, 80);
                return true;
            }
        }
        else if (scTag == SC_PlayerMatchRoom && params && IsLikelyValidPtr(params)) {
            if (IsPlayerMatchSinglePlayerFunc(fn)) {
                const auto* raw = reinterpret_cast<const uint8_t*>(params);
                void* rankS = nullptr;
                void* rankL = nullptr;
                if (SafeReadPtrSEH(raw + 0x70, &rankS) && IsLiveUObjectFast(reinterpret_cast<SDK::UObject*>(rankS))) {
                    RecordCapturedMenuRankTexture(reinterpret_cast<SDK::UObject*>(rankS));
                }
                if (SafeReadPtrSEH(raw + 0x78, &rankL) && IsLiveUObjectFast(reinterpret_cast<SDK::UObject*>(rankL))) {
                    RecordCapturedMenuRankTexture(reinterpret_cast<SDK::UObject*>(rankL));
                }
                if ((hfFast & HF_PlayerMatchRank) != 0) {
                    ScheduleDelayedTask(DelayedTaskKind::ApplyMenuRanks, obj, 80);
                }
            }
            else if (IsPlayerMatchSetBattleGroupFunc(fn)) {
                capturePlayerMatchArray(params);
                if ((hfFast & HF_PlayerMatchRank) != 0) {
                    ScheduleDelayedTask(DelayedTaskKind::ApplyMenuRanks, obj, 80);
                }
            }
        }
        else if (scTag == SC_PlayerMatchList && params && IsLikelyValidPtr(params) && IsPlayerMatchListShowFunc(fn)) {
            capturePlayerMatchArray(params);
            if ((hfFast & HF_PlayerMatchRank) != 0) {
                ScheduleDelayedTask(DelayedTaskKind::ApplyMenuRanks, obj, 80);
            }
        }
        else if (scTag == SC_SessionList && params && IsLikelyValidPtr(params) && IsSessionListSetDatasFunc(fn)) {
            void* rawData = nullptr;
            int32_t arrNum = 0;
            if (SafeReadPtrSEH(params, &rawData) &&
                SafeReadInt32SEH(reinterpret_cast<const uint8_t*>(params) + sizeof(void*), &arrNum) &&
                IsLikelyValidPtr(rawData) && arrNum > 0 && arrNum <= 256) {
                const auto* dataBytes = reinterpret_cast<const uint8_t*>(rawData);
                for (int32_t i = 0; i < arrNum; ++i) {
                    const uint8_t* elem = dataBytes + static_cast<size_t>(i) * 0xF8;
                    void* hostRank = nullptr;
                    if (SafeReadPtrSEH(elem + 0xB8, &hostRank) && IsLiveUObjectFast(reinterpret_cast<SDK::UObject*>(hostRank))) {
                        RecordCapturedMenuRankTexture(reinterpret_cast<SDK::UObject*>(hostRank));
                    }
                }
            }
            if ((hfFast & HF_SessionListRank) != 0) {
                origPE(obj, fn, params);
                HideMenuRanksUnderScreenFast(obj, HF_SessionListRank);
                ScheduleDelayedTask(DelayedTaskKind::ApplyMenuRanks, obj, 40);
                return true;
            }
        }
        else if ((hfFast & HF_SessionListRank) != 0 && IsOnListItemObjectSetFunc(fn) &&
            FindMenuRankScreenFlagFast(obj) == HF_SessionListRank) {
            origPE(obj, fn, params);
            HideSessionRowRankImagesFast(obj);
            return true;
        }
    }

    // 0a. Track which HUD sides are real online players before SetVisibility fires
    if (fn && params && IsLikelyValidPtr(params) && obj && obj->Class && !obj->IsDefaultObject() &&
        IsOnlineIdSetterFunc(fn) && ClassifyScreenClass(obj) == SC_HudPlayer) {
        struct SetOnlineIdInParams {
            int32_t side;
            uint8_t Pad_4[4];
            SDK::FString ID;
        };
        const auto* p = reinterpret_cast<const SetOnlineIdInParams*>(params);
        if (p->side == 0 || p->side == 1) {
            const auto hudKey = reinterpret_cast<uintptr_t>(obj);
            const uint8_t sideBit = static_cast<uint8_t>(1u << p->side);
            const size_t sIdx = static_cast<size_t>(p->side);
            const std::string idUtf8 = TrimString(FStringToUtf8(p->ID));
            if (!idUtf8.empty()) {
                g_capturedOnlineId[hudKey][sIdx] = idUtf8;
                g_hudOnlineSideMask[hudKey] |= sideBit;
            }
            else {
                g_capturedOnlineId[hudKey][sIdx].clear();
                g_hudOnlineSideMask[hudKey] &= static_cast<uint8_t>(~sideBit);
            }
        }
    }

    // 0. Intercept UWidget::SetVisibility directly to prevent single-frame flicker on hidden HUD widgets
    if (fn && fn == g_setVisibilityFunc && params && IsLikelyValidPtr(params) && obj && !obj->IsDefaultObject()) {
        const uint32_t hf = hfFast;
        if (hf != HF_None) {
            const uint8_t tag = LookupWidgetNameTag(GetFNameCompIdx(obj->Name));
            if (tag == WT_Name1L || tag == WT_Name1R) {
                const int side = (tag == WT_Name1L) ? 0 : 1;
                const uint32_t sFlag = (side == 0) ? HF_HideNameL : HF_HideNameR;
                if ((hf & sFlag) != 0 && !IsArchetypeOrCDOFast(obj)) {
                    const uint32_t curSharedHudFlags = GetSharedHudFlagsFast();
                    if (curSharedHudFlags != g_lastSharedHudFlags) {
                        g_lastSharedHudFlags = curSharedHudFlags;
                        g_applyRequested.store(true, std::memory_order_release);
                    }
                    const bool externalHideCharName = (g_lastSharedHudFlags & ((side == 0) ? SHF_HideCharNameL : SHF_HideCharNameR)) != 0;
                    if (!externalHideCharName) {
                        SDK::UObject* ownerHud = FindPlayerHudAncestorFast(obj);
                        if (IsHudSideOnlineFast(ownerHud, side)) {
                            g_cachedBattleHides.name1[side] = MakeCachedObjRef(obj);
                            const SDK::ESlateVisibility reqVis = *reinterpret_cast<const SDK::ESlateVisibility*>(params);
                            if (IsVisHiddenOrCollapsed(reqVis)) {
                                SetWidgetOpacity(obj, 1.0f);
                                struct SetVisParams { SDK::ESlateVisibility InVisibility; uint8_t ExtraPad[0x1F]{}; } visParams{};
                                visParams.InVisibility = SDK::ESlateVisibility::Visible;
                                origPE(obj, fn, &visParams);
                                return true;
                            }
                        }
                    }
                }
            }
            bool shouldBlock = false;
            bool forceOpacityZero = false;
            bool isResultWidget = false;
            uint32_t matchedFlag = HF_None;
            switch (tag) {
            case WT_WinsL:
                shouldBlock = (hf & HF_WinsL) != 0;
                forceOpacityZero = shouldBlock;
                matchedFlag = HF_WinsL;
                break;
            case WT_WinsR:
                shouldBlock = (hf & HF_WinsR) != 0;
                forceOpacityZero = shouldBlock;
                matchedFlag = HF_WinsR;
                break;
            case WT_PowerL:
                shouldBlock = (hf & HF_PowerL) != 0;
                forceOpacityZero = shouldBlock;
                matchedFlag = HF_PowerL;
                break;
            case WT_PowerR:
                shouldBlock = (hf & HF_PowerR) != 0;
                forceOpacityZero = shouldBlock;
                matchedFlag = HF_PowerR;
                break;
            case WT_RnkL:
                shouldBlock = (hf & HF_RanksL) != 0;
                forceOpacityZero = shouldBlock;
                matchedFlag = HF_RanksL;
                break;
            case WT_RnkR:
                shouldBlock = (hf & HF_RanksR) != 0;
                forceOpacityZero = shouldBlock;
                matchedFlag = HF_RanksR;
                break;
            case WT_RnkNoticeL:
                shouldBlock = (hf & HF_RankChanceL) != 0;
                forceOpacityZero = shouldBlock;
                matchedFlag = HF_RankChanceL;
                break;
            case WT_RnkNoticeR:
                shouldBlock = (hf & HF_RankChanceR) != 0;
                forceOpacityZero = shouldBlock;
                matchedFlag = HF_RankChanceR;
                break;
            case WT_ShogoL:
                shouldBlock = (hf & HF_PanelL) != 0 && FindPlayerHudAncestorFast(obj) != nullptr;
                forceOpacityZero = shouldBlock;
                matchedFlag = HF_PanelL;
                break;
            case WT_ShogoR:
                shouldBlock = (hf & HF_PanelR) != 0 && FindPlayerHudAncestorFast(obj) != nullptr;
                forceOpacityZero = shouldBlock;
                matchedFlag = HF_PanelR;
                break;
            case WT_Name2L:
            case WT_NamePlate2L:
            case WT_OnlineIdTextL:
            case WT_PlatformIconL:
            case WT_GhostL: {
                SDK::UObject* ownerHud = FindPlayerHudAncestorFast(obj);
                shouldBlock = (hf & HF_HideNameL) != 0 && IsHudSideOnlineFast(ownerHud, 0);
                forceOpacityZero = shouldBlock;
                matchedFlag = HF_HideNameL;
                break;
            }
            case WT_Name2R:
            case WT_NamePlate2R:
            case WT_OnlineIdTextR:
            case WT_PlatformIconR:
            case WT_GhostR: {
                SDK::UObject* ownerHud = FindPlayerHudAncestorFast(obj);
                shouldBlock = (hf & HF_HideNameR) != 0 && IsHudSideOnlineFast(ownerHud, 1);
                forceOpacityZero = shouldBlock;
                matchedFlag = HF_HideNameR;
                break;
            }
            case WT_ResultBonusMenuRP:
                shouldBlock = (hf & HF_RankPoints) != 0;
                forceOpacityZero = shouldBlock;
                isResultWidget = true;
                matchedFlag = HF_RankPoints;
                break;
            default:
                break;
            }

            if (shouldBlock && !IsArchetypeOrCDOFast(obj)) {
                g_everHidFlags |= matchedFlag;
                const CachedObjRef ref = MakeCachedObjRef(obj);
                if (tag == WT_WinsL) g_cachedBattleHides.wins[0] = ref;
                else if (tag == WT_WinsR) g_cachedBattleHides.wins[1] = ref;
                else if (tag == WT_PowerL) g_cachedBattleHides.power[0] = ref;
                else if (tag == WT_PowerR) g_cachedBattleHides.power[1] = ref;
                else if (tag == WT_RnkL) g_cachedBattleHides.rnk[0] = ref;
                else if (tag == WT_RnkR) g_cachedBattleHides.rnk[1] = ref;
                else if (tag == WT_RnkNoticeL) AddUniqueCachedRef(g_cachedBattleHides.rnkNotice[0], obj);
                else if (tag == WT_RnkNoticeR) AddUniqueCachedRef(g_cachedBattleHides.rnkNotice[1], obj);
                else if (tag == WT_ShogoL) g_cachedBattleHides.shogo[0] = ref;
                else if (tag == WT_ShogoR) g_cachedBattleHides.shogo[1] = ref;
                else if (tag == WT_Name2L) g_cachedBattleHides.name2[0] = ref;
                else if (tag == WT_Name2R) g_cachedBattleHides.name2[1] = ref;
                else if (tag == WT_NamePlate2L) g_cachedBattleHides.namePlate2[0] = ref;
                else if (tag == WT_NamePlate2R) g_cachedBattleHides.namePlate2[1] = ref;
                else if (tag == WT_OnlineIdTextL) g_cachedBattleHides.onlineIdText[0] = ref;
                else if (tag == WT_OnlineIdTextR) g_cachedBattleHides.onlineIdText[1] = ref;
                else if (tag == WT_PlatformIconL) g_cachedBattleHides.platformIcon[0] = ref;
                else if (tag == WT_PlatformIconR) g_cachedBattleHides.platformIcon[1] = ref;
                else if (tag == WT_GhostL) g_cachedBattleHides.ghost[0] = ref;
                else if (tag == WT_GhostR) g_cachedBattleHides.ghost[1] = ref;
                else if (tag == WT_ResultBonusMenuRP) g_cachedResultBonusRP = ref;

                auto& targetSavedVis = isResultWidget ? g_resultNewSavedVis : g_battleSavedVis;
                const SDK::ESlateVisibility reqVis = *reinterpret_cast<const SDK::ESlateVisibility*>(params);
                const auto key = reinterpret_cast<uintptr_t>(obj);
                if (!IsVisHiddenOrCollapsed(reqVis)) {
                    targetSavedVis[key] = reqVis;
                    if (forceOpacityZero) {
                        SetWidgetOpacity(obj, 0.0f);
                    }
                    struct SetVisParams { SDK::ESlateVisibility InVisibility; uint8_t ExtraPad[0x1F]{}; } hiddenParams{};
                    hiddenParams.InVisibility = SDK::ESlateVisibility::Hidden;
                    origPE(obj, fn, &hiddenParams);
                    return true;
                }
                else {
                    targetSavedVis.erase(key);
                }
            }
            if (!shouldBlock && (hf & HF_MenuRankMask) != 0 &&
                !g_cachedMenuRankHides.empty()) {
                const auto it = g_cachedMenuRankHides.find(reinterpret_cast<uintptr_t>(obj));
                if (it != g_cachedMenuRankHides.end() && (it->second.flagBit & hf) != 0) {
                    const SDK::ESlateVisibility reqVis = *reinterpret_cast<const SDK::ESlateVisibility*>(params);
                    if (!IsVisHiddenOrCollapsed(reqVis)) {
                        g_everHidFlags |= it->second.flagBit;
                        g_menuRankSavedVis[it->first] = reqVis;
                        SetWidgetOpacity(obj, 0.0f);
                        struct SetVisParams { SDK::ESlateVisibility InVisibility; uint8_t ExtraPad[0x1F]{}; } hiddenParams{};
                        hiddenParams.InVisibility = SDK::ESlateVisibility::Hidden;
                        origPE(obj, fn, &hiddenParams);
                        it->second.currentlyHidden = true;
                        return true;
                    }
                }
            }
            if (!shouldBlock && (hf & HF_SessionListRank) != 0 &&
                g_imageClass && obj->IsA(g_imageClass) && !IsArchetypeOrCDOFast(obj) &&
                FindMenuRankScreenFlagFast(obj) == HF_SessionListRank &&
                IsMenuRankImageWidget(obj)) {
                const auto key = reinterpret_cast<uintptr_t>(obj);
                const SDK::ESlateVisibility reqVis = *reinterpret_cast<const SDK::ESlateVisibility*>(params);
                if (!IsVisHiddenOrCollapsed(reqVis)) {
                    g_menuRankSavedVis[key] = reqVis;
                }
                g_everHidFlags |= HF_SessionListRank;
                auto& entry = g_cachedMenuRankHides[key];
                entry.ref = MakeCachedObjRef(obj);
                entry.flagBit = HF_SessionListRank;
                entry.currentlyHidden = true;
                SetWidgetOpacity(obj, 0.0f);
                struct SetVisParams { SDK::ESlateVisibility InVisibility; uint8_t ExtraPad[0x1F]{}; } hiddenParams{};
                hiddenParams.InVisibility = SDK::ESlateVisibility::Hidden;
                origPE(obj, fn, &hiddenParams);
                return true;
            }
        }
    }

    // 0a2. Block UMG animations from fading cached menu rank widgets back to opaque
    if (fn && fn == g_setRenderOpacityFunc && params && IsLikelyValidPtr(params) && obj && !obj->IsDefaultObject()) {
        if ((hfFast & HF_MenuRankMask) != 0 && !g_cachedMenuRankHides.empty()) {
            const auto it = g_cachedMenuRankHides.find(reinterpret_cast<uintptr_t>(obj));
            if (it != g_cachedMenuRankHides.end() && (it->second.flagBit & hfFast) != 0) {
                const float reqOpacity = *reinterpret_cast<const float*>(params);
                if (reqOpacity > 0.0f) {
                    g_everHidFlags |= it->second.flagBit;
                    struct SetOpacityParams { float InOpacity; uint8_t ExtraPad[0x1C]{}; } zeroParams{};
                    zeroParams.InOpacity = 0.0f;
                    origPE(obj, fn, &zeroParams);
                    HideWidgetPreservingOrigVis(obj, g_menuRankSavedVis);
                    it->second.currentlyHidden = true;
                    return true;
                }
            }
        }
    }

    // 0a3. Intercept UImage brush & MID texture updates synchronously before Slate renders the frame
    if (fn && obj && params && IsLikelyValidPtr(obj) && IsLikelyValidPtr(params) && !obj->IsDefaultObject() &&
        (fn == g_setBrushFromTextureFunc || fn == g_setBrushFromSoftTextureFunc ||
            fn == g_setBrushResourceObjectFunc || fn == g_setBrushFunc || fn == g_setTexParamFunc)) {
        const uint32_t hf = hfFast;
        if ((hf & HF_MenuRankMask) != 0 && !IsArchetypeOrCDOFast(obj)) {
            const uint32_t screenFlag = FindMenuRankScreenFlagFast(obj);
            if (screenFlag != HF_None && (hf & screenFlag) != 0) {
                if (fn == g_setBrushFromTextureFunc || fn == g_setBrushResourceObjectFunc) {
                    void* rawTex = nullptr;
                    SDK::UObject* texObj = SafeReadPtrSEH(params, &rawTex) ? reinterpret_cast<SDK::UObject*>(rawTex) : nullptr;
                    if ((IsLiveUObjectFast(texObj) && IsRankTextureObject(texObj)) || IsMenuRankImageWidget(obj)) {
                        origPE(obj, fn, params);
                        HideAndCacheMenuRankWidget(obj, screenFlag);
                        return true;
                    }
                }
                else if (fn == g_setBrushFunc) {
                    const auto* inBrush = reinterpret_cast<const decltype(SDK::UImage::Brush)*>(params);
                    void* rawRes = nullptr;
                    SDK::UObject* incomingRes = SafeReadPtrSEH(&inBrush->ResourceObject, &rawRes)
                        ? reinterpret_cast<SDK::UObject*>(rawRes) : nullptr;
                    const bool isRank =
                        (IsLiveUObjectFast(incomingRes) && IsRankTextureObject(incomingRes)) ||
                        IsMenuRankImageWidget(obj);
                    if (isRank) {
                        origPE(obj, fn, params);
                        HideAndCacheMenuRankWidget(obj, screenFlag);
                        return true;
                    }
                }
                else if (fn == g_setBrushFromSoftTextureFunc) {
                    const bool wasRank = IsMenuRankImageWidget(obj);
                    origPE(obj, fn, params);
                    if (wasRank || IsMenuRankImageWidget(obj)) {
                        HideAndCacheMenuRankWidget(obj, screenFlag);
                    }
                    return true;
                }
                else if (fn == g_setTexParamFunc) {
                    void* rawTex = nullptr;
                    SDK::UObject* texObj = SafeReadPtrSEH(reinterpret_cast<const uint8_t*>(params) + 0x08, &rawTex)
                        ? reinterpret_cast<SDK::UObject*>(rawTex) : nullptr;
                    if (IsLiveUObjectFast(texObj) && IsRankTextureObject(texObj)) {
                        origPE(obj, fn, params);
                        SDK::UObject* outerObj = obj->Outer;
                        if (g_imageClass && IsLikelyValidPtr(outerObj) && outerObj->IsA(g_imageClass) && !IsArchetypeOrCDOFast(outerObj)) {
                            HideAndCacheMenuRankWidget(outerObj, screenFlag);
                        }
                        else if (screenFlag == HF_SessionListRank && IsLikelyValidPtr(outerObj)) {
                            HideSessionRowRankImagesFast(outerObj);
                        }
                        return true;
                    }
                }
            }
        }
    }

    // 0b. Immediately drop cached HUD/Result/Makuai pointers before UMG teardown / GC on screen transitions
    if (fn && IsDestructFunc(fn) && obj && obj->Class && !obj->IsDefaultObject()) {
        const uint8_t scTag = ClassifyScreenClass(obj);
        if (scTag == SC_HudPlayer || scTag == SC_HudRoot) {
            ClearCachedBattleHides();
            g_capturedRimColor.clear();
            g_stoppedRankAnim.clear();
            g_rankAnimsByClass.clear();
        }
        else if (scTag == SC_Makuai) {
            const auto key = reinterpret_cast<uintptr_t>(obj);
            g_seenMakuai.erase(key);
            g_makuaiSavedVis.erase(key);
            g_capturedMakuaiName.erase(key);
            g_makuaiHideNameSideActive.erase(key);
        }
        else if (scTag == SC_ResultNew) {
            const auto key = reinterpret_cast<uintptr_t>(obj);
            g_cachedResultBonusRP.Clear();
            g_resultNewSavedVis.clear();
            g_resultNewPlayerState.erase(key);
            g_seenResultNew.erase(key);
        }
        else if (scTag == SC_MainMenu || scTag == SC_PlayerMatchRoom ||
            scTag == SC_PlayerMatchList || scTag == SC_SessionList || scTag == SC_CharSelect) {
            if (scTag == SC_SessionList) {
                g_sessionRowRankImages.clear();
            }
            const uint32_t dropFlag = (scTag == SC_MainMenu) ? HF_MainMenuRank
                : (scTag == SC_SessionList ? HF_SessionListRank
                    : (scTag == SC_CharSelect ? HF_CharSelectRank : HF_PlayerMatchRank));
            for (auto it = g_cachedMenuRankHides.begin(); it != g_cachedMenuRankHides.end(); ) {
                if (it->second.flagBit == dropFlag || !IsCachedRefLive(it->second.ref)) {
                    g_menuRankSavedVis.erase(it->first);
                    it = g_cachedMenuRankHides.erase(it);
                }
                else {
                    ++it;
                }
            }
        }
        else if (LookupWidgetNameTag(GetFNameCompIdx(obj->Name)) == WT_ResultBonusMenuRP) {
            if (g_cachedResultBonusRP.ptr == obj) g_cachedResultBonusRP.Clear();
            g_resultNewSavedVis.erase(reinterpret_cast<uintptr_t>(obj));
        }
    }

    // 1. Manual full rescan request (re-resolves late GObjects refs, FName IDs, and character names)
    if (g_rescanCharNamesRequested.exchange(false, std::memory_order_acq_rel)) {
        std::memset(g_screenClassCache, 0, sizeof(g_screenClassCache));
        g_runtimeRefRetryCount = 0;
        RefreshMissingRuntimeRefs();
        g_nameIdsInitialized = false;
        EnsureCachedNameIds();
        g_autoCharScanDone.store(false, std::memory_order_relaxed);
        AutoPopulateCharacterCodesOnGameThread(true);
        g_lastFullSweepTick = 0;
        g_applyRequested.store(true, std::memory_order_release);
    }

    const ULONGLONG now = GetTickCount64();

    // 1b. Detect HUD Disabler character-name hiding changes (throttled to 50 ms)
    if (g_lastHudFlagCheckTick == 0 || (now - g_lastHudFlagCheckTick >= 50)) {
        g_lastHudFlagCheckTick = now;
        const uint32_t curSharedHudFlags = GetSharedHudFlagsFast();
        if (curSharedHudFlags != g_lastSharedHudFlags) {
            g_lastSharedHudFlags = curSharedHudFlags;
            g_applyRequested.store(true, std::memory_order_release);
        }
    }

    auto isSequenceCallback = [&]() -> bool {
        return (obj && obj->Class && (ObjNameStartsWith(obj->Class, "UMGSequence") || ObjNameStartsWith(obj->Class, "MovieScene"))) ||
            (fn && (fn == g_stopAnimationFunc || fn == g_playAnimationFunc || ObjNameStartsWith(fn, "OnAnimation")));
        };

    // 2. Rate-limited full refresh (coalesces rapid toggles; urgent HUD-init hides coalesce at 16ms)
    const bool applyPending = g_applyRequested.load(std::memory_order_acquire);
    const bool urgentPending = g_urgentHideSweep.load(std::memory_order_acquire);
    if ((applyPending || urgentPending) && !isSequenceCallback()) {
        if (applyPending && (now - g_lastFullSweepTick >= kMinFullSweepIntervalMs)) {
            g_applyRequested.store(false, std::memory_order_release);
            g_urgentHideSweep.store(false, std::memory_order_release);
            g_fastToggleDirty.store(false, std::memory_order_release);
            RunCombinedSweepOnGameThread(false);
            g_lastFullSweepTick = now;
            g_lastUrgentSweepTick = now;
            g_lastSweepTick = now;
        }
        else if (urgentPending && (g_lastUrgentSweepTick == 0 || (now - g_lastUrgentSweepTick >= kUrgentSweepCoalesceMs))) {
            g_urgentHideSweep.store(false, std::memory_order_release);
            RunCombinedSweepOnGameThread(true);
            g_lastUrgentSweepTick = now;
            g_lastSweepTick = now;
        }
        else if (applyPending && g_fastToggleDirty.exchange(false, std::memory_order_acq_rel)) {
            ApplyCachedToggleFast();
        }
    }

    // 3. Scheduled delayed tasks (Makuai 50/250/550ms, ResultNew 100ms, InitialRank)
    ProcessDelayedTasksOnGameThread();

    // 3b. O(1) cached-pointer anti-flicker guard (blocks native C++ / UMG animation overrides)
    EnforceCachedBattleHidesFast();

    // 4. Low-frequency fallback sweep (every 2500ms)
    if ((now - g_lastSweepTick >= kFallbackSweepIntervalMs) && !isSequenceCallback()) {
        g_lastSweepTick = now;
        if (HasMissingRuntimeRefs() && g_runtimeRefRetryCount < kMaxRuntimeRefRetries &&
            (g_lastRuntimeRefRetryTick == 0 || now - g_lastRuntimeRefRetryTick >= 5000)) {
            g_lastRuntimeRefRetryTick = now;
            ++g_runtimeRefRetryCount;
            RefreshMissingRuntimeRefs();
            if (!g_nameIdsInitialized) {
                EnsureCachedNameIds();
            }
        }
        if (!g_autoCharScanDone.load(std::memory_order_relaxed)) {
            AutoPopulateCharacterCodesOnGameThread(false);
        }
        RunCombinedSweepOnGameThread(true);
    }

    // 5. Event-driven triggers (sets urgent hide flag and returns false so all ASI mods on the bus receive the event)
    if (fn && obj && obj->Class && !obj->IsDefaultObject()) {
        if (IsOnlineIdSetterFunc(fn) && ClassifyScreenClass(obj) == SC_HudPlayer) {
            if (g_modEnabled.load(std::memory_order_relaxed)) {
                g_urgentHideSweep.store(true, std::memory_order_release);
            }
        }
        else if (params && IsLikelyValidPtr(params) && IsMakuaiOnSetPlayerInfoFunc(fn) && ClassifyScreenClass(obj) == SC_Makuai) {
            struct MakuaiInfoInParams {
                int32_t side;
                uint8_t Pad_4[4];
                const void* texture_panel;
                SDK::FString Name_0;
            };
            const auto* p = reinterpret_cast<const MakuaiInfoInParams*>(params);
            if (p->side == 0 || p->side == 1) {
                const std::string nameUtf8 = FStringToUtf8(p->Name_0);
                if (!nameUtf8.empty()) {
                    g_capturedMakuaiName[reinterpret_cast<uintptr_t>(obj)][static_cast<size_t>(p->side)] = nameUtf8;
                }
            }
        }
        else if (params && IsLikelyValidPtr(params) && IsMakuaiSetPlayerNameFunc(fn) && ClassifyScreenClass(obj) == SC_Makuai) {
            struct MakuaiSetNameInParams {
                int32_t side;
                uint8_t Pad_4[4];
                SDK::FString Name_0;
            };
            const auto* p = reinterpret_cast<const MakuaiSetNameInParams*>(params);
            if (p->side == 0 || p->side == 1) {
                const std::string nameUtf8 = FStringToUtf8(p->Name_0);
                if (!nameUtf8.empty()) {
                    g_capturedMakuaiName[reinterpret_cast<uintptr_t>(obj)][static_cast<size_t>(p->side)] = nameUtf8;
                }
            }
        }
        else if (params && IsLikelyValidPtr(params) && IsSetFighterNameTex2Func(fn) && ClassifyScreenClass(obj) == SC_HudPlayer) {
            struct SetFighterNameTex2InParams {
                int32_t side;
                uint8_t Pad_4[4];
                SDK::UObject* Texture;
            };
            const auto* p = reinterpret_cast<const SetFighterNameTex2InParams*>(params);
            if ((p->side == 0 || p->side == 1) && IsLiveUObjectFast(p->Texture)) {
                g_capturedNameTex2[reinterpret_cast<uintptr_t>(obj)][static_cast<size_t>(p->side)] = MakeCachedObjRef(p->Texture);
            }
            if (g_modEnabled.load(std::memory_order_relaxed)) {
                g_urgentHideSweep.store(true, std::memory_order_release);
            }
        }
        else if (params && IsLikelyValidPtr(params) && IsSetPlatformIconFunc(fn) && ClassifyScreenClass(obj) == SC_HudPlayer) {
            struct SetPlatformIconInParams {
                int32_t side;
                uint8_t Pad_4[4];
                SDK::UObject* Texture;
            };
            const auto* p = reinterpret_cast<const SetPlatformIconInParams*>(params);
            if ((p->side == 0 || p->side == 1) && IsLiveUObjectFast(p->Texture)) {
                g_capturedPlatformTex[reinterpret_cast<uintptr_t>(obj)][static_cast<size_t>(p->side)] = MakeCachedObjRef(p->Texture);
            }
        }
        else if (g_modEnabled.load(std::memory_order_relaxed)) {
            if ((IsSetRankFunc(fn) || IsSetRankNoticeFunc(fn)) && ClassifyScreenClass(obj) == SC_HudPlayer) {
                if ((hfFast & (HF_RanksL | HF_RanksR | HF_RankChanceL | HF_RankChanceR)) != 0) {
                    g_urgentHideSweep.store(true, std::memory_order_release);
                }
            }
            else if (IsSetZoneChainVisFunc(fn) && ClassifyScreenClass(obj) == SC_HudPlayer) {
                g_urgentHideSweep.store(true, std::memory_order_release);
            }
            else if (IsConstructFunc(fn)) {
                const uint8_t scTag = ClassifyScreenClass(obj);
                if (scTag == SC_HudPlayer || scTag == SC_HudRoot ||
                    scTag == SC_BattleResultRank || scTag == SC_BattleResult || scTag == SC_AppearStage) {
                    g_urgentHideSweep.store(true, std::memory_order_release);
                }
                else if (scTag == SC_Makuai) {
                    ClearCachedBattleHides();
                    const auto key = reinterpret_cast<uintptr_t>(obj);
                    if (g_seenMakuai.find(key) == g_seenMakuai.end()) {
                        g_seenMakuai.insert(key);
                        ScheduleDelayedTask(DelayedTaskKind::ApplyMakuaiEarly, obj, 50);
                        ScheduleDelayedTask(DelayedTaskKind::ApplyMakuaiMid, obj, 250);
                        ScheduleDelayedTask(DelayedTaskKind::ApplyMakuaiLate, obj, 550);
                    }
                }
                else if (scTag == SC_ResultNew) {
                    const auto key = reinterpret_cast<uintptr_t>(obj);
                    if (g_seenResultNew.find(key) == g_seenResultNew.end()) {
                        bool needResultApply = false;
                        {
                            std::lock_guard<std::mutex> lock(g_cfgMutex);
                            needResultApply = g_cfg.hideRankPoints || g_cfg.hidePlayerNames;
                        }
                        if (needResultApply) {
                            g_seenResultNew.insert(key);
                            ScheduleDelayedTask(DelayedTaskKind::ApplyResultNew, obj, 100);
                        }
                    }
                }
                else if ((scTag == SC_MainMenu && (hfFast & HF_MainMenuRank) != 0) ||
                    ((scTag == SC_PlayerMatchRoom || scTag == SC_PlayerMatchList) && (hfFast & HF_PlayerMatchRank) != 0) ||
                    (scTag == SC_SessionList && (hfFast & HF_SessionListRank) != 0) ||
                    (scTag == SC_CharSelect && (hfFast & HF_CharSelectRank) != 0)) {
                    ScheduleDelayedTask(DelayedTaskKind::ApplyMenuRanks, obj, 100);
                }
            }
        }
    }

    return false;
}

// Pure-POD SEH wrapper (no C++ objects with destructors -> MSVC C2712 safe)
static bool OnTranquilityProcessEventSEH(SDK::UObject* obj, SDK::UFunction* fn, void* params, ProcessEventFn origPE) {
    bool handled = false;
    __try {
        handled = OnTranquilityProcessEventBody(obj, fn, params, origPE);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        handled = false;
    }
    return handled;
}

static bool __fastcall OnTranquilityProcessEvent(SDK::UObject* obj, SDK::UFunction* fn, void* params, ProcessEventFn origPE) {
    if (g_shuttingDown.load(std::memory_order_acquire) || t_inTranqHook) return false;

    const DWORD curTid = GetCurrentThreadId();
    DWORD gameTid = g_gameThreadId.load(std::memory_order_acquire);
    if (gameTid != 0 && curTid != gameTid) {
        // Self-heal if g_gameThreadId latched onto a transient boot/overlay window thread:
        // UMG widgets only dispatch ProcessEvent on the true UE GameThread.
        if (!g_peGameThreadSeen.load(std::memory_order_acquire) &&
            IsLikelyValidUObjectPtr(obj) && g_widgetClass && IsLikelyValidUObjectPtr(obj->Class) && obj->IsA(g_widgetClass)) {
            if (!g_gameThreadId.compare_exchange_strong(gameTid, curTid, std::memory_order_acq_rel)) {
                if (gameTid != curTid) return false;
            }
        }
        else {
            return false;
        }
    }

    if (!g_peGameThreadSeen.load(std::memory_order_relaxed)) {
        g_peGameThreadSeen.store(true, std::memory_order_release);
    }

    t_inTranqHook = true;
    const bool handled = OnTranquilityProcessEventSEH(obj, fn, params, origPE);
    t_inTranqHook = false;
    return handled;
}

static void SetModEnabledState(bool newState) {
    g_modEnabled.store(newState, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(g_cfgMutex);
        SyncHideFlagsFast(g_cfg, newState);
    }
    g_statusToastSeq.fetch_add(1, std::memory_order_release);
    if (g_resolverReady.load(std::memory_order_acquire)) {
        g_fastToggleDirty.store(true, std::memory_order_release);
        g_applyRequested.store(true, std::memory_order_release);
    }
    else {
        TriggerProcessEventRecoveryAsync();
    }
}

// ------------------------- DirectX 12 + ImGui -------------------------

struct SrvHeapAllocator {
    ID3D12DescriptorHeap* heap = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE cpuStart{};
    D3D12_GPU_DESCRIPTOR_HANDLE gpuStart{};
    UINT incSize = 0;
    UINT capacity = 0;
    std::vector<UINT> freeIndices;
    std::vector<uint8_t> allocated;

    void Create(ID3D12Device* device, ID3D12DescriptorHeap* srvHeap, UINT cap) {
        heap = srvHeap;
        cpuStart = heap->GetCPUDescriptorHandleForHeapStart();
        gpuStart = heap->GetGPUDescriptorHandleForHeapStart();
        incSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        capacity = cap;
        freeIndices.clear();
        freeIndices.reserve(cap);
        allocated.assign(cap, 0);
        for (UINT i = cap; i > 0; --i) freeIndices.push_back(i - 1);
    }

    void Alloc(D3D12_CPU_DESCRIPTOR_HANDLE* outCpu, D3D12_GPU_DESCRIPTOR_HANDLE* outGpu) {
        if (!outCpu || !outGpu) return;
        if (freeIndices.empty()) {
            outCpu->ptr = 0;
            outGpu->ptr = 0;
            return;
        }
        const UINT idx = freeIndices.back();
        freeIndices.pop_back();
        if (idx < allocated.size()) allocated[idx] = 1;
        outCpu->ptr = cpuStart.ptr + static_cast<SIZE_T>(idx) * incSize;
        outGpu->ptr = gpuStart.ptr + static_cast<UINT64>(idx) * incSize;
    }

    void Free(D3D12_CPU_DESCRIPTOR_HANDLE cpu) {
        if (incSize == 0 || capacity == 0 || cpu.ptr < cpuStart.ptr) return;
        const SIZE_T diff = cpu.ptr - cpuStart.ptr;
        if ((diff % incSize) != 0) return;
        const SIZE_T idx = diff / incSize;
        if (idx >= capacity || !allocated[idx]) return;
        allocated[idx] = 0;
        freeIndices.push_back(static_cast<UINT>(idx));
    }
};

struct FrameContext {
    ID3D12CommandAllocator* allocator = nullptr;
    ID3D12Resource* renderTarget = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle{};
    UINT64 fenceValue = 0;
};

using PresentFn = HRESULT(__stdcall*)(IDXGISwapChain3*, UINT, UINT);
using ResizeBuffersFn = HRESULT(__stdcall*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ExecuteCommandListsFn = void(__stdcall*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);

static PresentFn oPresent = nullptr;
static ResizeBuffersFn oResizeBuffers = nullptr;
static ExecuteCommandListsFn oExecuteCommandLists = nullptr;
static std::atomic<WNDPROC> g_origWndProc{ nullptr };

// Lock order invariant: always acquire g_dxMutex BEFORE g_imguiMutex if both are needed.
static std::recursive_mutex g_dxMutex;
static std::recursive_mutex g_imguiMutex;
static std::atomic<ID3D12Device*> g_device{ nullptr };
static std::atomic<ID3D12CommandQueue*> g_commandQueue{ nullptr };
static IDXGISwapChain* g_swapChain = nullptr;
static DXGI_FORMAT g_rtvFormat = DXGI_FORMAT_UNKNOWN;
static UINT g_numFramesInFlight = 0;
static ID3D12DescriptorHeap* g_rtvHeap = nullptr;
static ID3D12DescriptorHeap* g_srvHeap = nullptr;
static ID3D12GraphicsCommandList* g_cmdList = nullptr;
static ID3D12Fence* g_fence = nullptr;
static HANDLE g_fenceEvent = nullptr;
static UINT64 g_fenceValue = 0;
static SrvHeapAllocator g_srvAllocator;
static std::vector<FrameContext> g_frames;
static HWND g_hwnd = nullptr;
static std::atomic<bool> g_imguiReady{ false };
static bool g_recreateTargets = false;
static bool g_reinitImGui = false;
static int g_imguiInitTries = 0;
static std::string g_pendingShellUrl;

static void WaitForGpuIdle() {
    ID3D12CommandQueue* queue = g_commandQueue.load(std::memory_order_acquire);
    if (!queue || !g_fence || !g_fenceEvent) return;
    if (g_fence->GetCompletedValue() == UINT64_MAX) return; // Device removed
    const UINT64 target = ++g_fenceValue;
    if (SUCCEEDED(queue->Signal(g_fence, target))) {
        const UINT64 completed = g_fence->GetCompletedValue();
        if (completed != UINT64_MAX && completed < target) {
            if (SUCCEEDED(g_fence->SetEventOnCompletion(target, g_fenceEvent))) {
                WaitForSingleObject(g_fenceEvent, 2000);
            }
        }
    }
}

static void ReleaseRenderTargets() {
    for (auto& f : g_frames) {
        if (f.renderTarget) {
            f.renderTarget->Release();
            f.renderTarget = nullptr;
        }
    }
}

static void CleanupPartialImGuiInit() {
    ReleaseRenderTargets();
    for (auto& f : g_frames) {
        if (f.allocator) {
            f.allocator->Release();
            f.allocator = nullptr;
        }
    }
    g_frames.clear();
    if (g_cmdList) { g_cmdList->Release();    g_cmdList = nullptr; }
    if (g_rtvHeap) { g_rtvHeap->Release();    g_rtvHeap = nullptr; }
    if (g_fence) { g_fence->Release();      g_fence = nullptr; }
    if (g_fenceEvent) { CloseHandle(g_fenceEvent); g_fenceEvent = nullptr; }
    if (g_srvHeap) { g_srvHeap->Release();    g_srvHeap = nullptr; }
    g_fenceValue = 0;
}

static void ShutdownImGuiDX12() {
    std::lock_guard<std::recursive_mutex> imguiLock(g_imguiMutex);
    if (g_imguiReady.exchange(false, std::memory_order_acq_rel)) {
        ImGui_ImplDX12_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }
    CleanupPartialImGuiInit();
    g_swapChain = nullptr;
    g_rtvFormat = DXGI_FORMAT_UNKNOWN;
    g_numFramesInFlight = 0;
    g_recreateTargets = false;
    g_reinitImGui = false;
}

static bool CreateRenderTargets(IDXGISwapChain3* swapChain) {
    ID3D12Device* dev = g_device.load(std::memory_order_acquire);
    if (!dev || !swapChain) return false;

    DXGI_SWAP_CHAIN_DESC sd{};
    if (FAILED(swapChain->GetDesc(&sd)) || sd.BufferCount == 0) return false;
    const UINT count = sd.BufferCount;

    ReleaseRenderTargets();

    if (g_frames.size() != count || !g_rtvHeap) {
        for (auto& f : g_frames) {
            if (f.allocator) {
                f.allocator->Release();
                f.allocator = nullptr;
            }
        }
        g_frames.clear();
        if (g_rtvHeap) {
            g_rtvHeap->Release();
            g_rtvHeap = nullptr;
        }

        D3D12_DESCRIPTOR_HEAP_DESC rtvDesc{};
        rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        rtvDesc.NumDescriptors = count;
        rtvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if (FAILED(dev->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&g_rtvHeap))) || !g_rtvHeap) {
            return false;
        }

        g_frames.resize(count);
        for (UINT i = 0; i < count; ++i) {
            if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_frames[i].allocator))) ||
                !g_frames[i].allocator) {
                ReleaseRenderTargets();
                for (auto& f : g_frames) {
                    if (f.allocator) { f.allocator->Release(); f.allocator = nullptr; }
                }
                g_frames.clear();
                g_rtvHeap->Release();
                g_rtvHeap = nullptr;
                return false;
            }
        }
    }

    const UINT rtvStep = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < count; ++i) {
        g_frames[i].rtvHandle = rtvHandle;
        if (FAILED(swapChain->GetBuffer(i, IID_PPV_ARGS(&g_frames[i].renderTarget))) || !g_frames[i].renderTarget) {
            ReleaseRenderTargets();
            return false;
        }
        dev->CreateRenderTargetView(g_frames[i].renderTarget, nullptr, rtvHandle);
        rtvHandle.ptr += rtvStep;
    }

    g_recreateTargets = false;
    return true;
}

static inline bool AnyOverlayUiOpen() {
    return g_menuOpen.load(std::memory_order_relaxed) ||
        g_firstTimeSetupOpen.load(std::memory_order_relaxed) ||
        g_updatePopupOpen.load(std::memory_order_relaxed);
}

static inline uint8_t MouseMsgButtonMask(UINT msg, WPARAM wParam, bool* outIsDown, bool* outIsUp) {
    *outIsDown = false;
    *outIsUp = false;
    switch (msg) {
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: *outIsDown = true; return 1u << 0;
    case WM_LBUTTONUP:                          *outIsUp = true; return 1u << 0;
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: *outIsDown = true; return 1u << 1;
    case WM_RBUTTONUP:                          *outIsUp = true; return 1u << 1;
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: *outIsDown = true; return 1u << 2;
    case WM_MBUTTONUP:                          *outIsUp = true; return 1u << 2;
    case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK:
        *outIsDown = true;
        return (GET_XBUTTON_WPARAM(wParam) == XBUTTON2) ? (1u << 4) : (1u << 3);
    case WM_XBUTTONUP:
        *outIsUp = true;
        return (GET_XBUTTON_WPARAM(wParam) == XBUTTON2) ? (1u << 4) : (1u << 3);
    default:
        return 0;
    }
}

static LRESULT CALLBACK hkWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static bool s_swallowedKey[256]{};
    static uint8_t s_swallowedMouseBtn = 0;

    if (msg == WM_CLOSE || msg == WM_DESTROY) {
        g_shuttingDown.store(true, std::memory_order_release);
        FlushPendingConfigSync();
    }
    else if (msg == WM_KILLFOCUS || (msg == WM_ACTIVATEAPP && wParam == FALSE)) {
        SetRebindTarget(RebindTarget::None);
        std::memset(s_swallowedKey, 0, sizeof(s_swallowedKey));
        s_swallowedMouseBtn = 0;
    }

    const bool anyUiOpen = AnyOverlayUiOpen();
    const bool imguiReady = g_imguiReady.load(std::memory_order_acquire);

    if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && !(lParam & 0x40000000)) {
        const int target = g_rebindTarget.load(std::memory_order_relaxed);
        if (target != static_cast<int>(RebindTarget::None)) {
            if (wParam < 256) s_swallowedKey[wParam] = true;
            if (wParam == VK_ESCAPE) {
                SetRebindTarget(RebindTarget::None);
                return 0;
            }
            if (IsModifierKey(wParam)) return 0;

            const KeyBind newBind{ static_cast<int>(wParam), GetCurrentModifiers(true) };
            bool updated = false;
            bool shouldSave = false;
            {
                std::lock_guard<std::mutex> lock(g_cfgMutex);
                if (target == static_cast<int>(RebindTarget::ToggleModKey) && newBind != g_cfg.menuBind) {
                    g_cfg.toggleModBind = newBind;
                    updated = true;
                }
                else if (target == static_cast<int>(RebindTarget::MenuKey) && newBind != g_cfg.toggleModBind) {
                    g_cfg.menuBind = newBind;
                    updated = true;
                }
                if (updated) SyncFastConfigAtomicsLocked(g_cfg);
                shouldSave = updated && g_cfg.keybindsConfigured;
            }
            if (shouldSave) SaveConfig();
            SetRebindTarget(RebindTarget::None);
            return 0;
        }

        if (!g_firstTimeSetupOpen.load(std::memory_order_relaxed) &&
            !IsModifierKey(wParam)) {
            const int pressedVk = static_cast<int>(wParam);
            const uint64_t menuPacked = g_menuBindPacked.load(std::memory_order_relaxed);
            const uint64_t togglePacked = g_toggleBindPacked.load(std::memory_order_relaxed);
            const bool allowToggleKey = g_enableToggleKeybindFast.load(std::memory_order_relaxed);

            const bool vkMatchesMenu = (pressedVk == UnpackKeyBindVk(menuPacked));
            const bool vkMatchesToggle = allowToggleKey && (pressedVk == UnpackKeyBindVk(togglePacked));

            if ((vkMatchesMenu || vkMatchesToggle) && !IsAnotherModRebinding()) {
                const uint32_t mods = GetCurrentModifiers(true);
                if (vkMatchesMenu && mods == UnpackKeyBindMods(menuPacked)) {
                    const bool nextOpen = !g_menuOpen.load(std::memory_order_relaxed);
                    g_menuOpen.store(nextOpen, std::memory_order_relaxed);
                    if (!nextOpen) SetRebindTarget(RebindTarget::None);
                    if (wParam < 256) s_swallowedKey[wParam] = true;
                    return 0;
                }
                if (vkMatchesToggle && mods == UnpackKeyBindMods(togglePacked) &&
                    g_resolverReady.load(std::memory_order_acquire)) {
                    static ULONGLONG s_lastToggleKeyTick = 0;
                    const ULONGLONG nowTick = GetTickCount64();
                    if (nowTick - s_lastToggleKeyTick >= 250) {
                        s_lastToggleKeyTick = nowTick;
                        SetModEnabledState(!g_modEnabled.load(std::memory_order_relaxed));
                    }
                    if (wParam < 256) s_swallowedKey[wParam] = true;
                    return 0;
                }
            }
        }
    }

    bool isMouseDown = false;
    bool isMouseUp = false;
    const uint8_t mouseBtnMask = MouseMsgButtonMask(msg, wParam, &isMouseDown, &isMouseUp);
    const bool isMouseWheel = (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL);
    const bool matchingSwallowedUp = isMouseUp && ((s_swallowedMouseBtn & mouseBtnMask) != 0);

    bool wantCaptureMouseNow = false;
    if (imguiReady && (anyUiOpen || matchingSwallowedUp)) {
        std::lock_guard<std::recursive_mutex> lock(g_imguiMutex);
        if (g_imguiReady.load(std::memory_order_acquire)) {
            ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam);
            wantCaptureMouseNow = anyUiOpen && ImGui::GetIO().WantCaptureMouse;
        }
    }

    if (isMouseDown && wantCaptureMouseNow) {
        s_swallowedMouseBtn |= mouseBtnMask;
        return 0;
    }
    if (matchingSwallowedUp) {
        s_swallowedMouseBtn &= static_cast<uint8_t>(~mouseBtnMask);
        return 0;
    }
    if (isMouseWheel && wantCaptureMouseNow) {
        return 0;
    }

    if ((msg == WM_KEYUP || msg == WM_SYSKEYUP) && wParam < 256 && s_swallowedKey[wParam]) {
        s_swallowedKey[wParam] = false;
        return 0;
    }

    WNDPROC prev = g_origWndProc.load(std::memory_order_acquire);
    return prev ? CallWindowProcW(prev, hwnd, msg, wParam, lParam)
        : DefWindowProcW(hwnd, msg, wParam, lParam);
}

static DWORD WINAPI OpenUrlWorkerThread(LPVOID param) {
    std::string* url = static_cast<std::string*>(param);
    if (url) {
        if (IsHttpOrHttpsUrl(*url, kIsTestBuild)) {
            ShellExecuteA(nullptr, "open", url->c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        delete url;
    }
    return 0;
}

static void OpenUrlAsync(const std::string& url) {
    if (!IsHttpOrHttpsUrl(url, kIsTestBuild)) return;
    auto* copy = new (std::nothrow) std::string(url);
    if (!copy) return;
    HANDLE t = CreateThread(nullptr, 0, OpenUrlWorkerThread, copy, 0, nullptr);
    if (t) CloseHandle(t);
    else delete copy;
}

static void HelpMarker(const char* desc) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 35.0f);
        ImGui::TextUnformatted(desc);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

static void TextLink(const char* label, const char* url) {
    const ImVec4 linkCol = ImVec4(0.40f, 0.72f, 1.00f, 1.00f);
    const ImVec4 hoverCol = ImVec4(0.60f, 0.85f, 1.00f, 1.00f);

    ImGui::TextColored(linkCol, "%s", label);
    if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddLine(
            ImVec2(min.x, max.y),
            ImVec2(max.x, max.y),
            ImGui::GetColorU32(hoverCol)
        );
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(url);
            ImGui::EndTooltip();
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            g_pendingShellUrl = url;
        }
    }
}

static void DrawRebindButton(
    const char* actionName,
    RebindTarget targetKind,
    int currentTarget,
    const std::string& heldMods,
    const std::string& bindStr,
    const char* suffix
) {
    if (currentTarget == static_cast<int>(targetKind)) {
        std::string prompt = std::string(actionName) + ": " + heldMods + "Press key... (ESC to cancel)";
        ImGui::Button(prompt.c_str());
    }
    else {
        std::string label = std::string(actionName) + " Shortcut: " + bindStr + " " + suffix;
        if (ImGui::Button(label.c_str())) SetRebindTarget(targetKind);
    }
}

static void PositionBadgeWindow(
    const ImGuiIO& io,
    BadgeAnchor anchor,
    int slot,
    float slotStride,
    int& customX,
    int& customY,
    bool draggableNow,
    bool& applyCustomPosOnce
) {
    constexpr float kMargin = 12.0f;
    const float maxX = (std::max)(0.0f, io.DisplaySize.x - 40.0f);
    const float maxY = (std::max)(0.0f, io.DisplaySize.y - 20.0f);
    if (anchor == BadgeAnchor::Custom) {
        if (customX < 0 || customY < 0) {
            customX = static_cast<int>(kMargin);
            customY = static_cast<int>(std::clamp(io.DisplaySize.y - 52.0f, kMargin, (std::max)(kMargin, maxY)));
            applyCustomPosOnce = true;
        }
        if (!draggableNow || applyCustomPosOnce) {
            const float cx = std::clamp(static_cast<float>(customX), 0.0f, maxX);
            const float cy = std::clamp(static_cast<float>(customY), 0.0f, maxY);
            ImGui::SetNextWindowPos(ImVec2(cx, cy), ImGuiCond_Always, ImVec2(0.0f, 0.0f));
            applyCustomPosOnce = false;
        }
        return;
    }

    const float stackOffset = static_cast<float>(slot) * slotStride;
    ImVec2 pos{};
    ImVec2 pivot{};
    switch (anchor) {
    case BadgeAnchor::BottomLeft:
        pos = ImVec2(kMargin, io.DisplaySize.y - kMargin - stackOffset);
        pivot = ImVec2(0.0f, 1.0f);
        break;
    case BadgeAnchor::BottomRight:
        pos = ImVec2(io.DisplaySize.x - kMargin, io.DisplaySize.y - kMargin - stackOffset);
        pivot = ImVec2(1.0f, 1.0f);
        break;
    case BadgeAnchor::TopLeft:
        pos = ImVec2(kMargin, kMargin + stackOffset);
        pivot = ImVec2(0.0f, 0.0f);
        break;
    case BadgeAnchor::TopRight:
        pos = ImVec2(io.DisplaySize.x - kMargin, kMargin + stackOffset);
        pivot = ImVec2(1.0f, 0.0f);
        break;
    default:
        break;
    }
    ImGui::SetNextWindowPos(pos, ImGuiCond_Always, pivot);
}

struct ChangelogSegment {
    bool isLink = false;
    std::string text;
    std::string url;
};

static std::vector<ChangelogSegment> ParseChangelogSegments(const std::string& raw) {
    std::vector<ChangelogSegment> out;
    size_t pos = 0;

    while (pos < raw.size()) {
        const size_t openBracket = raw.find('[', pos);
        if (openBracket == std::string::npos) {
            out.push_back({ false, raw.substr(pos), {} });
            break;
        }

        const size_t closeBracket = raw.find(']', openBracket + 1);
        if (closeBracket == std::string::npos) {
            out.push_back({ false, raw.substr(pos), {} });
            break;
        }

        const bool hasParen = (closeBracket + 1 < raw.size() && raw[closeBracket + 1] == '(');
        const size_t closeParen = hasParen ? raw.find(')', closeBracket + 2) : std::string::npos;

        if (!hasParen || closeParen == std::string::npos) {
            out.push_back({ false, raw.substr(pos, closeBracket - pos + 1), {} });
            pos = closeBracket + 1;
            continue;
        }

        if (openBracket > pos) {
            out.push_back({ false, raw.substr(pos, openBracket - pos), {} });
        }

        const std::string label = raw.substr(openBracket + 1, closeBracket - (openBracket + 1));
        const std::string url = raw.substr(closeBracket + 2, closeParen - (closeBracket + 2));
        if (!label.empty() && IsHttpOrHttpsUrl(url, kIsTestBuild)) {
            out.push_back({ true, label, url });
        }
        else {
            out.push_back({ false, raw.substr(openBracket, closeParen - openBracket + 1), {} });
        }

        pos = closeParen + 1;
    }

    return out;
}

static void DrawChangelogWithLinks(const std::string& rawChangelog, float wrapWidth) {
    static std::string s_cachedRawChangelog;
    static std::vector<ChangelogSegment> s_cachedSegments;
    if (rawChangelog != s_cachedRawChangelog) {
        s_cachedSegments = ParseChangelogSegments(rawChangelog);
        s_cachedRawChangelog = rawChangelog;
    }

    const float maxRight = ImGui::GetCursorPosX() + wrapWidth;
    const float leftPad = ImGui::GetStyle().WindowPadding.x;
    int idCounter = 0;

    for (const auto& seg : s_cachedSegments) {
        if (!seg.isLink) {
            const char* base = seg.text.data();
            const size_t textLen = seg.text.size();
            size_t lineStart = 0;
            while (lineStart <= textLen) {
                const size_t nl = seg.text.find('\n', lineStart);
                const bool hasNewline = (nl != std::string::npos);
                const size_t lineEnd = hasNewline ? nl : textLen;

                size_t wordStart = lineStart;
                while (wordStart < lineEnd) {
                    size_t spacePos = seg.text.find(' ', wordStart);
                    if (spacePos == std::string::npos || spacePos >= lineEnd) {
                        spacePos = lineEnd;
                    }
                    else {
                        ++spacePos; // Include trailing space
                    }

                    const char* tokBegin = base + wordStart;
                    const char* tokEnd = base + spacePos;
                    const float tokenW = ImGui::CalcTextSize(tokBegin, tokEnd).x;
                    if (ImGui::GetCursorPosX() > leftPad &&
                        ImGui::GetCursorPosX() + tokenW > maxRight) {
                        ImGui::NewLine();
                    }

                    ImGui::PushID(idCounter++);
                    ImGui::TextUnformatted(tokBegin, tokEnd);
                    ImGui::PopID();
                    ImGui::SameLine(0.0f, 0.0f);

                    wordStart = spacePos;
                }

                if (hasNewline) {
                    ImGui::NewLine();
                    lineStart = nl + 1;
                }
                else {
                    break;
                }
            }
        }
        else {
            const float linkW = ImGui::CalcTextSize(seg.text.c_str()).x;
            if (ImGui::GetCursorPosX() > leftPad &&
                ImGui::GetCursorPosX() + linkW > maxRight) {
                ImGui::NewLine();
            }

            ImGui::PushID(idCounter++);
            TextLink(seg.text.c_str(), seg.url.c_str());
            ImGui::PopID();
            ImGui::SameLine(0.0f, 0.0f);
        }
    }

    ImGui::NewLine();
}

static const UpdateInfo& GetCachedUpdateInfo() {
    static UpdateInfo s_cached{};
    static uint64_t s_cachedVer = 0;
    const uint64_t curVer = g_updateInfoVersion.load(std::memory_order_acquire);
    if (curVer != s_cachedVer) {
        std::lock_guard<std::mutex> lock(g_updateMutex);
        s_cached = g_updateInfo;
        s_cachedVer = curVer;
    }
    return s_cached;
}

static void DrawOverlays() {
    ImGuiIO& io = ImGui::GetIO();
    const bool menuOpen = g_menuOpen.load(std::memory_order_relaxed);
    const bool setupOpen = g_firstTimeSetupOpen.load(std::memory_order_relaxed);
    const bool updatePopupOpen = g_updatePopupOpen.load(std::memory_order_relaxed);
    const bool modEnabled = g_modEnabled.load(std::memory_order_relaxed);
    const bool resolverReady = g_resolverReady.load(std::memory_order_acquire);
    const bool resolverDone = g_resolverDone.load(std::memory_order_acquire);
    const bool wantCursor = menuOpen || setupOpen || updatePopupOpen;
    io.MouseDrawCursor = wantCursor;
    const char* displayModTitle = kIsTestBuild ? "Tranquility [TEST]" : kModName;

    if (menuOpen != g_wasMenuOpen) {
        g_applyBadgeCustomPosOnce = true;
        g_applyToastCustomPosOnce = true;
        if (!menuOpen) {
            if (g_badgePosDirty || g_toastPosDirty) {
                SaveConfig();
                g_badgePosDirty = false;
                g_toastPosDirty = false;
            }
            if (!setupOpen && g_rebindTarget.load(std::memory_order_relaxed) != static_cast<int>(RebindTarget::None)) {
                SetRebindTarget(RebindTarget::None);
            }
        }
        g_wasMenuOpen = menuOpen;
    }
    if (setupOpen != g_wasSetupOpen) {
        if (!setupOpen) ReleaseSetupSlot();
        g_wasSetupOpen = setupOpen;
    }
    if (updatePopupOpen != g_wasUpdatePopupOpen) {
        if (!updatePopupOpen) ReleaseUpdateSlot();
        g_wasUpdatePopupOpen = updatePopupOpen;
    }

    const bool validDisplaySize = (io.DisplaySize.x >= 64.0f && io.DisplaySize.y >= 64.0f);
    if (!validDisplaySize) {
        return;
    }

    static TranquilityConfig s_cachedSnap{};
    static uint64_t s_cachedCfgVer = 0;
    const uint64_t curCfgVer = g_cfgVersion.load(std::memory_order_acquire);
    if (curCfgVer != s_cachedCfgVer) {
        std::lock_guard<std::mutex> lock(g_cfgMutex);
        s_cachedSnap = g_cfg;
        s_cachedCfgVer = curCfgVer;
    }
    TranquilityConfig snap = s_cachedSnap;

    const float slotStride = ImGui::GetTextLineHeight() + ImGui::GetStyle().WindowPadding.y * 2.0f + 8.0f;

    // Detect enable/disable toggle event for status notification overlay
    const uint64_t currentToastSeq = g_statusToastSeq.load(std::memory_order_acquire);
    if (currentToastSeq != g_lastHandledToastSeq) {
        g_lastHandledToastSeq = currentToastSeq;
        if (snap.showStatusToast) {
            g_toastStartTick = GetTickCount64();
            g_toastActive = true;
            if (snap.statusToastAnchor == static_cast<int>(StatusToastAnchor::SameAsStartupBadge)) {
                g_badgeExpired = true;
            }
        }
    }

    // 1. Startup confirmation badge
    float badgeAlpha = 1.0f;
    if (snap.showStartupBadge && !g_badgeExpired && resolverDone) {
        const ULONGLONG now = GetTickCount64();
        if (g_badgeStartTick == 0) g_badgeStartTick = now;
        const ULONGLONG totalMs = static_cast<ULONGLONG>(snap.startupBadgeSeconds) * 1000ULL;
        const ULONGLONG elapsed = now - g_badgeStartTick;
        if (elapsed >= totalMs) {
            g_badgeExpired = true;
        }
        else if (totalMs - elapsed < 1000ULL) {
            badgeAlpha = static_cast<float>(totalMs - elapsed) / 1000.0f;
        }
    }

    const bool toastSharesBadgePos = (snap.statusToastAnchor == static_cast<int>(StatusToastAnchor::SameAsStartupBadge));
    const bool showBadgePreview = menuOpen && snap.showStartupBadge && !(g_toastActive && toastSharesBadgePos);
    const bool showBadge = snap.showStartupBadge && (!g_badgeExpired || showBadgePreview);
    if (showBadgePreview) badgeAlpha = 1.0f;

    if (showBadge) {
        const auto anchor = static_cast<BadgeAnchor>(snap.badgeAnchor);
        const bool isCustom = (anchor == BadgeAnchor::Custom);
        const bool draggableNow = isCustom && menuOpen;

        int slot = 0;
        if (isCustom) {
            ReleaseBadgeSlot();
        }
        else {
            slot = AcquireBadgeSlot(snap.badgeAnchor);
        }

        int badgeX = snap.badgeCustomX;
        int badgeY = snap.badgeCustomY;
        PositionBadgeWindow(io, anchor, slot, slotStride,
            badgeX, badgeY, draggableNow, g_applyBadgeCustomPosOnce);
        if (badgeX != snap.badgeCustomX || badgeY != snap.badgeCustomY) {
            std::lock_guard<std::mutex> lock(g_cfgMutex);
            g_cfg.badgeCustomX = badgeX;
            g_cfg.badgeCustomY = badgeY;
            g_cfgVersion.fetch_add(1, std::memory_order_release);
            snap.badgeCustomX = badgeX;
            snap.badgeCustomY = badgeY;
        }

        ImGuiWindowFlags badgeFlags =
            ImGuiWindowFlags_NoDecoration |
            ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoFocusOnAppearing |
            ImGuiWindowFlags_NoNav;
        if (!draggableNow) {
            badgeFlags |= ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove;
        }

        ImGui::SetNextWindowBgAlpha(0.72f * badgeAlpha);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, badgeAlpha);
        if (ImGui::Begin("##TranquilityStartupBadge", nullptr, badgeFlags)) {
            if (!resolverDone) {
                ImGui::Text("%s: Initializing...", displayModTitle);
            }
            else if (resolverReady) {
                const std::string statusText = BuildEnabledStatusText(snap, modEnabled);
                if (draggableNow) {
                    ImGui::Text("%s: %s | [%s] Toggle | [%s] Menu  (Drag to move)",
                        displayModTitle,
                        statusText.c_str(),
                        FormatKeyBind(snap.toggleModBind).c_str(),
                        FormatKeyBind(snap.menuBind).c_str());
                }
                else {
                    ImGui::Text("%s: %s | [%s] Toggle | [%s] Menu",
                        displayModTitle,
                        statusText.c_str(),
                        FormatKeyBind(snap.toggleModBind).c_str(),
                        FormatKeyBind(snap.menuBind).c_str());
                }
            }
            else {
                const std::string statusStr = GetResolverStatusCopy();
                ImGui::Text("%s Error: %s", displayModTitle, statusStr.c_str());
            }

            if (draggableNow) {
                const ImVec2 curPos = ImGui::GetWindowPos();
                const float maxX = (std::max)(0.0f, io.DisplaySize.x - 40.0f);
                const float maxY = (std::max)(0.0f, io.DisplaySize.y - 20.0f);
                const int nx = static_cast<int>(std::clamp(curPos.x, 0.0f, maxX));
                const int ny = static_cast<int>(std::clamp(curPos.y, 0.0f, maxY));
                if (nx != snap.badgeCustomX || ny != snap.badgeCustomY) {
                    {
                        std::lock_guard<std::mutex> lock(g_cfgMutex);
                        g_cfg.badgeCustomX = nx;
                        g_cfg.badgeCustomY = ny;
                        g_cfgVersion.fetch_add(1, std::memory_order_release);
                    }
                    snap.badgeCustomX = nx;
                    snap.badgeCustomY = ny;
                    g_badgePosDirty = true;
                }
                if (g_badgePosDirty && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    SaveConfig();
                    g_badgePosDirty = false;
                }
            }
        }
        ImGui::End();
        ImGui::PopStyleVar();
    }
    else {
        ReleaseBadgeSlot();
    }

    // 2. Enable/Disable status notification overlay
    float toastAlpha = 1.0f;
    if (g_toastActive) {
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG totalMs = static_cast<ULONGLONG>(snap.statusToastSeconds) * 1000ULL;
        const ULONGLONG elapsed = now - g_toastStartTick;
        if (elapsed >= totalMs) {
            g_toastActive = false;
        }
        else if (totalMs - elapsed < 750ULL) {
            toastAlpha = static_cast<float>(totalMs - elapsed) / 750.0f;
        }
    }

    const bool showSeparateToastPreview = menuOpen && snap.showStatusToast && !toastSharesBadgePos;
    const bool showToast = snap.showStatusToast && (g_toastActive || showSeparateToastPreview);
    if (showSeparateToastPreview && !g_toastActive) toastAlpha = 1.0f;

    if (showToast) {
        BadgeAnchor effectiveAnchor = BadgeAnchor::BottomLeft;
        int curX = -1;
        int curY = -1;
        bool* applyOncePtr = nullptr;
        bool draggableNow = false;
        int slot = 0;

        if (toastSharesBadgePos) {
            effectiveAnchor = static_cast<BadgeAnchor>(snap.badgeAnchor);
            curX = snap.badgeCustomX;
            curY = snap.badgeCustomY;
            applyOncePtr = &g_applyBadgeCustomPosOnce;
            draggableNow = (effectiveAnchor == BadgeAnchor::Custom) && menuOpen;
            if (effectiveAnchor == BadgeAnchor::Custom) ReleaseToastSlot();
            else slot = AcquireToastSlot(static_cast<int>(effectiveAnchor));
        }
        else {
            effectiveAnchor = static_cast<BadgeAnchor>(snap.statusToastAnchor - 1);
            curX = snap.statusToastCustomX;
            curY = snap.statusToastCustomY;
            applyOncePtr = &g_applyToastCustomPosOnce;
            draggableNow = (effectiveAnchor == BadgeAnchor::Custom) && menuOpen;
            if (effectiveAnchor == BadgeAnchor::Custom) ReleaseToastSlot();
            else slot = AcquireToastSlot(static_cast<int>(effectiveAnchor));
        }

        const int origX = curX;
        const int origY = curY;
        PositionBadgeWindow(io, effectiveAnchor, slot, slotStride,
            curX, curY, draggableNow, *applyOncePtr);
        if (curX != origX || curY != origY) {
            std::lock_guard<std::mutex> lock(g_cfgMutex);
            if (toastSharesBadgePos) {
                g_cfg.badgeCustomX = curX;
                g_cfg.badgeCustomY = curY;
                snap.badgeCustomX = curX;
                snap.badgeCustomY = curY;
            }
            else {
                g_cfg.statusToastCustomX = curX;
                g_cfg.statusToastCustomY = curY;
                snap.statusToastCustomX = curX;
                snap.statusToastCustomY = curY;
            }
            g_cfgVersion.fetch_add(1, std::memory_order_release);
        }

        ImGuiWindowFlags toastFlags =
            ImGuiWindowFlags_NoDecoration |
            ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoFocusOnAppearing |
            ImGuiWindowFlags_NoNav;
        if (!draggableNow) {
            toastFlags |= ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove;
        }

        ImGui::SetNextWindowBgAlpha(0.76f * toastAlpha);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, toastAlpha);
        if (ImGui::Begin("##TranquilityStatusToast", nullptr, toastFlags)) {
            const std::string statusText = BuildEnabledStatusText(snap, modEnabled);
            if (draggableNow) {
                ImGui::Text("%s: %s  (Drag to move)", displayModTitle, statusText.c_str());
            }
            else {
                ImGui::Text("%s: %s", displayModTitle, statusText.c_str());
            }

            if (draggableNow) {
                const ImVec2 winPos = ImGui::GetWindowPos();
                const float maxX = (std::max)(0.0f, io.DisplaySize.x - 40.0f);
                const float maxY = (std::max)(0.0f, io.DisplaySize.y - 20.0f);
                const int nx = static_cast<int>(std::clamp(winPos.x, 0.0f, maxX));
                const int ny = static_cast<int>(std::clamp(winPos.y, 0.0f, maxY));
                bool& dirtyRef = toastSharesBadgePos ? g_badgePosDirty : g_toastPosDirty;
                if (nx != curX || ny != curY) {
                    {
                        std::lock_guard<std::mutex> lock(g_cfgMutex);
                        if (toastSharesBadgePos) {
                            g_cfg.badgeCustomX = nx;
                            g_cfg.badgeCustomY = ny;
                        }
                        else {
                            g_cfg.statusToastCustomX = nx;
                            g_cfg.statusToastCustomY = ny;
                        }
                        g_cfgVersion.fetch_add(1, std::memory_order_release);
                    }
                    dirtyRef = true;
                }
                if (dirtyRef && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    SaveConfig();
                    dirtyRef = false;
                }
            }
        }
        ImGui::End();
        ImGui::PopStyleVar();
    }
    else {
        ReleaseToastSlot();
    }

    // 3. First-Time Keybind Setup popup
    if (setupOpen) {
        const int slot = AcquireSetupSlot();
        const float offset = static_cast<float>(slot) * 40.0f;
        ImGui::SetNextWindowPos(
            ImVec2(io.DisplaySize.x * 0.5f + offset, io.DisplaySize.y * 0.5f + offset),
            ImGuiCond_FirstUseEver,
            ImVec2(0.5f, 0.5f)
        );
        ImGui::SetNextWindowSize(ImVec2(450.0f, 0.0f), ImGuiCond_FirstUseEver);

        if (ImGui::Begin("Tranquility - First-Time Setup", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse)) {
            ImGui::TextWrapped("Set your shortcuts for Tranquility. Supports single keys or modifier + key combinations (e.g. L-Ctrl + F7).");
            ImGui::TextDisabled("Use distinct shortcuts if multiple ASI mods are installed.");
            ImGui::Separator();

            const int target = g_rebindTarget.load(std::memory_order_relaxed);
            const std::string heldMods = (target != static_cast<int>(RebindTarget::None))
                ? FormatModifiers(GetCurrentModifiers()) : "";

            DrawRebindButton("Enable/Disable Mod", RebindTarget::ToggleModKey, target, heldMods, FormatKeyBind(snap.toggleModBind), "(Click to Rebind)");
            DrawRebindButton("Overlay Menu", RebindTarget::MenuKey, target, heldMods, FormatKeyBind(snap.menuBind), "(Click to Rebind)");

            ImGui::Separator();

            if (ImGui::Button("Save & Continue")) {
                SetRebindTarget(RebindTarget::None);
                {
                    std::lock_guard<std::mutex> lock(g_cfgMutex);
                    g_cfg.keybindsConfigured = true;
                    SyncFastConfigAtomicsLocked();
                    g_cfgVersion.fetch_add(1, std::memory_order_release);
                }
                SaveConfig();
                g_firstTimeSetupOpen.store(false, std::memory_order_relaxed);
                ReleaseSetupSlot();
            }
            ImGui::SameLine();
            if (ImGui::Button("Reset Defaults (F7 / L-Ctrl + F7)")) {
                std::lock_guard<std::mutex> lock(g_cfgMutex);
                g_cfg.toggleModBind = { VK_F7, MOD_NONE };
                g_cfg.menuBind = { VK_F7, MOD_LCTRL };
                SyncFastConfigAtomicsLocked();
                g_cfgVersion.fetch_add(1, std::memory_order_release);
            }
        }
        ImGui::End();
    }
    else {
        ReleaseSetupSlot();
    }

    // 3b. New Update Available popup (non-forced, with changelog & restart reminder)
    if (updatePopupOpen) {
        const UpdateInfo& updSnap = GetCachedUpdateInfo();
        const bool workerBusy = g_updateWorkerRunning.load(std::memory_order_relaxed);
        const bool installedInSession = g_updateInstalledInSession.load(std::memory_order_acquire);

        const int slot = AcquireUpdateSlot();
        const float offset = static_cast<float>(slot) * 40.0f;
        ImGui::SetNextWindowPos(
            ImVec2(io.DisplaySize.x * 0.5f + offset, io.DisplaySize.y * 0.5f + offset),
            ImGuiCond_FirstUseEver,
            ImVec2(0.5f, 0.5f)
        );
        ImGui::SetNextWindowSize(ImVec2(480.0f, 0.0f), ImGuiCond_FirstUseEver);

        bool popupKeepOpen = true;
        const char* popupTitle = kIsTestBuild
            ? "Tranquility [TEST] - New Update Available"
            : "Tranquility - New Update Available";
        if (ImGui::Begin(popupTitle, &popupKeepOpen, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse)) {
            if (kIsTestBuild) {
                ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "[TEST BUILD]");
                ImGui::SameLine();
            }
            ImGui::Text("Current: v%s  ->  Latest: v%s", kModVersion, updSnap.latestVersion.c_str());
            ImGui::Separator();

            ImGui::TextDisabled("Changelog:");
            ImGui::BeginChild("##TranquilityChangelogScroll", ImVec2(455.0f, 150.0f), ImGuiChildFlags_Borders);
            const float wrapWidth = ImGui::GetContentRegionAvail().x;
            DrawChangelogWithLinks(updSnap.changelog, wrapWidth);
            ImGui::EndChild();

            ImGui::Separator();

            if (updSnap.state == UpdateState::Downloading) {
                float frac = 0.0f;
                if (updSnap.totalBytes > 0) {
                    frac = std::clamp(static_cast<float>(updSnap.bytesDownloaded) / static_cast<float>(updSnap.totalBytes), 0.0f, 1.0f);
                }
                ImGui::ProgressBar(frac, ImVec2(-1.0f, 0.0f));
                ImGui::TextDisabled("%s", updSnap.statusMessage.c_str());
            }
            else if (updSnap.state == UpdateState::Installed || installedInSession) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.95f, 0.45f, 1.0f));
                ImGui::TextWrapped("Update installed (v%s). Restart Tekken 8 to apply the new version.", updSnap.latestVersion.c_str());
                ImGui::PopStyleColor();

                if (!updSnap.backupAsiName.empty()) {
                    ImGui::TextDisabled("Backup saved: %s%s%s",
                        updSnap.backupAsiName.c_str(),
                        updSnap.backupIniName.empty() ? "" : " & ",
                        updSnap.backupIniName.c_str());
                }
                ImGui::TextDisabled("You can keep using the mod normally during this session.");

                if (ImGui::Button("Close")) {
                    popupKeepOpen = false;
                }
            }
            else if (updSnap.state == UpdateState::Error) {
                ImGui::TextColored(ImVec4(1.0f, 0.38f, 0.38f, 1.0f), "Update failed: %s", updSnap.statusMessage.c_str());
                ImGui::BeginDisabled(workerBusy);
                if (ImGui::Button("Retry")) {
                    StartUpdateDownloadAsync();
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::Button("Open Release Page") && IsHttpOrHttpsUrl(updSnap.releasePageUrl, kIsTestBuild)) {
                    g_pendingShellUrl = updSnap.releasePageUrl;
                }
                ImGui::SameLine();
                if (ImGui::Button("Close")) {
                    popupKeepOpen = false;
                }
            }
            else {
                ImGui::TextDisabled("Your settings will be preserved. The new version applies on next launch.");
                ImGui::BeginDisabled(workerBusy || updSnap.downloadUrl.empty());
                if (ImGui::Button("Update Now")) {
                    StartUpdateDownloadAsync();
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::Button("Later")) {
                    popupKeepOpen = false;
                }
                ImGui::SameLine();
                if (ImGui::Button("Don't Show Again")) {
                    {
                        std::lock_guard<std::mutex> lock(g_cfgMutex);
                        g_cfg.checkForUpdatesOnLaunch = false;
                        g_cfgVersion.fetch_add(1, std::memory_order_release);
                    }
                    SaveConfig();
                    popupKeepOpen = false;
                }
            }
        }
        ImGui::End();

        if (!popupKeepOpen) {
            g_updatePopupOpen.store(false, std::memory_order_relaxed);
            ReleaseUpdateSlot();
        }
    }
    else {
        ReleaseUpdateSlot();
    }

    // 4. Settings GUI window (with progressive disclosure)
    if (menuOpen) {
        bool open = true;
        ImGui::SetNextWindowSize(ImVec2(430.0f, 0.0f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSizeConstraints(
            ImVec2(430.0f, 120.0f),
            ImVec2(640.0f, (std::max)(240.0f, io.DisplaySize.y - 40.0f))
        );
        if (ImGui::Begin(displayModTitle, &open, ImGuiWindowFlags_AlwaysAutoResize)) {
            bool optionsChanged = false;
            bool configChanged = false;
            bool resetShortcutsClicked = false;
            bool resetBadgePosClicked = false;
            bool resetToastPosClicked = false;

            static constexpr const char* kTargetLabels[] = {
                "Left Player (P1)",
                "Right Player (P2)",
                "Both Players"
            };

            // --- Primary Controls ---
            bool enabledBox = modEnabled;
            ImGui::BeginDisabled(!resolverReady);
            if (ImGui::Checkbox("Enable Mod", &enabledBox)) {
                SetModEnabledState(enabledBox);
            }
            ImGui::EndDisabled();
            HelpMarker("Enables or disables Tranquility regardless of individual settings.");

            if (ImGui::Checkbox("Enable Mod on Launch", &snap.enableOnLaunch)) configChanged = true;
            HelpMarker("Automatically enables Tranquility when Tekken 8 starts.");

            ImGui::Separator();

            // --- Collapsible Section 1: Battle HUD (Open by default) ---
            if (ImGui::CollapsingHeader("Battle HUD", ImGuiTreeNodeFlags_DefaultOpen)) {
                if (ImGui::Checkbox("Hide Player Names", &snap.hidePlayerNames)) {
                    optionsChanged = true;
                }
                HelpMarker("Replaces player names with character names on the Loading Screen, in Battle, and on the Post-Match Screen, and hides platform/ghost icons in Battle - useful for clean recordings and replays.");

                if (snap.hidePlayerNames) {
                    ImGui::Indent(16.0f);
                    int targetPlayerIdx = snap.targetPlayer - 1;
                    ImGui::SetNextItemWidth(180.0f);
                    if (ImGui::Combo("Target Player (Names)", &targetPlayerIdx, kTargetLabels, 3)) {
                        snap.targetPlayer = targetPlayerIdx + 1;
                        optionsChanged = true;
                    }
                    HelpMarker("Determines which player's name is hidden.");

                    if (ImGui::Button("Rescan Character Names") && resolverReady) {
                        if (!g_peGameThreadSeen.load(std::memory_order_relaxed)) {
                            g_charScanUiState.store(static_cast<int>(CharScanUiState::HookInactive), std::memory_order_relaxed);
                            TriggerProcessEventRecoveryAsync();
                        }
                        else {
                            g_charScanUiState.store(static_cast<int>(CharScanUiState::Scanning), std::memory_order_relaxed);
                        }
                        g_rescanCharNamesRequested.store(true, std::memory_order_release);
                    }
                    ImGui::SameLine();
                    const int liveCount = g_liveCharCodesCount.load(std::memory_order_relaxed);
                    const auto scanState = static_cast<CharScanUiState>(g_charScanUiState.load(std::memory_order_relaxed));
                    const bool showFeedback = GetTickCount64() < g_rescanFeedbackUntilTick.load(std::memory_order_relaxed);

                    if (scanState == CharScanUiState::HookInactive) {
                        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f), "(Reconnecting hook...)");
                    }
                    else if (scanState == CharScanUiState::Scanning) {
                        ImGui::TextDisabled("(Rescanning...)");
                    }
                    else if (scanState == CharScanUiState::Ready && liveCount > 0) {
                        if (showFeedback) {
                            ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.45f, 1.0f), "(Rescanned: %d fighters)", liveCount);
                        }
                        else {
                            ImGui::TextDisabled("(Auto: %d fighters)", liveCount);
                        }
                    }
                    else if (scanState == CharScanUiState::MissingRefs) {
                        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "(Refs missing - retry in menu)");
                    }
                    else if (scanState == CharScanUiState::LocNotReady) {
                        ImGui::TextDisabled("(Localization not loaded yet)");
                    }
                    else if (scanState == CharScanUiState::ZeroResolved) {
                        ImGui::TextDisabled("(Auto: 0 resolved)");
                    }
                    else {
                        ImGui::TextDisabled("(Waiting for localization...)");
                    }
                    HelpMarker("Character names are automatically pulled from Tekken 8's live localization tables once loaded. Click to rescan if names failed to load, show 0 resolved, or need a manual refresh.");
                    ImGui::Unindent(16.0f);
                }

                if (ImGui::Checkbox("Hide Player Ranks", &snap.hidePlayerRanks)) optionsChanged = true;
                HelpMarker("Hides player ranks on Character Select, the Loading Screen, and in Battle, with optional toggles below for Main Menu, Player Match, and Session List. Also hides Promotion/Demotion Chance text underneath ranks in Battle.");

                if (snap.hidePlayerRanks) {
                    ImGui::Indent(16.0f);
                    int targetRanksIdx = snap.targetRanks - 1;
                    ImGui::SetNextItemWidth(180.0f);
                    if (ImGui::Combo("Target Player (Ranks)", &targetRanksIdx, kTargetLabels, 3)) {
                        snap.targetRanks = targetRanksIdx + 1;
                        optionsChanged = true;
                    }
                    HelpMarker("Determines which player's rank is hidden in Battle HUD and on the Loading Screen.");

                    if (ImGui::Checkbox("Hide Rank on Main Menu", &snap.hideMainMenuRank)) optionsChanged = true;
                    HelpMarker("Hides your rank badge on the Main Menu.");

                    if (ImGui::Checkbox("Hide Rank in Player Match", &snap.hidePlayerMatchRank)) optionsChanged = true;
                    HelpMarker("Hides player rank badges on the Player Match lobby VS banner and Member List.");

                    if (ImGui::Checkbox("Hide Rank in Session List", &snap.hideSessionListRank)) optionsChanged = true;
                    HelpMarker("Hides host rank badges on the Player Match Session List browser.");
                    ImGui::Unindent(16.0f);
                }

                if (ImGui::Checkbox("Hide Promotion/Demotion Chance (HUD)", &snap.hideRankChanceHud)) optionsChanged = true;
                HelpMarker("Hides the Promotion/Demotion Chance text underneath ranks and its fiery red/blue rank animation in Battle while keeping the rank badge visible.");

                if (snap.hideRankChanceHud) {
                    ImGui::Indent(16.0f);
                    int targetRankChanceIdx = snap.targetRankChanceHud - 1;
                    ImGui::SetNextItemWidth(180.0f);
                    if (ImGui::Combo("Target Player (Rank Chance)", &targetRankChanceIdx, kTargetLabels, 3)) {
                        snap.targetRankChanceHud = targetRankChanceIdx + 1;
                        optionsChanged = true;
                    }
                    HelpMarker("Determines which player's Promotion/Demotion Chance text and rank animation are hidden.");
                    ImGui::Unindent(16.0f);
                }

                if (ImGui::Checkbox("Hide Player Title Plates", &snap.hidePlayerPanels)) optionsChanged = true;
                HelpMarker("Hides player title plates shown in Battle.");

                if (snap.hidePlayerPanels) {
                    ImGui::Indent(16.0f);
                    int targetPanelIdx = snap.targetPanel - 1;
                    ImGui::SetNextItemWidth(180.0f);
                    if (ImGui::Combo("Target Player (Plates)", &targetPanelIdx, kTargetLabels, 3)) {
                        snap.targetPanel = targetPanelIdx + 1;
                        optionsChanged = true;
                    }
                    HelpMarker("Determines which player's title plate is hidden.");
                    ImGui::Unindent(16.0f);
                }

                if (snap.hidePlayerRanks) {
                    ImGui::Indent(16.0f);
                    ImGui::TextUnformatted("Title Plate Offset");
                    HelpMarker("Adjusts the horizontal distance of Player Title Plates from their default position when player ranks are hidden. Use the slider, - / + buttons, or enter a number directly.");

                    if (ImGui::Button("-##PanelOffsetDec", ImVec2(24.0f, 0.0f))) {
                        if (snap.panelOffset > 0) {
                            --snap.panelOffset;
                            optionsChanged = true;
                        }
                    }

                    ImGui::SameLine(0.0f, 4.0f);
                    ImGui::SetNextItemWidth(140.0f);
                    if (ImGui::SliderInt("##PanelOffsetSlider", &snap.panelOffset, 0, 625)) optionsChanged = true;

                    ImGui::SameLine(0.0f, 4.0f);
                    if (ImGui::Button("+##PanelOffsetInc", ImVec2(24.0f, 0.0f))) {
                        if (snap.panelOffset < 625) {
                            ++snap.panelOffset;
                            optionsChanged = true;
                        }
                    }

                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(60.0f);
                    if (ImGui::InputInt("##PanelOffsetInput", &snap.panelOffset, 0, 0)) {
                        snap.panelOffset = std::clamp(snap.panelOffset, 0, 625);
                        optionsChanged = true;
                    }

                    ImGui::SameLine();
                    if (ImGui::Button("Reset##PanelOffset")) {
                        snap.panelOffset = kDefaultPanelOffset;
                        optionsChanged = true;
                    }
                    ImGui::Unindent(16.0f);
                }

                if (ImGui::Checkbox("Hide Tekken Prowess", &snap.hideTekkenPower)) optionsChanged = true;
                HelpMarker("Hides Tekken Prowess/Power in Battle and on the Loading Screen.");

                if (snap.hideTekkenPower) {
                    ImGui::Indent(16.0f);
                    int targetPowerIdx = snap.targetPower - 1;
                    ImGui::SetNextItemWidth(180.0f);
                    if (ImGui::Combo("Target Player (Prowess)", &targetPowerIdx, kTargetLabels, 3)) {
                        snap.targetPower = targetPowerIdx + 1;
                        optionsChanged = true;
                    }
                    HelpMarker("Determines which player's Tekken Prowess is hidden.");
                    ImGui::Unindent(16.0f);
                }

                if (ImGui::Checkbox("Hide Win Streaks", &snap.hideWinStreaks)) optionsChanged = true;
                HelpMarker("Hides Win Streaks that appear at the bottom of the screen.");

                if (snap.hideWinStreaks) {
                    ImGui::Indent(16.0f);
                    int targetWinsIdx = snap.targetWins - 1;
                    ImGui::SetNextItemWidth(180.0f);
                    if (ImGui::Combo("Target Player (Streaks)", &targetWinsIdx, kTargetLabels, 3)) {
                        snap.targetWins = targetWinsIdx + 1;
                        optionsChanged = true;
                    }
                    HelpMarker("Determines which player's win streak is hidden.");
                    ImGui::Unindent(16.0f);
                }
            }

            // --- Collapsible Section 2: Match Screens (Open by default) ---
            if (ImGui::CollapsingHeader("Match Screens", ImGuiTreeNodeFlags_DefaultOpen)) {
                if (ImGui::Checkbox("Hide Top Stats", &snap.hideTopStats)) optionsChanged = true;
                HelpMarker("Hides the Top Stats list on the Loading Screen.");

                if (snap.hideTopStats) {
                    ImGui::Indent(16.0f);
                    int targetTopStatsIdx = snap.targetTopStats - 1;
                    ImGui::SetNextItemWidth(180.0f);
                    if (ImGui::Combo("Target Player (Top Stats)", &targetTopStatsIdx, kTargetLabels, 3)) {
                        snap.targetTopStats = targetTopStatsIdx + 1;
                        optionsChanged = true;
                    }
                    HelpMarker("Determines which player's Top Stats are hidden on the Loading Screen.");
                    ImGui::Unindent(16.0f);
                }

                if (ImGui::Checkbox("Hide Promotion/Demotion Intro Prompts", &snap.hideRankPrompts)) optionsChanged = true;
                HelpMarker("Hides the 'PROMOTION CHANCE' and 'DEMOTION CHANCE' banners during the match intro.");

                if (ImGui::Checkbox("Hide Rank Progress Bar", &snap.hideProgressBar)) optionsChanged = true;
                HelpMarker("Hides the rank progress bar that moves up and down on the post-match screen and mutes its point-counting sound effect.");

                if (ImGui::Checkbox("Hide Rank Promotions", &snap.hideRankPromotions)) optionsChanged = true;
                HelpMarker("Hides standard rank promotion pop-ups after a match and mutes the God of Destruction (1 to 8) promotion sound effects. To hide milestone pop-ups, enable 'Hide First-Time Rank-Up Popup' below.");

                if (ImGui::Checkbox("Hide First-Time Rank-Up Popup", &snap.hideInitialRankPopup)) optionsChanged = true;
                HelpMarker("Hides and automatically dismisses the 'This is the first time you've reached this rank' milestone popup after a match.");

                if (ImGui::Checkbox("Hide Points Breakdown", &snap.hideRankPoints)) optionsChanged = true;
                HelpMarker("Hides the Rank Points and Base Points breakdown on the post-match screen.");
            }

            // --- Collapsible Section 3: Notifications ---
            if (ImGui::CollapsingHeader("Notifications")) {
                ImGui::TextDisabled("Startup Confirmation Badge");

                if (ImGui::Checkbox("Show Startup Badge", &snap.showStartupBadge)) configChanged = true;
                if (ImGui::SliderInt("Badge Duration (sec)", &snap.startupBadgeSeconds, 1, 15)) configChanged = true;

                static constexpr const char* kAnchorLabels[] = {
                    "Bottom-Left (Auto-Stack)",
                    "Bottom-Right (Auto-Stack)",
                    "Top-Left (Auto-Stack)",
                    "Top-Right (Auto-Stack)",
                    "Custom (Draggable)"
                };
                if (ImGui::Combo("Badge Position", &snap.badgeAnchor, kAnchorLabels, 5)) {
                    ReleaseBadgeSlot();
                    if (snap.badgeAnchor == static_cast<int>(BadgeAnchor::Custom)) {
                        g_applyBadgeCustomPosOnce = true;
                    }
                    configChanged = true;
                }

                if (snap.badgeAnchor == static_cast<int>(BadgeAnchor::Custom)) {
                    if (ImGui::Button("Reset Custom Badge Position")) {
                        snap.badgeCustomX = 12;
                        snap.badgeCustomY = static_cast<int>(std::clamp(io.DisplaySize.y - 52.0f, 12.0f, (std::max)(12.0f, io.DisplaySize.y - 20.0f)));
                        g_applyBadgeCustomPosOnce = true;
                        resetBadgePosClicked = true;
                        configChanged = true;
                    }
                }

                ImGui::Separator();
                ImGui::TextDisabled("Enable/Disable Status Overlay");

                if (ImGui::Checkbox("Show Status on Enable/Disable", &snap.showStatusToast)) configChanged = true;
                if (ImGui::SliderInt("Status Duration (sec)", &snap.statusToastSeconds, 1, 15)) configChanged = true;

                static constexpr const char* kToastAnchorLabels[] = {
                    "Same as Startup Badge",
                    "Bottom-Left (Auto-Stack)",
                    "Bottom-Right (Auto-Stack)",
                    "Top-Left (Auto-Stack)",
                    "Top-Right (Auto-Stack)",
                    "Custom (Draggable)"
                };
                if (ImGui::Combo("Status Position", &snap.statusToastAnchor, kToastAnchorLabels, 6)) {
                    ReleaseToastSlot();
                    if (snap.statusToastAnchor == static_cast<int>(StatusToastAnchor::Custom)) {
                        g_applyToastCustomPosOnce = true;
                    }
                    configChanged = true;
                }
                HelpMarker("Follows the Startup Badge position by default, or select an independent corner/custom draggable position.");

                if (snap.statusToastAnchor == static_cast<int>(StatusToastAnchor::Custom)) {
                    if (ImGui::Button("Reset Custom Status Position")) {
                        snap.statusToastCustomX = 12;
                        snap.statusToastCustomY = static_cast<int>(std::clamp(io.DisplaySize.y - 92.0f, 12.0f, (std::max)(12.0f, io.DisplaySize.y - 20.0f)));
                        g_applyToastCustomPosOnce = true;
                        resetToastPosClicked = true;
                        configChanged = true;
                    }
                }
            }

            // --- Collapsible Section 4: Shortcuts ---
            if (ImGui::CollapsingHeader("Shortcuts")) {
                if (ImGui::Checkbox("Enable Mod Toggle Keybind", &snap.enableToggleKeybind)) configChanged = true;

                const int target = g_rebindTarget.load(std::memory_order_relaxed);
                const std::string heldMods = (target != static_cast<int>(RebindTarget::None))
                    ? FormatModifiers(GetCurrentModifiers()) : "";

                DrawRebindButton("Enable/Disable Mod", RebindTarget::ToggleModKey, target, heldMods, FormatKeyBind(snap.toggleModBind), "(Rebind)");
                DrawRebindButton("Overlay Menu", RebindTarget::MenuKey, target, heldMods, FormatKeyBind(snap.menuBind), "(Rebind)");

                if (ImGui::Button("Reset Shortcuts (F7 / L-Ctrl + F7)")) {
                    snap.toggleModBind = { VK_F7, MOD_NONE };
                    snap.menuBind = { VK_F7, MOD_LCTRL };
                    resetShortcutsClicked = true;
                    configChanged = true;
                }
            }

            // --- Collapsible Section 5: Updates ---
            if (ImGui::CollapsingHeader("Updates")) {
                const UpdateInfo& updSnap = GetCachedUpdateInfo();

                ImGui::TextDisabled("Current Version: v%s", kModVersion);
                if (kIsTestBuild) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "[TEST]");
                    if (!snap.customUpdateUrl.empty()) {
                        ImGui::SameLine();
                        ImGui::TextDisabled("(Custom UpdateUrl)");
                    }
                }

                if (ImGui::Checkbox("Check for Updates on Launch", &snap.checkForUpdatesOnLaunch)) configChanged = true;
                HelpMarker("Automatically checks GitHub Releases on startup and opens a prompt if a newer version is available.");

                if (ImGui::Checkbox("Keep Old Version Backups (.old)", &snap.keepOldBackups)) configChanged = true;
                HelpMarker("Saves your previous .asi and .ini as Tranquility_vX.Y.Z.asi.old and Tranquility_vX.Y.Z.ini.old when updating so you can manually revert if needed. Uncheck to automatically remove old backups on next launch.");

                const bool workerBusy = g_updateWorkerRunning.load(std::memory_order_relaxed);
                ImGui::BeginDisabled(workerBusy);
                if (ImGui::Button("Check for Updates")) {
                    StartUpdateCheckAsync(true);
                }
                ImGui::EndDisabled();

                if (updSnap.state == UpdateState::Available && !updatePopupOpen) {
                    ImGui::SameLine();
                    if (ImGui::Button("View Update")) {
                        g_updatePopupOpen.store(true, std::memory_order_relaxed);
                    }
                }

                if (!updSnap.statusMessage.empty()) {
                    if (updSnap.state == UpdateState::Error) {
                        ImGui::TextColored(ImVec4(1.0f, 0.38f, 0.38f, 1.0f), "%s", updSnap.statusMessage.c_str());
                    }
                    else if (updSnap.state == UpdateState::Installed || updSnap.state == UpdateState::Available) {
                        ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.45f, 1.0f), "%s", updSnap.statusMessage.c_str());
                    }
                    else {
                        ImGui::TextDisabled("%s", updSnap.statusMessage.c_str());
                    }
                }
            }

            // --- Footer (Error state, Credits & Version) ---
            if (resolverDone && !resolverReady) {
                ImGui::Separator();
                const std::string statusStr = GetResolverStatusCopy();
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Error: %s", statusStr.c_str());
            }

            ImGui::Separator();
            ImGui::TextDisabled("Credits:");
            ImGui::SameLine(0.0f, 4.0f);
            TextLink("Koenji", "https://github.com/koenjicode/TK8-Tranquility");
            ImGui::SameLine(0.0f, 4.0f);
            ImGui::TextDisabled("(Original)");
            ImGui::SameLine(0.0f, 6.0f);
            {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float r = 1.8f;
                const float cy = p.y + ImGui::GetTextLineHeight() * 0.5f;
                ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + r, cy), r, ImGui::GetColorU32(ImGuiCol_TextDisabled));
                ImGui::Dummy(ImVec2(r * 2.0f, ImGui::GetTextLineHeight()));
            }
            ImGui::SameLine(0.0f, 6.0f);
            TextLink("corkgp", "https://corkgp.carrd.co/");
            ImGui::SameLine(0.0f, 4.0f);
            ImGui::TextDisabled("(ASI Port)");

            // Version number in footer (right-aligned on the same row)
            {
                char verText[32]{};
                std::snprintf(verText, sizeof(verText), kIsTestBuild ? "v%s [TEST]" : "v%s", kModVersion);
                const float verWidth = ImGui::CalcTextSize(verText).x;
                const float targetX = ImGui::GetWindowContentRegionMax().x - verWidth;
                if (targetX > ImGui::GetCursorPosX() + 12.0f) {
                    ImGui::SameLine();
                    ImGui::SetCursorPosX(targetX);
                }
                if (kIsTestBuild) {
                    ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "%s", verText);
                }
                else {
                    ImGui::TextDisabled("%s", verText);
                }
            }

            if (optionsChanged || configChanged) {
                {
                    std::lock_guard<std::mutex> lock(g_cfgMutex);
                    const KeyBind curToggleBind = g_cfg.toggleModBind;
                    const KeyBind curMenuBind = g_cfg.menuBind;
                    const bool curKeybindsConfigured = g_cfg.keybindsConfigured;
                    const int curBadgeX = g_cfg.badgeCustomX;
                    const int curBadgeY = g_cfg.badgeCustomY;
                    const int curToastX = g_cfg.statusToastCustomX;
                    const int curToastY = g_cfg.statusToastCustomY;
                    const std::string curCustomUrl = g_cfg.customUpdateUrl;

                    g_cfg = snap;
                    if (!resetShortcutsClicked) {
                        g_cfg.toggleModBind = curToggleBind;
                        g_cfg.menuBind = curMenuBind;
                    }
                    g_cfg.keybindsConfigured = curKeybindsConfigured;
                    if (!resetBadgePosClicked) {
                        g_cfg.badgeCustomX = curBadgeX;
                        g_cfg.badgeCustomY = curBadgeY;
                    }
                    if (!resetToastPosClicked) {
                        g_cfg.statusToastCustomX = curToastX;
                        g_cfg.statusToastCustomY = curToastY;
                    }
                    g_cfg.customUpdateUrl = curCustomUrl;
                    SyncFastConfigAtomicsLocked();
                    SyncHideFlagsFast(g_cfg, modEnabled);
                }
                SaveConfig();
                if (optionsChanged && modEnabled && resolverReady) {
                    g_fastToggleDirty.store(true, std::memory_order_release);
                    g_applyRequested.store(true, std::memory_order_release);
                }
            }
        }
        ImGui::End();

        if (!open) {
            SetRebindTarget(RebindTarget::None);
            g_menuOpen.store(false, std::memory_order_relaxed);
        }
    }
}

static void EnsureWndProcHooked(HWND hwnd) {
    if (!hwnd || g_origWndProc.load(std::memory_order_acquire)) return;
    WNDPROC curProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(hwnd, GWLP_WNDPROC));
    if (curProc && curProc != hkWndProc) {
        g_origWndProc.store(curProc, std::memory_order_release);
        SetLastError(0);
        WNDPROC prevProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(hkWndProc))
            );
        if (prevProc == nullptr && GetLastError() != 0) {
            // Subclassing failed; clear so a future Present can retry
            g_origWndProc.store(nullptr, std::memory_order_release);
            return;
        }
        if (prevProc && prevProc != hkWndProc) {
            g_origWndProc.store(prevProc, std::memory_order_release);
        }
    }
}

static bool InitImGuiDX12(IDXGISwapChain3* swapChain) {
    ID3D12Device* dev = g_device.load(std::memory_order_acquire);
    ID3D12CommandQueue* queue = g_commandQueue.load(std::memory_order_acquire);
    if (!dev || !queue || g_imguiInitTries >= 5) return false;

    DXGI_SWAP_CHAIN_DESC sd{};
    if (FAILED(swapChain->GetDesc(&sd)) || sd.BufferCount == 0 || !sd.OutputWindow) return false;

    HWND expectedHwnd = g_unrealHwnd.load(std::memory_order_relaxed);
    if (expectedHwnd && sd.OutputWindow != expectedHwnd) return false;

    ++g_imguiInitTries;

    g_hwnd = sd.OutputWindow;
    if (!g_peGameThreadSeen.load(std::memory_order_acquire)) {
        const DWORD hwndTid = GetWindowThreadProcessId(g_hwnd, nullptr);
        if (hwndTid != 0) {
            g_gameThreadId.store(hwndTid, std::memory_order_relaxed);
        }
    }

    D3D12_DESCRIPTOR_HEAP_DESC srvDesc{};
    srvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvDesc.NumDescriptors = 64;
    srvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(dev->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&g_srvHeap))) || !g_srvHeap) {
        CleanupPartialImGuiInit();
        return false;
    }
    g_srvAllocator.Create(dev, g_srvHeap, 64);

    if (!CreateRenderTargets(swapChain) || g_frames.empty() || !g_frames[0].allocator) {
        CleanupPartialImGuiInit();
        return false;
    }

    if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_frames[0].allocator, nullptr, IID_PPV_ARGS(&g_cmdList))) || !g_cmdList) {
        CleanupPartialImGuiInit();
        return false;
    }
    g_cmdList->Close();

    if (FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence))) || !g_fence) {
        CleanupPartialImGuiInit();
        return false;
    }
    g_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_fenceEvent) {
        CleanupPartialImGuiInit();
        return false;
    }

    std::lock_guard<std::recursive_mutex> imguiLock(g_imguiMutex);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui::GetIO().IniFilename = nullptr;

    if (!ImGui_ImplWin32_Init(g_hwnd)) {
        ImGui::DestroyContext();
        CleanupPartialImGuiInit();
        return false;
    }

    ImGui_ImplDX12_InitInfo initInfo{};
    initInfo.Device = dev;
    initInfo.CommandQueue = queue;
    initInfo.NumFramesInFlight = static_cast<int>(sd.BufferCount);
    initInfo.RTVFormat = sd.BufferDesc.Format;
    initInfo.DSVFormat = DXGI_FORMAT_UNKNOWN;
    initInfo.SrvDescriptorHeap = g_srvHeap;
    initInfo.UserData = &g_srvAllocator;
    initInfo.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* outCpu, D3D12_GPU_DESCRIPTOR_HANDLE* outGpu) {
        static_cast<SrvHeapAllocator*>(info->UserData)->Alloc(outCpu, outGpu);
        };
    initInfo.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE) {
        static_cast<SrvHeapAllocator*>(info->UserData)->Free(cpu);
        };

    if (!ImGui_ImplDX12_Init(&initInfo)) {
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        CleanupPartialImGuiInit();
        return false;
    }

    g_swapChain = swapChain;
    g_rtvFormat = sd.BufferDesc.Format;
    g_numFramesInFlight = sd.BufferCount;
    g_reinitImGui = false;
    g_imguiReady.store(true, std::memory_order_release);
    return true;
}

static void __stdcall hkExecuteCommandLists(ID3D12CommandQueue* queue, UINT numLists, ID3D12CommandList* const* lists) {
    ID3D12Device* dev = g_device.load(std::memory_order_acquire);
    if (!g_commandQueue.load(std::memory_order_acquire) && dev && queue &&
        queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
        ID3D12Device* qDev = nullptr;
        if (SUCCEEDED(queue->GetDevice(IID_PPV_ARGS(&qDev)))) {
            bool sameDev = (qDev == dev);
            if (!sameDev) {
                IUnknown* unkA = nullptr;
                IUnknown* unkB = nullptr;
                if (SUCCEEDED(qDev->QueryInterface(IID_PPV_ARGS(&unkA))) &&
                    SUCCEEDED(dev->QueryInterface(IID_PPV_ARGS(&unkB)))) {
                    sameDev = (unkA == unkB);
                }
                if (unkA) unkA->Release();
                if (unkB) unkB->Release();
            }
            if (sameDev) {
                ID3D12CommandQueue* expected = nullptr;
                if (g_commandQueue.compare_exchange_strong(expected, queue, std::memory_order_release)) {
                    queue->AddRef();
                }
            }
            qDev->Release();
        }
    }
    oExecuteCommandLists(queue, numLists, lists);
}

static HRESULT __stdcall hkResizeBuffers(IDXGISwapChain3* swapChain, UINT bufferCount, UINT width, UINT height, DXGI_FORMAT newFormat, UINT flags) {
    {
        std::lock_guard<std::recursive_mutex> lock(g_dxMutex);
        if (g_imguiReady.load(std::memory_order_acquire) && (!g_swapChain || swapChain == g_swapChain)) {
            WaitForGpuIdle();
            ReleaseRenderTargets();
            g_recreateTargets = true;
            if ((newFormat != DXGI_FORMAT_UNKNOWN && g_rtvFormat != DXGI_FORMAT_UNKNOWN && newFormat != g_rtvFormat) ||
                (bufferCount != 0 && g_numFramesInFlight != 0 && bufferCount != g_numFramesInFlight)) {
                g_reinitImGui = true;
            }
        }
    }
    return oResizeBuffers(swapChain, bufferCount, width, height, newFormat, flags);
}

static HRESULT __stdcall hkPresent(IDXGISwapChain3* swapChain, UINT syncInterval, UINT flags) {
    if ((flags & DXGI_PRESENT_TEST) != 0) {
        return oPresent(swapChain, syncInterval, flags);
    }
    HWND hwndToHook = nullptr;
    std::string urlToOpen;
    if (!g_shuttingDown.load(std::memory_order_acquire)) {
        std::lock_guard<std::recursive_mutex> lock(g_dxMutex);

        bool targetSwapChain = (!g_swapChain || swapChain == g_swapChain);
        if (!targetSwapChain && g_hwnd) {
            DXGI_SWAP_CHAIN_DESC sd{};
            if (SUCCEEDED(swapChain->GetDesc(&sd)) && sd.OutputWindow == g_hwnd) {
                // Main swapchain was recreated on UnrealWindow (e.g. display mode / HDR switch)
                WaitForGpuIdle();
                ShutdownImGuiDX12();
                g_imguiInitTries = 0;
                targetSwapChain = true;
            }
        }

        if (targetSwapChain) {
            if (!g_device.load(std::memory_order_acquire)) {
                DXGI_SWAP_CHAIN_DESC sd{};
                HWND expectedHwnd = g_unrealHwnd.load(std::memory_order_relaxed);
                if (SUCCEEDED(swapChain->GetDesc(&sd)) && (!expectedHwnd || sd.OutputWindow == expectedHwnd)) {
                    ID3D12Device* dev = nullptr;
                    if (SUCCEEDED(swapChain->GetDevice(IID_PPV_ARGS(&dev))) && dev) {
                        ID3D12Device* expectedDev = nullptr;
                        if (!g_device.compare_exchange_strong(expectedDev, dev, std::memory_order_release)) {
                            dev->Release();
                        }
                    }
                }
            }

            if (g_reinitImGui && g_imguiReady.load(std::memory_order_acquire)) {
                WaitForGpuIdle();
                ShutdownImGuiDX12();
                g_imguiInitTries = 0;
            }

            if (!g_imguiReady.load(std::memory_order_acquire)) {
                if (g_device.load(std::memory_order_acquire) && g_commandQueue.load(std::memory_order_acquire)) {
                    InitImGuiDX12(swapChain);
                }
            }
            else if (g_recreateTargets) {
                CreateRenderTargets(swapChain);
            }

            if (g_imguiReady.load(std::memory_order_acquire) && g_hwnd && !g_origWndProc.load(std::memory_order_acquire)) {
                hwndToHook = g_hwnd;
            }

            ID3D12CommandQueue* queue = g_commandQueue.load(std::memory_order_acquire);
            if (g_imguiReady.load(std::memory_order_acquire) && queue && !g_frames.empty() && g_cmdList && g_fence && g_fenceEvent) {
                const bool uiIdle =
                    !g_menuOpen.load(std::memory_order_relaxed) &&
                    !g_firstTimeSetupOpen.load(std::memory_order_relaxed) &&
                    !g_updatePopupOpen.load(std::memory_order_relaxed) &&
                    !g_wasMenuOpen &&
                    !g_wasSetupOpen &&
                    !g_wasUpdatePopupOpen &&
                    !g_toastActive &&
                    (g_badgeExpired || !g_showStartupBadgeFast.load(std::memory_order_relaxed)) &&
                    (g_statusToastSeq.load(std::memory_order_acquire) == g_lastHandledToastSeq);

                if (!uiIdle) {
                    const UINT idx = swapChain->GetCurrentBackBufferIndex();
                    if (idx < g_frames.size() && g_frames[idx].renderTarget && g_frames[idx].allocator) {
                        FrameContext& ctx = g_frames[idx];
                        // Wait on GPU fence BEFORE taking g_imguiMutex so hkWndProc never stalls on GPU waits
                        const UINT64 completedBefore = g_fence->GetCompletedValue();
                        if (completedBefore != UINT64_MAX && ctx.fenceValue != 0 && completedBefore < ctx.fenceValue) {
                            if (SUCCEEDED(g_fence->SetEventOnCompletion(ctx.fenceValue, g_fenceEvent))) {
                                WaitForSingleObject(g_fenceEvent, 2000);
                            }
                        }

                        const UINT64 completedAfter = g_fence->GetCompletedValue();
                        const bool gpuReady = (completedAfter != UINT64_MAX) &&
                            (ctx.fenceValue == 0 || completedAfter >= ctx.fenceValue);

                        bool submitted = false;
                        {
                            std::lock_guard<std::recursive_mutex> imguiLock(g_imguiMutex);
                            ImGui_ImplDX12_NewFrame();
                            ImGui_ImplWin32_NewFrame();
                            ImGui::NewFrame();

                            DrawOverlays();

                            ImGui::Render();
                            ImDrawData* drawData = ImGui::GetDrawData();

                            if (!g_pendingShellUrl.empty()) {
                                urlToOpen.swap(g_pendingShellUrl);
                            }

                            if (gpuReady && drawData && drawData->CmdListsCount > 0 &&
                                SUCCEEDED(ctx.allocator->Reset()) &&
                                SUCCEEDED(g_cmdList->Reset(ctx.allocator, nullptr))) {
                                D3D12_RESOURCE_BARRIER barrier{};
                                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                                barrier.Transition.pResource = ctx.renderTarget;
                                barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                                barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
                                barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
                                g_cmdList->ResourceBarrier(1, &barrier);

                                g_cmdList->OMSetRenderTargets(1, &ctx.rtvHandle, FALSE, nullptr);
                                ID3D12DescriptorHeap* heaps[] = { g_srvHeap };
                                g_cmdList->SetDescriptorHeaps(1, heaps);

                                ImGui_ImplDX12_RenderDrawData(drawData, g_cmdList);

                                barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
                                barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
                                g_cmdList->ResourceBarrier(1, &barrier);
                                if (SUCCEEDED(g_cmdList->Close())) {
                                    submitted = true;
                                }
                            }
                        }

                        if (submitted) {
                            ID3D12CommandList* cmdLists[] = { g_cmdList };
                            if (oExecuteCommandLists) oExecuteCommandLists(queue, 1, cmdLists);
                            else queue->ExecuteCommandLists(1, cmdLists);

                            const UINT64 sig = ++g_fenceValue;
                            if (SUCCEEDED(queue->Signal(g_fence, sig))) {
                                ctx.fenceValue = sig;
                            }
                        }
                    }
                }
            }
        }
    }

    if (hwndToHook) {
        EnsureWndProcHooked(hwndToHook);
    }
    if (!urlToOpen.empty()) {
        OpenUrlAsync(urlToOpen);
    }

    return oPresent(swapChain, syncInterval, flags);
}

// ------------------------- Initialization -------------------------

static HANDLE OpenHookInitMutex() {
    wchar_t name[96]{};
    std::swprintf(name, sizeof(name) / sizeof(name[0]),
        L"Local\\TK8_ASI_HookInitMutex_%lu", GetCurrentProcessId());
    return CreateMutexW(nullptr, FALSE, name);
}

static void RunProcessEventRecoverySync() {
    if (g_peRecoverRunning.exchange(true, std::memory_order_acq_rel)) return;

    HWND liveHwnd = nullptr;
    DWORD liveTid = 0;
    if (FindGameWindowAndThread(&liveHwnd, &liveTid)) {
        g_unrealHwnd.store(liveHwnd, std::memory_order_relaxed);
        if (!g_peGameThreadSeen.load(std::memory_order_acquire)) {
            g_gameThreadId.store(liveTid, std::memory_order_relaxed);
        }
    }
    else {
        liveHwnd = g_unrealHwnd.load(std::memory_order_relaxed);
    }

    void* peAddr = g_peHookAddr.load(std::memory_order_acquire);
    if (!peAddr) {
        if (TryResolveUnrealRuntimeSEH(&peAddr) && peAddr) {
            g_peHookAddr.store(peAddr, std::memory_order_release);
        }
    }
    bool attachedOk = false;
    if (liveHwnd && peAddr) {
        HANDLE hInitMutex = OpenHookInitMutex();
        if (g_peIsHost.load(std::memory_order_acquire)) {
            bool locked = false;
            if (hInitMutex) {
                const DWORD w = WaitForSingleObject(hInitMutex, 15000);
                locked = (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED);
            }
            MH_STATUS enSt = MH_EnableHook(peAddr);
            if (enSt == MH_OK || enSt == MH_ERROR_ENABLED) {
                attachedOk = true;
            }
            else if (g_peBus) {
                ProcessEventFn newOrig = nullptr;
                MH_STATUS crSt = MH_CreateHook(
                    peAddr,
                    reinterpret_cast<void*>(&SharedProcessEventDispatch),
                    reinterpret_cast<void**>(&newOrig)
                );
                if (crSt == MH_OK) {
                    if (newOrig) g_peBus->originalProcessEvent = newOrig;
                    if (MH_EnableHook(peAddr) == MH_OK) {
                        attachedOk = true;
                    }
                    else {
                        MH_RemoveHook(peAddr);
                    }
                }
            }
            if (locked) ReleaseMutex(hInitMutex);
        }
        else {
            bool isHost = false;
            MH_STATUS st = MH_OK;
            if (AttachToSharedProcessEventBus(liveHwnd, peAddr, hInitMutex, &OnTranquilityProcessEvent, &isHost, &st)) {
                if (isHost) g_peIsHost.store(true, std::memory_order_release);
                attachedOk = true;
            }
        }
        if (hInitMutex) CloseHandle(hInitMutex);
    }

    if (attachedOk) {
        g_resolverReady.store(true, std::memory_order_release);
        if (g_charScanUiState.load(std::memory_order_relaxed) == static_cast<int>(CharScanUiState::HookInactive)) {
            g_charScanUiState.store(static_cast<int>(CharScanUiState::Scanning), std::memory_order_relaxed);
        }
    }
    g_urgentHideSweep.store(true, std::memory_order_release);
    g_applyRequested.store(true, std::memory_order_release);
    g_peRecoverRunning.store(false, std::memory_order_release);
}

static DWORD WINAPI RecoverProcessEventHookThread(LPVOID) {
    RunProcessEventRecoverySync();
    return 0;
}

static void TriggerProcessEventRecoveryAsync() {
    if (g_peRecoverRunning.load(std::memory_order_acquire)) return;
    HANDLE t = CreateThread(nullptr, 0, RecoverProcessEventHookThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

static DWORD WINAPI MainThread(LPVOID param) {
    HMODULE hModule = static_cast<HMODULE>(param);
    InitIniPath(hModule);
    LoadConfig();
    CleanupStaleUpdateFilesOnLaunch();

    g_configSaveEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (g_configSaveEvent) {
        HANDLE cfgThread = CreateThread(nullptr, 0, ConfigWriterThread, nullptr, 0, nullptr);
        if (cfgThread) CloseHandle(cfgThread);
    }

    if (MH_Initialize() != MH_OK) return 1;

    HWND gameHwnd = nullptr;
    DWORD gameTid = 0;
    while (!g_shuttingDown.load(std::memory_order_acquire) && !FindGameWindowAndThread(&gameHwnd, &gameTid)) {
        Sleep(200);
    }
    if (g_shuttingDown.load(std::memory_order_acquire)) return 0;
    g_unrealHwnd.store(gameHwnd, std::memory_order_relaxed);
    g_gameThreadId.store(gameTid, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(g_cfgMutex);
        PublishSharedTranqFlags(g_cfg, g_modEnabled.load(std::memory_order_relaxed));
    }

    // Wait until UnrealWindow is visible with a real client area (avoids early-boot DX12 hook races)
    for (int wait = 0; wait < 150 && !g_shuttingDown.load(std::memory_order_acquire); ++wait) {
        RECT rc{};
        if (IsWindowVisible(gameHwnd) && GetClientRect(gameHwnd, &rc) &&
            (rc.right - rc.left) > 0 && (rc.bottom - rc.top) > 0) {
            break;
        }
        Sleep(100);
    }
    if (g_shuttingDown.load(std::memory_order_acquire)) return 0;
    if (FindGameWindowAndThread(&gameHwnd, &gameTid)) {
        g_unrealHwnd.store(gameHwnd, std::memory_order_relaxed);
        g_gameThreadId.store(gameTid, std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(g_cfgMutex);
        PublishSharedTranqFlags(g_cfg, g_modEnabled.load(std::memory_order_relaxed));
    }

    // Wait for UE5 GObjects/FNamePool readiness before creating dummy DX12 objects or installing hooks
    void* peAddr = nullptr;
    for (int attempt = 0; attempt < 120 && !g_shuttingDown.load(std::memory_order_acquire); ++attempt) {
        if (TryResolveUnrealRuntimeSEH(&peAddr)) break;
        Sleep(250);
    }
    if (g_shuttingDown.load(std::memory_order_acquire)) return 0;

    // Brief settle window so any early-boot third-party DX12 overlay finishes hooking before kiero::init runs
    Sleep(1500);

    HANDLE hInitMutex = OpenHookInitMutex();

    bool dxHooked = false;
    for (int attempt = 0; attempt < 30 && !dxHooked && !g_shuttingDown.load(std::memory_order_acquire); ++attempt) {
        bool locked = false;
        if (hInitMutex) {
            const DWORD w = WaitForSingleObject(hInitMutex, 15000);
            locked = (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED);
        }
        if (kiero::init(kiero::RenderType::D3D12) == kiero::Status::Success) {
            auto* methods = kiero::getMethodsTable();
            if (methods) {
                void* execAddr = reinterpret_cast<void*>(methods[54]);
                void* presentAddr = reinterpret_cast<void*>(methods[140]);
                void* resizeAddr = reinterpret_cast<void*>(methods[145]);

                auto hookDx = [](void* target, void* detour, void** orig) {
                    if (!target) return;
                    MH_STATUS st = MH_CreateHook(target, detour, orig);
                    if (st != MH_OK && st != MH_ERROR_ALREADY_CREATED) return;
                    MH_STATUS en = MH_EnableHook(target);
                    if (en != MH_OK && en != MH_ERROR_ENABLED && st == MH_OK) {
                        MH_RemoveHook(target);
                    }
                    };

                hookDx(execAddr, reinterpret_cast<void*>(&hkExecuteCommandLists), reinterpret_cast<void**>(&oExecuteCommandLists));
                hookDx(presentAddr, reinterpret_cast<void*>(&hkPresent), reinterpret_cast<void**>(&oPresent));
                hookDx(resizeAddr, reinterpret_cast<void*>(&hkResizeBuffers), reinterpret_cast<void**>(&oResizeBuffers));
            }
            dxHooked = true;
        }
        if (locked) ReleaseMutex(hInitMutex);
        if (!dxHooked) Sleep(500);
    }
    if (g_shuttingDown.load(std::memory_order_acquire)) {
        if (hInitMutex) CloseHandle(hInitMutex);
        return 0;
    }

    for (int wait = 0; wait < 100 && !g_imguiReady.load(std::memory_order_acquire) && !g_shuttingDown.load(std::memory_order_acquire); ++wait) {
        Sleep(100);
    }

    if (peAddr) {
        bool isHost = false;
        MH_STATUS st = MH_OK;
        if (AttachToSharedProcessEventBus(gameHwnd, peAddr, hInitMutex, &OnTranquilityProcessEvent, &isHost, &st)) {
            g_peHookAddr.store(peAddr, std::memory_order_release);
            g_peIsHost.store(isHost, std::memory_order_release);
            g_resolverReady.store(true, std::memory_order_release);
            char statusBuf[256]{};
            std::snprintf(
                statusBuf,
                sizeof(statusBuf),
                "OK (GObjects:%s | Names:%s | PE:%s)",
                g_gobjectsMatchedStatic ? "Static" : "AutoScan",
                g_namePool ? "FNamePool" : "SDK",
                isHost ? "SharedHost" : "SharedClient"
            );
            SetResolverStatus(statusBuf);
            if (g_modEnabled.load(std::memory_order_relaxed)) {
                g_applyRequested.store(true, std::memory_order_release);
            }
        }
        else {
            char statusBuf[256]{};
            std::snprintf(statusBuf, sizeof(statusBuf),
                "Failed: PE Bus (%s)", MH_StatusToString(st));
            SetResolverStatus(statusBuf);
        }
    }

    if (hInitMutex) CloseHandle(hInitMutex);
    g_resolverDone.store(true, std::memory_order_release);

    // Trigger silent GitHub Releases check on launch if enabled
    bool checkUpdatesOnLaunch = true;
    {
        std::lock_guard<std::mutex> lock(g_cfgMutex);
        checkUpdatesOnLaunch = g_cfg.checkForUpdatesOnLaunch;
    }
    if (checkUpdatesOnLaunch && !g_shuttingDown.load(std::memory_order_acquire)) {
        StartUpdateCheckAsync(false);
    }

    // Self-healing watchdog: if ProcessEvent never fired within 4s of attaching, re-sync HWND/TID & hook
    if (g_resolverReady.load(std::memory_order_acquire) && !g_shuttingDown.load(std::memory_order_acquire)) {
        Sleep(4000);
        if (!g_shuttingDown.load(std::memory_order_acquire) && !g_peGameThreadSeen.load(std::memory_order_acquire)) {
            RunProcessEventRecoverySync();
        }
    }
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        HANDLE thread = CreateThread(nullptr, 0, &MainThread, hModule, 0, nullptr);
        if (thread) CloseHandle(thread);
    }
    else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        g_shuttingDown.store(true, std::memory_order_release);
        if (g_configSaveEvent) SetEvent(g_configSaveEvent);
    }
    return TRUE;
}