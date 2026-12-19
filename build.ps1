# ESP32-S3-Nano project build script (ASCII only: PS5.1 misparses UTF-8 no-BOM Chinese comments)
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 [set-target|build|flash COMx|monitor COMx|flashmon COMx]
param([string]$Action = "build", [string]$Port = "")

$idfTools = "$env:USERPROFILE\.espressif\tools"
$py = "$env:USERPROFILE\.espressif\python_env\idf6.1_py3.11_env\Scripts\python.exe"

# MSYS vars inherited from Git Bash make idf.py refuse to run
'MSYSTEM','MSYSTEM_CARCH','MSYSTEM_CHOST','MSYSTEM_PREFIX',
'MINGW_CHOST','MINGW_PREFIX','MINGW_PACKAGE_PREFIX' | ForEach-Object {
    Remove-Item "Env:$_" -ErrorAction SilentlyContinue
}

$env:IDF_PATH = 'C:\esp\v6.1.1\esp-idf'
$env:IDF_PYTHON_ENV_PATH = "$env:USERPROFILE\.espressif\python_env\idf6.1_py3.11_env"
$env:ESP_IDF_VERSION = '6.1'
$env:ESP_ROM_ELF_DIR = "$idfTools\esp-rom-elfs\20260528"
$env:PATH = "$idfTools\cmake\4.0.3\bin;$idfTools\ninja\1.12.1;$idfTools\ccache\4.12.1;$idfTools\xtensa-esp-elf\esp-15.2.0_20251204\xtensa-esp-elf\bin;$env:PATH"

$_cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
Write-Host "[build.ps1] cmake=$_cmake"

Set-Location $PSScriptRoot
switch ($Action) {
    "set-target" { & $py "$env:IDF_PATH\tools\idf.py" set-target esp32s3 }
    "build"      { & $py "$env:IDF_PATH\tools\idf.py" build }
    "flash"      { & $py "$env:IDF_PATH\tools\idf.py" -p $Port flash }
    "monitor"    { & $py "$env:IDF_PATH\tools\idf.py" -p $Port monitor }
    "flashmon"   { & $py "$env:IDF_PATH\tools\idf.py" -p $Port flash monitor }
    default      { & $py "$env:IDF_PATH\tools\idf.py" build }
}
exit $LASTEXITCODE
