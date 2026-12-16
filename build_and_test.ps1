# PowerShell Build and Test Script for Phyxel
# Sets up VS environment and builds/tests the project

param(
    [string]$Config = "Release",
    [switch]$RunTests,
    [switch]$UnitOnly,
    [switch]$IntegrationOnly,
    [switch]$BenchmarkOnly,
    [switch]$StressOnly,
    [switch]$E2EOnly,
    [switch]$SkipBuild,
    [switch]$HeavyTests
)

# Store original location
$OriginalLocation = Get-Location

# Get the script's directory (project root)
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $ScriptDir

# Fail before touching the build directory or running stale binaries. PowerShell does not
# reliably update $LASTEXITCODE when a command cannot be resolved, so checking only that
# variable after invoking cmake/python can let the script continue after a missing tool.
foreach ($RequiredCommand in @("cmake", "python")) {
    if (-not (Get-Command $RequiredCommand -ErrorAction SilentlyContinue)) {
        Write-Host "Required command not found on PATH: $RequiredCommand" -ForegroundColor Red
        Set-Location $OriginalLocation
        exit 1
    }
}

Write-Host "========================================" -ForegroundColor Cyan
Write-Host "Phyxel Build and Test System" -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan

if ($UnitOnly) {
    Write-Host "Mode: Unit Tests Only" -ForegroundColor Yellow
} elseif ($IntegrationOnly) {
    Write-Host "Mode: Integration Tests Only" -ForegroundColor Yellow
} elseif ($BenchmarkOnly) {
    Write-Host "Mode: Benchmark Tests Only" -ForegroundColor Yellow
} elseif ($StressOnly) {
    Write-Host "Mode: Stress Tests Only" -ForegroundColor Yellow
} elseif ($E2EOnly) {
    Write-Host "Mode: End-to-End Tests Only" -ForegroundColor Yellow
} elseif ($RunTests) {
    Write-Host "Mode: Build + Fast Unit Tests" -ForegroundColor Yellow
} else {
    Write-Host "Mode: Build Only (no tests)" -ForegroundColor Yellow
    Write-Host "       Use -RunTests to run tests after build" -ForegroundColor Gray
}

if ($HeavyTests) {
    Write-Host "Configuration: HEAVY Stress Tests Enabled" -ForegroundColor Red
}

Write-Host ""
Write-Host "========================================" -ForegroundColor Cyan
Write-Host "Setting up Visual Studio environment..." -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan

# Try to find and import VS Developer environment
$VsDevShellPaths = @(
    "${env:ProgramFiles}\Microsoft Visual Studio\2022\Community\Common7\Tools\Launch-VsDevShell.ps1",
    "${env:ProgramFiles}\Microsoft Visual Studio\2022\Professional\Common7\Tools\Launch-VsDevShell.ps1",
    "${env:ProgramFiles}\Microsoft Visual Studio\2022\Enterprise\Common7\Tools\Launch-VsDevShell.ps1",
    "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\Community\Common7\Tools\Launch-VsDevShell.ps1"
)

$VsDevShell = $null
foreach ($path in $VsDevShellPaths) {
    if (Test-Path $path) {
        $VsDevShell = $path
        break
    }
}

if ($null -eq $VsDevShell) {
    Write-Host "Error: Could not find Visual Studio 2022 installation" -ForegroundColor Red
    Write-Host "Please install Visual Studio 2022 or update the script with your VS path" -ForegroundColor Red
    Set-Location $OriginalLocation
    exit 1
}

& $VsDevShell -Arch amd64 -SkipAutomaticLocation

