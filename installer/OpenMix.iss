; Inno Setup script for OpenMix. Built by CI for version tags:
;   iscc /DAppVersion=1.0.0 /DSourceDir=..\dist installer\OpenMix.iss

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\dist"
#endif

[Setup]
AppId={{6B0F4C1E-8C2B-4F5B-9B65-4E0D8E7A51C3}
AppName=OpenMix
AppVersion={#AppVersion}
AppVerName=OpenMix {#AppVersion}
AppPublisher=OpenMix
AppPublisherURL=https://github.com/itzcaesar/OpenMix
DefaultDirName={autopf}\OpenMix
DefaultGroupName=OpenMix
DisableProgramGroupPage=yes
LicenseFile={#SourceDir}\LICENSE
OutputDir=..\installer-out
OutputBaseFilename=OpenMix-{#AppVersion}-setup
Compression=lzma2
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequiredOverridesAllowed=dialog
; Startup task intentionally writes to HKCU\...\Run to match AppSettings.cpp so users can toggle it without admin.
UsedUserAreasWarning=no
WizardStyle=modern
SetupIconFile=..\resources\icon.ico
UninstallDisplayIcon={app}\OpenMix.exe
CloseApplications=yes

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; Flags: unchecked
Name: "startup"; Description: "Start OpenMix when Windows starts (in the tray)"; Flags: unchecked
Name: "registerasio"; Description: "Register OpenMix ASIO virtual driver for DAWs (Reaper, Ableton, FL Studio)"; Check: IsAdminInstallMode
Name: "registerasio_user"; Description: "Register OpenMix ASIO virtual driver for DAWs (prompts for Administrator)"; Check: not IsAdminInstallMode; Flags: unchecked

[Files]
Source: "{#SourceDir}\OpenMix.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\df.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\OpenMixASIO.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\README.md"; DestDir: "{app}"; Flags: ignoreversion isreadme
Source: "{#SourceDir}\DeepFilterNet\LICENSE-MIT"; DestDir: "{app}\licenses\DeepFilterNet"; Flags: ignoreversion
Source: "{#SourceDir}\DeepFilterNet\LICENSE-APACHE"; DestDir: "{app}\licenses\DeepFilterNet"; Flags: ignoreversion
Source: "{#SourceDir}\fonts\Inter-OFL.txt"; DestDir: "{app}\licenses\fonts"; Flags: ignoreversion
Source: "{#SourceDir}\fonts\JetBrainsMono-OFL.txt"; DestDir: "{app}\licenses\fonts"; Flags: ignoreversion

[Icons]
Name: "{group}\OpenMix"; Filename: "{app}\OpenMix.exe"
Name: "{group}\Uninstall OpenMix"; Filename: "{uninstallexe}"
Name: "{autodesktop}\OpenMix"; Filename: "{app}\OpenMix.exe"; Tasks: desktopicon

[Registry]
; Same value the app's own "Start when Windows starts" setting writes.
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "OpenMix"; \
  ValueData: """{app}\OpenMix.exe"" --minimized"; Tasks: startup; Flags: uninsdeletevalue

[Run]
Filename: "{sys}\regsvr32.exe"; Parameters: "/s ""{app}\OpenMixASIO.dll"""; Tasks: registerasio; Check: IsAdminInstallMode; Flags: runhidden waituntilterminated
Filename: "{sys}\regsvr32.exe"; Parameters: "/s ""{app}\OpenMixASIO.dll"""; Verb: "runas"; Tasks: registerasio_user; Check: not IsAdminInstallMode; Flags: shellexec waituntilterminated skipifsilent
; Phone remote: allow inbound connections on Private and Domain networks (keep Public Wi-Fi blocked by default).
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""OpenMix Remote"""; Check: IsAdminInstallMode; Flags: runhidden waituntilterminated
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""OpenMix Remote"" dir=in action=allow program=""{app}\OpenMix.exe"" enable=yes profile=private,domain"; Check: IsAdminInstallMode; Flags: runhidden waituntilterminated
; Per-user installs can't add the rule silently: offer it (UAC prompt). The app's QR popup offers it too.
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""OpenMix Remote"" dir=in action=allow program=""{app}\OpenMix.exe"" enable=yes profile=private,domain"; Verb: "runas"; Description: "Let phones on Private networks reach the Phone remote (Windows Firewall, asks for admin)"; Check: not IsAdminInstallMode; Flags: shellexec runhidden waituntilterminated postinstall skipifsilent unchecked
Filename: "{app}\OpenMix.exe"; Description: "Open OpenMix now"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "{sys}\regsvr32.exe"; Parameters: "/u /s ""{app}\OpenMixASIO.dll"""; Check: IsAdminInstallMode and OwnsAsioRegistration; RunOnceId: "UnregOpenMixASIO"; Flags: runhidden waituntilterminated
Filename: "{sys}\regsvr32.exe"; Parameters: "/u /s ""{app}\OpenMixASIO.dll"""; Verb: "runas"; Check: (not IsAdminInstallMode) and (not UninstallSilent) and OwnsAsioRegistration; RunOnceId: "UnregOpenMixASIOUser"; Flags: shellexec waituntilterminated
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""OpenMix Remote"""; Check: IsAdminInstallMode; RunOnceId: "DelOpenMixFirewall"; Flags: runhidden waituntilterminated

; App rerouting is undone by OpenMix itself (when a strip's source changes and when OpenMix
; quits), so it never clears per-app settings the user made in Windows.

[UninstallDelete]
Type: dirifempty; Name: "{app}"

[Code]
function OwnsAsioRegistration: Boolean;
var
  DllPath: String;
begin
  Result := RegQueryStringValue(HKCR64, 'CLSID\{7F5D4A10-3E2A-4D88-9C41-0B8F62E10A15}\InprocServer32', '', DllPath)
            and (CompareText(DllPath, ExpandConstant('{app}\OpenMixASIO.dll')) = 0);
end;
