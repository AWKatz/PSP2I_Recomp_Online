<h1 align="center"> Phantasy Star Portable 2 Infinity Recomp</h1>

<p align="center">
   <img src="asset/Logo.png" alt="Icon">

<img width="1072" height="684" alt="Screenshot 2026-11-28 at 6 35 52 PM" src="https://github.com/user-attachments/assets/b2e15d2d-170f-43a0-8d7d-833036a8fc9b" />
<img width="1072" height="684" alt="Screenshot 2026-11-28 at 6 32 44 PM" src="https://github.com/user-attachments/assets/e397def9-ad5c-4e67-842d-f2298ef6d7ad" />


</p>

**This fork (PSP2I_Recomp_Online)** brings back the game's online play as it was on the original PSN and SEGA servers: 12 player Internet Multi Mode, and 4 player Multi Mode parties. To manage the dedicated server a simple web admin page runs locally for you as well give you access to change item drop rates, spawn items for players, and other common tasks. As a long time fan of PSO and PSU, this game really grew on me as a lover of PS Zero and prompted me to go through the effort of forking this recomp effort.

The game always builds with online play, Story Mode and the dedicated server by default.

Online features:

- **Party finder**: pick a party being hosted on the server, or start your own, from the Matching Counter.
- **Lobby warps**: the party leader takes the whole party to any of ten rooms of the Multi Mode lobby (Bridge, Cafe, Battle Shop, Style Shop, Little Wing and more).
- **Weapons in the lobby**: draw your weapons in the lobby to show off your gear, models/animations and all, or keep the original game's look. In Multi Mode it's the party leader's choice for the party; in Internet Multi Mode each player's own choice to toggle.
- **Character looks**: wear the look of any of the game's 87 partner characters (Emilia, Ethan, Nagisa and the other story characters, and the GH-series presets), and switch back to your own at any time. Or wear one of **202 bodies** made from the game's own models: 71 NPCs, 28 human enemies, 44 creatures, 31 beasts and 28 large enemies and bosses, anywhere, missions included, chosen by category in the F2 menu (Windows and macOS).
- **Enemy health bar**: the targeted enemy's HP as a bar under its name card, green to yellow to red, an option in the Party tab (Windows and macOS).
- **Player limits as on the original servers**: Internet Multi Mode lobby rooms hold 12 players and Multi Mode parties hold 4, 1:1 with the original game servers. The server runs several lobby rooms side by side to reach its total.
- **Your own server**: stands in for the original PSN and SEGA services for up to 12 players, with server-side loot, SQLite persistence and a simple web admin panel.



## Quick Start

You need your own copy of the game: the disc image (`.iso`) and a decrypted `EBOOT.BIN`. The game is built on your machine from your `EBOOT.BIN`, so there are no prebuilt downloads.

**1. Put `EBOOT.BIN` in the repository root.**

**2. Build.**

| Platform | Install once | Build | You get |
| --- | --- | --- | --- |
| macOS (Apple Silicon) | `brew install cmake ninja sdl3 ffmpeg` | `./build_macos.sh` | `build/PSP2i_macOS/` |
| Linux / Steam Deck | the packages in [port/linux](port/linux/README.md) | `port/linux/appimage/build_appimage.sh` | `build/PSP2i_Linux/` |
| Windows | Visual Studio and CMake | `build_port.bat` | `build\PSP2i_Windows\` |
| Android | see [port/android](port/android/README.md) | `build_android.bat` | `build\dist\psp2i-android.apk` |

Every build, Android included, has online play; there is no offline build. Story Mode plays as before without a server.

**3. Put your game files in the build folder and play.**

Each desktop build produces one self-contained, portable folder, `build/PSP2i_<system>/`. It holds the game, the server and everything they read, with no installer, no system folders and no setup elsewhere. Everything you supply goes in the folder's root, next to the game. Copy or move the whole folder anywhere (another drive, a USB stick, another machine with the same OS) and it keeps working. The build copies `EBOOT.BIN` in for you. Every platform uses the same layout:

```
PSP2i_<system>/                 PSP2i_macOS, PSP2i_Linux or PSP2i_Windows
  psp2i                         the game (psp2i.exe on Windows, PSP2i-<arch>.AppImage on Linux)
  your .iso                     you add: the disc image, any name (the first .iso in the folder is used)
  EBOOT.BIN                     the decrypted game executable (copied in by the build)
  font/                         you add: the PSP firmware fonts (*.pgf); without them, menu text is missing
  NPJH50332/                    your save folder: copy PPSSPP's memstick/PSP/SAVEDATA/NPJH50332 here to continue
  psp2i.ini                     optional settings (see below); created when you change one in game
  client_config.toml            optional: which server to join (found on the LAN by default)
  terms_of_use.txt, notices.txt server owners: the texts shown when players connect
  TEXTURES/NPJH50332/           optional: an HD texture pack made for PPSSPP
  logs/                         created on first run
  server/                       the dedicated server, self-contained too
    psp2i_server                (psp2i_server.exe on Windows, the server AppImage on Linux)
    config/                     loot tables and rates (drop_tables.json, rates.toml)
                                its database is created here on first run
