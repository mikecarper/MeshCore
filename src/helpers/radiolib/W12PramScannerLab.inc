// Isolated lab only: custom MIT scanner occupies PRAM instead of Semtech patch.
// Guarded scanner handoff is experimental; uncertain ownership triggers reset.
// The chip stays on LDO for scanner and normal TX until explicit exit.
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB && (!defined(MESH_W12_PRAM_SEQUENTIAL_LAB) || !MESH_W12_PRAM_SEQUENTIAL_LAB)
#error "TX lab requires the sequential scanner lab"
#endif
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
#ifndef MESH_W12_PRAM_SEQ_SYMBOLS
#define MESH_W12_PRAM_SEQ_SYMBOLS 1
#endif
#ifndef MESH_W12_PRAM_SEQ_FLAGS
#define MESH_W12_PRAM_SEQ_FLAGS 0x10
#endif
#if MESH_W12_PRAM_SEQ_SYMBOLS != 1 && MESH_W12_PRAM_SEQ_SYMBOLS != 2
#error "Sequential lab supports one or two CAD symbols"
#endif
#if MESH_W12_PRAM_SEQ_FLAGS != 0 && MESH_W12_PRAM_SEQ_FLAGS != 0x10
#error "Sequential lab CAD flags must be 0 (any symbol) or 0x10 (preamble)"
#endif
#endif
private:
  bool _lab_scan_active = false;
  bool _lab_pram_loaded = false; // invalidated by every radio hard reset
#if defined(MESH_LR2021_PRAM_MANUAL_START) && MESH_LR2021_PRAM_MANUAL_START
  mesh::w12pram::AutoPolicy _lab_auto{false};
#else
  mesh::w12pram::AutoPolicy _lab_auto;
#endif
  bool _lab_resume_pending = false;
  bool _lab_sleeping = false;
  bool _lab_session_ldo = false;
  bool _lab_uncertain = false; // unread/ambiguous IRQ preserved for controlled recovery
  bool _lab_handoff_retry_eligible = false;
  mesh::w12pram::HandoffRetry _lab_handoff_retry;
  uint32_t _lab_uncertain_at=0, _lab_ambiguous_recoveries=0, _lab_cold_starts=0;
  bool _lab_transition_waiting=false;
  uint32_t _lab_transition_at=0;
  bool _lab_bench_complete = false;
  uint32_t _lab_pause_last=0, _lab_pause_min=UINT32_MAX, _lab_pause_max=0;
  uint32_t _lab_resume_last=0, _lab_resume_min=UINT32_MAX, _lab_resume_max=0;
  struct LabBench { uint32_t n=0, min=UINT32_MAX, max=0; uint64_t sum=0;
    void add(uint32_t v) { ++n; sum+=v; if(v<min) min=v; if(v>max) max=v; }
    uint32_t mean() const { return n ? uint32_t(sum/n) : 0; }
  } _lab_bench_up, _lab_bench_down, _lab_bench_control;
  uint32_t _lab_resume_at = 0, _lab_tx_pauses = 0, _lab_tx_resumes = 0;
  // Only the configured logical frequency is needed after admission; the
  // immutable hardware tuple and generation are retained in _lab_snap.
  float _lab_logical_mhz[2] = {};
  mesh::w12pram::Profile _lab_snap[2] = {};
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
  bool _lab_seq_requested = false;
  uint8_t _lab_seq_selected = 0;
  uint8_t _lab_seq_first = 5, _lab_seq_last = 8;
  mesh::w12pram::SequentialPlan _lab_seq_plan = {};
  mesh::w12pram::SequentialSlot _lab_seq_hit = {};
  uint32_t _lab_seq_words[mesh::w12pram::SequentialMaxSlots * 2] = {};
  uint8_t _lab_seq_rx_cr=0;
  bool _lab_seq_rx_crc=false, _lab_seq_rx_valid=false;
  uint32_t _lab_seq_rx_unknown=0;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  bool _lab_seq_tx_lease=false, _lab_seq_tx_prepared=false;
  mesh::PreTransmitBlock _lab_seq_tx_block=mesh::PreTransmitBlock::None;
  uint8_t _lab_seq_tx_profile=0;
  uint32_t _lab_seq_tx_busy=0, _lab_seq_tx_error=0, _lab_seq_tx_clear=0;
#endif
#endif
  mesh::w12pram::Profile _lab_last = {};
  float _lab_last_logical_mhz = 0;
  int _lab_last_profile = -1;
  int16_t _lab_error = 0;
  uint32_t _lab_resume_dropped = 0; // valid FIFO reads not delivered after resume failure
  int16_t _lab_last_recovery_error = 0;
  mesh::w12pram::RecoveryOrigin _lab_recovery_origin = mesh::w12pram::RecoveryOrigin::None;
  uint8_t _lab_recovery_timer = 0; // last cached observation before recovery
  uint32_t _lab_last_poll = 0, _lab_progress_at = 0, _lab_prev_cads = 0;
  uint32_t _lab_good = 0, _lab_bad = 0, _lab_recoveries = 0;
  uint32_t _lab_good_profile[2] = {};
#if defined(MESH_W12_RXPS_EXPERIMENT) && MESH_W12_RXPS_EXPERIMENT
  uint32_t _lab_busy_high=0, _lab_busy_low=0, _lab_busy_edges=0;
  bool _lab_busy_seen=false, _lab_busy_previous=false;
#endif
  uint8_t _lab_rx_preamble[2] = {}; // 0 uses normal profile auto/fixed choice
  mesh::w12pram::Status _lab_status = {};
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
  mesh::w12pram::HandoffDiagnostics _lab_handoff;
  // Called only after the guarded decision. Raw reads are nonclearing and
  // permitted only with confirmed chip-hook ownership relinquished.
  void labCaptureHandoffFailure(uint8_t reason,uint8_t detail,bool unhooked) {
    if(_lab_handoff.current.reason) return; // one failed attempt, one snapshot
    auto& d=_lab_handoff.current;
    d.software=hasPendingSoftwareRadioInterrupt();
    d.dio=digitalRead(P_LORA_DIO_1)==HIGH;
    if(unhooked && !isChipBusy()) {
      auto* r=static_cast<CustomLR2021*>(_radio);
      d.raw_irq=r->getIrqStatus(); // RadioLib exposes no error result for this read.
      d.fifo_rc=r->getRxFifoLevel(&d.fifo);
      d.raw=true;
      if(reason==2 && d.restart_stage==6) {
        // DCCM only: never inspect PRAM 0x101000 when activation may be lost.
        d.dccm_rc[0]=r->readRegMem32(0x8007F0,d.dccm,2);
        d.dccm_rc[1]=r->readRegMem32(0x800FF8,d.dccm+2,2);
        d.dccm_rc[2]=r->readRegMem32(0x806034,d.dccm+4,1);
      }
    }
    _lab_handoff.fail(reason,detail);
  }
#endif

  int16_t labScannerCommand(uint8_t op, const uint8_t* extra, size_t n, mesh::w12pram::Status& out) {
    if (n > 4) return RADIOLIB_ERR_UNKNOWN;
    uint8_t req[6] = {4, op, 0, 0, 0, 0};
    for (size_t i=0;i<n;i++) req[2+i]=extra[i];
    uint8_t response[40] = {};
    int16_t rc=static_cast<CustomLR2021*>(_radio)->labSpiCommand(0x012D, false, response, sizeof(response), req, n+2);
    if (rc == RADIOLIB_ERR_NONE) out=mesh::w12pram::decode(response);
    return rc;
  }
  bool labReinitialize(bool resume_rx=true) {
    _lab_pram_loaded=false; // the hard reinitialization invalidates resident code
    _lab_scan_active=false;
    static_cast<CustomLR2021*>(_radio)->labSetPramScan(false);
    const auto& p=_profiles.params(0);
    cacheParams(p.freq,p.bw,p.sf,p.cr);
    _active_profile=0;
    _profile_generation=_profiles.generation[0];
    _physical_preamble=profilePreamble(0);
    _rx_preamble_extra=_profiles.rxPreambleExtra(0);
#if MESH_ENABLE_MESHTEXT_WIRE || MESH_ENABLE_ETHERNET_WIRE || MESH_ENABLE_HOST_KISS
    _physical_protocol=p.protocol;
#endif
    _profile_refresh_required=true;
    bool ok=restoreAfterDeepInit();
    if (!ok) { _profile_repair_required=true; return false; }
    _lab_session_ldo=false;
    _profile_refresh_required=true; // regular scanner will republish its state
    if (!resume_rx) return true;
#if MESH_ENABLE_RADIO_DIRECTION
    if (!mesh::radioDirection::radioReceiveAllowed()) return true;
#endif
    startRecv();
    return isInRecvMode();
  }
  void labMarkUncertain() {
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    _lab_seq_tx_lease=false;
#endif
    if (!_lab_uncertain) { _lab_uncertain_at=millis(); _lab_handoff_retry_eligible=false; }
    _lab_uncertain=true; _lab_resume_pending=false;
    _profile_repair_required=true; _lab_error=RADIOLIB_ERR_UNKNOWN;
  }
  // SCN3 stopped its handler. Checked standby ends any active CAD; rebuild
  // the complete host tuple and RX IRQ mapping without overwriting PRAM.
  bool labWarmRestore(uint8_t target=0) {
    if (target>1 || (target==1 && !_profiles.enabled())) return false;
    auto* r=static_cast<CustomLR2021*>(_radio);
    const int16_t standby_rc=r->standby();
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
    _lab_handoff.current.standby_rc=standby_rc;
#endif
    if (standby_rc!=RADIOLIB_ERR_NONE) {
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      labCaptureHandoffFailure(1,1,true);
#endif
      return false;
    }
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
    // Preserve the original A || B || A call order and short-circuit behavior.
    auto& guards=_lab_handoff.current.guards;
    guards[0]=hasPendingRadioInterrupt();
    if(!guards[0]) {
      guards[1]=isPacketPendingOrReceiving();
      if(!guards[1])guards[2]=hasPendingRadioInterrupt();
    }
    const bool blocked=guards[0]>0 || guards[1]>0 || guards[2]>0;
#else
    const bool blocked=hasPendingRadioInterrupt() || isPacketPendingOrReceiving() || hasPendingRadioInterrupt();
#endif
    if (blocked) {
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      labCaptureHandoffFailure(1,2,true);
#endif
      // Do not reset/clear an IRQ or FIFO that raced the handoff. Ownership
      // is ambiguous after unhooking; stop all automatic actions for review.
      labMarkUncertain(); _lab_scan_active=false; state=0;
      return false;
    }
    _lab_scan_active=false; r->labSetPramScan(false);
    const auto& p=_profiles.params(target);
    _physical_preamble=profilePreamble(target);
    _rx_preamble_extra=_profiles.rxPreambleExtra(target);
    invalidateScanTuple();
    if (!applyParams(p.freq,p.bw,p.sf,p.cr)) {
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      labCaptureHandoffFailure(1,3,true);
#endif
      return false;
    }
#if MESH_ENABLE_MESHTEXT_WIRE || MESH_ENABLE_ETHERNET_WIRE || MESH_ENABLE_HOST_KISS
    if (!applyProtocol(p.protocol)) {
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      labCaptureHandoffFailure(1,4,true);
#endif
      return false;
    }
    _physical_protocol=p.protocol;
#endif
    cacheParams(p.freq,p.bw,p.sf,p.cr);
    _active_profile=target; _profile_generation=_profiles.generation[target];
    _profile_refresh_required=false; _profile_repair_required=false;
    state=0;
#if MESH_ENABLE_RADIO_DIRECTION
    if (!mesh::radioDirection::radioReceiveAllowed()) return true;
#endif
    startRecv();
    const bool receiving=isInRecvMode();
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
    if(!receiving)labCaptureHandoffFailure(1,5,true);
#endif
    return receiving;
  }
  bool labRecover(int16_t err, mesh::w12pram::RecoveryOrigin origin=mesh::w12pram::RecoveryOrigin::Other) {
    _lab_handoff_retry.cancel(); // never let an old retry mask a later fault
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    _lab_seq_tx_lease=false;
#endif
    _lab_error=err; _lab_last_recovery_error=err; _lab_recovery_origin=origin;
    _lab_recovery_timer=mesh::w12pram::timeoutObservation(_lab_status);
    ++_lab_recoveries; _lab_resume_pending=false;
    _lab_auto.observe(_profiles.generation[0],_profiles.generation[1]);
    _lab_auto.block(mesh::w12pram::AutoPolicy::Reason::Failed);
    // A chip reset tears down even a stuck PRAM hook and all custom code.
    if (!labReinitialize()) { _profile_repair_required=true; return false; }
    return true;
  }

