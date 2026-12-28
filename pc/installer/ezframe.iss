; SPDX-License-Identifier: Unlicense
; Установщик драйверов SteamVR для ПК. Собирает build.sh
#define Version "0.1"

[Setup]
AppId={{6C1E6C4B-4B0B-4E7B-9C0E-5C6F0A1E7F42}
AppName=EZFrame PC
AppVersion={#Version}
AppPublisher=EZFrame
AppPublisherURL=https://github.com/Cka3ka1337/EZFrame
DefaultDirName={code:Folder}
DisableProgramGroupPage=yes
DisableDirPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\out
OutputBaseFilename=EZFrame-PC-{#Version}
WizardStyle=modern
Compression=lzma2
SolidCompression=yes

[Languages]
Name: "ru"; MessagesFile: "compiler:Languages\Russian.isl"
Name: "en"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
ru.Hands=Руки, контроллеры и трекеры (picohands)
en.Hands=Hands, controllers and trackers (picohands)
ru.Mask=Маска линз: видеокарта не рисует невидимые углы (picomask)
en.Mask=Lens mask: the GPU skips corners you never see (picomask)
ru.NoSteamVR=SteamVR не найдена. Установите её, запустите один раз и повторите.
en.NoSteamVR=SteamVR was not found. Install it, start it once and try again.
ru.Running=Закройте SteamVR и нажмите «Повтор».
en.Running=Close SteamVR and press Retry.
ru.Failed=SteamVR не приняла драйверы. Код
en.Failed=SteamVR did not take the drivers. Code

[Types]
Name: "full"; Description: "EZFrame"
Name: "custom"; Description: "EZFrame"; Flags: iscustom

[Components]
Name: "hands"; Description: "{cm:Hands}"; Types: full custom
Name: "mask"; Description: "{cm:Mask}"; Types: full custom

[Files]
Source: "drivers.ps1"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\picohands\driver.vrdrivermanifest"; DestDir: "{app}\picohands"; Components: hands; Flags: ignoreversion
Source: "..\picohands\bin\win64\driver_picohands.dll"; DestDir: "{app}\picohands\bin\win64"; Components: hands; Flags: ignoreversion
Source: "..\picohands\resources\settings\default.vrsettings"; DestDir: "{app}\picohands\resources\settings"; Components: hands; Flags: onlyifdoesntexist
Source: "..\mask\picomask\driver.vrdrivermanifest"; DestDir: "{app}\picomask"; Components: mask; Flags: ignoreversion
Source: "..\mask\picomask\bin\win64\driver_picomask.dll"; DestDir: "{app}\picomask\bin\win64"; Components: mask; Flags: ignoreversion
Source: "..\mask\picomask\resources\settings\default.vrsettings"; DestDir: "{app}\picomask\resources\settings"; Components: mask; Flags: onlyifdoesntexist

[UninstallDelete]
Type: filesandordirs; Name: "{app}\picohands\resources"
Type: filesandordirs; Name: "{app}\picomask\resources"

[Code]
{ Папка без русских и других особых букв: SteamVR с ними работает ненадёжно. }
function Folder(Param: String): String;
var
  I: Integer;
begin
  Result := ExpandConstant('{localappdata}\EZFrame');
  for I := 1 to Length(Result) do
    if Ord(Result[I]) > 126 then begin
      Result := ExpandConstant('{commonappdata}\EZFrame');
      exit;
    end;
end;

function Drivers(Script, Args: String): Integer;
begin
  if not Exec(ExpandConstant('{sysnative}\WindowsPowerShell\v1.0\powershell.exe'),
    '-NoProfile -ExecutionPolicy Bypass -File "' + Script + '" -Folder "' + ExpandConstant('{app}') + '" ' + Args,
    '', SW_HIDE, ewWaitUntilTerminated, Result) then
    Result := 1;
end;

function Running: Boolean;
var
  Code: Integer;
begin
  Exec(ExpandConstant('{cmd}'), '/c tasklist | findstr /i "vrserver.exe vrmonitor.exe"', '', SW_HIDE, ewWaitUntilTerminated, Code);
  Result := Code = 0;
end;

function Closed: Boolean;
begin
  Result := True;
  while Result and Running do
    Result := SuppressibleMsgBox(CustomMessage('Running'), mbError, MB_RETRYCANCEL, IDCANCEL) = IDRETRY;
end;

function InitializeSetup: Boolean;
begin
  Result := Closed;
end;

function InitializeUninstall: Boolean;
begin
  Result := Closed;
  if Result then
    Drivers(ExpandConstant('{app}\drivers.ps1'), '-Off');
end;

{ Что выбрано, подключается; что сняли при повторном запуске, отключается. }
procedure Apply(Name: String; Wanted: Boolean);
var
  Code: Integer;
begin
  if Wanted then
    Code := Drivers(ExpandConstant('{app}\drivers.ps1'), '-Names ' + Name)
  else if DirExists(ExpandConstant('{app}\') + Name) then
    Code := Drivers(ExpandConstant('{app}\drivers.ps1'), '-Off -Names ' + Name)
  else
    Code := 0;
  if Code = 2 then
    SuppressibleMsgBox(CustomMessage('NoSteamVR'), mbError, MB_OK, IDOK)
  else if Code <> 0 then
    SuppressibleMsgBox(CustomMessage('Failed') + ' ' + IntToStr(Code), mbError, MB_OK, IDOK);
end;

procedure CurStepChanged(Step: TSetupStep);
begin
  if Step = ssPostInstall then begin
    Apply('picohands', WizardIsComponentSelected('hands'));
    Apply('picomask', WizardIsComponentSelected('mask'));
  end;
end;
