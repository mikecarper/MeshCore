#pragma once

#include "OtaTrackerSlotReport.h"

namespace mesh { namespace ota {

class OtaStore;
TrackerSlotReport t1000_boot_slot_probe(bool scan);
TrackerSlotReport t1000_boot_slot_setup();
bool t1000_owned_slots_need_deflate();
OtaStore& t1000_boot_slot_store();

} }
