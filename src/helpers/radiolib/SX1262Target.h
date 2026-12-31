#pragma once

// Some variants declare USE_SX1262 only in variant.h. Identify fixed-radio
// builds by the driver selected in their build flags.
#define MC_RXPS_SX1262_CustomSX1262 1
#define MC_RXPS_SX1262_WioTrackerL1Radio 1
#define MC_RXPS_IS_SX1262_(driver) MC_RXPS_SX1262_##driver
#define MC_RXPS_IS_SX1262(driver) MC_RXPS_IS_SX1262_(driver)
#if (defined(RADIO_CLASS) && MC_RXPS_IS_SX1262(RADIO_CLASS)) \
    || (!defined(RADIO_CLASS) && defined(USE_SX1262))
#define MESH_RXPS_FIXED_SX1262 1
#endif
#undef MC_RXPS_IS_SX1262
#undef MC_RXPS_IS_SX1262_
#undef MC_RXPS_SX1262_CustomSX1262
#undef MC_RXPS_SX1262_WioTrackerL1Radio