# Set before the build branch: with -SkipBuild it was never assigned, so no tests ever ran.
$BuildSuccess = $true
if (-not $SkipBuild) {
    Write-Host ""
    Write-Host "========================================" -ForegroundColor Cyan
    Write-Host "Configuring CMake..." -ForegroundColor Cyan
    Write-Host "========================================" -ForegroundColor Cyan

    # Reconfigure CMake (important when new source files are added/removed)
    $CMakeArgs = @("-B", "build", "-G", "Visual Studio 17 2022", "-A", "x64")
    if ($HeavyTests) {
        $CMakeArgs += "-DPHYXEL_HEAVY_TESTS=ON"
    } else {
        $CMakeArgs += "-DPHYXEL_HEAVY_TESTS=OFF"
    }
    cmake @CMakeArgs

    if ($LASTEXITCODE -ne 0) {
        Write-Host ""
        Write-Host "========================================" -ForegroundColor Red
        Write-Host "CMake configuration failed!" -ForegroundColor Red
        Write-Host "========================================" -ForegroundColor Red
        Set-Location $OriginalLocation
        exit 1
    }

    # Navigate to build directory
    Set-Location (Join-Path $ScriptDir "build")

Write-Host ""
Write-Host "========================================" -ForegroundColor Cyan
Write-Host "Checking compiled shaders are current..." -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan
# shaders/*.spv are COMMITTED artifacts and glslc does not track #include dependencies, so editing a
# shared include (lighting.glsl feeds eleven shaders) leaves every dependent .spv silently stale.
# That shipped a pink world once -- the fix was committed as source only and no other checkout got
# it. Warn loudly here; do not fail the build, because a stale .spv still compiles and links fine
# and blocking the build over it would be worse than the warning.
& python (Join-Path $ScriptDir "tools/shader_manifest.py") --check
# Lighting model vs its reference doc (docs/LightingPipeline.md section 0.4): a change to the shared
# lighting includes without a doc update, an undocumented receiver, or a direct-sun term that
# multiplies a sky gate outside phxSunGate (the G-135 defect) fails here.
& python (Join-Path $ScriptDir "tools/lighting_doc_check.py") --check
if ($LASTEXITCODE -ne 0) { Write-Host "lighting_doc_check failed - update docs/LightingPipeline.md" -ForegroundColor Red; exit 1 }
if ($LASTEXITCODE -ne 0) {
    Write-Host "WARNING: compiled shaders are STALE -- run build_shaders.bat and commit the .spv" -ForegroundColor Red
}

Write-Host ""
Write-Host "========================================" -ForegroundColor Cyan
Write-Host "Building Project ($Config)..." -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan

# Build main executable first
Write-Host "Building Phyxel..." -ForegroundColor Yellow
cmake --build . --config $Config --target phyxel

if ($LASTEXITCODE -ne 0) {
    Write-Host ""
    Write-Host "========================================" -ForegroundColor Red
    Write-Host "Build failed!" -ForegroundColor Red
    Write-Host "========================================" -ForegroundColor Red
    Set-Location $OriginalLocation
    exit 1
}

Write-Host ""
Write-Host "========================================" -ForegroundColor Cyan
Write-Host "Building Tests ($Config)..." -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan

# Determine which tests to build
$BuildTargets = @()
if ($IntegrationOnly) {
    $BuildTargets += "phyxel_integration_tests"
} elseif ($UnitOnly) {
    $BuildTargets += "phyxel_tests"
} elseif ($BenchmarkOnly) {
    $BuildTargets += "phyxel_benchmarks"
} elseif ($StressOnly) {
    $BuildTargets += "phyxel_stress_tests"
} elseif ($E2EOnly) {
    $BuildTargets += "phyxel_e2e_tests"
} else {
    $BuildTargets += "phyxel_tests"
    $BuildTargets += "phyxel_integration_tests"
    $BuildTargets += "phyxel_benchmarks"
    $BuildTargets += "phyxel_stress_tests"
    $BuildTargets += "phyxel_e2e_tests"
}

$BuildSuccess = $true
foreach ($BuildTarget in $BuildTargets) {
    Write-Host "Building $BuildTarget..." -ForegroundColor Yellow
    cmake --build . --config $Config --target $BuildTarget
    
    if ($LASTEXITCODE -ne 0) {
        $BuildSuccess = $false
        break
    }
}

} else {
    Write-Host ""
    Write-Host "========================================" -ForegroundColor Yellow
    Write-Host "Skipping build (using existing binaries)" -ForegroundColor Yellow
    Write-Host "========================================" -ForegroundColor Yellow
    Set-Location (Join-Path $ScriptDir "build")
}

