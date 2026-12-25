// Real Node-API addon + production FD authorization controller, mocked OS API.
// The test-only libusb stub refuses initialization. No frames are fabricated.
// Usage: node apps/harmony/tools/camera_host_test.js <absolute addon> <repo>
const assert=require('node:assert/strict'), fs=require('node:fs'), vm=require('node:vm');
const {stripTypeScriptTypes}=require('node:module');
const native=require(process.argv[2]), root=process.argv[3]||'.';
const read=p=>fs.readFileSync(root+'/apps/harmony/entry/src/main/ets/usb/'+p,'utf8')
 .replace(/^import[\s\S]*?;\r?$/gm,'').replace(/^export /gm,'');
const device={name:'test',vendorId:0x2207,productId:0x16};
let allowed=true, grant=true, fdResult, closeCode=0, handler, pipeCount=0;
let permissionGate, onClose;
let devices=[device], enumerationFails=false, closeCalls=0, permissionRequests=0;
const removedByNative=!!process.env.LINGTOUCH_FD_HOST_NO_DEVICE;
const initFailure=removedByNative?/LIBUSB_ERROR_NO_DEVICE/:/LIBUSB_ERROR_NOT_SUPPORTED/;
const commands=[], completions=[];
// Use the native CRT's standard descriptor. Node fs descriptors can belong to
// a different Windows CRT. FD duplicates it; no input is read or closed here.
const borrowed=0;
fdResult=borrowed;
const core={cameraStatus:native.cameraStatus,cameraOperation:native.cameraOperation,
 cameraSetUsbHandler:fn=>{handler=fn; native.cameraSetUsbHandler(c=>{
   assert([0,1,7,8].includes(c.operation),'only authorization/fd commands may cross ArkTS');
   assert.deepEqual(Object.keys(c).sort(),['deviceId','deviceRemoved','nativeReleased','operation','requestId']);
   assert.equal(typeof c.deviceRemoved,'boolean');
   assert.equal(c.nativeReleased,c.operation===7,'only drained CLOSE may carry release proof');
   commands.push(c.operation);fn(c);
 });},
 cameraCompleteUsb:(id,code,message,data,devices)=>{
   completions.push({id,code,message});native.cameraCompleteUsb(id,code,message,data,devices);
 }};
const usbManager={getDevices:()=>{if(enumerationFails)throw new Error('enumeration failed');return devices;},hasRight:()=>allowed,
 requestRight:async()=>{permissionRequests++;if(permissionGate)await permissionGate.promise;allowed=grant;return grant;},
 connectDevice:()=>{pipeCount++;return {busNum:1,devAddress:3};},
 getFileDescriptor:()=>fdResult,closePipe:()=>{closeCalls++;if(onClose)onClose();return closeCode;}};
const ctx={nativeEntry:core,usbManager,setInterval:()=>1,clearInterval:()=>{},setTimeout,clearTimeout,console};
vm.runInNewContext(stripTypeScriptTypes(read('CameraMessages.ets')+'\n'+read('Cs30UsbController.ets')+
 '\nglobalThis.Controller=Cs30UsbController;'),ctx);