```

The game's macOS shortcut, `Launch-PSP2i.command` in the repository root, starts `build/PSP2i_macOS/psp2i`. The server runs from its own folder: `cd server && ./psp2i_server --lan`; see [Online play and the server](#online-play-and-the-server). Older layouts are moved into place on first start: fonts in `GameData/flash/font/` move to `font/`, and saves in `GameData/ms/PSP/SAVEDATA/` move to the root. Android keeps its own layout: the app asks for a folder on first start (see [port/android](port/android/README.md)).

Then run it. If something is missing, the game says what and where.

HD textures use PPSSPP's pack format and hashing, so PPSSPP packs work as they are: copy the whole `memstick/PSP/TEXTURES/NPJH50332` folder, including its `textures.ini`. Two environment variables help:
- `PSP2I_TEXTURES=DIR` uses a pack from somewhere else.
- `PSP2I_TEXDUMP=1` writes every texture the pack doesn't replace to `<pack>/new/` (as `<hash>.png`, listed in `new/textures.ini`), which is how packs are made.

Other Windows build scripts: `build_port.bat regen` (regenerates the game code first) and `build_prod.bat` (the community build in `build\prod\`). The older Windows layout, with the extracted disc in `GameData\disc\`, still works; see [port/prod_README.txt](port/prod_README.txt).

### Quick Start: the server in Docker (a NAS, a home server)

The server can also run on its own, always on, in a container: on a Synology NAS with Container Manager, or on any machine with Docker. It needs no game files, and the web admin panel works from the container too. The image is built from source on the machine that runs it.

1. **Get the repository onto that machine**, for example in a Synology shared folder `docker/psp2i`:

   ```sh
   git clone https://github.com/AWKatz/PSP2I_Recomp_Online.git psp2i
   ```

2. **Set the web panel's admin password** in `docker-compose.yml` at the repository's top (`PSP2I_ADMIN_PASSWORD`, at least 8 characters).

3. **Build and start it:**
   - **Synology:** Container Manager > Project > Create. Path: the cloned folder (the one holding `docker-compose.yml`). Source: **Use existing docker-compose.yml**.
   - **Docker elsewhere:** `docker compose up -d --build` in the cloned folder.

4. **Open the admin panel** at `http://<server address>:8080/` and sign in. Then remove the two `PSP2I_ADMIN_*` lines from `docker-compose.yml` and rebuild.

Games on the same network find the server by themselves. To join from elsewhere, set `server_ip` in `client_config.toml`. The server keeps its database and config in `docker/data/`. To update it, `git pull` and rebuild. Players outside your home, HTTPS for the panel, backups and troubleshooting: [docker/README.md](docker/README.md).


### Frame rate and resolution

Both are set in `psp2i.ini`, a plain-text file in the same folder as your game files (the last column of the table above; on macOS, the repository root next to `Launch-PSP2i.command`). Edit it with any text editor while the game is closed:

```
iso=game.iso
fps=60
resolution=1920x1080
```

| Setting | Values | What it does |
| --- | --- | --- |
| `fps` | `30` (default), `60` | The game's frame rate. 60 runs the game's own timing at 60, as PPSSPP's 60 fps cheat does, so no cheat file is needed. Also in the in-game settings menu (FRAME RATE), which saves it back to `psp2i.ini`. |
| `resolution` | `WIDTHxHEIGHT` (e.g. `1280x720`, `1920x1080`, `2560x1440`, `3840x2160`), or `native` | The window size and the internal rendering resolution: the nearest whole multiple of the PSP's 480x272, up to 8x (`1920x1080` renders at 4x, 1920x1088). `native` renders at 480x272. Without the line, it is `1920x1080` (4x). Read at startup only. |

