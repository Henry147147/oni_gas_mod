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
