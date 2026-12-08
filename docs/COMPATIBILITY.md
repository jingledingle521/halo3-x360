# Console setups that get in the way

Plugins and settings on a modded Xbox 360 that are known to break part of this build, what each looks like, and the fix.
Add to it as more turn up.

## Plugins that redirect the console's name lookups (Xbox Live "hiders")

**Breaks:** signing in to SlopBox Live (and anything else online that the game reaches by name).

Some plugins hide a modded console from Microsoft's Xbox Live by hooking the running title's DNS lookups
(`NetDll_XNetDnsLookup`) and answering **every** name with an address of their own, often a server on the owner's PC.
That stops the console from finding `*.xboxlive.com`, but it also sends `slopboxlive.com` to the wrong place.

The one found so far (2026-11-30) is **BladeLivePatch** (`Hdd:\BladeLive\BladeLivePatch.xex`, loaded as a `plugin` line
in DashLaunch's `launch.ini`, configured in `Hdd:\BladeLive\bladelive.ini` with `Server=` and `Port=`). Its log,
`Hdd:\BladeLive\patch.log`, shows lines like `hooks default.xex dns ok` and `DNS PIFLC.XBOXLIVE.COM -> <its server>`.

What the game's log shows (`HALO3_LIVE_LOG=1`):

- `x360: live: slopboxlive.com resolves to <a LAN address>` (the plugin's server, not the real one), and
- over `http://`: `live: http POST /xlive/v1/accounts -> 404`; over `https://`:
  `TLS: slopboxlive.com answered with something other than TLS: 48 54 54 50 2f "HTTP/"`.
- `HALO3_LIVE_ADDRESS=<IPv4>` (skip the lookup) does not get around it: the connection is answered by something other
  than the server even at the server's real address.

**Fix:** stop the plugin from loading and block Xbox Live with DashLaunch instead, which blocks only Microsoft's names:

```ini
[Plugins]
plugin4 =            ; was Hdd:\BladeLive\BladeLivePatch.xex
[Settings]
liveblock = true
livestrong = true
```

Keep a copy of `launch.ini` first, and do a full power cycle: plugins load only at boot (returning to Aurora is not
enough). A plugin with an exceptions list could instead keep running with `slopboxlive.com` excepted.

## Sunrise2 (Halo 3 revival plugin)

**Breaks:** signing in to SlopBox Live. Confirmed 2026-12-07.

Sunrise2 (`Hdd:\Sunrise2.xex`, a `plugin` line in DashLaunch's `launch.ini`) takes over Halo 3's online traffic for its
own revival service. This build has Halo 3's title ID, so Sunrise2 catches its connections too, even though it logs
"Unrecognized Halo 3 xex" for it. The name lookup is right, but the connection to `slopboxlive.com:443` is answered by
something else in plain HTTP:

- `x360: live: slopboxlive.com resolves to 132.145.211.66 (status 0)`, then
- `TLS: slopboxlive.com answered with something other than TLS: 48 54 54 50 2f "HTTP/"` and
- `x360: live: sign-in failed (status 8: Could not reach the SlopBox Live server.)`; the game then shows the profile
  as not a Live account.

**Fix:** leave its plugin line empty (`plugin2 =`), keeping a copy of `launch.ini` first, and do a full power cycle.
With Sunrise2 off the console signed in at once (`sign-in ok (status 1: Connected to SlopBox Live as ...)`), and the
playlists, stats and matchmaking lobby came up. Retail Halo 3's revival online needs Sunrise2, so it is off while it
is off: put the line back (and power cycle) to play retail Halo 3 online.

## This build and Microsoft's Xbox Live

Halo 3 here plays online on SlopBox Live only, and never contacts Microsoft's Xbox Live, whatever the console's
plugins or sign-in:

- `XNetServerToInAddr` and `XNetQosServiceLookup` (how the game's XSession, stats and datacenter probes find Live's
  servers) always refuse (`src/x360_live_identity.cpp`).
- The Live client's own lookups refuse `xboxlive.com`, `xbox.com`, `live.com`, `live.net` and `microsoft.com` names
  (`src/x360_live_host.cpp`).
- The game's own sockets are upstream's System Link transport; the only other connection is to `HALO3_LIVE_SERVER`.

The console's system software is another matter: a Live-enabled profile signs in to Xbox Live by itself. Keep the
profile offline (SlopBox Live needs only the gamertag) and keep a Live blocker on, such as DashLaunch's `liveblock`.
