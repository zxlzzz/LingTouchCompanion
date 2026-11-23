// PCB1_2 上电回读：只测 10 颗 595 的移位链（SER/SRCLK/SRCLR#/末级 QH'->GPIO13）
// OE# 一直为高（595 输出关闭），不打 RCLK，模组不会被驱动。
// 串口 115200。命令：r=重测  h=全灌1并保持  l=全灌0并保持
// h/l 用来定位断点：保持后用万用表量各颗 595 的 9 脚（SER_02..SER_10），第一颗读数不对的就是断点。

#define PIN_SER    11
#define PIN_SRCLK  12
#define PIN_RCLK   10
#define PIN_OE      9
#define PIN_SRCLR   8
#define PIN_QH     13   // U46.9 -> GPIO13

const int CHAIN_BITS = 80;   // 10 级 x 8 位
const int MAX_PROBE  = 200;

void clk() { digitalWrite(PIN_SRCLK, HIGH); delayMicroseconds(2); digitalWrite(PIN_SRCLK, LOW); delayMicroseconds(2); }
void shiftBit(int b) { digitalWrite(PIN_SER, b ? HIGH : LOW); delayMicroseconds(1); clk(); }
void clearChain() { digitalWrite(PIN_SRCLR, LOW); delayMicroseconds(5); digitalWrite(PIN_SRCLR, HIGH); delayMicroseconds(5); }

// 清零后送一个 1，数多少个时钟后在 GPIO13 出现。应为 80。
int measureLength() {
  clearChain();
  if (digitalRead(PIN_QH)) return -1;          // 清零后末级还是 1：SRCLR# 或 GPIO13 有问题
  shiftBit(1);
  for (int n = 1; n <= MAX_PROBE; n++) {
    if (digitalRead(PIN_QH)) return n;
    shiftBit(0);
  }
  return 0;                                    // 一直没出来：链断了
}

// 灌入 80 位图样，再一边移出一边读，比对。返回错误位数。
int patternTest(const char *name, int (*bitAt)(int)) {
  clearChain();
  for (int i = 0; i < CHAIN_BITS; i++) shiftBit(bitAt(i));
  int err = 0;
  String got = "";
  for (int i = 0; i < CHAIN_BITS; i++) {
    int v = digitalRead(PIN_QH);
    got += v ? '1' : '0';
    if (v != bitAt(i)) err++;
    shiftBit(0);
  }
  Serial.printf("  %-8s 错 %2d 位  读回 %s\n", name, err, got.c_str());
  return err;
}

int allZero(int i) { return 0; }
int allOne(int i)  { return 1; }
int alt(int i)     { return i & 1; }
int marker(int i)  { return ((i % 8) == (i / 8) % 8) ? 1 : 0; }   // 每 8 位一个 1，位置逐级错开

void runAll() {
  Serial.println("\n==== PCB1_2 移位链回读 ====");
  int len = measureLength();
  if (len == -1)      Serial.println("链长: 清零后 GPIO13 仍为高 -> 查 SRCLR#(J_test 2) 和 GPIO13(J_test 1)");
  else if (len == 0)  Serial.println("链长: 200 个时钟内没读到 -> 链断了或 SRCLK 没到，用 h/l 定位");
  else                Serial.printf("链长: %d 位 (应为 %d)%s\n", len, CHAIN_BITS, len == CHAIN_BITS ? "  OK" : "  不对");
  int e = 0;
  e += patternTest("全0", allZero);
  e += patternTest("全1", allOne);
  e += patternTest("交替", alt);
  e += patternTest("错位", marker);
  Serial.println((len == CHAIN_BITS && e == 0) ? "结论: 移位链通过" : "结论: 未通过，把上面整段发回");
  clearChain();
}

void hold(int b) {
  clearChain();
  for (int i = 0; i < CHAIN_BITS + 8; i++) shiftBit(b);
  digitalWrite(PIN_SER, b ? HIGH : LOW);
  Serial.printf("已全灌 %d 并保持。量各颗 595 的 9 脚应都是 %s\n", b, b ? "约3.3V" : "约0V");
}

void setup() {
  pinMode(PIN_OE, OUTPUT);    digitalWrite(PIN_OE, HIGH);   // 先关输出
  pinMode(PIN_RCLK, OUTPUT);  digitalWrite(PIN_RCLK, LOW);
  pinMode(PIN_SRCLR, OUTPUT); digitalWrite(PIN_SRCLR, HIGH);
  pinMode(PIN_SRCLK, OUTPUT); digitalWrite(PIN_SRCLK, LOW);
  pinMode(PIN_SER, OUTPUT);   digitalWrite(PIN_SER, LOW);
  pinMode(PIN_QH, INPUT);
  Serial.begin(115200);
  delay(1500);
  runAll();
}

void loop() {
  if (Serial.available()) {
    char c = Serial.read();
    if (c == 'r') runAll();
    else if (c == 'h') hold(1);
    else if (c == 'l') hold(0);
  }
}
