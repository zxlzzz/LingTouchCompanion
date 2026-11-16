// Execute the production session state machine with deterministic platform adapters.
// No fixtures or mock adapters are imported into the application.
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const assert = require('assert/strict');
const ts = require(process.env.FIND_TYPESCRIPT ||
  'D:/commandline-tools-windows-x64-26.0.0.851/command-line-tools/hvigor/hvigor/node_modules/typescript');
const root = path.resolve(__dirname, '../entry/src/main/ets');
let now=10000, id=0, locateCalls=0;
const sent=[], spoken=[], locateLog=[], recordings=[];
let cameraError='', calibrationError='', framesAvailable=true, speechAvailable=true, frameAge=0, allowBluetooth=true;
let failStart=false, stallConnect=false, playback, client;
let scanListener, rejectPermissions=false, requestAppPermission;
let discoverServices, subscribeStatus, writeGattFrame, connectedDeviceId;
let usbStarts=0, historyResets=0;
let usbStage, usbDevices=[], usbPermissionCalls=0, usbPipeOpens=0;
let simulatedTransportIssue='';
const cameraAttempts=[];
let cameraFailureFor;
const usbAttachEvent='usual.event.hardware.usb.action.USB_DEVICE_ATTACHED';
const usbSubscribers=new Map();
let hasUsbRight=true, requestUsbRight, controlTransfer, startupSteps=[];
let submitIso, cancelIso, closeUsbPipe;
let detectorInit=async()=>{}, pinnedPair=0, nativeFindOnly;
const travelJobs=[];
const distances=new Map();
let nextPosition={shape_ready:true,ok:true,reason:'',x:0,forward:.55,distance:.55,bearing:0,near:true,cells:'0'.repeat(22)+'1'+'0'.repeat(31)};
let boxes=[{x0:280,y0:250,x1:320,y1:280,score:.7}];
const core={init:(findOnly)=>{nativeFindOnly=findOnly;return '';},setColorEnabled:()=>{},latestFindPair:(_after,previewOnly)=>{
    if(!framesAvailable)return undefined;
    const pair={id:++id,jpeg:new ArrayBuffer(1),ageMs:frameAge};
    if(!previewOnly)pinnedPair=pair.id;
    return pair;
  },
  protocolInfo:()=>({controlTimeoutMs:15000,isoEndpoint:0x82}),
  startupStepCount:()=>startupSteps.length,startupStep:(i)=>startupSteps[i],
  onStartupResponse:()=>'',finishStartup:()=>'',closeFd:()=>{},resetStream:()=>{},statsJson:()=>'{}',
  configText:()=>fs.readFileSync(path.resolve(__dirname,'../../../core/config/lingtouch_defaults.conf'),'utf8'),
  resetTravelHistory:()=>{historyResets++;},
  travelDepth:(id,process)=>{
    assert.equal(id,pinnedPair,'travel must consume the current native RGB-D pair');
    return process?new Promise(resolve=>travelJobs.push({id,resolve})):undefined;
  },
  locateFind:(id,x0)=>{assert.equal(id,pinnedPair,'inference must locate against its original RGB-D pair');
    locateCalls++;locateLog.push(x0);const distance=distances.get(x0);return JSON.stringify(distance===undefined?nextPosition:{...nextPosition,distance});}};
class Usb {
  calibrationError='';
  openDevice;
  findDevice(){return usbDevices.find(d=>d.vendorId===0x2207 && d.productId===0x16);}
  deviceMatchesOpenPipe(device){return this.openDevice?.busNum===device.busNum && this.openDevice?.devAddress===device.devAddress;}
  transportIssue(){return simulatedTransportIssue;}
  async startSubmitTransfer(onStage, guarded, retryIso){
    assert.equal(retryIso,false,'Home disables nested USB retries');
    cameraAttempts.push(guarded?'B':'A');
    usbStarts++;
    if(usbStage)await usbStage(onStage);
    const error=cameraFailureFor?.(guarded) ?? cameraError;
    this.openDevice=error?undefined:this.findDevice();
    this.calibrationError=error?'':calibrationError;
    return error;
  }
  async stop(){this.calibrationError='';this.openDevice=undefined;}
  diagText(){return 'simulated USB diagnostics';}
}
class Detector {async init(){await detectorInit();} async run(){return {rgba:new ArrayBuffer(640*480*4),boxes};}}
const statusUuid='0000FFE3-0000-1000-8000-00805F9B34FB';
const serviceUuid='0000FFE0-0000-1000-8000-00805F9B34FB';
const frameUuid='0000FFE1-0000-1000-8000-00805F9B34FB';
const logUuid='0000FFE4-0000-1000-8000-00805F9B34FB';
class GattClient {
  listeners=new Map();
  on(event, callback){this.listeners.set(event,callback);}
  off(event){this.listeners.delete(event);}
  connect(){if(!stallConnect)this.listeners.get('BLEConnectionStateChange')({state:2});}
  disconnect(){}
  close(){}
  async getServices(){
    if(discoverServices)return discoverServices();
    return [{serviceUuid,characteristics:[statusUuid,frameUuid,logUuid].map(characteristicUuid=>({characteristicUuid}))}];
  }
  async setCharacteristicChangeNotification(){if(subscribeStatus)return subscribeStatus();}
  async writeCharacteristicValue(frame){
    if(writeGattFrame)return writeGattFrame(frame);
    sent.push(new Uint8Array(frame.characteristicValue));
  }
  ack(){this.listeners.get('BLECharacteristicChange')?.(ackEvent());}
  pressButton(){this.listeners.get('BLECharacteristicChange')?.(buttonEvent());}
}
const ackEvent=()=>({characteristicUuid:statusUuid,characteristicValue:Uint8Array.of(1).buffer});
const buttonEvent=()=>({characteristicUuid:statusUuid,characteristicValue:Uint8Array.of(4,0).buffer});
const sdkSpeech={
  speechRecognizer:{async createEngine(params){
    assert.equal(params.online,1);
    if(!speechAvailable)throw new Error('Offline ASR unavailable in this case');
    return {
      setListener(listener){this.listener=listener;},
      startListening(params){
        if(failStart)throw new Error('simulated start failure');
        assert.equal(playback,undefined,'microphone must not open during playback');
        recordings.push({id:params.sessionId,listener:this.listener,cancelled:false});
      },
      cancel(id){const recording=recordings.findLast(r=>r.id===id);if(recording)recording.cancelled=true;},
      shutdown(){}
    };
  }},
  textToSpeech:{async createEngine(params){
    assert.equal(params.online,1);
    return {
      setListener(listener){this.listener=listener;},
      speak(text,params){
        assert(!recordings.at(-1)||recordings.at(-1).cancelled,'playback must not start during capture');
        spoken.push(text);
        playback={id:params.requestId,listener:this.listener};
      },
      stop(){playback=undefined;},
      shutdown(){}
    };
  }}
};
const timers=new Map();
let timerSequence=0;
function setTimer(fn,delay){
  timers.set(++timerSequence,{fn,delay});
  return timerSequence;
}
function fireTimer(delay){
  const entry=[...timers].find(([,timer])=>timer.delay===delay);
  assert(entry,`expected active timer with delay ${delay}`);
  timers.delete(entry[0]);
  entry[1].fn();
}
const settle=()=>new Promise(resolve=>setImmediate(resolve));
async function finishPlayback(){
  const current=playback;
  if(current){
    playback=undefined;
    current.listener.onComplete(current.id,{type:1});
  }
  await settle();
}
async function startRecording(){
  fireTimer(180);
  await settle();
  const recording=recordings.at(-1);
  recording.listener.onStart(recording.id,'startListening success');
  return recording;
}
async function recognize(recording,text){
  recording.listener.onResult(recording.id,{result:text,isLast:true});
  await settle();
}
const stubs={
  '@kit.AbilityKit':{UIAbility:class {},abilityAccessCtrl:{createAtManager:()=>({
    checkAccessTokenSync:()=>allowBluetooth?0:-1,
    requestPermissionsFromUser:async()=>{
      if(requestAppPermission)return requestAppPermission();
      if(rejectPermissions)throw new Error('simulated permission request error');
      return {authResults:[0,allowBluetooth?0:-1]};
    }
  })}},
  '@kit.ArkTS':{util:{Base64Helper:class {encodeToStringSync(bytes){return Buffer.from(bytes).toString('base64');}}}},
  '@kit.BasicServicesKit':{deviceInfo:{apiAvailable:()=>true},commonEventManager:{
    Support:{COMMON_EVENT_USB_DEVICE_ATTACHED:usbAttachEvent},
    createSubscriberSync:info=>info,
    subscribe(subscriber,callback){usbSubscribers.set(subscriber,callback);},
    unsubscribe(subscriber){usbSubscribers.delete(subscriber);},
  },usbManager:{
    getDevices:()=>usbDevices,hasRight:()=>hasUsbRight,
    requestRight:()=>{usbPermissionCalls++;return requestUsbRight();},
    connectDevice:device=>{usbPipeOpens++;return {busNum:device.busNum,devAddress:device.devAddress};},
    claimInterface:()=>0,setInterface:()=>0,releaseInterface:()=>0,closePipe:pipe=>{closeUsbPipe?.(pipe);return 0;},
    usbControlTransfer:(...args)=>controlTransfer(...args),
    UsbTransferFlags:{USB_TRANSFER_SHORT_NOT_OK:1},UsbEndpointTransferType:{TRANSFER_TYPE_ISOCHRONOUS:1},
    UsbTransferStatus:{TRANSFER_COMPLETED:0,TRANSFER_ERROR:1,TRANSFER_CANCELED:3,TRANSFER_NO_DEVICE:5},
    usbSubmitTransfer:params=>submitIso(params),usbCancelTransfer:params=>cancelIso(params),
  }},
  '@kit.CoreSpeechKit':sdkSpeech,
  '@kit.ConnectivityKit':{
    ble:{on(_event,callback){scanListener=callback;},off(){scanListener=undefined;},
      startBLEScan(){},stopBLEScan(){},createGattClientDevice(deviceId){connectedDeviceId=deviceId;client=new GattClient();return client;},
      ScanDuty:{SCAN_MODE_LOW_LATENCY:1},GattWriteType:{WRITE:1}},
    constant:{ProfileConnectionState:{STATE_CONNECTED:2,STATE_DISCONNECTED:0}}
  },
  'libentry.so':{default:core},'../usb/Cs30Usb':{Cs30Usb:Usb},
  './FindDetector':{FindDetector:Detector,overlap:(a,b)=>{
    const s=Math.max(0,Math.min(a.x1,b.x1)-Math.max(a.x0,b.x0))*Math.max(0,Math.min(a.y1,b.y1)-Math.max(a.y0,b.y0));
    return s/Math.max(1,(a.x1-a.x0)*(a.y1-a.y0)+(b.x1-b.x0)*(b.y1-b.y0)-s);}}
};
const cache=new Map();
function load(file, transform=source=>source){
  if(cache.has(file))return cache.get(file);
  const source=transform(fs.readFileSync(file,'utf8'));
  const compiled=ts.transpileModule(source,{fileName:file.replace(/\.ets$/,'.ts'),
    compilerOptions:{module:ts.ModuleKind.CommonJS,target:ts.ScriptTarget.ES2021,experimentalDecorators:true}}).outputText;
  const module={exports:{}};cache.set(file,module.exports);
  const requireLocal=(name)=>name in stubs?stubs[name]:load(path.resolve(path.dirname(file),name+'.ets'));
  class Clock extends Date {static now(){return now;}}
  vm.runInNewContext(compiled,{module,exports:module.exports,require:requireLocal,console,
    Uint8Array,ArrayBuffer,Date:Clock,setTimeout:setTimer,clearTimeout:(id)=>timers.delete(id),setInterval:()=>0,clearInterval:()=>{},
    ObservedV2:(c)=>c,Trace:()=>{},Entry:(c)=>c,ComponentV2:(c)=>c,Local:()=>{},getContext:()=>({})},{filename:file});
  return module.exports;
}

