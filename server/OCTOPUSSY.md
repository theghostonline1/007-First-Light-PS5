# Octopussy

`bond-server` includes code ported from [Octopussy](https://github.com/thepeacockproject/Octopussy) by The
Peacock Project and its contributors, AGPL-3.0 (the licence of this repository, `LICENSE`). It is C on the console where
theirs is a Go server for a computer, so changes are carried over by hand. This project isn't affiliated with or
endorsed by them: please bring problems with it here.

Compared with Octopussy `7fb37b0` (their `main`), and with [xXLinNix's version of it](https://github.com/xXLinNix/Octopussy-v1.3.x)
at `45bfdb8`, AGPL-3.0 too, which adds game versions 1.4.0 and 1.4.1.

## What came from it

| Here | From |
|---|---|
| `server/src/local.c`: logins and tokens, the client's config, routes and their answers | `internal/api/handlers`, `internal/jwt` |
| `server/src/local.c`: `GetMenuContentV2`, the mission time in `StopSession`, the 20 ranks, gadget slots B and C | xXLinNix's version |

Changed for the PS5: PSN logins (`external_psn`, `refresh_token`), the `ps4-prod` config, one process with the game patch, no
database (`profiles.json` on the console), leaderboards one page at a time.

## The game content

`server/content/*.json` is what the game's server sends: missions, challenges, unlocks and menus. The base is game version 1.3.0.
`server/content/versions.json` says what came later, in which game version, and what changed, so an older game never gets
something it doesn't have. Where Octopussy has the same or newer content in `data/`, theirs is taken:

- game 1.3.2 (PS5 01.022.000): Octopussy `7fb37b0`, `data/`
- game 1.4.0 and 1.4.1 (PS5 01.024.000 to 01.026.000): xXLinNix's version `45bfdb8`, `data/`, checked against IOI's patch notes

Left out of the second: Shutdown, The escape, Clean infiltration+ and The exhibition. IOI's patch notes don't have them, they were
found in the PC game's files.
