# Minkraft LAN multiplayer

Run `minkraft-server` on a host, then use the game's multiplayer settings to join
its IPv4 address and port. The default `127.0.0.1:27470` works for clients on the
same machine. To host a LAN session, bind to the host's private IPv4 address.
The game accepts numeric IPv4 addresses and `localhost`. The client and
server both default to port `27470`, and accept ports from 1 to 65535.
Use a game and server from the same build to match their protocol versions.

```sh
./build/minkraft-server --bind 192.168.1.23 --port 27470 --save ./village.journal --plugin ./village.plugin
```

All players need the same world mode, seed, and gameplay mod block definitions.
The first player selects the server's world key unless the host sets one with
`--world KEY` or the save already records a key. The server distributes edits
and player positions over the shared base terrain, which clients generate
locally. A fresh client receives the latest recorded value for each edited
coordinate on login, including air when a block was removed. All players get
the same time based on elapsed time since the current server process started.

The journal is optional and saves edits after accepted modifications. Restart
with the same `--save` path to retain the world key and edits. The server holds
an exclusive lock while running. Keep backups while the server is stopped.
A game instance supports 16 peers and 65,536 edited coordinates. Journal
storage is capped at 64 MiB. The server surfaces a rejection if an edit would
exceed a storage limit.

## Server plugins

Pass one or more `--plugin PATH` arguments for text rule files. Paths and files
are local to the server. Each rule occupies one line. Blank lines and lines
starting with `#` are ignored.

```text
# An inclusive spawn protection cuboid. Coordinates are x y z, x y z.
protect -8 -64 -8 8 96 8
# Forbid placing block 31.
deny 31
# Accept placement of block 12 as block 13.
replace 12 13
# Allow player Alex to edit protected areas when connected over loopback.
operator Alex
welcome Welcome to the village
```

Block 0 is air. The server accepts placements through ID 31, including
11 for torches, 12 through 14 for ores and 15 through 31 for gameplay mods. Air can be denied with
`deny 0`. The last deny or replacement for a source block wins, substitutions
are applied once, and protecting a region affects both placing and breaking.
The last welcome message wins. Rules are loaded on server startup.

Use a distinct player name of at most 24 printable ASCII characters without
spaces. The server broadcasts each player's chosen RGBA skin color and an
optional 8×8 face with their pose data. Custom faces contain exactly 64
lowercase hex digits in row-major order. Each digit selects one of the
client's 16 palette colors. An empty or invalid face uses the default.

## Voice

Voice supports proximity and server-wide channels. Proximity voice fades out
linearly over 32 blocks using the server's last received player positions.
Server-wide voice reaches all connected players with voice playback enabled.
The game only opens the capture device while push-to-talk is held with voice
enabled. Voice requires SDL3 audio playback and Opus on the game client. The
server relays compressed packets and writes only world edits to the journal.

This mode is for trusted LAN play. It uses plaintext TCP and has no account
authentication. The server accepts private, loopback and link-local IPv4
sources. Keep it on a trusted network and avoid internet forwarding. The
server enforces configured edit rules and limits but leaves terrain
generation, player simulation, and movement validation to clients.

## Integration test

Run the test with the server executable and a writable build directory.

```sh
./build/minkraft-net-test ./build/minkraft-server ./build
```

It starts a loopback server and exercises client presence, world-key matching,
skin synchronization, edit replication, plugin rules, journal reload, refusal
handling, time, voice routing with synthetic packets and Opus transmission using the SDL dummy input. It leaves its fixture in the provided
build directory for inspection.
