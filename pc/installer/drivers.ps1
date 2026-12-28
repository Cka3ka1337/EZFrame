# SPDX-License-Identifier: Unlicense
# drivers.ps1 -Folder ПАПКА [-Names picohands,picomask] [-Off] : подключить драйверы EZFrame из этой папки к SteamVR или
# отключить. Прежние копии тех же драйверов заменяет, их настройки, модели и звуки переносит. Код: 0 готово, 2 нет
# SteamVR, 3 она запущена, 4 список драйверов не записался. Запускает установщик, но можно и руками.
#
# Список драйверов (openvrpaths.vrpath) меняется напрямую, прежний остаётся рядом с окончанием .before-ezframe. Утилита
# SteamVR vrpathreg для этого не годится: путь с русскими буквами она пишет не в той кодировке и портит весь файл.
param([Parameter(Mandatory)][string]$Folder, [string]$Names = 'picohands,picomask', [switch]$Off)
$ErrorActionPreference = 'Stop'
$file = $env:VR_PATHREG_OVERRIDE
if (-not $file) { $file = Join-Path $env:LOCALAPPDATA 'openvr\openvrpaths.vrpath' }
if (-not (Test-Path -LiteralPath $file)) { Write-Output 'SteamVR не найдена'; exit 2 }
$paths = [IO.File]::ReadAllText($file) | ConvertFrom-Json
if (-not (@($paths.runtime) | Where-Object { $_ -and (Test-Path -LiteralPath (Join-Path $_ 'bin\win64\vrserver.exe')) })) {
    Write-Output 'SteamVR не найдена'; exit 2
}
if (Get-Process vrserver, vrmonitor -ErrorAction SilentlyContinue) { Write-Output 'SteamVR запущена'; exit 3 }

$drivers = @(@($paths.external_drivers) | Where-Object { $_ })
foreach ($name in $Names.Split(',')) {
    $ours = Join-Path $Folder $name
    $keep = @()
    foreach ($old in $drivers) {
        if ($old.TrimEnd('\') -eq $ours) { continue }
        $manifest = Join-Path $old 'driver.vrdrivermanifest'
        $same = -not $Off -and (Test-Path -LiteralPath $manifest) -and
            ([IO.File]::ReadAllText($manifest) | ConvertFrom-Json).name -eq $name
        if (-not $same) { $keep += $old; continue }
        foreach ($part in 'settings', 'rendermodels', 'sound') {
            $from = Join-Path $old "resources\$part"
            if (Test-Path -LiteralPath $from) {
                New-Item -ItemType Directory -Force (Join-Path $ours 'resources') | Out-Null
                Copy-Item -LiteralPath $from -Destination (Join-Path $ours 'resources') -Recurse -Force
            }
        }
        Write-Output "$name`: заменена копия $old"
    }
    $drivers = @(if ($Off) { $keep } else { $keep + $ours })
}
$paths | Add-Member -NotePropertyName external_drivers -NotePropertyValue $drivers -Force
$text = $paths | ConvertTo-Json -Depth 9
try {
    if (-not (Test-Path -LiteralPath "$file.before-ezframe")) { Copy-Item -LiteralPath $file "$file.before-ezframe" }
    [IO.File]::WriteAllText("$file.new", $text)   # UTF-8 без метки, как пишет сама SteamVR
    if ("$(@(([IO.File]::ReadAllText("$file.new") | ConvertFrom-Json).external_drivers))" -ne "$drivers") { throw 'список не сошёлся' }
    Move-Item -LiteralPath "$file.new" $file -Force
} catch { Write-Output "не записалось: $_"; exit 4 }
Write-Output "драйверов в SteamVR: $($drivers.Count)"
exit 0
