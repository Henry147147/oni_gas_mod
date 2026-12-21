using System;
using System.Linq;
using UnityEngine;

namespace MixedAtmospheres.Oni
{
    internal static partial class ColonyScenarios
    {
        private static GameObject? aquaticReaderCreature, bionicReader;
        private static System.Action? checkBionicRefill;
        private static void DlcFluidReaders(int frame)
        {
            if(Once(0,"DLC mixture query arena"))
            {
                // Pinned: this arena's minority oxygen sits in chlorine (about 60%
                // by moles), which predates the toxic gas limit (default 5%).
                PinColonySettings((SettingCatalog.ToxicLimit,1.0));
                aquaticReaderCreature=null;
                bionicReader=null;
                checkBionicRefill=null;
                Arena((x,y)=>x==4?(SimHashes.Unobtanium,20000f,300f):
                    x<4?(SimHashes.ChlorineGas,1f,300f):(SimHashes.Oxygen,1.2f,300f));
            }
            if(Once(6,"minority oxygen and gas-visible water"))
            {
                for(var y=0;y<Height;++y)for(var x=0;x<4;++x)
                    SimMessages.AddRemoveSubstance(Cell(x,y),SimHashes.Oxygen,CellEventLogger.Instance.OxygenModifierSimUpdate,.3f,300f,byte.MaxValue,0);
                for(var x=5;x<Width;++x)
                    SimMessages.AddRemoveSubstance(Cell(x,0),SimHashes.Water,CellEventLogger.Instance.OxygenModifierSimUpdate,400f,300f,byte.MaxValue,0);
            }
            if(Once(10,"aquatic pack creature"))
            {
                if(DlcManager.GetActiveDLCIds().Contains("DLC5_ID"))
                {
                    var prefab=Assets.GetPrefab(PufferFishConfig.ID);
                    if(prefab==null)throw new InvalidOperationException("Selected Aquatic content has no puffer fish prefab.");
                    aquaticReaderCreature=Util.KInstantiate(prefab,Grid.CellToPosCBC(Cell(6,0),Grid.SceneLayer.Creatures));
                    aquaticReaderCreature.SetActive(true);
                }
            }
            if(Once(16,"actual bionic refill and aquatic habitat queries"))
            {
                var cell=Cell(2,2);var expected=0f;var hidden=0;
                foreach(var offset in GasBreatherFromWorldProvider.DEFAULT_BREATHABLE_OFFSETS)
                {
                    var sample=Grid.OffsetCell(cell,offset);
                    if(!Grid.IsValidCell(sample)||!Grid.AreCellsInSameWorld(cell,sample))continue;
                    var shown=Grid.Element[sample].HasTag(GameTags.Breathable);
                    var owned=ColonyOwner.TryReadBreathingCell(sample,out var mass,out _);
                    if(owned&&mass>0&&!shown)++hidden;
                    if(owned?mass>0:shown)expected+=1f/GasBreatherFromWorldProvider.DEFAULT_BREATHABLE_OFFSETS.Length;
                }
                var minion=Components.LiveMinionIdentities.Items.FirstOrDefault();
                if(minion==null)throw new InvalidOperationException("Bionic query control needs a live minion brain.");
                var before=ColonyDlcFluidReaders.BionicSamples;
                var flags=AbsorbCellQuery.GetAbsorbOxygenFlags(cell,minion.GetComponent<MinionBrain>(),-1f,out var available,out var ratio,cell);
                Record("bionic refill scoring sees breathable minority oxygen",hidden>0&&expected>0&&available>0&&
                    BitConverter.SingleToInt32Bits(expected)==BitConverter.SingleToInt32Bits(ratio)&&
                    (flags&AbsorbCellQuery.AbsorbOxygenSafeCellFlags.IsBreathable)!=0&&ColonyDlcFluidReaders.BionicSamples>before,
                    $"hidden oxygen samples {hidden}, score {ratio:R}/{expected:R}, available {available:R}kg, flags {flags}");
                var water=Cell(6,0);var has=ColonyOwner.TryReadView(water,out var view);
                // The cell is two fifths liquid. Until 1.13.0 it was shown as its gas and this was the
                // hidden-liquid case; since the shown-phase decision of 2026-11-23 a resting liquid is
                // shown at any volume. Either way the habitat query must answer from the cell's physical
                // liquid fraction with the caller's threshold: yes at the game's 0.35, no at one half.
                Record("aquatic habitat reads the cell's physical liquid fraction",has&&
                    view.LiquidFraction>=.35f&&view.LiquidFraction<.5f&&Grid.IsSubstantialLiquid(water)&&
                    Grid.IsSubstantialLiquidUnsafe(water)&&!Grid.IsSubstantialLiquid(water,.5f),
                    $"shown {Grid.Element[water].id}, liquid fraction {view.LiquidFraction:R}, queries {ColonyDlcFluidReaders.AquaticReads}");
                if(DlcManager.GetActiveDLCIds().Contains("DLC5_ID"))
                {
                    // Puffer fish decide whether to flop using the liquid at their feet.
                    // Place the fish on the floor for both decisions so that swimming
                    // above it cannot skip the monitor's substantial-liquid check.
                    var fish = aquaticReaderCreature ?? throw new InvalidOperationException("The puffer fish did not spawn.");
                    fish.transform.SetPosition(Grid.CellToPosCBC(water, Grid.SceneLayer.Creatures));
                    var monitor = fish.GetSMI<FlopMonitor.Instance>();
                    var reads = ColonyDlcFluidReaders.AquaticReads;
                    var swimming = monitor != null && !monitor.ShouldBeginFlopping();
                    var queries = ColonyDlcFluidReaders.AquaticReads - reads;
                    fish.transform.SetPosition(Grid.CellToPosCBC(Cell(2, 0), Grid.SceneLayer.Creatures));
                    var dry = monitor != null && monitor.ShouldBeginFlopping();
                    Record("the puffer fish flops only outside the liquid mixture", swimming && queries > 0 && dry,
                        $"monitor present {monitor != null}, swimming {swimming}, liquid queries {queries}, flops on land {dry}");
                }
                if(aquaticReaderCreature!=null)Util.KDestroyGameObject(aquaticReaderCreature);
                if (!DlcManager.GetActiveDLCIds().Contains("DLC3_ID")) { Finish(); return; }
                bionicReader = new MinionStartingStats(BionicMinionConfig.MODEL, false)
                    .Deliver(Grid.CellToPosCBC(Cell(1, 0), Grid.SceneLayer.Move));
            }
            if (Once(20, "absorb minority oxygen into a bionic tank"))
            {
                // Plant removal during arena setup can leave Rephysicalized
                // oxygen refunds in flight. Settle them before sampling the
                // sealed chamber, without advancing time or the tank chore.
                if (RephysicalizedCompat.Installed)
                {
                    SpeedControlScreen.Instance.Pause(false);
                    try { ActivityFlush(); }
                    finally { SpeedControlScreen.Instance.Unpause(false); }
                }
                checkBionicRefill = BeginBionicRefill(bionicReader!);
            }
            if (Once(26, "check the bionic refill receipt"))
            {
                checkBionicRefill!();
                checkBionicRefill = BeginBionicOverflow(bionicReader!);
            }
            if (Once(34, "check overflow and an empty bionic tank"))
            {
                checkBionicRefill!();
                checkBionicRefill = null;
                CheckElectrobankHeat();
                CheckEmptyBionicTank(bionicReader!);
                bionicReader = null;
                LedgersClosed("bionic oxygen refill");
                Finish();
            }
        }

