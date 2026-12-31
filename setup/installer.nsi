; Programme d'installation du driver FATX (Windows 10 et 11, x64).
; makensis -DIN=dossier_des_fichiers -DOUT=fatx-for-windows-setup.exe installer.nsi
; /S : installation silencieuse. Code 0 si le driver est installe, meme sans VolFormat.
; /NOVOLFORMAT : case VolFormat decochee ; avec /S, VolFormat n'est pas installe.
Unicode true
Target amd64-unicode
!include "LogicLib.nsh"
!include "x64.nsh"
!include "WinVer.nsh"
!include "nsDialogs.nsh"
!include "FileFunc.nsh"
!include "WordFunc.nsh"
!include "StrFunc.nsh"
${StrStr}
!define NAME "FATX for Windows"
!define VERSION "0.1"
!define UNINST "Software\Microsoft\Windows\CurrentVersion\Uninstall\${NAME}"
!define PENDING "Software\FATX for Windows (uninstalled)"
!define VF "Software\VolFormat\FileSystems"
!define CHK "Software\VolFormat\Checkers"
!define VF_MINI "1.1"            ; la version que volformat.c installe
Name "${NAME}"
Caption "${NAME} ${VERSION}"
OutFile "${OUT}"
!if /FileExists "fatx.ico"      ; F vert, commun avec VolFormat
    Icon "fatx.ico"
    UninstallIcon "fatx.ico"
