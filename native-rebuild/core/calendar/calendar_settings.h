#pragma once
#include "core/calendar/calendar_types.h"
#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace lume::calendar {
inline constexpr int kMinimumWidth = 320;
inline constexpr int kMinimumHeight = 152;
// The todo board needs room for its panes; the other themes go down to the strip.
inline constexpr int kBoardMinimumHeight = 240;
constexpr int MinimumHeight(Theme theme) noexcept { return theme == Theme::Todo ? kBoardMinimumHeight : kMinimumHeight; }
// The square themes start, and may stay, as narrow as they are high.
inline constexpr int kSquareMinimumSize = 152;
constexpr int MinimumWidth(Theme theme) noexcept { return IsSquare(theme) ? kSquareMinimumSize : kMinimumWidth; }
inline constexpr int kMaximumWidth = 1440;
inline constexpr int kMaximumHeight = 720;
// The size every theme except the todo board starts with: the strip shared
// by the rectangular widgets (weather, almanac, performance, music).
inline constexpr int kCompactWidth = 400;
inline constexpr int kCompactHeight = 190;
inline constexpr int kSquareSize = 190;
// Solid is an opaque dark panel without glass ("普通"). New calendars start on liquid glass.
enum class Material { LiquidGlass, FrostedGlass, Solid, None, Acrylic };
struct Rgba { int rgb = 0xffffff; int alpha = 255; };
struct Profile {
    int x = 0;
    int y = 0;
    int width = 820;
    int height = 500;
    bool hasPosition = false;
};
struct Appearance {
    Material material = Material::LiquidGlass;
    Rgba textColor{};
    Rgba highlightColor{0x0a84ff,255};
    // Background of the solid material; choosing it switches to that material.
    Rgba panelColor{0x2c2c2e,255};
};
struct Preferences {
    bool enabled = false;
    Theme theme = Theme::Spacious;
    BoardView boardView = BoardView::All;
    bool locked = false;
    std::array<Profile,kThemeCount> profiles{{{0,0,kCompactWidth,kCompactHeight,false},
        {0,0,kCompactWidth,kCompactHeight,false}, {0,0,kCompactWidth,kCompactHeight,false}, {},
        {0,0,kSquareSize,kSquareSize,false}, {0,0,kSquareSize,kSquareSize,false},
        {0,0,kSquareSize,kSquareSize,false}, {0,0,kSquareSize,kSquareSize,false}}};
    // The square themes: white text with the date in red.
    std::array<Appearance,kThemeCount> appearances{{
        {}, {}, {Material::LiquidGlass,{0xffffff,255},{0xff453a,255},{0x000000,255}}, {},
        {Material::LiquidGlass,{0xffffff,255},{0xff453a,255},{0x2c2c2e,255}}, {Material::LiquidGlass,{0xffffff,255},{0xff453a,255},{0x2c2c2e,255}},
        {Material::LiquidGlass,{0xffffff,255},{0xff453a,255},{0x2c2c2e,255}}, {Material::LiquidGlass,{0xffffff,255},{0xff453a,255},{0x2c2c2e,255}}
    }};
    Profile* Active() noexcept;
    const Profile* Active() const noexcept;
    Appearance& ActiveAppearance() noexcept { return appearances[ThemeProfileIndex(theme)]; }
    const Appearance& ActiveAppearance() const noexcept {
        const auto index = ThemeProfileIndex(theme);
        return appearances[index < 0 ? 0 : index];
    }
    Material MaterialChoice() const noexcept { return ActiveAppearance().material; }
    Rgba TextColor() const noexcept { return ActiveAppearance().textColor; }
    Rgba HighlightColor() const noexcept { return ActiveAppearance().highlightColor; }
    Rgba PanelColor() const noexcept { return ActiveAppearance().panelColor; }
};
std::string_view MaterialName(Material material) noexcept;
std::optional<Material> ParseMaterial(std::string_view name) noexcept;
bool ValidRgba(Rgba value) noexcept;
bool ValidProfile(const Profile& value) noexcept;
bool ValidPreferences(const Preferences& value) noexcept;
bool ParseRgba(std::string_view text, Rgba& out) noexcept;
std::string FormatRgba(Rgba value);
}  // namespace lume::calendar
