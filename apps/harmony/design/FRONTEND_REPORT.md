# 灵触随行前端交付

实现依据：本目录 7 份 `.dc.html`，ArkTS / ArkUI、Stage 模型。仅前端，默认启动用户视图。

## 文件

- 新增 `entry/src/main/ets/pages/Home.ets`：出行、寻物、导航占位、陪同开关、设置入口和系统返回处理；宽度 ≥600vp 使用平板双栏。
- 新增 `entry/src/main/ets/frontend/`：
  - `FrontendState.ets`：唯一可观察状态对象 `frontendState`（`@ObservedV2` / `@Trace`）。
  - `DemoSource.ets`：设计稿示例数据及模式对应场景，启动只初始化一次。
  - `FrontendActions.ets`：模式切换及空的说话、重播、结束寻物、触点自检回调。
  - `CameraPreview.ets`：独立浅色画面占位和识别框叠层。
  - `DotMirror.ets`：9列×6行点阵、3列×2行信号位和整体读屏描述。
  - `JourneyControls.ets`：播报卡、模式、说话、重播和结束按钮。
  - `DevicePage.ets`：三张设备卡、六步计算流水线和技术组件标签。
  - `Feedback.ets`：系统短震动、读屏公告；`Palette.ets`：设计稿颜色。
- 新增 `entry/src/main/resources/base/media/lt_*.svg` 共9个：按稿内线条图标重画，无外部字体、图片或网络依赖。
- 修改 `EntryAbility.ets`、`main_pages.json`：首页改为 `pages/Home`，原调试页仍注册；系统栏使用暖白底。
- 修改 `module.json5`：仅增加 `ohos.permission.VIBRATE` 声明。
- 修改两个 `string.json` 的应用名称，以及 `color.json` 的启动背景色。
- 新增 `tools/check-frontend.ps1`：在工程内 `.hvigor/` 生成隔离 Stage 副本，检查新增前端；支持 `-ToolRoot`、`-JavaHome`。不修改正式工程构建配置。

`usb/`、`device/`、`common/`、`entry/src/main/cpp/` 和原 `pages/Index.ets` 已与开始时逐文件 SHA256 比对，全部字节一致。未修改工程外文件，未提交或推送。

## 状态与后续接入

| 内容 | 字段 |
| --- | --- |
| 页面与模式 | `mode`（travel/find/navigate）、`companion`、`settingsOpen` |
| 状态和播报 | `statusText`、`announcementTitle`、`announcementMain`、`announcementDetail`、`channel`（voice/tactile） |
| 触觉镜像 | `dots`（54）、`signals`（6）、`dotSummary`、`signalSummary`、`nearGrid`、`rangeText`、`padRangeText` |
| 相机叠层 | `boxes`（id、标签、数值、警示标记、手机/平板归一化坐标）、`cameraLabel`、`cameraStatus`、`cameraSummary` |
| 寻物 | `findTarget`、`findPhase`、`bearingDegrees`、`distanceMeters`、`heightMeters` |
| 设备 | `devices`（id、名称、状态、键值列表） |
| 引擎 | `stages`（编号、名称、手机/平板说明、耗时）、`pipelineMs`、`pipelineDescription`、`kits`、`padKits` |

接后端时删除 `Home.ets` 对 `initializeDemo()` 的导入和调用，并移除 `DemoSource.ets`；生产者直接更新 `frontendState`，接管 `frontendActions` 回调。嵌套记录使用替换数组/记录的方式更新。页面不直接调用现有后端接口。

## 无障碍与交互

按钮设置独立 `accessibilityText`；设备卡、相机、播报和点阵按语义分组。点阵只读一句描述，不逐点聚焦。模式有选中状态，陪同开关有开关状态；播报主句、补充句或通道变化会通过 `announceForAccessibility` 通知读屏。

说话、重播、模式切换每次激活触发30ms系统震动。所有按钮至少48vp高。说话、重播、结束和自检只调用空回调，不假装完成语音或硬件操作。

