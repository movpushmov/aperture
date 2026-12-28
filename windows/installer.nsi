; One MSI owns the installation, Start menu shortcut and uninstall entry.
Unicode true
!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "FileFunc.nsh"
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

LangString InstallFailed ${LANG_ENGLISH} "Windows Installer error $0.$\r$\nClose Aperture, then run Setup again to repair it.$\r$\nLog file: $1"
LangString InstallFailed ${LANG_RUSSIAN} "Ошибка Windows Installer $0.$\r$\nЗакройте Апертуру и снова запустите установщик для восстановления.$\r$\nЖурнал: $1"
LangString CheckFailed ${LANG_ENGLISH} "Setup could not verify Aperture.exe. Run Setup again to repair Aperture.$\r$\nLog file: $1"
LangString CheckFailed ${LANG_RUSSIAN} "Не удалось проверить Aperture.exe. Повторите установку для восстановления программы.$\r$\nЖурнал: $1"

LangString BackupFailed ${LANG_ENGLISH} "Could not back up Aperture. Close the app and check available disk space. Setup stopped before changing the installation."
LangString BackupFailed ${LANG_RUSSIAN} "Не удалось создать резервную копию. Закройте Апертуру и проверьте свободное место на диске. Установка не изменена."
LangString KeptBackup ${LANG_ENGLISH} "Recovery was incomplete. Your previous version is available in $Backup"
LangString KeptBackup ${LANG_RUSSIAN} "Восстановление не завершено. Предыдущая версия осталась в папке $Backup"

; Keep a second copy only for the duration of a managed upgrade. This is
; independent of MSI rollback. Never restore over an existing file or import
; data from Temp, the download directory or an unknown installation path.
Var Backup
Var FromRoot
Var ToRoot
Var Restoring

Function ProtectDirectory
  ClearErrors
  ; Refuse junctions and symlinks in either direction.
  System::Call 'kernel32::GetFileAttributesW(w "$FromRoot\$4") i.r5'
  ${If} $5 != -1
    IntOp $5 $5 & 0x410
    ${If} $5 != 16
      SetErrors
      Return
    ${EndIf}
  ${EndIf}
  IfFileExists "$ToRoot\$4\*.*" +2
  CreateDirectory "$ToRoot\$4"
  IfErrors unsafeDirectory
  System::Call 'kernel32::GetFileAttributesW(w "$ToRoot\$4") i.r5'
  IntOp $5 $5 & 0x410
  ${If} $5 == 16
    ClearErrors
    Return
  ${EndIf}
unsafeDirectory:
  SetErrors
FunctionEnd

Function ProtectFile
  ClearErrors
  System::Call 'kernel32::GetFileAttributesW(w "$FromRoot\$4") i.r5 ?e'
  Pop $6
  ${If} $5 == -1
    ${If} $6 == 2
    ${OrIf} $6 == 3
      Return
    ${EndIf}
    SetErrors
    Return
  ${EndIf}
  IntOp $5 $5 & 0x410
  ${If} $5 != 0
    SetErrors
    Return
  ${EndIf}
  System::Call 'kernel32::CopyFileW(w "$FromRoot\$4", w "$ToRoot\$4", i 1) i.r5 ?e'
  Pop $6
  ${If} $5 == 0
    ${If} $Restoring == 1
    ${AndIf} $6 == 80 ; ERROR_FILE_EXISTS
      ClearErrors
      Return
    ${EndIf}
    SetErrors
  ${EndIf}
FunctionEnd

Function CopyPayload
  !include "snapshot.nsh"
  ClearErrors
  Return
failed:
  SetErrors
FunctionEnd

Function DropBackup
  ${If} $Backup != ""
    RMDir /r "$Backup"
    StrCpy $Backup ""
  ${EndIf}
FunctionEnd

