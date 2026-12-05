<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/games/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Games

[Open the standalone Games app](games/app/index.html) to save all games for offline play and
add a shortcut to your phone's Home Screen. Open the pinned app once while
online and wait for **Ready for offline play**.

For Bluetooth on iPhone or iPad, install Bluefy and open the Games app in it.
[Get Bluefy from the App Store](https://apps.apple.com/us/app/bluefy-web-ble-browser/id1492822055)
Save the page as a bookmark in Bluefy for quick access. Safari's Home Screen
app provides offline games.

<link rel="stylesheet" href="../_stylesheets/browser_games.css?v=9">
<div id="browser-games">
  <section id="games-connection" aria-label="Companion connection">
    <p role="status">Loading Companion controls...</p>
  </section>
  <span id="holdem"></span>
  <span id="holdem-room"></span>
  <span id="kings-corner"></span>
  <span id="kings-corner-room"></span>
  <div id="games-local">
    <p role="status">Loading games...</p>
  </div>
  <noscript>Enable JavaScript to play.</noscript>
</div>
<script type="module" src="../_javascript/browser_games/index.mjs?v=12"></script>

Choose a game. With no Companion connected, it opens in **Copy and paste
messages** mode. To play Kings Corner with four phones using your Companion
chat, choose **Players > 4 players**, then **Create invitation**. You are
Player 1. Send the invitation labeled **Player 2** to that person and tap
**Sent**. Repeat for Players 3 and 4. Each person pastes their own code under
**Join with an invitation code** in the game list, or **Join game** in Kings
Corner. The invitation assigns their seat.

After each move that produces a turn code, send it to your shared chat (or to
each other player) and tap **Sent**. Everyone else pastes it and taps **Apply
turn**, even when someone else plays next. Apply the numbered codes in order.
Keep the tab open. **All games** lets you browse and resume your match.

The same **Players** selector is available for Texas Hold'em, Artillery, Hex
Territory, Expedition, Word Grid, Hangman, Trivia, and Dice. For a two-player
match, send the single invitation and exchange turn codes directly.

With a Companion connected, the same game opens in **Companion over LoRa**
mode. Both players add each other as contacts, open the game, and one sends
an invitation. The browser can connect over USB, Bluetooth, or a compatible
Companion's Wi-Fi socket. **Saved chat** displays and exports regular messages
read from the radio while playing.

Use **Play mode** to switch to **Play on this screen** for solo or shared-screen
play. Switching away from a match asks before ending it.

[Kings Corner](#kings-corner) and [Texas Hold'em](#holdem) support two to four
players by copying messages or sharing one screen. Direct **Companion over
LoRa** matches support two players. The browsers use a shared shuffle for casual play.

To have a server deal private hands, choose **Room Server dealer** under **Play mode**
for either card game. Add the room to your Companion's contacts. Connect
over USB or Bluetooth in the card game and sign in with the room's writer password. The room administrator runs
`set room.games on` on an ESP32 Room Server with support for the selected game.
[Room setup](room_services.md#host-games-on-a-room-server)

For Scorched Earth-style artillery on WadaMesh TAK hardware, use **Apps > Games > Artillery** on compatible firmware. [WadaMesh TAK games guide](https://github.com/mikecarper/wadamesh/blob/codex/tak-bike-and-games/BIKE_AND_GAMES.md#games)