!endif
RequestExecutionLevel admin
VIProductVersion "${VERSION}.0.0"
VIAddVersionKey "ProductName" "${NAME}"
VIAddVersionKey "FileDescription" "${NAME} setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
InstallDir "$PROGRAMFILES64\${NAME}"
; meme fenetre que les autres drivers du projet : le choix, puis l'installation
Page custom PageChoix QuitterChoix
Page instfiles
UninstPage uninstConfirm
UninstPage instfiles
; langue de Windows : la premiere sert quand aucune ne correspond
LoadLanguageFile "${NSISDIR}\Contrib\Language files\English.nlf"
LoadLanguageFile "${NSISDIR}\Contrib\Language files\French.nlf"
LangString Choose ${LANG_ENGLISH} "Choose what you want to install."
LangString Choose ${LANG_FRENCH} "Choisissez ce que vous voulez installer."
LangString BoxDriver ${LANG_ENGLISH} "Driver"
LangString BoxDriver ${LANG_FRENCH} "Pilote"
LangString DocDriver ${LANG_ENGLISH} "Driver documentation (GitHub)"
LangString DocDriver ${LANG_FRENCH} "Documentation du pilote (GitHub)"
LangString UrlDriver ${LANG_ENGLISH} "https://github.com/Alfly-Alyx/fatx-windows/blob/main/README.md"
LangString UrlDriver ${LANG_FRENCH} "https://github.com/Alfly-Alyx/fatx-windows/blob/main/README.fr.md"
LangString BoxVolFormat ${LANG_ENGLISH} "VolFormat (formatting utility)"
LangString BoxVolFormat ${LANG_FRENCH} "VolFormat (utilitaire de formatage)"
LangString AboutVolFormat ${LANG_ENGLISH} "VolFormat is a formatting utility. Right-click a drive in the Explorer (in Windows 11, then “Show more options”) and select “Format (more file systems)...”. Formats: FATX, XTAF, NTFS, exFAT, FAT32 (also above 32 GB) and, depending on the size of the volume or the edition of Windows, FAT, UDF and ReFS.$\nIt also lets chkdsk of Windows check and repair the volumes of other compatible drivers. It is downloaded from GitHub."
LangString AboutVolFormat ${LANG_FRENCH} "VolFormat est un utilitaire de formatage. Clic droit sur un lecteur dans l’Explorateur (sous Windows 11, « Afficher plus d’options »), puis « Formater (autres systèmes de fichiers)... ». Formats : FATX, XTAF, NTFS, exFAT, FAT32 (même au-delà de 32 Go) et, selon la taille du volume ou l’édition de Windows, FAT, UDF et ReFS.$\nIl permet aussi au chkdsk de Windows de vérifier et réparer les volumes d’autres pilotes compatibles. Il est téléchargé depuis GitHub."
LangString DocVolFormat ${LANG_ENGLISH} "VolFormat documentation (GitHub)"
LangString DocVolFormat ${LANG_FRENCH} "Documentation de VolFormat (GitHub)"
LangString UrlVolFormat ${LANG_ENGLISH} "https://github.com/Alfly-Alyx/VolFormat/blob/main/README.md"
LangString UrlVolFormat ${LANG_FRENCH} "https://github.com/Alfly-Alyx/VolFormat/blob/main/README.fr.md"
LangString VolFormatFailed ${LANG_ENGLISH} "The driver is installed, but VolFormat could not be installed or updated. Check the Internet connection, then run this program again to install it."
LangString VolFormatFailed ${LANG_FRENCH} "Le pilote est installé, mais VolFormat n’a pas pu être installé ou mis à jour. Vérifiez la connexion Internet, puis relancez ce programme pour l’installer."
LangString VolFormatOff ${LANG_ENGLISH} "VolFormat is not selected."
LangString VolFormatOff ${LANG_FRENCH} "VolFormat n'est pas sélectionné."
LangString NeedWin10 ${LANG_ENGLISH} "This driver needs Windows 10 or 11, x64 edition."
LangString NeedWin10 ${LANG_FRENCH} "Ce driver demande Windows 10 ou 11, en version x64."
LangString NeedRestart ${LANG_ENGLISH} "The driver was uninstalled but Windows was not restarted since. Restart Windows, then run this program again. Nothing was installed."
LangString NeedRestart ${LANG_FRENCH} "Le driver a été désinstallé mais Windows n'a pas redémarré depuis. Redémarrer Windows, puis relancer ce programme. Rien n'a été installé."
LangString OldRemoved ${LANG_ENGLISH} "The previous version, OpenFATX, was removed."
LangString OldRemoved ${LANG_FRENCH} "La version précédente, OpenFATX, a été retirée."
LangString NeedTestMode ${LANG_ENGLISH} "Windows test mode is off: the driver could not be loaded. Nothing was installed."
LangString NeedTestMode ${LANG_FRENCH} "Le mode test de Windows n'est pas activé : le driver ne pourrait pas être chargé. Rien n'a été installé."
LangString ServiceFailed ${LANG_ENGLISH} "Service failed, code $0:"
LangString ServiceFailed ${LANG_FRENCH} "Service en échec, code $0 :"
LangString TaskFailed ${LANG_ENGLISH} "Automatic optimization task: failed, code $0"
LangString TaskFailed ${LANG_FRENCH} "Tâche d'optimisation automatique : échec, code $0"
LangString AlertFailed ${LANG_ENGLISH} "Damaged disk alert task: failed, code $0"
LangString AlertFailed ${LANG_FRENCH} "Tâche d'alerte pour un disque abîmé : échec, code $0"
LangString LookVolFormat ${LANG_ENGLISH} "Looking for VolFormat..."
LangString LookVolFormat ${LANG_FRENCH} "Recherche de VolFormat..."
LangString EntriesAdded ${LANG_ENGLISH} "FATX and XTAF entries added to VolFormat."
LangString EntriesAdded ${LANG_FRENCH} "Entrées FATX et XTAF ajoutées dans VolFormat."
LangString NoVolFormat ${LANG_ENGLISH} "VolFormat is missing: no FATX entry."
LangString NoVolFormat ${LANG_FRENCH} "VolFormat absent : pas d'entrée FATX."
LangString NextBoot ${LANG_ENGLISH} "The new driver will be loaded at the next restart."
LangString NextBoot ${LANG_FRENCH} "Le nouveau driver sera chargé au prochain démarrage."
LangString LoadFailed ${LANG_ENGLISH} "Loading the driver: failed, code $0"
LangString LoadFailed ${LANG_FRENCH} "Chargement du driver : échec, code $0"
LangString Incomplete ${LANG_ENGLISH} "The installation is incomplete."
LangString Incomplete ${LANG_FRENCH} "Installation incomplète."