function openEntry(bundleName){
  const EntryAbility=load(path.join(root,'entryability/EntryAbility.ets')).default;
  let page, keepScreenOn;
  const ability=new EntryAbility();
  ability.context={applicationInfo:{name:bundleName}};
  ability.onWindowStageCreate({
    getMainWindowSync:()=>({setWindowSystemBarProperties:async()=>{},
      setWindowKeepScreenOn:async enabled=>{keepScreenOn=enabled;}}),
    loadContent:(route,callback)=>{page=route;callback({code:0});}
  });
  assert.equal(keepScreenOn,true,'the demo window stays awake while waiting');
  return page;
}

function openHome(){
  const page=openEntry('com.lingtouch.companion');
  assert.equal(page,'pages/Home');
  // Transpile only the production lifecycle and state; DevEco compiles the ArkUI builders.
  const {Home}=load(path.join(root,page+'.ets'),source=>{
    const builders=source.indexOf('  @Builder');
    assert(builders>0);
    return source.slice(0,builders).replace('struct Home','export class Home')+'}';
  });
  const home=new Home();
  home.aboutToAppear();
  return home;
}

async function testStandaloneFind(){
  timers.clear();
  const page=openEntry('com.lingtouch.companion.findtest');
  assert.equal(page,'pages/FindTest');
  const {FindTest}=load(path.join(root,page+'.ets'),source=>source
    .slice(0,source.indexOf('  build()')).replace('struct FindTest','export class FindTest')+'}');
  const test=new FindTest();
  const oldPosition=nextPosition, oldBoxes=boxes, oldRequest=requestAppPermission;
  const beforeTravel=travelJobs.length, beforeResets=historyResets, beforeSpeech=spoken.length, beforeWrites=sent.length;
  let permissionRequests=0;
  requestAppPermission=async()=>{permissionRequests++;return {authResults:[0,0]};};
  try {
    test.aboutToAppear();
    await settle();
    assert.equal(nativeFindOnly,true);
    await test.session.tick();
    assert.equal(test.state.ready,true);
    assert.equal(test.session.submitTestTarget('鼠标'),'');
    boxes=[{x0:280,y0:250,x1:320,y1:280,score:.7}];
    nextPosition={...oldPosition,ok:false};
    await test.session.tick();
    assert.equal(test.state.testFrame.depthUnavailable,true);
    assert.equal(test.state.testFrame.position,undefined);
    nextPosition={...oldPosition,ok:true,near:false,shape_ready:false};
    await test.session.tick(); await test.session.tick();
    assert.equal(test.state.testFrame.position.near,false);
    nextPosition={...nextPosition,near:true};
    await test.session.tick();
    assert.equal(test.state.testFrame.position.near,true);
    assert.equal(test.state.testFrame.position.shape_ready,false);
    nextPosition={...nextPosition,shape_ready:true,cells:'1'.repeat(54)};
    await test.session.tick();
    assert.equal(test.state.testFrame.position.cells,'1'.repeat(54));
    test.session.end();
    assert.equal(test.state.testFrame,undefined);
  } finally {
    test.aboutToDisappear();
    requestAppPermission=oldRequest;
    nextPosition=oldPosition;
    boxes=oldBoxes;
    timers.clear();
  }
  assert.deepEqual([permissionRequests,travelJobs.length,historyResets,spoken.length,sent.length],
    [0,beforeTravel,beforeResets,beforeSpeech,beforeWrites]);
  console.log('PASS: the independent test product opens the find-only page and reports depth, near/shape transitions and raw cells.');
}

