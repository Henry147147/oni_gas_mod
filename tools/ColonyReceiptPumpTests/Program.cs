using MixedAtmospheres.Oni;
using R=MixedAtmospheres.Oni.OniNativeColony.Receipt;
internal static class Program
{
 static int checks;
 static void Check(bool ok,string reason){++checks;if(!ok)throw new Exception("Check "+checks+": "+reason);}
 static R[] Records(int n,ulong first=1,ulong frame=18)=>Enumerable.Range(0,n).Select(i=>new R{Sequence=first+(ulong)i,CompletedFrame=frame,Kind=OniNativeColony.Byproduct,Callback=812+i,NativeIndex=(uint)(i%79),PublicCell=(uint)(100+i),MassKg=BitConverter.Int32BitsToSingle(0x3c800000+i),TemperatureK=BitConverter.Int32BitsToSingle(0x43960000+i),Disease=(uint)(i%3),DiseaseCount=i*7}).ToArray();
 static byte[] Wire(IEnumerable<R> values){using var stream=new MemoryStream();using var w=new BinaryWriter(stream);foreach(var r in values){w.Write(r.Sequence);w.Write(r.CompletedFrame);w.Write(r.Callback);w.Write(r.Kind);w.Write(r.NativeIndex);w.Write(r.PublicCell);w.Write(r.MassKg);w.Write(r.TemperatureK);w.Write(r.Disease);w.Write(r.DiseaseCount);}return stream.ToArray();}
 static void Prime(int count=20)
 {
  TestRuntime.Reset();ColonySaveBarrier.StepSeconds=.2f;OniNativeColony.Current.CompletedFrames=17;ColonyOwner.CommitTestPublication(17,1);
  OniNativeColony.Current.CompletedFrames=18;OniNativeColony.Pending.AddRange(Records(count));UnityEngine.Time.frameCount=2;ColonyOwner.CommitTestPublication(18,2);
  Check(ColonyOwner.TestState.Armed&&ColonyOwner.TestState.ObservedThrough==(ulong)Math.Min(count,4096),"publication did not fence observed prefix");
 }
 static void Pump(int frame){UnityEngine.Time.frameCount=frame;ColonyOwner.PumpDeferredByproducts();}
 static void NoAdvance(int steps=0,int zero=0){Check(Game.StepCalls==steps&&Game.PositiveCalls==0&&Game.ZeroCalls==zero&&OniNativeColony.Current.CompletedFrames==18,"pump advanced or posted a native frame");Check(ColonySaveBarrier.CanRunLifecycle,"pump leaked critical step");}
 static void StateControls()
 {
  var state=new ColonyReceiptPumpState();var bootstrap=state.Suspend();state.Published(1,17,100,1);Check(state.Suspended,"first publication cleared an explicit settlement scope");bootstrap.Dispose();Check(!state.Armed,"load frame armed pump");state.Published(1,17,120,2);Check(!state.Armed,"same-frame flush armed pump");state.Published(1,18,150,3);Check(state.Armed,"positive publication did not arm");
  Check(!state.TryPump(3,out _),"publication frame allowed pump");Check(state.TryPump(4,out var lease),"idle frame refused lease");Check(!state.TryEnter(out _),"normal reentry acquired shared gate");lease.Dispose();Check(!state.TryPump(4,out _),"duplicate idle-frame budget");
  var outer=state.Suspend();var child=state.Suspend();outer.Dispose();Check(state.Suspended&&!state.TryPump(5,out _),"suspension out-of-order cleanup");child.Dispose();Check(!state.Suspended,"nested suspension leaked");
  Check(state.TryEnter(out var old),"old lease");var stale=state.Suspend();state.Reset();Check(state.TryEnter(out var fresh),"fresh lease");old.Dispose();stale.Dispose();Check(state.Current(fresh)&&!state.Suspended,"stale disposal corrupted new session");fresh.Dispose();
  state.Published(2,3,40,6);Check(!state.Armed&&state.Session==2&&state.ObservedThrough==40,"new session inherited old publication");
  for(var i=0;i<100;i++){Check(state.TryEnter(out var token),"gate warmup");token.Dispose();}
#if !GAME_MONO
  var before=GC.GetAllocatedBytesForCurrentThread();for(var i=0;i<100000;i++){if(!state.TryEnter(out var token))throw new Exception();token.Dispose();}
  Check(GC.GetAllocatedBytesForCurrentThread()==before,"delivery gate allocated");
#endif
 }
 static void PrefixControls()
 {
  Prime();var expected=Records(20);var before=Wire(OniNativeColony.Pending);Pump(2);Check(Wire(OniNativeColony.Pending).SequenceEqual(before),"same Unity frame consumed receipts");
  Pump(3);Check(OniNativeColony.Acks.Last()==6&&OniNativeColony.Pending.Count==14,"idle2ms prefix differs");var first=Wire(OniNativeColony.Pending);Pump(3);Check(Wire(OniNativeColony.Pending).SequenceEqual(first),"second LateUpdate doubled budget");
  for(var frame=4;OniNativeColony.Pending.Count>0;++frame)Pump(frame);
  Check(TestRuntime.Dispatches.SequenceEqual(expected.Select(r=>r.Sequence))&&Wire(TestRuntime.Spawned).SequenceEqual(Wire(expected)),"pump duplicate/lost/reordered dispatch or payload bits");NoAdvance();Check(ColonyOwner.TestState.Delivered==17,"idle delivered count includes normal publication");
  Prime();OniNativeColony.Pending.AddRange(Records(1,21,18));for(var frame=3;frame<15;++frame)Pump(frame);
  Check(OniNativeColony.Pending.Count==1&&OniNativeColony.Pending[0].Sequence==21,"new same-frame enqueue crossed observed-sequence fence");NoAdvance();
  Prime();OniNativeColony.Pending[0]=Records(1,4,19)[0];var all=Wire(OniNativeColony.Pending);Pump(3);Check(Wire(OniNativeColony.Pending).SequenceEqual(all),"future-frame prefix consumed");NoAdvance();
  foreach(var kind in new[]{OniNativeColony.Extract,OniNativeColony.Consumer,OniNativeColony.Pipe,7u,42u}){
   Prime();var head=OniNativeColony.Pending[0];head.Kind=kind;OniNativeColony.Pending[0]=head;all=Wire(OniNativeColony.Pending);var acks=OniNativeColony.Acks.Count;Pump(3);Check(Wire(OniNativeColony.Pending).SequenceEqual(all)&&OniNativeColony.Acks.Count==acks,"nonbyproduct prefix consumed");NoAdvance();
  }
  foreach(var outcome in new[]{1,2,3}){
   Prime();TestRuntime.Outcomes[5]=outcome;Pump(3);Check(OniNativeColony.Acks.Last()==4&&OniNativeColony.Pending[0].Sequence==5&&TestRuntime.Outcomes[5]==outcome,"job/precise/moving tail was consumed");NoAdvance();
  }
  Prime();var invalid=OniNativeColony.Pending[0];invalid.Callback=0;OniNativeColony.Pending[0]=invalid;all=Wire(OniNativeColony.Pending);Pump(3);Check(Wire(OniNativeColony.Pending).SequenceEqual(all),"unhandled element receipt was acknowledged");
  Prime(5000);all=Wire(OniNativeColony.Pending);Pump(3);Check(OniNativeColony.Pending.Count==904&&Wire(OniNativeColony.Pending).SequenceEqual(all),"buffer-capacity tail was treated as observed");NoAdvance();
 }
 static void GuardControls()
 {
  var guards=new Action[]{()=>ColonyOwner.Active=false,()=>ColonyLoadRefusal.Refused=true,()=>Game.Started=false,()=>SpeedControlScreen.Instance.IsPaused=true,()=>UnityEngine.Time.timeScale=0,()=>ColonyOwnerPausedResave.Holding=true,()=>ColonyContinuationProbe.Holding=true,()=>ColonyCallbackRequests.Pending=true,()=>ColonySavedParticles.Pending=true,()=>ColonyPipeSave.Pending=true,()=>ColonyPipeRuntime.NativeBindingsPending=true,()=>ColonyPipeCultureState.NeedsReadyBarrier=true,()=>ColonyClusterRetirement.Pending=true};
  foreach(var guard in guards){Prime();guard();var before=Wire(OniNativeColony.Pending);var reads=TestRuntime.RawReads;Pump(3);Check(Wire(OniNativeColony.Pending).SequenceEqual(before)&&TestRuntime.RawReads==reads,"load/pause/session/lifecycle guard failed");NoAdvance();}
  Prime();ColonyContinuationProbe.Holding=true;var captured=Wire(OniNativeColony.Pending);var captureAcks=OniNativeColony.Acks.ToArray();Pump(3);Pump(4);Check(Wire(OniNativeColony.Pending).SequenceEqual(captured)&&OniNativeColony.Acks.SequenceEqual(captureAcks),"continuation checkpoint boundary consumed pending receipts");ColonyContinuationProbe.Holding=false;Pump(5);Check(OniNativeColony.Acks.Last()==6&&OniNativeColony.Pending[0].Sequence==7,"pump did not resume after continuation capture");NoAdvance();
  Prime();using(var suspend=ColonyOwner.SuspendReceiptPump()){var before=Wire(OniNativeColony.Pending);Pump(3);Check(Wire(OniNativeColony.Pending).SequenceEqual(before),"settlement suspension failed");}Pump(4);Check(OniNativeColony.Acks.Last()==6,"settlement suspension leaked");
  Prime();ColonySaveBarrier.EnterStep();try{Pump(3);Check(OniNativeColony.Acks.Last()==3,"unfinished step allowed pump");}finally{ColonySaveBarrier.ExitStep();}NoAdvance();
  TestRuntime.Reset();ColonySaveBarrier.StepSeconds=.2f;ColonyOwner.CommitTestPublication(17,1);OniNativeColony.Current.CompletedFrames=18;OniNativeColony.Pending.AddRange(Records(20));TestRuntime.PublicationFails=true;ColonyOwner.CommitTestPublication(18,2);Pump(3);Check(OniNativeColony.Pending.Count==17&&!ColonyOwner.TestState.Armed,"failed publication advanced receipt fence");
 }
 static void ReentryControls()
 {
  Prime();TestRuntime.DispatchAction=()=>{TestRuntime.DispatchAction=null;ColonyOwner.PumpDeferredByproducts();_ = ColonyOwner.DeliverReceipts(new OwnedGameDataSnapshot());};var copies=TestRuntime.Copies;Pump(3);Check(OniNativeColony.Acks.Last()==6&&TestRuntime.Copies==copies+1,"reentrant pump/normal delivery copied or duplicated shared prefix");NoAdvance();
  Prime();UnityEngine.Time.frameCount=3;ColonySaveBarrier.StepSeconds=.2f;var normalCopies=TestRuntime.Copies;TestRuntime.DispatchAction=()=>{TestRuntime.DispatchAction=null;ColonyOwner.PumpDeferredByproducts();};_ = ColonyOwner.DeliverReceipts(new OwnedGameDataSnapshot());Check(OniNativeColony.Acks.Last()==6&&TestRuntime.Copies==normalCopies+1,"normal delivery allowed reentrant pump");NoAdvance();
  Prime();TestRuntime.DispatchAction=()=>{TestRuntime.DispatchAction=null;Game.Instance.StepTheSim(0);};copies=TestRuntime.Copies;Pump(3);Check(OniNativeColony.Acks.Last()==4&&TestRuntime.Copies==copies+1,"reentrant managed publication did not stop idle transaction");NoAdvance(1);
  Prime();TestRuntime.DispatchAction=()=>{TestRuntime.DispatchAction=null;Check(!ColonySaveBarrier.BeforeFileSave("save",false,true),"save inside Spawn wasn't deferred");};Pump(3);Check(Game.DelayedSaves==1&&OniNativeColony.Acks.Last()==6,"deferred save broke receipt prefix");NoAdvance();Check(ColonySaveBarrier.BeforeFileSave("save",false,true)&&OniNativeColony.Pending.Count==0,"deferred save failed to drain full ordinary barrier");Check(Game.PositiveCalls==0&&ColonySaveBarrier.ForCapture()==18,"save advanced clock");ColonySaveBarrier.SaveFinished();
  Prime();TestRuntime.DispatchAction=()=>{TestRuntime.DispatchAction=null;OniNativeColony.Pending.AddRange(Records(1,21));};Pump(3);Check(OniNativeColony.Pending.Last().Sequence==21&&OniNativeColony.Acks.Last()==6,"native append disturbed ordered prefix");
  Prime();var replacement=Records(4,1,1);TestRuntime.DispatchAction=()=>{TestRuntime.DispatchAction=null;ColonyOwner.ResetReceiptPump();OniNativeColony.Current.Session=2;OniNativeColony.Pending.Clear();OniNativeColony.Pending.AddRange(replacement);};var acks=OniNativeColony.Acks.Count;Pump(3);Check(OniNativeColony.Acks.Count==acks&&Wire(OniNativeColony.Pending).SequenceEqual(Wire(replacement))&&!ColonyFault.Faulted,"reset after Spawn acknowledged/faulted a new session");Check(ColonySaveBarrier.CanRunLifecycle,"reset leaked critical scope");Check(ColonyFrameLog.Ticks>=1000&&ColonyOwner.TestState.TotalTicks==0,"reset dropped global pump timing or mutated new-session timing");
 }
 static void FaultControls()
 {
  foreach(var phase in new[]{"status","copy","outcome","dispatch","ack"}){
   Prime();var before=Wire(OniNativeColony.Pending);var acks=OniNativeColony.Acks.Count;TestRuntime.FailAt=phase;Pump(3);Check(ColonyFault.Faulted&&OniNativeColony.Acks.Count==acks&&Wire(OniNativeColony.Pending).SequenceEqual(before),"fault before Ack changed custody: "+phase);var sent=TestRuntime.Dispatches.Count;Pump(4);Check(TestRuntime.Dispatches.Count==sent,"faulted pump retried Spawn: "+phase);NoAdvance();
  }
  // A native fault does not stop ordinary publications from delivering the
  // session's receipts, so debris already spawned must be acknowledged.
  Prime();var expected=Records(20);TestRuntime.BeforeRawRead=()=>{if(TestRuntime.RawReads==2)OniNativeColony.Current.State=2;};Pump(3);
  Check(OniNativeColony.Acks.Last()==6&&Wire(OniNativeColony.Pending).SequenceEqual(Wire(expected.Skip(6))),"native fault before Ack left spawned debris deliverable or consumed its unspawned tail");
  ColonySaveBarrier.StepSeconds=0;ColonyOwner.CommitTestPublication(18,4);
  Check(OniNativeColony.Pending.Count==0&&TestRuntime.Dispatches.SequenceEqual(expected.Select(r=>r.Sequence)),"native-faulted session spawned acknowledged debris again");NoAdvance();
 }
 static void StepFaultControls()
 {
  TestRuntime.Reset();
  TestRuntime.FailAt = "sim-step";
  Game.Instance.StepTheSim(.2f);
  Check(ColonyFault.Failure == "game sim step:injected sim-step" && TestRuntime.LastSnapshot != null,
        "a contained prefix fault skipped the game publication");
  Check(ColonySaveBarrier.CanRunLifecycle, "an entered step leaked after a prefix fault");

  TestRuntime.Reset();
  ColonySaveBarrier.EnterStep();
  try
  {
   ColonyPipeSave.Restore = () => throw new InvalidOperationException("restore before entry");
   Game.Instance.StepTheSim(0);
   Check(ColonyFault.Failure == "game sim step:restore before entry" && TestRuntime.LastSnapshot != null,
         "a contained restore failure skipped the game publication");
   Check(!ColonySaveBarrier.CanRunLifecycle, "a failed nested restore released the outer step");
  }
  finally
  {
   ColonySaveBarrier.ExitStep();
  }
  Check(ColonySaveBarrier.CanRunLifecycle, "the outer step stayed open after restore failure");
 }
 static void PassThroughControls()
 {
  TestRuntime.Reset();ColonyOwner.Active=false;TestRuntime.FailAt="sim-step";
  Exception? escaped=null;try{Game.Instance.StepTheSim(.2f);}catch(InvalidOperationException error){escaped=error;}
  Check(escaped?.Message=="injected sim-step"&&!ColonyFault.Faulted&&ColonySaveBarrier.CanRunLifecycle,
   "inactive owner's step finalizer swallowed or contained an external exception");
 }
 // Spawned debris is acknowledged exactly once on every early exit whose own
 // native session survives; a replaced session or latched fault is untouched.
 static void CustodyControls()
 {
  var expected=Records(20);
  Prime();TestRuntime.DispatchAction=()=>{TestRuntime.DispatchAction=null;ColonyOwner.ResetReceiptPump();};Pump(3);
  Check(OniNativeColony.Acks.Last()==4&&OniNativeColony.Pending[0].Sequence==5&&!ColonyFault.Faulted&&ColonyOwner.TestState.Delivered==0,"lease reset after Spawn left its debris deliverable or credited a new pump state");
  ColonySaveBarrier.StepSeconds=0;ColonyOwner.CommitTestPublication(18,4);
  Check(OniNativeColony.Pending.Count==0&&TestRuntime.Dispatches.SequenceEqual(expected.Select(r=>r.Sequence)),"surviving session spawned pump debris twice");NoAdvance();
  Prime();TestRuntime.DispatchAction=()=>{TestRuntime.DispatchAction=null;ColonyFault.Raise("spawn",new InvalidOperationException("contained"));};Pump(3);
  Check(ColonyFault.Faulted&&OniNativeColony.Acks.Last()==4&&OniNativeColony.Pending[0].Sequence==5,"fault after Spawn left its debris unacknowledged");NoAdvance();
  // Ordinary publication: a lifecycle reset inside a spawn settles the whole
  // processed prefix, including callbacks collected before that spawn.
  TestRuntime.Reset();ColonySaveBarrier.StepSeconds=0;var mixed=Records(6);mixed[0].Kind=OniNativeColony.Extract;OniNativeColony.Pending.AddRange(mixed);
  TestRuntime.DispatchAction=()=>{TestRuntime.DispatchAction=null;ColonyOwner.ResetReceiptPump();};ColonyOwner.CommitTestPublication(17,1);
  Check(OniNativeColony.Acks.SequenceEqual(new ulong[]{2})&&OniNativeColony.Pending[0].Sequence==3&&TestRuntime.Callbacks[SnapshotEventChannel.MassConsumedCallbacks].Count==19&&!ColonyFault.Faulted&&!ColonyOwner.TestState.Armed,"lease reset during publication lost its collected callback or left spawned debris deliverable");
  ColonyOwner.CommitTestPublication(18,2);
  Check(OniNativeColony.Pending.Count==0&&TestRuntime.Dispatches.SequenceEqual(mixed.Skip(1).Select(r=>r.Sequence))&&TestRuntime.Callbacks[SnapshotEventChannel.MassConsumedCallbacks].Count==19,"surviving session delivered a settled publication prefix twice");
  TestRuntime.Reset();ColonySaveBarrier.StepSeconds=0;OniNativeColony.Pending.AddRange(Records(5));var replacement=Records(2,1,1);
  TestRuntime.DispatchAction=()=>{TestRuntime.DispatchAction=null;ColonyOwner.ResetReceiptPump();OniNativeColony.Current.Session=2;OniNativeColony.Pending.Clear();OniNativeColony.Pending.AddRange(replacement);};
  ColonyOwner.CommitTestPublication(17,1);
  Check(OniNativeColony.Acks.Count==0&&Wire(OniNativeColony.Pending).SequenceEqual(Wire(replacement))&&TestRuntime.LastSnapshot!.Bytes.Count==0&&!ColonyFault.Faulted,"publication settled an old prefix into a replaced session");
  TestRuntime.Reset();ColonySaveBarrier.StepSeconds=0;OniNativeColony.Pending.AddRange(Records(5));
  TestRuntime.DispatchAction=()=>{TestRuntime.DispatchAction=null;ColonyFault.Raise("spawn",new InvalidOperationException("contained"));};ColonyOwner.CommitTestPublication(17,1);
  var spawned=TestRuntime.Dispatches.Count;ColonyOwner.CommitTestPublication(17,2);Pump(3);
  Check(spawned==1&&TestRuntime.Dispatches.Count==1&&OniNativeColony.Acks.Count==0,"latched fault redelivered its publication prefix");
  // Production arming: a publication whose owner stopped does not fence the pump.
  TestRuntime.Reset();ColonySaveBarrier.StepSeconds=.2f;ColonyOwner.CommitTestPublication(17,1);OniNativeColony.Current.CompletedFrames=18;OniNativeColony.Pending.AddRange(Records(20));
  TestRuntime.DispatchAction=()=>{TestRuntime.DispatchAction=null;ColonyOwner.Active=false;};ColonyOwner.CommitTestPublication(18,2);
  Check(!ColonyOwner.TestState.Armed,"publication armed the idle pump after its owner stopped");
 }
 static void PausedHeatControls()
 {
  TestRuntime.Reset();OniNativeColony.FlushVersion=1;
  var incompatible=false;
  try{ColonySaveBarrier.FlushInputs();}catch(NotSupportedException){incompatible=true;}
  Check(incompatible&&Game.ZeroCalls==0,"lifecycle accepted an older native input boundary");

  TestRuntime.Reset();OniNativeColony.Current.CompletedFrames=18;
  OniNativeColony.Submitted=OniNativeColony.Deferred=OniNativeColony.RetryHeat=9;
  OniNativeColony.FlushWork=()=>OniNativeColony.Pending.AddRange(Records(3));
  Check(ColonySaveBarrier.FlushInputs()==18&&OniNativeColony.FlushCalls==2&&Game.ZeroCalls==2,
   "did not publish once before leaving rejected heat queued");
  Check(OniNativeColony.Pending.Count==0&&TestRuntime.Dispatches.Count==3&&OniNativeColony.Deferred==9&&Game.PositiveCalls==0,
   "paused heat lost receipts, dropped edits or advanced the clock");

  foreach(var retries in new uint[]{0,8})
  {
   TestRuntime.Reset();OniNativeColony.Submitted=OniNativeColony.Deferred=9;OniNativeColony.RetryHeat=retries;
   var blocked=false;
   try{ColonySaveBarrier.FlushInputs();}catch(InvalidOperationException e){blocked=e.Message.Contains("could not settle all owner inputs");}
   Check(blocked&&OniNativeColony.FlushCalls==64&&Game.PositiveCalls==0,"a stalled non-heat edit escaped teardown");
  }
 }
 static void ThermalSaveControls()
 {
  TestRuntime.Reset();ColonyOwnedStorage.ThermalPendingChecks=2;
  for(var attempt=1;attempt<=2;++attempt)
  {Check(!ColonySaveBarrier.BeforeFileSave("save",false,true)&&Game.DelayedSaves==attempt&&Game.ZeroCalls==attempt&&ColonySaveBarrier.Deferred==attempt,"pending thermal projection did not retry through a settled delayed save");ColonySaveBarrier.SaveFinished();}
  Check(ColonySaveBarrier.BeforeFileSave("save",false,true)&&Game.DelayedSaves==2&&ColonyOwnedStorage.ThermalChecks==3,"published thermal projection still deferred the save");ColonySaveBarrier.SaveFinished();
  ColonyOwnedStorage.ThermalPendingChecks=int.MaxValue;var deferred=0;
  while(!ColonySaveBarrier.BeforeFileSave("save",false,true)){ColonySaveBarrier.SaveFinished();Check(++deferred<=ColonySaveBarrier.ThermalSaveRetries,"thermal save retry was unbounded");}
  ColonySaveBarrier.SaveFinished();Check(deferred==ColonySaveBarrier.ThermalSaveRetries,"thermal save stopped retrying early");
  Check(!ColonySaveBarrier.BeforeFileSave("save",false,true),"a later save lost its thermal retry budget");ColonySaveBarrier.SaveFinished();
  TestRuntime.Reset();ColonyOwnedStorage.RetirementsPending=true;ColonyOwnedStorage.ThermalPendingChecks=1;
  Check(!ColonySaveBarrier.BeforeFileSave("save",false,true)&&ColonyOwnedStorage.ThermalChecks==0&&Game.DelayedSaves==1,"retirement deferral changed order or consumed a thermal retry");ColonySaveBarrier.SaveFinished();
  TestRuntime.Reset();ColonyOwnedStorage.ThermalPendingChecks=1;ColonySaveBarrier.EnterStep();
  try{Check(!ColonySaveBarrier.BeforeFileSave("save",false,true)&&ColonyOwnedStorage.ThermalChecks==0&&Game.ZeroCalls==0,"thermal publication ran inside an unfinished step");}finally{ColonySaveBarrier.ExitStep();}
  TestRuntime.Reset();ColonyOwner.Active=false;ColonyOwnedStorage.ThermalPendingChecks=1;
  Check(ColonySaveBarrier.BeforeFileSave("save",false,true)&&ColonyOwnedStorage.ThermalChecks==0,"inactive colony consulted exact storage");
 }
 // The save barrier releases every pending byproduct batch before its
 // zero-time publications, which deliver them as debris before the capture.
 static void BatchSaveControls()
 {
  TestRuntime.Reset();ColonySaveBarrier.StepSeconds=0;OniNativeColony.Current.CompletedFrames=18;OniNativeColony.Pending.AddRange(Records(3));
  var batches=Records(4,0,0);for(var k=0;k<batches.Length;++k)batches[k].Sequence=0;OniNativeColony.Batches.AddRange(batches);
  Check(ColonySaveBarrier.BeforeFileSave("save",false,true),"a save with pending byproduct batches deferred");
  Check(OniNativeColony.Releases==1&&OniNativeColony.Batches.Count==0&&OniNativeColony.Pending.Count==0&&TestRuntime.Dispatches.SequenceEqual(new ulong[]{1,2,3,4,5,6,7}),"the save barrier did not deliver its released batches after the queued receipts");
  Check(TestRuntime.Spawned.Skip(3).All(r=>r.CompletedFrame==18)&&Wire(TestRuntime.Spawned.Skip(3).Select(r=>{r.Sequence=0;r.CompletedFrame=0;return r;})).SequenceEqual(Wire(batches)),"a released batch changed its payload");
  Check(ColonySaveBarrier.ByproductBatchesAtSave==4&&ColonySaveBarrier.ReceiptsAtSave==7&&ColonySaveBarrier.ForCapture()==18,"save counters or capture readiness missed the batches");
  ColonySaveBarrier.SaveFinished();
  // A batch appearing after the barrier (no frame can run during a synchronous save) fails the capture.
  Check(ColonySaveBarrier.BeforeFileSave("save",false,true),"an empty batch release deferred");OniNativeColony.Batches.Add(batches[0]);
  var refused=false;try{ColonySaveBarrier.ForCapture();}catch(InvalidOperationException){refused=true;}Check(refused,"a capture held a pending byproduct batch");
  ColonySaveBarrier.SaveFinished();OniNativeColony.Batches.Clear();
  // An earlier positive frame can reach the owner while the barrier waits for
  // ONI's zero-time frame; its batch is released and delivered too.
  TestRuntime.Reset();ColonySaveBarrier.StepSeconds=0;OniNativeColony.Current.CompletedFrames=18;var late=Records(1,0,0);late[0].Sequence=0;
  Game.NativeMessages=()=>{Game.NativeMessages=null;OniNativeColony.Batches.Add(late[0]);};
  Check(ColonySaveBarrier.BeforeFileSave("save",false,true)&&OniNativeColony.Batches.Count==0&&OniNativeColony.Pending.Count==0&&TestRuntime.Dispatches.Count==1&&ColonySaveBarrier.ByproductBatchesAtSave==1,"a batch made during the barrier's native wait stayed pending or undelivered");
  ColonySaveBarrier.SaveFinished();
  TestRuntime.Reset();OniNativeColony.BatchVersion=2;refused=false;try{ColonySaveBarrier.BeforeFileSave("save",false,true);}catch(NotSupportedException){refused=true;}
  Check(refused&&OniNativeColony.Releases==0,"the save barrier accepted an unknown byproduct batch version");ColonySaveBarrier.SaveFinished();
 }
 static void EmptyPumpAllocation()
 {
  Prime(5);Pump(3);Check(OniNativeColony.Pending.Count==0,"empty pump fixture");
  for(var i=0;i<100;++i)Pump(1000+i);
#if !GAME_MONO
  var before=GC.GetAllocatedBytesForCurrentThread();for(var i=0;i<10000;++i)Pump(2000+i);var bytes=GC.GetAllocatedBytesForCurrentThread()-before;
  Check(bytes==0,"warmed empty-pump infrastructure allocated "+bytes);
#endif
  NoAdvance();
 }
 static void PacketControls()
 {
  for(var trial=0;trial<50;++trial){var random=new Random(147147+trial);var count=random.Next(5,150);Prime(count);var expected=Records(count);for(var frame=3;OniNativeColony.Pending.Count>0;++frame){Check(frame<300,"no pump progress");Pump(frame);}Check(TestRuntime.Dispatches.SequenceEqual(expected.Select(r=>r.Sequence))&&Wire(TestRuntime.Spawned).SequenceEqual(Wire(expected)),"randomized prefix order/payload bytes");Check(OniNativeColony.Acks.Last()==(ulong)count,"randomized Ack tail");NoAdvance();}
 }
 static unsafe void NativePublicationControls()
 {
  TestRuntime.Reset();var before=ColonySaveBarrier.NativeFrameCounters();
  // Three intervals can share a single EndFrame; hook deltas are deliberately
  // unrelated to this prefix. A queued fourth interval is not posted work.
  ColonyNativeFrames.Current.Queued=4;ColonyNativeFrames.Current.Posted=3;OniNativeObserver.Hooks[8].Entries=99;OniNativeObserver.Hooks[19].Exits=1;
  var completed=ColonySaveBarrier.WaitNativeFrameAfter(before);Check(completed.Posted==3&&ColonyNativeFrames.Current.Processed==3&&ColonyNativeFrames.Current.Queued==4,"native completion used hook deltas or posted unsubmitted work");
  var refused=false;try{ColonySaveBarrier.WaitNativeFrameAfter(completed);}catch(InvalidOperationException){refused=true;}Check(refused,"missing expected native post was accepted");
  ColonyNativeFrames.Current.Session=2;ColonyNativeFrames.Current.Posted=5;refused=false;try{ColonySaveBarrier.WaitNativeFrameAfter(completed);}catch(InvalidOperationException){refused=true;}Check(refused,"a new native session satisfied an old prefix");
  TestRuntime.Reset();ColonyOwnedStorage.Enabled=true;
  Task.Run(()=>{NativeMessageBoundary.ForwardNativeBatch(DevelopmentTelemetrySampler.NewGameFrameMessage,0,3,null);}).GetAwaiter().GetResult();
  Check(ColonyNativeFrames.Completions==0,"frame queue waited before Prepare could post it");
  ColonyNativeFrames.Completing=()=>Check(TestRuntime.NativeMessages.Last().Message==DevelopmentTelemetrySampler.PrepareGameDataMessage&&ColonyNativeFrames.Current.Posted==3,"native fence ran before the actual Prepare or lost another thread's batch");
  var pointer=NativeMessageBoundary.ForwardNativeUntimed(DevelopmentTelemetrySampler.PrepareGameDataMessage,0,null);
  Check(pointer==new IntPtr(0x123456)&&ColonyNativeFrames.Completions==1&&ColonyNativeFrames.Current.Processed==3&&TestRuntime.Dispatches.Count==0,"single native publication changed its pointer, skipped completion or dispatched callbacks");
  NativeMessageBoundary.ForwardNativeBatch(DevelopmentTelemetrySampler.NewGameFrameMessage,0,2,null);
  ColonyNativeFrames.Completing=null;pointer=NativeMessageBoundary.ForwardNativeBatch(DevelopmentTelemetrySampler.PrepareGameDataMessage,0,1,null);
  Check(pointer==new IntPtr(0x123456)&&ColonyNativeFrames.Completions==2&&ColonyNativeFrames.Current.Processed==5&&TestRuntime.NativeMessages.Count==4,"batch publication skipped its complete prefix or replayed a native message");
  ColonyOwner.Active=false;NativeMessageBoundary.ForwardNativeUntimed(DevelopmentTelemetrySampler.PrepareGameDataMessage,0,null);Check(ColonyNativeFrames.Completions==2,"inactive colony waited on owner continuation");
  // Ordinary colony (exact storage off): Prepare returns at once and keeps
  // the main thread overlapping the native Step it just posted.
  ColonyOwner.Active=true;ColonyOwnedStorage.Enabled=false;var messages=TestRuntime.NativeMessages.Count;
  pointer=NativeMessageBoundary.ForwardNativeUntimed(DevelopmentTelemetrySampler.PrepareGameDataMessage,0,null);var batched=NativeMessageBoundary.ForwardNativeBatch(DevelopmentTelemetrySampler.PrepareGameDataMessage,0,1,null);
  Check(pointer==new IntPtr(0x123456)&&batched==pointer&&ColonyNativeFrames.Completions==2&&TestRuntime.NativeMessages.Count==messages+2,"ordinary colony blocked on native Step or skipped its publication");
 }
 static int Main(string[] args){try{
  Check((ColonyOwner.ReceiptPumpReport()!=null)==(Environment.GetEnvironmentVariable("MA_COLONY_BYPRODUCT_PUMP_LOG")=="1"),"pump diagnostics were not opt-in");
  if(args.SequenceEqual(new[]{"--disabled"})||Environment.GetEnvironmentVariable("MA_TEST_RECEIPT_PUMP_DISABLED")=="1")
  {
   Check(Environment.GetEnvironmentVariable("MA_COLONY_BYPRODUCT_PUMP")=="0","disabled control needs explicit opt-out");Prime();var before=Wire(OniNativeColony.Pending);Pump(3);Check(Wire(OniNativeColony.Pending).SequenceEqual(before)&&ColonyOwner.TestState.Delivered==0,"opt-out delivered idle receipts");
   ColonySaveBarrier.StepSeconds=0;ColonyOwner.CommitTestPublication(18,4);Check(OniNativeColony.Pending.Count==0,"opt-out changed original zero-time full publication");NoAdvance();Console.WriteLine("PASS receipt pump opt-out: "+checks+" assertions; original publication drains, idle pump does not.");return 0;
  }
  if(args.Length!=0)throw new ArgumentException("Unknown receipt pump control argument");
  StateControls();PrefixControls();GuardControls();ReentryControls();FaultControls();StepFaultControls();PassThroughControls();CustodyControls();PausedHeatControls();ThermalSaveControls();BatchSaveControls();EmptyPumpAllocation();PacketControls();NativePublicationControls();
  Console.WriteLine("PASS idle receipt pump: "+checks+" assertions; actual delivery, arming, pump, native-publication and save-barrier bodies with deterministic clock/fake endpoints.");
#if GAME_MONO
  Console.WriteLine("Game Mono allocation counter unsupported; allocation assertions omitted, functional controls retained.");
#endif
  return 0;}catch(Exception e){Console.Error.WriteLine(e);return 1;}}
}