        // Hold fluid time fixed across both explosions. The only expected
        // change in either cell is the heat from its electrobank.
        private static void CheckElectrobankHeat()
        {
            SpeedControlScreen.Instance.Pause(false);
            try
            {
                var liquid = Cell(6, 0);
                SimMessages.AddRemoveSubstance(liquid, SimHashes.DirtyWater, CellEventLogger.Instance.OxygenModifierSimUpdate,
                    4f, 300f, byte.MaxValue, 0);
                ActivityFlush();
                Explode(Cell(1, 3), SimHashes.ChlorineGas, SimHashes.Oxygen);
                Explode(liquid, SimHashes.Water, SimHashes.DirtyWater);
            }
            finally { SpeedControlScreen.Instance.Unpause(false); }

            void Explode(int cell, SimHashes shown, SimHashes hidden)
            {
                var prefab = Assets.GetPrefab(DisposableElectrobankConfig.ID_METAL_ORE);
                var item = Util.KInstantiate(prefab, Grid.CellToPosCBC(cell, Grid.SceneLayer.Ore));
                item.SetActive(true);
                var bank = item.GetComponent<Electrobank>();
                var charge = bank.Charge;
                var before = ReadChamber();
                var visible = SpeciesMass(cell, shown);
                var minority = SpeciesMass(cell, hidden);
                var projection = Grid.Element[cell].id;
                bank.Explode();
                ActivityFlush();
                var after = ReadChamber();
                Record($"electrobank explosion heats the {shown} mixture without replacing it",
                    projection == shown && visible > 0 && minority > 0 && before.Frame == after.Frame &&
                    SpeciesMass(cell, shown) == visible && SpeciesMass(cell, hidden) == minority && after.Mass == before.Mass &&
                    charge > 0 && Math.Abs(after.U - before.U - charge) < 1e-6,
                    $"shown {projection}, {shown} {visible:R} to {SpeciesMass(cell, shown):R} kg, " +
                    $"{hidden} {minority:R} to {SpeciesMass(cell, hidden):R} kg, charge {charge:R} J, heat {after.U - before.U:R} J");

                StoredHeatRegion ReadChamber()
                {
                    // The region sampler needs the entire sealed room.
                    var xs = shown == SimHashes.Water ? Enumerable.Range(5, Width - 5) : Enumerable.Range(0, 4);
                    var cells = Enumerable.Range(0, Height).SelectMany(y => xs.Select(x => (uint)Cell(x, y))).ToArray();
                    var status = OniNativeColony.Status.Empty;
                    OniNativeColony.Check(OniNativeColony.CopyStatus(ref status));
                    var sample = new StoredHeatRegion { Size = 88, Version = 1 };
                    OniNativeColony.Check(StoredRegionEnergy(status.Session, status.CompletedFrames, cells, (uint)cells.Length, ref sample));
                    return sample;
                }
            }
        }

