# Installs the MSIX of a full CI run on its throwaway runner and checks that the installed app
# works: the main window appears and stays, the app starts the bundled FaifoEngine, and Settings >
# Providers shows what the engine answered. The package is signed with a certificate made here,
# whose key cannot be exported and never leaves the runner. No sign-in, no agent, no quota.
# Called by .github/workflows/os-suite.yml with Windows PowerShell 5.1; keep this file ASCII.
param(
    [Parameter(Mandatory)][string]$PackageDirectory,
    [Parameter(Mandatory)][string]$Evidence
)
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true') {
    throw 'This script installs a test certificate and package; it runs only on a CI runner.'
}

Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Windows.Forms, System.Drawing,
    System.IO.Compression.FileSystem
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class Win {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int command);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint id);
  [DllImport("user32.dll")] public static extern void keybd_event(byte key, byte scan, uint flags, IntPtr extra);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint x, uint y, uint data, IntPtr extra);
  [DllImport("kernel32.dll")] public static extern IntPtr GetConsoleWindow();
}
'@
[void][Win]::SetProcessDPIAware()
$AE = [System.Windows.Automation.AutomationElement]
$Scope = [System.Windows.Automation.TreeScope]
$All = [System.Windows.Automation.Condition]::TrueCondition

New-Item -ItemType Directory -Force $Evidence | Out-Null
$Evidence = (Resolve-Path $Evidence).Path

function Log([string]$text) {
    Write-Host $text
    Add-Content "$Evidence\log.txt" $text -Encoding UTF8
}

# Throws when the image cannot be taken or written: a passing run must have its screenshots.
function Shot([string]$name) {
    $area = [System.Windows.Forms.SystemInformation]::VirtualScreen
    $bitmap = New-Object System.Drawing.Bitmap $area.Width, $area.Height
    try {
        $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
        try { $graphics.CopyFromScreen($area.Location, [System.Drawing.Point]::Empty, $area.Size) }
        finally { $graphics.Dispose() }
        $bitmap.Save("$Evidence\$name.png", [System.Drawing.Imaging.ImageFormat]::Png)
    } finally { $bitmap.Dispose() }
}

function App-Processes { @(Get-Process FaifoCode -ErrorAction SilentlyContinue) }

function App-Windows {
    $ids = @(App-Processes | ForEach-Object Id)
    foreach ($window in $AE::RootElement.FindAll($Scope::Children, $All)) {
        if ($ids -contains $window.Current.ProcessId) { $window }
    }
}

# The names of everything the app shows.
function App-Texts {
    foreach ($window in App-Windows) {
        foreach ($element in @($window) + @($window.FindAll($Scope::Descendants, $All))) {
            try {
                $current = $element.Current
                if ($current.Name -and !$current.IsOffscreen) {
                    "$($current.ControlType.ProgrammaticName -replace 'ControlType.') | $($current.Name)"
                }
            } catch {}
        }
    }
}

# Keystrokes reach whatever is in front, so the app must be.
function Focus-App {
    $process = App-Processes | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
    if (!$process) { throw 'FaifoCode has no window' }
    for ($attempt = 1; $attempt -le 3; $attempt++) {
        Get-Process wsl -ErrorAction SilentlyContinue | Stop-Process -Force
        $id = [uint32]0
        [void][Win]::GetWindowThreadProcessId([Win]::GetForegroundWindow(), [ref]$id)
        if ((App-Processes | ForEach-Object Id) -contains $id) { return }
        # An Alt tap lets this process hand over the foreground.
        [Win]::keybd_event(0x12, 0, 0, [IntPtr]::Zero)
        [Win]::keybd_event(0x12, 0, 2, [IntPtr]::Zero)
        [void][Win]::ShowWindow($process.MainWindowHandle, 3)
        [void][Win]::SetForegroundWindow($process.MainWindowHandle)
        Start-Sleep -Seconds 1
        # A click on the empty title band activates the window as a person would.
        $width = [System.Windows.Forms.SystemInformation]::VirtualScreen.Width
        [void][Win]::SetCursorPos([int]($width / 2), 20)
        [Win]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero)
        [Win]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
        Start-Sleep -Seconds 1
    }
    throw 'FaifoCode could not be given the keyboard'
}

# True once the main window is up: its menu bar, not merely any window, so an error box for a
# missing DLL does not count.
function Has-Main-Window {
    $menu = New-Object System.Windows.Automation.AndCondition(
        (New-Object System.Windows.Automation.PropertyCondition($AE::NameProperty, 'View')),
        (New-Object System.Windows.Automation.PropertyCondition(
            $AE::ControlTypeProperty, [System.Windows.Automation.ControlType]::MenuItem)))
    foreach ($window in App-Windows) {
        if ($window.FindFirst($Scope::Descendants, $menu)) { return $true }
    }
    return $false
}

