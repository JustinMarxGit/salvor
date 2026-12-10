; SPDX-License-Identifier: GPL-3.0-or-later
;
; Salvor's Windows installer, built with Inno Setup 6.3 or newer from the portable folder
; (salvor.exe, the launcher; app-<version>\; LICENSE.txt):
;
;   ISCC /DSalvorVersion=0.2.0 /DPayload=<portable folder> /O<output folder> salvor.iss
;
; It installs for every user, under Program Files. Each version goes into its own
; app-<version>\ folder beside the ones already there and the launcher starts the newest,
; so Salvor's updater can run this installer while the old version keeps running, and go
; back to that version if the new one doesn't start (docs/updates.md). The updater runs
; it with /SILENT /SUPPRESSMSGBOXES /NORESTART /NOCANCEL /NOCLOSEAPPLICATIONS.

#if Ver < EncodeVer(6, 3, 0)
  #error Salvor's installer needs Inno Setup 6.3 or newer
#endif
#ifndef SalvorVersion
  #error Give the version: ISCC /DSalvorVersion=x.y.z
#endif
#ifndef Payload
  #error Give the portable folder to package: ISCC /DPayload=...
#endif
; Windows' version fields take numbers only: 0.2.0-test.1 is 0.2.0 there.
#define NumericVersion Copy(SalvorVersion, 1, Pos("-", SalvorVersion + "-") - 1)

