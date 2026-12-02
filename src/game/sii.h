#pragma once
// The game's unit files (.sii) as far as the developer tools' list of mod trucks needs them: the text format
// ("SiiNunit { class : name { key: value ... } ... }") read into units and attributes, and the two kinds of unit that make a
// truck loadable:
//  - def/vehicle/truck/<folder>/data.sii: "accessory_truck_data : vehicle.<id>" with info[] (brand, model);
//  - a ready configuration (def/vehicle/truck_company/*.sii, truck_dealer/<brand>/*.sii, ...): a "vehicle" unit with its
//    accessories[] and one accessory unit per part, each with the data_path of the part's definition. That file is what
//    'cheat load_truck <file>' takes.
// Text only: a 3nK-scrambled file is unscrambled, an encrypted (ScsC) or binary (BSII) one is reported and skipped.

#include <string>
#include <string_view>
#include <vector>

namespace rr::game {

enum class SiiFormat {
    Text,      // "SiiNunit" (after an optional UTF-8 byte order mark and blanks)
    Scrambled, // "3nK": a byte-wise XOR stream over the text
    Encrypted, // "ScsC": AES, the game's saves
    Binary,    // "BSII"
    Unknown,
};

SiiFormat DetectSiiFormat(std::string_view bytes);
const char* SiiFormatName(SiiFormat format);

// The text of a .sii file: as it is (a UTF-8 byte order mark dropped), or unscrambled; false, the format in `why`, otherwise.
bool SiiToText(std::string_view bytes, std::string& text, std::string* why = nullptr);

struct SiiAttribute {
    std::string key;   // "accessories[]", "data_path"
    std::string value; // a string's text without its quotes; anything else as written
};

struct SiiUnit {
    std::string className; // "vehicle_accessory"
    std::string name;      // ".scania113.data"
    std::vector<SiiAttribute> attributes;
};

// The units of a text .sii. Comments (#, //, /* */) are skipped, @include lines are counted in `includes` and not followed.
// False when the text has no "SiiNunit" block.
bool ParseSiiUnits(std::string_view text, std::vector<SiiUnit>& units, int* includes = nullptr);

struct SiiTruckData {
    std::string id;                // "vehicle.scania113"
    std::vector<std::string> info; // "@@brand_scania@@", "113H Topline"
    std::string brand;             // as shown: "Scania"
    std::string model;             // as shown: "113H Topline"
};

// def/vehicle/truck/<folder>/data.sii; false without an accessory_truck_data unit named vehicle.<id>.
bool ParseTruckData(std::string_view text, SiiTruckData& out);

struct SiiVehicleConfig {
    std::string unit;                   // the vehicle unit's name: ".company.truck"
    int vehicleUnits = 0;               // vehicle units in the file (one in the game's own files)
    int accessories = 0;                // its accessories[]
    std::vector<std::string> dataPaths; // every accessory's data_path, as written
    std::string model;                  // the truck folder of its data.sii: "/def/vehicle/truck/<model>/data.sii"
    std::string cabin;                  // the stem of its cabin's data_path: ".../<model>/cabin/<cabin>.sii"
    std::string chassis;                // the stem of its chassis' data_path
    bool car = false;                   // that data.sii lies under /def/vehicle/car/ (a car of the Road Trip kind), not .../truck/
    bool bus = false;                   // ... under /def/vehicle/bus/ (Euro Truck Simulator 2's buses)
};

// A ready truck (or car) configuration; false without a vehicle unit. A car's parts lie under /def/vehicle/car/<folder>/ the same
// way a truck's lie under /def/vehicle/truck/<folder>/, so `model` is that folder either way.
bool ParseVehicleConfig(std::string_view text, SiiVehicleConfig& out);

// A brand as shown from a data.sii's first info line: the game's string token "@@brand_scania@@" -> "Scania" (the base game's
// brands as the truck list writes them), other tokens tidied ("@@brand_kenworth_w@@" -> "Kenworth W"), plain text kept.
std::string SiiBrandName(std::string_view info);
// A model as shown from a data.sii's second info line: plain text kept; a string token tidied without its "series_" and brand
// prefixes ("@@series_daf_xf_euro6@@" with the brand "@@brand_daf@@" -> "xf euro6"), as the base truck list writes models.
std::string SiiModelName(std::string_view info, std::string_view brandInfo);

} // namespace rr::game
