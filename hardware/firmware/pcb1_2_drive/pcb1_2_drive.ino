// PCB1_2 新板驱动（3x3 + 1，共 10 个模组），走 BLE，配 hardware/tools/pcb1_2_ble_test.html
//
// 位置编号 pos：1..9 = M1..M9（U31..U39），10 = 信号位 U48。
// 移位链：GPIO11 -> U1(M1) -> ... -> U9(M9) -> U46(U48) -> GPIO13。
// SPI 先发的字节走得最远，所以 chain[0] 落在 U46(U48)，chain[9] 落在 U1(M1)。
// 每字节 bit0..5 = 595 QA..QF = 线圈 A..F（模组 2/4/6/8/9/11 脚），bit6 = QG = SMA（模组 3 脚）。
// 位 -> 物理点位的换算只在网页里做，固件只认 bit。
//
// 刷新四段（无界确认的定义）：A 仅 SMA 解锁 / B SMA+线圈 / C SMA 断、线圈保持 / D 全断。
// 无界：SMA 断电后线圈还要保持 200ms 等锁夹紧，所以 C 必须 >=200。
// V2.8 的 10/50/150/10 里 C=150 不满足，这里默认用 V2.3 的 10/80/300/10。
//
// 只刷新有变化的模组：SMA 是整个模组共用的锁，一解锁这个模组 6 个点全落，
// 所以内容没变的模组整个不碰（SMA 和线圈都不通电），它的点一直留在原位；
// 内容变了的模组照常走四段，该凸的点（包括原来就凸的）都重新推一次。
// 开机后第一帧、clear、full 是全部 10 个模组都刷。
//
// BLE 服务 FFE0（广播名 LingTouch-PCB12）：
//   FFE1 写：10 字节，pos1..pos10，低 6 位有效 -> 刷新一次
//   FFE2 写：文本命令  clear | full | keep 0/1 | stop | timing A B C D | hold N XX [T] | ex N XX [C] | print
//   FFE3 通知：2 字节事件，0x01 00 = 刷新完成，0x04 00 = SW1 按下
//   FFE4 通知：文本回显（日志）
// 串口 115200 同样能发上面的文本命令，另加 f XX..XX（10 字节）。

#include <SPI.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <atomic>

#define PIN_SER    11
#define PIN_SRCLK  12
#define PIN_RCLK   10
#define PIN_OE      9
#define PIN_SRCLR   8
#define PIN_BTN     6  // SW1：按下接地

#define N_MOD 10
#define MAX_PHASE_MS 500
constexpr uint32_t BTN_DEBOUNCE_MS = 25;
constexpr uint8_t EVT_SCAN_REQUEST = 0x04;

int phaseA = 10, phaseB = 80, phaseC = 300, phaseD = 10;
uint8_t data[N_MOD] = {0};
uint8_t shown[N_MOD] = {0};   // 手柄上现在实际停着的内容
bool keepUp = true;           // 解锁前先用线圈顶住要留着的点（命令 keep 1 / keep 0）
bool shownValid = false;      // false = 不知道手柄上是什么（刚开机 / 做过 ex），下一次全刷
SPIClass *hspi = NULL;

volatile bool newFrame = false;
uint8_t rxFrame[N_MOD];
volatile bool newCmd = false;
String rxCmd;
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

BLEServer *server;
BLECharacteristic *chFrame, *chCmd, *chEvt, *chLog;
std::atomic<bool> connected{false};
bool wasConnected = false;
unsigned int pendingButtonPresses = 0;  // 由 mux 保护

// 独立采样，点阵刷新期间也能捕获短按。按下和松开都需稳定，长按只记一次。
void sampleButton(void *) {
  int raw = digitalRead(PIN_BTN);
  int stable = raw;
  uint32_t changedAt = millis();
  while (true) {
    const int level = digitalRead(PIN_BTN);
    const uint32_t now = millis();
    if (level != raw) {
      raw = level;
      changedAt = now;
    } else if (raw != stable && now - changedAt >= BTN_DEBOUNCE_MS) {
      stable = raw;
      if (stable == LOW) {
        portENTER_CRITICAL(&mux);
        if (connected) { ++pendingButtonPresses; }
        portEXIT_CRITICAL(&mux);
      }
    }
    delay(5);
  }
}