public:
  bool getW12PramRxSnapshot(mesh::W12PramRxSnapshot& out) const override {
    out={};
    if (!_lab_scan_active || _lab_last_profile<0) return false;
    out.logical_freq_hz=uint32_t(_lab_last_logical_mhz*1000000.0f);
    out.actual_freq_hz=_lab_last.freq_hz; out.bw_hz=_lab_last.bw_hz;
    out.generation=_lab_last.generation; out.preamble=_lab_last.preamble;
    out.profile=uint8_t(_lab_last_profile); out.sf=_lab_last.sf; out.cr=_lab_last.cr; out.valid=true;
    return true;
  }
  uint32_t getEstAirtimeFor(int len) override {
#if defined(MESH_W12_MULTISF_EXPERIMENT) && MESH_W12_MULTISF_EXPERIMENT
    if (_multi_sf_enabled) return RadioLibWrapper::getProfileAirtime(0,len,_cur_cr);
#endif
    // Keep the coding rate for a profile disabled during scanner release.
    if (_lab_scan_active && _lab_last_profile>=0)
      return getProfileAirtime(uint8_t(_lab_last_profile),len,_lab_last.cr);
    // LR2021::getTimeOnAir reads the packet type over SPI. Once RXPS is
    // armed that NSS pulse can wake/stop the autonomous duty-cycle loop.
    // The active profile is LoRa, so use the cached tuple instead. Supplying
    // the coding rate also avoids getProfileAirtime's single-radio fallback.
    if (_rx_ps_armed && _params_valid && _active_profile < 2 && _cur_cr >= 4 && _cur_cr <= 8)
      return getProfileAirtime(_active_profile,len,_cur_cr);
    return RadioLibWrapper::getEstAirtimeFor(len);
  }
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
  uint32_t getReceivedAirtimeFor(uint8_t profile, int len, uint32_t legacy) override {
    if (_lab_seq_requested && _lab_scan_active && _lab_last_profile==profile) {
      uint32_t ms=0;
      if (_lab_seq_rx_valid && mesh::w12pram::sequentialReceiveAirtime(
              _lab_last,_lab_seq_rx_cr,_lab_seq_rx_crc,len,ms)) return ms;
      // Do not claim a configured coding rate is the received header's rate.
      ++_lab_seq_rx_unknown;
      return 0;
    }
    return legacy;
  }
#endif
  float packetScore(float snr, int len) override {
    if (_lab_scan_active && _lab_last_profile>=0) return packetScoreInt(snr,_lab_last.sf,len);
    return RadioLibWrapper::packetScore(snr,len);
  }
  bool labScannerUncertain() const { return _lab_uncertain; }
  bool labScannerActive() const { return _lab_scan_active; }
  bool hasAutonomousProfileIdle() const override {
#if defined(NRF52_PLATFORM)
    // No nRF wake/IRQ ownership has been qualified for this scanner.
    return false;
#else
    return _lab_scan_active && _lab_status.hooked;
#endif
  }
  // A deferred attempt is not a successful reset. Retry on the health-poll
  // cadence; once scanner ownership ends the same deadline remains due.
  uint32_t labAGCMaintenanceRetryMs() const override {
#if MESH_WARM_RX_REFRESH
    // A real pulse obtains a checked warm pause and restores the resident
    // scanner afterwards. Only ambiguous recovery retains the retry hold.
    return _lab_uncertain ? 1000U : 0U;
#else
    return (_lab_scan_active || _lab_uncertain) ? 1000U : 0U;
#endif
  }
#if defined(MESH_W12_RXPS_EXPERIMENT) && MESH_W12_RXPS_EXPERIMENT
  void labRxpsBusyStatus(char* out, size_t capacity) const {
    const auto& trace=mesh::w12pram::spiTrace();
    snprintf(out,capacity,"RXPS busy=%lu/%lu edges=%lu armed=%u spi=%lu first=%04X,%04X,%04X,%04X modes=%u,%u,%u,%u,%u,%u bad=%u",
        (unsigned long)_lab_busy_high,(unsigned long)_lab_busy_low,
        (unsigned long)_lab_busy_edges,unsigned(_rx_ps_armed), (unsigned long)trace.count,
        trace.first[0],trace.first[1],trace.first[2],trace.first[3],
        unsigned(trace.modes[0]),unsigned(trace.modes[1]),unsigned(trace.modes[2]),
        unsigned(trace.modes[3]),unsigned(trace.modes[4]),unsigned(trace.modes[5]),
        unsigned(trace.invalid_status));
  }
