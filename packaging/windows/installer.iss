; Universal Local TTS: the Windows installer. Inno Setup 6.3 or later.
;
; Not compiled by hand: scripts\package-windows.ps1 stages the files, writes the list of models
; from the catalog and calls the compiler with these definitions:
;
;   AppVersion     the version of the programs, e.g. 0.1.0
;   StageDir       the folder that holds exactly what gets installed
;   OutputDir      where the installer is written
;   ModelsInclude  the generated file that lists the models of the catalog
;   TestFlavor     (optional) builds an installer with another identity, which can be installed
;                  and removed on a developer's machine without being taken for the real one
;   Sign           (optional) signs the installer and its uninstaller, with the sign tool that
;                  the script names "utts" on the compiler's command line
;
; What it does that Inno Setup does not do by itself:
;
;   - asks for the folder of the voice models, on any drive, and leaves it in install.json next
;     to the programs, where the service reads it;
;   - asks which models to download, starts the service once to see that it works on this
;     computer, and downloads the models with "utts pull", showing how far that is;
;   - stops the reader and the service of this copy of the program, and of no other, before it
;     replaces or removes them.
;
; It installs for the user who runs it, with no administrator prompt. /ALLUSERS installs for
; every user of the computer instead: only the programs then, and each user downloads models
; into a folder of their own from the reader.
;
; Parameters, besides Inno Setup's own (/SILENT, /VERYSILENT, /SUPPRESSMSGBOXES, /DIR=, /TASKS=,
; /ALLUSERS, /LOG=):
;
;   /MODELSDIR="D:\Speech\models"   the folder for the models. With /ALLUSERS, one folder that
;                                   every user of the computer shares and can write to
;   /MODELS=kokoro-82m,kitten-mini  the models to download; /MODELS=none for none
;
; and of the uninstaller: /DELETEMODELS and /DELETESETTINGS, which a silent removal needs to
; delete what an attended one asks about.

#ifndef AppVersion
  #error AppVersion is not defined. Run scripts\package-windows.ps1 instead of compiling this file.
#endif
#ifndef StageDir
  #error StageDir is not defined. Run scripts\package-windows.ps1 instead of compiling this file.
#endif
#ifndef OutputDir
  #error OutputDir is not defined. Run scripts\package-windows.ps1 instead of compiling this file.
#endif
#ifndef ModelsInclude
  #error ModelsInclude is not defined. Run scripts\package-windows.ps1 instead of compiling this file.
#endif

#ifdef TestFlavor
  #define AppId "{{3D0B1F6E-52C7-4E0B-9B1A-7C1B6E0D9A52}"
  #define AppName "Universal Local TTS (test)"
  #define ReaderName "Universal TTS Reader (test)"
  #define BaseName "UniversalLocalTTS-test"
#else
  #define AppId "{{C5A0F2D4-8B7E-4D53-A0C6-2F4E91B3D7A8}"
  #define AppName "Universal Local TTS"
  #define ReaderName "Universal TTS Reader"
  #define BaseName "UniversalLocalTTS"
#endif
#define Site "https://github.com/estebanstifli/universal-local-tts"

