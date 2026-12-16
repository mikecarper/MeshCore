"""Collect paired Heltec voltage trials on the USB reference. No flash or settings writes."""
import argparse
import json
import secrets
import statistics
import time
from pathlib import Path


def exchange(port, cmd, timeout=3.0):
    port.write((cmd + "\n").encode())
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        line = port.readline().decode("ascii", "replace").strip()
        if line.startswith("VB2 "):
            return line.split()
    raise RuntimeError("Reference serial timeout, not counted as an RF loss")


def parse(parts, run, seq, board, drive):
    if parts == ["VB2", "TIMEOUT"]:
        return {"seq": seq, "status": "no_reply"}
    if (len(parts) != 19 or parts[:2] != ["VB2", "RX"] or int(parts[2], 16) != run
            or int(parts[3]) != seq or parts[4] != board or int(parts[17]) != drive):
        raise RuntimeError("Reference or target mismatch: " + str(parts))
    keys = ("reason", "uptime_ms", "received", "idle_mv", "previous_seq", "previous_tx_mv",
            "tx_errors", "node_rssi", "node_snr4", "ref_rssi", "ref_snr4", "drive", "rtt_ms")
    return dict(zip(keys, map(int, parts[6:])), seq=seq, status="ok", boot=parts[5])


def summary(rows):
    good = [row for row in rows if row["status"] == "ok"]
    result = {"sent": len(rows), "replies": len(good), "missing": len(rows) - len(good)}
    if not good:
        return result
    boots = {row["boot"] for row in good}
    result["observed_boots"] = len(boots)
    if len(boots) == 1:
        last = good[-1]
        result.update(known_probe_loss=last["seq"] - last["received"],
                      known_reply_loss=last["received"] - len(good),
                      unclassified_tail=len(rows) - last["seq"],
                      node_tx_errors=last["tx_errors"])
    for key in ("idle_mv", "previous_tx_mv", "node_rssi", "ref_rssi", "node_snr4", "ref_snr4"):
        values = [r[key] for r in good if not key.endswith("_mv") or r[key] > 0]
        if values:
            result["median_" + key] = statistics.median(values)
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("port")
    ap.add_argument("--reference", required=True, help="USB radio ID from INFO, in hex")
    ap.add_argument("--peer", required=True, help="supply-powered radio ID from INFO, in hex")
    ap.add_argument("--board", required=True, choices=("V3", "V4.2", "V4.3"))
    ap.add_argument("--supply-mv", required=True, type=int, help="regulated supply setting, never ADC")
    ap.add_argument("--peer-usb", type=Path, required=True, help="target by-id link that must be absent")
    ap.add_argument("--count", type=int, default=10)
    ap.add_argument("--drive", type=int, default=-9, help="DUT SX1262 setting, not measured output")
    ap.add_argument("--wake", action="store_true", help="ask for a timed sleep before the last probe")
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--execute", action="store_true", help="transmit on the isolated 909.5 MHz bench")
    args = ap.parse_args()
    peer, ref = int(args.peer, 16), int(args.reference, 16)
    if (not 0 < peer <= 0xffffffff or not 0 < ref <= 0xffffffff or ref == peer
            or not 2950 <= args.supply_mv <= 4200 or not 2 <= args.count <= 500
            or not -9 <= args.drive <= 22):
        ap.error("invalid node pair, input voltage, count or drive")
    if not args.execute:
        print("Plan only", vars(args))
        return
    import serial
    run = secrets.randbelow(0xffffffff) + 1
    rows = []
    with args.out.open("x", encoding="utf-8") as log, serial.Serial(
            args.port, 115200, timeout=0.25, exclusive=True) as port:
        time.sleep(1.5)
        port.reset_input_buffer()
        info = exchange(port, "INFO")
        if (len(info) != 8 or info[-1] != "909.500" or info[4] != "1"
                or int(info[2], 16) != ref or info[1] == args.board):
            raise RuntimeError("Wrong or unready reference, no TX: " + str(info))
        print(json.dumps(dict(vars(args), run=run, info=info), default=str), file=log, flush=True)
        for seq in range(1, args.count + 1):
            if args.peer_usb.exists():
                raise RuntimeError("Target USB is connected, stopped before TX")
            nap = int(args.wake and seq == args.count - 1)
            cmd = f"PROBE {peer:x} {run:x} {seq} {args.drive} {nap}"
            row = parse(exchange(port, cmd), run, seq, args.board, args.drive)
            row.update(utc=time.time(), requested_sleep=nap)
            print(json.dumps(row), file=log, flush=True)
            rows.append(row)
            if seq < args.count:
                time.sleep(7.0 if nap else 1.85)
    result = summary(rows)
    if args.wake:
        a, b = rows[-2:]
        result["wake_confirmed"] = bool(a.get("boot") and b.get("reason") == 8
                                        and b["boot"] != a["boot"])
    print(json.dumps(result))
    if result["missing"] or result.get("wake_confirmed") is False or result.get("observed_boots", 0) > 1 + args.wake:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
