# Mixed Atmospheres 1.17.0

The [colony owner](colony-owner.md#activation-and-data-flow) takes its size
from ONI. In Spaced Out! the grid covers the whole cluster, including gaps.
Fixed width, height and cell-count cutoffs are gone. ONI's padded cell indices,
available memory and the length of the game's save buffer still matter.
The solver arithmetic and save format are unchanged.

Existing Mixed Atmospheres colonies keep loading with the same gameplay packs.
A save made while Mixed Atmospheres was inactive keeps ONI's fluids. Start a
new colony to use Mixed Atmospheres in that case.

## Verification

On Linux build 766861 with all five packs, [Expanded Outer Worlds](https://steamcommunity.com/sharedfiles/filedetails/?id=3858509739)
0.1.8 generated nine worlds at `SNDST-C-147147-0-V9-B7ASTARF8`.
The 1,462 × 320 grid triggered the size warning in 1.16.6. The 1.17.0
package activated and saved at frame 12.

A private test copy with all five replacement worlds resized to 512 × 384
generated a 2,996 × 384 grid (1,150,464 cells) at the same coordinate.
Linux, Windows under Proton and Moono each loaded the Linux save at frame 12,
returned to the menu, loaded it again, advanced and saved at frame 24.
All six restores matched the same simulation image. The input save stayed
unchanged. These were compatibility checks. Expanded-world speed was not measured.

The separate 65,537 × 17 native control passed on Linux and Windows under
Wine. A synthetic 671,089,318-byte save container round-tripped intact.
All 65 registered solver outputs matched clean builds of `a463a54` and
`65cb388` with the comparison tool's timing normalization. The 12 ordinary
colony cases completed, though the harness marked timing as noncomparable.

All 10 patch steps passed, including the Spaced Out! gameplay batch. Linux
and Ubuntu 22.04 passed 96 native tests each, Windows under Wine passed 97
and Python ran 691 tests with four skips. The shipping package passed
dependency and save checks on both players at 744825, 763796, 764025,
764961, 766087 and 766861. Both latest players also reloaded 1.16.6 colonies
with all five packs, advancing from frame 361 to 403.

## Workshop verification

Steam published [Realistic Gas Physics](https://steamcommunity.com/sharedfiles/filedetails/?id=3842047795)
at 06:16:18 UTC on 2026-12-30. The uploader and a separate
`python3 tools/workshop.py status --package` download both matched the
tested `65cb388` folder file for file. The 48,625,742-byte Workshop ZIP
has SHA-256
`75cc67cc36f334f084cf17fc5f04e98821aa342ed3d96367d5c93dcc17b5870a`.

The share holds `releases/1.17.0/MixedAtmospheres-1.17.0.zip`, the unpacked
folder, the change note and the checksum. The manual ZIP passed integrity
verification and has SHA-256
`c14efa280b6031d9b83dbbd5902d3e36cda14263c919eba199bf0f42c91ab27d`.

Private evidence is in `artifacts/v1.17.0/65cb388/`,
`artifacts/acceptance/65cb388/runs/patch-v1/` and
`artifacts/workshop/20261230T061553Z-1.17.0/`. The compatibility build is in
`build-linux-ubuntu2204-65cb388/`.
