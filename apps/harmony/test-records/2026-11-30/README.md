# 鸿蒙接入记录（2026-11-30）

实现：共用Interaction/Session，Node-API异步语音，前台录音/播放，Engine新结果、SW1、当前模式编码和旧待发帧过滤。相机reset内部通知同时清交互缓存，未改SensorAdapter或感知算法。

| 项目 | 状态 | 记录 |
|---|---|---|
| 原生/ArkTS/assembleHap | 通过，无签名配置，产物未签名 | build.txt |
| 标准Node真插件：原链路、新交互与实际ASR/TTS | 通过 | host-napi.txt |
| 模拟鸿蒙TypedArray字节数语义真插件 | 通过 | host-ohos.txt |
| FD恢复、Worker、控制器、预览、线程池、生命周期 | 通过；含9000帧虚拟预览、36次强制Worker终止 | regressions.txt |
| 语音资源安装与音频取消生命周期 | 4组通过，运行实际VoiceController、模拟SDK | voice-host.txt |
| HAP资源与ARM64依赖检查 | 17个资源SHA256一致，5个原生库；许可证/模型卡齐全，无旧模型残留 | package-check.json |
| 真平板安装与完整链路 | 未测试，用户决定后续做 | — |

真插件运行实际C++/NAPI与语音模型，USB用故障stub，故意拒绝初始化；Worker/预览脚本使用模拟系统和虚拟时间，其日志不是实机收帧证据。

DevEco26.0，保持既有compatible API18。原有蓝牙级别/弃用警告保留，新语音也有设备能力/弃用提示，详见日志，不宣称所有API18平板兼容。构建曾因命令环境找不到Node/java失败，使用本机工具绝对路径和本次进程环境后通过，未改系统设置。

产物（仓库根起）：apps/harmony/entry/build/default/outputs/default/entry-default-unsigned.hap。DevEco配置自己的签名后再安装，密钥不提交。新检出先运行python agent/native/tools/prepare_speech.py --platform harmony再构建。

真插件复现：构建核心后，powershell -File apps/harmony/tools/build_interaction_host.ps1；-OhosSemantics生成第二份；-NodeHeaders、-Zig、-CoreBuild指定工具位置。随后node apps/harmony/tools/interaction_host_test.js <插件绝对路径> [模型目录] [16kHz WAV]。已有插件构建也需要新增interaction_napi.cpp并链接lingtouch_agent。

后续真机核对麦克风权限、音频能力、资源安装、页面隐藏/取消、音频中断与实际USB并发。实际高度/寻物/楼梯生产者仍待对方交付。

交付前补查发现并修复：文件读取offset相对当前指针，再累计传入会跳读大模型文件；改为顺序分段读取。测试覆盖超过3块64KiB的文件、安装后复用、同大小损坏后重装和非法路径。取消正在创建的录音后，任务保持占用至释放完成，防止重开重叠；停止旧播放期间取消不会再启动收音；页面隐藏后迟到合成不创建播放器。修复后重新构建HAP通过。

复现：仓库根执行`node apps/harmony/tools/voice_host_test.js`；`python agent/native/tools/check_voice_package.py --platform harmony --report apps/harmony/test-records/2026-11-30/package-check.json`。Node脚本不连接真实音频设备，不能代替真机验证。打包检查记录HAP SHA256，HAP仍未签名。
