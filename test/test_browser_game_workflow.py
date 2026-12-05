"""Browser regression checks for the shared Games catalog and match screen."""

import functools
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import os
from pathlib import Path
import threading
import unittest

try:
    from playwright.sync_api import expect, sync_playwright
except ImportError:
    sync_playwright = None


class QuietHandler(SimpleHTTPRequestHandler):
    def log_message(self, format, *args):
        pass


@unittest.skipUnless(sync_playwright, "Install Playwright to run the game workflow checks")
class GameWorkflowTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        docs = Path(__file__).resolve().parents[1] / "docs"
        server = ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(QuietHandler, directory=docs))
        threading.Thread(target=server.serve_forever, daemon=True).start()
        cls.addClassCleanup(server.server_close)
        cls.addClassCleanup(server.shutdown)
        cls.url = f"http://127.0.0.1:{server.server_port}/games/app/"
        playwright = sync_playwright().start()
        cls.addClassCleanup(playwright.stop)
        cls.browser = playwright.chromium.launch(executable_path=os.environ.get("MESHCORE_PREVIEW_EXECUTABLE"))
        cls.addClassCleanup(cls.browser.close)

    def page(self, slug=""):
        page = self.browser.new_page(viewport={"width": 390, "height": 844})
        self.addCleanup(page.close)
        page.goto(self.url + slug)
        return page

    def test_all_tiles_default_to_one_message_game(self):
        page = self.page()
        tiles = page.locator("[data-game-id]")
        expect(tiles).to_have_count(15)
        game_ids = tiles.evaluate_all("(tiles) => tiles.map(tile => tile.dataset.gameId)")
        for game_id in game_ids:
            with self.subTest(game=game_id):
                page.locator(f'[data-game-id="{game_id}"]').click()
                expect(page.get_by_label("Play mode")).to_have_value("manual")
                expect(page.get_by_role("button", name="Create invitation")).to_have_count(1)
                expect(page.locator(".game-play")).to_have_count(0)
                page.get_by_role("button", name="Create invitation").click()
                expect(page.get_by_label("Code to send")).to_be_visible()
                page.once("dialog", lambda dialog: dialog.accept())
                page.get_by_role("button", name="End game").click()
                page.get_by_role("button", name="All games").click()

    def test_kings_corner_resumes_same_invitation_and_protects_switches(self):
        host = self.page("#kings-corner")
        host.get_by_role("button", name="Create invitation").click()
        code = host.get_by_label("Code to send").input_value()
        host.get_by_role("button", name="All games").click()
        host.once("dialog", lambda dialog: dialog.dismiss())
        host.locator('[data-game-id="chess"]').click()
        host.get_by_role("button", name="Resume Kings Corner").click()
        host.once("dialog", lambda dialog: dialog.dismiss())
        host.get_by_label("Play mode").select_option("local")
        expect(host.get_by_label("Play mode")).to_have_value("manual")
        expect(host.get_by_label("Code to send")).to_have_value(code)
        guest = self.page()
        guest.get_by_text("Join with an invitation code", exact=True).click()
        guest.get_by_label("Invitation code").fill(code)
        guest.get_by_role("button", name="Open invitation").click()
        expect(guest.get_by_role("heading", name="Kings Corner")).to_be_visible()
        expect(guest.get_by_text("You are player 2.")).to_be_visible()
        expect(guest.locator(".kings-board")).to_have_count(1)
        host.once("dialog", lambda dialog: dialog.accept())
        host.get_by_label("Play mode").select_option("local")
        expect(host.get_by_role("button", name="2 players")).to_be_visible()
        host.get_by_role("button", name="All games").click()
        host.get_by_role("button", name="Resume Kings Corner").click()
        expect(host.get_by_label("Play mode")).to_have_value("local")
        expect(host.get_by_label("Code to send")).to_have_count(0)


if __name__ == "__main__":
    unittest.main()
