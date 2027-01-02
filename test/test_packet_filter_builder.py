"""Check the packet filter web builder's remote-edit round trip."""
from pathlib import Path
import re
import unittest

from test_webconfig_ui_runtime import BROWSER, run_browser_page


@unittest.skipUnless(BROWSER, "Chrome unavailable")
class PacketFilterBuilderTests(unittest.TestCase):
    def test_remote_changes_and_three_byte_source(self):
        path = Path(__file__).resolve().parents[1] / 'docs/packet_filter_builder.html'
        page = re.sub(r'<link [^>]+>', '', path.read_text())
        checks = r"""
<script>
try {
  const check = (ok, message) => { if (!ok) throw new Error(message); };
  const loaded = importCommands([
    'filter 1 add drop advtype eq chat',
    'filter 1 enable 0',
    'filter 1 edit 0 drop advtype eq sensor and source 0xABCDEF',
    'filter 1 mode drop',
    'filter confirm'
  ].join('\n'));
  check(!loaded.errs.length, loaded.errs.join(' '));
  check(loaded.s.profiles[1].rules[0].enabled, 'lost enabled state');
  check(importCommands('filter clear 2').errs.length === 1, 'ambiguous clear accepted');
  state = loaded.s;
  render();
  const lines = $('plain').value;
  check(lines.includes('filter 1 add drop advtype eq sensor and source 0xABCDEF'), lines);
  check(lines.includes('filter 1 enable 0') && !lines.includes('add allow repeater'), lines);
  check(!lines.includes('filter confirm'), 'confirmation must be separate from Copy all');
  check($('term').textContent.includes('filter confirm'), 'missing remote confirmation');
  $('auto-mgmt').click();
  check($('plain').value.includes('filter 1 enable 1'), 'automatic rule did not shift IDs');
  document.body.textContent = 'PASS';
} catch (e) { document.body.textContent = 'FAIL ' + String(e); }
</script>"""
        result = run_browser_page(page + checks)
        self.assertEqual(result.returncode, 0, result.stderr[-500:])
        self.assertIn(b'<body>PASS</body>', result.stdout[-750:])


if __name__ == '__main__':
    unittest.main()
