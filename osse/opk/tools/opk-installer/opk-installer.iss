; OPK plugin suite installer (Inno Setup 6/7).
;
; build-installer.ps1 supplies Version, the generated [Files] include and,
; when present, the OPK license file. Run it instead of calling ISCC directly.

#ifndef Version
  #define Version "0.1.0"
#endif

[Setup]
AppId={{7D3B8C4E-9F2A-4C61-9E8B-2F4A1D6C0B57}
AppName=OPK Plugin Suite
AppPublisher=OPK
AppVersion={#Version}
DefaultDirName={autopf}\OPK Plugin Suite
DefaultGroupName=OPK Plugin Suite
DisableDirPage=yes
DisableProgramGroupPage=yes
OutputDir={#OutputDir}
OutputBaseFilename=OPK-Plugin-Suite-{#Version}-win64
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayName=OPK Plugin Suite {#Version}
#ifdef LicenseFile
LicenseFile={#LicenseFile}
#endif

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

; [Files] and [UninstallDelete] entries are generated from the build tree.
#include "files.generated.iss"

[Run]
Description: "Open the VST3 folder"; Filename: "{commoncf64}\VST3"; Flags: postinstall shellexec nowait

[Code]
procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
  begin
    // Nothing to do; kept as the hook for a future preset/library install.
  end;
end;