async function testModelStartup(encodeNewBoard){
  timers.clear();
  let rejectModel;
  detectorInit=()=>new Promise((_resolve,reject)=>{rejectModel=reject;});
  const home=openHome();await settle();
  const session=home.session;
  assert.equal(home.state.mode,'travel');
  assert.equal(home.state.preparing,false,'USB opens while model initialization is pending');
  stallConnect=true;
  session.handle.connect('stalled-handle');
  const stalled=client;
  assert.equal(home.state.handleStatus,'connecting');
  await session.reconnect();
  assert.equal(home.state.handleStatus,'scanning','manual reconnect can restart a stalled GATT connection');
  assert.equal(stalled.listeners.size,0,'manual reconnect releases the stalled GATT client');
  stallConnect=false;
  session.handle.connect('model-failure-handle');await settle();client.ack();
  const jobCount=travelJobs.length;
  fireTimer(100);await settle();
  assert.equal(travelJobs.length,jobCount+1,'pending model cannot hold up default travel');
  rejectModel(new Error('simulated model load failure'));await settle();
  const cells='1'+'0'.repeat(53);
  travelJobs.at(-1).resolve({cells,error:''});await settle();
  assert.deepEqual(sent.at(-1),encodeNewBoard(cells,false,false).bytes);
  assert.equal(home.state.cameraStatus,'已就绪');
  assert.equal(home.state.cameraError,'');
  assert.equal(home.state.handleStatus,'connected');
  assert.equal(home.state.sentence,'出行点阵已就绪');
  client.ack();
  session.selectMode('find');client.ack();
  assert.match(home.state.findError,/寻物模型加载失败.*simulated model load failure/);
  session.chooseTarget(39);
  assert.equal(home.state.active,false,'an unavailable model cannot start a search');
  assert.equal(home.state.voicePending,false);
  session.selectMode('travel');client.ack();
  fireTimer(100);await settle();
  assert.equal(travelJobs.length,jobCount+2);
  travelJobs.at(-1).resolve({cells,error:''});await settle();client.ack();
  home.aboutToDisappear();client.ack();
  detectorInit=async()=>{};
  console.log('PASS: EntryAbility → Home starts camera, travel and BLE with model init pending or rejected; find surfaces the model failure.');
}

async function testConnectionRecovery(){
  timers.clear();
  const {HandleLink,HandleCallbacks}=load(path.join(root,'device/HandleLink.ets'));
  const handle=new HandleLink(new HandleCallbacks());
  handle.scanAndConnect();
  fireTimer(8000);
  assert.match(handle.lastError,/自动重扫/);
  fireTimer(3000);
  scanListener([{deviceId:'old-board',deviceName:'LingChu-Tactile',rssi:-20}]);
  fireTimer(8000);
  assert.match(handle.lastError,/旧版手柄 LingChu-Tactile/);
  fireTimer(3000);
  scanListener([{deviceId:'handle-booted-late',deviceName:'LingTouch-PCB12',rssi:-42},
    {deviceId:'stronger-unnamed-board',rssi:-20}]);
  stallConnect=true;
  fireTimer(8000);
  const stalled=client;
  assert.equal(connectedDeviceId,'handle-booted-late','the new firmware name beats a stronger unnamed FFE0 device');
  assert.equal(handle.state,'connecting');
  fireTimer(10000);
  assert.equal(stalled.listeners.size,0);
  assert.match(handle.lastError,/GATT 连接.*超时/);
  fireTimer(3000);
  scanListener([{deviceId:'handle-booted-late',rssi:-42}]);
  stallConnect=false;
  fireTimer(8000);await settle();
  assert.equal(handle.state,'connected');
  assert.match(handle.lastError,/GATT 连接.*超时/);
  handle.show(new Uint8Array(10));client.ack();
  assert.equal(handle.lastError,'');
  handle.disconnect();
  assert.equal(timers.size,0);

  allowBluetooth=false;
  rejectPermissions=true;
  const home=openHome();await settle();
  rejectPermissions=false;
  assert.equal(home.session.streaming,true,'permission request error leaves USB available');
  assert.match(home.state.handleError,/蓝牙权限.*simulated permission request error/);
  home.session.close();

  let finishPermission;
  requestAppPermission=()=>new Promise(resolve=>{finishPermission=resolve;});
  const pendingHome=openHome();await settle();
  assert.equal(pendingHome.state.preparing,false,'a pending app permission prompt cannot block USB');
  await pendingHome.session.tick();
  assert.equal(pendingHome.state.ready,true);
  fireTimer(15000);
  assert.match(pendingHome.state.handleError,/蓝牙权限.*15 秒/);
  finishPermission({authResults:[0,0]});await settle();
  assert.equal(pendingHome.state.handleStatus,'scanning');
  assert.match(pendingHome.state.handleError,/蓝牙权限.*15 秒/);
  pendingHome.session.handle.connect('granted-late');await settle();client.ack();
  assert.equal(pendingHome.state.handleError,'');
  pendingHome.aboutToDisappear();client.ack();
  requestAppPermission=undefined;
  allowBluetooth=true;
  console.log('PASS: late BLE advertising, stalled GATT connection, rejected/pending app permissions, and independent USB startup.');
}

async function testHandleStages(){
  timers.clear();
  const home=openHome();await settle();
  const handle=home.session.handle;
  discoverServices=async()=>[];
  handle.connect('missing-service');await settle();
  assert.match(home.state.handleError,/FFE0 服务发现.*FFE0/);
  fireTimer(3000);
  assert.equal(home.state.handleStage,'扫描广播');
  assert.match(home.state.handleError,/FFE0 服务发现/,'retry scan keeps previous failure on Home');
  discoverServices=undefined;
  let finishSubscription;
  subscribeStatus=()=>new Promise(resolve=>{finishSubscription=resolve;});
  handle.connect('pending-subscription');await settle();
  assert.equal(home.state.handleStage,'FFE3 订阅');
  assert.equal(home.state.handleStatus,'connecting','the handle is still preparing its frame channel');
  assert.equal(home.handleConnectionText(),'蓝牙已连接','Home shows the actual GATT connection during subscription');
  fireTimer(10000);
  assert.match(home.state.handleError,/FFE3 订阅.*超时/);
  assert.equal(home.handleConnectionText(),'蓝牙未连接');
  assert.match(home.state.handleLastConnection,/GATT 已连接/);
  finishSubscription();await settle();
  assert.equal(home.state.handleStatus,'disconnected','late subscription cannot restore a timed-out client');

  subscribeStatus=async()=>{throw {code:2900099,message:'subscription rejected'};};
  handle.connect('rejected-subscription');await settle();
  assert.match(home.state.handleError,/FFE3 订阅.*2900099.*subscription rejected/);
  subscribeStatus=undefined;
  writeGattFrame=async()=>{throw {code:2900098,message:'write rejected'};};
  handle.connect('rejected-write');await settle();
  assert.match(home.state.handleError,/FFE1 写入.*2900098.*write rejected/);
  writeGattFrame=()=>new Promise(()=>{});
  fireTimer(3000);await settle();
  fireTimer(1500);
  assert.match(home.state.handleError,/FFE1 写入.*1500 ms/);
  writeGattFrame=undefined;
  fireTimer(3000);await settle();
  assert.match(home.state.handleError,/FFE1 写入/);
  client.ack();
  assert.equal(home.state.handleError,'');
  home.aboutToDisappear();client.ack();
  console.log('PASS: Home reports service, subscription timeout/rejection, and frame write failures through retry until ACK.');
}

async function testHandleDisplayDuringCameraRetry(){
  timers.clear();
  cameraError='USB 控制请求（步骤 0）：usbControlTransfer 返回 -1';
  const home=openHome();await settle();
  const session=home.session;
  let finishSubscription;
  subscribeStatus=()=>new Promise(resolve=>{finishSubscription=resolve;});
  session.handle.connect('connected-without-frames');await settle();
  const subscribedClient=client;
  assert.equal(home.handleConnectionText(),'蓝牙已连接');
  assert.match(home.state.handleStage,/FFE3 订阅/);
  await session.reconnect();
  assert.equal(client,subscribedClient);
  assert.equal(subscribedClient.listeners.size,2,'CS30 retry keeps the existing GATT handshake alive');
  assert.match(home.state.cameraError,/步骤 0/);
  finishSubscription();await settle();
  assert.equal(home.handleConnectionText(),'蓝牙已连接');
  assert.match(home.state.handleStage,/FFE3 刷新 ACK/);
  fireTimer(1500);
  assert.equal(home.handleConnectionText(),'蓝牙未连接');
  assert.match(home.state.handleLastConnection,/FFE3 已订阅/);
  assert.match(home.state.handleError,/确认超时/);
  subscribeStatus=undefined;
  fireTimer(3000);await settle();
  assert.equal(home.handleConnectionText(),'蓝牙已连接','previous ACK error cannot hide a new native connection');
  assert.match(home.state.handleError,/确认超时/);
  client.ack();
  assert.equal(home.state.handleStage,'已收到刷新 ACK');
  cameraError='';
  home.aboutToDisappear();client.ack();
  console.log('PASS: Home keeps GATT status visible while subscribing, awaiting ACK, and retrying an independent CS30 failure.');
}

