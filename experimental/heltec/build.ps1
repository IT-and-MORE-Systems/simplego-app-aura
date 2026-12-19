param([switch]$Benchmark,[switch]$BandBenchmark,[switch]$ReceptionPlan)
$ErrorActionPreference = 'Stop'
$env:IDF_PATH='D:\SimpleGo\esp-idf\v6.1.1'
$env:IDF_TOOLS_PATH='D:\SimpleGo\espressif'
$env:PYTHONDONTWRITEBYTECODE="1"
$env:IDF_COMPONENT_MANAGER='0'
$env:IDF_CCACHE_ENABLE='0'
$env:CCACHE_DISABLE='1'
$env:GIT_OPTIONAL_LOCKS='0'
$env:GIT_TERMINAL_PROMPT='0'
$env:GIT_NO_LAZY_FETCH='1'
$env:IDF_SKIP_CHECK_SUBMODULES='1'
$env:IDF_PYTHON_ENV_PATH="$env:IDF_TOOLS_PATH\python_env\idf6.1_py3.13_env"
$tools="$env:IDF_TOOLS_PATH\tools"
$env:ESP_ROM_ELF_DIR="$tools\esp-rom-elfs\20260528"
$env:PATH="$env:IDF_PYTHON_ENV_PATH\Scripts;$PSScriptRoot\..\xt\xtensa-esp-elf\bin;$tools\cmake\4.0.3\bin;$tools\ninja\1.12.1;$tools\esp32ulp-elf\2.38_20240113\esp32ulp-elf\bin;$env:IDF_PATH\tools;$env:PATH"
$env:IDF_VERSION='6.1'
$env:PYTHONUTF8='1'
$env:PYTHONNOUSERSITE='1'
$env:PIP_DISABLE_PIP_VERSION_CHECK='1'
$env:PIP_NO_INDEX='1'
$env:IDF_TARGET='esp32'
Set-Location -LiteralPath $PSScriptRoot
if ((xtensa-esp-elf-gcc -dumpfullversion) -ne "15.2.0") { throw 'Expected Xtensa GCC 15.2.0' }
if ($ReceptionPlan) {
    if ($Benchmark -or $BandBenchmark) { throw 'Reception plan cannot use benchmark inputs' }
    python -B "$env:IDF_PATH\tools\idf.py" -B build-physical-plan -D AURA_DSP_ONLY=OFF -D AURA_TRIAL=ON build
} elseif ($BandBenchmark) {
    if ($Benchmark) { throw 'Choose one benchmark profile' }
    python -B "$env:IDF_PATH\tools\idf.py" -B build-band-ram -D AURA_DSP_ONLY=ON -D AURA_BAND_RAM=ON build size
} elseif ($Benchmark) {
    python -B "$env:IDF_PATH\tools\idf.py" -B build-dsp -D AURA_DSP_ONLY=ON build size
} else {
    python -B "$env:IDF_PATH\tools\idf.py" -B build-rx40 -D AURA_DSP_ONLY=OFF build size
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    xtensa-esp-elf-objdump -d build-rx40/aura_heltec.elf | Out-File -Encoding ascii build-rx40/receiver-asm.txt
}
exit $LASTEXITCODE