        private static double BionicChamber(SimHashes id) =>
            Enumerable.Range(0, 4).Sum(x => Enumerable.Range(0, Height).Sum(y => SpeciesMass(Cell(x, y), id)));

        // A second delivery can fill the tank while the request is in flight.
        // Let the actual refill callback send the excess back to the chamber.
        private static System.Action BeginBionicOverflow(GameObject duplicant)
        {
            var tank = duplicant.GetSMI<BionicOxygenTankMonitor.Instance>();
            const float request = .5f;
            // The previous draw can leave the duplicant's six intake cells
            // below the breathing threshold. Use the chamber's own oxygen.
            // No oxygen is added to the room between the two withdrawals.
            var start = Grid.PosToCell(duplicant);
            var range = BionicMassOxygenAbsorbChore.ABSORB_RANGE;
            var initial = BionicMassOxygenAbsorbChore.GetNearBreathableElement(start, range, out _);
            if (initial != SimHashes.Oxygen)
            {
                var source = Enumerable.Range(0, Height - 1).SelectMany(y => new[] { Cell(1, y), Cell(2, y) })
                    .FirstOrDefault(cell => BionicMassOxygenAbsorbChore.GetNearBreathableElement(cell, range, out _) == SimHashes.Oxygen);
                if (source == 0) throw new InvalidOperationException("No breathable oxygen remains for the overflow request.");
                Teleport(duplicant.GetComponent<MinionIdentity>(), source);
            }
            var intake = Grid.PosToCell(duplicant);
            var selected = BionicMassOxygenAbsorbChore.GetNearBreathableElement(intake, range, out var target);
            Record("the overflow draw has a breathable oxygen source",
                selected == SimHashes.Oxygen && ColonyOwner.TryReadBreathingCell(target, out var available, out _) && available > 0,
                $"previous intake {start} offered {initial}, new intake {intake} selected {selected} at {target}");
            var chore = new BionicMassOxygenAbsorbChore(tank.master, false);
            var oxygen = BionicChamber(SimHashes.Oxygen);
            var chlorine = BionicChamber(SimHashes.ChlorineGas);
            if (tank.SpaceAvailableInTank < request)
                throw new InvalidOperationException("The overflow check needs room before requesting the refill.");
            BionicMassOxygenAbsorbChore.AbsorbUpdate(chore.smi, request / BionicMassOxygenAbsorbChore.ABSORB_RATE);
            tank.AddGas(SimHashes.Oxygen, tank.SpaceAvailableInTank - .125f, 300f);
            var previous = tank.AvailableOxygen;
            var credited = 0f;
            void ObserveTank(GameObject item)
            {
                var current = tank.AvailableOxygen;
                if (current > previous) credited += current - previous;
                previous = current;
            }
            tank.storage.OnStorageChange += ObserveTank;
            return () =>
            {
                tank.storage.OnStorageChange -= ObserveTank;
                chore.Cancel("Bionic overflow check complete");
                var taken = oxygen - BionicChamber(SimHashes.Oxygen);
                var other = chlorine - BionicChamber(SimHashes.ChlorineGas);
                // At a nearly full tank the stored float has a 2^-16 kg spacing.
                Record("the bionic tank returns excess oxygen to the mixture once",
                    credited > 0 && credited < request && Math.Abs(taken - credited) <= 1.0 / 65536 && Math.Abs(other) < 1e-6,
                    $"requested {request:R} kg, tank gained {credited:R} kg, chamber lost {taken:R} kg oxygen and {other:R} kg chlorine");
            };
        }

