# Installing Halo 3 Open Source on an Xbox 360

This guide puts the open-source build on a modded Xbox 360 with the installer XEX. The installer copies the game's
data from **your own** retail Halo 3. It doesn't download anything, and it never changes your copy.

## What you need

- **A modded console** (RGH, JTAG or BadUpdate) running a homebrew dashboard such as Aurora or FreeStyle, or a dev kit.
- **Your own Halo 3**, the release this build was made from (title ID `4D5307E6`); the installer checks this and won't install from another version. Any of these works:
  - the disc in the console's drive;
  - the game's files extracted from the disc to a folder on the hard drive or a USB drive (for example with
    Velocity or `extract-xiso`);
  - a Games on Demand (GOD) package on the hard drive or a USB drive.
- **About 6.2 GB free** on the drive you install to, or about 2.4 GB without the campaign.
- **Optional: the expansion maps.** These are on the *Halo 3: ODST* "Halo 3 Multiplayer" disc (Disc 2), which carries
  all 24 multiplayer maps. Any form of that disc works: the disc itself, its extracted files, or its GOD package.
- **`halo3_installer.xex`.** Build it from this repository with `bash installer/build.sh` (see the
  [README](../README.md) for the build requirements). The result is `build/installer/halo3_installer.xex`. The
  installer carries the open-source executable and nothing of the retail game.

## 1. Copy the installer to the console

Copy `halo3_installer.xex` anywhere on the console, for example `Hdd:\Apps\Halo3 Installer\default.xex`. FTP
(Aurora's FTP server) or a USB drive both work. If you rename the file to `default.xex` in its own folder, Aurora can
list it as an app.

## 2. Install the game

1. Put the Halo 3 disc in the drive, or plug in the drive that holds your copy.
2. Launch the installer. It searches the disc, the hard drive and both USB drives, then lists every copy of Halo 3
   it found:
   - a disc or folder appears as `<folder>  (<drive>, <n> maps)`;
   - a Games on Demand package appears as `Games on Demand: ...`.
3. Choose a copy with **Up/Down** and press **A**.
4. On the next screen:
   - **Up/Down** moves between the two rows, and **Left/Right** changes the row you're on.
   - The first row picks **Everything** (about 6.1 GB) or **Multiplayer only** (about 2.3 GB, no campaign levels).
   - The second row picks the drive to install to: the hard drive, USB drive 1 or USB drive 2.

   Press **A** to install.
5. The installer checks the free space, then:
   1. copies the game's maps and data files into `<drive>\Games\Halo 3 Open Source\`;
   2. reads the resource sections the game needs out of your `default.xex`;
   3. writes the open-source `default.xex` next to them;
   4. writes a starting `halo3_x360.ini`, with sound on and SlopBox Live set up.

   **B** cancels. Files that have already been copied are kept, so running the installer again continues where it
   stopped.
6. When it finishes, press **A** to play now. Aurora also lists the game after its next scan of that folder. If it
   doesn't, add `Games` as a scan path in Aurora's content settings.

If the installer says **"No retail Halo 3 found"**, check that:

- the disc is clean and reads in the dashboard;
- an extracted copy still has its `default.xex` and `maps\` folder together;
- the copy is the release this build was made from. The installer won't install from a different version.

## 3. Import the expansion maps (optional)

The game includes the 13 maps from the Heroic, Legendary and Mythic map packs, but only if they are imported.
Without them, these maps are missing from Custom Games and Forge, and playlists that use them won't load:

- Heroic: Foundry, Rat's Nest, Standoff
- Legendary: Avalanche, Blackout, Ghost Town
- Mythic: Assembly, Orbital, Sandbox, Citadel, Heretic, Longshore
- Cold Storage

To import them:

1. Install the game first (step 2). The import writes into an existing install.
2. Put the *Halo 3: ODST* Disc 2 in the drive, or plug in the drive with its extracted files or GOD package.
3. Launch the installer. The copy appears in the list as `Expansion maps: ...  (<drive>, <n> of 13)`. Choose it and
   press **A**.
4. Use **Left/Right** to pick the drive that Halo 3 Open Source is installed on, then press **A** to import.

The maps are copied to `<drive>\Games\Halo 3 Open Source\dlc\h3dlc\`. Each map takes its `.map` file, its `.mapinfo`
and its preview images. Running the import again is safe.

### How the game finds them

At start-up the game looks in its own `dlc\` folder. Every folder there that holds `.mapinfo` files is offered to the
game as installed marketplace content, the same way the retail game sees a downloaded map pack, and mounted when the
game asks for it. The game log shows lines such as `x360: dlc: pack h3dlc: 13 map(s)`. Map packs you already
downloaded on the console's Xbox Live content are listed too.

## 4. Settings

The game reads `halo3_x360.ini` from its own folder. It uses one `NAME=value` per line, and a `#` at the start of a
line turns that line off. The installer's file looks like this:

```ini
HALO3_LIVE_SERVER=https://slopboxlive.com
```

Common additions:

| Setting | What it does |
|---|---|
| `HALO3_GAMERTAG=YourName` | The gamertag to sign in to SlopBox Live with. |
| `HALO3_NO_SOUND=1` | Turns sound off and frees about 1.7 MB of memory. |
| `HALO3_LAN_PEER=192.168.1.20` | Also sends System Link broadcasts to a PC on another subnet. |
| `HALO3_LIVE_LOG=1`, `HALO3_LAN_LOG=1` | Writes online and System Link diagnostics to the game's log. |

### Playing online

Press **Back** on the main menu to open the port menu, then sign in to SlopBox Live. Signing in creates the account
the first time, and the game keeps it in a file next to the game. The PC build of the open-source port uses the same
service, so PC and console players share lobbies, friends and playlists. See [ONLINE.md](ONLINE.md) for more.

System Link works with no setup, both with other consoles and with the PC build on the same network.

## 5. Before you play: plugins that get in the way

Some console plugins break the game. [COMPATIBILITY.md](COMPATIBILITY.md) has the details and the fixes. In short:

- **Xbox Live "hider" plugins** that answer every name lookup, such as BladeLivePatch, stop SlopBox Live sign-in.
  Use DashLaunch's `liveblock` instead.
- **Sunrise2** (the Halo 3 revival plugin) catches this build's online traffic too, because it has Halo 3's title ID,
  so SlopBox Live sign-in fails. Remove its `plugin` line from DashLaunch's `launch.ini` and power-cycle the console.
- **Memory.** Each plugin takes memory, and the game runs close to the console's limit. If the game crashes while
  loading a map, unload plugins you don't need, or turn sound off with `HALO3_NO_SOUND=1`.

## Updating

To update, run a newer installer and install over the existing folder. It replaces the executable, keeps the copied
data files and imported maps, and keeps your `halo3_x360.ini` if one is there. To update only the executable, you
can instead copy a newly built `default.xex` over the one in `Games\Halo 3 Open Source\`.

## Uninstalling

Delete the `Games\Halo 3 Open Source` folder. Nothing else on the console is changed.