#endif
  bool getProfileIdleDelay(uint32_t& delay_ms) const override {
    if (!_lab_scan_active) return RadioLibWrapper::getProfileIdleDelay(delay_ms);
#if defined(NRF52_PLATFORM)
    // Poll through the normal host loop: no radio-owned idle sleep on nRF yet.
    delay_ms = 0;
    return false;
#else
    // The LR2021 owns both visits. The ESP32 may sleep without stopping CAD;
    // the board's level-triggered GPIO check protects an arriving RxDone.
    // Wake at least once per second to service the existing progress watchdog.
    const bool blocked = _lab_uncertain || _lab_sleeping || _lab_resume_pending
        || _profile_repair_required || _cw_active || !isInRecvMode()
        || !_profiles.enabled() || hasPendingRadioInterrupt()
        || digitalRead(P_LORA_DIO_1) == HIGH;
    const bool generations_match = _profiles.generation[0] == _lab_snap[0].generation
        && _profiles.generation[1] == _lab_snap[1].generation;
    delay_ms = mesh::w12pram::idleBudget(_lab_scan_active, _lab_status.hooked,
        blocked, generations_match, uint32_t(millis()), _lab_last_poll,
        mesh::esp32::autonomousProfileSleepSliceMillis());
    return delay_ms != 0;
#endif
  }
  void labScannerStatus(char* out, size_t cap) const {
    const auto reason=_lab_uncertain ? mesh::w12pram::AutoPolicy::Reason::Uncertain : _lab_auto.reason();
    snprintf(out,cap,"PRAM %s auto=%s fallback=%s uncertain=%u hook=%u state=%u ch=%u hit=%u cad=%lu good=%lu bad=%lu lost=%lu err=%d rec=%lu tx=%lu/%lu resume=%u",
      _lab_scan_active?"on":"off",_lab_auto.enabled()?"on":"off",mesh::w12pram::autoReasonName(reason),_lab_uncertain,_lab_status.hooked,_lab_status.state,_lab_status.current,_lab_status.last_hit,
      (unsigned long)_lab_status.cads,(unsigned long)_lab_good,(unsigned long)_lab_bad,
      (unsigned long)_lab_status.lost,(int)_lab_error,(unsigned long)_lab_recoveries,
      (unsigned long)_lab_tx_pauses,(unsigned long)_lab_tx_resumes,_lab_resume_pending);
  }
  void labScannerDiag(char* out, size_t cap) const {
    snprintf(out,cap,"PRAM diag cached irq=%08lX lost_irq=%08lX gate=%08lX events=%lu good=%lu/%lu rxpre=%u/%u (0=profile)",
      (unsigned long)_lab_status.irq,(unsigned long)_lab_status.lost_irq,(unsigned long)_lab_status.irq_gate,
      (unsigned long)_lab_status.events,(unsigned long)_lab_good_profile[0],(unsigned long)_lab_good_profile[1],
      _lab_rx_preamble[0],_lab_rx_preamble[1]);
  }
  void labScannerRecoveryDiag(char* out, size_t cap) const {
    snprintf(out,cap,"PRAM recovery origin=%s err=%d count=%lu ambiguous=%lu lost_read=%lu cold=%lu timer=%s cached=%s",
      mesh::w12pram::recoveryOriginName(_lab_recovery_origin),
      int(_lab_last_recovery_error),(unsigned long)_lab_recoveries,(unsigned long)_lab_ambiguous_recoveries,(unsigned long)_lab_resume_dropped,(unsigned long)_lab_cold_starts,
      mesh::w12pram::timeoutObservationName(_lab_recovery_timer),
      mesh::w12pram::timeoutObservationName(mesh::w12pram::timeoutObservation(_lab_status)));
  }
  void labScannerHandoffDiag(char* out,size_t cap) const {
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
    _lab_handoff.format(out,cap);
#else
    snprintf(out,cap,"PRAM handoff diagnostics not built");
#endif
  }
  bool labScannerSetRxPreamble(unsigned profile, unsigned preamble) {
    if (_lab_scan_active || _lab_resume_pending || _lab_uncertain || profile<1 || profile>2 || (preamble && (preamble<8 || preamble>255))) return false;
    _lab_rx_preamble[profile-1]=uint8_t(preamble); return true;
  }
  void labScannerTiming(char* out, size_t cap) const {
    snprintf(out,cap,"PRAM handoff us: pause=%lu/%lu/%lu resume=%lu/%lu/%lu n=%lu/%lu",
      (unsigned long)_lab_pause_last,(unsigned long)(_lab_pause_min==UINT32_MAX?0:_lab_pause_min),(unsigned long)_lab_pause_max,
      (unsigned long)_lab_resume_last,(unsigned long)(_lab_resume_min==UINT32_MAX?0:_lab_resume_min),(unsigned long)_lab_resume_max,
      (unsigned long)_lab_tx_pauses,(unsigned long)_lab_tx_resumes);
  }
  void labScannerBenchStatus(char* out, size_t cap) const {
    if (!_lab_bench_complete) { snprintf(out,cap,"PRAM bench: no completed run"); return; }
    snprintf(out,cap,"PRAM cfg SPI us 1>2=%lu/%lu/%lu 2>1=%lu/%lu/%lu noop=%lu/%lu/%lu n=%lu; excludes CAD dwell/RX lock",
      (unsigned long)_lab_bench_up.min,(unsigned long)_lab_bench_up.mean(),(unsigned long)_lab_bench_up.max,
      (unsigned long)_lab_bench_down.min,(unsigned long)_lab_bench_down.mean(),(unsigned long)_lab_bench_down.max,
      (unsigned long)_lab_bench_control.min,(unsigned long)_lab_bench_control.mean(),(unsigned long)_lab_bench_control.max,
      (unsigned long)_lab_bench_up.n);
  }
  void labScannerLast(char* out, size_t cap) const {
    if (_lab_last_profile < 0) { snprintf(out,cap,"PRAM last: none"); return; }
    snprintf(out,cap,"PRAM last: radio=%d freq=%.6f MHz actual=%lu Hz bw=%lu Hz sf=%u cr=%u pre=%u gen=%lu",
      _lab_last_profile+1,(double)_lab_last_logical_mhz,(unsigned long)_lab_last.freq_hz,
      (unsigned long)_lab_last.bw_hz,_lab_last.sf,_lab_last.cr,_lab_last.preamble,(unsigned long)_lab_last.generation);
  }
  mesh::RadioParamApplyResult labPauseScanner(bool for_tx=false, uint8_t target=0
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      ,const char* origin="host"
#endif
      ) {
    using Result=mesh::RadioParamApplyResult;
    if (!_lab_scan_active) return Result::APPLIED;
    const uint32_t started=micros();
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
    _lab_handoff.begin(origin,millis());
#endif
    if (hasPendingRadioInterrupt() || isChipBusy()) return Result::BUSY;
    mesh::w12pram::Status reply={};
    const int16_t rc=labScannerCommand(6,nullptr,0,reply);
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
    _lab_handoff.current.op_rc=rc;
    if(rc==RADIOLIB_ERR_NONE) {
      _lab_handoff.current.state=reply.state;_lab_handoff.current.current=reply.current;
      _lab_handoff.current.op_irq=reply.irq;
    }
#endif
    // A failed SPI transaction may still have stopped the chip; preserve the
    // ambiguous state until bounded recovery rather than resetting it here.
    if (rc!=RADIOLIB_ERR_NONE) {
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      labCaptureHandoffFailure(3,0,false);
#endif
      labMarkUncertain(); return Result::FAILED;
    }
    const auto decision=mesh::w12pram::pauseResult(reply);
    if (decision==mesh::w12pram::PauseResult::Busy) return Result::BUSY;
    if (decision!=mesh::w12pram::PauseResult::Stopped) {
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      labCaptureHandoffFailure(4,0,false);
#endif
      labMarkUncertain(); return Result::FAILED;
    }
    // The guarded stop ends ROM ownership, but CAD hardware may still run.
    // Checked standby and full tuple restore precede channel check and TX.
    if (!labWarmRestore(target)) {
      if (_lab_uncertain) {
        // A successful guarded stop was followed by a raced IRQ. Only this
        // specific handoff permits delayed re-entry after a successful reset.
        _lab_handoff_retry_eligible=true;
        return Result::BUSY; // preserve ambiguous FIFO, no reset
      }
      labMarkUncertain(); return Result::FAILED;
    }
    if (for_tx) {
      _lab_pause_last=uint32_t(micros()-started);
      if (_lab_pause_last<_lab_pause_min) _lab_pause_min=_lab_pause_last;
      if (_lab_pause_last>_lab_pause_max) _lab_pause_max=_lab_pause_last;
    }
    return Result::APPLIED;
  }
  bool labQuiesceForReset() {
    if (beginReconfigure()>1) return false;
    if (hasPendingRadioInterrupt() || digitalRead(P_LORA_DIO_1)==HIGH) {
      labMarkUncertain(); return false;
    }
    return true;
  }
#if MESH_WARM_RX_REFRESH
  bool labMaintenanceColdLeaseCurrent() const {
    return _agc_pram_cold_restore_owned && _agc_pram_restore_owned && _agc_pram_paused
        && _rxps_pulse.pending && _agc_pram_arm_issued
        && _rxps_pulse.phase==RxpsPulse::Phase::Rearm && _lab_resume_pending
        && !_lab_uncertain && !_lab_sleeping && !_lab_scan_active && _profiles.enabled()
        && _profiles.generation[0]==_agc_pram_generations[0]
        && _profiles.generation[1]==_agc_pram_generations[1];
  }
  bool labQuiesceMaintenanceColdReset() {
    if(!labMaintenanceColdLeaseCurrent() || _agc_pram_cold_tried || !_lab_pram_loaded || !_lab_session_ldo
        || _profile_repair_required || _profile_retry_at || state==3 || _cw_active || labExclusivePending()) return false;
#if MESH_ENABLE_RADIO_DIRECTION
    if(!mesh::radioDirection::radioReceiveAllowed()) return false;
#endif
#if MESH_ENABLE_TX_BEACONS
    if(isBeaconRadioOwned()) return false;
#endif
#if MESH_ENABLE_CARRIER_TOOLS
    if(_morse_owned) return false;
#endif
#if MESH_ENABLE_MORSE_RX
    if(_morse_rx_owned) return false;
#endif
    auto* r=static_cast<CustomLR2021*>(_radio);
    const auto quiet=[&](bool standby) {
      if(isChipBusy() || hasPendingRadioInterrupt() || digitalRead(P_LORA_DIO_1)==HIGH) return false;
      uint32_t irq=0;uint8_t mode=0;uint16_t fifo=0;
      if(r->agcPulseStatus(irq,mode)!=RADIOLIB_ERR_NONE || mode==5 || (standby && mode!=1)) return false;
      // Error flags may be the reason for recovery; they are never cleared to
      // admit it. Every RX, other IRQ and FIFO byte still blocks the reset.
      if(irq & ~(RADIOLIB_LR2021_IRQ_ERROR | RADIOLIB_LR2021_IRQ_CMD_ERROR)) return false;
      if(r->getRxFifoLevel(&fifo)!=RADIOLIB_ERR_NONE || fifo) return false;
      return !hasPendingRadioInterrupt() && digitalRead(P_LORA_DIO_1)!=HIGH && !isChipBusy();
    };
    if(!quiet(false) || r->standby()!=RADIOLIB_ERR_NONE || !quiet(true)) return false;
    if(!labMaintenanceColdLeaseCurrent()) return false;
    // Only an admitted actual reset consumes the one retry in this lease.
    _agc_pram_cold_tried=true;
    return true;
  }
#endif
  bool labScannerStop() {
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    _lab_seq_tx_lease=false;
#endif
    _lab_resume_pending=false; // manual off remains off even during TX pause
    if (_lab_uncertain) return false;
    if (state==3 || isChipBusy() || hasPendingRadioInterrupt()) return false;
    if (!_lab_scan_active && !_lab_session_ldo) return true;
    const auto rc=labPauseScanner();
    if (rc!=mesh::RadioParamApplyResult::APPLIED) return false;
    // The warm handoff has resumed RX. Quiesce it again before the reset;
    // a packet arriving during that window must not be silently erased.
    if (!labQuiesceForReset()) return false;
    // Explicit exit restores the configured regulator and tears down PRAM.
    return labReinitialize();
  }
  bool labScannerProfilesSupported() {
    if (!_profiles.enabled()) return false;
    mesh::w12pram::Profile scan[2] = {};
    for (uint8_t i=0;i<2;i++) {
      const auto& p=_profiles.params(i);
      const uint16_t pre=_lab_rx_preamble[i] ? _lab_rx_preamble[i] : profilePreamble(i);
      if (p.protocol != mesh::RadioProfileProtocol::MeshCore || !validateProfile(p) || pre==0 || pre>255) return false;
      scan[i]={uint32_t(hardwareFrequencyMHz(p.freq)*1000000.0f),uint32_t(p.bw*1000.0f),p.sf,p.cr,uint8_t(pre),_profiles.generation[i]};
      mesh::w12pram::Packed packed;
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
      if (_lab_seq_requested && i==_lab_seq_selected) {
        if (!mesh::w12pram::packSequentialLab(scan[i],packed)) return false;
      } else
#endif
      if (!mesh::w12pram::pack(scan[i],packed)) return false;
    }
    if (labs((long)scan[0].freq_hz-(long)scan[1].freq_hz) >= 20000000L) return false;
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
    if (_lab_seq_requested) {
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
      if (mesh::radioDirection::mode() != mesh::radioDirection::Mode::Rx
          && mesh::radioDirection::mode() != mesh::radioDirection::Mode::Both) return false;
      if (!mesh::w12pram::sequentialChannelsDisjoint(scan[0],scan[1])) return false;
#else
      if (mesh::radioDirection::mode() != mesh::radioDirection::Mode::Rx) return false;
#endif
      // Never overwrite an active slot map: an unread FIFO still owns it.
      if (_lab_scan_active) return true;
      return mesh::w12pram::sequentialPlan(scan,_lab_seq_selected,_lab_seq_first,_lab_seq_last,_lab_seq_plan);
    }
#endif
    return true;
  }
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
  // Explicitly stopped and receive-only; never enable on a live TX-capable radio.
  bool labSequentialConfigure(int selected) {
    if (_lab_scan_active || _lab_uncertain || _lab_auto.enabled() || state==3 || _cw_active) return false;
    if (selected < 0) { _lab_seq_requested=false; _lab_seq_plan.count=0; return true; }
    if (selected > 1 || !_profiles.enabled()
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
        || (mesh::radioDirection::mode() != mesh::radioDirection::Mode::Rx
            && mesh::radioDirection::mode() != mesh::radioDirection::Mode::Both)) return false;
#else
        || mesh::radioDirection::mode() != mesh::radioDirection::Mode::Rx) return false;
