# Read-only upstream check. No upstream projects, build scripts, or assets are installed.
$ErrorActionPreference = 'Stop'
$root = Join-Path $env:RUNNER_TEMP 'e0'
function Get-CheckedSource([string]$repository, [string]$commit, [string]$folder, [hashtable]$blobs) {
    foreach ($path in $blobs.Keys) {
        $local = Join-Path $root $folder $path
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($local))
        Invoke-WebRequest -Uri "https://raw.githubusercontent.com/$repository/$commit/$path" -OutFile $local -MaximumRetryCount 2 -RetryIntervalSec 2
        $actual = git hash-object --no-filters -- "$local"
        if ($LASTEXITCODE -or $actual -ne $blobs[$path]) { throw "Unverified $repository/$path" }
        Write-Host "Verified $repository $path $actual"
    }
}
Get-CheckedSource 'wynter-yaxley/atrium-desktop' '8fda9ca385d057d7ec5875beffcb4621e05ae43d' 'atrium' @{
    'LICENSE' = '17daab204faeafb45e6898bdaea343b18b82d1c3'
    'native/core/bar_edge.h' = '86bcccf852aa4080b263c29b1c9020ff40c98b14'
    'native/core/design_tokens.h' = '3c9e54f2dadc2fd4ac6d9ffb73666b3a4e80fc36'
    'native/core/icon_image.h' = 'a1941bbd2b6a825d83be1c96da0fd970abc8d2fc'
    'native/core/motion.h' = '1a2aa3f4f2cb20a9fd3ea112a9e5fb2bee276097'
    'native/core/render/capture_policy.h' = '26d837124d52cd4a74186ca4d45148ab086b9309'
    'native/core/render/panel_capture_bounds.h' = '4a29eef5dfd06798d9201026ff951aab06126979'
    'native/core/shell/app_icon_cache.h' = '48f5501bbdc72df4fa509b4a556cce7d4bcbef0e'
    'native/core/ui/list_scroll.h' = '81c9bed53f26abf508862bf967fd990071d43cd5'
    'native/core/ui/touch_gestures.h' = '89dd6fc257306f224f38108947eaee161a26de7a'
}
Get-CheckedSource 'HloongDev/Lumedesktop' '1883ecf9f3d69cd0bcfb52edbc2312d6b21b1d6f' 'lume' @{
    'LICENSE' = '1468d07c88d6a48dae9360ed0094955b54370224'
    'native-rebuild/core/dynamic_island/island_shape.h' = '2fe3f2a7b1325f32b61722f7c4630b7e17aea6f0'
    'native-rebuild/core/widget/snap_geometry.h' = 'd6677c5951e2792e78dfb69426f869590227ad6e'
    'native-rebuild/platform/windows/dock/dock_spring.h' = '5c13cd3ee7f418d5f68223e6d1f30812db87654d'
}
Get-CheckedSource 'eythaann/Seelen-UI' '63c14f89965861fda4fc0b813757e6740df0c0de' 'seelen' @{
    'LICENSE' = '0ad25db4bd1d86c452db3f9602ccdbe172438f52'
    'libs/positioning/src/rect.rs' = '7df72394f266ee01a308ea65d2f0eb149e32c493'
}
