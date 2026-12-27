; One MSI owns the installation, Start menu shortcut and uninstall entry.
Unicode true
!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"
Name "Aperture ${VERSION}"
OutFile "Aperture-x64.exe"
RequestExecutionLevel admin
SetCompressor /FINAL zlib
SetCompress off
CRCCheck force
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "Aperture"
VIAddVersionKey "FileDescription" "Aperture Setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "Aperture Contributors"

!define MUI_ICON "Aperture\Resources\aperture.ico"
!define MUI_ABORTWARNING
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "LICENSE.txt"
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "Russian"

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "Aperture requires 64-bit Windows." /SD IDOK
    SetErrorLevel 1633
    Abort
  ${EndIf}
FunctionEnd

Section "Aperture"
  InitPluginsDir
  SetOutPath "$PLUGINSDIR"
  File "Aperture.msi"
  ClearErrors
  ExecWait '"$SYSDIR\msiexec.exe" /i "$PLUGINSDIR\Aperture.msi" /qn /norestart' $0
  ${If} ${Errors}
    StrCpy $0 1603
  ${EndIf}
  ${If} $0 == 3010
    SetRebootFlag true
  ${ElseIf} $0 != 0
    MessageBox MB_ICONSTOP "Windows Installer (MSI) · $0" /SD IDOK
    SetErrorLevel $0
    Abort
  ${EndIf}
SectionEnd