[Setup]
AppId={#AppId}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=The Universal Local TTS authors
AppPublisherURL={#Site}
AppSupportURL={#Site}/issues
AppUpdatesURL={#Site}/releases
VersionInfoVersion={#AppVersion}
VersionInfoDescription={#AppName} installer
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=commandline
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
DefaultDirName={autopf}\{#AppName}
UsePreviousAppDir=yes
DisableProgramGroupPage=yes
DisableWelcomePage=no
InfoBeforeFile={#StageDir}\licenses\README.txt
OutputDir={#OutputDir}
OutputBaseFilename={#BaseName}-{#AppVersion}-windows-x64-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
SetupIconFile=..\..\apps\desktop\assets\utts-reader.ico
UninstallDisplayName={#AppName}
UninstallDisplayIcon={app}\utts-reader.exe
; The programs of this copy are asked to end in [Code]; nothing else is closed for the user.
CloseApplications=no
RestartApplications=no
SetupLogging=yes
#ifdef Sign
SignTool=utts /d $q{#AppName}$q /du $q{#Site}$q $f
SignedUninstaller=yes
#endif

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a &desktop shortcut for the reader"; Flags: unchecked
; The entry is the one the reader's own "Start with Windows" setting writes, for this user.
Name: "autostart"; Description: "Start the reader when I sign in to &Windows, in the notification area"; Flags: unchecked; Check: not IsAdminInstallMode

[Dirs]
; Made here, so that a folder that cannot be made stops the installation before anything is
; downloaded. A folder for all users is one that every user's service writes models into.
Name: "{code:GetModelsDir}"; Flags: uninsneveruninstall; Check: MakesOwnFolder
Name: "{code:GetModelsDir}"; Permissions: users-modify; Flags: uninsneveruninstall; Check: MakesSharedFolder

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs uninsrestartdelete

[Icons]
Name: "{autoprograms}\{#ReaderName}"; Filename: "{app}\utts-reader.exe"; Comment: "Reads selected text, the clipboard and text files aloud"
Name: "{autodesktop}\{#ReaderName}"; Filename: "{app}\utts-reader.exe"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "UniversalTTSReader"; ValueData: """{app}\utts-reader.exe"" --minimized"; Tasks: autostart

[Run]
Filename: "{app}\utts-reader.exe"; Description: "Start the reader"; Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallDelete]
Type: files; Name: "{app}\install.json"

[Code]
const
  RunKey = 'Software\Microsoft\Windows\CurrentVersion\Run';
  RunValue = 'UniversalTTSReader';
  SapiServerKey = 'Software\Classes\CLSID\{80B17508-4032-403D-A8EC-6D02729A4E49}\InprocServer32';
  ExitOtherCopy = 3;  // what "utts --own" ends with when another copy's service is the one that runs

type
  TModel = record
    Id: String;
    Name: String;
    Summary: String;    // what the catalog says of it, and its license
    SizeText: String;   // "190 MB"
    Megabytes: Integer;
    Chosen: Boolean;
  end;

var
  Models: array of TModel;
  ModelsDirPage: TInputDirWizardPage;
  ModelsPage: TWizardPage;
  ModelsList: TNewCheckListBox;
  ModelsTotal: TNewStaticText;
  // The folder the user's settings name for the models, when a copy of the program was here
  // before; and whether they name one that could not be read.
  SettingsModelsDir: String;
  SettingsUnreadable: Boolean;
  SkipDownload: Boolean;
  // Removal.
  DeleteModels: Boolean;
  DeleteSettings: Boolean;
  RemovedModelsDir: String;
  KeptModelsDir: String;
  ModelsProblem: String;

function MultiByteToWideChar(CodePage, Flags: Cardinal; const Source: AnsiString; SourceLength: Integer;
  Dest: String; DestLength: Integer): Integer;
  external 'MultiByteToWideChar@kernel32.dll stdcall';

procedure AddModel(const Id, Name, Summary, SizeText: String; Megabytes: Integer; Chosen: Boolean);
var
  Count: Integer;
begin
  Count := GetArrayLength(Models);
  SetArrayLength(Models, Count + 1);
  Models[Count].Id := Id;
  Models[Count].Name := Name;
  Models[Count].Summary := Summary;
  Models[Count].SizeText := SizeText;
  Models[Count].Megabytes := Megabytes;
  Models[Count].Chosen := Chosen;
end;

// procedure AddCatalogModels: one AddModel for each model of the catalog, the default one chosen.
#include ModelsInclude

// ---- Text and paths ---------------------------------------------------------------------------

function IsFullPath(const Path: String): Boolean;
begin
  Result := ((Length(Path) >= 3) and (Path[2] = ':') and (Path[3] = '\')) or
            ((Length(Path) >= 5) and (Copy(Path, 1, 2) = '\\'));
end;

function Quoted(const Text: String): String;
begin
  Result := '"' + Text + '"';
end;

// For a program's command line, where a backslash before the closing quote would swallow it.
function QuotedArgument(const Text: String): String;
begin
  if (Text <> '') and (Text[Length(Text)] = '\') then Result := '"' + Text + '\"' else Result := '"' + Text + '"';
end;

// The programs write their files and their output in UTF-8.
function LoadUtf8File(const Path: String; var Text: String): Boolean;
var
  Bytes: AnsiString;
  Count: Integer;
begin
  Text := '';
  Result := LoadStringFromFile(Path, Bytes);
  if not Result or (Length(Bytes) = 0) then exit;
  Count := MultiByteToWideChar(65001, 0, Bytes, Length(Bytes), Text, 0);
  SetLength(Text, Count);
  MultiByteToWideChar(65001, 0, Bytes, Length(Bytes), Text, Count);
  // Without the mark that some programs put at the start of such a file.
  if (Length(Text) > 0) and (Ord(Text[1]) = $FEFF) then Delete(Text, 1, 1);
end;

// The value of a "name=value" line of a text.
function ValueOf(const Text, Name: String): String;
var
  Start, Stop: Integer;
  Rest: String;
begin
  Result := '';
  Start := Pos(#10 + Name + '=', #10 + Text);
  if Start = 0 then exit;
  Rest := Copy(Text, Start + Length(Name) + 1, Length(Text));
  Stop := Pos(#10, Rest);
  if Stop > 0 then Rest := Copy(Rest, 1, Stop - 1);
  Result := Trim(Rest);
end;

function FirstLine(const Text: String): String;
var
  Stop: Integer;
begin
  Result := Text;
  Stop := Pos(#10, Result);
  if Stop > 0 then Result := Copy(Result, 1, Stop - 1);
  Result := Trim(Result);
end;

// A count of bytes, written as its digits, in thousands: any model's size fits a 32-bit number so.
function Kilobytes(const Digits: String): Integer;
begin
  Result := StrToIntDef(Copy(Digits, 1, Length(Digits) - 3), 0);
end;

// ---- Where things are -------------------------------------------------------------------------

// Where the programs keep what belongs to a user: the rule the programs themselves follow.
function UserDataDir(): String;
begin
  Result := RemoveBackslashUnlessRoot(GetEnv('UTTS_DATA_DIR'));
  if not IsFullPath(Result) then Result := ExpandConstant('{localappdata}\UniversalTTS');
end;

// Where the service puts the models of a user when nothing tells it otherwise.
function DefaultModelsDir(): String;
begin
  Result := UserDataDir() + '\models';
end;

function IsUpgrade(): Boolean;
begin
  Result := WizardForm.PrevAppDir <> '';
end;

function ModelsDirParameter(): String;
begin
  Result := RemoveBackslashUnlessRoot(Trim(ExpandConstant('{param:MODELSDIR|}')));
end;

// The folder for the models. Empty when the program is installed for all users and no folder
// was named for them to share: each user's service then keeps the models in its own.
function GetModelsDir(Param: String): String;
begin
  Result := RemoveBackslashUnlessRoot(Trim(ModelsDirPage.Values[0]));
end;

function MakesOwnFolder(): Boolean;
begin
  Result := not IsUpgrade() and not IsAdminInstallMode;
end;

function MakesSharedFolder(): Boolean;
begin
  Result := not IsUpgrade() and IsAdminInstallMode and (GetModelsDir('') <> '');
end;

function ProgramFile(const Name: String): String;
begin
  Result := ExpandConstant('{app}\') + Name;
end;

// The first folder of the list that the user's settings keep under "model_dirs": where their
// models are now, when they moved them from the reader and the program was then removed with
// the settings kept. Read here because nothing of the program is installed yet to ask.
procedure ReadSettingsModelsDir();
var
  Text, Folder, Expected: String;
  P, I, Code: Integer;
  C: Char;
begin
  SettingsModelsDir := '';
  SettingsUnreadable := False;
  if not LoadUtf8File(UserDataDir() + '\config.json', Text) then exit;
  P := Pos('"model_dirs"', Text);
  if P = 0 then exit;
  SettingsUnreadable := True;
  P := P + Length('"model_dirs"');
  // A colon, the bracket that opens the list, and the quote that opens its first text.
  Expected := ':["';
  for I := 1 to 3 do begin
    while (P <= Length(Text)) and (Ord(Text[P]) <= 32) do P := P + 1;
    if (P > Length(Text)) or (Text[P] <> Expected[I]) then exit;
    P := P + 1;
  end;
  Folder := '';
  while P <= Length(Text) do begin
    C := Text[P];
    if C = '"' then begin
      StringChangeEx(Folder, '/', '\', True);
      Folder := RemoveBackslashUnlessRoot(Folder);
      if IsFullPath(Folder) then begin
        SettingsModelsDir := Folder;
        SettingsUnreadable := False;
      end;
      exit;
    end;
    if C = '\' then begin
      P := P + 1;
      if P > Length(Text) then exit;
      C := Text[P];
      if C = 'u' then begin
        Code := StrToIntDef('$' + Copy(Text, P + 1, 4), -1);
        if Code < 32 then exit;
        C := Chr(Code);
        P := P + 4;
      end else if (C <> '\') and (C <> '/') and (C <> '"') then
        exit;
    end;
    Folder := Folder + C;
    P := P + 1;
  end;
end;

// Removing the program without its models leaves, in this file, where they are: the next
// installation offers that folder, and finds them.
function ModelsNoteFile(): String;
begin
  Result := UserDataDir() + '\models-folder.txt';
end;

function NotedModelsDir(): String;
var
  Text: String;
begin
  Result := '';
  if not LoadUtf8File(ModelsNoteFile(), Text) then exit;
  Result := RemoveBackslashUnlessRoot(FirstLine(Text));
  if not IsFullPath(Result) then Result := '';
end;

// ---- Running the programs of this copy --------------------------------------------------------

// Runs "utts" hidden, waits for it and gives back what it printed. The result is its exit code,
// or -1 when it could not be run. The window goes on answering meanwhile.
function RunUtts(const Arguments: String; var Printed: String): Integer;
var
  Output: String;
begin
  Printed := '';
  Result := -1;
  if not FileExists(ProgramFile('utts.exe')) then exit;
  Output := ExpandConstant('{tmp}\utts-output.txt');
  DeleteFile(Output);
  if not Exec(ExpandConstant('{cmd}'), '/C "' + Quoted(ProgramFile('utts.exe')) + ' ' + Arguments + ' > ' + Quoted(Output) + ' 2>&1"',
              '', SW_HIDE, ewWaitUntilTerminated, Result) then
    Result := -1;
  LoadUtf8File(Output, Printed);
  Printed := Trim(Printed);
  DeleteFile(Output);
  Log(Format('utts %s: exit code %d', [Arguments, Result]));
  if Printed <> '' then Log(Printed);
end;

// What went wrong, in the words of the program that said so.
function ProblemOf(Code: Integer; const Printed: String): String;
var
  Start: Integer;
begin
  Result := Printed;
  Start := Pos('utts: ', Result);
  if Start > 0 then Result := FirstLine(Copy(Result, Start + 6, Length(Result)));
  if Result = '' then begin
    if Code = -1 then Result := 'utts.exe could not be run' else Result := Format('utts.exe ended with code %d', [Code]);
  end;
  if Length(Result) > 600 then Result := Copy(Result, 1, 600) + '...';
end;

// True once nothing has the file open any more.
function FileIsFree(const Path: String): Boolean;
var
  Stream: TFileStream;
begin
  Result := True;
  if not FileExists(Path) then exit;
  try
    Stream := TFileStream.Create(Path, fmOpenReadWrite or fmShareExclusive);
    Stream.Free;
  except
    Result := False;
  end;
end;

procedure WaitUntilFree(const Path: String; Milliseconds: Integer);
var
  Waited: Integer;
begin
  Waited := 0;
  while (Waited < Milliseconds) and not FileIsFree(Path) do begin
    Sleep(100);
    Waited := Waited + 100;
  end;
end;

// Before the files are replaced: the reader and the service that run from this folder are asked
// to end, as the user who started them. Others, from other folders, are left as they are.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
begin
  Result := '';
  if FileExists(ProgramFile('utts-reader.exe')) then
    ExecAsOriginalUser(ProgramFile('utts-reader.exe'), '--quit --own', '', SW_HIDE, ewWaitUntilTerminated, Code);
  if FileExists(ProgramFile('utts.exe')) then
    ExecAsOriginalUser(ProgramFile('utts.exe'), '--no-autostart stop --own', '', SW_HIDE, ewWaitUntilTerminated, Code);
  WaitUntilFree(ProgramFile('utts-reader.exe'), 10000);
  WaitUntilFree(ProgramFile('utts-service.exe'), 10000);
end;

// ---- The pages --------------------------------------------------------------------------------

function InitializeSetup(): Boolean;
var
  Folder: String;
begin
  Result := True;
  Folder := ModelsDirParameter();
  if (Folder <> '') and not IsFullPath(Folder) then begin
    SuppressibleMsgBox('/MODELSDIR needs a full path, with its drive: /MODELSDIR="D:\Speech\models", for example.', mbCriticalError, MB_OK, IDOK);
    Result := False;
  end;
end;

function ChosenModels(): String;
var
  I: Integer;
begin
  Result := '';
  if IsAdminInstallMode then exit;
  for I := 0 to GetArrayLength(Models) - 1 do
    if ModelsList.Checked[I] then Result := Result + ' ' + Models[I].Id;
  Result := Trim(Result);
end;

function ChosenMegabytes(): Integer;
var
  I: Integer;
begin
  Result := 0;
  for I := 0 to GetArrayLength(Models) - 1 do
    if ModelsList.Checked[I] then Result := Result + Models[I].Megabytes;
end;

procedure UpdateModelsTotal(Sender: TObject);
begin
  if ChosenModels() = '' then
    ModelsTotal.Caption := 'Nothing is downloaded now. The reader offers to download a model when it is first started.'
  else
    ModelsTotal.Caption := Format('To download: %d MB, into %s', [ChosenMegabytes(), GetModelsDir('')]);
end;

// /MODELS=a,b chooses the models; /MODELS=none chooses none. Without it, a first installation
// has the default model chosen, and an update none: what is installed stays as it is.
procedure ChooseModelsFromParameter();
var
  Wanted: String;
  I: Integer;
begin
  Wanted := Lowercase(Trim(ExpandConstant('{param:MODELS|*}')));
  for I := 0 to GetArrayLength(Models) - 1 do
    if Wanted = '*' then
      Models[I].Chosen := Models[I].Chosen and not IsUpgrade()
    else
      Models[I].Chosen := Pos(',' + Lowercase(Models[I].Id) + ',', ',' + Wanted + ',') > 0;
end;

procedure InitializeWizard();
var
  I: Integer;
  Note: TNewStaticText;
  Folder: String;
begin
  AddCatalogModels();
  ChooseModelsFromParameter();
  ReadSettingsModelsDir();

  ModelsDirPage := CreateInputDirPage(wpSelectDir, 'Folder for the voice models',
    'Where should the voice models be kept?',
    'The voice models are downloaded apart from the program, and take a few hundred megabytes each. They do not ' +
    'have to be on the drive the program is on: any folder of any drive will do.' + #13#10#13#10 +
    'To continue, click Next. To keep them in another folder, click Browse. The folder can be changed later, in ' +
    'the reader''s Models window, and the models move with it.',
    False, 'models');
  ModelsDirPage.Add('');
  Folder := ModelsDirParameter();
  if not IsAdminInstallMode then begin
    if Folder = '' then Folder := GetPreviousData('ModelsDir', '');
    if Folder = '' then Folder := SettingsModelsDir;
    if Folder = '' then Folder := NotedModelsDir();
    if Folder = '' then Folder := DefaultModelsDir();
  end;
  ModelsDirPage.Values[0] := Folder;

  ModelsPage := CreateCustomPage(ModelsDirPage.ID, 'Voice models', 'Which models should be downloaded now?');
  ModelsList := TNewCheckListBox.Create(ModelsPage);
  ModelsList.Parent := ModelsPage.Surface;
  ModelsList.SetBounds(0, 0, ModelsPage.SurfaceWidth, ModelsPage.SurfaceHeight - ScaleY(100));
  ModelsList.Anchors := [akLeft, akTop, akRight, akBottom];
  ModelsList.Flat := True;
  ModelsList.WantTabs := False;
  for I := 0 to GetArrayLength(Models) - 1 do
    ModelsList.AddCheckBox(Models[I].Name + ': ' + Models[I].Summary, Models[I].SizeText, 0, Models[I].Chosen, True, False, True, nil);
  ModelsList.OnClickCheck := @UpdateModelsTotal;

  ModelsTotal := TNewStaticText.Create(ModelsPage);
  ModelsTotal.Parent := ModelsPage.Surface;
  ModelsTotal.AutoSize := False;
  ModelsTotal.WordWrap := True;
  ModelsTotal.SetBounds(0, ModelsList.Top + ModelsList.Height + ScaleY(8), ModelsPage.SurfaceWidth, ScaleY(30));
  ModelsTotal.Anchors := [akLeft, akRight, akBottom];

  Note := TNewStaticText.Create(ModelsPage);
  Note.Parent := ModelsPage.Surface;
  Note.AutoSize := False;
  Note.WordWrap := True;
  Note.SetBounds(0, ModelsTotal.Top + ModelsTotal.Height + ScaleY(4), ModelsPage.SurfaceWidth, ScaleY(58));
  Note.Anchors := [akLeft, akRight, akBottom];
  Note.Caption :=
    'A model is downloaded from its publisher''s repository on huggingface.co once the program is installed, and ' +
    'checked against the checksum in the program''s catalog. Each model has a license of its own. Models can be ' +
    'added and deleted at any time, in the reader''s Models window or with "utts pull".';
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  // An update leaves the models where they are and as they are: the reader's Models window is
  // the place to change that. Installed for all users, each of them sees to their own models.
  Result := ((PageID = ModelsDirPage.ID) or (PageID = ModelsPage.ID)) and (IsUpgrade() or IsAdminInstallMode);
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = ModelsPage.ID then UpdateModelsTotal(nil);
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Folder, Drive: String;
  FreeSpace, TotalSpace: Cardinal;
begin
  Result := True;
  Folder := GetModelsDir('');
  if CurPageID = ModelsDirPage.ID then begin
    Drive := AddBackslash(ExtractFileDrive(Folder));
    if not IsFullPath(Folder) then begin
      SuppressibleMsgBox('The folder for the models has to be a full path, with its drive: D:\Speech\models, for example.', mbError, MB_OK, IDOK);
      Result := False;
    end else if not DirExists(Drive) then begin
      SuppressibleMsgBox('There is no drive ' + Drive + ' on this computer.', mbError, MB_OK, IDOK);
      Result := False;
    end;
  end;
  if (CurPageID = ModelsPage.ID) and (ChosenModels() <> '') then begin
    Drive := AddBackslash(ExtractFileDrive(Folder));
    if GetSpaceOnDisk(Drive, True, FreeSpace, TotalSpace) and (FreeSpace < ChosenMegabytes() + 50) then
      Result := SuppressibleMsgBox(Format('The models you chose take %d MB, and drive %s has %d MB free.' + #13#10#13#10 +
        'Go on anyway?', [ChosenMegabytes(), Drive, FreeSpace]), mbConfirmation, MB_YESNO, IDYES) = IDYES;
  end;
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
var
  I: Integer;
  List: String;
begin
  Result := MemoDirInfo;
  if not IsUpgrade() and (GetModelsDir('') <> '') then begin
    if IsAdminInstallMode then
      Result := Result + NewLine + NewLine + 'Folder for the voice models, shared by all users:'
    else
      Result := Result + NewLine + NewLine + 'Folder for the voice models:';
    Result := Result + NewLine + Space + GetModelsDir('');
  end;
  if not IsAdminInstallMode and (not IsUpgrade() or (ChosenModels() <> '')) then begin
    List := '';
    for I := 0 to GetArrayLength(Models) - 1 do
      if ModelsList.Checked[I] then List := List + NewLine + Space + Models[I].Name + ' (' + Models[I].SizeText + ')';
    if List = '' then List := NewLine + Space + 'None';
    Result := Result + NewLine + NewLine + 'Voice models to download:' + List;
  end;
  if MemoTasksInfo <> '' then Result := Result + NewLine + NewLine + MemoTasksInfo;
end;

procedure RegisterPreviousData(PreviousDataKey: Integer);
begin
  SetPreviousData(PreviousDataKey, 'ModelsDir', GetModelsDir(''));
end;

// ---- install.json ------------------------------------------------------------------------------

function JsonText(const Text: String): String;
var
  I, Code: Integer;
begin
  Result := '';
  for I := 1 to Length(Text) do begin
    Code := Ord(Text[I]);
    if Text[I] = '\' then
      Result := Result + '\\'
    else if Text[I] = '"' then
      Result := Result + '\"'
    else if (Code < 32) or (Code > 126) then
      Result := Result + Format('\u%.4x', [Code])
    else
      Result := Result + Text[I];
  end;
end;

// What the service reads to know where this copy of the program keeps its models. Not written
// when that is where a service puts them anyway.
procedure WriteInstallFile();
var
  Path, Folder: String;
begin
  Path := ProgramFile('install.json');
  Folder := GetModelsDir('');
  if (Folder = '') or (not IsAdminInstallMode and (CompareText(Folder, DefaultModelsDir()) = 0)) then begin
    DeleteFile(Path);
    exit;
  end;
  if not SaveStringToFile(Path, '{' + #13#10 + '  "models_dir": "' + JsonText(Folder) + '"' + #13#10 + '}' + #13#10, False) then
    Log('could not write ' + Path);
end;

// ---- After the files: the service is tried, and the models are downloaded --------------------

procedure SkipClicked(Sender: TObject);
begin
  SkipDownload := True;
end;

function ModelName(const Id: String): String;
var
  I: Integer;
begin
  Result := Id;
  for I := 0 to GetArrayLength(Models) - 1 do
    if Models[I].Id = Id then Result := Models[I].Name;
end;

// "utts pull" does the downloading and keeps its progress in a file, which is read here a few
// times a second. The command interpreter that runs it leaves a second file when it has ended,
// however it ended. Gives back what went wrong, or nothing.
function DownloadModels(Page: TOutputProgressWizardPage): String;
var
  Skip: TNewButton;
  StatusFile, Marker, Output, Status, State, Printed: String;
  Done, Total, Speed, Code, SinceSkip: Integer;
  CancelSent: Boolean;
begin
  Result := '';
  StatusFile := ExpandConstant('{tmp}\download-status.txt');
  Marker := ExpandConstant('{tmp}\download-ended.txt');
  Output := ExpandConstant('{tmp}\download-output.txt');
  DeleteFile(StatusFile);
  DeleteFile(Marker);
  SkipDownload := False;
  CancelSent := False;
  SinceSkip := 0;
  State := '';
  Skip := TNewButton.Create(Page);
  try
    Skip.Parent := Page.Surface;
    Skip.Caption := '&Skip the download';
    Skip.SetBounds(0, Page.ProgressBar.Top + Page.ProgressBar.Height + ScaleY(16), ScaleX(150), ScaleY(25));
    Skip.OnClick := @SkipClicked;
    Page.ProgressBar.Style := npbstNormal;
    Page.SetText('Starting the download...', '');
    Page.SetProgress(0, 100);
    if not Exec(ExpandConstant('{cmd}'),
                '/C "' + Quoted(ProgramFile('utts.exe')) + ' --own pull ' + ChosenModels() + ' --status-file ' + QuotedArgument(StatusFile) +
                ' > ' + Quoted(Output) + ' 2>&1 & echo ended> ' + Quoted(Marker) + '"',
                '', SW_HIDE, ewNoWait, Code) then begin
      Result := 'the download could not be started: ' + SysErrorMessage(Code);
      exit;
    end;
    repeat
      Sleep(150);
      if LoadUtf8File(StatusFile, Status) and (Status <> '') then begin
        State := ValueOf(Status, 'state');
        Done := Kilobytes(ValueOf(Status, 'bytes_done'));
        Total := Kilobytes(ValueOf(Status, 'bytes_total'));
        Speed := Kilobytes(ValueOf(Status, 'bytes_per_second'));
        if not CancelSent and (Total > 0) and ((State = 'downloading') or (State = 'verifying') or (State = 'queued')) then begin
          if State = 'verifying' then
            Page.SetText(Format('%s (%s of %s)', [ModelName(ValueOf(Status, 'model')), ValueOf(Status, 'index'), ValueOf(Status, 'count')]),
                         'Checking what was downloaded...')
          else
            Page.SetText(Format('%s (%s of %s)', [ModelName(ValueOf(Status, 'model')), ValueOf(Status, 'index'), ValueOf(Status, 'count')]),
                         Format('%d of %d MB, %d.%d MB a second', [Done div 1000, Total div 1000, Speed div 1000, (Speed mod 1000) div 100]));
          Page.SetProgress(Done, Total);
        end;
        // The service tries a model it has just installed when it was set to a graphics card.
        if not CancelSent and (State = 'preparing') then
          Page.SetText(Format('%s (%s of %s)', [ModelName(ValueOf(Status, 'model')), ValueOf(Status, 'index'), ValueOf(Status, 'count')]),
                       'Trying it: the model is loaded and says a first sentence...');
      end;
      if SkipDownload and not CancelSent then begin
        CancelSent := True;
        Skip.Enabled := False;
        Page.SetText('Stopping the download...', 'What was received is kept, and the reader goes on from there.');
        RunUtts('--own --no-autostart pull --cancel', Printed);
      end;
      if CancelSent then SinceSkip := SinceSkip + 150;
      // This is also what lets the window answer the mouse while nothing changes.
      Page.SetProgress(Page.ProgressBar.Position, Page.ProgressBar.Max);
    until FileExists(Marker) or (SinceSkip > 20000);

    if LoadUtf8File(StatusFile, Status) then State := ValueOf(Status, 'state');
    Log(Format('models: the download ended in state "%s"', [State]));
    if SkipDownload then exit;
    if State = 'failed' then
      Result := ValueOf(Status, 'error')
    else if State <> 'done' then begin
      LoadUtf8File(Output, Printed);
      Result := ProblemOf(0, Trim(Printed));
    end;
    if (State <> 'done') and (Result = '') then Result := 'the download did not finish';
  finally
    Skip.Free;
    DeleteFile(StatusFile);
    DeleteFile(StatusFile + '.new');
    DeleteFile(Marker);
    DeleteFile(Output);
  end;
end;

// The service is started once: to see that it runs on this computer, to tell it the folder of
// the models when the user's settings from an earlier installation name another one, and to
// download the models. Nothing that goes wrong here undoes the installation, and the service
// is stopped again at the end: nothing is left running that the user did not start.
procedure FinishInstallation();
var
  Page: TOutputProgressWizardPage;
  Printed, ServiceProblem, DownloadProblem: String;
  Code: Integer;
begin
  ServiceProblem := '';
  DownloadProblem := '';
  Page := CreateOutputProgressPage('Finishing the installation',
    'The speech service is started once, to see that it works on this computer, and the voice models you chose are downloaded.');
  Page.SetText('Starting the speech service...', '');
  Page.ProgressBar.Style := npbstMarquee;
  Page.SetProgress(0, 100);
  Page.Show;
  try
    if IsUpgrade() or SettingsUnreadable then
      Code := RunUtts('--own config models_dir', Printed)
    else begin
      if (SettingsModelsDir <> '') and (CompareText(SettingsModelsDir, GetModelsDir('')) <> 0) then
        Page.SetText('Moving the voice models to their new folder...', GetModelsDir(''));
      Code := RunUtts('--own config models_dir ' + QuotedArgument(GetModelsDir('')), Printed);
    end;
    if Code <> 0 then
      ServiceProblem := ProblemOf(Code, Printed)
    else if ChosenModels() <> '' then
      DownloadProblem := DownloadModels(Page);
    if Code <> ExitOtherCopy then RunUtts('--no-autostart stop --own', Printed);
  finally
    Page.Hide;
  end;
  if ServiceProblem <> '' then begin
    Log('the speech service: ' + ServiceProblem);
    SuppressibleMsgBox('The program is installed, but its speech service could not be used:' + #13#10#13#10 + ServiceProblem + #13#10#13#10 +
      'No model was downloaded. The reader says what is wrong when it is started, and its Models window downloads the models.',
      mbError, MB_OK, IDOK);
  end else if DownloadProblem <> '' then begin
    Log('the models: ' + DownloadProblem);
    SuppressibleMsgBox('The program is installed, but a voice model was not downloaded:' + #13#10#13#10 + DownloadProblem + #13#10#13#10 +
      'Open the reader and choose Models: the download goes on from where it stopped.', mbInformation, MB_OK, IDOK);
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep <> ssPostInstall then exit;
  if not IsUpgrade() then begin
    WriteInstallFile();
    // The folder is this installation's to remember from here on.
    DeleteFile(ModelsNoteFile());
  end;
  // Installed for all users, this program runs as an administrator, who may not be the person
  // who will use the programs: nothing is started or downloaded on anybody's behalf.
  if not IsAdminInstallMode then FinishInstallation();
end;

// ---- Removing the program ----------------------------------------------------------------------

function UninstallerHas(const Switch: String): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), Switch) = 0 then Result := True;
end;

function InitializeUninstall(): Boolean;
begin
  Result := True;
  DeleteModels := UninstallerHas('/DELETEMODELS');
  DeleteSettings := UninstallerHas('/DELETESETTINGS');
  if UninstallSilent then exit;
  DeleteModels := MsgBox('Delete the voice models that were downloaded as well?' + #13#10#13#10 +
    'They are kept unless you say otherwise, so that installing the program again does not have to download them again.',
    mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES;
  DeleteSettings := MsgBox('Delete your settings and the list of texts the reader has read as well?',
    mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Command, Folder, Printed: String;
  Note: TArrayOfString;
  Code: Integer;
begin
  if CurUninstallStep = usUninstall then begin
    // Where the models are, for the note that is left when they stay: the folder the user moved
    // them to from the reader, which their settings name, or the one the installer was given.
    ReadSettingsModelsDir();
    KeptModelsDir := SettingsModelsDir;
    if KeptModelsDir = '' then KeptModelsDir := RemoveBackslashUnlessRoot(GetPreviousData('ModelsDir', ''));
    if FileExists(ProgramFile('utts-reader.exe')) then
      Exec(ProgramFile('utts-reader.exe'), '--quit --own', '', SW_HIDE, ewWaitUntilTerminated, Code);
    if DeleteModels then begin
      // The service of this copy deletes what it installed, model by model, and nothing else
      // that may be in the folder. Where that folder is now, only the service knows.
      Code := RunUtts('--own config models_dir', Printed);
      if Code = 0 then begin
        if IsFullPath(FirstLine(Printed)) then RemovedModelsDir := RemoveBackslashUnlessRoot(FirstLine(Printed));
        Code := RunUtts('--own rm --all', Printed);
      end;
      if Code <> 0 then ModelsProblem := ProblemOf(Code, Printed);
    end;
    RunUtts('--no-autostart stop --own', Printed);
    // Voices that were added to the system's list from this copy would be left pointing at
    // files that are gone. Taking them out needs the rights that adding them did.
    if RegQueryStringValue(HKLM, SapiServerKey, '', Command) and (Pos(Lowercase(ExpandConstant('{app}\')), Lowercase(Command)) = 1) then begin
      if IsAdmin or (not UninstallSilent and
         (MsgBox('The voices of this program are in the Windows voice list. Take them out of it as well?' + #13#10#13#10 +
                 'Windows will ask for an administrator''s permission.', mbConfirmation, MB_YESNO) = IDYES)) then
        Exec(ProgramFile('utts-sapi.exe'), 'unregister', '', SW_HIDE, ewWaitUntilTerminated, Code)
      else
        Log('the voices in the system''s list were left there; "utts-sapi unregister" takes them out');
    end;
    WaitUntilFree(ProgramFile('utts-reader.exe'), 10000);
    WaitUntilFree(ProgramFile('utts-service.exe'), 10000);
  end;

  if CurUninstallStep = usPostUninstall then begin
    // The entry that starts the reader with Windows, when it starts this copy.
    if RegQueryStringValue(HKCU, RunKey, RunValue, Command) and
       (Pos(Lowercase('"' + ExpandConstant('{app}\')), Lowercase(Command)) = 1) then
      RegDeleteValue(HKCU, RunKey, RunValue);
    Folder := UserDataDir();
    if DeleteSettings then begin
      DeleteFile(Folder + '\config.json');
      DeleteFile(Folder + '\config.json.new');
      DeleteFile(Folder + '\api-token');
      DelTree(Folder + '\Reader', True, True, True);
    end;
    if DeleteModels then
      DeleteFile(ModelsNoteFile())
    else if IsFullPath(KeptModelsDir) and (CompareText(KeptModelsDir, DefaultModelsDir()) <> 0) and DirExists(KeptModelsDir) then begin
      SetArrayLength(Note, 1);
      Note[0] := KeptModelsDir;
      if ForceDirectories(Folder) then SaveStringsToUTF8File(ModelsNoteFile(), Note, False);
    end;
    // Folders go only when they are empty: whatever else somebody keeps in them stays.
    if DeleteModels and (RemovedModelsDir <> '') then RemoveDir(RemovedModelsDir);
    if DeleteModels or DeleteSettings then RemoveDir(Folder);
    if ModelsProblem <> '' then begin
      Log('the models were not deleted: ' + ModelsProblem);
      if not UninstallSilent then
        MsgBox('The program was removed, but the voice models were not deleted:' + #13#10#13#10 + ModelsProblem + #13#10#13#10 +
               'They are files with the extension .gguf, and can be deleted by hand.', mbInformation, MB_OK);
    end;
  end;
end;
