Unicode true
!include "MUI2.nsh"
!include "x64.nsh"

!define PRODUCT "CloudUpdate 启动器"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\CloudUpdate.Launcher"
Name "${PRODUCT}"
OutFile "${SETUP_EXE}"
InstallDir "$LOCALAPPDATA\CloudUpdateLauncher"
InstallDirRegKey HKCU "${UNINSTALL_KEY}" "InstallLocation"
RequestExecutionLevel user
SetCompressor /SOLID lzma
VIProductVersion "${PRODUCT_VERSION}.0"
VIAddVersionKey /LANG=2052 "ProductName" "${PRODUCT}"
VIAddVersionKey /LANG=2052 "FileDescription" "CloudUpdate 启动器安装程序"
VIAddVersionKey /LANG=2052 "FileVersion" "${PRODUCT_VERSION}"
VIAddVersionKey /LANG=2052 "LegalCopyright" "CloudUpdate"

!define MUI_ICON "${PAYLOAD}\ui\launcher.ico"
!define MUI_UNICON "${PAYLOAD}\ui\launcher.ico"
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\Launcher.exe"
!define MUI_FINISHPAGE_RUN_NOTCHECKED
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "SimpChinese"

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_OK|MB_ICONSTOP "此启动器需要 64 位 Windows。" /SD IDOK
    SetErrorLevel 1
    Quit
  ${EndIf}
FunctionEnd

!macro CheckLauncherClosed
  System::Call 'kernel32::OpenMutexW(i 0x00100000, i 0, w "Global\CloudUpdate.Launcher.SingleInstance.{9B2E4F1A-7C3D-4A8E-9F2B-1D6E5C8A0B4F}") p.r0'
  ${If} $0 != 0
    System::Call 'kernel32::CloseHandle(p r0)'
    MessageBox MB_OK|MB_ICONSTOP "请先关闭 CloudUpdate 启动器，再重试。" /SD IDOK
    SetErrorLevel 1
    Quit
  ${EndIf}
!macroend

Section "Install"
  !insertmacro CheckLauncherClosed
  SetOutPath "$INSTDIR"
  File /r /x "launcher_config.json" "${PAYLOAD}\*"
  SetOverwrite off
  File "${PAYLOAD}\launcher_config.json"
  SetOverwrite on

  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateShortCut "$SMPROGRAMS\CloudUpdate 启动器.lnk" "$INSTDIR\Launcher.exe"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayName" "${PRODUCT}"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayVersion" "${PRODUCT_VERSION}"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\Launcher.exe,0"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "UninstallString" '$\"$INSTDIR\Uninstall.exe$\"'
  WriteRegStr HKCU "${UNINSTALL_KEY}" "QuietUninstallString" '$\"$INSTDIR\Uninstall.exe$\" /S'
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoRepair" 1
SectionEnd

Section "Uninstall"
  !insertmacro CheckLauncherClosed
  !include "${UNINSTALL_INCLUDE}"
  Delete "$INSTDIR\Uninstall.exe"
  Delete "$SMPROGRAMS\CloudUpdate 启动器.lnk"
  DeleteRegKey HKCU "${UNINSTALL_KEY}"
  RMDir "$INSTDIR\ui"
  RMDir "$INSTDIR\Background"
  RMDir "$INSTDIR"
SectionEnd
