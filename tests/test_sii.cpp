#include "test_framework.h"

#include <cstdint>
#include <string>
#include <vector>

#include "game/sii.h"

using namespace rr::game;

namespace {

// A made-up truck's data.sii, in the shape of the game's own: comments of every kind, a string holding '#' and '//'.
const char kTruckData[] =
    "SiiNunit\n"
    "{\n"
    "accessory_truck_data : vehicle.mod_truck\n"
    "{\n"
    "\tinfo[]: \"@@brand_scania@@\"   # the brand's string token\n"
    "\tinfo[]: \"Classic #1 // not a comment\"\n"
    "\t// info[]: \"a line comment\"\n"
    "\t/* info[]: \"a block\n"
    "\t   comment\" */\n"
    "\tinterior_camera: camera.interior.test\n"
    "\tfallback[]: \"chassis|6x2.sii\"\n"
    "}\n"
    "}\n";

// A ready configuration, written the other way: byte order mark, CRLF, "vehicle:" without a blank, a header's brace on its line.
const char kConfig[] =
    "\xEF\xBB\xBFSiiNunit\r\n"
    "{\r\n"
    "vehicle: .tdealer.mod_6x2\r\n"
    "{\r\n"
    " accessories[]: .mod.data\r\n"
    " accessories[]: .mod.chass\r\n"
    " accessories[]: .mod.cab\r\n"
    " accessories[]: .mod.eng\r\n"
    " accessories[]: .mod.ftire\r\n"
    "}\r\n"
    "vehicle_accessory : .mod.data {\r\n"
    " data_path: \"/def/vehicle/truck/Mod_Truck/data.sii\"\r\n"
    "}\r\n"
    "vehicle_accessory : .mod.chass\r\n"
    "{\r\n"
    " data_path: \"/def/vehicle/truck/Mod_Truck/chassis/6x2.sii\"\r\n"
    "}\r\n"
    "vehicle_accessory : .mod.cab { data_path: \"/def/vehicle/truck/Mod_Truck/cabin/high_roof.sii\" }\r\n"
    "vehicle_accessory : .mod.eng\r\n"
    "{\r\n"
    " data_path: \"/def/vehicle/truck/Mod_Truck/engine/v8.sii\" // the engine\r\n"
    "}\r\n"
    "vehicle_wheel_accessory : .mod.ftire\r\n"
    "{\r\n"
    " offset: 0\r\n"
    " data_path: \"/def/vehicle/f_tire/1.sii\"\r\n"
    "}\r\n"
    "@include \"more.sui\"\r\n"
    "}\r\n";

} // namespace

RR_TEST(Sii_UnitsAttributesAndComments) {
    std::vector<SiiUnit> units;
    int includes = -1;
    RR_CHECK(ParseSiiUnits(kTruckData, units, &includes));
    RR_CHECK_EQ(includes, 0);
    RR_CHECK_EQ(units.size(), std::size_t{1});
    if (units.size() != 1) return;
    RR_CHECK_EQ(units[0].className, std::string("accessory_truck_data"));
    RR_CHECK_EQ(units[0].name, std::string("vehicle.mod_truck"));
    RR_CHECK_EQ(units[0].attributes.size(), std::size_t{4});
    RR_CHECK_EQ(units[0].attributes[1].value, std::string("Classic #1 // not a comment"));
    RR_CHECK_EQ(units[0].attributes[2].key, std::string("interior_camera"));
    RR_CHECK_EQ(units[0].attributes[2].value, std::string("camera.interior.test"));
    RR_CHECK(!ParseSiiUnits("accessory_truck_data : vehicle.x { info[]: \"y\" }", units)); // no SiiNunit block
}

RR_TEST(Sii_TruckData) {
    SiiTruckData d;
    RR_CHECK(ParseTruckData(kTruckData, d));
    RR_CHECK_EQ(d.id, std::string("vehicle.mod_truck"));
    RR_CHECK_EQ(d.info.size(), std::size_t{2});
    RR_CHECK_EQ(d.brand, std::string("Scania"));
    RR_CHECK_EQ(d.model, std::string("Classic #1 // not a comment"));
    // indexed info, a plain brand
    RR_CHECK(ParseTruckData("SiiNunit\n{\naccessory_truck_data : vehicle.t2\n{\ninfo: 2\ninfo[0]: \"Tatra\"\ninfo[1]: \"Phoenix\"\n}\n}\n", d));
    RR_CHECK_EQ(d.brand, std::string("Tatra"));
    RR_CHECK_EQ(d.model, std::string("Phoenix"));
    // a unit of another class, or not named vehicle.*
    RR_CHECK(!ParseTruckData("SiiNunit\n{\naccessory_cabin_data : topline.mod_truck.cabin\n{\nname: \"Cab\"\n}\n}\n", d));
    RR_CHECK(!ParseTruckData("SiiNunit\n{\naccessory_truck_data : truck.x\n{\n}\n}\n", d));
}

