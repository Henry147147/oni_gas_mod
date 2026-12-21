using System;
using System.Reflection;
using HarmonyLib;

namespace MixedAtmospheres.Oni
{
    // The colony owner's save barrier (docs/colony-owner.md#saves). The owner
    // steps on its own thread one frame ahead of what the game has seen, so at
    // a save its last completed frame has receipts the game has not received
    // (consumer and breath mass, emitter callbacks, byproducts, pipe outcomes).
    // Before ONI opens or writes anything, the barrier waits for the worker and
    // publishes that frame through ONI's own zero-time sim step, so every
    // callback is dispatched by the game's normal code before the native
    // section is captured. Nothing advances while the synchronous save runs.
    // A save requested inside an unfinished Game.StepTheSim is deferred through
    // the game's delayed-save entry instead.
    internal static class ColonySaveBarrier
    {
        private static int stepping;
        private static readonly MethodInfo SimTick = AccessTools.Method(typeof(Game), "UnsafeSim200ms") ??
            throw new MissingMethodException(nameof(Game), "UnsafeSim200ms");
        private static readonly MethodInfo Publish = AccessTools.Method(typeof(Game), "StepTheSim") ??
            throw new MissingMethodException(nameof(Game), "StepTheSim");
        internal static int Settled { get; private set; } // barriers that had to publish a pending frame
        internal static int Deferred { get; private set; }
        internal static int BodyHeatChecks { get; private set; }
        internal static int NativePublications { get; private set; }
        internal static long ReceiptsAtSave { get; private set; }
        internal static long ByproductBatchesAtSave { get; private set; }
        internal static ulong LastSettledFrame { get; private set; }
        internal static ulong LastSettledSession { get; private set; }
        internal static void Reset() { Settled = Deferred = BodyHeatChecks = NativePublications = 0; ReceiptsAtSave = ByproductBatchesAtSave = 0; LastSettledFrame = LastSettledSession = 0; LastSynchronization = ""; thermalRetries = 0; }
        internal static object Report() => new { Settled, Deferred, ReceiptsAtSave, ByproductBatchesAtSave, BodyHeatChecks, NativePublications, LastSettledFrame, LastSettledSession, LastSynchronization, ReceiptPump=ColonyOwner.ReceiptPumpReport() };

        // Inside a barrier the readers follow the owner's latest frame; its end
        // pins them there (ColonyReaderPin, docs/colony-owner.md#overlapped-pacing).
        internal static void EnterStep() => ++stepping;
        // The game time of the sim step in progress; zero-time steps (saves,
        // restores, startup) are never budgeted.
        internal static float StepSeconds { get; set; }
        // The game's sim steps with positive time so far: each is followed by one
        // round of the game's 200 ms components, spread over the next sub ticks.
        internal static long PositiveSteps { get; set; }
        internal static bool CanRunLifecycle=>stepping==0;
        internal static void ExitStep() { if (stepping > 0) --stepping; }

        // SaveLoader.Save(string, bool, bool) entry. False: deferred.
        internal static bool BeforeFileSave(string filename, bool isAutoSave, bool updateSavePointer)
        {
            if (!ColonyOwner.Active) return true;
            if (stepping > 0||ColonyClusterRetirement.Pending)
            {
                ++Deferred;
                Game.Instance.StartDelayedSave(filename, isAutoSave, updateSavePointer);
                return false;
            }
            _ = Settle();
            if(ColonyOwnedStorage.RetirementsPending)
            {
                // Unity runs deferred object destruction at the end of its
                // frame. A synchronous save cannot manufacture that lifecycle
                // boundary; let the ordinary delayed-save entry retry it.
                ++Deferred;Game.Instance.StartDelayedSave(filename,isAutoSave,updateSavePointer);return false;
            }
            // A stored-biology tick leaves its thermal projection to the leased
            // publisher. A carrier still awaiting native registration, or a
            // BUSY lease, is admitted by the zero-time native frame each later
            // barrier posts: retry through the delayed-save entry, at most
            // ThermalSaveRetries times. The save point then reports the
            // unfinished endpoint instead of deferring forever.
            if(thermalRetries<ThermalSaveRetries&&ColonyOwnedStorage.ThermalPublicationPending())
            {
                ++thermalRetries;++Deferred;Game.Instance.StartDelayedSave(filename,isAutoSave,updateSavePointer);return false;
            }
            thermalRetries=0;
            return true;
        }
        internal const int ThermalSaveRetries=16;
        private static int thermalRetries;

