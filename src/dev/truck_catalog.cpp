#include "dev/truck_catalog.h"

namespace rr {

namespace {
const TruckEntry kTrucks[] = {
#include "dev/truck_catalog.inc"
};
} // namespace

std::span<const TruckEntry> TruckCatalog() { return kTrucks; }

} // namespace rr
