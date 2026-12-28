# Walks through the installed MSIX the way a Store reviewer would: no sign-in, no agent. Opens a
# folder, edits, searches, runs a command in the terminal, changes the appearance, opens Settings and
# Help, then views a diff and commits. With -Bare it first hides Git, Node and PowerShell 7, as a
# reviewer's computer may lack them, and checks what Source Control says instead.
# Called by .github/workflows/store-walkthrough.yml with Windows PowerShell 5.1; keep this file ASCII.
param(
    [Parameter(Mandatory)][string]$PackageDirectory,
    [Parameter(Mandatory)][string]$Evidence,
    [string]$Commit = $env:GITHUB_SHA,
    [switch]$Bare
)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\msix_package.ps1"
# Before anything else: the script hides tools, changes the theme and installs a certificate.
Assert-CiRunner
New-Item -ItemType Directory -Force $Evidence | Out-Null
$out = (Resolve-Path $Evidence).Path
$script:step = 0
$script:failed = 0

Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Windows.Forms, System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class Win {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int command);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessageTimeout(IntPtr h, uint message, IntPtr w, string l, uint flags, uint timeout, out IntPtr result);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint id);
  [DllImport("user32.dll")] public static extern void keybd_event(byte key, byte scan, uint flags, IntPtr extra);
  [DllImport("kernel32.dll")] public static extern IntPtr GetConsoleWindow();
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string type, string title);
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr dialog, int id);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint message, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint x, uint y, uint data, IntPtr extra);
}
'@
[void][Win]::SetProcessDPIAware()
$AE = [System.Windows.Automation.AutomationElement]
$Scope = [System.Windows.Automation.TreeScope]
$All = [System.Windows.Automation.Condition]::TrueCondition

function Log([string]$text) { Write-Host $text; Add-Content "$out\log.txt" $text -Encoding UTF8 }

function Shot([string]$name) {
    $area = [System.Windows.Forms.SystemInformation]::VirtualScreen
    $bitmap = New-Object System.Drawing.Bitmap $area.Width, $area.Height
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.CopyFromScreen($area.Location, [System.Drawing.Point]::Empty, $area.Size)
    $bitmap.Save("$out\$name.png", [System.Drawing.Imaging.ImageFormat]::Png)
    $graphics.Dispose(); $bitmap.Dispose()
}

function App-Elements {
    $ids = @(Get-Process FaifoCode -ErrorAction SilentlyContinue | ForEach-Object Id)
    foreach ($window in $AE::RootElement.FindAll($Scope::Children, $All)) {
        if ($ids -contains $window.Current.ProcessId) {
            $window
            foreach ($child in $window.FindAll($Scope::Descendants, $All)) { $child }
        }
    }
}

# Visible elements whose name or automation id matches; waits for the first one.
function Find-Element([string]$Name = '*', [string]$Id = '*', [string]$Type = '*', [int]$Seconds = 15) {
    $until = (Get-Date).AddSeconds($Seconds)
    do {
        foreach ($element in App-Elements) {
            try {
                $current = $element.Current
                if ($current.Name -like $Name -and $current.AutomationId -like $Id -and
                    $current.ControlType.ProgrammaticName -like "ControlType.$Type" -and
                    !$current.IsOffscreen) { return $element }
            } catch {}
        }
        Start-Sleep -Milliseconds 500
    } while ((Get-Date) -lt $until)
    return $null
}

function Require([string]$Name = '*', [string]$Id = '*', [string]$Type = '*', [int]$Seconds = 15) {
    $element = Find-Element -Name $Name -Id $Id -Type $Type -Seconds $Seconds
    if (!$element) { throw "not on screen: name '$Name' id '$Id' type '$Type'" }
    return $element
}

