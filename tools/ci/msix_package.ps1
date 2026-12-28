# Installs an unsigned MSIX on a throwaway CI runner and removes it again. The package is signed
# with a certificate made here, whose key cannot be exported and never leaves the runner.
# Dot-sourced by msix_smoke.ps1 and msix_walkthrough.ps1; keep this file ASCII.
# The caller defines Log.

function Assert-CiRunner {
    if ($env:GITHUB_ACTIONS -ne 'true') {
        throw 'This script installs a test certificate and package; it runs only on a CI runner.'
    }
}

# The one .msix of a folder, with its SHA-256 written to the evidence and its manifest read.
function Get-TestMsix([string]$PackageDirectory, [string]$Evidence) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $files = @(Get-ChildItem $PackageDirectory -Filter *.msix)
    if ($files.Count -ne 1) { throw "expected one .msix in $PackageDirectory, found $($files.Count)" }
    $hash = (Get-FileHash $files[0].FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    "$hash  $($files[0].Name)" | Set-Content "$Evidence\msix-sha256.txt" -Encoding ASCII
    Log "Package: $($files[0].Name), $($files[0].Length) bytes, SHA-256 $hash"

    $zip = [IO.Compression.ZipFile]::OpenRead($files[0].FullName)
    try {
        $reader = New-Object IO.StreamReader($zip.GetEntry('AppxManifest.xml').Open())
        [xml]$manifest = $reader.ReadToEnd()
        $reader.Dispose()
    } finally { $zip.Dispose() }
    return [pscustomobject]@{ Path = $files[0].FullName; Manifest = $manifest }
}

# Fills $State as it goes, so that Uninstall-TestMsix also cleans up after a failure half way.
function Install-TestMsix($Msix, [hashtable]$State) {
    Assert-CiRunner
    $identity = $Msix.Manifest.Package.Identity.Name
    if (Get-AppxPackage -Name $identity) { throw "$identity is already installed" }
    $State.CertificateFile = Join-Path $env:RUNNER_TEMP 'msix-test.cer'
    $State.Signed = Join-Path $env:RUNNER_TEMP 'msix-test-signed.msix'

    $State.Certificate = New-SelfSignedCertificate -Type Custom `
        -Subject $Msix.Manifest.Package.Identity.Publisher -KeyUsage DigitalSignature `
        -KeyExportPolicy NonExportable -CertStoreLocation Cert:\CurrentUser\My `
        -NotAfter (Get-Date).AddDays(1) `
        -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
    # The public half only: Windows installs a package whose signer it trusts.
    Export-Certificate -Cert $State.Certificate -FilePath $State.CertificateFile | Out-Null
    Import-Certificate -FilePath $State.CertificateFile `
        -CertStoreLocation Cert:\LocalMachine\TrustedPeople | Out-Null
    $kit = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Directory -Filter '10.*' |
        Sort-Object { [version]$_.Name } | Select-Object -Last 1
    Copy-Item $Msix.Path $State.Signed
    & "$($kit.FullName)\x64\signtool.exe" sign /fd SHA256 /sha1 $State.Certificate.Thumbprint $State.Signed |
        Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'signtool could not sign the package' }

    try { Add-AppxPackage -Path $State.Signed }
    catch {
        Get-AppPackageLog | Select-Object -First 40 | ForEach-Object { Log "Appx log: $($_.Message)" }
        throw "the package did not install: $($_.Exception.Message)"
    }
    $State.Package = Get-AppxPackage -Name $identity
    if (!$State.Package) { throw 'the package did not install' }
}

function Uninstall-TestMsix([hashtable]$State) {
    if ($State.Package) {
        Remove-AppxPackage -Package $State.Package.PackageFullName -ErrorAction Continue
    }
    # Only the certificate made above, by its thumbprint.
    if ($State.Certificate) {
        $print = $State.Certificate.Thumbprint
        Remove-Item "Cert:\LocalMachine\TrustedPeople\$print" -ErrorAction Continue
        Remove-Item "Cert:\CurrentUser\My\$print" -DeleteKey -ErrorAction Continue
    }
    foreach ($file in $State.CertificateFile, $State.Signed) {
        if ($file) { Remove-Item $file -Force -ErrorAction SilentlyContinue }
    }
}

# A fresh Windows 11 runner can sit on the privacy screen of first sign-in.
function Close-FirstSignInScreens {
    $setup = @(Get-Process WWAHost, UserOOBEBroker, CloudExperienceHostBroker, msoobe -ErrorAction SilentlyContinue)
    if ($setup) {
        Log "Closing first sign-in screens: $($setup.Name -join ', ')"
        $setup | Stop-Process -Force -ErrorAction SilentlyContinue
        Start-Sleep -Seconds 5
    }
}
