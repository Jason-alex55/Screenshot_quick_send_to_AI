[CmdletBinding()]
param(
    [string]$RepoRoot,
    [switch]$RequireToolchain
)

$ErrorActionPreference = "Stop"
$scriptRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
if ([string]::IsNullOrWhiteSpace($RepoRoot)) {
    $RepoRoot = Resolve-Path (Join-Path $scriptRoot "..")
}
$expectedCommit = "49dfb928c0141f256a0f512cfbe2b6d20ec264b5"
$failures = [System.Collections.Generic.List[string]]::new()
$warnings = [System.Collections.Generic.List[string]]::new()
$vsCmake = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$vsCl = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.44.35207\bin\Hostx64\x64\cl.exe"

function Assert-Condition {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { $failures.Add($Message) }
}

Push-Location $RepoRoot
try {
    $head = (git rev-parse HEAD).Trim()
    Assert-Condition ($head -eq $expectedCommit) "HEAD is $head, expected upstream baseline $expectedCommit."

    $cmake = Get-Content -Raw -Encoding UTF8 .\CMakeLists.txt
    Assert-Condition ($cmake -match 'set\(DISABLE_UPDATE_CHECKER ON CACHE BOOL .* FORCE\)') `
        "CMake must force DISABLE_UPDATE_CHECKER=ON."
    Assert-Condition ($cmake -notmatch 'GIT_API_URL|api\.github\.com/.*/releases/latest') `
        "The upstream update API URL must not be present in CMake."

    $sourceCmake = Get-Content -Raw -Encoding UTF8 .\src\CMakeLists.txt
    Assert-Condition ($sourceCmake -notmatch 'FLAMESHOT_APP_VERSION_URL') `
        "The update URL must not be passed into the application build."

    foreach ($tool in @("cmake", "cl")) {
        $installed = Get-Command $tool -ErrorAction SilentlyContinue
        if (-not $installed -and $tool -eq "cmake" -and (Test-Path $vsCmake)) { $installed = $vsCmake }
        if (-not $installed -and $tool -eq "cl" -and (Test-Path $vsCl)) { $installed = $vsCl }
        if ($installed) {
            Write-Host "FOUND  $tool"
        } else {
            $warnings.Add("Missing local tool: $tool")
        }
    }

    if ($RequireToolchain) {
        $cmakeAvailable = (Get-Command cmake -ErrorAction SilentlyContinue) -or (Test-Path $vsCmake)
        $clAvailable = (Get-Command cl -ErrorAction SilentlyContinue) -or (Test-Path $vsCl)
        Assert-Condition $cmakeAvailable "CMake is required."
        Assert-Condition $clAvailable "MSVC cl.exe is required."
    }
} finally {
    Pop-Location
}

foreach ($warning in $warnings) { Write-Warning $warning }
if ($failures.Count -gt 0) {
    $failures | ForEach-Object { Write-Error $_ }
    exit 1
}

Write-Host "M0 static checks passed."
if ($warnings.Count -gt 0) {
    Write-Host "Build checks remain pending until the Windows toolchain is installed."
}
