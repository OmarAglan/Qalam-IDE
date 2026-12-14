; مثبت قلم المستقل لويندوز.
; يضم واجهة قلم وQt وBaa-LSP الداخلي فقط. لا يضم أدوات سطر الأوامر ولا يعدل PATH.

#define MyAppId "{{1A6F6714-2C14-4DBD-BACB-B26CBABE36EE}"
#define MyAppName "قلم"
#ifndef MyAppVersion
  #define MyAppVersion "3.7.0"
#endif
#ifndef QalamPayloadDir
  #define QalamPayloadDir "dist\installer-payload"
#endif
#define MyAppPublisher "Omar Aglan"
#define MyAppURL "https://github.com/OmarAglan/Qalam-IDE"
#define MyAppExeName "Qalam.exe"

[Setup]
AppId={#MyAppId}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}
DefaultDirName={autopf}\Qalam
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
AllowNoIcons=yes
OutputDir=dist\installer
OutputBaseFilename=qalam-setup-{#MyAppVersion}-x64
#ifdef InstallerSignTool
SignTool={#InstallerSignTool}
SignedUninstaller=yes
#endif
SetupIconFile=qalam\resources\QalamLogo.ico
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern dynamic windows11 hidebevels
WizardSizePercent=110,110
DisableWelcomePage=no
WizardImageFile=installer\wizard-sidebar.png
WizardImageFileDynamicDark=installer\wizard-sidebar.png
WizardSmallImageFile=installer\wizard-mark.png
WizardSmallImageFileDynamicDark=installer\wizard-mark.png
WizardImageStretch=yes
; One core by default so a local build leaves the PC usable; CI sets
; ECO_INSTALLER_THREADS to compress blocks in parallel.
#define EcoInstallerThreads GetEnv("ECO_INSTALLER_THREADS")
#if EcoInstallerThreads == ""
LZMANumBlockThreads=1
CompressionThreads=1
#else
LZMAUseSeparateProcess=yes
LZMANumBlockThreads={#EcoInstallerThreads}
LZMABlockSize=32768
CompressionThreads=2
#endif
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog commandline
SetupLogging=yes
UsePreviousAppDir=yes
UsePreviousLanguage=yes
UsePreviousTasks=yes
CloseApplications=yes
RestartApplications=no
ChangesAssociations=yes
UninstallDisplayIcon={app}\{#MyAppExeName}
UninstallDisplayName={#MyAppName} {#MyAppVersion}

[LangOptions]
DialogFontName=Segoe UI
DialogFontSize=10
WelcomeFontName=Segoe UI

[Messages]
arabic.WelcomeLabel1=مساحتك للكتابة والإبداع
arabic.WelcomeLabel2=قلم 3.7 مع خادم لغة باء: تحرير عربي، إكمال سياقي، لوحة مشروع تكوين ومساحات عمل مرنة.%n%nثبّت عدة تطوير باء للحصول على أدوات البناء أيضاً.
english.WelcomeLabel1=Your space to create
english.WelcomeLabel2=Qalam 3.7 with the Baa language server: Arabic editing, contextual completion, a Takween project panel and flexible workspaces.%n%nInstall the Baa Developer Kit for the build tools too.

[Languages]
Name: "arabic"; MessagesFile: "compiler:Languages\Arabic.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "إنشاء اختصار على سطح المكتب"; GroupDescription: "اختصارات إضافية:"; Flags: unchecked

[Files]
Source: "{#QalamPayloadDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "README.md"; DestDir: "{app}\docs"; Flags: ignoreversion
Source: "documents\USER_GUIDE.md"; DestDir: "{app}\docs"; Flags: ignoreversion
Source: "documents\deployment.md"; DestDir: "{app}\docs"; Flags: ignoreversion

[InstallDelete]
Type: files; Name: "{app}\Qalam.exe"
Type: files; Name: "{app}\Qt6*.dll"
Type: files; Name: "{app}\lib*.dll"
Type: files; Name: "{app}\D3Dcompiler_47.dll"
Type: files; Name: "{app}\opengl32sw.dll"
Type: filesandordirs; Name: "{app}\platforms"
Type: filesandordirs; Name: "{app}\generic"
Type: filesandordirs; Name: "{app}\iconengines"
Type: filesandordirs; Name: "{app}\imageformats"
Type: filesandordirs; Name: "{app}\networkinformation"
Type: filesandordirs; Name: "{app}\styles"
Type: filesandordirs; Name: "{app}\tls"
Type: filesandordirs; Name: "{app}\translations"
Type: filesandordirs; Name: "{app}\baa-lsp"
Type: filesandordirs; Name: "{app}\docs"

[Registry]
Root: HKA; Subkey: "Software\Classes\.باء\OpenWithProgids"; ValueType: string; ValueName: "Qalam.BaaSource"; ValueData: ""; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.رأسباء\OpenWithProgids"; ValueType: string; ValueName: "Qalam.BaaHeader"; ValueData: ""; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.baa\OpenWithProgids"; ValueType: string; ValueName: "Qalam.BaaSource"; ValueData: ""; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.baahd\OpenWithProgids"; ValueType: string; ValueName: "Qalam.BaaHeader"; ValueData: ""; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.نظم\OpenWithProgids"; ValueType: string; ValueName: "Qalam.NazmSource"; ValueData: ""; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\Qalam.BaaSource"; ValueType: string; ValueData: "ملف مصدر باء"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Qalam.BaaSource\DefaultIcon"; ValueType: string; ValueData: "{app}\{#MyAppExeName},0"
Root: HKA; Subkey: "Software\Classes\Qalam.BaaSource\shell\open\command"; ValueType: string; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKA; Subkey: "Software\Classes\Qalam.BaaHeader"; ValueType: string; ValueData: "ملف رأس باء"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Qalam.BaaHeader\DefaultIcon"; ValueType: string; ValueData: "{app}\{#MyAppExeName},0"
Root: HKA; Subkey: "Software\Classes\Qalam.BaaHeader\shell\open\command"; ValueType: string; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKA; Subkey: "Software\Classes\Qalam.NazmSource"; ValueType: string; ValueData: "ملف مصدر نظم"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Qalam.NazmSource\DefaultIcon"; ValueType: string; ValueData: "{app}\{#MyAppExeName},0"
Root: HKA; Subkey: "Software\Classes\Qalam.NazmSource\shell\open\command"; ValueType: string; ValueData: """{app}\{#MyAppExeName}"" ""%1"""

[Icons]
Name: "{autoprograms}\قلم\قلم"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"
Name: "{autoprograms}\قلم\دليل المستخدم"; Filename: "{app}\docs\USER_GUIDE.md"
Name: "{autoprograms}\قلم\إزالة قلم"; Filename: "{uninstallexe}"
Name: "{autodesktop}\قلم"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "تشغيل قلم"; Flags: nowait postinstall skipifsilent unchecked

[Code]
#include "installer\windows_wizard.iss"
#include "installer\windows_scope_migration.iss"

const
  QALAM_INSTALLER_KEY = 'Software\BaaEcosystem\Qalam';

function PrepareToInstall(var NeedsRestart: Boolean): string;
begin
  Result := EcoMigrateOppositeInstall('{#MyAppName}',
    'Software\Microsoft\Windows\CurrentVersion\Uninstall\{1A6F6714-2C14-4DBD-BACB-B26CBABE36EE}_is1');
end;

procedure QalamRegistryRoot(var Root: Integer);
begin
  if IsAdminInstallMode then
    Root := HKLM
  else
    Root := HKCU;
end;

function RunQalamHealthProbe: Boolean;
var
  ExitCode: Integer;
begin
  Result :=
    FileExists(ExpandConstant('{app}\{#MyAppExeName}')) and
    FileExists(ExpandConstant('{app}\Qt6Core.dll')) and
    FileExists(ExpandConstant('{app}\Qt6Gui.dll')) and
    FileExists(ExpandConstant('{app}\Qt6Widgets.dll')) and
    FileExists(ExpandConstant('{app}\platforms\qwindows.dll')) and
    FileExists(ExpandConstant('{app}\baa-lsp\baa-lsp.exe')) and
    Exec(ExpandConstant('{app}\baa-lsp\baa-lsp.exe'), '--version',
      ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ExitCode) and
    (ExitCode = 0);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Root: Integer;
begin
  if CurStep = ssPostInstall then
  begin
    if not RunQalamHealthProbe then
      EcoInstallFailed('فشل فحص قلم أو خادم Baa-LSP الداخلي بعد التثبيت.');
    QalamRegistryRoot(Root);
    RegWriteStringValue(Root, QALAM_INSTALLER_KEY, 'InstallLocation',
      ExpandConstant('{app}'));
    RegWriteStringValue(Root, QALAM_INSTALLER_KEY, 'Version', '{#MyAppVersion}');
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Root: Integer;
begin
  if CurUninstallStep = usPostUninstall then
  begin
    QalamRegistryRoot(Root);
    // The key also holds the user's settings; remove only the ownership marker.
    RegDeleteValue(Root, QALAM_INSTALLER_KEY, 'InstallLocation');
    RegDeleteValue(Root, QALAM_INSTALLER_KEY, 'Version');
    RegDeleteKeyIfEmpty(Root, QALAM_INSTALLER_KEY);
  end;
end;