const flush=async()=>{for(let i=0;i<20;i++)await Promise.resolve();};
let camera;
(async()=>{
 assert.equal(native.init(),'');
 assert.equal(native.cameraPushIso,undefined,'retired system packet injection is not exported');
 assert.equal(native.cameraPushEvent,undefined,'retired system event injection is not exported');
 camera=new ctx.Controller();
 assert.equal(camera.requestedTransport(),'fd');
 assert.match(await camera.startCapture(),initFailure);
 assert.deepEqual(commands,[0,1,8,7]);
 assert.equal(camera.pipe,undefined,'failed native init must release the system pipe');
 assert.equal(native.cameraStatus().transport,'fd');
 assert.equal(native.cameraStatus().receiving,false);
 assert.equal(native.cameraPreview(0,3),undefined);
 const before=commands.length;
 const alias=await native.cameraOperation('connect',device.name,true);
 assert.notEqual(alias.code,0);assert.deepEqual(commands.slice(before),[0,1,8,7],'connect alias is FD only');
 for(const invalid of [88080486,88080488,-1]){
  fdResult=invalid;assert.match(await camera.startCapture(),/有效 USB FD/);
  assert.equal(camera.pipe,undefined);
 }
 fdResult=borrowed;
 closeCode=22;
 assert.match(await camera.startCapture(),initFailure);
 assert(camera.pipe,'numeric close failure must retain the system pipe');
 await assert.rejects(camera.stop(),/关闭 USB 连接失败.*22/);
 assert(camera.pipe,'stop failure must not forget a still-open pipe');
 const closesBeforeProofCheck=closeCalls;
 await handler({requestId:89999,operation:7,deviceId:'',nativeReleased:false,deviceRemoved:true});
 await camera.commands;
 assert.equal(closeCalls,closesBeforeProofCheck,'missing native-drain proof must never close the system pipe');
 assert(camera.pipe);assert.match(completions.at(-1).message,/尚未确认安全释放/);
 closeCode=0;await camera.stop();assert.equal(camera.pipe,undefined);
 // Device loss is positively known only in the NO_DEVICE fixture process.
 // Every case executes the real native close -> ArkTS -> completion round trip.
 const replacement={...device,name:'test-new-address'};
 for(const test of [
  {name:'absent',code:22,list:[replacement],retire:removedByNative},
  {name:'empty list',code:22,list:[],retire:removedByNative},
  {name:'same address reused',code:22,list:[{...device,productId:99}],retire:false},
  {name:'query failure',code:22,list:[],queryFailure:true,retire:false},
  {name:'other service error',code:31,list:[replacement],retire:false}
 ]){
  devices=[device];enumerationFails=false;closeCode=test.code;
  onClose=()=>{devices=test.list;enumerationFails=!!test.queryFailure;};
  const error=await camera.startCapture();assert.match(error,initFailure,test.name);
  assert.equal(camera.pipe===undefined,test.retire,test.name);
  if(test.retire){
   assert.match(camera.retiredPipe,/test/);
   const attemptAt=commands.length;const opened=pipeCount;
   closeCode=0;onClose=undefined;devices=[replacement];
   if(test.name==='empty list'){
    allowed=false;const prompts=permissionRequests;
    camera.poll();await camera.queue;
    assert.equal(pipeCount,opened,'re-enumeration must not bypass permission');
    assert.equal(permissionRequests,prompts,'automatic recovery must not prompt in background');
    assert.match(camera.status,/前台连接并授权/);
    allowed=true;assert.match(await camera.startCapture(),initFailure);
   } else { camera.poll();await camera.queue;assert.match(camera.status,initFailure); }
   assert.equal(pipeCount,opened+1,'re-enumerated device must reach a new open');
   assert.deepEqual(commands.slice(attemptAt),[0,1,8,7]);
  } else if(test.queryFailure && removedByNative) assert.match(error,/22.*enumeration failed/);
  closeCode=0;onClose=undefined;enumerationFails=false;await camera.stop();devices=[device];
 }

 allowed=false;grant=false;const opens=pipeCount;
 assert.match(await camera.startCapture(),/未授权/);assert.equal(pipeCount,opens);
 let release;permissionGate={promise:new Promise(r=>{release=r;})};grant=true;
 const connecting=camera.startCapture();await flush();
 const stopping=camera.stop();release();await connecting;await stopping;
 assert.equal(pipeCount,opens,'stop during authorization must prevent an open');
 permissionGate=undefined;allowed=true;
 for(const operation of [2,3,4,5,6]){
  await handler({requestId:90000+operation,operation,deviceId:device.name});
  await camera.commands;
  assert.equal(completions.at(-1).code,11,'retired system commands must fail closed');
 }
 const unknown=await native.cameraOperation('connectSystem',device.name,true);
 assert.notEqual(unknown.code,0,'native API must reject the retired transport');
 const start=await native.cameraOperation('start','',true);
 assert.notEqual(start.code,0,'a failed FD open must not turn into a successful start');
 console.log('FD AUTHORIZATION/RECOVERY HOST TEST PASSED ('+(removedByNative?'NO_DEVICE':'generic failure')+'): native bridge, FD-only commands, invalid fds, denied/cancelled permission, close retention and cleanup');
})().catch(error=>{console.error(error);process.exitCode=1;}).finally(async()=>{
 closeCode=0;onClose=undefined;enumerationFails=false;
 if(camera)await camera.shutdown().catch(error=>{console.error(error);process.exitCode=1;});
});
