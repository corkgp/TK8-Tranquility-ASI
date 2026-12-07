# Tekken 8 Tranquility (ASI)

A standalone, client-side C++ `.asi` port of [Koenji's TK8-Tranquility](https://github.com/koenjicode/TK8-Tranquility) (UE4SS) for **Tekken 8** (loaded via Ultimate ASI Loader), expanded with an ImGui overlay menu, automatic localization-based character name resolution, in-game update checking, and additional HUD/audio toggles.

[![Tekken 8 Tranquility Showcase](assets/preview.png)](https://www.youtube.com/watch?v=uQDGpmBM3-0)

*▶ Click the preview above or the hyperlink [here to watch the full showcase video on YouTube](https://www.youtube.com/watch?v=uQDGpmBM3-0).*

<details>
<summary><b>Screenshots (Before & After)</b></summary>
<br>

#### Main Menu

| ![Loading Screen Before](assets/mainmenu_before.png) | ![Loading Screen After](assets/mainmenu_after.png) |
| :---: | :---: |
| **Before** | **After**<br>*(Hidden: Rank on Main Menu)* |

#### Session List

| ![Loading Screen Before](assets/sessionlist_before.png) | ![Loading Screen After](assets/sessionlist_after.png) |
| :---: | :---: |
| **Before** | **After**<br>*(Hidden: Rank in Session List)* |

#### Player Match

| ![Loading Screen Before](assets/playermatch_before.png) | ![Loading Screen After](assets/playermatch_after.png) |
| :---: | :---: |
| **Before** | **After**<br>*(Hidden: Rank in Player Match)* |

#### Loading Screen (Makuai)

| ![Loading Screen Before](assets/loading_before.png) | ![Loading Screen After](assets/loading_after.png) |
| :---: | :---: |
| **Before** | **After**<br>*(Hidden for Both: Player Names, Player Ranks, Tekken Prowess, Top Stats)* |

#### Battle HUD

| ![Battle HUD Before](assets/battle_before.png) | ![Battle HUD After](assets/battle_after.png) |
| :---: | :---: |
| **Before** | **After**<br>*(Hidden for Both: Player Names, Player Ranks, Tekken Prowess, Win Streaks • Title Plate Offset: 285)* |

#### Post-Match Screen

| ![Post-Match Before](assets/postmatch_before.png) | ![Post-Match After](assets/postmatch_after.png) |
| :---: | :---: |
| **Before** | **After**<br>*(Hidden: Player Names, Rank Progress Bar, Rank Promotions, Points Breakdown)* |

</details>

## Features

All options can be toggled live in-game without restarting or requiring UE4SS, and turning the mod off restores hidden elements immediately.

### Battle HUD *(Per-Player: P1 / P2 / Both)*

* **Hide Player Names:** Replaces player names with character names on the Loading Screen, in Battle, and on the Post-Match Screen, and hides platform and ghost icons in Battle. Fighter names are pulled automatically from Tekken 8's live localization tables (with a manual **Rescan Character Names** button in the menu).

* **Hide Player Ranks:** Hides player ranks on the Loading Screen and in Battle, along with Promotion/Demotion Chance text underneath ranks in Battle. Includes three additional sub-options *(all enabled by default)*:
  * **Hide Rank on Main Menu:** Hides your rank badge on the Main Menu.
  * **Hide Rank in Player Match:** Hides player rank badges on the Player Match lobby VS banner and Member List.
  * **Hide Rank in Session List:** Hides host rank badges on the Player Match Session List browser.

* **Hide Promotion/Demotion Chance (HUD):** Hides the Promotion/Demotion Chance text underneath ranks and its fiery red/blue rank animation in Battle while keeping the rank badge visible.

* **Hide Player Title Plates:** Hides player title plates in Battle. *(Enabled by default)*

* **Title Plate Offset:** When **Hide Player Ranks** is enabled and **Hide Player Title Plates** is off, adjusts the horizontal position (`0`–`625`, default `285`) of the Title Plates so they sit cleanly next to the health bar.

* **Hide Tekken Prowess:** Hides Tekken Prowess/Power in Battle and on the Loading Screen. *(Enabled by default)*

* **Hide Win Streaks:** Hides Win Streaks at the bottom of the screen in Battle. *(Enabled by default)*

### Match Screens

* **Hide Top Stats *(P1 / P2 / Both)*:** Hides the Top Stats list on the Loading Screen. *(Enabled by default)*

* **Hide Promotion/Demotion Intro Prompts:** Hides the `PROMOTION CHANCE` and `DEMOTION CHANCE` banners during the match intro. *(Enabled by default)*

* **Hide Rank Progress Bar:** Hides the rank progress bar on the post-match screen and mutes its point-counting sound effect. *(Enabled by default)*

* **Hide Rank Promotions:** Hides standard rank promotion pop-ups after a match and mutes the God of Destruction (1 to 8) promotion sound effects. *(Enabled by default)*

* **Hide First-Time Rank-Up Popup:** Hides and automatically dismisses the *"This is the first time you've reached this rank"* milestone popup after a match. *(Enabled by default)*

* **Hide Points Breakdown:** Hides the Rank Points and Base Points breakdown on the post-match screen. *(Enabled by default)*

### In-Game Overlay, Notifications & Updates

* **Real-Time ImGui Menu:** Configure all options live via a Dear ImGui overlay saved automatically to `Tranquility.ini` next to the `.asi`.

* **Customizable Notifications & Shortcuts:** Includes rebindable hotkeys, an optional startup confirmation badge, and an enable/disable status overlay with adjustable duration and corner or custom draggable positioning.

* **Built-In Update Checker:** Checks GitHub Releases on launch (or manually via **Check for Updates** in the **Updates** section), displays a changelog prompt when a newer version is available, and installs the updated `.asi` in place with optional `.old` backups (`Tranquility_vX.Y.Z.asi.old` and `Tranquility_vX.Y.Z.ini.old`) to apply on next game launch.

## Default Controls

* **Toggle Mod On/Off:** `F7`

* **Open/Close Settings Menu:** `L-Ctrl + F7`

*(Both shortcuts can be configured during the first-time setup prompt or rebound anytime inside the **Shortcuts** section of the overlay menu.)*

## Installation

1. Download `Ultimate-ASI-Loader-NoPDB_x64.zip` from the [Ultimate ASI Loader Releases](https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases) page, extract `dinput8.dll`, and place it into your Tekken 8 Win64 binaries folder (where `Polaris-Win64-Shipping.exe` is located):

   ```
   <SteamLibrary>\steamapps\common\TEKKEN 8\Polaris\Binaries\Win64
   ```
   *(If `dinput8.dll` is already used by another mod, it can be renamed to `version.dll`, `winmm.dll`, `dsound.dll`, `dxgi.dll`, `d3d12.dll`, or `xinput1_4.dll`.)*

2. Download the latest `Tranquility.asi` from the **Releases** page and place it in the same `Win64` folder (or a `scripts` / `plugins` subfolder supported by Ultimate ASI Loader).

3. Launch **Tekken 8**. On first launch, follow the shortcut setup prompt and press your configured menu shortcut (default `L-Ctrl + F7`) to customize which ranked and player elements to hide.

## Notes

* **Client-Side Only:** All UI and audio changes apply locally on your client only.

* **Default Startup State:** The mod starts enabled on launch by default with ranked UI hiding pre-selected (**Hide Player Names** and **Hide Promotion/Demotion Chance (HUD)** are off by default). You can change this anytime via **Enable Mod on Launch** in the menu.

* **Update Checker Network Requests:** When **Check for Updates on Launch** is enabled (default), Tranquility makes a single HTTPS GET request via Windows WinHTTP to `api.github.com` on startup to check for newer releases. You can disable automatic checks anytime under **Updates** in the overlay menu.

* **Compatibility with Tekken 8 HUD Disabler:** If you use Tranquility alongside [**Tekken 8 HUD Disabler (ASI)**](https://github.com/corkgp/TK8-HUDDisabler-ASI), enabling Tranquility's **Hide Player Names** together with HUD Disabler's **Hide Character Name (Battle Only)** keeps online player names hidden without forcing character names back onto the Battle HUD.

## Uninstallation

1. Delete `Tranquility.asi` and the auto-generated `Tranquility.ini` from your `Win64` (or `scripts` / `plugins`) folder.

2. Only remove `dinput8.dll` (or your renamed ASI loader DLL) if you do not have any other ASI mods installed.

## Building from Source

### Prerequisites

* [**Visual Studio 2022 or newer**](https://visualstudio.microsoft.com/downloads/) with the **Desktop development with C++** workload (`v143` toolset, Windows 10/11 SDK, **C++20** or newer — includes standard Windows SDK import libraries such as `d3d12.lib`, `dxgi.lib`, and `winhttp.lib`, which are linked automatically via `#pragma comment(lib, ...)`)

* [**Dumper-7**](https://github.com/Encryqed/Dumper-7) (to generate your own `CppSDK` headers for Tekken 8)

### Required Third-Party Dependencies

Place the following libraries in your project's include/library paths:

1. [**MinHook**](https://github.com/TsudaKageyu/minhook) — API hooking (`MinHook.h` + compiled `.lib`)

2. [**kiero**](https://github.com/Rebzzel/kiero) — DirectX 12 swapchain/command queue hooking (`kiero.h`, `kiero.cpp` with `KIERO_INCLUDE_D3D12` enabled)

3. [**Dear ImGui**](https://github.com/ocornut/imgui) — Overlay UI (`imgui.h`, `imgui*.cpp`, `backends/imgui_impl_win32.*`, `backends/imgui_impl_dx12.*`)

4. **Tekken 8 `CppSDK`** — Generate via Dumper-7 and place at `CppSDK/SDK/` (`Engine_classes.hpp`, `UMG_classes.hpp`, `Basic.cpp`, and `CoreUObject_functions.cpp` if required by your Dumper-7 build)

## Building from Source

### Prerequisites

* [**Visual Studio 2022 or newer**](https://visualstudio.microsoft.com/downloads/) with the **Desktop development with C++** workload (`v143` toolset, Windows 10/11 SDK, **C++20** or newer — includes standard Windows SDK import libraries such as `d3d12.lib`, `dxgi.lib`, and `winhttp.lib`, which are linked automatically via `#pragma comment(lib, ...)`)

* [**Dumper-7**](https://github.com/Encryqed/Dumper-7) (to generate your own `CppSDK` headers for Tekken 8)

### Required Third-Party Dependencies

Place the following libraries in your project's include/library paths:

1. [**MinHook**](https://github.com/TsudaKageyu/minhook) — API hooking (`MinHook.h` + compiled `.lib`)

2. [**kiero**](https://github.com/Rebzzel/kiero) — DirectX 12 swapchain/command queue hooking (`kiero.h`, `kiero.cpp` with `KIERO_INCLUDE_D3D12` enabled)

3. [**Dear ImGui**](https://github.com/ocornut/imgui) — Overlay UI (`imgui.h`, `imgui*.cpp`, `backends/imgui_impl_win32.*`, `backends/imgui_impl_dx12.*`)

4. **Tekken 8 `CppSDK`** — Generate via Dumper-7 and place at `CppSDK/SDK/` (`Engine_classes.hpp`, `UMG_classes.hpp`, `Basic.cpp`, and `CoreUObject_functions.cpp` if required by your Dumper-7 build)

### Build Steps

1. Create a new **Dynamic-Link Library (DLL)** project in **Visual Studio 2022 or newer** and add `dllmain.cpp` along with the required dependency source files (`kiero.cpp`, ImGui `.cpp` files, and `CppSDK/SDK/Basic.cpp`).

2. Add the include and library paths for `MinHook`, `kiero`, `Dear ImGui` (including its `backends/` folder so `imgui_impl_win32.h` and `imgui_impl_dx12.h` resolve directly), and `CppSDK` in **Project Properties -> C/C++ -> General -> Additional Include Directories** and **Linker -> General -> Additional Library Directories**.

3. Under **C/C++ -> Language**, set **C++ Language Standard** to **ISO C++20 Standard (`/std:c++20`)** (or newer).

4. Set the build configuration to **Release** and platform to **x64**.

5. Under **Configuration Properties -> General**, verify **Configuration Type** is **Dynamic Library (.dll)** and set **Target Extension** to `.asi`.

6. Press `Ctrl + Shift + B` to build `Tranquility.asi`.

## Other Tekken 8 ASI Mods

* [**Tekken 8 Custom Player Title (ASI)**](https://github.com/corkgp/TK8-CustomTitle-ASI) — Customize P1 and P2 player titles in real time with up to 32 saved presets.
* [**Tekken 8 HUD Disabler (ASI)**](https://github.com/corkgp/TK8-HudDisabler-ASI) — Hide or toggle individual Battle HUD, Replay, Loading Screen, and Character Select UI elements and announcer lines.

## Credits

* [**Koenji**](https://github.com/koenjicode/TK8-Tranquility) — Original *TK8-Tranquility* UE4SS mod

* [**corkgp**](https://corkgp.carrd.co/) — Standalone C++ ASI port, ImGui menu, and additional toggles *(built with AI assistance and tested in-game)*