#endif
    _lab_seq_selected=uint8_t(selected); _lab_seq_requested=true; _lab_seq_plan.count=0; return true;
  }
  bool labSequentialSetRange(uint8_t first, uint8_t last) {
    if (_lab_scan_active || _lab_uncertain || _lab_auto.enabled() || state==3 || _cw_active
        || first<5 || last>10 || first>last || last-first>=mesh::w12pram::SequentialMaxSlots-1) return false;
    _lab_seq_first=first; _lab_seq_last=last; _lab_seq_plan.count=0;
    return true;
  }
  void labSequentialStatus(char* out, size_t cap) const {
    snprintf(out,cap,"seq=%s radio=%u sf=%u-%u slots=%u cad=%u flags=%02x scanner=%s %s rxcr=%u crc=%u pre=assumed unknown=%lu",
        _lab_seq_requested?"on":"off",unsigned(_lab_seq_selected+1),
        unsigned(_lab_seq_first),unsigned(_lab_seq_last),unsigned(_lab_seq_plan.count),unsigned(MESH_W12_PRAM_SEQ_SYMBOLS),
        unsigned(MESH_W12_PRAM_SEQ_FLAGS),_lab_scan_active?"on":"off/fallback",
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
        "tx-lab",
#else
        "receive-only",
#endif
        unsigned(_lab_seq_rx_cr),unsigned(_lab_seq_rx_crc),
        (unsigned long)_lab_seq_rx_unknown);
  }