function Click($element, [switch]$Right) {
    $box = $element.Current.BoundingRectangle
    [void][Win]::SetCursorPos([int]($box.X + $box.Width / 2), [int]($box.Y + $box.Height / 2))
    Start-Sleep -Milliseconds 300
    $down, $up = if ($Right) { 8, 16 } else { 2, 4 }
    [Win]::mouse_event($down, 0, 0, 0, [IntPtr]::Zero)
    [Win]::mouse_event($up, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Seconds 1
}

function Keys([string]$keys, [int]$Wait = 1) {
    [System.Windows.Forms.SendKeys]::SendWait($keys)
    Start-Sleep -Seconds $Wait
}

function App-Has-Focus {
    $id = [uint32]0
    [void][Win]::GetWindowThreadProcessId([Win]::GetForegroundWindow(), [ref]$id)
    return (Get-Process -Id $id -ErrorAction SilentlyContinue).Name -eq 'FaifoCode'
}

function Focus-App {
    $process = Get-Process FaifoCode -ErrorAction SilentlyContinue |
        Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
    if (!$process) { throw 'FaifoCode has no window' }
    for ($attempt = 1; $attempt -le 3; $attempt++) {
        Get-Process wsl -ErrorAction SilentlyContinue | Stop-Process -Force
        if (App-Has-Focus) { return }
        # An Alt tap lets this process hand over the foreground.
        [Win]::keybd_event(0x12, 0, 0, [IntPtr]::Zero)
        [Win]::keybd_event(0x12, 0, 2, [IntPtr]::Zero)
        [void][Win]::ShowWindow($process.MainWindowHandle, 3)
        [void][Win]::SetForegroundWindow($process.MainWindowHandle)
        Start-Sleep -Seconds 1
        if (App-Has-Focus) { return }
        # A click on the empty title band activates the window as a person would.
        [void][Win]::SetCursorPos([int]([System.Windows.Forms.SystemInformation]::VirtualScreen.Width / 2), 20)
        [Win]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero)
        [Win]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
        Start-Sleep -Seconds 1
    }
    if (!(App-Has-Focus)) { throw 'FaifoCode could not be given the keyboard' }
}

# Every text on screen, for the exact wording the app shows.
function Save-Texts([string]$name) {
    $lines = foreach ($element in App-Elements) {
        try {
            $current = $element.Current
            if ($current.Name -and !$current.IsOffscreen) {
                "$($current.ControlType.ProgrammaticName -replace 'ControlType.') | $($current.Name)"
            }
        } catch {}
    }
    $lines | Set-Content "$out\$name.txt" -Encoding UTF8
}

function Step([string]$title, [scriptblock]$body) {
    $script:step++
    $name = '{0:00}-{1}' -f $script:step, ($title -replace '[^A-Za-z0-9]+', '-')
    Log "== $name"
    try {
        Focus-App
        & $body
        Log "PASS $title"
    } catch {
        Log "FAIL $title : $($_.Exception.Message)"
        $script:failed++
        $broke = $true
    }
    Shot $name
    Save-Texts $name
    if ($broke) { [System.Windows.Forms.SendKeys]::SendWait('{ESC}{ESC}{ESC}'); Start-Sleep -Seconds 1 }
}

# Average brightness (0-255) of the app's screen, to tell a dark window from a light one.
function Brightness {
    $area = [System.Windows.Forms.SystemInformation]::VirtualScreen
    $bitmap = New-Object System.Drawing.Bitmap $area.Width, $area.Height
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.CopyFromScreen($area.Location, [System.Drawing.Point]::Empty, $area.Size)
    $sum = 0.0; $count = 0
    for ($y = 100; $y -lt $area.Height - 100; $y += 20) {
        for ($x = 20; $x -lt $area.Width - 20; $x += 20) {
            $pixel = $bitmap.GetPixel($x, $y)
            $sum += 0.299 * $pixel.R + 0.587 * $pixel.G + 0.114 * $pixel.B; $count++
        }
    }
    $graphics.Dispose(); $bitmap.Dispose()
    return [int]($sum / $count)
}

# The lowest menu item with that exact name: the title bar has a "System" item of its own.
function Menu-Item([string]$name) {
    [void](Require -Name $name -Type 'MenuItem')
    App-Elements | Where-Object {
        $_.Current.Name -eq $name -and !$_.Current.IsOffscreen -and
        $_.Current.ControlType.ProgrammaticName -eq 'ControlType.MenuItem'
    } | Sort-Object { $_.Current.BoundingRectangle.Y } | Select-Object -Last 1
}

function Log-Windows([string]$when) {
    $names = @(App-Elements | Where-Object { $_.Current.ControlType.ProgrammaticName -eq 'ControlType.Window' } |
        ForEach-Object { $_.Current.Name })
    Log "Windows $when : $($names -join ' / ')"
}

