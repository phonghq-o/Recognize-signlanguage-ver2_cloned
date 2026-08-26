param(
    [Parameter(Mandatory = $true, Position = 0)]
    [ValidateSet("gesture_ble", "assistive_core")]
    [string]$Profile,

    [switch]$Fresh,
    [switch]$Flash,
    [switch]$Monitor,
    [string]$Port = "COM9"
)

$ErrorActionPreference = "Stop"
$projectRoot = $PSScriptRoot

if ($Profile -eq "gesture_ble") {
    $buildName = "build-gesture-ble"
    $profileDefaults = "sdkconfig.profile.gesture_ble"
} else {
    $buildName = "build-assistive-core"
    $profileDefaults = "sdkconfig.profile.assistive_core"
}

$buildPath = Join-Path $projectRoot $buildName
$resolvedProject = [System.IO.Path]::GetFullPath($projectRoot)
$resolvedBuild = [System.IO.Path]::GetFullPath($buildPath)

if (-not $resolvedBuild.StartsWith($resolvedProject, [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing to use a build directory outside the ESP32-S3 project."
}

if ($Fresh -and (Test-Path -LiteralPath $resolvedBuild)) {
    Remove-Item -LiteralPath $resolvedBuild -Recurse -Force
}

$sdkconfigPath = Join-Path $resolvedBuild "sdkconfig"
$defaults = "sdkconfig.defaults;$profileDefaults"

Push-Location $projectRoot
try {
    & idf.py -B $buildName "-DAURA_FIRMWARE_PROFILE=$Profile" "-DSDKCONFIG=$sdkconfigPath" "-DSDKCONFIG_DEFAULTS=$defaults" build
    if ($LASTEXITCODE -ne 0) {
        throw "ESP-IDF build failed for profile '$Profile'."
    }

    if ($Flash) {
        & idf.py -B $buildName -p $Port flash
        if ($LASTEXITCODE -ne 0) {
            throw "Flashing profile '$Profile' failed on $Port."
        }
    }

    if ($Monitor) {
        & idf.py -B $buildName -p $Port monitor
        if ($LASTEXITCODE -ne 0) {
            throw "Serial monitor exited with an error on $Port."
        }
    }
} finally {
    Pop-Location
}
