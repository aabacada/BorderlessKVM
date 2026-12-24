; BorderlessKVM Unified x64 + x86 Installer (Simplified Chinese)
; Supports Windows 7 / Windows 10 / Windows 11 (32-bit and 64-bit)

Unicode True
SetCompressor /SOLID lzma

!include "MUI2.nsh"
!include "x64.nsh"
!include "LogicLib.nsh"

!define APP_NAME "无界键鼠"
!define APP_NAME_EN "BorderlessKVM"
!define APP_VERSION "1.2.7"
!define APP_PUBLISHER "BorderlessKVM"
!define APP_EXE "BorderlessKVM.exe"
!define SVC_NAME "BorderlessKVMService"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_NAME_EN}"

Name "${APP_NAME} (${APP_NAME_EN}) ${APP_VERSION}"
OutFile "..\dist\BorderlessKVM-Setup-${APP_VERSION}.exe"
InstallDir "$PROGRAMFILES\${APP_NAME_EN}"
InstallDirRegKey HKLM "${UNINST_KEY}" "InstallLocation"
RequestExecutionLevel admin
ShowInstDetails show
ShowUnInstDetails show

; Icons
!define MUI_ICON "..\assets\app.ico"
!define MUI_UNICON "..\assets\app.ico"

; Pages
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "..\LICENSE"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\${APP_EXE}"
!define MUI_FINISHPAGE_RUN_TEXT "立即启动${APP_NAME}"
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "SimpChinese"

Function .onInit
  ${If} ${RunningX64}
    StrCpy $INSTDIR "$PROGRAMFILES64\${APP_NAME_EN}"
  ${Else}
    StrCpy $INSTDIR "$PROGRAMFILES\${APP_NAME_EN}"
  ${EndIf}
FunctionEnd

Section "${APP_NAME} 主程序（必需）" SecMain
  SectionIn RO
  SetOutPath "$INSTDIR"

  ; Stop existing service & close running instance before upgrade
  nsExec::Exec 'sc stop ${SVC_NAME}'
  Sleep 400
  nsExec::Exec 'taskkill /F /IM ${APP_EXE}'
  Sleep 300

  ${If} ${RunningX64}
    DetailPrint "检测到 64 位 Windows，正在安装 x64 版本..."
    File /oname=${APP_EXE} "..\build-win64\BorderlessKVM-x64.exe"
  ${Else}
    DetailPrint "检测到 32 位 Windows，正在安装 x86 版本..."
    File /oname=${APP_EXE} "..\build-win32\BorderlessKVM-x86.exe"
  ${EndIf}

  WriteUninstaller "$INSTDIR\Uninstall.exe"

  ; Add/Remove Programs registration
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayName" "${APP_NAME} (${APP_NAME_EN})"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayVersion" "${APP_VERSION}"
  WriteRegStr HKLM "${UNINST_KEY}" "Publisher" "${APP_PUBLISHER}"
  WriteRegStr HKLM "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayIcon" "$INSTDIR\${APP_EXE}"
  WriteRegStr HKLM "${UNINST_KEY}" "UninstallString" "$\"$INSTDIR\Uninstall.exe$\""
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoRepair" 1

  ; Start menu shortcuts
  CreateDirectory "$SMPROGRAMS\${APP_NAME}"
  CreateShortCut "$SMPROGRAMS\${APP_NAME}\${APP_NAME}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
  CreateShortCut "$SMPROGRAMS\${APP_NAME}\卸载${APP_NAME}.lnk" "$INSTDIR\Uninstall.exe" "" "$INSTDIR\Uninstall.exe" 0
SectionEnd

Section "桌面快捷方式" SecDesktop
  CreateShortCut "$DESKTOP\${APP_NAME}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
SectionEnd

Section "添加 Windows 防火墙放行规则" SecFirewall
  DetailPrint "正在配置 Windows 防火墙规则 (UDP 24800 / TCP 24801)..."
  nsExec::Exec 'netsh advfirewall firewall delete rule name="BorderlessKVM UDP"'
  nsExec::Exec 'netsh advfirewall firewall delete rule name="BorderlessKVM TCP"'
  nsExec::Exec 'netsh advfirewall firewall add rule name="BorderlessKVM UDP" dir=in action=allow protocol=UDP localport=24800 program="$INSTDIR\${APP_EXE}" enable=yes'
  nsExec::Exec 'netsh advfirewall firewall add rule name="BorderlessKVM TCP" dir=in action=allow protocol=TCP localport=24801 program="$INSTDIR\${APP_EXE}" enable=yes'
SectionEnd

Section "开机自动启动（最小化到托盘）" SecAutostart
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "${APP_NAME_EN}" "$\"$INSTDIR\${APP_EXE}$\" --minimized"
SectionEnd

Section /o "安装系统后台服务（可选，开启后支持开机锁屏与 UAC 弹窗跨屏控制）" SecService
  DetailPrint "正在安装并启动系统后台服务..."
  nsExec::Exec '"$INSTDIR\${APP_EXE}" --install-service'
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecMain} "安装${APP_NAME}核心程序（自动匹配 32 位 / 64 位系统，零运行库依赖，默认独立运行模式）。"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecDesktop} "在桌面创建${APP_NAME}快捷方式。"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecFirewall} "自动允许 UDP 24800 与 TCP 24801 局域网通信，避免连接被防火墙拦截。"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecAutostart} "登录 Windows 后自动在后台系统托盘中启动${APP_NAME}。"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecService} "可选安装 SYSTEM 后台服务，支持在开机锁屏界面与 UAC 提权弹窗桌面跨屏控制。默认不勾选，也可随时在设置界面内安装或卸载。"
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Section "Uninstall"
  nsExec::Exec 'sc stop ${SVC_NAME}'
  Sleep 400
  nsExec::Exec 'sc delete ${SVC_NAME}'
  nsExec::Exec 'taskkill /F /IM ${APP_EXE}'
  Sleep 300

  nsExec::Exec 'netsh advfirewall firewall delete rule name="BorderlessKVM UDP"'
  nsExec::Exec 'netsh advfirewall firewall delete rule name="BorderlessKVM TCP"'

  DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "${APP_NAME_EN}"
  ${ForEach} $0 0 7 + 1
    DeleteRegKey HKCU "Software\Classes\*\shell\BorderlessKVM_Send_$0"
    DeleteRegKey HKCU "Software\Classes\Directory\shell\BorderlessKVM_Send_$0"
  ${Next}
  DeleteRegKey HKLM "${UNINST_KEY}"

  Delete "$DESKTOP\${APP_NAME}.lnk"
  Delete "$DESKTOP\跨屏接收文件.lnk"
  Delete "$SMPROGRAMS\${APP_NAME}\${APP_NAME}.lnk"
  Delete "$SMPROGRAMS\${APP_NAME}\卸载${APP_NAME}.lnk"
  RMDir "$SMPROGRAMS\${APP_NAME}"

  Delete "$INSTDIR\${APP_EXE}"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
SectionEnd