// 和刷新确认在同一个循环发通知，避免同时写 FFE3。
void notifyButtonPresses() {
  portENTER_CRITICAL(&mux);
  const unsigned int presses = pendingButtonPresses;
  pendingButtonPresses = 0;
  portEXIT_CRITICAL(&mux);
  for (unsigned int i = 0; i < presses && connected; ++i) {
    uint8_t event[2] = {EVT_SCAN_REQUEST, 0x00};
    chEvt->setValue(event, sizeof(event));
    chEvt->notify();
  }
}

inline int chainOf(int p) { return N_MOD - 1 - p; }   // p 从 0 起

// ───────── 输出 ─────────
void out(const char *fmt, ...) {
  char b[160];
  va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
  Serial.println(b);
  if (connected) { chLog->setValue((uint8_t *)b, strlen(b)); chLog->notify(); }
}

// 先移位、再锁存、最后才放开 OE#：上电第一次调用时，锁存器里是上电随机值，
// 先放 OE# 会让随机的线圈/SMA 通电一小段（V2.8 是先放 OE# 的）。
void sendRaw(uint8_t *frame) {
  digitalWrite(PIN_RCLK, LOW);
  hspi->transferBytes(frame, NULL, N_MOD);
  digitalWrite(PIN_RCLK, HIGH);
  digitalWrite(PIN_OE, LOW);
}
void allOff() { uint8_t f[N_MOD] = {0}; sendRaw(f); }

// 四段刷新。中间不打印，打印放到最后，免得把段拉长。
void refresh(bool full) {
  uint8_t f[N_MOD], fb[N_MOD];
  bool ch[N_MOD]; int nch = 0;
  for (int p = 0; p < N_MOD; p++) { ch[p] = full || !shownValid || data[p] != shown[p]; if (ch[p]) nch++; }
  unsigned long t0 = millis();
  if (nch) {
    // A：keepUp 开着时先给"新内容里该凸的点"通线圈、SMA 还不通，
    //    这样解锁那一下，原来就凸着的点被线圈顶住不会落；关掉就是原来的"仅 SMA 解锁"。
    for (int p = 0; p < N_MOD; p++) f[chainOf(p)] = !ch[p] ? 0 : (keepUp ? (data[p] & 0x3F) : 0x40);
    sendRaw(f); delay(phaseA);
    for (int p = 0; p < N_MOD; p++) f[chainOf(p)] = ch[p] ? ((data[p] & 0x3F) | 0x40) : 0;     // B
    memcpy(fb, f, N_MOD);
    sendRaw(f); delay(phaseB);
    for (int p = 0; p < N_MOD; p++) f[chainOf(p)] = ch[p] ? (data[p] & 0x3F) : 0;              // C
    sendRaw(f); delay(phaseC);
    allOff(); delay(phaseD);                                                                   // D
    memcpy(shown, data, N_MOD); shownValid = true;
    char s[64]; int n = 0;
    for (int i = 0; i < N_MOD; i++) n += snprintf(s + n, sizeof s - n, " %02X", fb[i]);
    out("OK 刷新 %d 个模组 %lums  B段链序(U48,M9..M1):%s", nch, millis() - t0, s);
  } else {
    out("OK 没变化，不刷");
  }
  if (connected) { uint8_t e[2] = {0x01, 0x00}; chEvt->setValue(e, 2); chEvt->notify(); }
}

void printStatus() {
  out("时序 A=%d B=%d C=%d D=%d ms", phaseA, phaseB, phaseC, phaseD);
  char s[64]; int n = 0;
  for (int p = 0; p < N_MOD; p++) n += snprintf(s + n, sizeof s - n, " %02X", data[p]);
  out("数据 pos1..10:%s", s);
}