Var AvecVolFormat       ; 1 : l'installer s'il manque ou s'il est trop ancien
Var VolFormatManque     ; 1 : demande, mais pas installe ou pas mis a jour
Var CaseVolFormat
Var Souligne
Var Icone

!macro Lien Y TEXTE FONCTION
    ${NSD_CreateLink} 12u ${Y} 250u 10u "${TEXTE}"
    Pop $0
    SendMessage $0 ${WM_SETFONT} $Souligne 1
    SetCtlColors $0 0x0066CC transparent
    ${NSD_OnClick} $0 ${FONCTION}
!macroend

; absente avec /S
Function PageChoix
    nsDialogs::Create 1018
    Pop $0
    ${If} $0 == error
        Abort
    ${EndIf}
    CreateFont $Souligne "$(^Font)" "$(^FontSize)" 400 /UNDERLINE
    ${NSD_CreateIcon} 0 0 20u 20u ""
    Pop $0
    ${NSD_SetIconFromInstaller} $0 $Icone
    ${NSD_CreateLabel} 25u 4u 240u 16u "$(Choose)"
    Pop $0
    ; le driver est toujours installe
    ${NSD_CreateCheckbox} 0 22u 100% 11u "$(BoxDriver)"
    Pop $0
    ${NSD_Check} $0
    EnableWindow $0 0
    !insertmacro Lien 33u "$(DocDriver)" OuvrirDocDriver
    ${NSD_CreateCheckbox} 0 45u 100% 11u "$(BoxVolFormat)"
    Pop $CaseVolFormat
    ${NSD_SetState} $CaseVolFormat $AvecVolFormat
    ${NSD_CreateLabel} 12u 56u 254u 65u "$(AboutVolFormat)"
    Pop $0
    !insertmacro Lien 121u "$(DocVolFormat)" OuvrirDocVolFormat
    GetDlgItem $0 $HWNDPARENT 1
    SendMessage $0 ${WM_SETTEXT} 0 "STR:$(^InstallBtn)"
    nsDialogs::Show
    ${NSD_FreeIcon} $Icone
FunctionEnd
Function QuitterChoix
    ${NSD_GetState} $CaseVolFormat $AvecVolFormat
FunctionEnd
Function OuvrirDocDriver
    Pop $0
    ExecShell open "$(UrlDriver)"
FunctionEnd
Function OuvrirDocVolFormat
    Pop $0
    ExecShell open "$(UrlVolFormat)"
FunctionEnd

Function .onInit
    SetRegView 64
!ifdef LANGUE       ; essais seulement : voir la fenetre dans une langue que Windows n'a pas
    StrCpy $LANGUAGE ${LANGUE}
!endif
    StrCpy $AvecVolFormat 1
    ${GetParameters} $0
    ClearErrors
    ${GetOptions} $0 "/NOVOLFORMAT" $1
    ${IfNot} ${Errors}
        StrCpy $AvecVolFormat 0
    ${EndIf}
    ClearErrors
    SetShellVarContext all
    ${IfNot} ${AtLeastWin10}
    ${OrIfNot} ${IsNativeAMD64}
        MessageBox MB_ICONSTOP "$(NeedWin10)" /SD IDOK
        SetErrorLevel 4
        Quit
    ${EndIf}
