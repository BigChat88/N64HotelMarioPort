param(
    [int]$Seconds = 40,
    [string]$Ares = "D:\Retrogames\ares-v148\ares.exe"
)
# Run build/n64/HotelMario.z64 in ares for a while, print the port's log (ISViewer, on ares's stdout), close it.
# Pictures: build the ROM with N64_SHOTS='20,40' and turn the log into PNGs with tools/n64/log_shots.py.
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$rom = Join-Path $root "build\n64\HotelMario.z64"
$log = Join-Path $root "build\n64\ares_out.log"
$err = Join-Path $root "build\n64\ares_err.log"
$p = Start-Process -FilePath $Ares -ArgumentList @("--system", "`"Nintendo 64`"", "--no-file-prompt", "`"$rom`"") `
    -RedirectStandardOutput $log -RedirectStandardError $err -PassThru
$p.WaitForExit($Seconds * 1000) | Out-Null
if (-not $p.HasExited) { Stop-Process -Id $p.Id }
Get-Content $log | Where-Object { $_ -notmatch "^(OpenGL|Vulkan|Loaded)" }