#endif
  // The setting is intentionally RAM-only: explicit off holds for this boot.
  // Initial activation is queued so the radio can finish pending work safely.
  bool labScannerSetAutomatic(bool enabled) {
    if (!enabled) {
      if (!labScannerStop()) return false;
      _lab_auto.setEnabled(false);
      return true;
    }
    if (_lab_uncertain || mesh::lr2021::safeMode()) return false;
    _lab_auto.setEnabled(true);
    return true;
  }
  bool _lab_user_auto_off=false;
  bool labScannerSetAutomaticManual(bool enabled) {
    if (!enabled && !_lab_scan_active && !_lab_session_ldo && !_lab_uncertain) {
      // A separate radio owner may be transmitting. Nothing scanner-owned
      // remains to stop, so remember explicit off without interrupting it.
      _lab_auto.setEnabled(false);
      _lab_resume_pending=false;
    } else if (!labScannerSetAutomatic(enabled)) return false;
    _lab_user_auto_off=!enabled;
    // A deliberate user action supersedes an outstanding automatic retry.
    _lab_handoff_retry.cancel();
    if (!enabled) _lab_exclusive_restore_auto=false;
    return true;
  }
  // The PRAM program uses the high byte for RX packet setup and the
  // preamble-to-header timer. Keep the wire estimate in the snapshots for
  // airtime accounting and TX handoff, including sequential multi-SF scans.
  uint32_t labScanRxWord(uint8_t profile, uint32_t modem) const {
    if (_lab_rx_preamble[profile]) return modem;
    const uint16_t wire = modem >> 24;
    const uint8_t sf = (modem >> 4) & 0x0f;
    const uint16_t rx = wire + _profiles.rxPreambleExtra(profile, sf);
    return (modem & 0x00ffffffUL) | (uint32_t(rx > 255 ? 255 : rx) << 24);
  }
  bool labScannerStart(bool automatic=false) {
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
    // Retain the first failing warm-restart phase before labMarkUncertain can
    // trigger recovery; a later host reset must not erase SCN3 identity evidence.
    auto& restart=_lab_handoff.current;
    restart.restart_stage=1;restart.restart_rc=-32768;
    restart.major=restart.minor=0;
    for(uint8_t& byte:restart.ident)byte=0;
    restart.restart_hook=255;
#endif
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    // A restart attempt relinquishes any paused-TX lease even if restart fails.
    _lab_seq_tx_lease=false; _lab_seq_tx_prepared=false;
#endif
    const uint32_t started=micros();
    if (mesh::lr2021::safeMode()) return false;
#if MESH_ENABLE_RADIO_DIRECTION
    if (!mesh::radioDirection::radioReceiveAllowed()) return false;
#endif
    if (_lab_uncertain || _lab_sleeping || _lab_scan_active || (automatic && !_lab_pram_loaded) || !_profiles.enabled() || !_params_valid || _rx_ps_enabled || _cw_active
        || state == 3 || isChipBusy() || hasPendingRadioInterrupt() || isPacketPendingOrReceiving()) return false;
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    if (_lab_seq_requested && mesh::radioDirection::mode() != mesh::radioDirection::Mode::Rx
        && mesh::radioDirection::mode() != mesh::radioDirection::Mode::Both) return false;
#else
    if (_lab_seq_requested && mesh::radioDirection::mode() != mesh::radioDirection::Mode::Rx) return false;
#endif
#endif
#if MESH_ENABLE_TX_BEACONS
    if (isBeaconRadioOwned()) return false;
#endif
    mesh::w12pram::Packed packed[2] = {};
    for (uint8_t i=0;i<2;i++) {
      const auto& p=_profiles.params(i);
      const uint16_t pre=_lab_rx_preamble[i] ? _lab_rx_preamble[i] : profilePreamble(i);
      if (p.protocol != mesh::RadioProfileProtocol::MeshCore || !validateProfile(p) || pre==0 || pre>255) return false;
      _lab_logical_mhz[i]=p.freq;
      _lab_snap[i]={uint32_t(hardwareFrequencyMHz(p.freq)*1000000.0f),uint32_t(p.bw*1000.0f),p.sf,p.cr,uint8_t(pre),_profiles.generation[i]};
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
      if (_lab_seq_requested && i==_lab_seq_selected) {
        if (!mesh::w12pram::packSequentialLab(_lab_snap[i],packed[i])) return false;
      } else
#endif
      if (!mesh::w12pram::pack(_lab_snap[i],packed[i])) return false;
    }
    if (labs((long)_lab_snap[0].freq_hz-(long)_lab_snap[1].freq_hz) >= 20000000L) return false;
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
    if (_lab_seq_requested) {
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
      if (!mesh::w12pram::sequentialChannelsDisjoint(_lab_snap[0],_lab_snap[1])) return false;
#endif
      if (!mesh::w12pram::sequentialPlan(_lab_snap,_lab_seq_selected,_lab_seq_first,_lab_seq_last,_lab_seq_plan)) return false;
      for (uint8_t i=0;i<_lab_seq_plan.count;i++) {
        _lab_seq_words[i*2]=_lab_seq_plan.slots[i].packed.frequency;
        const auto& slot = _lab_seq_plan.slots[i];
        _lab_seq_words[i*2+1]=labScanRxWord(slot.logical_profile, slot.packed.modem);
      }
    }
#endif
    auto* r=static_cast<CustomLR2021*>(_radio);
    int16_t rc=RADIOLIB_ERR_NONE;
    if (automatic) {
      // Includes pre- and post-standby RxDone checks; never reset a late FIFO.
#if MESH_WARM_RX_REFRESH
      if(_agc_pram_restore_owned) {
        // The pulse already owns this RX lease. Reacquire PRAM without the
        // ordinary external-mutation gate, retaining both late-FIFO checks.
        if(isChipBusy() || hasPendingRadioInterrupt() || isReceivingPacket()) return false;
        if(r->standby()!=RADIOLIB_ERR_NONE) return false;
        if(hasPendingRadioInterrupt() || isReceivingPacket()) return false;
      } else
#endif
      {
      const uint8_t admitted=beginReconfigure();
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      restart.restart_stage=2;restart.restart_rc=admitted;
#endif
      if (admitted>1) return false;
      }
    } else {
      // Quiesce RX before the hard reset; a completion racing standby keeps
      // ownership of its FIFO. A late physical IRQ after admission is
      // ambiguous, so retain it for bounded recovery rather than clearing it.
#if MESH_WARM_RX_REFRESH
      if(_agc_pram_cold_restore_owned) {
        if(!labQuiesceMaintenanceColdReset()) return false;
      } else
#endif
      if (!labQuiesceForReset()) return false;
      ++_lab_cold_starts;
      // Stay in standby after reinitialization: briefly entering RX here
      // could admit a packet immediately before the PRAM load.
      if (!labReinitialize(false)) return false;
    }
    if (rc==RADIOLIB_ERR_NONE) {
      rc=r->setRegulatorLDO(); // scanner bypasses DCDC workaround
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      restart.restart_stage=3;restart.restart_rc=rc;
#endif
      if (rc==RADIOLIB_ERR_NONE) _lab_session_ldo=true;
    }
    uint8_t major=0,minor=0;
    if (rc==RADIOLIB_ERR_NONE) {
      rc=r->getVersion(&major,&minor);
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      restart.restart_stage=4;restart.restart_rc=rc;restart.major=major;restart.minor=minor;
#endif
    }
    if (rc==RADIOLIB_ERR_NONE && (major!=1 || minor!=0x18)) rc=RADIOLIB_ERR_UNKNOWN;
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
    if(restart.restart_stage==4)restart.restart_rc=rc;
#endif
#if MESH_WARM_RX_REFRESH
    if(rc==RADIOLIB_ERR_NONE && !automatic && _agc_pram_cold_restore_owned) {
      if(!labMaintenanceColdLeaseCurrent()) rc=RADIOLIB_ERR_UNKNOWN;
      else {
        const float frequencies[2]={_lab_snap[0].freq_hz/1000000.0f,_lab_snap[1].freq_hz/1000000.0f};
        rc=recordApply(mesh::lr2021::ApplyStatus::Stage::Calibration,
            r->resetReceiverCalibration(frequencies,2,false));
      }
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      restart.restart_stage=12;restart.restart_rc=rc;
#endif
    }
#endif
    if (!automatic) {
      const size_t words=sizeof(w12_pram_scan_blob)/sizeof(w12_pram_scan_blob[0]);
      for (size_t at=0;rc==RADIOLIB_ERR_NONE && at<words;) {
        size_t count=words-at<32 ? words-at : 32;
        rc=r->writeRegMem32(0x801000u+uint32_t(at*4),w12_pram_scan_blob+at,count);
        at+=count;
      }
      if(rc==RADIOLIB_ERR_NONE)rc=r->activatePram();
      if(rc==RADIOLIB_ERR_NONE)_lab_pram_loaded=true;
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      if(restart.restart_rc==RADIOLIB_ERR_NONE) {restart.restart_stage=5;restart.restart_rc=rc;}
#endif
    }
    uint8_t req=2,ident[4]={};
    if (rc==RADIOLIB_ERR_NONE) {
      rc=r->labSpiCommand(0x012D,false,ident,4,&req,1);
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      restart.restart_stage=6;restart.restart_rc=rc;
      for(uint8_t i=0;i<4;++i)restart.ident[i]=ident[i];
#endif
    }
    if (rc==RADIOLIB_ERR_NONE && (ident[0]!='S'||ident[1]!='C'||ident[2]!='N'||ident[3]!='3')) rc=RADIOLIB_ERR_UNKNOWN;
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
    if(restart.restart_stage==6)restart.restart_rc=rc;
#endif
    if (rc==RADIOLIB_ERR_NONE) {
      rc=r->setRxTxFallbackMode(3); // FS
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      restart.restart_stage=7;restart.restart_rc=rc;
#endif
    }
    uint8_t enable=1;
    if (rc==RADIOLIB_ERR_NONE) {
      rc=r->labSpiCommand(0x0209,true,&enable,1);
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      restart.restart_stage=8;restart.restart_rc=rc;
#endif
    }
    if (rc==RADIOLIB_ERR_NONE) {
      rc=r->setDioIrqConfig(LR2021_IRQ_DIO,1u<<18); // RxDone only
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      restart.restart_stage=9;restart.restart_rc=rc;
#endif
    }
    uint32_t table[4]={packed[0].frequency,labScanRxWord(0, packed[0].modem),
                       packed[1].frequency,labScanRxWord(1, packed[1].modem)};
    if (rc==RADIOLIB_ERR_NONE) {
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
      if (_lab_seq_requested) rc=r->writeRegMem32(0x807800,_lab_seq_words,_lab_seq_plan.count*2);
      else
#endif
      rc=r->writeRegMem32(0x807800,table,4);
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      restart.restart_stage=10;restart.restart_rc=rc;
#endif
    }
    uint8_t args[]={2,1,8,0x10}; // normal two-profile scanner
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
    if (_lab_seq_requested) {
      args[0]=_lab_seq_plan.count; args[1]=MESH_W12_PRAM_SEQ_SYMBOLS; args[3]=MESH_W12_PRAM_SEQ_FLAGS;
    }
#endif
    if (rc==RADIOLIB_ERR_NONE) {
      rc=labScannerCommand(1,args,sizeof(args),_lab_status);
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      restart.restart_stage=11;restart.restart_rc=rc;restart.restart_hook=_lab_status.hooked;
#endif
    }
    if (rc==RADIOLIB_ERR_NONE && !_lab_status.hooked) rc=RADIOLIB_ERR_UNKNOWN;
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
    if(restart.restart_stage==11)restart.restart_rc=rc;
#endif
    if (rc!=RADIOLIB_ERR_NONE) {
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
      // SCN3 ownership may now be ambiguous; take no extra SPI snapshots.
      if(automatic
#if MESH_WARM_RX_REFRESH
          || _agc_pram_cold_restore_owned
#endif
          )labCaptureHandoffFailure(2,0,restart.restart_stage<11 && !_lab_scan_active);
#endif
      labMarkUncertain(); return false;
    }
    _lab_error=0;
    if (!automatic) {
      _lab_last_profile=-1; _lab_good=_lab_bad=0; _lab_good_profile[0]=_lab_good_profile[1]=0; _lab_tx_pauses=_lab_tx_resumes=0;
      _lab_pause_last=_lab_pause_max=_lab_resume_last=_lab_resume_max=0;
      _lab_pause_min=_lab_resume_min=UINT32_MAX;
    } else {
      ++_lab_tx_resumes; _lab_resume_last=uint32_t(micros()-started);
      if (_lab_resume_last<_lab_resume_min) _lab_resume_min=_lab_resume_last;
      if (_lab_resume_last>_lab_resume_max) _lab_resume_max=_lab_resume_last;
    }
    _lab_resume_pending=false;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    _lab_seq_tx_lease=false;
#endif
    _lab_scan_active=true; _lab_auto.active(); r->labSetPramScan(true); _lab_last_poll=millis(); _lab_progress_at=millis(); _lab_prev_cads=_lab_status.cads;
    state=1; // lab scanner owns the radio and has armed CAD/RX
    return true;
  }
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  // Final, mandatory check. The ordinary Dispatcher CAD timeout may permit TX
  // after a busy result, so that earlier check is not an authorization here.
  bool labSequentialTxClear() {
    const bool prepared=_lab_seq_tx_prepared;
    _lab_seq_tx_prepared=false; // every attempt consumes its authorization
    if (!_lab_seq_requested || !_lab_seq_tx_lease || !prepared || _lab_scan_active || _lab_uncertain
        || mesh::radioDirection::mode()!=mesh::radioDirection::Mode::Both
        || !_profiles.enabled() || _lab_seq_tx_profile>1
        || _profiles.generation[0]!=_lab_seq_plan.generation[0]
        || _profiles.generation[1]!=_lab_seq_plan.generation[1]
        || !mesh::w12pram::sequentialChannelsDisjoint(_lab_snap[0],_lab_snap[1])
        || _active_profile!=_lab_seq_tx_profile
        || _profile_generation!=_profiles.generation[_lab_seq_tx_profile]
        || !_params_valid || _profile_refresh_required || _profile_repair_required) {
      ++_lab_seq_tx_error; return false;
    }
    const auto& p=_profiles.params(_lab_seq_tx_profile);
    auto* r=static_cast<CustomLR2021*>(_radio);
    if (_cur_freq!=p.freq || _cur_bw!=p.bw || _cur_sf!=p.sf
        || _physical_preamble!=profilePreamble(_lab_seq_tx_profile)
        || r->getSpreadingFactor()!=p.sf || _cw_active || isChipBusy()
        || hasPendingRadioInterrupt() || isPacketPendingOrReceiving()) {
      ++_lab_seq_tx_busy; return false;
    }
    uint8_t sfs[mesh::w12pram::SequentialMaxSlots+1]={}, count=0;
    if (!mesh::w12pram::sequentialTxSFs(_lab_seq_plan,_lab_seq_tx_profile,p.sf,sfs,count)) {
      ++_lab_seq_tx_error; return false;
    }
    // Standby freezes RX before the first CAD clears IRQ flags. A packet may
    // complete during standby: preserve any latched FIFO rather than clear it.
    if (r->standby()!=RADIOLIB_ERR_NONE) { ++_lab_seq_tx_error; labMarkUncertain(); return false; }
    if (hasPendingRadioInterrupt() || isPacketPendingOrReceiving() || hasPendingRadioInterrupt()) {
      ++_lab_seq_tx_busy; labMarkUncertain(); return false;
    }
    state=0;
    int16_t result=RADIOLIB_CHANNEL_FREE;
    for (uint8_t i=0;i<count;++i) {
      if (r->setSpreadingFactor(sfs[i])!=RADIOLIB_ERR_NONE) { result=RADIOLIB_ERR_UNKNOWN; break; }
      result=performChannelScanWithTimeout(cadScanTimeoutMillis(sfs[i],p.bw));
      _board->serviceWatchdog();
      if (result!=RADIOLIB_CHANNEL_FREE) break;
    }
    const bool restored=r->standby()==RADIOLIB_ERR_NONE
        && r->setSpreadingFactor(p.sf)==RADIOLIB_ERR_NONE
        && r->clearIrqFlags(UINT32_MAX)==RADIOLIB_ERR_NONE;
    claimRadioInterrupt(); // CAD-only IRQ; RX has remained in standby.
    if (!restored) { ++_lab_seq_tx_error; labMarkUncertain(); return false; }
    if (result!=RADIOLIB_CHANNEL_FREE) {
      if (result==RADIOLIB_LORA_DETECTED) ++_lab_seq_tx_busy;
      else ++_lab_seq_tx_error;
      startRecv();
      if (!isInRecvMode()) labMarkUncertain();
      return false;
    }
    ++_lab_seq_tx_clear;
    return true;
  }
  void clearPreTransmitBlock() override { _lab_seq_tx_block=mesh::PreTransmitBlock::None; }
  mesh::PreTransmitBlock takePreTransmitBlock() override {
    const auto result=_lab_seq_tx_block;
    _lab_seq_tx_block=mesh::PreTransmitBlock::None;
    return result;
  }
  void labSequentialTxStatus(char* out, size_t cap) const {
    snprintf(out,cap,"seqtx=%s busy=%lu error=%lu clear=%lu",
        _lab_seq_tx_lease?"paused":"idle",(unsigned long)_lab_seq_tx_busy,
        (unsigned long)_lab_seq_tx_error,(unsigned long)_lab_seq_tx_clear);
  }