async function testUsbStartup(){
  timers.clear();
  const {Cs30Usb}=load(path.join(root,'usb/Cs30Usb.ets'));
  const usb=new Cs30Usb();
  const stages=[];
  const start=()=>usb.startSubmitTransfer(stage=>stages.push(stage));
  const missing=start();await settle();
  for(let i=0;i<4;i++){fireTimer(300);await settle();}
  assert.match(await missing,/USB 枚举.*2207:0016/);
  assert.match(stages.join(' '),/USB 枚举/);

  const camera={vendorId:0x2207,productId:0x16,name:'cs30',busNum:1,devAddress:2,
    configs:[{interfaces:[{id:0,alternateSetting:0}]}]};
  usbDevices=[camera];
  hasUsbRight=false;
  let resolveUsbPermission;
  requestUsbRight=()=>new Promise(resolve=>{resolveUsbPermission=resolve;});
  const pending=start();await settle();
  fireTimer(15000);
  assert.match(await pending,/USB 权限.*超时/);
  assert.equal(usbPipeOpens,0);
  const retry=start();await settle();
  assert.equal(usbPermissionCalls,1,'retry does not spawn a second pending permission prompt');
  resolveUsbPermission(false);
  assert.match(await retry,/USB 权限/);
  assert.equal(usbPipeOpens,0);

  const replaced=start();await settle();
  usbDevices=[{...camera,devAddress:3}];
  resolveUsbPermission(true);
  assert.match(await replaced,/USB 权限.*重新枚举/);
  assert.equal(usbPipeOpens,0,'a replaced USB device is not opened using an earlier permission result');
  usbDevices=[camera];

  hasUsbRight=true;
  startupSteps=[{kind:'control',isIn:true,length:2,requestType:0xa1,request:0x81,value:0xcb00,index:0x600,settleMs:0}];
  controlTransfer=async()=>-9;
  assert.match(await start(),/USB 控制请求.*0x81.*-9.*用时.*USB 地址 1:2.*仍在该地址/);
  controlTransfer=async()=>{usbDevices=[];return -1;};
  assert.match(await start(),/返回 -1.*系统已枚举不到 CS30/);
  usbDevices=[camera];
  controlTransfer=async()=>new Promise(()=>{});
  const stalled=start();await settle();
  fireTimer(16000);
  assert.match(await stalled,/USB 控制请求.*0x81.*超时/);
  controlTransfer=async()=>2;
  assert.equal(await start(),'');
  await usb.stop();
  usbDevices=[];
  assert.equal(timers.size,0);
  console.log('PASS: production USB startup distinguishes missing enumeration, unresolved/denied permission, and control failure/timeout, then retries successfully.');
}

async function testIsoStartupRecovery(){
  timers.clear();
  const {Cs30Usb}=load(path.join(root,'usb/Cs30Usb.ets'));
  const usb=new Cs30Usb();
  const camera={vendorId:0x2207,productId:0x16,name:'cs30',busNum:1,devAddress:2,
    configs:[{interfaces:[{id:0,alternateSetting:0},{id:1,alternateSetting:0},{id:1,alternateSetting:1}]}]};
  startupSteps=[{kind:'alt',interfaceNumber:1,altSetting:1,settleMs:0},
    {kind:'queue_iso',isoTransfers:10,isoPackets:32,isoTransferBytes:98304,isoTimeoutMs:5000,settleMs:0}];
  const ioError={code:14400012,message:'Transmission I/O error.'};
  for(const outcome of ['recover','repeat','detach']){
    usbDevices=[camera];
    const firstOpen=usbPipeOpens+1;
    const active=new Set(), cancelling=new Set();
    let firstSubmissions=0,secondSubmissions=0,closedPipes=0;
    cancelIso=params=>{
      assert(active.has(params));
      assert(!cancelling.has(params));
      cancelling.add(params);
    };
    const finishCancel=params=>{
      assert(cancelling.delete(params));
      assert(active.delete(params));
      params.callback(undefined,{status:3});
    };
    closeUsbPipe=()=>{
      assert.equal(active.size,0,'pending requests must be cancelled before closing the pipe');
      closedPipes++;
    };
    submitIso=params=>{
      assert.equal(params.endpoint,0x82);
      const first=usbPipeOpens===firstOpen;
      if(first && ++firstSubmissions===3){
        if(outcome==='detach')usbDevices=[];
        throw ioError;
      }
      if(!first){
        assert.equal(closedPipes,1,'the first pipe must be closed before resubmission');
        secondSubmissions++;
        if(outcome==='repeat')throw ioError;
      }
      active.add(params);
    };
    const attempt=usb.startSubmitTransfer();await settle();
    assert.equal(cancelling.size,2);
    const [first, last]=cancelling;
    finishCancel(first);
    await settle();
    assert.equal(closedPipes,0,'the pipe stays open until the last cancellation callback');
    assert.equal(secondSubmissions,0);
    finishCancel(last);
    await settle();
    const result=await attempt;
    assert.equal(firstSubmissions,3);
    if(outcome==='recover'){
      assert.equal(result,'');
      assert.equal(secondSubmissions,10);
      const stop=usb.stop();
      const otherStop=usb.stop();
      for(const params of cancelling)finishCancel(params);
      await Promise.all([stop,otherStop]);
    }else{
      assert.match(result,/端点 0x82.*第 3\/10.*14400012/);
      assert.equal(secondSubmissions,outcome==='repeat'?1:0);
      if(outcome==='repeat')assert.match(result,/重试.*第 1\/10/);
      else assert.match(result,/系统已枚举不到 CS30/);
    }
    assert.equal(timers.size,0);
  }
  usbDevices=[];
  closeUsbPipe=undefined;
  console.log('PASS: ISO I/O error cancels partial submissions, reopens once, and reports permanent failure or device loss.');
}

async function testCameraAttachRecovery(){
  timers.clear();
  cameraError='USB 枚举：没找到 CS30（2207:0016）';
  const home=openHome();await settle();
  const session=home.session;
  const subscriber=session.usbAttachSubscriber;
  const notify=usbSubscribers.get(subscriber);
  const attach=()=>notify(undefined,{event:usbAttachEvent});
  const startCount=usbStarts;
  usbDevices=[{vendorId:0x05e3,productId:0x0610,busNum:1,devAddress:3}];
  attach();await settle();
  assert.equal(usbStarts,startCount,'a hub event without CS30 does not retry');

  const camera={vendorId:0x2207,productId:0x16,busNum:1,devAddress:4};
  usbDevices.push(camera);
  cameraError='';
  attach();attach();await settle();
  assert.equal(usbStarts,startCount+1,'late CS30 attach opens once');
  assert.match(home.state.cameraError,/USB 枚举/,'previous error remains until a valid frame');
  await session.tick();
  assert.equal(home.state.cameraError,'');
  assert.equal(home.state.cameraStatus,'已就绪');
  attach();await settle();
  assert.equal(usbStarts,startCount+1,'an event for the same connected camera does not reopen the stream');

  usbDevices=[{...camera,devAddress:5}];
  attach();await settle();
  assert.equal(usbStarts,startCount+2,'re-enumerating at a new address restarts before the frame watchdog');
  home.aboutToDisappear();
  assert.equal(usbSubscribers.has(subscriber),false);
  attach();await settle();
  assert.equal(usbStarts,startCount+2,'late USB event after close is ignored');
  usbDevices=[];
  console.log('PASS: Home retries on actual late CS30 enumeration/replug without reopening on unrelated or repeated USB events.');
}

