"""Exercise the filter editor's actual input handlers in Chromium."""
from pathlib import Path
import tempfile
import unittest

from test_webconfig_ui_runtime import BROWSER, run_browser

DOCS = Path(__file__).resolve().parents[1] / "docs"


@unittest.skipUnless(BROWSER, "Chrome unavailable")
class FilterEditorTest(unittest.TestCase):
    def test_edit_sender_rule(self):
        page = (DOCS / "filter_tool.md").read_text(encoding="utf-8")
        form = page[page.index('<div class="filter-tool" data-filter-tool>'):page.index("## Readable policy defaults")]
        script = (DOCS / "_javascript/filter_tool.js").read_text(encoding="utf-8")
        checks = """
window.addEventListener("load", () => {
  const field = name => document.querySelector('[data-field="' + name + '"]');
  const role = name => document.querySelector('[data-role="' + name + '"]');
  function change(name, value) {
    field(name).value = value;
    for (const type of ["input", "change"]) field(name).dispatchEvent(new Event(type));
  }
  function check(ok, step) {
    if (!ok) throw Error(step + " - " + role("live-explanation").textContent);
  }
  try {
    document.querySelector('[data-example="moderation"]').click();
    const save = role("save-rule");
    change("verdict", "drop");
    check(field("phase").value === "content" && !save.disabled, "drop by sender");
    change("rate", "7");
    check(field("phase").value === "content" && !save.disabled, "change sender rate");
    change("rate", "");
    check(field("burst").disabled && !save.disabled, "remove token limit");
    save.click();
    const rules = JSON.parse(role("export-json").value).rules;
    check(rules.length === 1 && rules[0].sender === "Noisy User" && rules[0].verdict === "drop"
      && rules[0].rate === null && rules[0].burst === null, "update in place");
    document.querySelector('[data-example="sender_drop"]').click();
    change("sender", "Another User");
    check(!save.disabled && role("live-command").textContent.endsWith('sender="Another User" do drop'),
      "customize sender drop example");
    save.click();
    const updated = JSON.parse(role("export-json").value).rules;
    const drops = (sender, channel) => MeshCoreFilterTool.simulatePolicy(updated,
      {type: "grp_txt", sender, channel, hops: 0}).decision.drop;
    check(drops("another user", "public") && !drops("Someone Else", "public")
      && !drops("Another User", "#local"), "drop only the selected name and channel");
    document.querySelector('[data-example="moderation"]').click();
    change("phase", "forward");
    check(save.disabled, "reject an incompatible manual phase");
    document.querySelector('[data-example="advert_drop"]').click();
    check(!save.disabled && !field("advert-name").disabled && field("advert-name").value === "^MDJ.$", "advert preset");
    change("pubkey", "8f0");
    check(save.disabled, "reject partial hex byte");
    change("pubkey", "8f0e");
    check(!save.disabled && role("live-command").textContent.includes("pubkey=8F0E"), "add advert key");
    change("advert-name", "^MDJ.*");
    save.click();
    const adverts = JSON.parse(role("export-json").value).rules;
    check(adverts.length === 1 && adverts[0].advertName === "^MDJ.*" && adverts[0].pubkey === "8F0E", "save advert selectors");
    const simulateAdvert = prefix => {
      role("raw-packet-input").value = "1100" + prefix + "00".repeat(98) + "814D444A3132";
      role("decode-packet").click();
      check(role("packet-decode-result").textContent.includes("MDJ12"), "decode advert name");
      role("simulate").click();
      check(!role("simulation-result").hidden, "simulate decoded advert");
      return role("simulation-result").querySelector("h3").textContent;
    };
    check(simulateAdvert("8F0E").endsWith("DROP") && simulateAdvert("8F0F").includes("eligible"),
      "match the displayed name and public key together");
    document.body.textContent = "PASS";
  } catch (error) {
    document.body.textContent = String(error);
  }
});
"""
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
            path = Path(folder) / "filter.html"
            path.write_text(f'<!doctype html><meta charset="utf-8"><body>{form}'
                            f'<script>{script}</script><script>{checks}</script>', encoding="utf-8")
            result = run_browser([BROWSER, "--headless=new", "--disable-gpu", "--no-first-run",
                                  "--user-data-dir=" + folder + "/profile", "--dump-dom", path.as_uri()])
            self.assertEqual(result.returncode, 0, result.stderr[-500:])
            self.assertIn(b"<body>PASS</body>", result.stdout[-500:])


if __name__ == "__main__":
    unittest.main()
