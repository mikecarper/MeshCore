<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/rak3401_cpu_usage_usb_disabled_2026-12-04/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# RAK3401 repeater CPU usage with USB data disabled

On December 4, 2026, the Mercerwood Mesh Pi RAK3401 used about **5% CPU**
with Dev-PS18 or stock 1.19.0 and **1.1% to 1.4% CPU** with Keymind Cascade
1.19.0.1. USB power stayed connected throughout the tests.

| Repeater firmware | Source | Idle polling cap | Estimated CPU usage |
| --- | --- | ---: | ---: |
| IoTThinks Dev-PS18 | `918113c33` | | 5.03% |
| Stock MeshCore 1.19.0 | `a292187` | | 4.89% |
| Keymind Cascade 1.19.0.1 Full | `fc907108d` | 64 ms | 1.40% |
| Keymind Cascade 1.19.0.1 Full | `fc907108d` | 4096 ms | 1.14% |

Increasing the Keymind polling cap from 64 ms to 4096 ms lowered estimated
CPU usage by 0.26 percentage points in these captures.

## Test conditions

- USA preset at 910.525 MHz, 62.5 kHz bandwidth, SF7, and coding rate 4/5.
- CPU power saving on, continuous LoRa receive, packet forwarding off, and
  scheduled advertisements off.
- Verified full erase without backup before each run, with OTAFIX 2.4.13
  installed for all four runs.
- USB data disabled before a 90-second settling period and throughout each
  five-minute capture. All four captures passed integrity checks.

CPU usage is 100% minus the time-weighted share of SWD samples that showed
the processor asleep. For example, 95% asleep corresponds to 5% estimated
CPU usage.

After testing, USB data was restored and the RAK3401 was retuned to
906.525 MHz on stock MeshCore 1.19.0.