!ifdef TEST_SIGNING
    ; sans le mode test, Windows refuse un driver signe avec un certificat de test
    ReadRegStr $0 HKLM "SYSTEM\CurrentControlSet\Control" "SystemStartOptions"
    ${StrStr} $1 $0 "TESTSIGNING"
    ${If} $1 == ""
        MessageBox MB_ICONSTOP "$(NeedTestMode)" /SD IDOK
        SetErrorLevel 5
        Quit
    ${EndIf}
!endif
    ; apres une desinstallation, Windows supprime au redemarrage les services et les fichiers encore utilises :
    ; il supprimerait aussi ceux installes entre-temps. La cle volatile disparait seule au redemarrage.
    ReadRegDWORD $0 HKLM "SYSTEM\CurrentControlSet\Services\fatxvol" "DeleteFlag"
    ReadRegDWORD $1 HKLM "SYSTEM\CurrentControlSet\Services\fatxfsd" "DeleteFlag"
    ReadRegDWORD $2 HKLM "${PENDING}" "Restart"
    ${If} $0 == 1
    ${OrIf} $1 == 1
    ${OrIf} $2 == 1
        MessageBox MB_ICONSTOP "$(NeedRestart)" /SD IDOK
        SetErrorLevel 7
        Quit
    ${EndIf}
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
        DetailPrint "$(ServiceFailed) ${NOM}"
        Goto echec
    ${EndIf}
!macroend

; Les premieres versions s'appelaient OpenFATX (openfatx.sys). S'il est charge, l'ancien driver reste en service
; jusqu'au redemarrage : les volumes ne sont pas coupes, et les deux drivers ne tournent jamais ensemble.
Function EnleverAncien
    nsExec::ExecToStack 'sc.exe query openfatx'
    Pop $0
    Pop $1
    ${If} $0 != 0
        Return
    ${EndIf}
    ${StrStr} $2 $1 "RUNNING"
    ${If} $2 != ""
        SetRebootFlag true
    ${EndIf}
    nsExec::ExecToLog 'schtasks.exe /End /TN "OpenFATX\Optimisation"'
    Pop $0
    nsExec::ExecToLog 'schtasks.exe /Delete /F /TN "OpenFATX\Optimisation"'
    Pop $0
    nsExec::ExecToLog 'schtasks.exe /Delete /F /TN "OpenFATX"'      ; le dossier, vide
    Pop $0
    nsExec::ExecToLog 'sc.exe config fatxvol depend= /'
    Pop $0
    Delete /REBOOTOK "$SYSDIR\drivers\openfatx.sys"
    DeleteRegKey HKLM "SYSTEM\CurrentControlSet\Services\EventLog\Application\OpenFATX"
    DeleteRegKey HKLM "Software\OpenFATX"
    DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\OpenFATX"
    Delete "$PROGRAMFILES64\OpenFATX\fatxctl.exe"
    Delete "$PROGRAMFILES64\OpenFATX\volformat.exe"
    Delete "$PROGRAMFILES64\OpenFATX\optimisation.xml"
    Delete "$PROGRAMFILES64\OpenFATX\LICENSE-MS-PL.txt"
    Delete "$PROGRAMFILES64\OpenFATX\LICENSE-VolFormat-sdk.txt"
    Delete "$PROGRAMFILES64\OpenFATX\Uninstall.exe"
    RMDir "$PROGRAMFILES64\OpenFATX"
    RMDir /r /REBOOTOK "$WINDIR\Logs\OpenFATX"
    DetailPrint "$(OldRemoved)"
FunctionEnd

; apres la creation du nouveau service : supprimer l'ancien efface ses reglages
Function EnleverAncienService
    ; les reglages suivent
    StrCpy $3 0
    ${Do}
        EnumRegValue $4 HKLM "SYSTEM\CurrentControlSet\Services\openfatx\Parameters" $3
        ${If} $4 == ""
            ${ExitDo}
        ${EndIf}
        ClearErrors
        ReadRegDWORD $5 HKLM "SYSTEM\CurrentControlSet\Services\openfatx\Parameters" $4
        ${IfNot} ${Errors}
            WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\fatxfsd\Parameters" $4 $5
        ${EndIf}
        IntOp $3 $3 + 1
    ${Loop}
    nsExec::ExecToLog 'sc.exe delete openfatx'
    Pop $0