`resolution` applies to the macOS, Linux and Android builds. On Windows the window size is chosen in the settings menu (RESOLUTION), and the internal resolution under GRAPHICS > INTERNAL RES: 1x to 4x the PSP's 480x272, 4x by default, used from the next start (OpenGL only; both kept in `psp2i_display.ini`). HD textures only show their detail above `native`. The settings menu rewrites its own keys in `psp2i.ini` and keeps the others, including `resolution`.

PPSSPP and PSP saves load and save encrypted, so they work in both directions. In-game, Cross confirms.


### Controls

The keyboard uses PPSSPP's default layout. Click the game window first. A gamepad works as soon as it's connected, including the Steam Deck's controls.

| PSP | Keyboard | Gamepad |
| --- | --- | --- |
| D-pad | Arrow keys | D-pad |
| Analog stick | I / J / K / L (up / left / down / right) | Left stick |
| Camera | — | Right stick |
| Circle (confirm) | X | B / Circle (east) |
| Cross (cancel) | Z | A / Cross (south) |
| Square | A | X / Square (west) |
| Triangle | S | Y / Triangle (north) |
| L / R | Q / W | Shoulders or triggers |
| Start | Space | Start / Menu |
| Select | V (or Enter) | Back / View |
| Menu, on its Settings tab | F1 | R3 or Guide |
| Menu, on its Party tab | F2 | L3 (left stick click) |
| Menu: next / previous tab | W / Q (R / L) | R / L |

On Android, MENU at the top of the screen opens the menu on its Settings tab, and the cyan button to its right on its Party tab.

This is the Japanese release, so Circle confirms and Cross cancels. On Windows the keys can be rebound in the settings menu (CONTROLS > KEYBOARD/MOUSE).


### Online play and the server

```sh
./build_macos.sh              # build/PSP2i_macOS/psp2i and build/PSP2i_macOS/server/psp2i_server
cmake -S server -B build/server -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/server    # the server alone, any OS: build/server/psp2i_server
cd build/PSP2i_macOS/server && ./psp2i_server --lan    # run it where config/ is, or pass --drop-tables/--rates
```