async function testCameraRetryStatus(){
  timers.clear();
  framesAvailable=false;
  cameraError='USB 枚举：没找到 CS30（2207:0016）';
  const home=openHome();await settle();
  const session=home.session;
  assert.equal(home.state.cameraStatus,'开流失败');
  let finishUsb;
  usbStage=onStage=>new Promise(resolve=>{onStage('USB 权限');finishUsb=resolve;});
  cameraError='';
  const reopening=session.reconnect();await settle();
  assert.equal(home.cameraConnectionText(),'正在准备');
  assert.match(home.state.cameraError,/USB 枚举/,'the current stage does not erase the last failure');
  finishUsb();await reopening;
  usbStage=undefined;
  assert.match(home.state.cameraError,/USB 枚举/);
  const attempts=cameraAttempts.length;
  now+=3100;session.checkFreshness();
  await settle();
  assert.deepEqual(cameraAttempts.slice(attempts),['B'],'missing the first frame tries B once');
  now+=3100;session.checkFreshness();
  assert.equal(home.state.cameraStatus,'未收到首帧');
  assert.match(home.state.cameraError,/RGB-D 首帧.*simulated USB diagnostics/,'new frame failure replaces previous USB failure');
  framesAvailable=true;await session.tick();
  assert.equal(home.state.cameraStatus,'已就绪');
  assert.equal(home.state.cameraError,'');
  usbStage=undefined;
  home.aboutToDisappear();
  console.log('PASS: Home keeps camera errors during retry, replaces them with first-frame diagnostics, and clears on valid RGB-D.');
}

async function testCameraFallback(){
  timers.clear();
  const before=cameraAttempts.length;
  const home=openHome();await settle();
  await home.session.tick();
  assert.deepEqual(cameraAttempts.slice(before),['A']);
  assert.equal(home.cameraConnectionText(),'已就绪');
  home.aboutToDisappear();

  cameraFailureFor=guarded=>guarded?'':'A: simulated control error';
  const fallback=openHome();await settle();await fallback.session.tick();
  assert.deepEqual(cameraAttempts.slice(before),['A','A','B']);
  assert.equal(fallback.cameraConnectionText(),'已就绪');
  simulatedTransportIssue='USB 等时传输队列已耗尽';
  const opens=usbStarts;
  fallback.session.checkFreshness();await fallback.session.tick();
  assert.equal(fallback.cameraConnectionText(),'等待画面');
  assert.match(fallback.state.cameraError,/队列已耗尽/);
  assert.equal(usbStarts,opens);
  simulatedTransportIssue='';
  await fallback.session.reconnect();await fallback.session.tick();
  assert.deepEqual(cameraAttempts.slice(before),['A','A','B','A','B']);
  fallback.aboutToDisappear();

  cameraFailureFor=()=> 'simulated open error';
  const failed=openHome();await settle();
  now+=4000;failed.session.checkFreshness();await settle();
  assert.deepEqual(cameraAttempts.slice(before),['A','A','B','A','B','A','B']);
  assert.equal(failed.cameraConnectionText(),'等待画面');
  failed.aboutToDisappear();
  cameraFailureFor=undefined;
  console.log('PASS: Home tries A once, falls back to B once, and keeps USB errors off the demo UI.');
}

async function testLatestSpokenDirection(){
  timers.clear();
  const home=openHome();await settle();
  const session=home.session;
  session.selectMode('find',false);
  await session.tick();
  const savedPosition=nextPosition;
  const savedBoxes=boxes;
  boxes=[{x0:272,y0:230,x1:315,y1:295,score:.9}];
  const beforeStart=spoken.length;
  session.chooseTarget(39);
  assert.equal(spoken.length,beforeStart,'starting a search is only shown on screen');
  nextPosition={...savedPosition,near:false,x:0,bearing:0,distance:1.1};
  await session.tick();await session.tick();
  assert.match(spoken.at(-1),/瓶子在正前方，约1.1米/);
  now+=2600;
  nextPosition={...savedPosition,near:false,x:.5,bearing:22,distance:1.0};
  await session.tick();
  now+=650;
  nextPosition={...savedPosition,near:true,x:-.2,bearing:-22,distance:.55};
  await session.tick();
  await finishPlayback();
  assert.match(spoken.at(-1),/瓶子在左前方，约0.6米/,'playback reads the latest confirmed position');
  const interruptedPlayback=playback;
  session.talk();
  assert.equal(playback,undefined,'the talk button stops the previous playback');
  assert.equal(session.state.listening,false,'the echo guard precedes recording');
  interruptedPlayback.listener.onComplete(interruptedPlayback.id,{type:1});
  assert.equal([...timers.values()].filter(t=>t.delay===180).length,1,'late playback callback cannot start a second recording');
  await recognize(await startRecording(),'再说一遍');
  await finishPlayback();
  const beforeLost=spoken.length;
  boxes=[];
  now+=3100;session.checkFreshness();
  assert.equal(spoken.length,beforeLost,'loss of target does not add another prompt');
  nextPosition=savedPosition;
  boxes=savedBoxes;
  home.aboutToDisappear();
  console.log('PASS: overlapping find updates speak the latest position, and lost target prompts stay silent.');
}

async function testStalledFind(encodeNewBoard){
  timers.clear();
  const home=openHome();await settle();
  const session=home.session;
  session.handle.connect('stalled-find-handle');await settle();client.ack();
  session.selectMode('find');client.ack();
  fireTimer(100);await settle();
  session.chooseTarget(41);
  let finishFirst, inferenceCalls=0;
  session.detector.run=()=>{
    inferenceCalls++;
    return new Promise(resolve=>{if(inferenceCalls===1)finishFirst=resolve;});
  };
  fireTimer(100);await settle();
  const exposure=pinnedPair;
  now+=150;fireTimer(100);await settle();
  assert.equal(inferenceCalls,1,'only one job may access the model tensors');
  assert(home.session.pairId>exposure,'preview consumes fresh exposures while inference is pending');
  assert.equal(pinnedPair,exposure,'preview cannot overwrite the retained native RGB-D pair');
  const beforeLocate=locateCalls;
  finishFirst({rgba:new ArrayBuffer(640*480*4),boxes});await settle();
  assert.equal(locateCalls,beforeLocate+1,'normal asynchronous inference still locates against its exposure');
  fireTimer(100);await settle();
  assert.equal(inferenceCalls,2);
  now+=3100;fireTimer(100);await settle();session.checkFreshness();
  assert.equal(home.state.cameraStatus,'已就绪','hung find inference is not a camera outage');
  assert.match(home.state.findError,/识别响应超时/);
  const originalUsbStarts=usbStarts;
  const originalClient=client;
  const originalJobCount=travelJobs.length;
  session.selectMode('travel');client.ack();
  fireTimer(100);await settle();
  assert.equal(travelJobs.length,originalJobCount+1,'travel starts before the old inference ever settles');
  const cells='0'.repeat(53)+'1';
  travelJobs.at(-1).resolve({cells,error:''});await settle();
  assert.deepEqual(sent.at(-1),encodeNewBoard(cells,false,false).bytes);
  assert.equal(home.state.sentence,'出行点阵已就绪');
  assert.equal(usbStarts,originalUsbStarts);
  assert.equal(client,originalClient);
  client.ack();await finishPlayback();

  framesAvailable=false;
  now+=3100;fireTimer(100);await settle();session.checkFreshness();
  assert.equal(home.state.cameraStatus,'画面中断','an actual interruption still triggers the watchdog');
  assert.deepEqual(sent.at(-1),new Uint8Array(10),'a camera outage still clears the held travel grid');
  client.ack();
  await session.reconnect();
  framesAvailable=true;
  fireTimer(100);await settle();
  assert.equal(usbStarts,originalUsbStarts+1);
  assert.equal(home.state.cameraStatus,'已就绪');
  assert.equal(travelJobs.length,originalJobCount+2,'USB reopen can consume new frames while the old inference is still pending');
  travelJobs.at(-1).resolve({cells,error:''});await settle();
  assert.deepEqual(sent.at(-1),encodeNewBoard(cells,false,false).bytes);
  client.ack();home.aboutToDisappear();client.ack();
  console.log('PASS: slow find retains its exposure; hung find leaves preview live and travel writes fresh cells both after switching and after USB reopen.');
}
async function testExitAfterRefreshTimeout(FindSession){
  const raised=Uint8Array.of(1,0,0,0,0,0,0,0,0,0);
  const newer=Uint8Array.of(2,0,0,0,0,0,0,0,0,0);
  const flat=new Uint8Array(10);
  for(const writable of [true,false]){
    const session=new FindSession();
    await session.start({});
    const handle=session.handle;
    handle.connect('exit-handle');await settle();
    const closingClient=client;
    closingClient.ack();
    handle.show(raised,1);closingClient.ack();
    assert.deepEqual(sent.at(-1),raised,'a confirmed raised frame is already on the handle');
    handle.show(newer,2);
    assert.deepEqual(sent.at(-1),newer,'another raised frame is awaiting a refresh ACK');
    handle.show(raised,3);
    const shown=handle.framesShown;
    const previousWrites=sent.length;
    const staleNotify=closingClient.listeners.get('BLECharacteristicChange');
    session.close();
    assert.equal(sent.length,previousWrites,'exit waits for the in-flight refresh first');

    if(writable){
      const write=closingClient.writeCharacteristicValue.bind(closingClient);
      let finishWrite;
      closingClient.writeCharacteristicValue=async (frame,type)=>{
        await write(frame,type);
        await new Promise(resolve=>{finishWrite=resolve;});
      };
      fireTimer(1500);await settle();
      assert.equal(sent.length,previousWrites+1,'timeout still writes exactly one exit frame');
      assert.deepEqual(sent.at(-1),flat,'the timeout fallback writes ten zero bytes');
      assert.equal(handle.state,'connected','exit waits for the GATT write result');
      staleNotify(ackEvent());
      assert.equal(handle.framesShown,shown,'the ambiguous ACK does not count as a frame refresh');
      assert.equal(handle.state,'connected','the late ACK cannot confirm the exit frame or close the link');
      finishWrite();await settle();
      assert.equal(handle.state,'disconnected','exit closes after GATT completes without a refresh ACK');
    }else{
      closingClient.listeners.get('BLEConnectionStateChange')({state:0});
      assert.equal(handle.state,'disconnected');
      assert(![...timers.values()].some(timer=>timer.delay===1500),'link loss cancels the refresh timer');
      staleNotify(ackEvent());
      if([...timers.values()].some(timer=>timer.delay===3000)){fireTimer(3000);await settle();}
      assert.equal(client,closingClient,'exit does not reconnect after the link drops');
      assert.equal(sent.length,previousWrites,'no flat frame can be written after the link drops');
      assert.equal(handle.framesShown,shown,'a callback from the lost link cannot confirm a frame');
    }
  }
  console.log('PASS: exit refresh timeout writes one unconfirmed flat frame on writable GATT; late ACK ignored; disconnected GATT writes nothing.');
}

