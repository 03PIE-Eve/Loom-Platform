<#
.SYNOPSIS
在固定的 MSVC x64 环境中构建配套宿主、SDK 和插件，验证无 AI 文档导出。
.PARAMETER Sources
包含 Loom、契约仓和三个预装插件源码的目录。
.PARAMETER Work
本次构建的独立输出目录。
.OUTPUTS
生成五个服务包和 CTest 结果，任一编译或验收失败则终止。
#>
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Sources, [Parameter(Mandatory)][string]$Work)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$Sources = (Resolve-Path $Sources).Path
$Work = (New-Item -ItemType Directory -Path $Work -Force).FullName
$root = (Resolve-Path "$PSScriptRoot/../..").Path
$loom = "$Sources/Loom"
$qt = $env:PLUGIN_RUNTIME_QT5152_ROOT
$env:_CL_ = '/Z7'
$env:LINK = '/DEBUG:FULL /OPT:REF /OPT:ICF'
$common = @('-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL')
cmake -S "$Sources/Loom-Platform-Contracts" -B "$Work/contracts" @common -DBUILD_TESTING=OFF
cmake --install "$Work/contracts" --prefix "$Work/prefix"
cmake -S "$PSScriptRoot/host" -B "$Work/host" @common "-DLOOM_SOURCE:PATH=$loom" "-DPACKAGES:PATH=$Work/platform" `
    "-DCMAKE_PREFIX_PATH=$qt;$Work/prefix"
cmake --build "$Work/host" --parallel 3
cmake --install "$Work/host" --prefix "$Work/sdk"

Remove-Item Env:_CL_, Env:LINK
# SQLite 静态链接到存储包，使用与工作台相同的动态 CRT。其他插件没有 SQLite 依赖。
Invoke-WebRequest 'https://www.sqlite.org/2025/sqlite-amalgamation-3510100.zip' -OutFile "$Work/sqlite.zip"
if ((Get-FileHash "$Work/sqlite.zip").Hash -ine '84a85d6a1b920234349f01720912c12391a4f0cb5cb998087e641dee3ef8ef2e') {
    throw 'SQLite checksum mismatch'
}
Expand-Archive "$Work/sqlite.zip" $Work -Force
$sqlite = "$Work/sqlite-amalgamation-3510100"
cl /nologo /c /MD /O2 "$sqlite/sqlite3.c" "/Fo$Work/sqlite3.obj"
lib /nologo "/OUT:$Work/sqlite3.lib" "$Work/sqlite3.obj"
$env:PLUGIN_RUNTIME_WORKBENCH_SDK = "$Work/sdk"
$env:Path = "$qt/bin;$Work/sdk/bin;$env:Path"
$env:_CL_ = '/Z7'
$env:LINK = '/DEBUG:FULL /OPT:REF /OPT:ICF'
cmake -S $root -B "$Work/platform" @common "-DCMAKE_PREFIX_PATH=$qt;$Work/prefix;$Work/sdk" `
    "-DSQLite3_INCLUDE_DIR=$sqlite" "-DSQLite3_LIBRARY=$Work/sqlite3.lib" "-DLOOM_SOURCE:PATH=$loom" `
    -DLOOM_BUILD_NATIVE=ON -DLOOM_BUILD_AI_BRIDGE=OFF
cmake --build "$Work/platform" --parallel 3
ctest --test-dir "$Work/platform" --output-on-failure --no-tests=error --output-junit "$Work/services.xml"

Remove-Item Env:_CL_, Env:LINK
# 私有管理契约要求预装角色也用本次 SDK 重建，复用产品清单和原有分发工具。
$defaults = (Get-Content "$loom/app/plugin_workbench/bundles/default-plugins.json" -Raw | ConvertFrom-Json).plugins
$assets = (New-Item -ItemType Directory -Path "$Work/defaults" -Force).FullName
foreach ($role in $defaults) {
    Push-Location (Join-Path $Sources ($role.repository.Split('/')[-1]))
    try {
        cmake --preset msvc-release -DBUILD_TESTING=OFF
        cmake --build --preset msvc-release --parallel 3
        Copy-Item "build/msvc-release/bin/system/packages/$($role.archive)" $assets
    } finally { Pop-Location }
}
cmake "-DBUNDLE_INPUT=$assets" "-DBUNDLE_DESTINATION=$Work/host/bin" -DBUNDLE_WORKBENCH_CONTRACT=8 `
    -P "$loom/cmake/StageDefaultPlugins.cmake"
ctest --test-dir "$Work/host" -R '^platform\.native_export$' --output-on-failure --no-tests=error --output-junit "$Work/export.xml"