To run the server persistently in a container (a Synology NAS's Container Manager, or any Docker host), web panel included, see [the Docker quick start](#quick-start-the-server-in-docker-a-nas-a-home-server) and [docker/README.md](docker/README.md).

`psp2i_server` options:

| Option | Default | |
| --- | --- | --- |
| `--lan` / `--online` | `--lan` | LAN: answers discovery probes. Online: strict rate limits, nothing accepted before the handshake |
| `--port N` | 29001 | game port (UDP) |
| `--bind ADDR` | all interfaces | address to listen on |
| `--lan-port N` | 29000 | LAN discovery port (UDP) |
| `--name NAME` | PSP2i Server | name shown to LAN clients |
| `--max-players N` | 12 | 1–12: players on the server in total (each Internet Multi Mode lobby room still holds 12, each Multi Mode party 4) |
| `--rate-limit N` | 120 | online: packets per second per player (bursts up to 2x; kicked after 3 s over) |
| `--handshake-timeout S` | 5 | seconds a new connection has to send its handshake |
| `--kill-limit N` | 10 | enemy-kill reports per second per player |
| `--db PATH` | psp2i_server.db | the SQLite database (accounts, characters, drops, audit log) |
| `--drop-tables PATH` | config/drop_tables.json | loot tables |
| `--rates PATH` | config/rates.toml | rate multipliers |
| `--tick-rate N` | 60 | server ticks per second (10–120); 60 matches the clients' 60 fps. Game traffic is relayed as it arrives, between ticks too |
| `--stats S` | 60 | print a status line every S seconds (0 = off) |
| `--run-seconds S` | off | exit after S seconds |
| `--web-port N` | off | serve the web admin panel on this TCP port |
| `--web-bind ADDR` | 127.0.0.1 | the panel's address: only this machine can reach it by default |
| `--no-console` | | don't read commands from stdin |
| `--add-admin NAME PASS` | | create an admin account and exit |
| `--help` | | |


Web admin panel:
<img width="1046" height="720" alt="Screenshot 2026-11-28 183646" src="https://github.com/user-attachments/assets/fba2f707-ffc5-4a59-b071-0d43bf9e81a4" />

- Run `psp2i_server --add-admin NAME PASSWORD` once, then start the server with `--web-port 8080` and open http://127.0.0.1:8080/.
- From the panel you can:
  - watch live telemetry and the player list;
  - kick, ban and unban players, IPs and accounts, and promote or demote admins;
  - change rates (the event switches are shown but off for now: lobby events don't reach the game yet);
  - see and edit the game's drop tables, by area (enemies, the area's list and breakable objects), with the enemies in the area and every item's English name;
  - drop any item where a player stands (Item Spawner): every item the game names, by category, with the Visiphone password items marked, and for 855 rare weapons a thumbnail, rarity and required levels (`server/config/item_icons.jpg` / `.json`, from the official guidebook's rare weapons pages, preserved here); for 500 clothes and CAST parts a picture, male and female side by side and larger on hover (`server/config/item_previews.jpg`, from psp2i.wiki, built by `tools/item_previews.py`);
  - send announcements;
  - search the audit log;
  - use a console.

Commands: type them in the server's terminal, in the panel's Console tab, or send them over RCON:
```sh
curl -H "Authorization: Bearer $TOKEN" -d '{"command":"/status"}' http://127.0.0.1:8080/api/v1/rcon
```

| Command | What it does |
| --- | --- |
| `/status`, `/players` | server health and who is on |
| `/kick <session> [reason]` | disconnect a player |
| `/ban <session\|ip:ADDR\|account:N> [minutes] [reason]` | ban (0 minutes or none = permanent); the player is disconnected at once |
| `/unban <ip:ADDR\|account:N>` | lift a ban |
| `/account add <name> <password> [admin]` | create an account |
| `/admin <account id> on\|off` | promote or demote an admin |
| `/announce [colour] <text>` | announce to every player (colours: white, yellow, red, green, blue, cyan, magenta, orange, or #RRGGBB) |
| `/setrate <name> <value>`, `/rates` | change or show the rate multipliers |
| `/spawn <session> <code> [n]` | drop an item (8 hex digits, as in the panel's Item Spawner) where a player is, in a field or mission |
| `/reload drops\|rates\|all` | re-read the config files |
| `/event <name> on\|off`, `/events` | toggle an event or lobby theme (spring, summer, halloween, christmas, new_year, anniversary); the game doesn't act on them yet, see [docs/lobby_seasons_research.md](docs/lobby_seasons_research.md) |
| `/audit [text]` | the last 15 audit entries |
| `/shutdown`, `/help` | |


Signals:
- Ctrl-C or `SIGTERM` shuts the server down and tells every client.
- `SIGHUP` reloads the config files.
- Editing a config file also takes effect within a second, without disconnecting anyone.


Config files:

- **`server/config/rates.toml`:** `exp_rate`, `drop_rate`, `rare_drop_rate`, `meseta_rate`, `type_points_rate` (each 0–100, default 1.0). The server sends them to every player when they connect and again whenever they change (the file, the console or the web panel). In the game: **`exp_rate`** scales the experience every kill gives the party; **`drop_rate`** how often enemies drop an item; **`rare_drop_rate`** how often they drop their own rare items; **`meseta_rate`** the meseta in meseta drops (shop prices and sales are not scaled); **`type_points_rate`** the type points a cleared mission gives your active type.
- **`server/config/drop_tables.json`:** the game's own drop tables, by area. A game sends an area's tables the first time it rolls a drop there; the server adds them here, and every game then uses the values here for that area (an area already here is kept as it is). Edit them in the panel's Drop Tables tab or here; edit the values, not the number of enemies or list entries. For each area (`areas[]`: `key`, `name`):
  - `enemies[]`: `id`, `name`, `kinds` (the chances of an item of the enemy's group, one from the area's list, and meseta), `own` (the chances of its five own items, its rare drops by grade), `items` (those five item codes), `meseta` `[min, max]`;
  - `area_list[]`: `item` and `cumulative` chances by level band;
  - `object_groups` and `objects[]`: breakable objects (boxes, crates). Each drop group (`group`) tries its three `items` in turn, each with its own chance in `chances`, and gives meseta when none hits; `columns` (four, one per level band) instead when the bands differ. The drop rate scales those chances and the meseta rate the meseta;
  - chances are out of 50000, as in the game; item codes are 8 hex digits (server/data/item_names.tsv names them all);
  - `present`: the enemies the area uses, as the games report them.
  The file ships empty. The older format (`enemies[]` / `missions[]` of the server's own loot) is still read.
- **`client_config.toml`** (with your game files):
  - `server_ip`: leave it out to find a LAN server;
  - `server_port` (29001);
  - `lan_discovery` (true);
  - `discovery_port` (29000);
  - `player_name`;
  - `party_finder` (true): open the party finder by itself at the Matching Counter (the menu's Party tab opens it any time).
- **`terms_of_use.txt`** (with your game files): plain UTF-8 text shown in the game's Terms of Use window when a player connects in Internet Multi Mode. Edit it to set your server's rules; the window wraps long lines on its own. Without the file a one-line placeholder is shown.
- **`notices.txt`** (with your game files): the same, for the Notices window that follows the Terms of Use (server news).


**The menu.** F1 and F2 open the same window, with three tabs, anywhere in the game, Story Mode included. F1 opens it on the Settings tab and F2 on the Party tab:
<img width="1072" height="684" alt="Screenshot 2026-11-28 at 4 36 32 PM" src="https://github.com/user-attachments/assets/119ffef5-d87c-4be9-a852-8c60395beb7a" />

- **SETTINGS:** graphics, sound, controls and the rest (F1, R3 or Guide; MENU on Android).
- **PARTY:** the party finder, warping the party between the lobby's rooms, lobby weapons, and the enemy health bar (F2, L3; the cyan button on Android).
- **CHARACTER:** My own character, the 87 partner characters with their race and sex, then the bodies (NPCs, human enemies, creatures, beasts, large enemies), under a **Show:** row that picks the category (Windows and macOS).

L and R (Q and W on the keyboard) move between the tabs, wrapping round; on a touch screen, tap a tab. The key that opened the menu closes it, as does Cross. Rows that don't apply where you are, such as the rooms outside the Multi Mode lobby, are greyed out, and the selected one says why. On the Party tab the cursor starts where it's most useful: on the rooms in the Multi Mode lobby, on lobby weapons in Internet Multi Mode's lobby, else on the party finder.

| | Keyboard | Controller | Touch (Android) |
| --- | --- | --- | --- |
| Move | Arrow keys or I / K (hold to repeat) | D-pad or left stick | the touch D-pad or stick, or tap a row |
| Tab | Q / W (L / R) | L / R | tap the tab |
| Page (Character tab) | Left / Right | Left / Right | the touch D-pad |
| Category (Character tab, on Show:) | Left / Right, or X (Circle) for the list | Left / Right, or B / Circle | tap Show:, then a category |
| Choose | X (Circle) | B / Circle (east) | tap the selected row again |
| Close | Z (Cross), or the key that opened it | A / Cross (south) | the button that opened it |

While the menu is open the game gets no input.

**Character looks.** Pick a character in the CHARACTER tab to wear their look: their race, body and outfit. Your class, levels, weapons, colours and everything else stay yours. The game builds your model when an area loads, so the look shows then: **in a lobby, the menu enters the area again for you** at once. In a mission, it shows from the next area you enter (the menu won't reload a mission, which would start it over). Changing armour doesn't redraw you. A notice says which after each choice. The current look is marked `*` in the list.

- **My own character** puts your own look back, the same way.
- Your own look is saved to `character_backup.txt` in the game folder before your first swap. The game saves the look you wear with your character, so if it saves while you wear someone else's, you keep that look after a restart, and My own character still brings yours back. Leave that file where it is: it's how the menu finds your look again, including after a restart.
- Pick a character of another race and you play as that race's body. Race may also change your stats; switch back if you'd rather not.
- The partner characters are part of the game's data once it's loaded (the lobby, missions). On the title screen the list is empty and says so.

**Bodies** (Windows and macOS). After the partners, the CHARACTER tab lists bodies made from the game's own models. Pick one and your character is drawn with that body and its textures, moving with your own animations. It shows within half a second, with no area reload, everywhere, missions included. Only the drawing changes: your character, save and stats stay as they are, and other players still see your own look. The choice is kept across restarts in `npc_body.txt` in the game folder; **My own character**, or picking a partner, takes it off.

The list's top row, **Show:**, picks a category: Circle opens the list of categories with how many bodies each holds, Left / Right steps through them. My own character stays in every category. With all the bodies made (below) there are **202**:

| Category | Bodies | For example |
| --- | --- | --- |
| NPC | 71 | Naia, Curtz and Clad 6's shop staff, Sayo the Mystic, and the NPCs of the other areas |
| Human | 28 | the human enemies: Grarl Basta, Rogues Mazzu, Endrum Spada, SEED Guardians, AMF soldiers, Vivienne |
| Creature | 44 | Booma, Vanda, Zeulmon, Evil Shark, Pal Shark, Gohmon, Zoona |
| Beast | 31 | four-legged builds, standing up: Shield Rhino, Jishagara, Komainu, Ooze |
| Large | 28 | big enemies and bosses at your size: Sand Gargoil, Bil De Vear, Dai Gyaos, Death Angel, Olga Flow |

Enemies are listed on a red background. Names are the game's own (from each enemy's data), so a few are its internal names rather than the ones shown in battle; those seen in game are corrected in [port/host/npcbody.c](port/host/npcbody.c). Bodies much bigger or smaller than a player are brought to your size. Four-legged enemies move with your two-legged animations, so they stand upright. Without the bodies made, the list still has 17 of Clad 6's NPCs, drawn from the game's own model where it's loaded (in Clad 6 only; the names are in [docs/npc_bodies.tsv](docs/npc_bodies.tsv)).

**Making the bodies.** They're made from the game's files on your machine, so they aren't in this repository. Once, from the game folder (Python 3 with Pillow):

1. Unpack the character, NPC and enemy files from your disc image into `Data/unpacked` with [tools/fpb_unpack.py](tools/fpb_unpack.py). It reads `PSP_GAME/INSDIR/MEDIA.FPB` inside the `.iso` directly (the packages' encryption and compression included) and needs your decrypted `EBOOT.BIN` next to the `.iso`:

   ```
   python3 tools/fpb_unpack.py --iso game.iso --out Data/unpacked --only en_,np_,pl_
   ```

2. Convert those models to `Data/<group>/*.glb` with the game itself, which needs no window and doesn't start the game (`psp2i.exe` on Windows; `--force` writes over models already there):

   ```
   ./psp2i --convert-models Data/unpacked
   ```

3. Make every body that's built like a person with [tools/body_batch.py](tools/body_batch.py). It reads each model's own joint names, puts it on the player skeleton with [tools/body_convert.py](tools/body_convert.py), writes `Data/body/` and the names and categories in `Data/body/bodies.tsv`:

   ```
   python3 tools/body_batch.py --game .
   python3 tools/body_batch.py --game . --sheet     (optional: Data/body/sheets/*.png, every body drawn, to look them over)
   ```

They appear in the CHARACTER tab the next time the menu opens. One model can still be converted by hand: `python3 tools/body_convert.py Data/creature/en_xxx_2upal.glb --player-dir Data/player --out Data/body --exact` (`--exact` keeps the enemy's own shape, `--arm-spread` holds the arms out, `--scale` resizes it). A model from **EXTRACT MODELS** in SETTINGS works too; it needs the joint names from step 1 (`--una`).

**Enemy health bar.** The Party tab's **Enemy health bars** row (your own setting, kept in `enemy_hp_bars.txt`) shows the targeted enemy's HP as a bar under its name card at the top left: green, yellow below half, red below a quarter. It appears and goes with the card and follows the enemy the targeting is locked onto.

**Party finder.** In Multi Mode, the Matching Counter opens a panel listing the parties being hosted on the server (leader, members, free slots), plus START A PARTY and CHOOSE MYSELF. It also opens from the Party tab's Party finder row, and Cross takes you back to the tab. Pick a party and the client joins it for you: it presses Join Party, shows the game only that leader's party, and confirms. START A PARTY presses Form Party; Begin Party Play stays with the leader. If a step doesn't happen in time, the finder hands control back with a notice.

**Lobby warps and options.** In the Multi Mode lobby, the menu's PARTY tab has:

- **Warp the party to** one of the lobby's rooms. Only the party leader can choose; the server passes the choice to every member and the whole party moves together.

  | Room | What's there |
  | --- | --- |
  | Central Plaza | where Multi Mode starts |
  | Shop Plaza | the shop doors |
  | Bridge | the mission terminal |
  | Counter Room | the counters |
  | Cafe | the cafe |
  | Observation Deck | the open deck under the stars |
  | Battle Shop | weapons and armour |
  | Style Shop | clothes and parts |
  | Style Shop: Salon | the Style Shop's salon |
  | Little Wing | the Little Wing office |

- **Weapons in the lobby** (off by default; the party leader's choice for the whole party): show off your gear. With it on, the lobby gets the weapon palette (hold Cross / Z and pick a weapon set as in a mission), your weapons show with their models, and everyone in the party sees the weapons you draw. Switching it re-enters the room you are in, so it applies at once; off puts every weapon away and hides the palette, as in the original game. Attacks do nothing there: the lobby has no enemies.

  In **Internet Multi Mode** (its lobby, and the party lobby you go to after forming a party) it is **each player's own setting**, in the same row of the Party tab: switching it enters your area again so it applies at once. In the party lobby (Clad 6) the weapons show with their models. In the first lobby, before you form a party, the palette fills but the models don't show yet; they appear once the party reaches Clad 6. Whether the others see your drawn weapons in Internet Multi Mode is still being tested.

**Test switches (any SDL build).** `PSP2I_TEST_INPUT=1` makes the client read button presses from `<data>/logs/input.cmd` (`start`, `circle`, `cross`, `up`, `down`, …, `wait500`, `f2`, `shot`, which saves the window's picture to `logs/shot_<n>.png`, `stick<u|d|l|r><ms>`, `hold<button>` / `release`, `watch<hex address>`, `dump`, `warp<dest>,<area index>,<zone>,<entry>` and `lobbyweapons<0|1>`), so test scripts can drive several clients at once without window focus. `PSP2I_NETTRACE=1` logs every ad hoc socket call; `PSP2I_RAMDUMP=1` makes F7 save the game's memory to `logs/`.

More detail: [server/README.md](server/README.md), [port/linux/README.md](port/linux/README.md), [port/macos/README.md](port/macos/README.md).


## AI Disclosure

This project makes **heavy use of AI-assisted development, primarily Claude**, for code analysis, reverse engineering assistance, debugging.

AI-generated code and suggestions are reviewed, tested, and integrated as part of the development process.


## Building

### Requirements

- Windows
- Visual Studio with C++ development tools
- CMake
- Git
- FFMPEG 9.0.1
- SDL3 3.4.18
- A legally obtained copy of *Phantasy Star Portable 2 Infinity*

### Build

Use the commands under [Quick Start](#quick-start). On Windows, `build_port.bat regen` does all of this:

1. Builds the recompiler into `build\recomp`.
2. Regenerates `build\gen` from `EBOOT.BIN` (taken from the repository root, or from an older `FinalBuild\` folder).
3. Builds `psp2i.exe` and `psp2i_server.exe` into `build\PSP2i_Windows\`.

Without `regen`, it only recompiles. Put the SDL3 and FFmpeg DLLs (`avcodec-63`, `avutil-61`, `swresample-7`) next to the exe.

### Optional Checks

The following commands can be used to verify that the expected PSP2i hooks are present:

```bash
grep -c "0x08D3F3B4\|0x08D3F418\|0x08D4C5C0\|0x08D3F470\|0x08D4C604\|0x08B8D840" port/hooks.txt
grep -c "hook_hang_fatal\|hook_game_report" port/host/gamelog.c
```

These commands only verify the source files and do not modify the project.

### Notes

The recompilation step requires a game `EBOOT.BIN` obtained from a legally owned copy of the game. The original game data is not included in this repository.

The generated sources in `build/gen` are derived from the game, so they are never committed.

## Credits

### PSP Recompilation Project

This project builds upon the work and tooling provided by **psprecomp**, which makes the recompilation of PSP software possible.

### FFmpeg

Audio functionality makes use of **FFmpeg**. pmf is not handled yet

### PSP2i Community

Thanks to the **Phantasy Star Portable 2 Infinity community** for research and documentation of the game and providing mods like the fan translated patch. Thanks to Blade for the logo

## Experimental Apple Silicon macOS build

A native SDL3/OpenGL build with FFmpeg movie decoding is available. See
[the macOS build instructions](port/macos/README.md) for dependencies, game-file
setup, controls, limitations, and decoder validation. Run `./build_macos.sh`
to build, then `./Launch-PSP2i.command` to play.