async function testCalibrationAndCancel(){
  timers.clear();
  const reason='没有可用的 640×480 相机标定：标定 0 没收全';
  calibrationError=reason;
  const before={jobs:travelJobs.length,locate:locateCalls,recordings:recordings.length};
  const home=openHome();await settle();
  const session=home.session;
  await session.tick();
  assert.equal(home.state.cameraStatus,'标定失败');
  assert.equal(home.state.cameraError,reason);
  assert.equal(home.state.ready,false);
  assert(home.state.preview.startsWith('data:image/jpeg;base64,'));
  assert.equal(travelJobs.length,before.jobs);
  session.selectMode('find');
  session.chooseTarget(41);
  await session.tick();
  assert.equal(home.state.sentence,'等待相机画面');
  assert.equal(home.state.active,false);
  assert.equal(home.state.voicePending,false);
  assert.equal(locateCalls,before.locate);
  assert.equal(recordings.length,before.recordings);

  calibrationError='';
  const starts=usbStarts;
  await session.reconnect();
  assert.equal(usbStarts,starts+1,'a live stream with invalid calibration can be restarted');
  await session.tick();
  assert.equal(home.state.cameraStatus,'已就绪');
  assert.equal(home.state.cameraError,'');
  assert.equal(home.state.ready,true);
  await recognize(await startRecording(),'别找杯子了');
  assert.equal(home.state.active,false);
  assert.equal(home.state.targetId,-1);
  assert.equal(home.state.sentence,'已结束寻物');
  await finishPlayback();

  session.talk();
  await recognize(await startRecording(),'帮我找杯子');
  assert.equal(home.state.active,true);
  assert.equal(home.state.targetId,41);
  await finishPlayback();
  session.talk();
  await recognize(await startRecording(),'不要再找杯子了');
  assert.equal(home.state.active,false);
  assert.equal(home.state.targetId,-1);
  assert.equal(home.state.sentence,'已结束寻物');
  await finishPlayback();
  home.aboutToDisappear();
  console.log('PASS: invalid calibration preserves preview, blocks guidance and recovers via reconnect; spoken cancellation takes priority over object names.');
}