        // Quiescent: worker idle, every receipt delivered, owner running.
        internal static bool Quiescent(out OniNativeColony.Status status)
        {
            OniNativeColony.Check(OniNativeColony.Wait());
            status = OniNativeColony.Status.Empty;
            OniNativeColony.Check(OniNativeColony.CopyStatus(ref status));
            return status.ReceiptsPending == 0 && OniNativeColony.Busy() == 0;
        }

        // The first tuple field is the native initialization session, the
        // second its posted interval prefix. Hook entries cannot supply this
        // boundary: NextFrame counts intervals, EndFrame counts entire batches.
        private static (ulong Session, ulong Posted) NativeFrames()
        { var reading = ColonyNativeFrames.Capture(); return (reading.Session, reading.Posted); }
        internal static string LastSynchronization { get; private set; } = "";
        // Complete exactly the currently posted prefix and Step's publication
        // tail, without submitting a frame or dispatching any callback. A caller
        // which posted a zero-time frame must observe its prefix advance in the
        // same native session; unposted declarations stay queued.
        internal static (ulong Session, ulong Posted) NativeFrameCounters() => NativeFrames();
        internal static (ulong Session, ulong Posted) WaitNativeFrameAfter((ulong Session, ulong Posted) before, int timeoutMilliseconds = 10000)
        {
            var frames = ColonyNativeFrames.Complete(timeoutMilliseconds);
            if(frames.Session!=before.Session || frames.Posted<=before.Posted)
                throw new InvalidOperationException($"ONI's expected native frame was not posted in its original session (session/prefix {before.Session}/{before.Posted} -> {frames.Session}/{frames.Posted}).");
            return (frames.Session,frames.Posted);
        }

        // Loaded prefabs can have queued chunk-data messages, and their
        // registration callbacks can queue another batch during publication.
        // Process both before exact storage starts observing those bodies.
        // Every step is zero-time and pipe updates stay held while bindings
        // are pending. A stable declaration epoch proves no callback left a
        // further chunk-data batch behind the completed native frame.
        internal static void SettleNativeStartupMessages()
        {
            using var receiptPumpSuspension=ColonyOwner.SuspendReceiptPump();
            using var follow=ColonyReaderPin.FollowOwner();
            if(stepping!=0)throw new InvalidOperationException("Native storage startup cannot settle inside an unfinished simulation step.");
            if(!Quiescent(out var initial)||initial.State!=1)throw new InvalidOperationException("Native storage startup requires a healthy quiescent owner.");
            for(var round=0;round<64;++round)
            {
                var declarations=ColonyOwnedStorage.NativeDataDeclarations;
                var before=NativeFrames();
                SimTick.Invoke(Game.Instance,new object[]{0f});
                _=WaitNativeFrameAfter(before);
                Publish.Invoke(Game.Instance,new object[]{0f});++NativePublications;
                if(declarations==ColonyOwnedStorage.NativeDataDeclarations)
                {
                    if(!Quiescent(out var status)||status.State!=1||status.Session!=initial.Session||status.CompletedFrames!=initial.CompletedFrames)
                        throw new InvalidOperationException("Native storage startup changed its owner boundary or did not leave it quiescent.");
                    UnityEngine.Debug.Log($"[Mixed Atmospheres] Exact storage startup messages settled in {round+1} zero-time native frames at owner frame {status.CompletedFrames}.");
                    return;
                }
            }
            throw new InvalidOperationException("Native prefab chunk-data messages did not settle before exact storage binding.");
        }