接口依据：[华为震动开发指导](https://developer.huawei.com/consumer/en/doc/harmonyos-guides/vibrator-guidelines/)、[VIBRATE系统授权声明](https://developer.huawei.com/consumer/cn/doc/doccenter-capabilities/permissions-for-all/)、[读屏公告指导](https://developer.huawei.com/consumer/en/doc/harmonyos-guides/arkts-universal-attributes-accessibility/)，并核对本机 SDK 的 vibrator、accessibility、window 声明。VIBRATE 是系统授权，无运行时权限弹窗。

## 实际验证与阻塞

- **新增前端 ArkTS 编译：通过。** 最终源文件复制至隔离副本，实际日志为 `Finished :entry:default@CompileArkTS... after 2 s 359 ms`；本轮无新增前端 ArkTS 错误或 API兼容性警告。这不代表完整工程通过。
- **完整工程 assembleHap：执行过，失败。** 使用本机 `D:/commandline-tools-windows-x64-26.0.0.851/command-line-tools` 自带 Node、Hvigor 6.26.8 和 SDK。任务 `:entry:default@BuildNativeWithNinja` 失败，原文包括：

  ```text
  core/include/lingtouch/result.h:31:8: error: no template named 'optional' in namespace 'std'
  core/include/lingtouch/config.h:57:8: error: no template named 'optional' in namespace 'std'
  entry/src/main/cpp/napi_init.cpp:287:14: error: no template named 'optional' in namespace 'std'
  ninja: build stopped: subcommand failed.
  ```

  未为绕过该错误改动 native 源码或正式构建配置。
- **隔离副本 HAP 打包：失败。** ArkTS 编译完成后，`PackageHap` 原文为 `Error Code: 00308018 Unknown Error`、`spawn java ENOENT`；命令环境没有可用的 `java`，工具包 `tool/` 下仅看到 Node。未生成可交付 HAP，未签名、未装机。隔离副本只包含新增前端，不代表原调试页、native 或后端通过编译。
- **状态检查：通过。** 在 Node 中运行转译后的状态/示例模块，对照 HTML 原数组核对手机及平板点阵、全部设备键值、六步流水线及63ms总和；验证出行→寻物→导航→出行、54+6点数量、空回调不修改状态、设置返回保留模式与陪同状态。
- **视觉、触摸及实际读屏/震动：未真机验证。** 本次没有装机或运行设备测试，不能将编译和状态检查写成实际设备验收通过。

首次 wrapper 启动曾因用户目录缓存权限及 pnpm 下载 `EACCES` 失败；后续直接使用工具包内已安装的 Hvigor，并把新增检查缓存留在工程内，成功执行到上述编译阶段。

清理限制：自动审批拒绝了工程内临时目录的递归删除，返回原文只有 `blocked by policy`。`.build-cache/`、`.hvigor/frontend-check/`、`.hvigor/frontend-tools/` 及检查日志因此仍在；4个指向外部工具包的目录链接已先行解除。这些是构建缓存/隔离副本，不是另一套交付工程。

## 与设计稿的调整

- 按要求使用系统默认字体，未使用 HTML 引用的 Noto / JetBrains 网络字体。
- 稿中44vp按钮扩大至48vp；手机短屏支持滚动，平板两栏随实际窗口宽度分配，识别框按归一化坐标缩放。600–1099vp设置页允许文字换行；宽平板保留设备列与流水线列的1:2结构。
- 平板按稿固定同屏显示用户区和陪同区，陪同按钮保持选中并提示已同屏；手机按钮切换 `companion`。寻物按稿不显示信号位，状态中仍保留6点。
- 寻物用户视图沿用 Main 大字卡并提供结束入口。导航没有设计稿，按任务要求只展示“说出目的地”的大字卡；手机即使开启陪同也显示该大字版式。
- 页面里的连接状态、识别结果及耗时均为稿内示例，真实相机、识别、语音、蓝牙未接入。

## 整包编译

本轮仅修改两处配置，未改前端及其他后端源码：

- `entry/src/main/cpp/CMakeLists.txt` 第14–15行，在 `add_subdirectory` 前增加 `set(CMAKE_CXX_STANDARD 17)` 和 `set(CMAKE_CXX_STANDARD_REQUIRED ON)`。
- `.gitignore` 第7行增加 `/.build-cache/`；原有 `/.hvigor` 已覆盖 `.hvigor/`，保留原条目。实际执行 `git check-ignore`，两个缓存目录均被忽略。

**正式工程 native 编译通过；整包仍失败，未生成任何 `.hap`。** 日志原文：`Finished :entry:default@BuildNativeWithNinja... after 1 s 880 ms`。`std::optional` 错误已消失，libusb 没有报错，所以 `LINGTOUCH_HARMONY_LIBUSB` 保持 `ON`，没有切为 `OFF`。

在正式目录 `C:/Users/Hsinlung/Desktop/LingTouchCompanion/apps/harmony` 执行，使用本机工具包内已安装的 Hvigor，未使用隔离副本：

```powershell
$taskToolRoot = 'D:/commandline-tools-windows-x64-26.0.0.851/command-line-tools'
$env:NODE_PATH = Join-Path (Get-Location) '.build-cache/node_modules'
$env:HVIGOR_USER_HOME = Join-Path (Get-Location) '.build-cache/hvigor'
$env:DEVECO_SDK_HOME = "$taskToolRoot/sdk"
& "$taskToolRoot/tool/node/node.exe" "$taskToolRoot/hvigor/hvigor/bin/hvigor.js" --mode module -p product=default -p module=entry@default assembleHap --no-daemon
```

命令使用的 `.build-cache/node_modules/@ohos/{hvigor,hvigor-ohos-plugin}` 是指向工具包相应目录的链接。完整输出保存在 `.hvigor/full-hap-build.log`。

构建随后在 `:entry:default@CompileArkTS` 停止；以下为10条具体错误原文（汇总另计一条错误）：

```text
Error Message: Use explicit types instead of "any", "unknown" (arkts-no-any-unknown) At File: C:/Users/Hsinlung/Desktop/LingTouchCompanion/apps/harmony/entry/src/main/ets/usb/Cs30Usb.ets:121:11
Error Message: Use explicit types instead of "any", "unknown" (arkts-no-any-unknown) At File: C:/Users/Hsinlung/Desktop/LingTouchCompanion/apps/harmony/entry/src/main/ets/usb/Cs30Usb.ets:122:11
Error Message: Use explicit types instead of "any", "unknown" (arkts-no-any-unknown) At File: C:/Users/Hsinlung/Desktop/LingTouchCompanion/apps/harmony/entry/src/main/ets/usb/Cs30Usb.ets:125:13
Error Message: Use explicit types instead of "any", "unknown" (arkts-no-any-unknown) At File: C:/Users/Hsinlung/Desktop/LingTouchCompanion/apps/harmony/entry/src/main/ets/usb/Cs30Usb.ets:146:17
Error Message: Use explicit types instead of "any", "unknown" (arkts-no-any-unknown) At File: C:/Users/Hsinlung/Desktop/LingTouchCompanion/apps/harmony/entry/src/main/ets/usb/Cs30Usb.ets:175:11
Error Message: Use explicit types instead of "any", "unknown" (arkts-no-any-unknown) At File: C:/Users/Hsinlung/Desktop/LingTouchCompanion/apps/harmony/entry/src/main/ets/usb/Cs30Usb.ets:183:11
Error Message: Use explicit types instead of "any", "unknown" (arkts-no-any-unknown) At File: C:/Users/Hsinlung/Desktop/LingTouchCompanion/apps/harmony/entry/src/main/ets/usb/Cs30Usb.ets:255:11
Error Message: Use explicit types instead of "any", "unknown" (arkts-no-any-unknown) At File: C:/Users/Hsinlung/Desktop/LingTouchCompanion/apps/harmony/entry/src/main/ets/pages/Index.ets:150:11
Error Message: Use explicit types instead of "any", "unknown" (arkts-no-any-unknown) At File: C:/Users/Hsinlung/Desktop/LingTouchCompanion/apps/harmony/entry/src/main/ets/pages/Index.ets:152:13
Error Message: Use explicit types instead of "any", "unknown" (arkts-no-any-unknown) At File: C:/Users/Hsinlung/Desktop/LingTouchCompanion/apps/harmony/entry/src/main/ets/pages/Index.ets:308:17
COMPILE RESULT:FAIL {ERROR:11 WARN:17}
Execution failed for task 'default@CompileArkTS'.
> hvigor ERROR: BUILD FAILED in 8 s 272 ms
```

这些错误位于原有受保护的 USB 实现和调试页，本轮未修改，也未通过移除调试页或关闭类型检查来绕过。

**Java 查找：未找到可用的 DevEco Studio/jbr，未设置 `JAVA_HOME`。** 已检查 C盘两个 Program Files、D盘顶层及其下一层、`D:/tools`、`D:/sth`、`D:/Program Files`、安装登记项和 DevEco 开始菜单/桌面快捷方式；没有发现可用路径，`Get-Command java` 也没有结果。`C:/Users/Hsinlung/AppData/Local/Huawei` 不存在；读取 `AppData/Local/Programs`、`AppData/Local/JetBrains` 时明确返回“访问被拒绝”，因此不能断言本机完全没有 DevEco。此次正式构建在 ArkTS 阶段已停止，未到达 Java 打包步骤，不能认为此前的 Java 问题已解决。

未签名、未装机，未 commit/push。`git diff --check` 无空白错误。

### 本轮补类型与换行核对

**正式工程 ArkTS 和 native 已全部通过，只差打包环境。** 使用本节相同命令重跑正式工程 `assembleHap`，没有使用隔离副本；在 `PackageHap` 缺少 Java 时按要求停止，没有继续调整源码或打包环境。

10处错误均来自 `libentry.so` 调用结果的类型推导，未涉及 catch。类型依据为现有 `entry/src/main/cpp/types/libentry/index.d.ts`（这些接口属于项目自己的 NAPI 声明，不是系统 USB SDK 接口）：

| 文件 | 变量及补充类型 | 对应声明 |
| --- | --- | --- |
| `usb/Cs30Usb.ets` | `timeout: number`、`endpoint: number` | `ProtocolInfo.controlTimeoutMs`、`ProtocolInfo.isoEndpoint` |
| 同上 | `count: number`、`step: StartupStep` | `startupStepCount()`、`startupStep()` |
| 同上 | 控制响应 `r: string`、`cal: string`、打开fd结果 `r: string` | `onStartupResponse()`、`finishStartup()`、`openFd()` |
| `pages/Index.ets` | `frame: ArrayBuffer \| undefined` | `encodeLatest()` |
| 同上 | 两处 `err: string` | `lastError()`、`saveLatestFrame()` |

没有添加类型断言、改动逻辑、删除代码或关闭检查。执行了文本断言：移除这10个新增的类型注解后，两份旧代码与 HEAD 完全一致（按LF比较）。`cpp/` 下本轮没有新增修改，core、perception及前端页面未修改。

最终构建日志原文：

```text
> hvigor Finished :entry:default@BuildNativeWithNinja... after 115 ms
> hvigor Finished :entry:default@CompileArkTS... after 2 s 684 ms
> hvigor Finished :entry:default@GeneratePkgModuleJson... after 3 ms
> hvigor Finished :entry:default@ProcessCompiledResources... after 1 ms
> hvigor ERROR: Failed :entry:default@PackageHap...
> hvigor ERROR: Error Code: 00308018 Unknown Error
spawn java ENOENT
> hvigor ERROR: BUILD FAILED in 5 s 884 ms
```

本轮无 ArkTS 编译错误；原代码仍有 NAPI 验证提示、可能抛异常、旧API弃用及平板API兼容性警告，没有为消除警告扩大修改。未生成 `.hap`，未签名、未装机。最新完整日志仍为 `.hvigor/full-hap-build.log`，覆盖上轮日志；上轮错误原文已保留于本节前文。

换行检查：`git ls-files --eol` 显示 HEAD/index 为LF、工作区原为CRLF，且本机 `core.autocrlf=true`。已将以下10个涉及改动的已有文件恢复为 HEAD 的LF，无BOM：`.gitignore`、`cpp/CMakeLists.txt`、`EntryAbility.ets`、`main_pages.json`、`module.json5`、两个应用名称 `string.json`、`color.json`，以及本轮补类型的 `Cs30Usb.ets`、`Index.ets`。逐文件断言换行以外的字符不变；随后 `git ls-files --eol` 均为 `i/lf w/lf`。

对这10个文件同时检查普通 `git diff --stat` 和 `git -c core.autocrlf=false diff --stat`，均仅27行新增、14行删除；其中 CMake只增加2行、gitignore只增加1行、USB为7行类型替换、Index为3行类型替换，其余仅保留此前真实前端改动。`git diff --check` 无空白错误。Git另提示其 `core.autocrlf=true` 设置可能在下次检出时重新转换为CRLF，本轮没有更改用户的Git配置，也未修改其他未涉及文件的换行。
