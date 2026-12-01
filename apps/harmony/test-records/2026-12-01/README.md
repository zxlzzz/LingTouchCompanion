# 鸿蒙签名、安装与启动补验（2026-12-01）

用户报告DevEco部署失败，错误9568320：`no signature file`。当时部署的是`entry-default-unsigned.hap`，设备在安装阶段拒绝，未进入应用启动阶段。

在DevEco的“文件 → 项目结构 → 项目 → 签名配置”中使用本机已有调试证书，自动生成并保存配置至`apps/harmony/.sign/sign-config.json5`。该目录已被Git忽略；没有修改业务源码、bundleName或项目的build-profile.json5，没有复制密钥、密码或设备授权信息到提交记录中。

| 检查 | 结果 | 记录 |
|---|---|---|
| assembleHap与SignHap | 通过，生成signed HAP | build-signed.txt |
| SDK hap-sign-tool verify-app | 通过；提取的证书/Profile只留本机忽略目录 | signed-package-check.json |
| 模型、许可证及原生依赖 | 17个资源SHA256一致，运行库齐全；原unsigned包所有ZIP成员内容均未改变，签名包新增.pages.info | signed-package-check.json |
| 平板实际安装 | `install bundle successfully.` | device-install.txt |
| 启动EntryAbility | `start ability successfully.` | device-launch.txt |
| 启动后进程观察 | 连续两次查询间隔5秒，进程仍存在且未更换 | device-start-check.json |

设备型号上报DAL-W00，系统字段上报OpenHarmony-7.0.0.111，API26。日志不保留设备序列号或UDID。此次只证明安装和启动成功，没有操作麦克风、相机或手柄，也不能据此判断界面、语音、并发链路或长时运行通过。

产物（路径以仓库根为起点）：`apps/harmony/entry/build/default/outputs/default/entry-default-signed.hap`，65,929,362字节，SHA256：`92b78944cc0219a7da0227e2bdf6320b8750b2ac45ab9176917b589e027cac67`。后续部署应使用signed包。unsigned包仍是构建中间产物，不能直接安装到此设备。

这份调试签名包含设备授权，不能保证其他设备可安装。其他成员同步源码后，应在自己的DevEco中为自己的设备生成本机签名；`.sign`、证书和密码不入Git。未创建commit或推送。

以上记录对应当天较早的安装启动检查。随后用户发现语音加载失败，已另做源码修复和前台唤醒，见[语音修复记录](voice-fix.md)。后续这轮未再生成或安装包，上述signed包不含新修复；以后只有用户明确要求才生成安装包。
