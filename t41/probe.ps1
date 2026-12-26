$ErrorActionPreference = 'Continue'
New-Item -ItemType Directory -Force t41-out | Out-Null
$names = 'd3dcompiler_47.dll', 'dxcompiler.dll', 'dxil.dll'

function Describe($file, $where) {
    $v = $file.VersionInfo
    $s = Get-AuthenticodeSignature $file.FullName
    [pscustomobject]@{
        where = $where
        path = $file.FullName
        version = '{0}.{1}.{2}.{3}' -f $v.FileMajorPart, $v.FileMinorPart, $v.FileBuildPart, $v.FilePrivatePart
        versionString = $v.FileVersion
        product = $v.ProductName
        description = $v.FileDescription
        bytes = $file.Length
        sha256 = (Get-FileHash $file.FullName -Algorithm SHA256).Hash
        signature = "$($s.Status): $($s.SignerCertificate.Subject)"
    }
}

function Search($root, $where) {
    if (-not (Test-Path $root)) { "missing root: $root" | Write-Host; return }
    Get-ChildItem $root -Recurse -File -ErrorAction SilentlyContinue |
        Where-Object { $names -contains $_.Name.ToLower() } |
        ForEach-Object { Describe $_ $where }
}

$kits = "${env:ProgramFiles(x86)}\Windows Kits\10"
$rows = @()
$rows += Search 'build/release/msix/stage' 'package'
$rows += Search $env:QT_ROOT_DIR 'Qt'
$rows += Search "$kits\bin" 'Windows SDK bin'
$rows += Search "$kits\Redist" 'Windows SDK Redist'
$rows += Search "$env:ProgramFiles\Microsoft Visual Studio" 'Visual Studio'
$rows += Search "$env:WINDIR\System32" 'System32'
$rows | Export-Csv -NoTypeInformation t41-out/dlls.csv
$packaged = $rows | Where-Object where -eq 'package'
'== in the package'
$packaged | Format-List | Out-String -Width 300
'== identical files on the build machine'
foreach ($p in $packaged) {
    "-- $(Split-Path $p.path -Leaf) $($p.version)"
    $rows | Where-Object { $_.where -ne 'package' -and $_.sha256 -eq $p.sha256 } |
        ForEach-Object { "   $($_.where): $($_.path)" }
}
'== every candidate'
$rows | Sort-Object { Split-Path $_.path -Leaf }, path |
    ForEach-Object { "$($_.where) | $($_.version) | $($_.sha256.Substring(0,12)) | $($_.path)" }

'== environment the build used'
Get-ChildItem env: | Where-Object Name -match 'WindowsSdk|UniversalCRT|^VCINSTALL|VCToolsRedist|^WindowsSDK' |
    ForEach-Object { "$($_.Name)=$($_.Value)" }

'== what windeployqt picks for the desktop'
$exe = Resolve-Path build/release/msix/stage/bin/FaifoCode.exe
$probe = Join-Path $env:RUNNER_TEMP 'probe'
New-Item -ItemType Directory -Force $probe | Out-Null
& "$env:QT_ROOT_DIR\bin\windeployqt.exe" --verbose 2 --dry-run --no-translations --no-compiler-runtime --dir $probe $exe *>&1 |
    Tee-Object t41-out/windeployqt.log |
    Select-String -Pattern 'd3d|dxc|dxil|Direct3D|Windows SDK'
'== programs and DLLs of the package that name them'
Get-ChildItem build/release/msix/stage -Recurse -File -Include *.exe, *.dll, *.node | ForEach-Object {
    $bytes = [IO.File]::ReadAllBytes($_.FullName)
    $narrow = [Text.Encoding]::GetEncoding(28591).GetString($bytes)
    $hits = foreach ($name in $names) {
        if ($_.Name -ieq $name) { continue }
        $stem = [regex]::Escape($name)
        $wide = [regex]::Escape(($name.ToCharArray() -join "`0") + "`0")
        if ($narrow -imatch $stem -or $narrow -imatch $wide) { $name }
    }
    if ($hits) { "$($_.Name): $($hits -join ', ')" }
}
exit 0