void cmdHold(int p, uint8_t v, int sec) {
  uint8_t f[N_MOD] = {0};
  f[chainOf(p)] = v & 0x3F;
  sendRaw(f);
  out("pos%d 线圈=0x%02X 通电 %d 秒（SMA 不动）", p + 1, v & 0x3F, sec);
  delay(sec * 1000);
  allOff();
  out("OK 已断电");
}

void cmdEx(int p, uint8_t v, int cycles) {
  uint8_t f[N_MOD];
  for (int c = 0; c < cycles; c++) {
    memset(f, 0, N_MOD);
    f[chainOf(p)] = (v & 0x3F) | 0x40; sendRaw(f);
    out("  [%d/%d] 解锁", c + 1, cycles);
    delay(400);
    f[chainOf(p)] = v & 0x3F; sendRaw(f); delay(300);
    allOff(); delay(600);
  }
  shownValid = false;   // 这个模组被解锁过，手柄上的内容和 shown 对不上了
  out("OK 锻炼完成，已断电");
}

void handle(String line) {
  line.trim();
  if (!line.length()) return;
  out("> %s", line.c_str());
  if (line.startsWith("f ")) {
    unsigned int b[N_MOD];
    int n = sscanf(line.c_str() + 2, "%x %x %x %x %x %x %x %x %x %x",
                   &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &b[6], &b[7], &b[8], &b[9]);
    if (n != N_MOD) { out("ERR 需要 10 个字节"); return; }
    for (int p = 0; p < N_MOD; p++) data[p] = b[p] & 0x3F;
    refresh(false);
  } else if (line == "clear") {
    memset(data, 0, N_MOD); refresh(true);
  } else if (line == "keep 1" || line == "keep 0") {
    keepUp = line.endsWith("1"); out("OK keep=%d", keepUp ? 1 : 0);
  } else if (line == "full") {
    refresh(true);
  } else if (line == "stop") {
    allOff(); out("OK 已全部断电");
  } else if (line == "print") {
    printStatus();
  } else if (line.startsWith("timing ")) {
    int a, b, c, d;
    if (sscanf(line.c_str(), "timing %d %d %d %d", &a, &b, &c, &d) == 4) {
      phaseA = constrain(a, 1, MAX_PHASE_MS); phaseB = constrain(b, 1, MAX_PHASE_MS);
      phaseC = constrain(c, 1, MAX_PHASE_MS); phaseD = constrain(d, 1, MAX_PHASE_MS);
      printStatus();
    } else out("ERR 格式: timing A B C D");
  } else if (line.startsWith("hold ")) {
    int p; unsigned int v; int s = 5;
    if (sscanf(line.c_str(), "hold %d %x %d", &p, &v, &s) >= 2 && p >= 1 && p <= N_MOD)
      cmdHold(p - 1, v, constrain(s, 1, 10));
    else out("ERR 格式: hold N XX [T]");
  } else if (line.startsWith("ex ")) {
    int p; unsigned int v; int c = 10;
    if (sscanf(line.c_str(), "ex %d %x %d", &p, &v, &c) >= 2 && p >= 1 && p <= N_MOD)
      cmdEx(p - 1, v, constrain(c, 1, 30));
    else out("ERR 格式: ex N XX [C]");
  } else {
    out("ERR 未知命令");
  }
}

// ───────── BLE ─────────
#define SVC_UUID   "0000FFE0-0000-1000-8000-00805F9B34FB"
#define FRAME_UUID "0000FFE1-0000-1000-8000-00805F9B34FB"
#define CMD_UUID   "0000FFE2-0000-1000-8000-00805F9B34FB"
#define EVT_UUID   "0000FFE3-0000-1000-8000-00805F9B34FB"
#define LOG_UUID   "0000FFE4-0000-1000-8000-00805F9B34FB"

