// Production controller at the OS boundary; callbacks and timers are simulated.
const assert=require('node:assert/strict'),fs=require('node:fs'),vm=require('node:vm');
const {stripTypeScriptTypes}=require('node:module');
const root=process.argv[2]||'.';
const read=p=>fs.readFileSync(root+'/apps/harmony/entry/src/main/ets/usb/'+p,'utf8')
  .replace(/^import[\s\S]*?;\r?$/gm,'').replace(/^export /gm,'');
let tick, enumerationFails=true, nativeCloseFails=false;
const core={cameraSetUsbHandler:()=>{},cameraStatus:()=>({code:0,receiving:true,diagnostics:''}),
  cameraOperation:async()=>{if(nativeCloseFails)throw new Error('native close rejected');return {code:11,message:'close failed'};}};
const usbManager={getDevices:()=>{if(enumerationFails)throw new Error('enumeration failed');return [];}};
const ctx={nativeEntry:core,usbManager,setInterval:fn=>(tick=fn,1),clearInterval:()=>{},setTimeout,clearTimeout};
vm.runInNewContext(stripTypeScriptTypes(read('CameraMessages.ets')+'\n'+read('Cs30UsbController.ets')+
  '\nglobalThis.Controller=Cs30UsbController;'),ctx);
(async()=>{
 const camera=new ctx.Controller();camera.ensureBridge();camera.wanted=true;
 assert.doesNotThrow(()=>tick());assert.match(camera.status,/enumeration failed/);
 enumerationFails=false;assert.doesNotThrow(()=>tick());
 await assert.rejects(camera.stop(),/close failed/);
 await assert.rejects(camera.shutdown(),/close failed/);
 camera.wanted=true;camera.path='submit';nativeCloseFails=true;
 core.cameraStatus=()=>({code:9,receiving:false,diagnostics:'first cause'});
 tick();for(let i=0;i<20;i++)await Promise.resolve();
 assert.match(camera.diagnostics,/native close rejected/);
 assert.match(camera.diagnostics,/首次中断/);
 camera.busy=false;camera.path='';camera.deviceId='test';camera.retryAt=0;camera.retryCount=1;
 let rights=0,connects=0;
 usbManager.getDevices=()=>[{name:'test',vendorId:0x2207,productId:0x16}];
 usbManager.hasRight=()=>{if(++rights===1)throw new Error('transient permission query');return true;};
 core.cameraOperation=async operation=>{connects++;assert.equal(operation,'connectFd','automatic recovery in a fresh process must keep FD');return {code:0,message:''};};
 core.cameraStatus=()=>({code:0,message:'streaming',diagnostics:''});
 tick();assert.equal(camera.retryAt,0,'exception must retain the scheduled recovery');
 tick();for(let i=0;i<20;i++)await Promise.resolve();
 assert.equal(connects,1);assert.equal(rights,2);
 console.log('CONTROLLER FAULT TEST PASSED: polling exceptions, close rejection, stop/shutdown propagation, first cause preservation');
})().catch(e=>{console.error(e);process.exitCode=1;});