#endif
  mesh::RadioParamApplyResult prepareTransmitProfile(uint8_t p) override {
    return prepareTransmitProfile(p,false);
  }
  mesh::RadioParamApplyResult prepareTransmitProfile(uint8_t p, bool reply) override {
    using Result=mesh::RadioParamApplyResult;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    if (_lab_seq_requested) _lab_seq_tx_prepared=false;
#endif
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    if (_lab_seq_requested && (mesh::radioDirection::mode() != mesh::radioDirection::Mode::Both
        || (!_lab_scan_active && !_lab_seq_tx_lease))) return Result::BUSY;
#else
    if (_lab_seq_requested) return Result::FAILED;
#endif
#endif
    if (_lab_uncertain) return Result::BUSY;
    if (p>1 || !_profiles.canTransmit(p,reply)) return Result::FAILED;
    if (_lab_scan_active) {
      const Result paused=labPauseScanner(true,p);
      if (paused!=Result::APPLIED) return paused;
      ++_lab_tx_pauses;
      _lab_resume_pending=true;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
      if (_lab_seq_requested) { _lab_seq_tx_lease=true; _lab_seq_tx_profile=p; }
#endif
    }
    // Dispatcher runs the configured channel check and start in this same
    // synchronous turn. Never restart the scanner in the middle of that turn.
    if (_lab_resume_pending) _lab_resume_at=millis()+600;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    if (_lab_seq_requested && _lab_seq_tx_profile!=p) return Result::BUSY;
#endif
    const Result result=RadioLibWrapper::prepareTransmitProfile(p,reply);
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    if (_lab_seq_requested && result==Result::APPLIED) _lab_seq_tx_prepared=true;
#endif
    return result;
  }
  mesh::RadioParamApplyResult tryRestoreCodingRate(uint8_t cr) override {
    if (_lab_scan_active || _lab_uncertain) return mesh::RadioParamApplyResult::BUSY;
    const auto rc=RadioLibWrapper::tryRestoreCodingRate(cr);
    if (_lab_resume_pending) _lab_resume_at=millis()+600;
    return rc;
  }
  bool labScannerBench() {
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
    if (_lab_seq_requested) return false;
#endif
    // Explicit user request only; no CAD or RF transmit in this measurement.
    _lab_bench_complete=false;
    if (mesh::lr2021::safeMode() || !_lab_scan_active || !_profiles.enabled() || _profiles.generation[0]!=_lab_snap[0].generation
        || _profiles.generation[1]!=_lab_snap[1].generation || hasPendingRadioInterrupt() || isChipBusy()) return false;
    if (labPauseScanner()!=mesh::RadioParamApplyResult::APPLIED) return false;
    _lab_resume_pending=true; _lab_resume_at=millis()+600;
    if (beginReconfigure()>1) return false; // retain pending RxDone for normal receiver
    mesh::w12pram::Packed p[2]={};
    if (!mesh::w12pram::pack(_lab_snap[0],p[0]) || !mesh::w12pram::pack(_lab_snap[1],p[1])) { labRecover(RADIOLIB_ERR_UNKNOWN); return false; }
    auto* r=static_cast<CustomLR2021*>(_radio);
    auto call=[&](uint8_t action,const mesh::w12pram::Packed& profile,uint32_t& elapsed)->int16_t {
      uint8_t req[9]={}; mesh::w12pram::benchRequest(action,profile,req);
      uint8_t response=0; const uint32_t at=micros();
      const int16_t rc=r->labSpiCommand(0x012D,false,&response,1,req,sizeof(req));
      elapsed=uint32_t(micros()-at);
      return rc==RADIOLIB_ERR_NONE && response!=0x42 ? RADIOLIB_ERR_UNKNOWN : rc;
    };
    _lab_bench_up={}; _lab_bench_down={}; _lab_bench_control={};
    uint32_t elapsed=0; int16_t rc=call(1,p[0],elapsed); // establish primary
    for (unsigned i=0;rc==RADIOLIB_ERR_NONE && i<20;i++) {
      rc=call(0,p[0],elapsed); if (rc==RADIOLIB_ERR_NONE) _lab_bench_control.add(elapsed);
      if (rc==RADIOLIB_ERR_NONE) { rc=call(1,p[1],elapsed); if(rc==RADIOLIB_ERR_NONE) _lab_bench_up.add(elapsed); }
      if (rc==RADIOLIB_ERR_NONE) { rc=call(1,p[0],elapsed); if(rc==RADIOLIB_ERR_NONE) _lab_bench_down.add(elapsed); }
    }
    if (rc!=RADIOLIB_ERR_NONE) { labRecover(rc); return false; }
    if (!_profiles.enabled() || _profiles.generation[0]!=_lab_snap[0].generation || _profiles.generation[1]!=_lab_snap[1].generation) { labRecover(RADIOLIB_ERR_UNKNOWN); return false; }
    if (!labWarmRestore()) { if (!_lab_uncertain) labRecover(RADIOLIB_ERR_UNKNOWN); return false; }
    _lab_bench_complete=(_lab_bench_up.n==20 && _lab_bench_down.n==20 && _lab_bench_control.n==20);
    _lab_resume_at=millis()+50;
    return true;
  }
  uint32_t _lab_exclusive_until=0;
  bool _lab_exclusive_restore_auto=false;
  bool labExclusivePending() const {
    return _lab_exclusive_until && int32_t(millis()-_lab_exclusive_until)<0;
  }
  mesh::RadioParamApplyResult labReleaseForExclusive() {
    using Result=mesh::RadioParamApplyResult;
    // Keep automatic reacquisition away from a caller retrying BUSY. Expire
    // the lease if the caller gives up so ordinary reception can resume.
    _lab_exclusive_until=millis()+5000;
    if (!_lab_exclusive_until) _lab_exclusive_until=1;
#if defined(MESH_W12_MULTISF_EXPERIMENT) && MESH_W12_MULTISF_EXPERIMENT
    if (_multi_sf_enabled) {
      const Result released=trySetW12MultiSf(false,5,8);
      if (released!=Result::APPLIED) return released;
    }
#endif
    if (_lab_scan_active || _lab_session_ldo
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
        || _lab_seq_requested
#endif
        ) {
      const bool restore=_lab_auto.enabled();
      if (!labScannerSetAutomatic(false)) return Result::BUSY;
      _lab_exclusive_restore_auto=_lab_exclusive_restore_auto || restore;
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
      if (_lab_seq_requested && !labSequentialConfigure(-1)) return Result::BUSY;
#endif
    }
    return Result::APPLIED;
  }
#if MESH_ENABLE_TX_BEACONS
  mesh::RadioParamApplyResult prepareBeaconTransmit(const mesh::RadioProfileParams& p, int8_t power) override {
    using Result=mesh::RadioParamApplyResult;
    const Result released=labReleaseForExclusive();
    if (released!=Result::APPLIED) return released;
    if (_lab_uncertain) return Result::BUSY;
    if (_lab_scan_active) {
      const Result paused=labPauseScanner(true,0);
      if (paused!=Result::APPLIED) return paused;
      ++_lab_tx_pauses; _lab_resume_pending=true;
    }
    if (_lab_resume_pending) _lab_resume_at=millis()+600;
    return RadioLibWrapper::prepareBeaconTransmit(p,power);
  }
#endif
  bool labReconfigureBlocked() override {
    if (_lab_uncertain) return true; // retain ambiguous FIFO for explicit recovery
    if (!_lab_scan_active) return false;
    const auto paused=labPauseScanner();
    if (paused!=mesh::RadioParamApplyResult::APPLIED) return true;
    _lab_resume_pending=_lab_auto.enabled();
    _lab_resume_at=millis()+600;
    return false;
  }
  void idle() override { if (!_lab_scan_active && !_lab_uncertain) RadioLibWrapper::idle(); }
  void startRecv() override { if (!_lab_scan_active && !_lab_uncertain) RadioLibWrapper::startRecv(); }
  void resetAGC() override { if (!_lab_scan_active && !_lab_uncertain) RadioLibWrapper::resetAGC(); }
  bool tryResetAGC() override { return !_lab_scan_active && !_lab_uncertain && RadioLibWrapper::tryResetAGC(); }
  void triggerNoiseFloorCalibrate(int threshold) override {
    if (!_lab_scan_active && !_lab_uncertain) RadioLibWrapper::triggerNoiseFloorCalibrate(threshold);
  }
  bool labScannerRecover() {
    if (!_lab_uncertain) return false;
    _lab_uncertain=false; // explicit operator action discards ambiguous FIFO
    ++_lab_ambiguous_recoveries; ++n_recv_errors;
    labRecover(RADIOLIB_ERR_UNKNOWN, mesh::w12pram::RecoveryOrigin::Handoff);
    return !_profile_repair_required;
  }
  bool recoverRadio(bool hard) override {
    if (_lab_uncertain || _lab_scan_active) return false; // do not discard/replace scanner-owned state
    return RadioLibWrapper::recoverRadio(hard);
  }
  bool setTrackerSleep(bool sleeping) override {
    if (_lab_uncertain) return false;
    if (sleeping) {
      _lab_resume_pending=false;
      if (_lab_scan_active && labPauseScanner()!=mesh::RadioParamApplyResult::APPLIED) return false;
      _lab_sleeping=true;
    }
    const bool ok=RadioLibWrapper::setTrackerSleep(sleeping);
    if (!sleeping || !ok) _lab_sleeping=false;
    return ok;
  }
