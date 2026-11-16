/**
 * 平板一次测全：蓝牙。扫周围所有低功耗设备；找到 IMU（名字里带 WT）就连上，
 * 列出它的服务和特征，订阅能通知的特征数 5 秒数据量。手柄那条连接不受影响（看能不能两个同时连）。
 */
import { ble, constant } from '@kit.ConnectivityKit';
import { errText, ProbeLog, sleepMs } from './ProbeLog';

class ImuState {
  connected: boolean = false;
  packets: number = 0;
  bytes: number = 0;
  first: string = '';
}

class Seen {
  deviceId: string = '';
  name: string = '';
  rssi: number = 0;
}

function hex(data: ArrayBuffer, max: number): string {
  const u = new Uint8Array(data);
  const parts: string[] = [];
  for (let i = 0; i < u.length && i < max; i++) {
    parts.push((u[i] < 16 ? '0' : '') + u[i].toString(16));
  }
  return parts.join(' ') + (u.length > max ? ' …' : '');
}

export async function scanAll(log: ProbeLog, ms: number): Promise<Seen[]> {
  const found: Seen[] = [];
  const onFind = (results: Array<ble.ScanResult>) => {
    for (const r of results) {
      if (!found.some((f: Seen) => f.deviceId === r.deviceId)) {
        const s = new Seen();
        s.deviceId = r.deviceId;
        s.name = r.deviceName ?? '';
        s.rssi = r.rssi;
        found.push(s);
      }
    }
  };
  try {
    ble.on('BLEDeviceFind', onFind);
    const all: ble.ScanFilter = {};
    const options: ble.ScanOptions = { interval: 0, dutyMode: ble.ScanDuty.SCAN_MODE_LOW_LATENCY };
    ble.startBLEScan([all], options);
  } catch (e) {
    log.add(`蓝牙扫描开不了：${errText(e as Object)}`);
    try {
      ble.off('BLEDeviceFind', onFind);
    } catch (x) {
    }
    return found;
  }
  await sleepMs(ms);
  try {
    ble.stopBLEScan();
  } catch (e) {
  }
  try {
    ble.off('BLEDeviceFind', onFind);
  } catch (e) {
  }
  found.sort((a: Seen, b: Seen) => b.rssi - a.rssi);
  const named: string[] = [];
  for (const f of found) {
    if (f.name !== '') {
      named.push(`${f.name}(${f.rssi})`);
    }
  }
  log.add(`蓝牙扫了 ${ms / 1000} 秒：共 ${found.length} 个设备，有名字的：${named.join('，')}`);
  return found;
}

export async function probeImu(log: ProbeLog): Promise<void> {
  const found = await scanAll(log, 8000);
  let target: Seen | undefined = undefined;
  for (const f of found) {
    const n = f.name.toUpperCase();
    if (n.indexOf('WT') >= 0 && n.indexOf('LINGTOUCH') < 0) {
      target = f;
      break;
    }
  }
  if (target === undefined) {
    log.add('IMU：没扫到名字里带 WT 的设备（IMU 开机了吗）');
    return;
  }
  const dev: Seen = target;
  log.add(`IMU：连 ${dev.name}（${dev.rssi}）`);
  let client: ble.GattClientDevice;
  try {
    client = ble.createGattClientDevice(dev.deviceId);
  } catch (e) {
    log.add(`IMU：建连接对象失败 ${errText(e as Object)}`);
    return;
  }
  const st = new ImuState();
  const sizes: Map<number, number> = new Map<number, number>();
  client.on('BLEConnectionStateChange', (s: ble.BLEConnectionChangeState) => {
    st.connected = s.state === constant.ProfileConnectionState.STATE_CONNECTED;
    log.add(`IMU：连接状态 ${s.state}`);
  });
  client.on('BLECharacteristicChange', (c: ble.BLECharacteristic) => {
    st.packets++;
    const n = c.characteristicValue.byteLength;
    st.bytes += n;
    sizes.set(n, (sizes.get(n) ?? 0) + 1);
    if (st.first === '') {
      st.first = `${c.characteristicUuid} ：${hex(c.characteristicValue, 40)}`;
    }
  });
  try {
    client.connect();
    for (let i = 0; i < 50 && !st.connected; i++) {
      await sleepMs(100);
    }
    if (!st.connected) {
      log.add('IMU：5 秒没连上');
    } else {
      try {
        const mtu = await client.setBLEMtuSize(247);
        log.add(`IMU：请求加大单包长度，返回 ${JSON.stringify(mtu)}`);
      } catch (e) {
        log.add(`IMU：加大单包长度失败 ${errText(e as Object)}`);
      }
      const services: Array<ble.GattService> = await client.getServices();
      for (const svc of services) {
        for (const ch of svc.characteristics) {
          const p = ch.properties;
          const canNotify = p !== undefined && (p.notify === true || p.indicate === true);
          log.add(`IMU 服务 ${svc.serviceUuid} 特征 ${ch.characteristicUuid}：` +
            `写 ${p?.write === true} 免回执写 ${p?.writeNoResponse === true} 读 ${p?.read === true} 通知 ${canNotify}`);
          if (canNotify) {
            try {
              await client.setCharacteristicChangeNotification(ch, true);
            } catch (e) {
              log.add(`IMU：订阅 ${ch.characteristicUuid} 失败 ${errText(e as Object)}`);
            }
          }
        }
      }
      st.packets = 0;
      st.bytes = 0;
      await sleepMs(5000);
      const dist: string[] = [];
      sizes.forEach((count: number, size: number) => {
        dist.push(`${size} 字节×${count}`);
      });
      log.add(`IMU：5 秒收到 ${st.packets} 个通知、${st.bytes} 字节（每秒 ${(st.packets / 5).toFixed(0)} 个）；包长分布 ${dist.join('，')}`);
      log.add(`IMU 第一个通知：${st.first}`);
    }
  } catch (e) {
    log.add(`IMU：过程出错 ${errText(e as Object)}`);
  }
  try {
    client.off('BLEConnectionStateChange');
    client.off('BLECharacteristicChange');
    client.disconnect();
  } catch (e) {
  }
  try {
    client.close();
  } catch (e) {
  }
}