function Wait-Until([string]$what, [int]$seconds, [scriptblock]$test) {
    $until = (Get-Date).AddSeconds($seconds)
    while ($true) {
        $value = & $test
        if ($value) { return $value }
        if ((Get-Date) -gt $until) { throw "no $what within $seconds s" }
        Start-Sleep -Seconds 1
    }
}

$package = $null
$certificate = $null
$identity = $null
$failure = $null
$certificateFile = Join-Path $env:RUNNER_TEMP 'msix-smoke.cer'
$signed = Join-Path $env:RUNNER_TEMP 'msix-smoke-signed.msix'
try {
    $os = Get-CimInstance Win32_OperatingSystem
    Log "Windows: $($os.Caption) $($os.Version) $($os.OSArchitecture)"

    # A process left from earlier would answer in place of the installed one.
    $left = @(Get-Process FaifoCode, faifoengine, faifoctl -ErrorAction SilentlyContinue)
    if ($left) { throw "already running before the test: $($left.Name -join ', ')" }

    $files = @(Get-ChildItem $PackageDirectory -Filter *.msix)
    if ($files.Count -ne 1) { throw "expected one .msix in $PackageDirectory, found $($files.Count)" }
    $msix = $files[0].FullName
    $hash = (Get-FileHash $msix -Algorithm SHA256).Hash.ToLowerInvariant()
    "$hash  $($files[0].Name)" | Set-Content "$Evidence\msix-sha256.txt" -Encoding ASCII
    Log "Package: $($files[0].Name), $($files[0].Length) bytes, SHA-256 $hash"

    $zip = [IO.Compression.ZipFile]::OpenRead($msix)
    try {
        $reader = New-Object IO.StreamReader($zip.GetEntry('AppxManifest.xml').Open())
        [xml]$manifest = $reader.ReadToEnd()
        $reader.Dispose()
    } finally { $zip.Dispose() }
    $identity = $manifest.Package.Identity.Name
    if (Get-AppxPackage -Name $identity) { throw "$identity is already installed" }

    $certificate = New-SelfSignedCertificate -Type Custom `
        -Subject $manifest.Package.Identity.Publisher -KeyUsage DigitalSignature `
        -KeyExportPolicy NonExportable -CertStoreLocation Cert:\CurrentUser\My `
        -NotAfter (Get-Date).AddDays(1) `
        -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
    # The public half only: Windows installs a package whose signer it trusts.
    Export-Certificate -Cert $certificate -FilePath $certificateFile | Out-Null
    Import-Certificate -FilePath $certificateFile -CertStoreLocation Cert:\LocalMachine\TrustedPeople |
        Out-Null
    $kit = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Directory -Filter '10.*' |
        Sort-Object { [version]$_.Name } | Select-Object -Last 1
    Copy-Item $msix $signed
    & "$($kit.FullName)\x64\signtool.exe" sign /fd SHA256 /sha1 $certificate.Thumbprint $signed
    if ($LASTEXITCODE -ne 0) { throw 'signtool could not sign the package' }

    try { Add-AppxPackage -Path $signed }
    catch {
        Get-AppPackageLog | Select-Object -First 40 | ForEach-Object { Log "Appx log: $($_.Message)" }
        throw "the package did not install: $($_.Exception.Message)"
    }
    $package = Get-AppxPackage -Name $identity
    if (!$package) { throw 'the package did not install' }
    $qt = (Get-Item (Join-Path $package.InstallLocation 'bin\Qt6Core.dll')).VersionInfo.ProductVersion
    Log "Installed: $($package.PackageFullName)"
    Log "Package version: $($package.Version), Qt in the package: $qt"

    # A fresh Windows 11 runner can sit on the privacy screen of first sign-in.
    $setup = @(Get-Process WWAHost, UserOOBEBroker, CloudExperienceHostBroker, msoobe -ErrorAction SilentlyContinue)
    if ($setup) {
        Log "Closing first sign-in screens: $($setup.Name -join ', ')"
        $setup | Stop-Process -Force -ErrorAction SilentlyContinue
        Start-Sleep -Seconds 5
    }
    # The runner's agent calls wsl now and then; an outdated WSL opens an updater over the app.
    Get-Process wsl -ErrorAction SilentlyContinue | Stop-Process -Force
    [void][Win]::ShowWindow([Win]::GetConsoleWindow(), 6)

    Start-Process "shell:AppsFolder\$($package.PackageFamilyName)!FaifoCode"
    $app = Wait-Until 'FaifoCode process' 60 { App-Processes | Select-Object -First 1 }
    Wait-Until 'main window' 120 {
        if (!(Get-Process -Id $app.Id -ErrorAction SilentlyContinue)) {
            throw 'the app exited before it showed its main window'
        }
        Has-Main-Window
    } | Out-Null
    Log "Main window is up (process $($app.Id))"
    Start-Sleep -Seconds 30
    if (!(Get-Process -Id $app.Id -ErrorAction SilentlyContinue)) {
        throw 'the app exited within 30 s of showing its window'
    }
    if (!(Has-Main-Window)) { throw 'the main window is gone' }
    Shot '01-main-window'
    # Which graphics path drew it: a hosted runner has no GPU, so Direct3D runs on the CPU.
    $graphics = @((Get-Process -Id $app.Id).Modules |
        Where-Object { $_.ModuleName -match '^(d3d|dxgi|d2d|opengl)|warp' } | ForEach-Object ModuleName)
    Log "Graphics modules loaded: $($graphics -join ', ')"

    $engine = Wait-Until 'faifoengine process' 60 {
        Get-CimInstance Win32_Process -Filter "Name='faifoengine.exe'" | Select-Object -First 1
    }
    Log "FaifoEngine: process $($engine.ProcessId), parent $($engine.ParentProcessId)"
    if (!"$($engine.ExecutablePath)".StartsWith($package.InstallLocation, 'OrdinalIgnoreCase')) {
        throw "FaifoEngine does not run from the package: $($engine.ExecutablePath)"
    }
    if ($engine.ParentProcessId -ne $app.Id) { throw 'the app did not start FaifoEngine' }

    # faifoctl never starts an engine for "status", so an answer comes from the one above.
    $faifoctl = Join-Path $env:LOCALAPPDATA 'Microsoft\WindowsApps\faifoctl.exe'
    Wait-Until 'faifoctl execution alias' 30 { Test-Path $faifoctl } | Out-Null
    & $faifoctl --timeout 60 status | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "faifoctl status failed with exit code $LASTEXITCODE" }
    Log 'faifoctl status: FaifoEngine answered'

    # Only the engine can fill Settings > Providers, so a summary there shows the app is connected.
    Focus-App
    [System.Windows.Forms.SendKeys]::SendWait('^,')
    $providers = Wait-Until 'Providers entry in Settings' 30 {
        foreach ($window in App-Windows) {
            $window.FindFirst($Scope::Descendants,
                (New-Object System.Windows.Automation.PropertyCondition($AE::NameProperty, 'Providers')))
        }
    }
    Focus-App
    $box = $providers.Current.BoundingRectangle
    [void][Win]::SetCursorPos([int]($box.X + $box.Width / 2), [int]($box.Y + $box.Height / 2))
    Start-Sleep -Milliseconds 300
    [Win]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero)
    [Win]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
    # The summary lines of SettingsProvidersPage, only those it shows once FaifoEngine has
    # answered. Change them there and here together.
    $summary = Wait-Until 'provider summary from FaifoEngine' 120 {
        $texts = @(App-Texts)
        $bad = $texts | Where-Object { $_ -match 'could not be checked|FaifoEngine is not available' } |
            Select-Object -First 1
        if ($bad) { throw "Settings > Providers: $bad" }
        $texts | Where-Object { $_ -match 'providers? needs? attention|providers are ready|No agents are installed yet' } |
            Select-Object -First 1
    }
    Log "Settings > Providers: $summary"
    Shot '02-settings-providers'
    if (!(Get-Process -Id $app.Id -ErrorAction SilentlyContinue)) { throw 'the app exited' }
} catch {
    $failure = $_.Exception.Message
    Log "FAIL: $failure"
    try { Shot '99-failure' } catch { Log "No failure screenshot: $($_.Exception.Message)" }
    try { App-Texts | Set-Content "$Evidence\99-failure.txt" -Encoding UTF8 } catch {}
    Get-WinEvent -FilterHashtable @{ LogName = 'Application'; Id = 1000, 1001, 1026 } -MaxEvents 40 -ErrorAction SilentlyContinue |
        Where-Object { $_.Message -match 'faifo' } |
        ForEach-Object { Log "Application event $($_.Id): $($_.Message)" }
} finally {
    Get-Process FaifoCode, faifoengine, faifoctl -ErrorAction SilentlyContinue |
        Stop-Process -Force -ErrorAction SilentlyContinue
    # The engine's own log: build, relay and command lifecycle, never conversation text.
    Get-ChildItem $env:LOCALAPPDATA, $env:APPDATA -Recurse -Filter daemon.log -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -match 'faifo' } | Select-Object -First 1 |
        Copy-Item -Destination "$Evidence\daemon.log"
    if ($package) { Remove-AppxPackage -Package $package.PackageFullName -ErrorAction Continue }
    # Only the certificate made above, by its thumbprint.
    if ($certificate) {
        Remove-Item "Cert:\LocalMachine\TrustedPeople\$($certificate.Thumbprint)" -ErrorAction Continue
        Remove-Item "Cert:\CurrentUser\My\$($certificate.Thumbprint)" -DeleteKey -ErrorAction Continue
    }
    Remove-Item $certificateFile, $signed -Force -ErrorAction SilentlyContinue
}
if ($failure) {
    Write-Host "::error::MSIX smoke test: $failure"
    exit 1
}
Log 'PASS'
exit 0
