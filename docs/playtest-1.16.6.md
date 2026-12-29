# Mixed Atmospheres 1.16.6

Tile readouts now show `<100%` when a trace of another constituent would
make the largest gas or liquid round to 100%. A pure phase still shows
`100%`. The correction applies to all three display layouts. Fluid behavior,
sensor thresholds and the save format are unchanged. Existing colonies
keep loading with the same gameplay packs enabled.

## Verification

The [regression audit](adversarial-testing.md) on `d5ef0ac` passed 207/207
release steps and 2,447 gameplay assertions. Only documentation and the
project version labels changed between that run and `e83a3ea`.

The release revision `e83a3ea` passed all 24 patch steps on Linux, the
Windows player under Proton and Moono. The final run is
`artifacts/acceptance/e83a3ea/runs/patch-v3/summary.json`. The two previous
patch runners were interrupted and their incomplete records are separate.
Linux and Ubuntu 22.04 passed 96 native tests each. Windows under Wine
passed 97. Python ran 691 tests with four Windows-only skips.

The shipping package passed all 12 dependency comparisons and all 12
save and menu reload checks across builds 744825, 763796, 764025, 764961,
766087 and 766861. On build 766861 both players also opened the corresponding
[1.16.5](playtest-1.16.5.md) ranch colony with all five gameplay packs enabled.
Each restored frame 319 in two separate sessions, advanced 40 frames and
saved. Both original save hashes stayed unchanged. Windows gameplay ran
under Proton on Linux.

## Workshop verification

Steam published [Realistic Gas Physics](https://steamcommunity.com/sharedfiles/filedetails/?id=3842047795)
at 14:27:45 UTC on 2026-12-29. The uploader and a separate
`python3 tools/workshop.py status --package` download both matched the
tested 1.16.6 release folder file for file. The Workshop ZIP is 48,624,823
bytes with SHA-256
`e22cebd2157e81a34fa1a20b1caf9acead32f46817e4ac07d9ec1bdffd245549`.
The upload record is in `artifacts/workshop/20261229T142728Z-1.16.6/`.

The private share holds `releases/1.16.6/MixedAtmospheres-1.16.6.zip`,
the unpacked folder, change note and checksum. The manual ZIP passed
integrity verification and has SHA-256
`905bafcfbeeeb2d9e918a8fed77665a8ae7ffbcb27da8c289c3f195fa3553412`.
The Linux compatibility build is in `build-linux-ubuntu2204-e83a3ea/`.
Package, reload, upgrade and Workshop evidence is in
`artifacts/v1.16.6/e83a3ea/`.
