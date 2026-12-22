# Mixed Atmospheres 1.16.2

Steam published [Realistic Gas Physics](https://steamcommunity.com/sharedfiles/filedetails/?id=3842047795)
from `e510f5d` on 2026-12-22 at 01:39:45 UTC. The uploader and an independent
download both matched the tested folder file for file.

## Playing

Start a new colony with the base game or any combination of Spaced Out!,
Frosty, Bionic, Prehistoric and Aquatic. Keep the same gameplay packs
enabled when loading a save. Existing vanilla colonies keep ONI's
simulation. Back up existing saves before updating. Under Proton, put
Mixed Atmospheres above Rephysicalized in Mods and restart ONI.

This release includes the [DLC support](dlc-compatibility.md), the
[pipe, plant and Bionic fixes](playtest-1.16.1.md) and the
[temperature, performance and companion mod changes](pre-1.16.2-review.md).
When a cell cannot accept heat during cleanup, the heat now waits for
the next simulation step. A late Rephysicalized oxygen delivery goes
back to its original cell. The [1.15.4 fixes](playtest-1.15.4.md) remain
in place. Updating cannot remove gas or heat already released into a save.

## Verification

The release build passed 96 native Linux tests on Ubuntu 22.04 and 97
Windows tests under Wine. Both Linux libraries require at most glibc 2.34.
The Python suite passed 674 tests and skipped four Windows-only tests.
The distribution suite passed 635 checks. Both current managed builds
compiled without warnings. As in 1.16.1, the 744825 adapter emitted
reference warnings for System.IO.Compression and System.Net.Http. All
twelve dependency checks found zero differences across Linux and Windows
builds 744825, 763796, 764025, 764961, 766087 and 766861.

Both game runs used the release folder on ONI 766861.

- Linux loaded a copy of the base-game save from the 1.15.4 release
  check with Rephysicalized first. Both the initial load and the load
  through the main menu restored 30,925 cells at frame 233. The restored
  simulation re-encoded exactly. The game advanced 300 frames, saved at
  frame 535 and exited cleanly. The original save's SHA-256 was unchanged.
- The Windows game under Proton generated nine worlds with all five packs
  and eight companion mods. It passed 12 Rephysicalized checks, five wild
  Wheezewort checks, five removal checks, four Conduction Panel checks and
  13 DLC checks. The full outlet refused the next packet. The mixed trace
  left the 80 K panel at 80.000005 K. The plant returned the room to
  48.0000019 kg of oxygen and the restored exhale released 125 g once.
  The game saved twice. The host verified the final save at frame 687.
  Wine reported the known missing `UiaDisconnectAllProviders` function
  after Unity shutdown. The harness classified the exit under the
  approved shutdown rule and retained the raw exit code of 1.

The [earlier release run](pre-1.16.2-review.md#startup-failures) passed
185 of 188 steps. The three missed Moono batches passed separately.
Host memory errors and intermittent crashes remain unresolved. The
eight-step patch run passed at `27619b4` before the version and player
README changes. Neither the full release run nor the in-game matrix for
all six ONI builds was repeated on `e510f5d`. Native Windows remains
unverified. The game runs covered a subset of pack and companion mod
combinations.

## Evidence

The manual package is in `/mnt/data/share/oni/releases/1.16.2`.
Its ZIP SHA-256 is
`eb1aeec2511a2a0a0008d340dea76d3847ebfff2b149110f84ad6bbcc84ece83`.
The Workshop ZIP and its independent download both have SHA-256
`d4e9f9574197df744cff01703f663218b3f9b68b38f84886d39c6075c8b0e144`.
The Linux build record is
`build-linux-ubuntu2204-e510f5d/compatibility-build.json`.
Local evidence under `artifacts/v1.16.2/e510f5d` includes the build
logs, `linux-upgrade/result.json`, `proton-all/result.json`,
`workshop-upload/record.json` and `final-status.json`.