RR_TEST(Sii_VehicleConfig) {
    std::string text;
    RR_CHECK(SiiToText(std::string_view(kConfig, sizeof(kConfig) - 1), text));
    SiiVehicleConfig c;
    RR_CHECK(ParseVehicleConfig(text, c));
    RR_CHECK_EQ(c.unit, std::string(".tdealer.mod_6x2"));
    RR_CHECK_EQ(c.vehicleUnits, 1);
    RR_CHECK_EQ(c.accessories, 5);
    RR_CHECK_EQ(c.dataPaths.size(), std::size_t{5});
    RR_CHECK_EQ(c.model, std::string("Mod_Truck")); // as written
    RR_CHECK_EQ(c.cabin, std::string("high_roof"));
    RR_CHECK_EQ(c.chassis, std::string("6x2"));
    std::vector<SiiUnit> units;
    int includes = 0;
    RR_CHECK(ParseSiiUnits(text, units, &includes));
    RR_CHECK_EQ(includes, 1);
    RR_CHECK_EQ(units.size(), std::size_t{6});
    // accessory units alone are no configuration ("vehicle_accessory" is not "vehicle")
    RR_CHECK(!ParseVehicleConfig("SiiNunit\n{\nvehicle_accessory : .a\n{\ndata_path: \"/def/vehicle/truck/x/data.sii\"\n}\n}\n", c));
    // "vehicle :" with a blank, the count form of the array
    RR_CHECK(ParseVehicleConfig("SiiNunit\n{\nvehicle : .company.truck\n{\naccessories: 3\n}\n}\n", c));
    RR_CHECK_EQ(c.accessories, 3);
    RR_CHECK(c.model.empty());
}

RR_TEST(Sii_FormatsAndScrambledText) {
    std::string text, why;
    RR_CHECK(DetectSiiFormat("SiiNunit\n{\n}\n") == SiiFormat::Text);
    RR_CHECK(DetectSiiFormat("\xEF\xBB\xBF\r\n  SiiNunit") == SiiFormat::Text);
    RR_CHECK(DetectSiiFormat(std::string_view("ScsC\x01\x02", 6)) == SiiFormat::Encrypted);
    RR_CHECK(DetectSiiFormat("BSII....") == SiiFormat::Binary);
    RR_CHECK(DetectSiiFormat("hello") == SiiFormat::Unknown);
    RR_CHECK(!SiiToText(std::string_view("ScsC\x01\x02", 6), text, &why));
    RR_CHECK(why.find("ScsC") != std::string::npos);
    RR_CHECK(!SiiToText("BSII....", text, &why));
    // 3nK: "3nK", a byte, the seed, then the text XORed with a key stepping from the seed
    const std::string plain = std::string(kTruckData);
    for (const int seed : {0x00, 0x56, 0xFF}) {
        std::string scrambled = std::string("3nK\x01", 4) + '\0' + static_cast<char>(seed);
        std::uint8_t key = static_cast<std::uint8_t>(seed);
        for (const char c : plain) {
            const std::uint8_t k = static_cast<std::uint8_t>((((key << 2) ^ ~key) << 3) ^ key);
            scrambled.push_back(static_cast<char>(static_cast<std::uint8_t>(c) ^ k));
            ++key;
        }
        RR_CHECK(DetectSiiFormat(scrambled) == SiiFormat::Scrambled);
        RR_CHECK(SiiToText(scrambled, text, &why));
        RR_CHECK_EQ(text, plain);
    }
    RR_CHECK(!SiiToText("3nK\x01", text, &why)); // cut short
}

RR_TEST(Sii_BrandNames) {
    RR_CHECK_EQ(SiiBrandName("@@brand_scania@@"), std::string("Scania"));
    RR_CHECK_EQ(SiiBrandName("@@brand_mercedes@@"), std::string("Mercedes-Benz"));
    RR_CHECK_EQ(SiiBrandName("@@brand_daf@@"), std::string("DAF"));
    RR_CHECK_EQ(SiiBrandName("@@brand_kenworth_w@@"), std::string("Kenworth W"));
    RR_CHECK_EQ(SiiBrandName("@@scania@@"), std::string("Scania"));
    RR_CHECK_EQ(SiiBrandName(" Volvo "), std::string("Volvo"));
    RR_CHECK_EQ(SiiBrandName(""), std::string());
    // models: plain text kept, a token tidied as the base list writes its models
    RR_CHECK_EQ(SiiModelName("113H Topline", "@@brand_scania@@"), std::string("113H Topline"));
    RR_CHECK_EQ(SiiModelName("@@series_daf_xf_euro6@@", "@@brand_daf@@"), std::string("xf euro6"));
    RR_CHECK_EQ(SiiModelName("@@series_mercedes_actros_2014@@", "@@brand_mercedes@@"), std::string("actros 2014"));
    RR_CHECK_EQ(SiiModelName("@@series_classic_line@@", "Tatra"), std::string("classic line"));
    RR_CHECK_EQ(SiiModelName("@@scania@@", "@@brand_scania@@"), std::string("scania")); // nothing left after the brand: kept
}