# Types the folder into an open folder dialog and confirms it.
function Pick-Folder {
    Keys "$project{ENTER}" 4
    Shot 'folder-after-enter'
    Log-Windows 'after Enter in the dialog'
    $dialog = [Win]::FindWindow([NullString]::Value, 'Open Folder')
    if ($dialog -ne [IntPtr]::Zero) {
        Log 'Pressing Select Folder'
        # The dialog's default button (IDOK) is Select Folder.
        [void][Win]::PostMessage([Win]::GetDlgItem($dialog, 1), 0xF5, [IntPtr]::Zero, [IntPtr]::Zero)
        Start-Sleep -Seconds 3
        if ([Win]::FindWindow([NullString]::Value, 'Open Folder') -ne [IntPtr]::Zero) { throw 'the folder dialog stayed open' }
    }
}

function Choose-Appearance([string]$mode) {
    Keys '%v' 2
    Click (Require -Name 'Appearance*' -Type 'MenuItem')
    Click (Menu-Item $mode)
    Start-Sleep -Seconds 3
}

# Sets the Windows app theme the way Settings does, and tells running apps.
function Set-WindowsTheme([int]$light) {
    Set-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize' AppsUseLightTheme $light -Type DWord
    $result = [IntPtr]::Zero
    [void][Win]::SendMessageTimeout([IntPtr]0xffff, 0x1A, [IntPtr]::Zero, 'ImmersiveColorSet', 2, 5000, [ref]$result)
    Start-Sleep -Seconds 4
}

$os = Get-CimInstance Win32_OperatingSystem
Log "Windows: $($os.Caption) $($os.Version) $($os.OSArchitecture)"
try { Set-DisplayResolution -Width 1600 -Height 900 -Force | Out-Null } catch { Log 'Resolution unchanged' }

# The folder a reviewer opens: a Git repository with one commit.
$project = Join-Path $env:USERPROFILE 'reviewer\sample-project'
New-Item -ItemType Directory -Force $project | Out-Null
Set-Content "$project\notes.txt" 'first line' -Encoding ASCII
Set-Content "$project\README.md" '# Sample project' -Encoding ASCII
# Found only through folder search: the folder stays collapsed in the file tree.
New-Item -ItemType Directory -Force "$project\docs\deep" | Out-Null
Set-Content "$project\docs\deep\needle.txt" 'a zebra-quartz line' -Encoding ASCII
git config --global user.name 'Reviewer'
git config --global user.email 'reviewer@example.invalid'
git -C $project init -q
git -C $project add .
git -C $project commit -q -m 'First commit'

if (Get-Process FaifoCode, faifoengine -ErrorAction SilentlyContinue) { throw 'FaifoCode is already running' }
$test = @{}

