# Lobby seasons: research notes (paused)

The server's lobby events (spring, summer, halloween, christmas, new_year, anniversary; `MSG_S2C_SERVER_EVENTS`) don't reach the game yet, and the web panel's event toggles are disabled until they do. What was found, for picking this up again. The work-in-progress code is in [patches/lobby_seasons_wip.patch](patches/lobby_seasons_wip.patch): the client keeping the server's events, a hook on the music lookup, and two more events (valentine, wedding).

## Lobby music

- The sound script asks `0x089536AC(key)` for a music file name, with key = a × 1000 + b. The table is 167 (key, name) pairs at `0x08E1E80C`, searched by halves. The lobby (zone 2000) asks for key **2000**, which is `xa_CITY_LOBBY.adx`. The caller is `0x08952A90`, returning to `0x08952AC4`.
- The table names seasonal city music from PSU. Tested by playing each in the lobby, only three of the tracks are on the PSP2i disc:

| Track | On the disc |
| --- | --- |
| `xa_CITY_VALENTINE.adx` | yes |
| `xa_CITY_CARNIVAL.adx` | yes ("funky electronic") |
| `xa_PSPiTHEME_LOOP.adx` | yes |
| `xa_CITY_CHRISTMAS.adx`, `_HALLOWEEN`, `_NEWYEAR`, `_BLOSSOM`, `_MARRIAGE` | no: silence |

## Decorations

None found: no seasonal lobby objects or alternative lobby layouts. There's a Christmas present box object (`ob_xxx_pbox_xmas`), probably for missions.

## Seasonal enemies (the most promising lead)

The enemy name lists include seasonal variants of Rappy and Jaggo:

- In the 88-name table at `0x08EB9DFC`: SummerRappy (index 0x4F), SummerJaggo (0x50), SakuRappy (0x57; cherry blossom).
- In another table, not yet located (names near `0x08E81D4C`): RappyNoel (Christmas), RappyPaska (Easter), RappyLatan (likely Halloween), RappyAmure, JaggoAmure (likely Valentine), JaggoSonichi, JaggoActe.

A season could swap a mission's Rappy and Jaggo for the season's variant, if their models and data are on the disc (`su_en_summer_rappy.nbl`, `su_en_summer_jaggo.nbl` are named in the code). Not tested.

## Infra web events

The original Internet server could push web events (RcvInfraWebEvent, sub 0x11–0x13, `0x08A63B6C`): 3 flags and 3 values kept in the infra info object (+13068..+13092), read by quests (`infra.get_webevent_response`). These are event quest counters, not lobby looks.