FunctionEnd

Section
    Call EnleverAncien
    SetOutPath "$INSTDIR"
    !insertmacro Remplacer "${IN}\fatxfsd.sys" "$SYSDIR\drivers\fatxfsd.sys"
    !insertmacro Remplacer "${IN}\fatxvol.sys" "$SYSDIR\drivers\fatxvol.sys"
    !insertmacro Remplacer "${IN}\ufatx.dll" "$SYSDIR\ufatx.dll"
    ClearErrors
    File "${IN}\fatxctl.exe"
    File "${IN}\volformat.exe"
    File /oname=LICENSE.txt "..\LICENSE"
    File /oname=LICENSE-MS-PL.txt "..\driver\fsd\LICENSE-MS-PL.txt"
    File "..\driver\fmt\LICENSE-VolFormat-sdk.txt"
    WriteUninstaller "$INSTDIR\Uninstall.exe"
    ${If} ${Errors}
        Goto echec
    ${EndIf}
    WriteRegStr HKLM "${UNINST}" "DisplayName" "${NAME}"
    WriteRegStr HKLM "${UNINST}" "DisplayVersion" "${VERSION}"
    WriteRegStr HKLM "${UNINST}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKLM "${UNINST}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKLM "${UNINST}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegDWORD HKLM "${UNINST}" "NoModify" 1
    WriteRegDWORD HKLM "${UNINST}" "NoRepair" 1
    ; charges au demarrage de Windows, comme NTFS et FAT : les volumes sont la avant les services et la
    ; session. Le groupe place fatxfsd avant fatxvol. Absents du mode sans echec.
    !insertmacro Service fatxfsd filesys 'DisplayName= "${NAME}"'
    WriteRegStr HKLM "SYSTEM\CurrentControlSet\Services\fatxfsd" "Group" "File System"
    !insertmacro Service fatxvol kernel 'depend= fatxfsd DisplayName= "${NAME} (volumes)"'
    nsExec::ExecToLog 'sc.exe config fatxvol depend= fatxfsd'      ; il dependait peut-etre d'openfatx
    Pop $0
    Call EnleverAncienService
    ; texte de l'evenement 55 du journal Systeme, ecrit pour un volume abime
    WriteRegExpandStr HKLM "SYSTEM\CurrentControlSet\Services\EventLog\System\fatxfsd" "EventMessageFile" "%SystemRoot%\System32\IoLogMsg.dll"
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\EventLog\System\fatxfsd" "TypesSupported" 7

    ; optimisation automatique ; l'installation reussit meme si la tache est refusee
    File "${IN}\optimisation.xml"
    nsExec::ExecToLog 'schtasks.exe /Create /F /TN "FATX for Windows\Optimize" /XML "$INSTDIR\optimisation.xml"'
    Pop $0
    ${If} $0 != 0
        DetailPrint "$(TaskFailed)"
    ${EndIf}
    ; a l'ouverture de session, Windows propose de reparer un disque abime deja branche
    File "${IN}\alerte.xml"
    nsExec::ExecToLog 'schtasks.exe /Create /F /TN "FATX for Windows\Alert" /XML "$INSTDIR\alerte.xml"'
    Pop $0
    ${If} $0 != 0
        DetailPrint "$(AlertFailed)"
    ${EndIf}
    WriteRegExpandStr HKLM "SYSTEM\CurrentControlSet\Services\EventLog\Application\${NAME}" "EventMessageFile" "%SystemRoot%\System32\EventCreate.exe"
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\EventLog\Application\${NAME}" "TypesSupported" 7

    ; VolFormat, si sa case est cochee : installe s'il est absent ou trop ancien
    StrCpy $VolFormatManque 0
    ${If} $AvecVolFormat == 1
        DetailPrint "$(LookVolFormat)"
        nsExec::ExecToLog '"$INSTDIR\volformat.exe" "$INSTDIR"'
        Pop $0
    ${Else}
        DetailPrint "$(VolFormatOff)"
    ${EndIf}
    ReadRegStr $0 HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\VolFormat" "DisplayVersion"
    ${VersionCompare} "$0" "${VF_MINI}" $1
    ${If} $AvecVolFormat == 1
        ${If} $0 == ""
        ${OrIf} $1 == 2
            StrCpy $VolFormatManque 1
        ${EndIf}
    ${EndIf}
    ; present, meme installe par un autre driver : nos entrees. Absent : aucune.
    ${If} $0 != ""
        ; ufatx.dll cree FATX (Xbox) et XTAF (Xbox 360)
        WriteRegStr HKLM "${VF}\FATX" "Library" "$WINDIR\System32\ufatx.dll"
        WriteRegStr HKLM "${VF}\FATX" "BlockSizes" "4096 8192 16384 32768 65536"
        WriteRegDWORD HKLM "${VF}\FATX" "LabelMax" 1
        WriteRegStr HKLM "${VF}\FATX" "Description" "For the hard disk of the first Xbox. Windows reads it only with this driver. Files up to 4 GB, names up to 42 characters."
        WriteRegStr HKLM "${VF}\FATX" "Description-fr" "Pour le disque dur de la première Xbox. Windows ne le lit qu'avec ce driver. Fichiers jusqu'à 4 Go, noms jusqu'à 42 caractères."
        WriteRegStr HKLM "${VF}\XTAF" "Description" "For disks and USB keys of the Xbox 360. Windows reads it only with this driver. Files up to 4 GB, names up to 42 characters."
        WriteRegStr HKLM "${VF}\XTAF" "Description-fr" "Pour les disques et clés USB de la Xbox 360. Windows ne le lit qu'avec ce driver. Fichiers jusqu'à 4 Go, noms jusqu'à 42 caractères."
        WriteRegStr HKLM "${VF}\XTAF" "Library" "$WINDIR\System32\ufatx.dll"
        WriteRegStr HKLM "${VF}\XTAF" "BlockSizes" "4096 8192 16384 32768 65536"
        WriteRegDWORD HKLM "${VF}\XTAF" "LabelMax" 1
        ; chkdsk de Windows : l'uraw.dll de VolFormat appelle ChkdskEx. uraw.dll n'est jamais installe ni retire ici.
        WriteRegStr HKLM "${CHK}\FATX" "Library" "$WINDIR\System32\ufatx.dll"
        WriteRegStr HKLM "${CHK}\FATX" "Signatures" "0:46415458 0:58544146"
        ; le futur defrag.com de VolFormat lance fatxctl (volopt.h)
        WriteRegStr HKLM "${CHK}\FATX" "OptimizeProgram" "$INSTDIR\fatxctl.exe"
        WriteRegStr HKLM "${CHK}\FATX" "OptimizeArguments" "optimize %1"
        WriteRegStr HKLM "${CHK}\FATX" "OptimizeAnalyze" "analyze %1"
        WriteRegStr HKLM "${CHK}\FATX" "OptimizeDefrag" "defrag %1"
        WriteRegStr HKLM "${CHK}\FATX" "OptimizeTrim" "trim %1"
        DetailPrint "$(EntriesAdded)"
    ${Else}
        Call EnleverEntrees
        DetailPrint "$(NoVolFormat)"
    ${EndIf}

    ${If} ${RebootFlag}
        DetailPrint "$(NextBoot)"
        MessageBox MB_ICONINFORMATION "$(NextBoot)" /SD IDOK        ; la liste des details est fermee
    ${Else}
        nsExec::ExecToLog 'sc.exe start fatxvol'
        Pop $0
        ${If} $0 != 0
        ${AndIf} $0 != 1056         ; deja demarre
            DetailPrint "$(LoadFailed)"
            MessageBox MB_ICONEXCLAMATION "$(LoadFailed)" /SD IDOK
            SetErrorLevel 6
        ${EndIf}
    ${EndIf}
    ${If} $VolFormatManque == 1
        DetailPrint "$(VolFormatFailed)"
        MessageBox MB_ICONEXCLAMATION "$(VolFormatFailed)" /SD IDOK
    ${EndIf}
    Goto fin
