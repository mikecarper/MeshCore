#pragma once

#include <helpers/PowerSavingDiagnostics.h>
#if defined(RP2040_PLATFORM)
#include <pico/time.h>
#endif

namespace mesh { namespace power {

#if defined(NRF52_PLATFORM) || defined(RP2040_PLATFORM)
template <class Board, class Radio>
void waitForReceiveIdle(Board& board, const Radio& radio, uint32_t started_ms,
                        uint32_t budget_ms, bool noise_floor_wait, bool allow_batch
#if defined(NRF52_PLATFORM)
                        , bool (*needs_service)() = nullptr
#endif
                        ) {
  const bool batch = allow_batch && !noise_floor_wait && radio.canIdleBetweenReceivePolls()
      && !board.isUsbHostConnected();
#if defined(NRF52_PLATFORM)
  if (batch) board.sleepThroughIdleTicks(started_ms, budget_ms, needs_service);
  else if (noise_floor_wait) board.sleepMilliseconds(budget_ms);
  else board.sleep(0);
#else
  // Arduino-Pico's free-running millis() does not provide a periodic wake.
  if (!batch && budget_ms > 1) budget_ms = 1;
  const uint32_t elapsed_ms = millis() - started_ms;
  if (elapsed_ms >= budget_ms || radio.hasPendingRadioInterrupt() || board.isRadioTestActive()) return;
  const auto deadline = make_timeout_time_ms(budget_ms - elapsed_ms);
  const bool diagnostics = powerdiag::enabled();
  if (diagnostics) powerdiag::sleepBegin(micros());
  best_effort_wfe_or_timeout(deadline);
  if (diagnostics) powerdiag::sleepEnd(micros());
#endif
}
#endif

}} // namespace mesh::power
