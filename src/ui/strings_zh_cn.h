#pragma once

namespace bkvm {
namespace ui {
namespace str {

inline constexpr const char* kAppTitle = "无界键鼠 (BorderlessKVM)";
inline constexpr const char* kAppName = "无界键鼠";

inline constexpr const char* kTabDevices = "设备与布局";
inline constexpr const char* kTabSharing = "跨屏与共享";
inline constexpr const char* kTabNetwork = "网络与连接";
inline constexpr const char* kTabStatus  = "状态与日志";

inline constexpr const char* kLocalMachine = "本机信息：";
inline constexpr const char* kSecurityKeyLabel = "共享安全码（所有电脑须一致）：";
inline constexpr const char* kBtnGenKey = "重新生成";
inline constexpr const char* kBtnCopyKey = "复制";
inline constexpr const char* kBtnApplyKey = "应用安全码";
inline constexpr const char* kLayoutLabel = "屏幕排列布局（鼠标拖拽下方卡片可调整顺序）：";
inline constexpr const char* kRadioRow1x4 = "单行水平排列 (1×4)";
inline constexpr const char* kRadioGrid2x2 = "2×2 矩阵网格";
inline constexpr const char* kDiscoveredLabel = "局域网已发现 / 已连接设备：";
inline constexpr const char* kBtnRescan = "重新扫描并重连";

inline constexpr const char* kChkEnableSharing = "启用跨屏键鼠共享";
inline constexpr const char* kChkAvoidCorners = "避开屏幕四角防误触（靠近关闭/开始按钮时不跨屏）";
inline constexpr const char* kChkClipText = "共享剪贴板纯文本";
inline constexpr const char* kChkClipImage = "共享剪贴板图片 / 截图";
inline constexpr const char* kChkClipFiles = "启用跨机文件复制粘贴 (Ctrl+C / Ctrl+V)";
inline constexpr const char* kChkEdgeDrag = "启用屏幕边缘拖拽传文件（拖出屏幕自动保存到接收目录）";
inline constexpr const char* kRecvDirLabel = "文件接收目录：";
inline constexpr const char* kBtnBrowse = "浏览...";
inline constexpr const char* kBtnOpenDir = "打开目录";
inline constexpr const char* kChkAutoStart = "开机自动启动（最小化到系统托盘）";
inline constexpr const char* kBtnRunAdmin = "以管理员身份重新启动";
inline constexpr const char* kAdminYes = "当前权限：管理员（可操作管理员窗口）";
inline constexpr const char* kAdminNo = "当前权限：普通用户（如需操作管理员窗口请提权重启）";

inline constexpr const char* kUdpPortLabel = "UDP 发现端口：";
inline constexpr const char* kTcpPortLabel = "TCP 通信端口：";
inline constexpr const char* kBtnSaveRestartNet = "保存并重启网络";
inline constexpr const char* kBtnFirewall = "一键配置 Windows 防火墙放行";
inline constexpr const char* kManualPeersLabel = "手动指定对方 IP / 主机名（兼容禁广播或跨网段）：";
inline constexpr const char* kBtnAdd = "添加";
inline constexpr const char* kBtnRemove = "删除选中";

inline constexpr const char* kStatusHint = "紧急收回控制权快捷键：Ctrl + Alt + Home   |   关闭窗口时将最小化到系统托盘运行";
inline constexpr const char* kBtnClearLog = "清空日志";
inline constexpr const char* kBtnCopyLog = "复制日志";

inline constexpr const char* kTrayOpen = "打开主界面";
inline constexpr const char* kTrayPause = "暂停跨屏共享";
inline constexpr const char* kTrayResume = "恢复跨屏共享";
inline constexpr const char* kTrayReconnect = "重新连接所有设备";
inline constexpr const char* kTrayOpenRecv = "打开文件接收目录";
inline constexpr const char* kTrayRunAdmin = "以管理员身份重新启动";
inline constexpr const char* kTrayExit = "退出无界键鼠";

inline constexpr const char* kProgSending = "正在发送文件";
inline constexpr const char* kProgReceiving = "正在接收文件";
inline constexpr const char* kProgDone = "传输完成";
inline constexpr const char* kProgCanceled = "已取消传输";
inline constexpr const char* kProgFailed = "传输失败";
inline constexpr const char* kBtnCancel = "取消";
inline constexpr const char* kBtnClose = "关闭";
inline constexpr const char* kBtnOpenFolder = "打开文件夹";

} // namespace str
} // namespace ui
} // namespace bkvm
