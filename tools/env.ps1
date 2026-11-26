# Dot-source: MSVC environment (Windows SDK headers and libs) + LLVM's clang-cl on PATH.
$installer = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer"
$env:PATH = "$installer;$env:PATH"  # vcvars64 calls vswhere itself
$vs = & "$installer\vswhere.exe" -latest -property installationPath
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($Matches[1])" $Matches[2] }
}
$env:PATH = "C:\Program Files\LLVM\bin;$env:PATH"
