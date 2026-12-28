# Octopussy

`bond-server` includes code ported from [Octopussy](https://github.com/thepeacockproject/Octopussy) by The
Peacock Project and its contributors, AGPL-3.0 (the licence of this repository, `LICENSE`). It is C on the console where
theirs is a Go server for a computer, so changes are carried over by hand. This project isn't affiliated with or
endorsed by them: please bring problems with it here.

Compared with Octopussy `64c5c92` (2026-06-16, branch `feature/progression`, which is in their `main` since 2026-11-19).

## What came from it

| Here | From |
|---|---|
| `server/src/local.c`: logins and tokens, the client's config, routes and their answers | `internal/api/handlers`, `internal/jwt` |

Changed for the PS5: PSN logins (`external_psn`, `refresh_token`), the `ps4-prod` config, one process with the game patch, no
database (`profiles.json` on the console), leaderboards one page at a time.

## The game content

`server/content/*.json` is what the game's server sends for its version 1.3.0: missions, challenges, unlocks and menus. Where Octopussy
has the same or newer content in `data/`, theirs is taken from now on, and this list says what:

- nothing yet
