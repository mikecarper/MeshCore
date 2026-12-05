<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/games/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Games

<link rel="stylesheet" href="../_stylesheets/browser_games.css?v=6">
<div id="browser-games">
  <section id="games-connection" aria-label="Companion connection">
    <p role="status">Loading Companion controls...</p>
  </section>
  <span id="holdem"></span>
  <div id="games-local">
    <p role="status">Loading games...</p>
  </div>
  <noscript>Enable JavaScript to play.</noscript>
</div>
<script type="module" src="../_javascript/browser_games/index.mjs?v=6"></script>

The two-player browser games use standard Companion direct messages. Connect
by USB or Bluetooth, add each other as contacts, and choose **Play over
LoRa**. Compatible Wi-Fi Companions can also connect through their browser
socket. The Games page uses the radio's message inbox while the LoRa games
panel is open. **Saved chat** displays and exports any regular messages read
into this browser during play.

For Texas Hold’em, add the room to your Companion’s contacts, then connect
by USB or Bluetooth. Use the room’s writer password and
create or open a table. On iPhone and iPad, open the page in Bluefy for
Bluetooth. The room administrator enables hosting with `set room.games on`
on an ESP32 running firmware with Texas Hold’em support. [Room setup](room_services.md#host-games-on-a-room-server)

For Scorched Earth-style artillery on WadaMesh TAK hardware, use **Apps > Games > Artillery** on compatible firmware. [WadaMesh TAK games guide](https://github.com/mikecarper/wadamesh/blob/codex/tak-bike-and-games/BIKE_AND_GAMES.md#games)