echec:
    SetErrorLevel 3
    Abort "$(Incomplete)"
fin:
SectionEnd

!macro Enlever un
Function ${un}EnleverEntrees
    DeleteRegKey HKLM "${VF}\FATX"
    DeleteRegKey HKLM "${VF}\XTAF"
    DeleteRegKey HKLM "${CHK}\FATX"
    DeleteRegKey /ifempty HKLM "${CHK}"
    DeleteRegKey /ifempty HKLM "${VF}"
    DeleteRegKey /ifempty HKLM "Software\VolFormat"
FunctionEnd
!macroend
!insertmacro Enlever ""
!insertmacro Enlever "un."

Section "Uninstall"
    Call un.EnleverEntrees
    nsExec::ExecToLog 'schtasks.exe /End /TN "FATX for Windows\Optimize"'
    Pop $0
    nsExec::ExecToLog 'schtasks.exe /Delete /F /TN "FATX for Windows\Optimize"'
    Pop $0
    nsExec::ExecToLog 'schtasks.exe /End /TN "FATX for Windows\Alert"'
    Pop $0
    nsExec::ExecToLog 'schtasks.exe /Delete /F /TN "FATX for Windows\Alert"'
    Pop $0
    DeleteRegKey HKLM "SYSTEM\CurrentControlSet\Services\EventLog\Application\${NAME}"
    DeleteRegKey HKLM "SYSTEM\CurrentControlSet\Services\EventLog\System\fatxfsd"
    DeleteRegKey HKLM "Software\FATX for Windows"
    Delete "$INSTDIR\optimisation.xml"
    Delete "$INSTDIR\alerte.xml"
    ; un systeme de fichiers ne peut pas etre decharge : les services disparaissent au redemarrage
    nsExec::ExecToLog 'sc.exe delete fatxvol'
    Pop $0
    nsExec::ExecToLog 'sc.exe delete fatxfsd'
    Pop $0
    Delete /REBOOTOK "$SYSDIR\drivers\fatxvol.sys"
    Delete /REBOOTOK "$SYSDIR\drivers\fatxfsd.sys"
    Delete /REBOOTOK "$SYSDIR\ufatx.dll"
    Delete "$INSTDIR\fatxctl.exe"
    Delete "$INSTDIR\volformat.exe"
    Delete "$INSTDIR\LICENSE.txt"
    Delete "$INSTDIR\LICENSE-MS-PL.txt"
    Delete "$INSTDIR\LICENSE-VolFormat-sdk.txt"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir /r "$WINDIR\Logs\FATX"      ; journal des drivers
    RMDir "$INSTDIR"
    DeleteRegKey HKLM "${UNINST}"
    ${If} ${RebootFlag}
        ; cle volatile (option 1), lue par .onInit : des suppressions attendent le redemarrage
        System::Call 'advapi32::RegCreateKeyExW(p 0x80000002, w "${PENDING}", i 0, p 0, i 1, i 0x20106, p 0, *p .r0, p 0) i .r1'
        ${If} $1 == 0
            System::Call 'advapi32::RegCloseKey(p r0)'
            WriteRegDWORD HKLM "${PENDING}" "Restart" 1
        ${EndIf}
    ${EndIf}
    ; VolFormat reste : d'autres drivers peuvent l'utiliser
SectionEnd
