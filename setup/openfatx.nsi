; Programme d'installation du driver FATX (Windows 10 et 11, x64).
; makensis -DIN=dossier_des_fichiers -DOUT=openfatx-setup.exe openfatx.nsi
; /S : installation silencieuse. Code 0 si le driver est installe, meme sans VolFormat.
Unicode true
Target amd64-unicode
!include "LogicLib.nsh"
!include "x64.nsh"
!include "WinVer.nsh"
!include "MUI2.nsh"
!include "StrFunc.nsh"
!ifdef TEST_SIGNING
${StrStr}
!endif
!define NAME "OpenFATX"
!define VERSION "0.1"
!define UNINST "Software\Microsoft\Windows\CurrentVersion\Uninstall\${NAME}"
!define VF "Software\VolFormat\FileSystems"
Name "${NAME} ${VERSION}"
OutFile "${OUT}"
RequestExecutionLevel admin
InstallDir "$PROGRAMFILES64\${NAME}"
ShowInstDetails show
ShowUninstDetails show
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "French"

Function .onInit
    SetRegView 64
    SetShellVarContext all
    ${IfNot} ${AtLeastWin10}
    ${OrIfNot} ${IsNativeAMD64}
        MessageBox MB_ICONSTOP "Ce driver demande Windows 10 ou 11, en version x64." /SD IDOK
        SetErrorLevel 4
        Quit
    ${EndIf}
!ifdef TEST_SIGNING
    ; sans le mode test, Windows refuse un driver signe avec un certificat de test
    ReadRegStr $0 HKLM "SYSTEM\CurrentControlSet\Control" "SystemStartOptions"
    ${StrStr} $1 $0 "TESTSIGNING"
    ${If} $1 == ""
        MessageBox MB_ICONSTOP "Le mode test de Windows n'est pas active : le driver ne pourrait pas etre charge. Rien n'a ete installe." /SD IDOK
        SetErrorLevel 5
        Quit
    ${EndIf}
!endif
FunctionEnd
Function un.onInit
    SetRegView 64
    SetShellVarContext all
FunctionEnd

; File ne peut pas remplacer un driver charge : le nouveau est alors mis en place au redemarrage
!macro Remplacer SRC DST
    ClearErrors
    SetOverwrite try
    File "/oname=${DST}" "${SRC}"
    ${If} ${Errors}
        ClearErrors
        File "/oname=${DST}.nouveau" "${SRC}"
        ${If} ${Errors}
            Goto echec
        ${EndIf}
        Rename /REBOOTOK "${DST}.nouveau" "${DST}"
        SetRebootFlag true
    ${EndIf}
    SetOverwrite on
!macroend

; cree le service s'il n'existe pas ; sinon il est deja le notre
!macro Service NOM TYPE PLUS
    nsExec::ExecToStack 'sc.exe query ${NOM}'
    Pop $0
    Pop $1
    ${If} $0 == 0
        WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\${NOM}" "Start" 1
        Push 0
    ${Else}
        nsExec::ExecToLog 'sc.exe create ${NOM} type= ${TYPE} start= system error= normal binPath= "\SystemRoot\System32\drivers\${NOM}.sys" ${PLUS}'
    ${EndIf}
    Pop $0
    ${If} $0 != 0
        DetailPrint "Service ${NOM} : echec, code $0"
        Goto echec
    ${EndIf}
!macroend