        // Returns the settled owner frame.
        internal static ulong Settle()
        {
            using var receiptPumpSuspension=ColonyOwner.SuspendReceiptPump();
            using var follow=ColonyReaderPin.FollowOwner();
            if (stepping > 0) throw new InvalidOperationException("A colony save cannot settle inside an unfinished simulation step.");
            ColonySavedParticles.RestorePending();
            ColonyPipeSave.TryRestore();
            if (ColonyPipeRuntime.Active) ColonyConduitsSchedule.FlushTopology();
            Quiescent(out var entry);
            if (entry.State != 1) throw new InvalidOperationException("A faulted colony owner cannot be saved: " + entry.Error);
            ColonyActivity.Refresh();
            var before = NativeFrames(); var timer = System.Diagnostics.Stopwatch.StartNew();
            // Zero time: no owner frame is submitted and no native physics
            // advances; the game dispatches the owner's completed frame.
            SimTick.Invoke(Game.Instance, new object[] { 0f });
            var after = NativeFrames(); var waited = WaitNativeFrameAfter(before);
            LastSynchronization = $"native session/posted prefix before {before.Session}/{before.Posted}, after zero tick {after.Session}/{after.Posted}, completed {waited.Session}/{waited.Posted} in {timer.Elapsed.TotalMilliseconds:F1} ms";
            UnityEngine.Debug.Log("[Mixed Atmospheres] save barrier: " + LastSynchronization);
            // A save holds no byproduct batch (docs/colony-owner.md#byproduct-batches):
            // once no positive frame can still reach the owner (an earlier one
            // may have been handed over during that wait), each pending batch
            // becomes a receipt of the settled frame, and debris below.
            var released = ReleaseByproductBatches();
            var pending = entry.ReceiptsPending + released;
            // UnsafeSim200ms publishes while its newly posted native frame
            // can still be running. After waiting for completion, publish
            // again even when the owner has no receipts: native body work and
            // element chunks have their own GameData/callback publication.
            Publish.Invoke(Game.Instance, new object[] { 0f }); ++NativePublications;
            for (var round = 0; round < 64 && !Quiescent(out var _); ++round)
            { Publish.Invoke(Game.Instance, new object[] { 0f }); ++NativePublications; }
            if (!Quiescent(out var status) || PendingByproductBatches() != 0)
                throw new InvalidOperationException($"The colony owner did not settle before saving: {status.ReceiptsPending} receipts and {PendingByproductBatches()} byproduct batches pending, busy {OniNativeColony.Busy()}.");
            ReceiptsAtSave += (long)pending; ByproductBatchesAtSave += released; ++Settled; settledForSave = true;
            // Validation: pipe contact work the native sim applies to bodies
            // one step later must be published before the capture.
            if(ColonyPipeRuntime.Active)SettlePipeBodyHeat(ref status);
            if (ColonyRuntimeValidation.Settings != null && ColonyPipeRuntime.Active) ++BodyHeatChecks;
            return Record(status);
        }
        private static void SettlePipeBodyHeat(ref OniNativeColony.Status status)
        {
            using var receiptPumpSuspension=ColonyOwner.SuspendReceiptPump();
            var session=status.Session;var frame=status.CompletedFrames;
            for(var round=0;;++round)
            {
                var mismatch=ColonyPipeContactHeat.BodyHeatMismatch();if(mismatch==null)return;
                if(round==64)throw new InvalidOperationException("Pipe body heat is still pending after 64 zero-time publication frames: "+mismatch);
                // A contact can be queued behind the native buffer just
                // published. Flush that work and its following publication,
                // retaining the original body-heat check and fluid boundary.
                var before=NativeFrames();SimTick.Invoke(Game.Instance,new object[]{0f});
                _=WaitNativeFrameAfter(before);Publish.Invoke(Game.Instance,new object[]{0f});++NativePublications;
                for(var pending=0;pending<64&&!Quiescent(out _);++pending)
                {Publish.Invoke(Game.Instance,new object[]{0f});++NativePublications;}
                if(!Quiescent(out status)||status.State!=1||status.Session!=session||status.CompletedFrames!=frame)
                    throw new InvalidOperationException("Pipe body heat settlement changed its fluid boundary or left the owner nonquiescent.");
            }
        }
        // A world is about to disappear. Settle native work first, then drain
        // follow-up owner inputs and precise outcomes at the SAME fluid time.
        // Only lifecycle adapters call this; ordinary saves retain their
        // existing queued-input checkpoint semantics.
        internal static ulong FlushInputs()
        {
            using var receiptPumpSuspension=ColonyOwner.SuspendReceiptPump();
            using var follow=ColonyReaderPin.FollowOwner();
            if(OniNativeColony.InputFlushVersion()!=2)
                throw new NotSupportedException("World teardown requires matching native input-boundary support.");
            _=Settle();settledForSave=false;
            for(var round=0;round<64;++round)
            {
                OniNativeColony.Check(OniNativeColony.FlushInputs(out var submitted,out var deferred));
                // Some heat edits need flow or cooling before the target can accept
                // them. Another zero-time tick cannot help. Only leave retries that
                // native code actually attempted, after publishing all other work.
                if(submitted==deferred && Quiescent(out var status) &&
                    (deferred==0 || round>0 && OniNativeColony.DeferredHeatOnly()==deferred))
                    return Record(status);
                ColonyOwner.InvalidateLifecycleReadings();
                // Install the edited owner's vacuum/mass in native buffers as
                // well as managed Grid. Otherwise cleanup could refund an old
                // scalar shadow after its complete mixture had already left.
                var before=NativeFrames();
                SimTick.Invoke(Game.Instance,new object[]{0f});
                _=WaitNativeFrameAfter(before);
                Publish.Invoke(Game.Instance,new object[]{0f});++NativePublications;
            }
            throw new InvalidOperationException("World teardown could not settle all owner inputs and callbacks without advancing time.");
        }
        // Sim.Save: reuse this save's barrier when it ran at the file entry
        // (nothing has advanced since); any other entry settles here.
        internal static ulong ForCapture()
        {
            if(ColonyClusterRetirement.Pending)throw new InvalidOperationException("Finish rocket cleanup before capturing this colony.");
            if (!settledForSave) return Settle();
            if (!Quiescent(out var status) || PendingByproductBatches() != 0) throw new InvalidOperationException("The colony owner advanced after its save barrier.");
            return Record(status);
        }
        private static bool settledForSave;
        private static uint ReleaseByproductBatches()
        {
            if (OniNativeColony.ByproductBatchVersion() != 1)
                throw new NotSupportedException("The colony save barrier requires matching native byproduct batches.");
            OniNativeColony.Check(OniNativeColony.ReleaseByproducts(out var released));
            return released;
        }
        internal static uint PendingByproductBatches()
        { OniNativeColony.Check(OniNativeColony.CopyByproductBatches(null, 0, out var count)); return count; }
        internal static void SaveFinished() => settledForSave = false;
        private static ulong Record(OniNativeColony.Status status)
        {
            if (status.State != 1) throw new InvalidOperationException("A faulted colony owner cannot be saved: " + status.Error);
            LastSettledFrame = status.CompletedFrames; LastSettledSession = status.Session;
            return status.CompletedFrames;
        }
    }

