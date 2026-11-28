// Production Worker/facade message flow, mocked Worker runtime and camera API.
// Complements native/USB tests; does not validate the tablet Worker runtime.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const { stripTypeScriptTypes } = require('node:module');
const root = process.argv[2] || '.';
const read = path => fs.readFileSync(root + '/apps/harmony/entry/src/main/ets/' + path, 'utf8')
  .replace(/^import[\s\S]*?;\r?$/gm, '').replace(/^export /gm, '');
const flush = async () => { for (let i = 0; i < 30; i++) await Promise.resolve(); };
const deferred = () => { let resolve; const promise = new Promise(r => resolve = r); return { promise, resolve }; };
let controllers = 0, threads = 0, previewCalls = 0, stopped = 0, gate;
let state = { code: 0, transport: 'fd', message: 'streaming', receiving: true, diagnostics: '', previewEpoch: 1,
  receivedFrames: 2, captureFrameId: 2, previewCopies: 1, lastFrameAgeMs: 0 };
const replies = [], requests = [];
let activeThread;
let selectedFd = undefined;
let failTransfer = false, dropReplies = false, failStop = false;
let failControlReplies = '';
let failControlOnce = false;
let rejectFd = false, reportedTransport;
const startedTransports = [];
const dropped = [], timers = new Map(); let nextTimer = 0;
const timerApi = { setTimeout: callback => { const id=++nextTimer; timers.set(id,callback); return id; },
  clearTimeout: id => timers.delete(id) };
const expireReads = async () => { for (const [id,callback] of [...timers]) { timers.delete(id); callback(); } await flush(); };
const port = { postMessage: (reply, transfer) => {
  if (failControlOnce && reply.operation==='connectFd') { failControlOnce=false; throw new Error('first control send failed'); }
  if (reply.operation === failControlReplies) throw new Error('lost control reply');
  if (failTransfer && transfer) { failTransfer=false; throw new Error('transfer serialization failed'); }
  if (dropReplies) { dropped.push(reply); return; }
  replies.push({ reply, transfer });
  Promise.resolve().then(() => activeThread.onmessage({ data: reply }));
} };
class Controller {
  constructor() { controllers++; this.status = 'streaming'; this.path = 'submit'; this.callbacks = 2; this.callbackErrors = 0; this.diagnostics = ''; }
  requestedTransport() { return 'fd'; }
  async startCapture() { selectedFd=true; this.path='fd';
    startedTransports.push(this.requestedTransport());
    if (rejectFd) throw new Error('FD unsupported');
    state={...state,receiving:true,transport:reportedTransport || this.requestedTransport()}; if (gate) await gate.promise; return ''; }
  async restart() { selectedFd=true; state={...state,transport:this.requestedTransport()}; return ''; }
  async stop() { if (failStop) throw new Error('simulated close failure'); this.path=''; stopped++; state = { ...state, receiving: false, previewEpoch: state.previewEpoch + 1 }; }
  async shutdown() { await this.stop(); }
}
const native = { init: () => '', cameraStatus: () => ({ ...state }),
  gridJson: () => JSON.stringify({status:'ground_fit_failed',failure:'not enough points',frame_id:2,
    counts:{pixels:307200,value_valid:0,after_wrap:0,after_flying:0,in_grid:0},
    ground:{ok:false,candidates:0,inliers:0}}),
  statsJson: () => JSON.stringify({frames_processed:2,frames_dropped_busy:0,last_process_ms:4,
    total_process_ms:8,max_process_ms:4,last_queue_wait_ms:1,last_frame_age_ms:5,last_processed_frame_id:2}),
  cameraPreview: () => { previewCalls++; return { epoch: state.previewEpoch, frameId: state.captureFrameId,
    colorJpeg: new ArrayBuffer(10), depthRgba: new ArrayBuffer(16), depthWidth: 2, depthHeight: 2 }; } };
const workerContext = { worker: { workerPort: port }, Cs30UsbController: Controller, core: native, console };
vm.runInNewContext(stripTypeScriptTypes(read('usb/CameraMessages.ets') + '\n' + read('workers/CameraWorker.ets')), workerContext);
class Thread {
  constructor(path) { assert.match(path, /CameraWorker\.ets$/); threads++; activeThread = this; }
  postMessage(request) { requests.push(request); Promise.resolve().then(() => port.onmessage({ data: request })); }
}
const ui = { worker: { ThreadWorker: Thread }, ...timerApi };
vm.runInNewContext(stripTypeScriptTypes(read('usb/CameraMessages.ets') + '\n' + read('usb/Cs30Usb.ets') +
  '\nglobalThis.camera = cs30Usb;'), ui);
