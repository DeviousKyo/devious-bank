# Builds DeviousBank.3dsx with devkitARM.
# GNU make can't handle the space in "Devious Bank", so this maps the project to a
# temporary drive letter, builds there, and removes the mapping afterwards.
# Usage:  .\build.ps1                (build the 3DS .3dsx)
#         .\build.ps1 cia            (3DS .3dsx + .cia)
#         .\build.ps1 clean          (clean the 3DS build)
#         .\build.ps1 switch         (build the Switch .nro, in switch/)
#         .\build.ps1 switch-clean   (clean the Switch build)
param([string]$Target = "")

$dir = ""
if ($Target -eq "switch") { $dir = "/switch"; $Target = "" }
elseif ($Target -eq "switch-clean") { $dir = "/switch"; $Target = "clean" }

$bash = "C:\devkitPro\msys2\usr\bin\bash.exe"
$used = (Get-PSDrive -PSProvider FileSystem).Name
$letter = @('W','V','U','T','S','R','Q','P') | Where-Object { $used -notcontains $_ } | Select-Object -First 1
if (-not $letter) { Write-Error "No free drive letter for subst"; exit 1 }

subst "${letter}:" $PSScriptRoot
try {
    # msys can fail to start ("add_item ... failed, errno 1", exit 256) while another program
    # (e.g. an editor's git integration) is starting devkitPro's git at the same moment.
    # It's harmless: wait a moment and try again.
    for ($attempt = 1; $attempt -le 5; $attempt++) {
        & $bash -lc "export DEVKITPRO=/opt/devkitpro DEVKITARM=/opt/devkitpro/devkitARM; cd /$($letter.ToLower())$dir && make -j8 $Target"
        $code = $LASTEXITCODE
        if ($code -ne 256) { break }
        Write-Host "Build shell failed to start (msys); retrying ($attempt/5)..."
        Start-Sleep -Seconds 2
    }
}
finally {
    subst "${letter}:" /D
}
exit $code