class ServerCB : public BLEServerCallbacks {
  void onConnect(BLEServer *) override {
    portENTER_CRITICAL(&mux);
    connected = true;
    portEXIT_CRITICAL(&mux);
    Serial.println("[BLE] 已连接");
  }
  void onDisconnect(BLEServer *) override {
    portENTER_CRITICAL(&mux);
    connected = false;
    pendingButtonPresses = 0;
    portEXIT_CRITICAL(&mux);
    Serial.println("[BLE] 已断开");
  }
};
class FrameCB : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    String v = c->getValue();
    if (v.length() != N_MOD) { Serial.printf("[BLE] 帧长度 %d，应为 %d\n", v.length(), N_MOD); return; }
    portENTER_CRITICAL(&mux);
    for (int i = 0; i < N_MOD; i++) rxFrame[i] = (uint8_t)v[i] & 0x3F;
    newFrame = true;
    portEXIT_CRITICAL(&mux);
  }
};
class CmdCB : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    if (newCmd) return;          // 上一条还没执行完就丢掉
    rxCmd = c->getValue();
    newCmd = true;
  }
};

void initBLE() {
  BLEDevice::init("LingTouch-PCB12");
  BLEDevice::setMTU(185);
  server = BLEDevice::createServer();
  server->setCallbacks(new ServerCB());
  BLEService *svc = server->createService(SVC_UUID);
  chFrame = svc->createCharacteristic(FRAME_UUID, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  chFrame->setCallbacks(new FrameCB());
  chCmd = svc->createCharacteristic(CMD_UUID, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  chCmd->setCallbacks(new CmdCB());
  chEvt = svc->createCharacteristic(EVT_UUID, BLECharacteristic::PROPERTY_NOTIFY);
  chEvt->addDescriptor(new BLE2902());
  chLog = svc->createCharacteristic(LOG_UUID, BLECharacteristic::PROPERTY_NOTIFY);
  chLog->addDescriptor(new BLE2902());
  svc->start();
  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(SVC_UUID);
  adv->setScanResponse(true);
  BLEDevice::startAdvertising();
  Serial.println("[BLE] 广播中: LingTouch-PCB12");
}

void setup() {
  pinMode(PIN_RCLK, OUTPUT);  digitalWrite(PIN_RCLK, HIGH);
  pinMode(PIN_OE, OUTPUT);    digitalWrite(PIN_OE, HIGH);
  pinMode(PIN_SRCLR, OUTPUT); digitalWrite(PIN_SRCLR, HIGH);
  Serial.begin(115200);
  hspi = new SPIClass(HSPI);
  hspi->begin(PIN_SRCLK, -1, PIN_SER, -1);
  hspi->setFrequency(1000000);
  hspi->setDataMode(SPI_MODE0);
  digitalWrite(PIN_SRCLR, LOW); delayMicroseconds(10); digitalWrite(PIN_SRCLR, HIGH);
  allOff();
  initBLE();
  pinMode(PIN_BTN, INPUT_PULLUP);
  if (xTaskCreate(sampleButton, "SW1", 2048, nullptr, 1, nullptr) != pdPASS) {
    Serial.println("[SW1] 按键任务启动失败");
  }
  Serial.println("PCB1_2 驱动就绪（10 模组）");
  printStatus();
}

String sbuf;
void loop() {
  notifyButtonPresses();
  if (newFrame) {
    portENTER_CRITICAL(&mux);
    memcpy(data, rxFrame, N_MOD);
    newFrame = false;
    portEXIT_CRITICAL(&mux);
    refresh(false);
  }
  if (newCmd) { String c = rxCmd; handle(c); newCmd = false; }
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') { if (sbuf.length()) handle(sbuf); sbuf = ""; }
    else if (sbuf.length() < 120) sbuf += c;
  }
  if (!connected && wasConnected) { delay(300); server->startAdvertising(); wasConnected = false; }
  if (connected && !wasConnected) { wasConnected = true; delay(200); printStatus(); }
  delay(2);
}