Section
    SetOutPath "$INSTDIR"
    !insertmacro Remplacer "${IN}\openfatx.sys" "$SYSDIR\drivers\openfatx.sys"
    !insertmacro Remplacer "${IN}\fatxvol.sys" "$SYSDIR\drivers\fatxvol.sys"
    !insertmacro Remplacer "${IN}\ufatx.dll" "$SYSDIR\ufatx.dll"
    ClearErrors
    File "${IN}\fatxctl.exe"
    File "${IN}\volformat.exe"
    File /oname=LICENSE-MS-PL.txt "..\driver\fsd\LICENSE-MS-PL.txt"
    File "..\driver\fmt\LICENSE-VolFormat-sdk.txt"
    WriteUninstaller "$INSTDIR\Uninstall.exe"
    ${If} ${Errors}
        Goto echec
    ${EndIf}
    WriteRegStr HKLM "${UNINST}" "DisplayName" "${NAME} (driver FATX)"
    WriteRegStr HKLM "${UNINST}" "DisplayVersion" "${VERSION}"
    WriteRegStr HKLM "${UNINST}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKLM "${UNINST}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKLM "${UNINST}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegDWORD HKLM "${UNINST}" "NoModify" 1
    WriteRegDWORD HKLM "${UNINST}" "NoRepair" 1
    ; charges au demarrage de Windows, comme NTFS et FAT : les volumes sont la avant les services et la
    ; session. Le groupe place openfatx avant fatxvol. Absents du mode sans echec.
    !insertmacro Service openfatx filesys ""
    WriteRegStr HKLM "SYSTEM\CurrentControlSet\Services\openfatx" "Group" "File System"
    !insertmacro Service fatxvol kernel "depend= openfatx"

    ; optimisation automatique ; l'installation reussit meme si la tache est refusee
    File "${IN}\optimisation.xml"
    nsExec::ExecToLog 'schtasks.exe /Create /F /TN "OpenFATX\Optimisation" /XML "$INSTDIR\optimisation.xml"'
    Pop $0
    ${If} $0 != 0
        DetailPrint "Tache d'optimisation automatique : echec, code $0"
    ${EndIf}
    WriteRegExpandStr HKLM "SYSTEM\CurrentControlSet\Services\EventLog\Application\${NAME}" "EventMessageFile" "%SystemRoot%\System32\EventCreate.exe"
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\EventLog\Application\${NAME}" "TypesSupported" 7

    ; VolFormat : installe s'il est absent. S'il reste absent, pas d'entrees FATX.
    DetailPrint "Recherche de VolFormat..."
    nsExec::ExecToLog '"$INSTDIR\volformat.exe" "$INSTDIR"'
    Pop $0
    ${If} $0 == 0
        ; ufatx.dll cree FATX (Xbox) et XTAF (Xbox 360)
        WriteRegStr HKLM "${VF}\FATX" "Library" "$WINDIR\System32\ufatx.dll"
        WriteRegStr HKLM "${VF}\FATX" "BlockSizes" "4096 8192 16384 32768 65536"
        WriteRegDWORD HKLM "${VF}\FATX" "LabelMax" 1
        WriteRegStr HKLM "${VF}\XTAF" "Library" "$WINDIR\System32\ufatx.dll"
        WriteRegStr HKLM "${VF}\XTAF" "BlockSizes" "4096 8192 16384 32768 65536"
        WriteRegDWORD HKLM "${VF}\XTAF" "LabelMax" 1
        DetailPrint "Entrees FATX et XTAF ajoutees dans VolFormat."
    ${Else}
        Call EnleverEntrees
        DetailPrint "VolFormat absent (code $0) : pas d'entree FATX. Relancer ce programme pour essayer de nouveau."
    ${EndIf}

    ${If} ${RebootFlag}
        DetailPrint "Le nouveau driver sera charge au prochain demarrage."
    ${Else}
        nsExec::ExecToLog 'sc.exe start fatxvol'
        Pop $0
        ${If} $0 != 0
        ${AndIf} $0 != 1056         ; deja demarre
            DetailPrint "Chargement du driver : echec, code $0"
            SetErrorLevel 6
        ${EndIf}
    ${EndIf}
    Goto fin
echec:
    SetErrorLevel 3
    Abort "Installation incomplete."
fin:
SectionEnd

!macro Enlever un
Function ${un}EnleverEntrees
    DeleteRegKey HKLM "${VF}\FATX"
    DeleteRegKey HKLM "${VF}\XTAF"
    DeleteRegKey /ifempty HKLM "${VF}"
    DeleteRegKey /ifempty HKLM "Software\VolFormat"
FunctionEnd
!macroend
!insertmacro Enlever ""
!insertmacro Enlever "un."

Section "Uninstall"
    Call un.EnleverEntrees
    nsExec::ExecToLog 'schtasks.exe /End /TN "OpenFATX\Optimisation"'
    Pop $0
    nsExec::ExecToLog 'schtasks.exe /Delete /F /TN "OpenFATX\Optimisation"'
    Pop $0
    DeleteRegKey HKLM "SYSTEM\CurrentControlSet\Services\EventLog\Application\${NAME}"
    DeleteRegKey HKLM "Software\OpenFATX"
    Delete "$INSTDIR\optimisation.xml"
    ; un systeme de fichiers ne peut pas etre decharge : les services disparaissent au redemarrage
    nsExec::ExecToLog 'sc.exe delete fatxvol'
    Pop $0
    nsExec::ExecToLog 'sc.exe delete openfatx'
    Pop $0
    Delete /REBOOTOK "$SYSDIR\drivers\fatxvol.sys"
    Delete /REBOOTOK "$SYSDIR\drivers\openfatx.sys"
    Delete /REBOOTOK "$SYSDIR\ufatx.dll"
    Delete "$INSTDIR\fatxctl.exe"
    Delete "$INSTDIR\volformat.exe"
    Delete "$INSTDIR\LICENSE-MS-PL.txt"
    Delete "$INSTDIR\LICENSE-VolFormat-sdk.txt"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir /r "$WINDIR\Logs\OpenFATX"      ; journal des drivers
    RMDir "$INSTDIR"
    DeleteRegKey HKLM "${UNINST}"
    ; VolFormat reste : d'autres drivers peuvent l'utiliser
SectionEnd