    [HarmonyPatch(typeof(SaveLoader), nameof(SaveLoader.Save), new[] { typeof(string), typeof(bool), typeof(bool) })]
    internal static class ColonySaveBarrierPatch
    {
        private static bool Prefix(string __0, bool __1, bool __2, ref string __result)
        {
            if (ColonySaveBarrier.BeforeFileSave(__0, __1, __2)) return true;
            __result = __0; return false;
        }
        private static Exception? Finalizer(Exception? __exception) { ColonySaveBarrier.SaveFinished(); return ColonyFault.Pass(__exception); }
    }

    [HarmonyPatch(typeof(Game), "StepTheSim")]
    internal static class ColonySaveStepPatch
    {
        private static void Prefix(float __0, out bool __state)
        {
            __state = false;
            try
            {
                ColonyPipeSave.TryRestore();
                ColonySaveBarrier.StepSeconds = __0;
                if (__0 > 0) ++ColonySaveBarrier.PositiveSteps;
                ColonySaveBarrier.EnterStep();
                __state = true;
                ColonyFault.Inject("sim-step");
            }
            catch (Exception error) when (ColonyOwner.Active)
            {
                // ONI still needs StepTheSim to run and return its game-data pointer.
                ColonyFault.Raise("game sim step", error);
            }
        }
        // The last net: any exception escaping the game's sim step while the
        // owner runs faults it (ColonyFault) instead of stopping every step.
        private static Exception? Finalizer(Exception? __exception, bool __state)
        {
            if (__state) ColonySaveBarrier.ExitStep();
            return __exception != null && ColonyOwner.Active ? ColonyFault.Contain(__exception, "game sim step") : ColonyFault.Pass(__exception);
        }
    }
}
