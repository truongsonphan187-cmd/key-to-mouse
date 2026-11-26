$ErrorActionPreference = 'Stop'

Push-Location -LiteralPath $PSScriptRoot
try {
    New-Item -ItemType Directory -Force -Path build, dist | Out-Null
    & windres --codepage=65001 mey.rc build/mey-res.o
    if ($LASTEXITCODE -ne 0) { throw 'Could not compile Mey resources.' }

    $compileArgs = @(
        '-std=c++20', '-Wall', '-Wextra', '-Wpedantic', '-O2', '-static', '-s',
        '-fstack-protector-strong', '-Wl,--dynamicbase,--nxcompat,--high-entropy-va',
        '-D_WIN32_WINNT=0x0A00', '-DNOMINMAX', '-municode', '-mwindows',
        'mey.cpp', 'settings.cpp', 'build/mey-res.o',
        '-lcomctl32', '-lcomdlg32', '-lshell32', '-ladvapi32', '-o', 'dist/Mey.exe'
    )
    & g++ @compileArgs
    if ($LASTEXITCODE -ne 0) { throw 'Could not build Mey.' }
    Get-Item -LiteralPath 'dist/Mey.exe' | Select-Object FullName, Length
} finally {
    Pop-Location
}