[Setup]
; Never change AppId: Windows knows the installed Salvor by it.
AppId={{40C3F299-B0FC-4686-8EBC-CAC93C397F49}
AppName=Salvor
AppVersion={#SalvorVersion}
AppVerName=Salvor {#SalvorVersion}
AppPublisher=Salvor
AppPublisherURL=https://github.com/JustinMarxGit/salvor
AppSupportURL=https://github.com/JustinMarxGit/salvor/issues
AppUpdatesURL=https://github.com/JustinMarxGit/salvor/releases
AppCopyright=GPL-3.0-or-later
VersionInfoVersion={#NumericVersion}
VersionInfoProductTextVersion={#SalvorVersion}
DefaultDirName={autopf}\Salvor
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Qt 6.8 needs Windows 10 1809 or newer.
MinVersion=10.0.17763
OutputBaseFilename=Salvor-{#SalvorVersion}-windows-x64-setup
SetupIconFile=..\..\app\resources\icons\salvor.ico
UninstallDisplayIcon={app}\salvor.exe
UninstallDisplayName=Salvor
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
; Salvor may be in the middle of a recovery. An update installs into a new folder, so
; nothing in use needs replacing; if something does, Setup asks first.
CloseApplications=yes
RestartApplications=no

[Tasks]
Name: desktopicon; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#Payload}\salvor.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Payload}\LICENSE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Payload}\app-{#SalvorVersion}\*"; DestDir: "{app}\app-{#SalvorVersion}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
; The same AppUserModelID as Salvor's windows, so the taskbar groups them with the
; shortcut (app/src/WindowsShell.cpp).
Name: "{autoprograms}\Salvor"; Filename: "{app}\salvor.exe"; AppUserModelID: "Salvor.Salvor"; Comment: "Recover lost partitions and files"
Name: "{autodesktop}\Salvor"; Filename: "{app}\salvor.exe"; AppUserModelID: "Salvor.Salvor"; Comment: "Recover lost partitions and files"; Tasks: desktopicon

[Run]
Filename: "{app}\salvor.exe"; Description: "{cm:LaunchProgram,Salvor}"; Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallDelete]
; Version folders an update added and the uninstaller hasn't listed.
Type: filesandordirs; Name: "{app}\app-*"

[Code]
{ Version order, as semantic versioning gives it (app/src/updater/Version.cpp does
  the same in Salvor, and app/launcher/launcher.c in the launcher). }

function BeforeChar(const S: String; C: Char): String;
var
  P: Integer;
begin
  P := Pos(C, S);
  if P = 0 then
    Result := S
  else
    Result := Copy(S, 1, P - 1);
end;

function AfterChar(const S: String; C: Char): String;
var
  P: Integer;
begin
  P := Pos(C, S);
  if P = 0 then
    Result := ''
  else
    Result := Copy(S, P + 1, Length(S) - P);
end;

{ Digits only, without leading zeros. }
function IsNumber(const S: String): Boolean;
var
  I: Integer;
begin
  Result := Length(S) > 0;
  for I := 1 to Length(S) do
    if (S[I] < '0') or (S[I] > '9') then
      Result := False;
  if Result and (Length(S) > 1) then
    if S[1] = '0' then
      Result := False;
end;

function IsVersion(const S: String): Boolean;
var
  Core: String;
  I: Integer;
begin
  Core := BeforeChar(BeforeChar(S, '+'), '-');
  Result := True;
  for I := 1 to 3 do
  begin
    if not IsNumber(BeforeChar(Core, '.')) then
      Result := False;
    if (I < 3) and (Pos('.', Core) = 0) then
      Result := False;
    Core := AfterChar(Core, '.');
  end;
  if Core <> '' then
    Result := False;
end;

{ One identifier: numbers by value and before words, words by their characters. }
function CompareIdentifiers(const A, B: String): Integer;
begin
  if IsNumber(A) and IsNumber(B) and (Length(A) <> Length(B)) then
  begin
    if Length(A) < Length(B) then
      Result := -1
    else
      Result := 1;
    Exit;
  end;
  if IsNumber(A) and not IsNumber(B) then
  begin
    Result := -1;
    Exit;
  end;
  if IsNumber(B) and not IsNumber(A) then
  begin
    Result := 1;
    Exit;
  end;
  Result := CompareStr(A, B);
  if Result < 0 then
    Result := -1
  else if Result > 0 then
    Result := 1;
end;

function CompareVersions(A, B: String): Integer;
var
  CoreA, CoreB, PreA, PreB: String;
  I: Integer;
begin
  A := BeforeChar(A, '+');
  B := BeforeChar(B, '+');
  CoreA := BeforeChar(A, '-');
  CoreB := BeforeChar(B, '-');
  PreA := AfterChar(A, '-');
  PreB := AfterChar(B, '-');
  for I := 1 to 3 do
  begin
    Result := CompareIdentifiers(BeforeChar(CoreA, '.'), BeforeChar(CoreB, '.'));
    if Result <> 0 then
      Exit;
    CoreA := AfterChar(CoreA, '.');
    CoreB := AfterChar(CoreB, '.');
  end;
  { A release comes after its own test builds. }
  if (PreA = '') or (PreB = '') then
  begin
    if PreA = PreB then
      Result := 0
    else if PreA = '' then
      Result := 1
    else
      Result := -1;
    Exit;
  end;
  while (PreA <> '') and (PreB <> '') do
  begin
    Result := CompareIdentifiers(BeforeChar(PreA, '.'), BeforeChar(PreB, '.'));
    if Result <> 0 then
      Exit;
    PreA := AfterChar(PreA, '.');
    PreB := AfterChar(PreB, '.');
  end;
  if PreA <> '' then
    Result := 1
  else if PreB <> '' then
    Result := -1
  else
    Result := 0;
end;

{ Keeps this version and the newest one before it, which the updater goes back to if
  this one doesn't start; removes the other version folders. A version that is still
  running keeps its folder: its salvor.exe can't be deleted while it runs. }
procedure RemoveOldVersions;
var
  Found: TFindRec;
  Names: TArrayOfString;
  Keep, Name, Folder: String;
  I, Count: Integer;
begin
  Count := 0;
  Keep := '';
  if FindFirst(ExpandConstant('{app}\app-*'), Found) then
  begin
    try
      repeat
        Name := Copy(Found.Name, 5, Length(Found.Name) - 4);
        if ((Found.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0)
          and (CompareText(Copy(Found.Name, 1, 4), 'app-') = 0) and IsVersion(Name) then
        begin
          SetArrayLength(Names, Count + 1);
          Names[Count] := Name;
          Count := Count + 1;
          if (CompareVersions(Name, '{#SalvorVersion}') < 0)
            and ((Keep = '') or (CompareVersions(Name, Keep) > 0)) then
            Keep := Name;
        end;
      until not FindNext(Found);
    finally
      FindClose(Found);
    end;
  end;
  for I := 0 to Count - 1 do
  begin
    if (Names[I] <> '{#SalvorVersion}') and (Names[I] <> Keep) then
    begin
      Folder := ExpandConstant('{app}\app-') + Names[I];
      if DeleteFile(Folder + '\salvor.exe') or not FileExists(Folder + '\salvor.exe') then
      begin
        Log('Removing the old version folder ' + Folder);
        DelTree(Folder, True, True, True);
      end
      else
        Log('Keeping ' + Folder + ': that version is running');
    end;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
    RemoveOldVersions;
end;
