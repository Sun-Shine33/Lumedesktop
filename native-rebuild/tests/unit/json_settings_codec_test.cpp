#include "core/settings/json_settings_codec.h"

#include <cstdlib>
#include <iostream>

namespace {
void Expect(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void TestClockPreferencesRoundTripWithoutLosingValues() {
    lume::settings::JsonSettingsCodec codec;
    lume::settings::SettingsSnapshot before;
    before.clock.enabled = false;
    before.clock.style = "insideDream";
    before.clock.Active() = {420,96,170,0x123456,164,true,true};
    before.clock.profiles[0].x = -340;
    std::string encoded;
    Expect(codec.Encode(before, encoded), "clock preferences encode");

    lume::settings::SettingsSnapshot after;
    Expect(codec.Decode(encoded, after), "clock preferences decode");
    Expect(!after.clock.enabled, "enabled state survives round trip");
    Expect(after.clock.Active().x == 420 && after.clock.Active().y == 96 && after.clock.Active().alpha == 164,
           "clock geometry survives round trip");
    Expect(after.clock.style == "insideDream", "clock style survives round trip");
    Expect(after.clock.Active().scale == 170 && after.clock.Active().color == 0x123456 &&
        after.clock.Active().locked && after.clock.Active().customColor, "appearance survives round trip");
    Expect(after.clock.profiles[0].x == -340 && after.clock.profiles[1].x == 532, "per-style positions stay independent");
}

void TestNativeClockSchemaIsWrittenAndDefaultsDisabled() {
    lume::settings::JsonSettingsCodec codec;
    lume::settings::SettingsSnapshot fresh;
    std::string document;
    Expect(codec.Encode(fresh, document), "encode fresh native clock settings");
    Expect(document.find("\"schemaVersion\":3") != std::string::npos, "native clock writes schema 3");
    Expect(!fresh.clock.enabled, "time widget starts disabled until explicitly enabled");
    Expect(document.find("\"profiles\"") != std::string::npos, "persist independent style profiles");
}

void TestInvalidClockPreferencesAreRejected() {
    lume::settings::JsonSettingsCodec codec;
    lume::settings::SettingsSnapshot decoded;
    Expect(!codec.Decode("{\"schemaVersion\":2,\"clock\":{\"enabled\":true,\"style\":\"unknown\"}}", decoded),
           "unknown clock styles are rejected");
}

void TestNewStylesAndExistingThreeProfileFiles() {
    lume::settings::JsonSettingsCodec codec;
    lume::settings::SettingsSnapshot value, restored;
    std::string encoded;
    for (const auto* style : {"sevenSegment", "pixel", "simple", "largeDate"}) {
        value.clock.style=style;
        value.clock.Active()={-200,150,180,0xa0c4ff,127,true,true};
        Expect(codec.Encode(value,encoded) && codec.Decode(encoded,restored),"new style round trip");
        Expect(restored.clock.style==style && restored.clock.Active().color==0xa0c4ff &&
            restored.clock.Active().alpha==127 && restored.clock.Active().scale==180 &&
            restored.clock.Active().x==-200 && restored.clock.Active().locked,"new style appearance is retained");
    }
    value.clock.style="analogSquare";
    value.clock.Active().material=lume::clock::kMaterialFrosted;
    Expect(codec.Encode(value,encoded) && codec.Decode(encoded,restored) && restored.clock.style=="analogSquare" &&
        restored.clock.Active().material==lume::clock::kMaterialFrosted,"clock material round trip");
    value.clock.style="cityCard";
    value.clock.Active().material=lume::clock::kMaterialNone;
    Expect(codec.Encode(value,encoded) && codec.Decode(encoded,restored) && restored.clock.style=="cityCard" &&
        restored.clock.Active().material==lume::clock::kMaterialNone &&
        restored.clock.profiles[lume::clock::Index(lume::clock::Style::AnalogSquare)].material==lume::clock::kMaterialFrosted,
        "bare and frosted cards keep their independent choices after reload");
    value.clock.Active().material=lume::clock::kMaterialAcrylic;
    Expect(codec.Encode(value,encoded) && codec.Decode(encoded,restored) &&
        restored.clock.Active().material==lume::clock::kMaterialAcrylic,"Acrylic cards retain their material after reload");
    // A legacy schema 3 file can contain only the original three profiles.
    const std::string profile=R"({"x":120,"y":240,"scale":170,"color":1193046,"alpha":164,"customColor":true,"locked":true,"material":2})";
    const std::string old=R"({"schemaVersion":3,"clock":{"enabled":true,"style":"mond","profiles":{"welfare":)"+
        profile+",\"mond\":"+profile+",\"insideDream\":"+profile+"}},\"widgets\":[]}";
    Expect(codec.Decode(old,restored),"previous release profiles still load");
    Expect(restored.clock.enabled && restored.clock.Active().color==0x123456 && restored.clock.Active().x==120 &&
        restored.clock.Active().y==240 && restored.clock.Active().scale==170 && restored.clock.Active().locked &&
        restored.clock.Active().material==lume::clock::kMaterialFrosted && restored.clock.Active().legacySize,
        "legacy geometry, color and material remain intact");
    for (std::size_t i=3;i<lume::clock::kStyleCount;++i)
        Expect(restored.clock.profiles[i].color==0xffffff && !restored.clock.profiles[i].customColor &&
            restored.clock.profiles[i].scale==100 && restored.clock.profiles[i].material==
            lume::clock::kMaterialLiquid && !restored.clock.profiles[i].legacySize,
            "new styles default to white after upgrade");
    Expect(codec.Encode(restored,encoded) && codec.Decode(encoded,restored) && restored.clock.Active().legacySize &&
        !restored.clock.profiles[lume::clock::Index(lume::clock::Style::AnalogClassic)].legacySize,
        "saving a mix of old and new profiles preserves each size basis across restart");
    const std::string five=R"({"schemaVersion":3,"clock":{"enabled":true,"style":"pixel","profiles":{"welfare":)"+
        profile+",\"mond\":"+profile+",\"insideDream\":"+profile+",\"sevenSegment\":"+profile+
        ",\"pixel\":"+profile+"}},\"widgets\":[]}";
    Expect(codec.Decode(five,restored) && restored.clock.style=="pixel" && restored.clock.Active().scale==170 &&
        restored.clock.Active().color==0x123456,"previous five-style files retain active appearance");
    Expect(!restored.clock.profiles[5].customColor && !restored.clock.profiles[6].customColor,
        "styles six and seven default correctly when loading previous release");
}

void TestLegacyMigrationAndInvalidProfiles() {
    lume::settings::JsonSettingsCodec codec;
    lume::settings::SettingsSnapshot value;
    Expect(codec.Decode(R"({"schemaVersion":2,"clock":{"enabled":true,"x":1500,"y":80,"opacity":85,"style":"mond"},"widgets":[]})", value), "decode previous stage preferences");
    Expect(value.clock.enabled && value.clock.style == "mond" && value.clock.Active().x == 532 && value.clock.Active().alpha == 255,
        "legacy unused default coordinates must not override real skin defaults");
    Expect(codec.Decode(R"({"clock":{"enabled":false,"x":-220,"y":110,"opacity":50,"style":"welfare"},"schemaVersion":1})", value), "legacy key order independent");
    Expect(value.clock.Active().x == -220 && value.clock.Active().alpha == 128, "preserve explicit legacy appearance values");
    value.schemaVersion = lume::settings::kCurrentSchemaVersion;
    value.clock.Active().scale = 55;
    std::string encoded;
    Expect(!codec.Encode(value, encoded), "reject unsupported scale step");
    value.clock.Active().scale = 100;
    value.clock.Active().color = 0x1000000;
    Expect(!codec.Encode(value, encoded), "reject color overflow");
}

void TestResizedCardAndOldGeometry() {
    using namespace lume::clock;
    lume::settings::JsonSettingsCodec codec;
    lume::settings::SettingsSnapshot saved, restored;
    saved.clock.style = "digitalCard";
    auto& card = saved.clock.Active();
    card.x = -220; card.y = 91; card.scale = 150;
    card.material = kMaterialFrosted;
    std::string encoded;
    Expect(codec.Encode(saved,encoded) && codec.Decode(encoded,restored) &&
        CardWidth(restored.clock.Active()) == 285 && CardHeight(restored.clock.Active()) == 285,
        "an existing profile at 150% keeps its 190-DIP square basis");
    card.legacySize = true;
    Expect(codec.Encode(saved,encoded) && encoded.find("\"width\"") == std::string::npos &&
        codec.Decode(encoded,restored) && CardWidth(restored.clock.Active()) == 228,
        "previously unresized pre-upgrade cards keep their 152-DIP square basis");
    card.width = 351; card.height = 197;
    Expect(codec.Encode(saved,encoded) && codec.Decode(encoded,restored) &&
        restored.clock.Active().x == -220 && restored.clock.Active().y == 91 && restored.clock.Active().scale == 150 &&
        restored.clock.Active().material == kMaterialFrosted && CardWidth(restored.clock.Active()) == 351 &&
        CardHeight(restored.clock.Active()) == 197 && CardWidth(restored.clock.profiles[Index(Style::AnalogSquare)]) == 190,
        "non-square card geometry round trips with appearance and leaves other profiles alone");
    const auto widthAt = encoded.find(",\"width\":351");
    Expect(widthAt != std::string::npos, "resized card persists its width");
    encoded.erase(widthAt, sizeof(",\"width\":351")-1);
    Expect(!codec.Decode(encoded,restored), "incomplete width/height pair is rejected");
}

void TestCorruptDocumentsCannotBePartiallyAccepted() {
    lume::settings::JsonSettingsCodec codec;
    std::string valid;
    Expect(codec.Encode({}, valid), "encode fixture");
    for (const auto& invalid : {valid.substr(0, valid.size() - 1), valid + " garbage",
            std::string("prefix") + valid,
            std::string(R"({"schemaVersion":2,"clock":{"enabled":"false","x":0,"y":0,"opacity":85,"style":"welfare"},"widgets":[]})")}) {
        lume::settings::SettingsSnapshot result;
        Expect(!codec.Decode(invalid, result), "rejects malformed complete documents and wrong value types");
    }
    lume::settings::SettingsSnapshot input;
    input.widgets.push_back({"weather", 0, 0, 320, 152, true, false});
    Expect(!codec.Encode(input, valid), "clock-only codec refuses to silently discard unrelated widgets");
}
}

int main() {
    TestNativeClockSchemaIsWrittenAndDefaultsDisabled();
    TestClockPreferencesRoundTripWithoutLosingValues();
    TestInvalidClockPreferencesAreRejected();
    TestLegacyMigrationAndInvalidProfiles();
    TestNewStylesAndExistingThreeProfileFiles();
    TestResizedCardAndOldGeometry();
    TestCorruptDocumentsCannotBePartiallyAccepted();
    return 0;
}