(async () => {
  const camera = ui.camera;
  assert.equal(controllers, 1); assert.equal(threads, 0, 'create Worker lazily');
  assert.equal(camera.requestedTransport(),'fd','a fresh process defaults to FD without launch parameters');
  await camera.restart(); assert.equal(selectedFd,true,'restart before first connect must also select FD');
  await camera.startSubmitTransfer(); assert.equal(selectedFd,true);
  await camera.stop();
  rejectFd=true;const attempts=startedTransports.length;
  assert.match(await camera.startSubmitTransfer(),/FD unsupported/);
  assert.deepEqual(startedTransports.slice(attempts),['fd'],'failed FD must never silently retry system');
  rejectFd=false;reportedTransport='system';
  assert.match(await camera.startSubmitTransfer(),/请求 fd.*报告 system/);
  assert.equal(camera.cameraStatus().receiving,false,'mismatched native channel must be stopped');
  reportedTransport=undefined;
  assert.equal(typeof camera.setTransportForTesting,'undefined','retired transport switch must not remain callable');
  const oldAttempts=startedTransports.length;
  await port.onmessage({data:{id:90000,operation:'connectSystem',afterFrame:0,channels:3}});await flush();
  assert.equal(startedTransports.length,oldAttempts,'retired system operation must not reach a controller');
  assert.match(replies.find(r=>r.reply.id===90000).reply.error,/参数无效/);
  await camera.stop();
  await camera.command('connect');
  assert.equal(selectedFd,true,'generic connect is also FD only');
  assert.equal(threads, 1); assert.equal(controllers, 1, 'UI must not open another camera');
  for (let i = 0; i < 1000; i++) camera.refresh();
  assert.equal(requests.filter(r => r.operation === 'snapshot').length, 1);
  await flush(); assert(camera.cameraStatus().receiving);
  const first = camera.cameraPreview(0, 3);
  const repeated = Array.from({ length: 1000 }, () => camera.cameraPreview(0, 3));
  await flush(); assert((await first).colorJpeg.byteLength > 0);
  assert((await Promise.all(repeated)).every(f => f === undefined));
  assert.equal(previewCalls, 1, 'one outstanding preview, regardless of UI polling');
  const transfer = replies.find(r => r.reply.operation === 'preview');
  assert.equal(transfer.transfer[0], transfer.reply.frame.colorJpeg);
  assert.equal(transfer.transfer[1], transfer.reply.frame.depthRgba);
  failTransfer = true;
  assert.equal(await camera.cameraPreview(0,3), undefined);
  assert.match(camera.diagnostics, /发送相机回复失败/);
  assert((await camera.cameraPreview(0,3)).colorJpeg.byteLength>0, 'fallback reply must release the read slot');
  dropReplies = true;
  const lost=camera.cameraPreview(0,3); await flush(); await expireReads();
  assert.equal(await lost,undefined);
  const replacement=camera.cameraPreview(0,3); await flush(); await expireReads();
  assert.equal(await replacement,undefined);
  const calls=previewCalls;
  for(let i=0;i<1000;i++)assert.equal(await camera.cameraPreview(0,3),undefined);
  assert.equal(previewCalls,calls,'never allow a third unresolved read');
  dropReplies=false; await camera.restart();
  assert((await camera.cameraPreview(0,3)).colorJpeg.byteLength>0);
  const currentEpoch=camera.cameraStatus().previewEpoch;
  for(const reply of dropped){reply.snapshot.capture.previewEpoch=999;activeThread.onmessage({data:reply});}
  assert.equal(camera.cameraStatus().previewEpoch,currentEpoch,'discard late replies from retired reads');
  failStop=true;
  await assert.rejects(camera.stop(),/simulated close failure/);
  await assert.rejects(camera.shutdown(),/simulated close failure/);
  failStop=false;
  failControlOnce=true;
  assert.equal(await camera.startSubmitTransfer(),'','fallback delivery must preserve the actual control success');
  assert.match(camera.diagnostics,/发送相机回复失败/);
  failControlReplies='connectFd';
  let controlSettled=false;const lostControl=camera.startSubmitTransfer().then(error=>{controlSettled=true;return error;});
  await flush();assert.equal(controlSettled,false);
  failControlReplies='';camera.refresh();await flush();
  assert.equal(await lostControl,'','snapshot must acknowledge completed control with a lost reply');
  failControlReplies='connectFd';const lostBeforeStop=camera.startSubmitTransfer();await flush();
  failControlReplies='';await camera.stop();
  assert.equal(await lostBeforeStop,'','a later stop reply must also acknowledge earlier completed control');
  assert.equal(camera.pending.length,0);
  const stale = camera.cameraPreview(0, 3);
  const stop = camera.stop(); await flush();
  assert.equal(await stale, undefined, 'stop invalidates an in-flight preview'); await stop;
  gate = deferred(); const connecting = camera.startSubmitTransfer(); await flush();
  assert.match(await camera.restart(), /正在处理/, 'do not enqueue repeated connect commands');
  const stopping = camera.stop(); await flush(); assert(stopped >= 2, 'stop reaches Worker while connect is pending');
  gate.resolve(); await connecting; await stopping;
  assert.equal(threads, 1);
  gate = deferred(); const pending = camera.startSubmitTransfer(); await flush();
  activeThread.onerror(); assert.match(await pending, /工作线程异常/);
  assert.equal(await camera.cameraPreview(0, 3), undefined);
  assert.equal(threads, 1, 'never recreate a Worker whose USB ownership is unknown');
  gate.resolve(); await flush();
  console.log('WORKER HOST TEST PASSED: one camera owner, bounded pull messages, transferred buffers, stale preview rejection, stop during connect, worker failure');
})().catch(e => { console.error(e); process.exitCode = 1; });
