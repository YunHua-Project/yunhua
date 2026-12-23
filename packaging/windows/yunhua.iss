; 云画 (Yunhua) Windows 安装包脚本 (Inno Setup 6)
; 推荐由 scripts/package_windows.ps1 自动调用，也可手工传入参数编译：
;   ISCC.exe /DAppVersion=0.1.0 /DStageDir=..\..\out\package\stage\yunhua-0.1.0-win64 /DOutputDir=..\..\out\package packaging\windows\yunhua.iss

#ifndef AppName
  #define AppName "云画"
#endif
#ifndef AppEnglishName
  #define AppEnglishName "Yunhua"
#endif
#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifndef AppPublisher
  #define AppPublisher "Yunhua Studio"
#endif
#ifndef AppExeName
  #define AppExeName "yunhua.exe"
#endif
#ifndef StageDir
  #define StageDir "..\..\out\package\stage\yunhua-0.1.0-win64"
#endif
#ifndef OutputDir
  #define OutputDir "..\..\out\package"
#endif

[Setup]
AppId={{8E7B4F2C-9A61-4C5E-A3D8-1B24C6F9E051}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
AllowNoIcons=yes
ChangesAssociations=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog
OutputDir={#OutputDir}
OutputBaseFilename={#AppEnglishName}-Setup-{#AppVersion}-x64
Compression=lzma2/ultra64
SolidCompression=yes
LZMAUseSeparateProcess=yes
WizardStyle=modern
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\{#AppExeName}
UninstallDisplayName={#AppName} {#AppVersion}
#ifdef AppIconPath
SetupIconFile={#AppIconPath}
#endif

[Languages]
#ifdef ChineseIslPath
Name: "chinesesimplified"; MessagesFile: "{#ChineseIslPath}"
#endif
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
english.CreateDesktopIcon=Create a desktop shortcut
english.AssocProjects=Associate .yhproj and .yhbook project files with Yunhua
english.InstallingVcRedist=Installing Microsoft Visual C++ Runtime...
english.LaunchApp=Launch Yunhua
#ifdef ChineseIslPath
chinesesimplified.CreateDesktopIcon=创建桌面快捷方式
chinesesimplified.AssocProjects=关联 .yhproj（书画修复）与 .yhbook（古籍修复）工程文件
chinesesimplified.InstallingVcRedist=正在安装 Microsoft Visual C++ 运行库...
chinesesimplified.LaunchApp=立即启动 云画
#endif

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "assocfiles"; Description: "{cm:AssocProjects}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
#ifdef VcRedistPath
Source: "{#VcRedistPath}"; DestDir: "{tmp}"; Flags: deleteafterinstall
#endif

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExeName}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExeName}"; Tasks: desktopicon

[Registry]
; 关联书画修复工程 (.yhproj)
Root: HKA; Subkey: "Software\Classes\.yhproj"; ValueType: string; ValueName: ""; ValueData: "Yunhua.PaintingProject"; Flags: uninsdeletevalue; Tasks: assocfiles
Root: HKA; Subkey: "Software\Classes\Yunhua.PaintingProject"; ValueType: string; ValueName: ""; ValueData: "云画书画修复工程"; Flags: uninsdeletekey; Tasks: assocfiles
Root: HKA; Subkey: "Software\Classes\Yunhua.PaintingProject\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExeName}"",0"; Tasks: assocfiles
Root: HKA; Subkey: "Software\Classes\Yunhua.PaintingProject\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExeName}"" --project ""%1"""; Tasks: assocfiles

; 关联古籍修复工程 (.yhbook)
Root: HKA; Subkey: "Software\Classes\.yhbook"; ValueType: string; ValueName: ""; ValueData: "Yunhua.BookProject"; Flags: uninsdeletevalue; Tasks: assocfiles
Root: HKA; Subkey: "Software\Classes\Yunhua.BookProject"; ValueType: string; ValueName: ""; ValueData: "云画古籍修复工程"; Flags: uninsdeletekey; Tasks: assocfiles
Root: HKA; Subkey: "Software\Classes\Yunhua.BookProject\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExeName}"",0"; Tasks: assocfiles
Root: HKA; Subkey: "Software\Classes\Yunhua.BookProject\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExeName}"" --project ""%1"""; Tasks: assocfiles

[Run]
#ifdef VcRedistPath
Filename: "{tmp}\vc_redist.x64.exe"; Parameters: "/install /quiet /norestart"; StatusMsg: "{cm:InstallingVcRedist}"; Check: NeedsVcRedist2022; Flags: waituntilterminated
#endif
Filename: "{app}\{#AppExeName}"; Description: "{cm:LaunchApp}"; Flags: nowait postinstall skipifsilent

[Code]
function NeedsVcRedist2022(): Boolean;
var
  Installed: Cardinal;
  Bld: Cardinal;
begin
  Result := True;
  if RegQueryDWordValue(HKLM, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Installed', Installed) then
  begin
    if (Installed = 1) and RegQueryDWordValue(HKLM, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Bld', Bld) then
    begin
      if Bld >= 34000 then
        Result := False;
    end;
  end;
end;