if ($BuildSuccess -and ($RunTests -or $UnitOnly -or $IntegrationOnly -or $BenchmarkOnly -or $StressOnly -or $E2EOnly)) {
    Write-Host ""
    Write-Host "========================================" -ForegroundColor Cyan
    Write-Host "Running Tests..." -ForegroundColor Cyan
    Write-Host "========================================" -ForegroundColor Cyan
    
    # Run tests from project root so resources can be found
    Set-Location $ScriptDir
    
    $TestsFailed = $false
    
    if ($UnitOnly -or ($RunTests -and -not $IntegrationOnly -and -not $BenchmarkOnly -and -not $StressOnly -and -not $E2EOnly)) {
        Write-Host ""
        Write-Host "========================================" -ForegroundColor Cyan
        Write-Host "Running fast unit-test selection..." -ForegroundColor Cyan
        Write-Host "========================================" -ForegroundColor Cyan
        
        $UnitTestExe = Join-Path "build" (Join-Path "tests" (Join-Path $Config "phyxel_tests.exe"))
        if (Test-Path $UnitTestExe) {
            # tools/run_unit_tests.py runs the suite in parallel across all cores, from the repo
            # root, with python312.dll on PATH. -RunTests = the FAST tier (tests under 1 s in
            # Release; ~94% of the suite). -UnitOnly = fast + SLOW tiers (the 275 world-scale
            # tests in tests/test_timings.json). Both tiers use the -Config build: in Debug the
            # hydrology/meshing tests run hundreds of times slower, which is why -Config now
            # defaults to Release.
            if ($Config -eq "Debug") {
                Write-Host "Note: Debug unit tests are very slow for world-generation tests; prefer -Config Release." -ForegroundColor Yellow
            }
            if ($UnitOnly) {
                & python tools/run_unit_tests.py --tier all --config $Config --slow-config $Config
            } else {
                & python tools/run_unit_tests.py --tier fast --config $Config
            }

            if ($LASTEXITCODE -ne 0) {
                Write-Host ""
                Write-Host "========================================" -ForegroundColor Red
                Write-Host "UNIT TESTS FAILED!" -ForegroundColor Red
                Write-Host "========================================" -ForegroundColor Red
                $TestsFailed = $true
            } else {
                Write-Host ""
                Write-Host "Unit tests passed!" -ForegroundColor Green
            }
        } else {
            Write-Host "Warning: Unit test executable not found: $UnitTestExe" -ForegroundColor Yellow
        }
    }
    
    if ($IntegrationOnly) {
        Write-Host ""
        Write-Host "========================================" -ForegroundColor Cyan
        Write-Host "Running Integration Tests (36 tests)..." -ForegroundColor Cyan
        Write-Host "========================================" -ForegroundColor Cyan
        
        $IntegrationTestExe = Join-Path "build" (Join-Path "tests" (Join-Path "integration" (Join-Path $Config "phyxel_integration_tests.exe")))
        if (Test-Path $IntegrationTestExe) {
            & $IntegrationTestExe
            
            if ($LASTEXITCODE -ne 0) {
                Write-Host ""
                Write-Host "========================================" -ForegroundColor Red
                Write-Host "INTEGRATION TESTS FAILED!" -ForegroundColor Red
                Write-Host "========================================" -ForegroundColor Red
                $TestsFailed = $true
            } else {
                Write-Host ""
                Write-Host "Integration tests passed!" -ForegroundColor Green
            }
        } else {
            Write-Host "Warning: Integration test executable not found: $IntegrationTestExe" -ForegroundColor Yellow
        }
    }
    
    if ($BenchmarkOnly) {
        Write-Host ""
        Write-Host "========================================" -ForegroundColor Cyan
        Write-Host "Running Benchmark Tests (11 tests)..." -ForegroundColor Cyan
        Write-Host "========================================" -ForegroundColor Cyan
        
        $BenchmarkTestExe = Join-Path "build" (Join-Path "tests" (Join-Path "benchmark" (Join-Path $Config "phyxel_benchmarks.exe")))
        if (Test-Path $BenchmarkTestExe) {
            & $BenchmarkTestExe
            
            if ($LASTEXITCODE -ne 0) {
                Write-Host ""
                Write-Host "========================================" -ForegroundColor Red
                Write-Host "BENCHMARK TESTS FAILED!" -ForegroundColor Red
                Write-Host "========================================" -ForegroundColor Red
                $TestsFailed = $true
            } else {
                Write-Host ""
                Write-Host "Benchmark tests passed!" -ForegroundColor Green
            }
        } else {
            Write-Host "Warning: Benchmark test executable not found: $BenchmarkTestExe" -ForegroundColor Yellow
        }
    }
    
    if ($StressOnly) {
        Write-Host ""
        Write-Host "========================================" -ForegroundColor Cyan
        Write-Host "Running Stress Tests (24 tests)..." -ForegroundColor Cyan
        Write-Host "========================================" -ForegroundColor Cyan
        
        $StressTestExe = Join-Path "build" (Join-Path "tests" (Join-Path "stress" (Join-Path $Config "phyxel_stress_tests.exe")))
        if (Test-Path $StressTestExe) {
            & $StressTestExe
            
            if ($LASTEXITCODE -ne 0) {
                Write-Host ""
                Write-Host "========================================" -ForegroundColor Red
                Write-Host "STRESS TESTS FAILED!" -ForegroundColor Red
                Write-Host "========================================" -ForegroundColor Red
                $TestsFailed = $true
            } else {
                Write-Host ""
                Write-Host "Stress tests passed!" -ForegroundColor Green
            }
        } else {
            Write-Host "Warning: Stress test executable not found: $StressTestExe" -ForegroundColor Yellow
        }
    }
    
    if ($E2EOnly) {
        Write-Host ""
        Write-Host "========================================" -ForegroundColor Cyan
        Write-Host "Running End-to-End Tests (25 tests)..." -ForegroundColor Cyan
        Write-Host "========================================" -ForegroundColor Cyan
        
        $E2ETestExe = Join-Path "build" (Join-Path "tests" (Join-Path "e2e" (Join-Path $Config "phyxel_e2e_tests.exe")))
        if (Test-Path $E2ETestExe) {
            & $E2ETestExe
            
            if ($LASTEXITCODE -ne 0) {
                Write-Host ""
                Write-Host "========================================" -ForegroundColor Red
                Write-Host "END-TO-END TESTS FAILED!" -ForegroundColor Red
                Write-Host "========================================" -ForegroundColor Red
                $TestsFailed = $true
            } else {
                Write-Host ""
                Write-Host "End-to-end tests passed!" -ForegroundColor Green
            }
        } else {
            Write-Host "Warning: E2E test executable not found: $E2ETestExe" -ForegroundColor Yellow
        }
    }
    
    if ($TestsFailed) {
        Set-Location $OriginalLocation
        exit 1
    }
    
    Write-Host ""
    Write-Host "========================================" -ForegroundColor Green
    Write-Host "All tests passed! Build complete." -ForegroundColor Green
    Write-Host "========================================" -ForegroundColor Green
} else {
    Write-Host ""
    Write-Host "========================================" -ForegroundColor Green
    Write-Host "Build successful!" -ForegroundColor Green
    Write-Host "========================================" -ForegroundColor Green
}

Set-Location $OriginalLocation
Write-Host ""
Write-Host "Done!" -ForegroundColor Green
