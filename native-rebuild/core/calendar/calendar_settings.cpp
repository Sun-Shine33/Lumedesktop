#include "core/calendar/calendar_settings.h"
#include <algorithm>
namespace lume::calendar {
Profile* Preferences::Active() noexcept {
    const auto index = ThemeProfileIndex(theme);
    return index < 0 ? nullptr : &profiles[index];
}
const Profile* Preferences::Active() const noexcept {
    const auto index = ThemeProfileIndex(theme);
    return index < 0 ? nullptr : &profiles[index];
}
std::string_view MaterialName(Material material) noexcept {
    switch (material) {
    case Material::LiquidGlass: return "liquid-glass";
    case Material::FrostedGlass: return "frosted-glass";
    case Material::Solid: return "solid";
    case Material::None: return "none";
    case Material::Acrylic: return "acrylic";
    }
    return {};
}
std::optional<Material> ParseMaterial(std::string_view name) noexcept {
    if (name == "liquid-glass") return Material::LiquidGlass;
    if (name == "frosted-glass") return Material::FrostedGlass;
    if (name == "solid") return Material::Solid;
    if (name == "none") return Material::None;
    if (name == "acrylic") return Material::Acrylic;
    return std::nullopt;
}
bool ValidRgba(Rgba value) noexcept {
    return value.rgb >= 0 && value.rgb <= 0xffffff && value.alpha >= 0 && value.alpha <= 255;
}
bool ValidProfile(const Profile& p) noexcept {
    return p.x >= -32768 && p.x <= 32767 && p.y >= -32768 && p.y <= 32767 &&
        p.width >= kSquareMinimumSize && p.width <= kMaximumWidth &&
        p.height >= kMinimumHeight && p.height <= kMaximumHeight;
}
bool ValidPreferences(const Preferences& value) noexcept {
    for (std::size_t i = 0; i < value.profiles.size(); ++i)
        if (value.profiles[i].width < MinimumWidth(ProfileTheme(i))) return false;
    return value.Active() && !BoardViewName(value.boardView).empty() &&
        std::all_of(value.profiles.begin(), value.profiles.end(), ValidProfile) &&
        std::all_of(value.appearances.begin(), value.appearances.end(), [](const Appearance& appearance) {
            return !MaterialName(appearance.material).empty() && ValidRgba(appearance.textColor) &&
                ValidRgba(appearance.highlightColor) && ValidRgba(appearance.panelColor);
        });
}
bool ParseRgba(std::string_view text, Rgba& out) noexcept {
    if ((text.size() != 7 && text.size() != 9) || text.front() != '#') return false;
    unsigned value = 0;
    for (std::size_t i = 1; i < text.size(); ++i) {
        const char ch = text[i];
        int digit = -1;
        if (ch >= '0' && ch <= '9') digit = ch - '0';
        else if (ch >= 'a' && ch <= 'f') digit = ch - 'a' + 10;
        else if (ch >= 'A' && ch <= 'F') digit = ch - 'A' + 10;
        if (digit < 0) return false;
        value = value * 16u + static_cast<unsigned>(digit);
    }
    out = text.size() == 7 ? Rgba{static_cast<int>(value),255} :
        Rgba{static_cast<int>(value >> 8u),static_cast<int>(value & 255u)};
    return true;
}
std::string FormatRgba(Rgba value) {
    if (!ValidRgba(value)) return {};
    constexpr char digits[] = "0123456789abcdef";
    std::string text = "#";
    for (int shift = 20; shift >= 0; shift -= 4) text += digits[(value.rgb >> shift) & 15];
    if (value.alpha != 255) {
        text += digits[value.alpha >> 4];
        text += digits[value.alpha & 15];
    }
    return text;
}
}