$hidden = @()
try {
    $msix = Get-TestMsix $PackageDirectory $out
    Install-TestMsix $msix $test
    $package = $test.Package
    Log "Installed package: $($package.PackageFullName)"
    Log "Package version: $($package.Version)"
    Log "Source commit: $Commit"
    $claude = @(Get-ChildItem $package.InstallLocation -Recurse -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -eq '@anthropic-ai' -or $_.Name -eq 'claude.exe' })
    if ($claude) { throw "the package carries Claude: $($claude[0].FullName)" }
    Log 'No Claude Agent SDK or claude.exe in the installed package'

    if ($Bare) {
        # A computer without Git or Node, as a reviewer's may be.
        # PowerShell 7 goes too: a reviewer's computer usually has only Windows PowerShell 5.1.
        foreach ($folder in "$env:ProgramFiles\Git", "$env:ProgramFiles\nodejs", "$env:ProgramFiles\PowerShell\7") {
            if (Test-Path $folder) {
                Rename-Item $folder "$folder.hidden"
                $hidden += $folder
            }
        }
    }
    foreach ($tool in 'git', 'node', 'pwsh', 'powershell', 'claude', 'codex', 'copilot', 'gemini', 'agy', 'cursor-agent') {
        $found = Get-Command $tool -ErrorAction SilentlyContinue | Select-Object -First 1
        Log "On PATH: $tool = $(if ($found) { $found.Source } else { 'not found' })"
    }

    Close-FirstSignInScreens
    # The GitHub runner's own agent calls wsl every 30 s; an outdated WSL then opens an
    # updater window over the app. Update it first.
    if ($env:PROCESSOR_ARCHITECTURE -eq 'ARM64') {
        Get-Process wsl -ErrorAction SilentlyContinue | Stop-Process -Force
        $update = Start-Process wsl.exe -ArgumentList '--update' -PassThru -WindowStyle Hidden
        if (!$update.WaitForExit(300000)) { $update.Kill(); Log 'wsl --update did not finish in 300 s' }
        else { Log "wsl --update exit code: $($update.ExitCode)" }
    }
    Get-Process wsl -ErrorAction SilentlyContinue | Stop-Process -Force
    Shot '00-desktop-before-launch'

    # The runner's console must not sit in front of the app.
    [void][Win]::ShowWindow([Win]::GetConsoleWindow(), 6)
    Start-Process "shell:AppsFolder\$($package.PackageFamilyName)!FaifoCode"
    $until = (Get-Date).AddSeconds(120)
    while (!(Get-Process FaifoCode -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 })) {
        if ((Get-Date) -gt $until) { Shot '00-no-window'; throw 'the app showed no window in 120 s' }
        Start-Sleep -Seconds 1
    }
    Start-Sleep -Seconds 15

    Step 'first launch without sign-in' {
        $ids = @(Get-Process FaifoCode | ForEach-Object Id)
        $windows = @($AE::RootElement.FindAll($Scope::Children, $All) | Where-Object { $ids -contains $_.Current.ProcessId })
        foreach ($window in $windows) { Log "Window: $($window.Current.Name)" }
        $prompts = @(App-Elements | Where-Object { $_.Current.Name -match 'sign.?in|log.?in' -and !$_.Current.IsOffscreen })
        if ($prompts) { foreach ($prompt in $prompts) { Log "Sign-in text on screen: $($prompt.Current.Name)" } }
        else { Log 'No sign-in text on screen' }
        Require -Name 'View' -Type 'MenuItem' | Out-Null
    }

    Step 'open the folder' {
        Keys '^k'
        Keys '^o' 5
        Shot 'folder-after-shortcut'
        Log-Windows 'after Ctrl+K Ctrl+O'
        if (Find-Element -Name 'Open Folder' -Type 'Window' -Seconds 5) {
            Log 'Ctrl+K Ctrl+O opened the folder dialog'
            Pick-Folder
        } else {
            Log 'Ctrl+K Ctrl+O opened no folder dialog; using the menu'
            Keys '{ESC}'
            Keys '%f' 2
            Shot 'file-menu'
            Click (Require -Name 'Open Folder*' -Type 'MenuItem')
            Start-Sleep -Seconds 4
            Shot 'folder-after-menu'
            Log-Windows 'after File > Open Folder'
            if (!(Find-Element -Name 'Open Folder' -Type 'Window' -Seconds 5)) { throw 'the menu opened no folder dialog' }
            Pick-Folder
        }
        Start-Sleep -Seconds 4
        Shot 'folder-opened'
        if (!(Find-Element -Name 'notes.txt*' -Seconds 8)) {
            Log 'notes.txt is not listed yet; opening the Explorer'
            Keys '^+e' 3
        }
        Require -Name 'notes.txt*' | Out-Null
    }

    Step 'edit and save a file' {
        Keys '^o' 4
        Keys "$project\notes.txt{ENTER}" 4
        Keys 'edited by reviewer ' 2
        Keys '^s' 3
        $text = Get-Content "$project\notes.txt" -Raw
        Log "notes.txt is now: $($text.Trim())"
        if ($text -notlike '*edited by reviewer*') { throw 'the file on disk did not change' }
    }

    Step 'search in the folder' {
        Keys '^+f' 2
        Keys 'zebra-quartz{ENTER}' 6
        $match = Require -Name '*needle.txt*' -Type 'TreeItem'
        Log "Result row: $($match.Current.Name)"
    }
    Keys '^+f'

    if ($Bare) {
        Step 'Source Control without Git' {
            Keys '^+g' 3
            $title = Require -Name 'Git not found'
            $message = Require -Name 'Source Control needs Git*'
            Log "Shown: $($title.Current.Name)"
            Log "Shown: $($message.Current.Name)"
            if (Find-Element -Name 'No Git repository' -Seconds 1) { throw 'still says No Git repository' }
        }
        Step 'Git menu without Git' {
            Click (Require -Name 'Menu' -Type 'Button')
            Keys '{DOWN}{DOWN}{DOWN}{DOWN}{RIGHT}' 2
        }
        Keys '{ESC}{ESC}'
    }

    Step 'run a command in the terminal' {
        Keys '^`' 12
        Keys 'echo $PSVersionTable.PSVersion.ToString{(}{)} $PSVersionTable.PSEdition > terminal-ran.txt{ENTER}' 6
        if (!(Test-Path "$project\terminal-ran.txt")) {
            if (Test-Path "$env:USERPROFILE\terminal-ran.txt") {
                Log "Terminal shell (version, edition): $((Get-Content "$env:USERPROFILE\terminal-ran.txt") -join ' ')"
                throw 'the command ran in the home folder, not the opened folder'
            }
            throw 'the command made no file'
        }
        Log "Terminal shell (version, edition): $((Get-Content "$project\terminal-ran.txt") -join ' ')"
    }

    foreach ($mode in 'Dark', 'Light') {
        Step "$mode appearance" {
            Choose-Appearance $mode
            Focus-App
            $level = Brightness
            Log "Brightness in $mode : $level"
            if (($mode -eq 'Dark') -ne ($level -lt 128)) { throw "the window does not look $mode" }
        }
    }

    Step 'appearance follows Windows' {
        Choose-Appearance 'System'
        Set-WindowsTheme 0
        $dark = Brightness
        Shot 'system-windows-dark'
        Set-WindowsTheme 1
        $light = Brightness
        Shot 'system-windows-light'
        Log "Brightness with System: Windows dark $dark, Windows light $light"
        if (!($dark -lt 128 -and $light -ge 128)) { throw 'the window did not follow Windows' }
    }

    Step 'settings providers without an agent CLI' {
        Keys '^,' 4
        Click (Require -Name 'Providers*')
        # Only FaifoEngine can fill this page; the wording is SettingsProvidersPage's.
        $summary = Require -Name 'No agents are installed yet*' -Seconds 120
        Log "Shown: $($summary.Current.Name)"
    }
    Keys '{ESC}' 2

    Step 'Help menu' { Keys '%h' 2 }
    Keys '{ESC}'

    Step 'report a problem opens the support page' {
        Keys '%h' 2
        Click (Require -Name 'Report a Problem*' -Type 'MenuItem')
        Start-Sleep -Seconds 10
        $browser = Get-CimInstance Win32_Process |
            Where-Object { $_.CommandLine -like '*faifo.app/support*' } | Select-Object -First 1
        if ($browser) { Log "Opened by: $($browser.Name)"; return }
        $seen = @()
        foreach ($window in $AE::RootElement.FindAll($Scope::Children, $All)) {
            if ((Get-Process -Id $window.Current.ProcessId -ErrorAction SilentlyContinue).Name -notmatch 'msedge|chrome|firefox') { continue }
            $seen += $window.Current.Name
            foreach ($edit in $window.FindAll($Scope::Descendants, (New-Object System.Windows.Automation.PropertyCondition($AE::ControlTypeProperty, [System.Windows.Automation.ControlType]::Edit)))) {
                try {
                    $value = $edit.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).Current.Value
                    if ($value -like '*faifo.app/support*') { Log "Browser address: $value"; return }
                } catch {}
            }
        }
        throw "no browser shows the support address; browser windows: $($seen -join ' / ')"
    }

    if (!$Bare) {
        Focus-App
        Step 'view the diff' {
            Keys '^+g' 3
            Click (Require -Name 'notes.txt*' -Type 'TreeItem')
            Start-Sleep -Seconds 5
        }
        Step 'stage and commit' {
            Click (Require -Name 'notes.txt*' -Type 'TreeItem') -Right
            Click (Require -Name 'Stage File' -Type 'MenuItem')
            Start-Sleep -Seconds 3
            Click (Require -Id '*gitCommitMessage')
            Keys 'Reviewer commit' 2
            Click (Require -Id '*gitCommitButton')
            Start-Sleep -Seconds 5
            $subject = git -C $project log -1 --format=%s
            Log "Last commit: $subject"
            if ($subject -ne 'Reviewer commit') { throw 'no new commit' }
        }
    }

    if (Get-Process FaifoCode -ErrorAction SilentlyContinue) { Log 'The app is still running' }
    else { Log 'FAIL the app is not running at the end'; $script:failed++ }
} finally {
    Get-Process FaifoCode, faifoengine, faifoctl -ErrorAction SilentlyContinue |
        Stop-Process -Force -ErrorAction SilentlyContinue
    foreach ($folder in $hidden) { Rename-Item "$folder.hidden" $folder }
    Uninstall-TestMsix $test
    Log "Failed steps: $script:failed"
}
exit $script:failed