Function PrepareBackup
  StrCpy $Backup ""
  StrCpy $Restoring 0
  StrCpy $FromRoot "$PROGRAMFILES64\Aperture"
  IfFileExists "$FromRoot\Resources\Installation" 0 skip
  IfFileExists "$FromRoot\Aperture.exe" 0 skip
  ; Use an exclusive, admin-owned sibling directory for trusted app files.
  ClearErrors
  GetTempFileName $4 "$PROGRAMFILES64"
  IfErrors failed
  ${GetParent} "$4" $5
  Delete "$4"
  IfErrors failed
  ${If} $5 != "$PROGRAMFILES64"
    Goto failed
  ${EndIf}
  System::Call 'kernel32::CreateDirectoryW(w r4, p 0) i.r5'
  ${If} $5 == 0
    Goto failed
  ${EndIf}
  StrCpy $Backup "$4"
  StrCpy $ToRoot "$Backup"
  Call CopyPayload
  IfErrors failed
skip:
  ClearErrors
  Return
failed:
  Call DropBackup
  SetErrors
FunctionEnd

Section "Aperture"
  InitPluginsDir
  SetOutPath "$PLUGINSDIR"
  File "Aperture.msi"
  Call PrepareBackup
  ${If} ${Errors}
    MessageBox MB_ICONSTOP "$(BackupFailed)" /SD IDOK
    SetErrorLevel 1603
    Abort
  ${EndIf}
  ; The plug-in directory disappears on exit. Keep a failure log outside it.
  GetTempFileName $1 "$TEMP"
  ClearErrors
  ExecWait '"$SYSDIR\msiexec.exe" /i "$PLUGINSDIR\Aperture.msi" /qn /norestart /L*v "$1"' $0
  ${If} ${Errors}
    StrCpy $0 1603
  ${EndIf}
  ${If} $0 == 3010
    SetRebootFlag true
    SetErrorLevel 3010
  ${ElseIf} $0 != 0
    Goto failed
  ${Else}
    IfFileExists "$PROGRAMFILES64\Aperture\Aperture.exe" 0 failed
    ClearErrors
    FileOpen $2 "$PROGRAMFILES64\Aperture\Resources\Aperture.version" r
    IfErrors failed
    FileRead $2 $3
    FileClose $2
    ${If} $3 != "${VERSION}$\n"
    ${AndIf} $3 != "${VERSION}$\r$\n"
    ${AndIf} $3 != "${VERSION}"
      Goto failed
    ${EndIf}
  ${EndIf}
  Call DropBackup
  Delete "$1"
  Goto done
failed:
  ${If} $Backup != ""
    ; Do not mix an older payload into a committed new release when
    ; retiring its registration was the only part that failed.
    IfFileExists "$PROGRAMFILES64\Aperture\Aperture.exe" intact
    StrCpy $Restoring 1
    StrCpy $FromRoot "$Backup"
    StrCpy $ToRoot "$PROGRAMFILES64\Aperture"
    Call CopyPayload
    IfErrors kept
    IfFileExists "$ToRoot\Aperture.exe" 0 kept
    SetShellVarContext all
    IfFileExists "$SMPROGRAMS\Aperture.lnk" intact
    SetOutPath "$ToRoot"
    CreateShortcut "$SMPROGRAMS\Aperture.lnk" "$ToRoot\Aperture.exe"
    IfErrors kept intact
kept:
    MessageBox MB_ICONSTOP "$(KeptBackup)" /SD IDOK
    Goto report
intact:
    Call DropBackup
  ${EndIf}
report:
  ClearErrors
  Rename "$1" "$1.log"
  IfErrors +2
  StrCpy $1 "$1.log"
  ${If} $0 == 0
    MessageBox MB_ICONSTOP "$(CheckFailed)" /SD IDOK
    SetErrorLevel 1603
  ${Else}
    MessageBox MB_ICONSTOP "$(InstallFailed)" /SD IDOK
    SetErrorLevel $0
  ${EndIf}
  Abort
done:
SectionEnd
