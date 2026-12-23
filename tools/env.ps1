# Dot-source: MSVC environment (Windows SDK headers and libs) + LLVM's clang-cl on PATH.
$installer = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer"
$env:PATH = "$installer;$env:PATH"  # vcvars64 calls vswhere itself
$vs = & "$installer\vswhere.exe" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($Matches[1])" $Matches[2] }
}
# clang-cl: already on PATH, else LLVM's installer folder, else the one Visual Studio ships (C++ Clang tools)
if (-not (Get-Command clang-cl -ErrorAction SilentlyContinue)) {
    $llvm = @("$env:ProgramFiles\LLVM\bin", "$vs\VC\Tools\Llvm\x64\bin") | Where-Object { Test-Path "$_\clang-cl.exe" } | Select-Object -First 1
    if ($llvm) { $env:PATH = "$llvm;$env:PATH" } else { Write-Warning "clang-cl not found: install LLVM or Visual Studio's C++ Clang tools" }
}
