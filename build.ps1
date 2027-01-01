# Runs the tests, builds the loader, and signs the package with a local test certificate.
# Run on Windows, with Visual Studio (UWP C++ workload), the Windows SDK and CMake.
param(
    [string]$Generator = "Visual Studio 17 2022",
    [string]$Configuration = "Release"
)
$ErrorActionPreference = "Stop"
$root = $PSScriptRoot

function Invoke-Checked {
    param([string]$Program, [string[]]$ProgramArguments)
    & $Program @ProgramArguments
    if ($LASTEXITCODE -ne 0) { throw "$Program failed (code $LASTEXITCODE)" }
}

$testBuild = Join-Path $root "build\tests"
Invoke-Checked cmake @("-S", (Join-Path $root "tests"), "-B", $testBuild, "-G", $Generator, "-A", "x64")
Invoke-Checked cmake @("--build", $testBuild, "--config", "Release")
Invoke-Checked (Join-Path $testBuild "Release\test_relay.exe") @()   # a faulty relay stops the build
Invoke-Checked (Join-Path $testBuild "Release\test_storage.exe") @()
Invoke-Checked (Join-Path $testBuild "Release\test_update.exe") @()

# The loader's ZIP reader: compressible, random, empty and barely compressible files, at three compression levels.
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zipTest = Join-Path $root "build\zip_test"
if (Test-Path $zipTest) { Remove-Item $zipTest -Recurse -Force }
New-Item (Join-Path $zipTest "source\sub folder\empty") -ItemType Directory -Force | Out-Null
$source = Join-Path $zipTest "source"
$randomBytes = New-Object byte[] 300000
(New-Object Random 42).NextBytes($randomBytes)
[IO.File]::WriteAllBytes((Join-Path $source "random.bin"), $randomBytes)
[IO.File]::WriteAllBytes((Join-Path $source "empty.txt"), (New-Object byte[] 0))
[IO.File]::WriteAllBytes((Join-Path $source "zeros.bin"), (New-Object byte[] 5000000))
[IO.File]::WriteAllText((Join-Path $source "sub folder\short.txt"), "abc")
Copy-Item (Join-Path $testBuild "Release\test_relay.exe") (Join-Path $source "sub folder\test_relay.exe")
Get-ChildItem (Join-Path $root "src") -Filter *.cpp | Copy-Item -Destination $source
foreach ($level in "Optimal", "Fastest", "NoCompression") {
    $archive = Join-Path $zipTest "$level.zip"
    $target = Join-Path $zipTest $level
    [IO.Compression.ZipFile]::CreateFromDirectory($source, $archive, [IO.Compression.CompressionLevel]$level, $false)
    Invoke-Checked (Join-Path $testBuild "Release\test_zip.exe") @($archive, $target)
    $files = @(Get-ChildItem $source -Recurse -File)
    foreach ($file in $files) {
        $copy = $target + $file.FullName.Substring($source.Length)
        if ((Get-FileHash $file.FullName).Hash -ne (Get-FileHash $copy).Hash) { throw "ZIP ${level}: $($file.Name) differs" }
    }
    Write-Host "ZIP ${level}: $($files.Count) identical files"
}

$loaderBuild = Join-Path $root "build\loader"
Invoke-Checked cmake @("-S", $root, "-B", $loaderBuild, "-G", $Generator, "-A", "x64",
    "-DCMAKE_SYSTEM_NAME=WindowsStore", "-DCMAKE_SYSTEM_VERSION=10.0")
$signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.*\x64\signtool.exe" |
    Sort-Object { [version]$_.Directory.Parent.Name } | Select-Object -Last 1
if (-not $signtool) { throw "signtool.exe not found: install the Windows SDK" }

$application = "PokeMMO-XUWP"
$packages = Join-Path $loaderBuild "packages\$application"
if (Test-Path $packages) { Remove-Item $packages -Recurse -Force }
Invoke-Checked cmake @("--build", $loaderBuild, "--config", $Configuration, "--target", $application, "--",
    "/p:GenerateAppxPackageOnBuild=true", "/p:AppxBundle=Never", "/p:UapAppxPackageBuildMode=SideloadOnly",
    "/p:AppxPackageSigningEnabled=false", "/p:AppxPackageDir=$packages/")

$package = Get-ChildItem $packages -Recurse -Include *.msix, *.appx |
    Where-Object { $_.FullName -notmatch '\\Dependencies\\' } | Select-Object -First 1
if (-not $package) { throw "No package produced in $packages" }

$subject = "CN=$application"
$certificate = Get-ChildItem Cert:\CurrentUser\My |
    Where-Object { $_.Subject -eq $subject -and $_.HasPrivateKey -and $_.NotAfter -gt (Get-Date) } | Select-Object -First 1
if (-not $certificate) {
    $certificate = New-SelfSignedCertificate -Type Custom -Subject $subject -KeyUsage DigitalSignature `
        -FriendlyName "$application (test)" -CertStoreLocation Cert:\CurrentUser\My `
        -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3", "2.5.29.19={text}")
}

$outputFolder = Join-Path $root "dist\$application"
New-Item $outputFolder -ItemType Directory -Force | Out-Null
$final = Join-Path $outputFolder ($application + $package.Extension)
Copy-Item $package.FullName $final -Force
Invoke-Checked $signtool.FullName @("sign", "/fd", "SHA256", "/sha1", $certificate.Thumbprint, $final)
Export-Certificate -Cert $certificate -FilePath (Join-Path $outputFolder "$application.cer") | Out-Null
Get-ChildItem $packages -Recurse -Include *.appx, *.msix |
    Where-Object { $_.FullName -match '\\Dependencies\\x64\\' } | Copy-Item -Destination $outputFolder -Force
Write-Host "Ready: $outputFolder"