async function run(){
  const {encodeNewBoard}=load(path.join(root,'device/NewBoardFrame.ets'));
  const bits=(frame)=>Array.from(frame).reduce((n,b)=>n+b.toString(2).split('1').length-1,0);
  const unique=new Set();
  for(let i=0;i<54;i++){
    const b=encodeNewBoard('0'.repeat(i)+'1'+'0'.repeat(53-i),false,false).bytes;
    assert.equal(b[9],0);assert.equal(bits(b),1);unique.add(Array.from(b).join(','));
  }
  assert.equal(unique.size,54);assert.equal(bits(encodeNewBoard('1'.repeat(54),false,false).bytes),20);
  const {FindSession}=load(path.join(root,'find/FindSession.ets'));
  const session=new FindSession();session.selectMode('find');await session.start({});
  session.handle.connect('demo-handle');await settle();client.ack();
  assert.equal(session.state.ready,false,'opening the USB stream is not readiness');
  assert.equal(recordings.length,0);
  frameAge=800;await session.tick();
  assert.equal(session.state.ready,false,'stale exposure cannot unlock the UI');
  frameAge=0;await session.tick();
  assert.equal(session.state.ready,true);
  assert(session.state.preview.startsWith('data:image/jpeg;base64,'));
  assert.equal(session.state.voicePending,true,'first fresh frame schedules one automatic ASR');
  assert.equal(session.state.listening,false,'do not prompt before the SDK starts recording');
  const automatic=await startRecording();
  assert.equal(session.state.listening,true);
  const beforeSearch=spoken.length;
  await recognize(automatic,'找香蕉');
  assert.equal(session.target.id,46);assert.equal(session.state.active,true);
  assert.equal(session.state.sentence,'正在找香蕉');
  assert.equal(spoken.length,beforeSearch);
  const before=locateCalls;
  await session.tick();assert.equal(locateCalls,before+1);assert.equal(bits(sent.at(-1)),0);
  boxes=[];await session.tick();
  boxes=[{x0:280,y0:250,x1:320,y1:280,score:.7}];
  await session.tick();assert.equal(session.locked,true,'2 of 3 with a missed middle frame confirms');
  assert.equal(locateCalls,before+3);
  assert.equal(sent.at(-1)[9],0);assert.equal(bits(sent.at(-1)),1);
  await finishPlayback();
  assert.match(spoken.at(-1),/香蕉在正前方，约0.6米/);
  await finishPlayback();
  assert(!spoken.includes('请触摸手柄上的形状'));
  client.ack();assert.equal(spoken.at(-1),'请触摸手柄上的形状');
  await finishPlayback();
  session.repeat();assert.equal(spoken.at(-1),'请触摸手柄上的形状');await finishPlayback();
  const oldCells=nextPosition.cells;
  nextPosition={...nextPosition,cells:'1'+'0'.repeat(53)};
  await session.tick();
  session.repeat();assert.match(spoken.at(-1),/香蕉在正前方/,'repeat waits for the latest shape ACK');
  client.ack();await finishPlayback();
  nextPosition={...nextPosition,cells:oldCells};
  boxes=[];now+=200;await session.tick();now+=200;await session.tick();
  assert.equal(bits(sent.at(-1)),1,'two brief misses hold the previous pattern');
  now+=900;session.checkFreshness();assert.equal(bits(sent.at(-1)),0,'expired position must clear');client.ack();
  boxes=[{x0:280,y0:250,x1:320,y1:280,score:.7}];
  nextPosition={...nextPosition,near:false,distance:1.5,forward:1.5};
  now+=2500;
  await session.tick();await session.tick();
  assert.equal(session.locked,true,'far target is confirmed');
  assert.equal(bits(sent.at(-1)),0,'confirmed far guidance stays flat');
  assert.match(session.lastGuidance, /请向前靠近$/);
  assert.equal(session.approachHint({...nextPosition, x: -.45, bearing: -8}), '请向左对准');
  assert.equal(session.approachHint({...nextPosition, x: .45, bearing: 8}), '请向右对准');
  let resolve;
  session.detector.run=()=>new Promise(r=>{resolve=r;});
  const beforeEnd=spoken.length;
  const pending=session.tick();await Promise.resolve();session.end();
  resolve({rgba:new ArrayBuffer(640*480*4),boxes});await pending;
  assert.equal(session.state.active,false);assert.equal(bits(sent.at(-1)),0,'cancel rejects in-flight result');
  assert.equal(spoken.length,beforeEnd,'ending a search is only shown on screen');
  assert.equal(playback,undefined,'ending a search stops current guidance');
  session.talk();assert.equal(session.state.voicePending,true);
  const beforeUnclear=spoken.length;
  const unclear=await startRecording();await recognize(unclear,'找不存在的东西');
  assert.equal(session.state.active,false);assert.match(session.state.voiceNotice,/直接选物品/);
  assert.equal(spoken.length,beforeUnclear,'unrecognized speech is visible without blocking the next try');
  await finishPlayback();
  session.talk();
  const manual=await startRecording();
  session.chooseTarget(41);
  assert.equal(manual.cancelled,true);
  assert.equal(session.state.targetId,41);
  assert.equal(session.state.active,true);
  assert.equal(session.state.sentence,'正在找杯子');
  await recognize(manual,'找香蕉');
  assert.equal(session.state.targetId,41,'late recognition cannot override manual choice');
  await finishPlayback();
  session.talk();
  const cancelled=await startRecording();
  session.end();
  assert.equal(session.state.listening,false);await recognize(cancelled,'找香蕉');
  assert.equal(session.state.active,false,'ending during ASR cannot restart the find');
  await finishPlayback();
  session.talk();const timedOut=await startRecording();
  timedOut.listener.onResult(timedOut.id,{result:'找瓶子',isLast:false});
  const beforeTimeout=spoken.length;
  fireTimer(8500);await settle();
  assert.equal(timedOut.cancelled,true);
  assert.equal(session.state.voicePending,false);
  assert.equal(session.state.active,false,'partial result cannot start a find on timeout');
  assert.match(session.state.voiceNotice,/听写超时/);
  timedOut.listener.onError(timedOut.id,1,'late error');await recognize(timedOut,'找香蕉');
  assert.equal(spoken.length,beforeTimeout,'timeout is only shown on screen');
  await finishPlayback();
  failStart=true;session.talk();fireTimer(180);await settle();failStart=false;
  assert.match(session.state.voiceNotice,/启动失败/);
  assert.equal(session.state.voicePending,false);
  session.chooseTarget(39);
  assert.equal(session.target.contactOnly,true);
  session.detector=new Detector();const calls=locateCalls;frameAge=800;
  await session.tick();assert.equal(locateCalls,calls,'stale exposures are rejected');
  session.close();client.ack();frameAge=0;

  const selection=new FindSession();selection.selectMode('find');await selection.start({});await settle();await selection.tick();
  selection.chooseTarget(39);fireTimer(180);await settle();await finishPlayback();
  const a={x0:100,y0:200,x1:140,y1:240,score:.9},b={x0:300,y0:200,x1:340,y1:240,score:.3};
  boxes=[a,b];distances.set(100,.7);distances.set(300,.4);
  await selection.tick();assert.equal(selection.previous.x0,100,'higher confidence wins over closer depth');
  await selection.tick();assert.equal(selection.locked,true);
  boxes=[{...b,score:.95},a];await selection.tick();
  assert.equal(locateLog.at(-1),100,'locked identity ignores a newly higher-confidence candidate');
  boxes=[b];now+=200;await selection.tick();
  assert.equal(selection.previous.x0,100,'unmatched same-class box cannot steal the lock');
  now+=1100;await selection.tick();assert.equal(selection.locked,false);assert.equal(selection.previous.x0,300);
  selection.close();

  const handleSession=new FindSession();handleSession.selectMode('find');
  await handleSession.start({});handleSession.handle.connect('demo-handle');await settle();client.ack();
  await handleSession.tick();handleSession.chooseTarget(41);fireTimer(180);await settle();await finishPlayback();
  boxes=[b];nextPosition={...nextPosition,near:true,distance:.55,forward:.55};
  await handleSession.tick();await handleSession.tick();await finishPlayback();
  const oldTag=handleSession.frameTag;
  const oldFrame=sent.at(-1);
  handleSession.chooseTarget(46);await finishPlayback();
  await handleSession.tick();await handleSession.tick();await finishPlayback();
  assert.equal(spoken.at(-1),'香蕉在正前方，约0.4米');
  const beforeAck=spoken.length;
  client.ack();
  assert.equal(spoken.length,beforeAck,'an old ACK for identical bytes cannot announce the new target');
  assert.notEqual(oldTag,handleSession.frameTag);
  assert.deepEqual(sent.at(-1),oldFrame);
  const staleNotify=client.listeners.get('BLECharacteristicChange');
  await settle();
  fireTimer(1500);
  assert.equal(handleSession.state.handleStatus,'disconnected');
  assert.match(handleSession.state.handleError,/确认超时/);
  fireTimer(3000);await settle();
  assert.equal(handleSession.state.handleStatus,'connected');
  assert.match(handleSession.state.handleError,/确认超时/,'resubscribing does not prove ACK recovery');
  staleNotify(ackEvent());
  assert.equal(spoken.length,beforeAck,'old GATT callbacks cannot ACK the new link');
  assert.equal(bits(sent.at(-1)),0,'fresh link starts with a flat frame');
  client.ack();
  assert.equal(handleSession.state.handleError,'');
  assert.equal(spoken.length,beforeAck,'flat ACK does not announce a shape');
  client.ack();assert.equal(spoken.at(-1),'请触摸手柄上的形状');
  handleSession.close();assert.equal(bits(sent.at(-1)),0,'exit writes a flat frame');client.ack();

  speechAvailable=false;
  allowBluetooth=false;
  const fallback=new FindSession();fallback.selectMode('find');
  await fallback.start({applicationInfo:{accessTokenId:1}});await settle();await fallback.tick();
  assert.equal(fallback.state.ready,true);
  assert.equal(fallback.state.voiceReady,false);
  assert.match(fallback.state.handleError,/蓝牙权限/);
  fallback.chooseTarget(41);
  assert.equal(fallback.target.id,41);
  assert.equal(fallback.state.active,true);
  await finishPlayback();
  await fallback.tick();await fallback.tick();
  assert.match(spoken.at(-1),/杯子在正前方，约0.4米/,'direction remains available without the handle');
  assert.match(fallback.state.handleError,/蓝牙权限/,'ordinary guidance keeps the device error visible');
  await finishPlayback();
  const beforeSteady=spoken.length;
  now+=2600;await fallback.tick();assert.equal(spoken.length,beforeSteady,'steady position does not re-announce');
  distances.set(300,.8);await fallback.tick();assert.match(spoken.at(-1),/约0.8米/);await finishPlayback();
  const beforeDisconnect=spoken.length;
  now+=3100;fallback.checkFreshness();
  assert.equal(fallback.state.ready,false);
  now+=5200;fallback.checkFreshness();
  assert.equal(spoken.length,beforeDisconnect,'camera outage is only shown on screen');
  cameraError='USB 权限失败';await fallback.reconnect();
  assert.match(fallback.state.cameraError,/USB 权限失败/);
  assert.equal(spoken.length,beforeDisconnect,'USB startup failure is only shown on screen');
  cameraError='';await fallback.reconnect();
  assert.equal(fallback.state.ready,false);
  assert.match(fallback.state.cameraError,/USB 权限失败/,'opening again keeps the cause until a frame arrives');
  await fallback.tick();
  assert.equal(fallback.state.ready,true);
  assert.equal(fallback.state.cameraError,'');
  allowBluetooth=true;
  await fallback.reconnect();
  assert.match(fallback.state.handleError,/蓝牙权限/,'starting a scan does not clear the previous reason');
  fallback.handle.connect('demo-handle');await settle();
  assert.match(fallback.state.handleError,/蓝牙权限/,'service subscription alone does not prove recovery');
  client.ack();
  assert.equal(fallback.state.handleError,'','refresh ACK clears the previous reason');
  fallback.close();
  client.ack();

  speechAvailable=true;
  const initialUsbStarts=usbStarts;
  const initialHistoryResets=historyResets;
  const firstTravel='1'+'0'.repeat(53);
  const nextTravel='0'.repeat(53)+'1';
  const startShapeCount=spoken.filter(line=>line==='请触摸手柄上的形状').length;
  const beforeTravel=spoken.length;
  const demo=openHome().session;
  await settle();
  demo.handle.connect('demo-handle');await settle();client.ack();
  const sharedClient=client;
  assert.equal(demo.state.mode,'travel');
  await demo.tick();
  assert.equal(travelJobs.length,1);
  assert.equal(demo.state.voicePending,false,'travel does not open a microphone');
  travelJobs[0].resolve({cells:firstTravel,error:''});await settle();
  assert.deepEqual(sent.at(-1),encodeNewBoard(firstTravel,false,false).bytes);
  assert.equal(demo.state.sentence,'出行点阵已就绪');
  assert.equal(spoken.length,beforeTravel,'travel readiness is only shown on screen');
  now+=500;await demo.tick();
  assert.equal(travelJobs.length,2);

  client.pressButton();
  assert.equal(demo.state.mode,'find','the physical button enters find through the Home session');
  assert.equal(demo.state.ready,true,'camera stays ready during mode changes');
  assert.equal(demo.state.voicePending,true);
  assert.equal(playback,undefined,'switching into find does not announce a status');
  const switchedSpeechCount=spoken.length;
  travelJobs[1].resolve({cells:nextTravel,error:''});await settle();
  assert.equal(spoken.length,switchedSpeechCount,'old travel result cannot speak in find');
  assert.equal(demo.desired,'0'.repeat(54));
  client.ack();assert.equal(bits(sent.at(-1)),0,'leaving travel clears its in-flight frame');
  await recognize(await startRecording(),'找杯子');await finishPlayback();
  boxes=[b];distances.set(300,.55);
  await demo.tick();await demo.tick();await finishPlayback();
  client.ack();
  assert.deepEqual(sent.at(-1),encodeNewBoard(nextPosition.cells,false,false).bytes);

  let completeOldFind;
  demo.detector.run=()=>new Promise(resolve=>{completeOldFind=resolve;});
  demo.talk();
  const switchRecording=await startRecording();
  const staleFind=demo.tick();
  demo.selectMode('travel');
  assert.equal(demo.state.active,false);
  assert.equal(switchRecording.cancelled,true);
  await recognize(switchRecording,'找瓶子');
  assert.equal(demo.state.targetId,-1,'late ASR cannot select a target in travel');
  await demo.tick();
  assert.equal(travelJobs.length,3);
  travelJobs[2].resolve({cells:nextTravel,error:''});await settle();
  assert.deepEqual(sent.at(-1),encodeNewBoard(nextPosition.cells,false,false).bytes,'new output waits behind find frame');
  client.ack();
  assert.equal(bits(sent.at(-1)),0,'leaving find writes flat before the next travel result');
  assert.equal(spoken.filter(line=>line==='请触摸手柄上的形状').length,startShapeCount);
  client.ack();
  assert.deepEqual(sent.at(-1),encodeNewBoard(nextTravel,false,false).bytes);
  client.ack();await finishPlayback();
  const beforeLateFind=[sent.length,spoken.length,locateCalls];
  completeOldFind({rgba:new ArrayBuffer(640*480*4),boxes});await staleFind;
  assert.deepEqual([sent.length,spoken.length,locateCalls],beforeLateFind,
    'late find result cannot locate, send or speak after fresh travel output');
  assert.equal(demo.desired,nextTravel);
  assert.equal(usbStarts,initialUsbStarts+1,'both switches use one USB start');
  assert.equal(client,sharedClient,'both switches use one GATT connection');
  assert(historyResets>=initialHistoryResets+2,'mode switches reset depth history');

  const beforeGroundError=spoken.length;
  now+=500;await demo.tick();
  const groundError='未识别到地面，请让相机朝向前方地面';
  const writesBeforeMiss=sent.length;
  travelJobs[3].resolve({cells:'',error:groundError});await settle();
  assert.equal(demo.state.sentence,'正在计算出行点阵');
  assert.equal(sent.length,writesBeforeMiss,'ground fit failure leaves the previous handle frame in place');
  demo.updateOutputPreview();
  assert.equal(demo.state.outputCells,encodeNewBoard(nextTravel,false,false).cells);
  assert.equal(spoken.length,beforeGroundError,'ground-fit errors stay in the log');
  await finishPlayback();
  const afterGroundError=spoken.length;
  now+=500;await demo.tick();
  travelJobs[4].resolve({cells:'',error:groundError});await settle();
  assert.equal(spoken.length,afterGroundError,'repeated ground failures stay silent');
  now+=500;await demo.tick();
  now+=1801;
  travelJobs[5].resolve({cells:firstTravel,error:''});await settle();
  demo.checkFreshness();demo.updateOutputPreview();
  assert.equal(sent.length,writesBeforeMiss,'a stale calculation cannot replace or clear the last good grid');
  assert.equal(demo.state.outputCells,encodeNewBoard(nextTravel,false,false).cells);
  await demo.tick();
  travelJobs[6].resolve({cells:firstTravel,error:''});await settle();
  assert.deepEqual(sent.at(-1),encodeNewBoard(firstTravel,false,false).bytes,'the next successful frame updates the handle');
  assert.equal(spoken.length,beforeGroundError,'recovery from one failed frame does not repeat readiness');
  client.ack();
  client.pressButton();
  assert.equal(demo.state.mode,'find');
  client.pressButton();
  assert.equal(demo.state.mode,'travel','the physical button also exits find');
  client.ack();
  assert.equal(demo.state.mode,'travel','a refresh ACK does not toggle modes');
  const oldNotify=client.listeners.get('BLECharacteristicChange');
  demo.close();client.ack();
  oldNotify(buttonEvent());
  assert.equal(demo.state.mode,'travel','a late button notification cannot switch the closed page');
  console.log('PASS: first RGB-D readiness, automatic short ASR, actual start callback, playback/capture exclusion, manual override, late callbacks, timeout, and startup failure.');
  console.log('PASS: 54 wiring positions, 20-dot cap, flat signals, current-frame ACK, old-frame and old-link ACK rejection, repeat, and flat on exit.');
  console.log('PASS: 2-of-3 confirmation, short miss hold, stale clear, far gating, in-flight cancellation, highest-confidence candidate, identity lock, and reacquisition.');
  console.log('PASS: direction without a handle, meaningful updates, silent device faults, and fresh-frame recovery.');
  console.log('PASS: shared RGB-D and BLE across mode switches, ordered clears, previous grid held through failed/stale travel results, and next valid grid published.');
  await testModelStartup(encodeNewBoard);
  await testStalledFind(encodeNewBoard);
  timers.clear();
  await testExitAfterRefreshTimeout(FindSession);
  await testCalibrationAndCancel();
  await testConnectionRecovery();
  await testHandleStages();
  await testHandleDisplayDuringCameraRetry();
  await testUsbStartup();
  await testIsoStartupRecovery();
  await testCameraAttachRecovery();
  await testCameraRetryStatus();
  await testCameraFallback();
  await testLatestSpokenDirection();
  await testStandaloneFind();
}
run().catch(e=>{console.error(e);process.exitCode=1;});
