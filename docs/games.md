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

<link rel="stylesheet" href="../_stylesheets/browser_games.css?v=8">
<div id="browser-games">
  <section id="games-connection" aria-label="Companion connection">
    <p role="status">Loading Companion controls...</p>
  </section>
  <details class="game-manual-panel">
    <summary>Play by copying messages</summary>
    <section id="games-manual" aria-label="Play by copying messages"></section>
  </details>
  <span id="holdem"></span>
  <span id="holdem-room"></span>
  <span id="kings-corner"></span>
  <span id="kings-corner-room"></span>
  <div id="games-local">
    <p role="status">Loading games...</p>
  </div>
  <noscript>Enable JavaScript to play.</noscript>
</div>
<script type="module" src="../_javascript/browser_games/index.mjs?v=10"></script>

The two-player browser games use standard Companion direct messages. Connect
by USB or Bluetooth, add each other as contacts, and choose **Play over
LoRa**. Compatible Wi-Fi Companions can also connect through their browser
socket. The Games page uses the radio's message inbox while the LoRa games
panel is open. **Saved chat** displays and exports any regular messages read
into this browser during play.

Choose **Play by copying messages** from a game to send its invitation and
turn codes through your MeshCore app or another messaging service. Both players
open the same game, then copy and paste each code. Keep the page open during
the match.

[Kings Corner](#kings-corner) and [Texas Hold'em](#holdem) support two to four
players sharing a screen or two players over LoRa with stock Companions. The
two browsers use a shared shuffle for casual play.

To have a server deal private hands, choose **Use a Room Server as dealer**
for either card game. Add the room to your Companion's contacts. Disconnect
any direct LoRa game session, then connect over USB or Bluetooth in the card
game and sign in with the room's writer password. The room administrator runs
`set room.games on` on an ESP32 Room Server with support for the selected game.
[Room setup](room_services.md#host-games-on-a-room-server)

For Scorched Earth-style artillery on WadaMesh TAK hardware, use **Apps > Games > Artillery** on compatible firmware. [WadaMesh TAK games guide](https://github.com/mikecarper/wadamesh/blob/codex/tak-bike-and-games/BIKE_AND_GAMES.md#games)
