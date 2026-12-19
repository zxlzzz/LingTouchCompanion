// Run from the repo root with NODE_PATH pointing at typescript and argv[2] a host addon.
const fs=require('fs'),assert=require('node:assert/strict'),ts=require('typescript');
const root='apps/harmony/entry/src/main/',api=require(process.argv[2]);
let loads=0,clears=0,frames=0,output=[],trial,done=[],release=0;
const ctx={resourceManager:{getRawFileContent:path=>{loads++;return fs.readFileSync(root+'resources/rawfile/'+path)}}};
const bridge={streamRun:api.streamRun,streamRelease(){release++;api.streamRelease()},
 findTake(){return new ArrayBuffer(1)},findReset(){},findFinish(...args){done.push(args);return args[2]?'近距点位':''},submitText(){}};
function load(name){
 const js=ts.transpileModule(fs.readFileSync(root+'ets/find/'+name+'.ets','utf8'),{compilerOptions:{target:ts.ScriptTarget.ES2020,module:ts.ModuleKind.CommonJS}}).outputText;
 const mod={};new Function('exports','require',js)(mod,k=>k==='libentry.so'?{default:bridge}:k==='./Trial'?trial:{});return mod;
}
trial=load('Trial');
const {FindSession}=load('FindSession');
async function run(){
 assert.equal(api.init(),'');
 assert.equal(api.submitText('找M眼镜'),'');
 assert.equal(JSON.parse(api.interactionState()).target,'M眼镜');
 assert.equal(api.findTake(),undefined);
 api.findReset();api.submitText('不找了');
 const data=fs.readFileSync('perception/models/harmony-trial/cup.rgba');
 const t=new trial.Trial(ctx);t.streaming=true;
 for(let i=0;i<4;i++){
  const result=await t.process(data,1670,930,'杯子',false);
  assert(t.box && result.includes('杯子'));assert.equal(loads,1);
  if(i)assert(t.metrics[0].includes('加载 0.0 ms'));
  console.log(result,t.metrics[0]);
 }
 api.streamRelease();
 assert.throws(()=>api.streamRun(0,new ArrayBuffer(0),new ArrayBuffer(8)));
 for(const target of ['M眼镜','S眼镜']){
  const detector=new trial.Trial(ctx);detector.streaming=true;
  const frame=new Uint8Array(960*540*4).fill(120);
  for(let i=0;i<2;i++){
   await detector.process(frame,960,540,target,false);
   assert(detector.metrics[0].includes('World '+target[0]));
   if(i)assert(detector.metrics[0].includes('加载 0.0 ms'));
  }
  api.streamRelease();
 }
 assert.equal(loads,3);
 const f=new FindSession(v=>output.push(v),()=>clears++);
 const cam={receiving:true,previewEpoch:1,lastFrameAgeMs:10};
 let resume;
 trial.Trial.prototype.snapshot=async function(){
   frames++;this.metrics=['ok'];this.width=960;this.height=540;
   this.box=frames===4?undefined:{x:frames===3?.8:.3,y:.4,w:.2,h:.2};
   if(frames===5)await new Promise(resolve=>resume=resolve);
   return 'test';
 };
 const tick=async()=>{f.poll(ctx,'杯子',cam);await new Promise(r=>setImmediate(r))};
 await tick();await tick();await tick();await tick();
 assert.deepEqual(done.map(x=>x[2]),[0,.2,0,0]);assert.equal(clears,1);
 await tick();await tick();assert.equal(frames,5);f.stop();resume();await new Promise(r=>setImmediate(r));
 assert.equal(done.length,4);assert.equal(release,1);
 await tick();cam.receiving=false;await tick();assert.equal(release,2);
 console.log('PASS reuse, S/M, confirmation, jump, loss, stop in flight, disconnect');
}
run().catch(e=>{console.error(e);process.exitCode=1});
