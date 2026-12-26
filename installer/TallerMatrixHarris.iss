; make_release.ps1 passes MyAppVersion, MyAppDir, MyCrtDir and MyAppIcon on the
; command line (ISCC /D...), so they always match the build it has just made.
; The values below are only used when this file is compiled by hand.
#define MyAppName "Taller Matrix Harris"
#ifndef MyAppVersion
  #define MyAppVersion "1.1.0"
#endif
#define MyAppPublisher "Javier San Andres de Pedro"
#define MyAppExeName "TallerMatrixHarris.exe"
#define MyAppURL "https://github.com/javiersanandres/Matrix-Harris-app"
; The folder where windeployqt left everything (with WinSparkle.dll next to the .exe)
#ifndef MyAppDir
  #define MyAppDir SourcePath + "deploy"
#endif
; The Visual C++ runtime DLLs, from your Visual Studio
#ifndef MyCrtDir
  #define MyCrtDir "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Redist\MSVC\14.51.36231\x64\Microsoft.VC145.CRT"
#endif
; The app's icon, for the installer itself
#ifndef MyAppIcon
  #define MyAppIcon SourcePath + "..\app\ui\resources\app\app.ico"
#endif

[Setup]
; Identifies the app across versions: never change it, or an update would
; install beside the old version instead of replacing it.
AppId={{12395751-7E3A-416B-B9A7-D46F86B24648}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}/issues
AppUpdatesURL={#MyAppURL}/releases
VersionInfoVersion={#MyAppVersion}
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
; Asks whether to install only for this user (no administrator rights) or for everyone
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
; 64-bit app: installs into "Program Files", not "Program Files (x86)"
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=Output
OutputBaseFilename=TallerMatrixHarris-{#MyAppVersion}-setup
SetupIconFile={#MyAppIcon}
Compression=lzma2/max
SolidCompression=yes
; The app's look: light, white, its icon and its indigo-violet gradient. The
; button and the progress bar are drawn in [Code].
WizardStyle=modern light windows11 hidebevels
WizardBackColor=white
WizardImageFile=images\side-*.png
WizardSmallImageFile=images\icon-*.png
WizardSmallImageBackColor=white
; Closes the app if it is open while updating
CloseApplications=yes

; This makes the app appear correctly in Control Panel
UninstallDisplayName={#MyAppName}
UninstallDisplayIcon={app}\{#MyAppExeName}

[Languages]
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[InstallDelete]
; What version 1.0.0 installed and the app never used
Type: files; Name: "{app}\opengl32sw.dll"
Type: files; Name: "{app}\D3Dcompiler_47.dll"

[Files]
; Everything windeployqt left in the folder
Source: "{#MyAppDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs; Excludes: "vc_redist*.exe"
; The Visual C++ runtime next to the app, so it starts on PCs that lack it
Source: "{#MyCrtDir}\msvcp140.dll";       DestDir: "{app}"; Flags: ignoreversion
Source: "{#MyCrtDir}\msvcp140_1.dll";     DestDir: "{app}"; Flags: ignoreversion
Source: "{#MyCrtDir}\msvcp140_2.dll";     DestDir: "{app}"; Flags: ignoreversion
Source: "{#MyCrtDir}\vcruntime140.dll";   DestDir: "{app}"; Flags: ignoreversion
Source: "{#MyCrtDir}\vcruntime140_1.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#MyCrtDir}\concrt140.dll";      DestDir: "{app}"; Flags: ignoreversion

[Icons]
; Start Menu shortcut (makes app searchable in Windows Search)
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"
; Desktop shortcut (only created if user ticked the task above)
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
; "Launch after install" checkbox on the final page
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#MyAppName}}"; Flags: nowait postinstall skipifsilent
; After an automatic update (silent install), reopen the app it closed
Filename: "{app}\{#MyAppExeName}"; Flags: nowait; Check: WizardSilent

[Code]
// The app's own look for what Inno Setup would draw in Windows' colours: the
// main button and the progress bar, with the gradient of the app's.
const
  INDIGO     = $F16663;  // #6366F1 (colours here are $BBGGRR)
  VIOLET     = $F65C8B;  // #8B5CF6
  TITLE_TEXT = $30231F;  // #1F2330
  BODY_TEXT  = $68504B;  // #4B5068
  TRACK      = $F6F0EE;  // #EEF0F6
  PALE       = $F5A8A5;  // #A5A8F5, the button when it cannot be pressed

var
  // Lies over "Siguiente", which stays behind: Enter and Alt + letter are its.
  Primary: TBitmapButton;
  PrimaryState: String;  // what the button was last drawn for
  Bar: TBitmapImage;
  BarFilled: Integer;

// The colour at Part of Whole of the way from A to B.
function Mix(A, B, Part, Whole: Integer): Integer;
var
  I, Shift, Low, High: Integer;
begin
  Result := 0;
  Shift := 1;
  for I := 0 to 2 do begin
    Low := (A div Shift) mod 256;
    High := (B div Shift) mod 256;
    Result := Result + (Low + (High - Low) * Part div Whole) * Shift;
    Shift := Shift * 256;
  end;
end;

// A bar with round corners on white: from A to B up to Filled, Rest after it.
procedure DrawBar(Bitmap: TBitmap; Width, Height, Radius, Filled, A, B, Rest: Integer);
var
  X, Y, I, J, Inside, DX, DY, Colour: Integer;
begin
  Bitmap.Width := Width;
  Bitmap.Height := Height;
  for X := 0 to Width - 1 do begin
    if X < Filled then Colour := Mix(A, B, X, Width) else Colour := Rest;
    Bitmap.Canvas.Pen.Color := Colour;
    Bitmap.Canvas.MoveTo(X, 0);
    Bitmap.Canvas.LineTo(X, Height);
  end;
  // The corners: how much of each pixel is inside the circle, out of 16.
  for X := 0 to Radius - 1 do
    for Y := 0 to Radius - 1 do begin
      Inside := 0;
      for I := 0 to 3 do
        for J := 0 to 3 do begin
          DX := 8 * (Radius - X) - 2 * I - 1;
          DY := 8 * (Radius - Y) - 2 * J - 1;
          if DX * DX + DY * DY <= 64 * Radius * Radius then Inside := Inside + 1;
        end;
      if Inside < 16 then begin
        Colour := Mix($FFFFFF, Bitmap.Canvas.Pixels[X, Y], Inside, 16);
        Bitmap.Canvas.Pixels[X, Y] := Colour;
        Bitmap.Canvas.Pixels[X, Height - 1 - Y] := Colour;
        Colour := Mix($FFFFFF, Bitmap.Canvas.Pixels[Width - 1 - X, Y], Inside, 16);
        Bitmap.Canvas.Pixels[Width - 1 - X, Y] := Colour;
        Bitmap.Canvas.Pixels[Width - 1 - X, Height - 1 - Y] := Colour;
      end;
    end;
end;

// Puts the drawn button where the real one is, as it is now.
procedure FollowNextButton;
var
  Real: TNewButton;
  Text, State: String;
  Canvas: TCanvas;
begin
  Real := WizardForm.NextButton;
  // Its picture has 2 pixels around it, where it shows that it has the focus.
  Primary.SetBounds(Real.Left - 2, Real.Top - 2, Real.Width + 4, Real.Height + 4);
  Primary.Visible := Real.Visible;
  Primary.Enabled := Real.Enabled;
  Text := Real.Caption;
  StringChangeEx(Text, '&', '', True);
  Primary.Caption := Text;
  State := Text + IntToStr(Real.Width) + 'x' + IntToStr(Real.Height);
  if not Real.Enabled then State := State + ' off';
  if State = PrimaryState then Exit;
  PrimaryState := State;
  if Real.Enabled then
    DrawBar(Primary.Bitmap, Real.Width, Real.Height, ScaleY(7), Real.Width, INDIGO, VIOLET, VIOLET)
  else
    DrawBar(Primary.Bitmap, Real.Width, Real.Height, ScaleY(7), Real.Width, PALE, PALE, PALE);
  Canvas := Primary.Bitmap.Canvas;
  Canvas.Font.Name := WizardForm.Font.Name;
  Canvas.Font.Height := WizardForm.Font.Height;
  Canvas.Font.Style := [fsBold];
  Canvas.Font.Color := clWhite;
  Canvas.Brush.Style := bsClear;
  Canvas.TextOut((Real.Width - Canvas.TextWidth(Text)) div 2, (Real.Height - Canvas.TextHeight(Text)) div 2, Text);
  Primary.Invalidate;
end;

procedure PrimaryClick(Sender: TObject);
begin
  FollowNextButton;
  if Primary.Visible and Primary.Enabled then
    WizardForm.NextButton.OnClick(WizardForm.NextButton);
end;

procedure DrawProgress(Position, Whole: Integer);
var
  Filled: Integer;
begin
  Filled := 0;
  if Whole > 0 then Filled := Round(1.0 * Position / Whole * Bar.Width);
  if Filled = BarFilled then Exit;
  BarFilled := Filled;
  DrawBar(Bar.Bitmap, Bar.Width, Bar.Height, Bar.Height div 2, Filled, INDIGO, VIOLET, TRACK);
end;

procedure InitializeWizard;
begin
  WizardForm.PageNameLabel.Font.Color := TITLE_TEXT;
  // Larger, and in line with the text under it.
  WizardForm.PageNameLabel.Font.Size := WizardForm.PageNameLabel.Font.Size + 2;
  WizardForm.PageNameLabel.SetBounds(WizardForm.PageDescriptionLabel.Left, ScaleY(10),
    WizardForm.PageDescriptionLabel.Width, ScaleY(22));
  WizardForm.PageDescriptionLabel.Top := ScaleY(34);
  WizardForm.PageDescriptionLabel.Font.Color := BODY_TEXT;
  WizardForm.FinishedHeadingLabel.Font.Color := TITLE_TEXT;
  WizardForm.FinishedLabel.Font.Color := BODY_TEXT;

  Primary := TBitmapButton.Create(WizardForm);
  Primary.Parent := WizardForm.NextButton.Parent;
  Primary.Anchors := WizardForm.NextButton.Anchors;
  Primary.OnClick := @PrimaryClick;
  FollowNextButton;
  Primary.BringToFront;

  BarFilled := -1;
  Bar := TBitmapImage.Create(WizardForm);
  Bar.Parent := WizardForm.ProgressGauge.Parent;
  Bar.SetBounds(WizardForm.ProgressGauge.Left, WizardForm.ProgressGauge.Top,
    WizardForm.ProgressGauge.Width, ScaleY(12));
  Bar.Anchors := [akLeft, akTop, akRight];
  WizardForm.ProgressGauge.Visible := False;
  DrawProgress(0, 1);
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  FollowNextButton;
end;

procedure CurInstallProgressChanged(CurProgress, MaxProgress: Integer);
begin
  DrawProgress(CurProgress, MaxProgress);
end;
