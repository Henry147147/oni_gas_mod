# Private 1.16.1 regression checks

The [Workshop hotfix](playtest-1.15.4.md) is still live. These are follow-up
checks on the [private build with DLC support](dlc-compatibility.md).
The game runs use ONI 766861 and the released 1.15.4 native libraries.
The reporter's colony was unavailable. Each reproduction starts with a
controlled setup in a new colony or a test of the managed inventory.

## Reproductions

| Test | What failed | What the test checks |
| --- | --- | --- |
| [Radiant pipe](../managed/MixedAtmospheres.Oni/ColonyScenarios.PipeTraceContact.cs) | One gram of gas at 600 K, 55% hydrogen and 45% chlorine, reached −181.25 K against a 100 K wall. The simulation stopped. | The game now cools the mixture to 100.398 K. The wall gains 767.389 J and the gases lose the same amount. Both masses stay unchanged. |
| [Biobot Builder](../tools/ColonyConduitTests/PipeEdgeTests.cs) | Filtering methane from a 93/7 gas packet left just under 93 Zombie Spores. Taking the displayed 93 threw an inventory exception. | The builder takes 92. The packet retains the exact remainder. Full outlets block movement and the rate limit applies. This is a managed test. |
| [Wheezewort removal](../managed/MixedAtmospheres.Oni/ColonyScenarios.WheezewortRemoval.cs) | Uprooting or immediately deleting a plant during a pending 125 g exhale put 125 g of extra oxygen in the room. | The pending transfer settles before storage vents. Both operations must return exactly the oxygen and carbon dioxide the plant held. |
| [Callback rebinding](../tools/ColonyActivityTests/Program.cs) | Reusing one callback slot through all 256 version values produced 128 valid negative identifiers that the old test rejected. | The game uses −1 for an invalid registration. The test accepts other negative identifiers for restore. |
| [Bionic oxygen](../managed/MixedAtmospheres.Oni/ColonyScenarios.DlcReaders.cs) | The empty tank received 74.5 g from a zero-mass response with no change to the duplicant's breath reserve. | The empty tank stays empty. A normal refill debits oxygen from the mixture. Any excess returns to the room once. |
| [Electrobank](../managed/MixedAtmospheres.Oni/ColonyElectrobankHeat.cs) | Replacing the cell with its displayed element lost both measured gases in one test and all 4 kg of polluted water in another. Chamber heat increased by 5.50 MJ and 119.85 MJ respectively. | Each ordinary bank adds its 120 kJ charge to the existing mixture. Both measured species keep their mass in each test. The self-charging bank has a separate path. |

## Evidence

The original failures are in `artifacts/v1.16.0/review-cold-before`,
`review-bionic-old` and `review-removal-old`. The last two are under
the same parent. Each game run records a player log and a `result.json`.
The Biobot Builder case and the callback checks run under
`tools/ColonyConduitTests` and `tools/ColonyActivityTests`.

On Linux, `review-hotfix-run` passed 37 checks with Frosty, Bionic,
Prehistoric and Aquatic enabled. Its five scenarios were
`mixed-pipe-trace-contact`, `dlc-fluid-readers`, `mixed-conduction-panel`,
`wild-wheezewort` and `windows-contact`. The last checks the game’s
contact calculations on both platforms. This run predates the plant
removal fix and the positive emergency refill assertions.

The Linux base-game run `review-real-settings` loaded Rephysicalized
first and ran with evaporation below boiling enabled and gas source
energy set to Real physics. It passed 29 checks and saved at frame 1589.
Both removal tests returned the expected oxygen and carbon dioxide.
The panel and trace tests passed. The existing cold and hot pipe tests
reached their predicted equilibrium temperatures within 0.001 K.

## Final package

The fixes are in `0609b5c`. One fixture needed a follow-up at `e9a71ed`.
On Windows under Proton and on the Linux Aquatic cluster the second
refill sometimes removed and credited zero oxygen. This conserved mass
but never exercised overflow. The test now checks the intake before the
second request. If the game finds no breathable oxygen, the duplicant
moves within the same chamber. The chamber gets no extra oxygen and
the withdrawal amount and acceptance bounds stay the same.

The Windows game under Proton passed all 45 checks in
`review-windows-final` and saved at frame 525. The original intake
offered vacuum. One cell away the chore found oxygen. For a request
of 0.5 kg, the tank gained 0.185012817 kg and the chamber lost
0.185012793 kg after overflow. The emergency refill test credited
exactly 0.25 kg when given 0.25 kg and the test restored the tank's
original supply. Frosty, Bionic, Prehistoric and Aquatic were active.

On Linux with all five gameplay packs, `review-all-five-repeat` passed
30 checks on the nine-world Aquatic cluster and saved at frame 355.
The initial intake again offered vacuum. The tank gained 0.165008545 kg
and the chamber lost 0.165008533 kg after overflow. The same package
passed both the zero receipt and the 0.25 kg emergency refill. The
Alveo Vera, Megafrond, plant removal and trace pipe checks also passed.
This world had the story code `1A`. The preceding run, with code `V9`,
failed two Megafrond checks. Both observations matter because the game
can choose different story traits for seed 147147.

The diagnostic run `review-megafrond-v9` reproduced the failure at
`AQU-C-147147-0-V9-J5XRH4Y1`. The room's right wall at relative cell
`(8,3)` was open at frame 3 and contained polluted water by frame 5.
Oxygen was already down to 3.986063 kg from 4 kg before the plant
appeared. The room could exchange both gases through that opening.
The follow-up test restores a missing wall after cleanup and checks
for a closed room before spawning either plant. It keeps the same
floor, walls, gas supplies, timing and mass tolerances.

The exact same coordinate in `review-megafrond-fixed` then passed all
32 checks. The test detected and closed one opening in the Megafrond
room and none in the Alveo Vera room. Oxygen stayed at 4.00000006 kg
and the Megafrond received 0.162000045 kg of the 0.162000010 kg removed.
The game saved at frame 355 and the DLC and owner checks passed. The
change is confined to test setup and the two additional seal checks.
The private ZIPs contain the gameplay fixes at `e9a71ed` and predate
that test-only change.

The host build passed 96 native tests, the managed suites including
253 save and message checks, and the Python suite with 646 passes and
four platform skips. See `artifacts/v1.16.0/review-build.log`.
The first Windows build overlapped the fixture commit. Its package
revision check correctly failed. The clean `windows-build` rerun on
`e9a71ed` passed 97 native tests under Wine, hook checks and packaging.
See `artifacts/acceptance/e9a71ed/runs/patch-review-final/summary.json`.
Only that step of the patch tier ran.

The Windows and manual ZIPs are on the private share under
`playtest/1.16.1-e9a71ed`. Use one installation at a time. The
Windows ZIP includes the [installer](windows-validation.md).
The package at `artifacts/v1.16.1/e9a71ed` is marked
`1.16.1-release-test`. The packager checked the game APIs for 744825,
763796, 764025, 764961, 766087 and 766861 on Linux and Windows.
Older assemblies still produce build warnings about framework references
to System.IO.Compression and System.Net.Http. All 12 comparisons found
zero API differences. All 63 manifest entries matched the ZIP. Running
the Windows installer in a disposable profile under PowerShell on Linux
produced a byte-identical installation. These checks leave the actual
Windows OS, earlier game builds in play and the full DLC matrix open.
