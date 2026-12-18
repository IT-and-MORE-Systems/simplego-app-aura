param([Parameter(Mandatory)][ValidateSet("esp32c6","esp32p4")][string]$Target,
      [Parameter(Mandatory)][ValidateSet("mac","tls")][string]$Profile,
      [string]$OutputRoot=(Join-Path (Split-Path $PSScriptRoot) "session-builds"))
$ErrorActionPreference='Stop'
$env:IDF_PATH='D:\SimpleGo\esp-idf\v6.1.1'
$env:IDF_TOOLS_PATH='D:\SimpleGo\espressif'
$env:IDF_PYTHON_ENV_PATH="$env:IDF_TOOLS_PATH\python_env\idf6.1_py3.13_env"
$env:IDF_COMPONENT_MANAGER='0'
$env:IDF_CCACHE_ENABLE='0'
$env:CCACHE_DISABLE='1'
$env:IDF_SKIP_CHECK_SUBMODULES='1'
$env:GIT_OPTIONAL_LOCKS='0'
$env:GIT_NO_LAZY_FETCH='1'
$env:GIT_TERMINAL_PROMPT='0'
$env:PYTHONDONTWRITEBYTECODE='1'
$env:PYTHONUTF8='1'
$env:PYTHONNOUSERSITE='1'
$env:PIP_DISABLE_PIP_VERSION_CHECK='1'
$env:PIP_NO_INDEX='1'
$tools="$env:IDF_TOOLS_PATH\tools"
$env:ESP_ROM_ELF_DIR="$tools\esp-rom-elfs\20260528"
$env:PATH="$env:IDF_PYTHON_ENV_PATH\Scripts;$tools\riscv32-esp-elf\esp-15.2.0_20251204\riscv32-esp-elf\bin;$tools\cmake\4.0.3\bin;$tools\ninja\1.12.1;$tools\esp32ulp-elf\2.38_20240113\esp32ulp-elf\bin;$env:IDF_PATH\tools;$env:PATH"
$env:IDF_VERSION='6.1'
$env:IDF_TARGET='esp32c6'
Set-Location -LiteralPath $PSScriptRoot
if ((riscv32-esp-elf-gcc -dumpfullversion) -ne '15.2.0') { throw 'Expected RISC-V GCC 15.2.0' }

$env:IDF_TARGET=$Target
$env:AURA_TLS_PROBE=if($Profile -eq "tls"){"1"}else{"0"}
$cfg="$PSScriptRoot/config"
$defaults=if($Target -eq "esp32c6"){"$cfg/sdkconfig.defaults;$cfg/endpoint.defaults"}else{"$cfg/secure.defaults"}
if($Profile -eq "tls"){$defaults+=";$cfg/tls.defaults"}
$out=Join-Path $OutputRoot "${Profile}_$Target"
python -B "$env:IDF_PATH/tools/idf.py" -B $out -D "SDKCONFIG=$out/sdkconfig" -D "SDKCONFIG_DEFAULTS=$defaults" -D "IDF_TARGET=$Target" build
exit $LASTEXITCODE
