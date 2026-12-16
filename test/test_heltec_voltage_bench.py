import importlib.util
from pathlib import Path
import unittest


SPEC = importlib.util.spec_from_file_location(
    "heltec_voltage", Path(__file__).resolve().parents[1] / "tools/hil/heltec_voltage.py")
bench = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(bench)


class HeltecVoltageTests(unittest.TestCase):
    def test_probe_and_reply_gaps(self):
        parts = "VB2 RX 00001234 4 V3 11ac0123 1 5627 3 2759 3 2602 0 -39 47 -22 50 22 355".split()
        row = bench.parse(parts, 0x1234, 4, "V3", 22)
        self.assertEqual((row["previous_seq"], row["previous_tx_mv"]), (3, 2602))
        missed = {"status": "no_reply"}
        result = bench.summary([dict(row, seq=1, received=1, previous_tx_mv=0),
                                missed, missed, row, missed])
        self.assertEqual(result["known_probe_loss"], 1)
        self.assertEqual(result["known_reply_loss"], 1)
        self.assertEqual(result["unclassified_tail"], 1)
        self.assertEqual(result["median_previous_tx_mv"], 2602)
        self.assertNotIn("known_reply_loss", bench.summary([row, dict(row, boot="2")]))
        for bad in ((0x1235, 4, "V3", 22), (0x1234, 5, "V3", 22),
                    (0x1234, 4, "V4.2", 22), (0x1234, 4, "V3", 0)):
            with self.assertRaises(RuntimeError):
                bench.parse(parts, *bad)

    def test_reference_error_is_not_rf_loss(self):
        self.assertEqual(bench.parse(["VB2", "TIMEOUT"], 3, 1, "V3", -9)["status"], "no_reply")
        with self.assertRaises(RuntimeError):
            bench.parse(["VB2", "TX_FAIL"], 3, 1, "V3", -9)