        // A competing draw may take all the requested oxygen. Deliver a zero
        // receipt and then a real portion of the tank's former contents, with
        // no breathing or simulation tick between measurements.
        private static void CheckEmptyBionicTank(GameObject duplicant)
        {
            var tank = duplicant.GetSMI<BionicOxygenTankMonitor.Instance>();
            var chore = new BionicMassOxygenAbsorbChore(tank.master, true);
            var initial = tank.AvailableOxygen;
            tank.storage.ConsumeAndGetDisease(GameTags.Breathable, .25f, out var portion, out var germs,
                out var temperature, out var element);
            tank.storage.ConsumeAndGetDisease(GameTags.Breathable, tank.AvailableOxygen, out var rest,
                out var restGerms, out var restTemperature, out var restElement);
            var breath = Db.Get().Amounts.Breath.Lookup(duplicant);
            var reserve = breath.value;
            var empty = tank.AvailableOxygen;
            var receipt = new Sim.MassConsumedCallback
            {
                elemIdx = (ushort)ElementLoader.FindElementByHash(element).idx, diseaseIdx = byte.MaxValue
            };
            chore.smi.OnSimConsume(receipt, .2f);
            Record("an empty bionic tank gains no oxygen from a zero receipt",
                empty == 0 && tank.AvailableOxygen == 0 && breath.value == reserve,
                $"tank {empty:R} to {tank.AvailableOxygen:R} kg, breath {reserve:R} to {breath.value:R}");
            receipt.mass = portion;
            receipt.temperature = temperature;
            receipt.diseaseIdx = germs.idx;
            receipt.diseaseCount = germs.count;
            chore.smi.OnSimConsume(receipt, .2f);
            Record("a critical refill restores breathing with only the delivered oxygen",
                portion > 0 && tank.AvailableOxygen == portion && tank.HasOxygen() && breath.value == reserve,
                $"receipt {portion:R} kg, tank {tank.AvailableOxygen:R} kg, breath {reserve:R} to {breath.value:R}");
            tank.AddGas(restElement, rest, restTemperature, restGerms.idx, restGerms.count);
            Record("the bionic keeps its original supply after the emergency check", tank.AvailableOxygen == initial,
                $"tank {initial:R} to {tank.AvailableOxygen:R} kg");
            chore.Cancel("Empty bionic tank check complete");
        }

        // Run one update of the game's real refill chore. The bionic keeps
        // breathing from its tank, so observe the credit at the storage change.
        private static System.Action BeginBionicRefill(GameObject duplicant)
        {
            var tank = duplicant.GetSMI<BionicOxygenTankMonitor.Instance>()
                ?? throw new InvalidOperationException("The bionic duplicant has no oxygen tank monitor.");
            tank.storage.ConsumeIgnoringDisease(GameTags.Breathable, 5f);
            const float dt = .2f;
            var requested = dt * BionicMassOxygenAbsorbChore.ABSORB_RATE;
            if (!BionicOxygenTankMonitor.AreOxygenLevelsSafe(tank) || tank.SpaceAvailableInTank < requested)
                throw new InvalidOperationException("The bionic tank needs room for one noncritical refill.");
            var element = BionicMassOxygenAbsorbChore.GetNearBreathableElement(Grid.PosToCell(duplicant),
                BionicMassOxygenAbsorbChore.ABSORB_RANGE, out var cell);
            Record("the bionic intake finds oxygen under the chlorine projection",
                element == SimHashes.Oxygen && Grid.Element[cell].id == SimHashes.ChlorineGas,
                $"cell {cell}, shown {Grid.Element[cell].id}, selected {element}");

            var oxygen = BionicChamber(SimHashes.Oxygen);
            var chlorine = BionicChamber(SimHashes.ChlorineGas);
            var chore = new BionicMassOxygenAbsorbChore(tank.master, false);
            var previous = tank.storage.GetMassAvailable(SimHashes.Oxygen);
            float before = 0, after = 0;
            var credits = 0;
            void ObserveTank(GameObject item)
            {
                var current = tank.storage.GetMassAvailable(SimHashes.Oxygen);
                if (current > previous) { ++credits; before = previous; after = current; }
                previous = current;
            }
            tank.storage.OnStorageChange += ObserveTank;
            BionicMassOxygenAbsorbChore.AbsorbUpdate(chore.smi, dt);
            return () =>
            {
                tank.storage.OnStorageChange -= ObserveTank;
                chore.Cancel("Bionic refill check complete");
                var taken = oxygen - BionicChamber(SimHashes.Oxygen);
                var other = chlorine - BionicChamber(SimHashes.ChlorineGas);
                Record("the bionic tank receives the oxygen removed from the mixture once",
                    Math.Abs(taken - requested) < 1e-6 && Math.Abs(other) < 1e-6 && credits == 1 &&
                    BitConverter.SingleToInt32Bits(after) == BitConverter.SingleToInt32Bits(before + requested),
                    $"requested {requested:R} kg, removed {taken:R} kg oxygen and {other:R} kg chlorine, tank {before:R} to {after:R} kg in {credits} credits");
            };
        }
    }
}