#if defined(MESH_W12_MULTISF_EXPERIMENT) && MESH_W12_MULTISF_EXPERIMENT && \
    defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
  uint32_t _multi_retry_at=0, _multi_gen0=UINT32_MAX, _multi_gen1=UINT32_MAX;
  uint8_t _multi_key_first=0, _multi_key_last=0, _multi_key_profile=0, _multi_key_flags=0;
  bool _multi_key_extra=false;
  bool _multi_key_enabled=false;
  bool _multi_failed=false;
  void serviceMultiSf(bool rx_allowed, bool radio_owned) {
    const auto& cfg=mesh::lr2021::multiSfSettings();
    // FHSS also reports radio2 disabled. It owns a single SF and its short
    // preamble window, so release side detectors until fixed-channel RX resumes.
    const bool wanted=mesh::lr2021::multiSfSettingsValid() && cfg.enabled
        && !mesh::lr2021::safeMode() && !_profiles.hoppingActive();
    const uint8_t flags=uint8_t(wanted) | (uint8_t(_profiles.enabled())<<1) | (uint8_t(rx_allowed)<<2);
    if (_multi_gen0!=_profiles.generation[0] || _multi_gen1!=_profiles.generation[1]
        || _multi_key_first!=cfg.first || _multi_key_last!=cfg.last
        || _multi_key_profile!=cfg.profile || _multi_key_flags!=flags
        || _multi_key_extra!=(_numSideDet!=0) || _multi_key_enabled!=cfg.enabled) {
      // An explicit range/profile change supersedes recovery for the old
      // plan. Do not cancel merely because temporary RX permission changed.
      if (_multi_gen0!=UINT32_MAX && (_multi_gen0!=_profiles.generation[0]
          || _multi_gen1!=_profiles.generation[1] || _multi_key_first!=cfg.first
          || _multi_key_last!=cfg.last || _multi_key_profile!=cfg.profile
          || _multi_key_extra!=(_numSideDet!=0) || _multi_key_enabled!=cfg.enabled)) {
        const bool transient=_lab_handoff_retry.pending();
        _lab_handoff_retry.cancel();
        // This failure was recovered successfully and its retry is now
        // superseded by an explicit new plan. Release only that failure's
        // block; normal safe-mode, ownership, RX and user-off gates still
        // govern whether the new plan may start.
        if (transient && !_lab_user_auto_off && !_lab_uncertain && !_profile_repair_required
            && _lab_auto.enabled() && _lab_auto.reason()==mesh::w12pram::AutoPolicy::Reason::Failed)
          _lab_auto.setEnabled(true);
      }
      _multi_gen0=_profiles.generation[0]; _multi_gen1=_profiles.generation[1];
      _multi_key_first=cfg.first; _multi_key_last=cfg.last;
      _multi_key_profile=cfg.profile; _multi_key_flags=flags;
      _multi_key_extra=_numSideDet!=0;
      _multi_key_enabled=cfg.enabled;
      _multi_retry_at=0; _multi_failed=false;
    }
    if (_multi_retry_at && int32_t(millis()-_multi_retry_at)<0) return;
    _multi_retry_at=millis()+1000;

    // Single-profile side detectors own the modem. Release them before
    // switching to a dual-profile scanner or entering safe mode.
    const bool single=wanted && rx_allowed && !_profiles.enabled() && cfg.profile==0;
    if (_multi_sf_enabled && (!single || _multi_sf_lower!=cfg.first || _multi_sf_upper!=cfg.last)) {
      const auto result=trySetW12MultiSf(false,5,8);
      if (result!=mesh::RadioParamApplyResult::APPLIED) return;
    }
    if (!_profiles.enabled() || !wanted || !rx_allowed) {
      if (_lab_seq_requested) {
        if (!labScannerSetAutomatic(false) || !labSequentialConfigure(-1)) return;
        if (!mesh::lr2021::safeMode() && !_lab_user_auto_off) labScannerSetAutomatic(true);
      }
      if (single && !radio_owned && !_multi_sf_enabled && !_multi_failed && _params_valid && !_lab_uncertain) {
        const auto result=trySetW12MultiSf(true,cfg.first,cfg.last);
        if (result==mesh::RadioParamApplyResult::FAILED) _multi_failed=true;
      }
      return;
    }
    if (_lab_user_auto_off) {
      if (_lab_seq_requested && (!labScannerSetAutomatic(false) || !labSequentialConfigure(-1))) return;
      return;
    }
    // A scanner that never started cannot own a TX lease. Release the
    // sequential request before falling back, or prepareTransmitProfile()
    // would report BUSY forever despite normal host switching being active.
    if (_lab_seq_requested && _lab_auto.blocked()) {
      if (!labScannerSetAutomatic(false) || !labSequentialConfigure(-1)) return;
      _multi_failed=true;
      _lab_auto.setEnabled(true);
      _lab_auto.block(mesh::w12pram::AutoPolicy::Reason::Failed);
      return;
    }
    if (_multi_sf_enabled || _multi_failed || !rx_allowed || radio_owned) return;
    if (!_lab_seq_requested || _lab_seq_selected!=cfg.profile
        || _lab_seq_first!=cfg.first || _lab_seq_last!=cfg.last) {
      if (!labScannerSetAutomatic(false)) return;
      if (!labSequentialSetRange(cfg.first,cfg.last) || !labSequentialConfigure(cfg.profile)) {
        _multi_failed=true;
        // The normal two-profile scanner is the fallback.
        labSequentialConfigure(-1); labScannerSetAutomatic(true);
        return;
      }
      labScannerSetAutomatic(true);
    }
  }
