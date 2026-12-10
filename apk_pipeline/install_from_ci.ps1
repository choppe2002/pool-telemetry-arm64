# apk_pipeline/install_from_ci.ps1
# Windows PowerShell 5.1 | Install signed CI APK bundle & push offsets.json via ADB
param(
    [string]$DistDir = ".",
    [string]$Package = "com.miniclip.eightballpool",
    [string]$Serial = ""
)

$ErrorActionPreference = "Stop"

$adbArgs = @()
if ($Serial -ne "") {
    $adbArgs += @("-s", $Serial)
}

$devices = & adb devices
if (-not ($devices -match "\tdevice$")) {
    throw "No online ADB device found. Check USB debugging and run 'adb devices'."
}

$apks = Get-ChildItem -Path $DistDir -Filter "*_signed.apk" | Sort-Object Name
if ($apks.Count -eq 0) {
    throw "No *_signed.apk files found in '$DistDir'."
}

Write-Host "Uninstalling existing $Package (ignoring if absent)..."
& adb @adbArgs uninstall $Package | Out-Null

$apkPaths = $apks | ForEach-Object { $_.FullName }
if ($apkPaths.Count -eq 1) {
    Write-Host "Installing $($apks[0].Name)..."
    & adb @adbArgs install -r $apkPaths[0]
} else {
    Write-Host "Installing split bundle: $(($apks | ForEach-Object Name) -join ', ')..."
    & adb @adbArgs install-multiple -r @apkPaths
}
if ($LASTEXITCODE -ne 0) {
    throw "ADB install failed with exit code $LASTEXITCODE"
}

$offsetsPath = Join-Path $DistDir "offsets.json"
if (Test-Path $offsetsPath) {
    $remoteDir = "/sdcard/Android/data/$Package/files"
    & adb @adbArgs shell "mkdir -p $remoteDir"
    & adb @adbArgs push $offsetsPath "$remoteDir/offsets.json"
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to push offsets.json"
    }
}

Write-Host "Done. Installed $Package and synced offsets.json."
