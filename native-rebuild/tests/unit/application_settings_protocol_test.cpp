#include "core/ui/application_settings_page_protocol.h"
#include <cstdlib>
#include <iostream>

namespace {
void Check(bool value, const char* reason) {
    if (!value) { std::cerr << "FAIL: " << reason << '\n'; std::exit(1); }
}
}
int main() {
    using namespace lume::ui;
    const auto language = ParseApplicationSettingsPageJson(
        LR"({"version":1,"scope":"app-settings","action":"language","value":"en"})");
    Check(language && language->action == ApplicationSettingsAction::Language && language->language == "en",
          "language command reaches the typed backend");
    const auto traditional = ParseApplicationSettingsPageJson(
        LR"({"version":1,"scope":"app-settings","action":"language","value":"zh-TW"})");
    Check(traditional && traditional->language == "zh-TW", "traditional Chinese language is accepted by the typed backend");
    const auto theme = ParseApplicationSettingsPageJson(
        LR"({"version":1,"scope":"app-settings","action":"uiTheme","value":"light-blue"})");
    Check(theme && theme->action == ApplicationSettingsAction::UiTheme && theme->uiTheme == "light-blue",
          "theme selection reaches the typed backend");
    const auto autostart = ParseApplicationSettingsPageJson(
        LR"({"version":1,"scope":"app-settings","action":"autostart","value":false})");
    Check(autostart && autostart->action == ApplicationSettingsAction::Autostart && !autostart->flag,
          "false is retained for a supported boolean command");
    const auto performance = ParseApplicationSettingsPageJson(
        LR"({"version":1,"scope":"app-settings","action":"performanceSettings","value":{"fullscreenBehavior":"pause","focusBehavior":"ignore","batteryBehavior":"pause","powerSaverBehavior":"pause","remoteDesktopBehavior":"ignore","restartAfterLockScreen":false,"displayPausePolicy":"per-display","algorithm":"foreground"}})");
    Check(performance && performance->action == ApplicationSettingsAction::PerformanceSettings &&
          !performance->performanceSettings.restartAfterLockScreen,
          "current typed performance settings preserve false values");
    for(const auto* action:{L"interfaceScale",L"previewInterfaceScale"}) {
        for(const int percent:{50,62,75}) {
            const auto command=ParseApplicationSettingsPageJson(std::wstring(L"{\"version\":1,\"scope\":\"app-settings\",\"action\":\"")+
                action+L"\",\"value\":"+std::to_wstring(percent)+L"}");
            Check(command&&command->scalePercent==percent,"typed scale and preview commands reach the host");
        }
        for(const auto* value:{L"49",L"76",L"62.5",L"true",L"\"60\"",L"null",L"18446744073709551615"})
            Check(!ParseApplicationSettingsPageJson(std::wstring(L"{\"version\":1,\"scope\":\"app-settings\",\"action\":\"")+
                action+L"\",\"value\":"+value+L"}"),"reject invalid scale commands");
    }
    for (const auto* action : {L"snapshot", L"checkUpdate", L"downloadUpdate", L"installUpdate"}) {
        Check(ParseApplicationSettingsPageJson(std::wstring(L"{\"version\":1,\"scope\":\"app-settings\",\"action\":\"") +
            action + L"\"}").has_value(), "read-only actions contain no value");
    }
    Check(ParseApplicationSettingsPageJson(
        LR"({"version":1,"scope":"app-settings","action":"autostart","value":true})").has_value(), "autostart is boolean");
    for (const auto* value : {L"true", L"false"}) {
        const auto command = ParseApplicationSettingsPageJson(std::wstring(
            L"{\"version\":1,\"scope\":\"app-settings\",\"action\":\"updateReminders\",\"value\":") + value + L"}");
        Check(command && command->action == ApplicationSettingsAction::UpdateReminders &&
              command->flag == (std::wstring_view(value) == L"true"), "update reminder preference is a typed boolean command");
    }
    for (const auto* input : {
        LR"({"version":1,"scope":"app-settings","action":"language","value":"fr"})",
        LR"({"version":1,"scope":"app-settings","action":"uiTheme","value":"bright-red"})",
        LR"({"version":1,"scope":"app-settings","action":"language","value":true})",
        LR"({"version":1,"scope":"app-settings","action":"balancedMode","value":"false"})",
        LR"({"version":1,"scope":"app-settings","action":"autostart","value":1})",
        LR"({"version":1,"scope":"app-settings","action":"autostart","value":null})",
        LR"({"version":1,"scope":"app-settings","action":"updateReminders","value":1})",
        LR"({"version":1,"scope":"app-settings","action":"updateReminders","value":null})",
        LR"({"version":1,"scope":"app-settings","action":"language"})",
        LR"({"version":1,"scope":"app-settings","action":"snapshot","value":false})",
        LR"({"version":1,"scope":"app-settings","action":"snapshot","extra":0})",
        LR"({"version":1,"scope":"app-settings","action":"checkUpdate","url":"https://evil.test"})",
        LR"({"version":1,"scope":"app-settings","action":"snapshot","action":"installUpdate"})",
        LR"({"version":1,"version":1,"scope":"app-settings","action":"snapshot"})",
        LR"({"version":1,"scope":"app-settings","action":"balancedMode","value":true,"val\u0075e":false})",
        LR"({"version":1.0,"scope":"app-settings","action":"snapshot"})",
        LR"({"version":true,"scope":"app-settings","action":"snapshot"})",
        LR"({"version":2,"scope":"app-settings","action":"snapshot"})",
        LR"({"version":1,"scope":"wallpaper","action":"snapshot"})",
        LR"({"version":1,"scope":"app-settings","action":"unknown"})",
        LR"({"version":1,"scope":"app-settings","action":"snapshot","extra":{}})",
        LR"([])", LR"({})", LR"({"version":1,})"
    }) Check(!ParseApplicationSettingsPageJson(input), "reject malformed, duplicated or over-capable commands");
    Check(!ParseApplicationSettingsPageJson(std::wstring(2048, L' ')), "bounded protocol input");
    std::cout << "application settings protocol passed\n";
}
