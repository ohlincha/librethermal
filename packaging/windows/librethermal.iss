; Inno Setup script for LibreThermal (CI: iscc /DAppVersion=x.y.z packaging\windows\librethermal.iss)
; Installs the deployed folder dist\LibreThermal (LibreThermal, librethermal-cli, Qt) per user by default.
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#define MinWin "10.0.17763"
#define OutName "LibreThermal-" + AppVersion + "-Windows-x64-Setup"

[Setup]
AppId={{52D07337-0C3F-450B-A500-A267F67F67C7}
AppName=LibreThermal
AppVersion={#AppVersion}
AppPublisher=C. André Ohlin, Umeå University
AppPublisherURL=https://github.com/ohlincha/librethermal
DefaultDirName={autopf}\LibreThermal
DefaultGroupName=LibreThermal
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion={#MinWin}
OutputDir=..\..\dist
OutputBaseFilename={#OutName}
SetupIconFile=..\..\resources\icon.ico
UninstallDisplayIcon={app}\LibreThermal.exe
LicenseFile=..\..\LICENSE
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "..\..\dist\LibreThermal\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\LibreThermal"; Filename: "{app}\LibreThermal.exe"
Name: "{autodesktop}\LibreThermal"; Filename: "{app}\LibreThermal.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\LibreThermal.exe"; Description: "Start LibreThermal"; Flags: nowait postinstall skipifsilent
