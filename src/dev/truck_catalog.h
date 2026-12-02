#pragma once
// The trucks the panel's truck test window switches to (debug): one per model and cabin of the game's ready truck
// configurations, generated from tools/truck_matrix/trucks.tsv by tools/truck_matrix/make_catalog.py.

#include <span>

namespace rr {

struct TruckEntry {
    const char* brand;
    const char* model;  // as shown: "2021", "xf euro6"
    const char* cabin;  // as shown: "xf", "superspace"
    const char* id;     // the game's model id without "vehicle.": "daf.2021"
    const char* config; // "/def/vehicle/truck_company/<file>.sii", for 'cheat load_truck <config> -k'
};

std::span<const TruckEntry> TruckCatalog();

} // namespace rr
