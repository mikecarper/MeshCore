"""Exercise the filter editor's actual input handlers in Chromium."""
from pathlib import Path
import tempfile
import unittest

from test_webconfig_ui_runtime import BROWSER, run_browser

DOCS = Path(__file__).resolve().parents[1] / "docs"


@unittest.skipUnless(BROWSER, "Chrome unavailable")
class FilterEditorTest(unittest.TestCase):
    def test_edit_and_simulate_presets(self):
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
    const packet = name => document.querySelector('[data-packet="' + name + '"]');
    check(field("channel").value === "public" && field("stop").value === "phase"
      && JSON.parse(role("export-json").value).rules.length === 3, "load channel text preset from link");
    role("clear-policy").click();
    document.querySelector('[data-example="channel_text"]').click();
    packet("channel").value = "#hamradio";
    for (const type of ["grp_txt", "grp_data"]) {
      packet("type").value = type;
      packet("type").dispatchEvent(new Event("change"));
      role("simulate").click();
      const verdict = role("simulation-result").querySelector("h3").textContent;
      check(verdict.includes(type === "grp_txt" ? "eligible" : "DROP"), "simulate #hamradio " + type);
    }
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
    document.querySelector('[data-example="meshmapper"]').click();
    check(!field("appid").disabled && field("appid").value === "0x01D0", "MeshMapper preset");
    change("channel", "hash:1A");
    check(save.disabled, "reject hash-only app ID rule");
    change("channel", "meshmapper");
    change("appid", "464");
    check(!save.disabled && role("live-command").textContent.includes("appid=0x01D0"), "decimal app ID");
    save.click();
    role("reset-packet").click();
    packet("channel").value = "meshmapper";
    packet("appid").value = "0x01D0";
    role("simulate").click();
    check(role("simulation-result").querySelector("h3").textContent.endsWith("DROP"), "simulate MeshMapper");
    role("raw-packet-input").value = "19001A9654BA6DF1C5B44D67AB57A6ECC0A7AD9F95D5FCCBF8FB9F4163DBC58EE1DFC87E5E";
    role("decode-packet").click();
    check(!packet("appid").value && packet("channel").value === "hash:1A", "clear ID for encrypted packets");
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
                                  "--user-data-dir=" + folder + "/profile", "--dump-dom",
                                  path.as_uri() + "?example=channel_text"])
            self.assertEqual(result.returncode, 0, result.stderr[-500:])
            self.assertIn(b"<body>PASS</body>", result.stdout[-500:])


if __name__ == "__main__":
    unittest.main()