#endif
  void labServiceAutomatic(bool rx_allowed, bool radio_owned) {
    if (_lab_uncertain) return; // never discard an ambiguous FIFO
    if (mesh::lr2021::safeMode()) {
      if (_lab_scan_active || _lab_session_ldo || _lab_resume_pending) labScannerStop();
      return;
    }
    _lab_auto.observe(_profiles.generation[0],_profiles.generation[1]);
    if (!_profiles.enabled()) {
      // An off second profile must not leave the radio in LDO.
      if (_lab_session_ldo && !labScannerStop()) return;
      _lab_resume_pending=false;
      _lab_auto.clearUnsupported();
      return;
    }
    // Four real host hops each way qualify the fallback path. Once PRAM
    // owns the radio, only the diagnostic clock needs to keep running.
    if (!_profiles.switchTestReady()) { _lab_auto.clearUnsupported(); return; }
    if (!labScannerProfilesSupported()) {
      if (_lab_session_ldo && !labScannerStop()) return;
      _lab_resume_pending=false;
      if (!_lab_auto.blocked()) _lab_auto.block(mesh::w12pram::AutoPolicy::Reason::Unsupported);
      return;
    }
    // Effective automatic preambles can change without a profile generation
    // change. Clear only this eligibility result; never clear a failed reset.
    _lab_auto.clearUnsupported();
    // A retained scanner lease must also resume when started manually. An
    // explicit stop already clears _lab_resume_pending.
    if ((!_lab_auto.enabled() && !_lab_resume_pending) || _lab_auto.blocked()) return;
    if (mesh::w12pram::mayResume(_lab_resume_pending,_lab_sleeping,rx_allowed,state==3,radio_owned,
            _profile_repair_required,(int32_t)(millis()-_lab_resume_at)>=0)) {
      const uint32_t recoveries=_lab_recoveries;
      if (!labScannerStart(_lab_pram_loaded)) {
        if (_lab_recoveries!=recoveries || _profile_repair_required) {
          _lab_resume_pending=false;
          _lab_auto.block(mesh::w12pram::AutoPolicy::Reason::Failed);
        } else _lab_resume_at=millis()+1000;
      }
    } else if (!_lab_resume_pending && _lab_auto.due(millis()) && !_lab_sleeping
               && rx_allowed && state!=3 && !radio_owned && !_profile_repair_required) {
      // First activation needs a hard reset and PRAM load. A pending packet,
      // BUSY or carrier only delays it; a failed hardware transaction latches
      // host scanning for this generation pair rather than resetting forever.
      const uint32_t recoveries=_lab_recoveries;
      if (!labScannerStart(false)) {
        if (_lab_recoveries!=recoveries || _profile_repair_required)
          _lab_auto.block(mesh::w12pram::AutoPolicy::Reason::Failed);
        else _lab_auto.busy(millis());
      }
    }
  }
  void labServiceUncertain() {
    if (!_lab_uncertain) return;
    // The stopped PRAM hook may have raced an RF IRQ. Give the radio a
    // bounded settling period, but do not leave an unattended node frozen.
    // This reset explicitly discards an ambiguous FIFO; it does not claim a
    // confirmed lost packet. Block scanner restart until configuration changes.
    const uint32_t elapsed=uint32_t(millis()-_lab_uncertain_at);
    if (elapsed<1000 || (isChipBusy() && elapsed<5000)) return;
    _lab_uncertain=false;
    ++_lab_ambiguous_recoveries; ++n_recv_errors;
    const bool eligible=_lab_handoff_retry_eligible && _lab_auto.enabled();
    _lab_handoff_retry_eligible=false;
    if (labRecover(RADIOLIB_ERR_UNKNOWN, mesh::w12pram::RecoveryOrigin::Handoff) && eligible) {
      _lab_handoff_retry.observe(_profiles.generation[0],_profiles.generation[1]);
      _lab_handoff_retry.schedule(millis());
    }
  }
  void labServiceHandoffRetry(bool rx_allowed, bool radio_owned) {
    _lab_handoff_retry.observe(_profiles.generation[0],_profiles.generation[1]);
    const uint32_t now=millis();
    if (rx_allowed && !radio_owned && state!=3 && !_lab_sleeping && !_lab_user_auto_off
        && !mesh::lr2021::safeMode() && !_profile_repair_required
        && _lab_auto.enabled() && _lab_auto.reason()==mesh::w12pram::AutoPolicy::Reason::Failed
        && _lab_handoff_retry.due(now) && !isChipBusy() && !hasPendingRadioInterrupt()
        && !isPacketPendingOrReceiving() && !hasPendingRadioInterrupt()
        && _lab_handoff_retry.take(now)) {
      _lab_auto.setEnabled(true);
#if defined(MESH_W12_MULTISF_EXPERIMENT) && MESH_W12_MULTISF_EXPERIMENT && \
    defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
      _multi_failed=false;
      // Reconfigure the requested multi-SF plan before the automatic
      // scanner service can start the ordinary two-profile plan.
      _multi_retry_at=0;
#endif
    }
  }
  bool labMayRestoreExclusive() const {
    // Ending another radio owner's lease must not bypass recovery backoff or
    // clear an unrelated scanner failure.
    return !_lab_auto.blocked() && !_lab_handoff_retry.pending();
  }
  bool secondaryOnlyReady() const override {
    return !_lab_scan_active && !_lab_uncertain && !_lab_session_ldo
        && RadioLibWrapper::secondaryOnlyReady();
  }
  void labStopForProfileTransition() {
    if (labScannerStop()) { _lab_transition_waiting=false; return; }
    if (_lab_uncertain) { _lab_transition_waiting=false; return; }
    // Ordinary BUSY, including pending RxDone, is not a failed handoff.
    // Let the dispatcher drain a still-current frame and retry the stop.
    // If a stale FIFO or stuck chip cannot drain, recover once after a bound.
    const uint32_t now=millis();
    if (!_lab_transition_waiting) { _lab_transition_waiting=true; _lab_transition_at=now; }
    else if (uint32_t(now-_lab_transition_at)>=5000) {
      _lab_transition_waiting=false; labMarkUncertain();
    }
  }
  bool labRxProfileCurrent() {
    if (_profiles.generation[0]!=_lab_snap[0].generation ||
        _profiles.generation[1]!=_lab_snap[1].generation || !_profiles.enabled()) {
      return false; // never claim or misattribute a stale FIFO
    }
    return true;
  }
  void loop() override {
    if (_lab_uncertain) { labServiceUncertain(); return; }
    if (_profiles.secondaryOnly()) {
      // Release the chip-owned scanner before host pinning. Keep its existing
      // restoration lease alive throughout the temporary exclusive session.
      if (labReleaseForExclusive() != mesh::RadioParamApplyResult::APPLIED) return;
      RadioLibWrapper::loop();
      return;
    }
    if (!_lab_scan_active) {
#if defined(MESH_W12_RXPS_EXPERIMENT) && MESH_W12_RXPS_EXPERIMENT
      if (_rx_ps_armed) {
        // Sample the pin without SPI so observation cannot wake/cancel RXPS.
        const bool busy=digitalRead(P_LORA_BUSY) == HIGH;
        if (busy) ++_lab_busy_high; else ++_lab_busy_low;
        if (_lab_busy_seen && busy!=_lab_busy_previous) ++_lab_busy_edges;
        _lab_busy_seen=true; _lab_busy_previous=busy;
      }
#endif
      RadioLibWrapper::loop();
      if (_profiles.primaryRecoveryPending()) return;
      bool rx_allowed=true;
      bool radio_owned=_cw_active || labExclusivePending();
#if MESH_ENABLE_TX_BEACONS
      radio_owned=radio_owned || isBeaconRadioOwned();
#endif
#if MESH_ENABLE_CARRIER_TOOLS
      radio_owned=radio_owned || _morse_owned;
#endif
#if MESH_ENABLE_MORSE_RX
      radio_owned=radio_owned || _morse_rx_owned;
#endif
#if MESH_ENABLE_RADIO_DIRECTION
      rx_allowed=mesh::radioDirection::radioReceiveAllowed();
#endif
      if (!radio_owned && _lab_exclusive_restore_auto && !_lab_user_auto_off
          && !mesh::lr2021::safeMode() && labMayRestoreExclusive()) {
        if (labScannerSetAutomatic(true)) _lab_exclusive_restore_auto=false;
      }
      labServiceHandoffRetry(rx_allowed,radio_owned);
#if defined(MESH_W12_MULTISF_EXPERIMENT) && MESH_W12_MULTISF_EXPERIMENT && \
    defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
      serviceMultiSf(rx_allowed, radio_owned);
#endif
      labServiceAutomatic(rx_allowed, radio_owned);
      return;
    }
    bool must_stop = mesh::lr2021::safeMode() || _profiles.generation[0]!=_lab_snap[0].generation
        || _profiles.generation[1]!=_lab_snap[1].generation || !_profiles.enabled();
#if defined(MESH_W12_MULTISF_EXPERIMENT) && MESH_W12_MULTISF_EXPERIMENT && \
    defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
    const auto& multisf=mesh::lr2021::multiSfSettings();
    const bool seq_wanted=mesh::lr2021::multiSfSettingsValid() && multisf.enabled && !_multi_failed;
    must_stop = must_stop || (seq_wanted != _lab_seq_requested)
        || (_lab_seq_requested && (multisf.profile!=_lab_seq_selected
            || multisf.first!=_lab_seq_first || multisf.last!=_lab_seq_last));
#endif
#if MESH_ENABLE_RADIO_DIRECTION
    must_stop = must_stop || !mesh::radioDirection::radioReceiveAllowed();
#endif
    if (must_stop) {
      // A stale or disabled profile cannot be used to attribute a packet.
      // Stop only through the guarded handoff; a pending IRQ is retained for
      // bounded, counted recovery rather than silently reset here.
      labStopForProfileTransition();
      return;
    }
    _lab_transition_waiting=false;
    const uint32_t now=millis();
    if ((uint32_t)(now-_lab_last_poll)<1000 || isChipBusy()) return;
    _lab_last_poll=now;
    _profiles.updateRecommendation(now);
    mesh::w12pram::Status s={}; int16_t rc=labScannerCommand(2,nullptr,0,s);
    if (rc!=RADIOLIB_ERR_NONE || !s.hooked) { labMarkUncertain(); return; }
    _lab_status=s;
    // Op2 is a read-only snapshot. A separate guarded op7 can repair a lost
    // header timer, without resetting a live timer or consuming pending RX.
    if (mesh::w12pram::mayRepairHeaderTimer(s, hasPendingRadioInterrupt(),
            digitalRead(P_LORA_DIO_1) == HIGH, isChipBusy())) {
      mesh::w12pram::Status repaired={};
      const int16_t repair_rc=labScannerCommand(7,nullptr,0,repaired);
      // A failed or ambiguous repair leaves the original snapshot intact;
      // the normal, IRQ-guarded watchdog remains the bounded fallback.
      if (repair_rc==RADIOLIB_ERR_NONE && repaired.hooked) {
        if (repaired.timer_repaired && repaired.state==3 && repaired.timeout_known && repaired.timeout_armed)
          _lab_progress_at=now; // bounded: at most two real repairs per CAD visit
        s=_lab_status=repaired;
      }
    }
    if (s.state==4 && (s.irq & (1u<<18))) _loop_event_pending=true; // recover missed ISR
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
    // SF10/62.5, CR8, 255-byte payload and 255-symbol preamble takes ~12.8s.
    // Allow the longest supported slot to complete before stall recovery.
    const uint32_t stall_ms=_lab_seq_requested ? 30000U : 10000U;
#else
    const uint32_t stall_ms=10000U;
#endif
    if (s.cads != _lab_prev_cads) { _lab_prev_cads=s.cads; _lab_progress_at=now; }
    else if ((uint32_t)(now-_lab_progress_at)>stall_ms) {
      // RxDone can arrive as the watchdog expires. Keep its FIFO for
      // recvRaw(), and recheck the interrupt immediately before any reset.
      const bool pin_high = digitalRead(P_LORA_DIO_1) == HIGH;
      if (mesh::w12pram::mayRecoverStalledScan(s, hasPendingRadioInterrupt(), pin_high)
          && !hasPendingRadioInterrupt() && digitalRead(P_LORA_DIO_1) != HIGH) {
        labMarkUncertain(); // bounded recovery accounts for a late IRQ race
      }
    }
  }
  int recvRaw(uint8_t* bytes,int sz) override {
    if (_lab_uncertain) return 0;
    if (!_lab_scan_active) return RadioLibWrapper::recvRaw(bytes,sz);
    // Check attribution before claiming the IRQ; stale FIFO is ambiguous.
    if (!labRxProfileCurrent()) return 0;
    if (!claimRadioInterrupt()) return 0;
    auto* r=static_cast<CustomLR2021*>(_radio);
    mesh::w12pram::Status s={}; int16_t rc=labScannerCommand(2,nullptr,0,s);
    if (rc!=RADIOLIB_ERR_NONE) { labMarkUncertain(); return 0; }
    uint8_t slot_count=2;
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
    if (_lab_seq_requested) slot_count=_lab_seq_plan.count;
#endif
    const auto event=mesh::w12pram::classify(s,slot_count);
    if (event==mesh::w12pram::RxEvent::Ignore) return 0; // late ISR after resume
    if (event!=mesh::w12pram::RxEvent::Deliver) { labMarkUncertain(); return 0; }
    _lab_status=s; uint8_t ch=s.last_hit;
    const mesh::w12pram::Profile* actual=nullptr;
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
    if (_lab_seq_requested) {
      if (!mesh::w12pram::sequentialHit(_lab_seq_plan,s.last_hit,_profiles.generation[0],
                                       _profiles.generation[1],_lab_seq_hit)) {
        labMarkUncertain(); return 0;
      }
      ch=_lab_seq_hit.logical_profile; actual=&_lab_seq_hit.physical;
    }
#endif
    if (!actual) actual=&_lab_snap[ch];
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
    // Packet status belongs to this parked FIFO; capture before read/resume.
    uint8_t received_cr=0; bool received_crc=false, received_params_valid=false;
    if (_lab_seq_requested) {
      uint8_t raw_cr=0;
      if (r->getLoRaPacketStatus(&raw_cr,&received_crc)==RADIOLIB_ERR_NONE
          && raw_cr<=4) {
        received_cr=raw_cr+4; received_params_valid=true;
      }
    }
#endif
    const int len=r->getPacketLength(); int delivered=0;
    if (len>0 && len<=sz) {
      _last_snr=r->getSNR(); _last_rssi=r->getRSSI();
      rc=r->readData(bytes,len); // validates FIFO size, header and CRC
      if (rc==RADIOLIB_ERR_NONE) {
        delivered=len; // publish attribution only after resume succeeds
      } else { ++_lab_bad; ++n_recv_errors; }
    } else { ++_lab_bad; ++n_recv_errors; (void)r->clearRxFifo(); }
    rc=labScannerCommand(3,nullptr,0,_lab_status); // parked until data has been consumed
    if (rc!=RADIOLIB_ERR_NONE || !_lab_status.hooked || _profiles.generation[0]!=_lab_snap[0].generation || _profiles.generation[1]!=_lab_snap[1].generation || !_profiles.enabled()) {
      // A validated frame cannot yet be delivered across the reset without
      // losing its immutable profile attribution. Count it explicitly.
      if (delivered) { ++_lab_resume_dropped; ++_lab_bad; ++n_recv_errors; }
      labRecover(rc ? rc : RADIOLIB_ERR_UNKNOWN, mesh::w12pram::RecoveryOrigin::RxResume);
      return 0; // restore changes the live profile; never mislabel this frame
    }
    _lab_prev_cads=_lab_status.cads; _lab_progress_at=millis();
    if (delivered) {
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
      if (_lab_seq_requested) {
        _lab_last_profile=ch; _lab_last=*actual; _lab_last_logical_mhz=_lab_logical_mhz[ch];
        _lab_seq_rx_cr=received_cr; _lab_seq_rx_crc=received_crc;
        _lab_seq_rx_valid=received_params_valid;
      } else
#endif
      { _lab_last_profile=ch; _lab_last=_lab_snap[ch]; _lab_last_logical_mhz=_lab_logical_mhz[ch]; }
      _active_profile=ch; _profile_generation=actual->generation; // Dispatcher tags Packet::radio_profile
      ++_lab_good; ++_lab_good_profile[ch]; ++n_recv; last_recv_millis=millis();
    }
    return delivered;
  }
private:
