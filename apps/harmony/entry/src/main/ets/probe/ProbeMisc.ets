/**
 * 平板一次测全：系统信息、温度电量、震动、联网、定位、导出。
 */
import { batteryInfo, deviceInfo, thermal, zlib } from '@kit.BasicServicesKit';
import { display } from '@kit.ArkUI';
import { vibrator } from '@kit.SensorServiceKit';
import { http } from '@kit.NetworkKit';
import { geoLocationManager } from '@kit.LocationKit';
import { fileIo as fs, picker } from '@kit.CoreFileKit';
import { common } from '@kit.AbilityKit';
import { errText, ProbeLog } from './ProbeLog';

const SYSCAPS: string[] = [
  'SystemCapability.AI.MindSporeLite',
  'SystemCapability.AI.TextToSpeech',
  'SystemCapability.AI.SpeechRecognizer',
  'SystemCapability.USB.USBManager',
  'SystemCapability.Communication.Bluetooth.Core',
  'SystemCapability.Sensors.MiscDevice',
  'SystemCapability.Location.Location.Core',
  'SystemCapability.PowerManager.ThermalManager',
  'SystemCapability.Multimedia.Image.ImageSource',
  'SystemCapability.Map.Core',
  'SystemCapability.AI.Vision.ObjectDetection',
  'SystemCapability.Multimedia.Audio.Capturer'
];

export function powerText(): string {
  try {
    return `温度等级 ${thermal.getLevel()}，电量 ${batteryInfo.batterySOC}%，电池 ${batteryInfo.batteryTemperature / 10}℃，` +
      `充电状态 ${batteryInfo.chargingStatus}，插电类型 ${batteryInfo.pluggedType}`;
  } catch (e) {
    return `读不到温度电量：${errText(e as Object)}`;
  }
}

export function probeSystem(log: ProbeLog): void {
  try {
    log.add(`机型 ${deviceInfo.productModel} / ${deviceInfo.marketName}，系统 ${deviceInfo.osFullName}，` +
      `显示版本 ${deviceInfo.displayVersion}，API ${deviceInfo.sdkApiVersion}，ABI ${deviceInfo.abiList}`);
  } catch (e) {
    log.add(`读机型失败：${errText(e as Object)}`);
  }
  try {
    const d = display.getDefaultDisplaySync();
    log.add(`屏幕 ${d.width}×${d.height} 像素，密度 ${d.densityPixels}（${d.densityDPI} dpi），刷新 ${d.refreshRate}，方向 ${d.orientation}`);
  } catch (e) {
    log.add(`读屏幕失败：${errText(e as Object)}`);
  }
  for (const cap of SYSCAPS) {
    log.add(`${canIUse(cap) ? '有' : '没有'} ${cap}`);
  }
  log.add(powerText());
}

export async function probeVibrate(log: ProbeLog): Promise<void> {
  try {
    const effect: vibrator.VibrateTime = { type: 'time', duration: 400 };
    const attr: vibrator.VibrateAttribute = { id: 0, usage: 'alarm' };
    await vibrator.startVibration(effect, attr);
    log.add('震动：已调用，没报错（平板有没有真震，你手上感觉）');
  } catch (e) {
    log.add(`震动失败：${errText(e as Object)}`);
  }
}

async function getOnce(log: ProbeLog, url: string): Promise<void> {
  const t = Date.now();
  const req = http.createHttp();
  try {
    const options: http.HttpRequestOptions = {
      method: http.RequestMethod.GET,
      connectTimeout: 8000,
      readTimeout: 8000
    };
    const r = await req.request(url, options);
    log.add(`联网 ${url}：状态 ${r.responseCode}，${Date.now() - t} ms`);
  } catch (e) {
    log.add(`联网 ${url} 失败（${Date.now() - t} ms）：${errText(e as Object)}`);
  }
  req.destroy();
}

export async function probeNetwork(log: ProbeLog): Promise<void> {
  await getOnce(log, 'https://api.map.baidu.com/place/v2/search');
  await getOnce(log, 'https://www.baidu.com');
  await getOnce(log, 'https://dashscope.aliyuncs.com');
  await getOnce(log, 'https://api.deepseek.com');
  await getOnce(log, 'https://open.bigmodel.cn');
}

export async function probeLocation(log: ProbeLog): Promise<void> {
  const t = Date.now();
  try {
    const req: geoLocationManager.CurrentLocationRequest = {
      priority: geoLocationManager.LocationRequestPriority.FIRST_FIX,
      scenario: geoLocationManager.LocationRequestScenario.UNSET,
      maxAccuracy: 0,
      timeoutMs: 15000
    };
    const loc = await geoLocationManager.getCurrentLocation(req);
    log.add(`定位：拿到了，精度 ${loc.accuracy} 米，朝向 ${loc.direction}，速度 ${loc.speed}，用时 ${Date.now() - t} ms`);
  } catch (e) {
    log.add(`定位失败（${Date.now() - t} ms）：${errText(e as Object)}`);
  }
}

/** 把 files/probe 打成一个 zip，再让你选位置存出去（下载目录），方便拿到电脑上 */
export async function exportAll(log: ProbeLog, context: common.UIAbilityContext): Promise<void> {
  const zipPath = `${context.filesDir}/lingtouch_probe.zip`;
  try {
    try {
      fs.unlinkSync(zipPath);
    } catch (e) {
    }
    const options: zlib.Options = { level: zlib.CompressLevel.COMPRESS_LEVEL_DEFAULT_COMPRESSION };
    await zlib.compressFile(log.dir, zipPath, options);
    const st = fs.statSync(zipPath);
    log.add(`已打包 ${zipPath}，${st.size} 字节`);
  } catch (e) {
    log.add(`打包失败：${errText(e as Object)}（文件仍在 ${log.dir}，可用 hdc file recv 取）`);
    return;
  }
  try {
    const p = new picker.DocumentViewPicker(context);
    const save = new picker.DocumentSaveOptions();
    save.newFileNames = ['lingtouch_probe.zip'];
    const uris = await p.save(save);
    if (uris.length === 0) {
      log.add('导出：没有选位置');
      return;
    }
    const src = fs.openSync(zipPath, fs.OpenMode.READ_ONLY);
    const dst = fs.openSync(uris[0], fs.OpenMode.WRITE_ONLY);
    fs.copyFileSync(src.fd, dst.fd);
    fs.closeSync(src);
    fs.closeSync(dst);
    log.add(`已导出到 ${uris[0]}`);
  } catch (e) {
    log.add(`导出到下载目录失败：${errText(e as Object)}（zip 仍在 ${zipPath}）`);
  }
}
