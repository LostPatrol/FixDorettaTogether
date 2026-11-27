# Build, cold-validate, and cook the two owned Blueprints into a standalone DRG Pak.
[CmdletBinding()]
param([string]$EngineRoot)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false

# Run a build tool and retain both its console output and its own log, when supplied.
function Invoke-BuildStep {
    param(
        [string]$Tool,
        [string[]]$ArgumentList,
        [string]$ConsoleLog,
        [string]$CommandLog = $ConsoleLog,
        [string]$SuccessPattern
    )

    & $Tool @ArgumentList *> $ConsoleLog
    $exitCode = $LASTEXITCODE
    if ($exitCode -ne 0) {
        throw "$(Split-Path $ConsoleLog -Leaf) failed with exit code $exitCode. See $ConsoleLog and $CommandLog."
    }

    $logText = Get-Content -LiteralPath $CommandLog -Raw
    if ($logText -match 'Log\w+: Error:' -or ($SuccessPattern -and $logText -notmatch $SuccessPattern)) {
        throw "Build output did not confirm success. See $CommandLog."
    }
    $logText
}

if (!$EngineRoot) {
    $registeredEngine = Get-ItemProperty 'HKLM:\SOFTWARE\EpicGames\Unreal Engine\4.27' -ErrorAction SilentlyContinue
    $EngineRoot = $registeredEngine.InstalledDirectory
    if (!$EngineRoot) { $EngineRoot = Join-Path $env:ProgramFiles 'Epic Games\UE_4.27' }
}
$versionFile = Join-Path $EngineRoot 'Engine\Build\Build.version'
if (!(Test-Path -LiteralPath $versionFile -PathType Leaf)) {
    throw 'Unreal Engine 4.27.2 was not found. Supply its installation directory with -EngineRoot.'
}
$version = Get-Content -LiteralPath $versionFile -Raw | ConvertFrom-Json
if ($version.MajorVersion -ne 4 -or $version.MinorVersion -ne 27 -or $version.PatchVersion -ne 2) {
    throw "Expected Unreal Engine 4.27.2 at $EngineRoot."
}

$projectRoot = Split-Path $PSScriptRoot -Parent
$project = Join-Path $projectRoot 'engine\FSD\FSD.uproject'
$assetDirectory = 'FixDorettaTogether'
$assetMount = "../../../FSD/Content/$assetDirectory/"
# This is the complete runtime package; the editor module and any test assets stay outside it.
$assetFiles = @('InitCave.uasset', 'InitCave.uexp', 'BP_RepairManager.uasset', 'BP_RepairManager.uexp')
$buildBat = Join-Path $EngineRoot 'Engine\Build\BatchFiles\Build.bat'
$editor = Join-Path $EngineRoot 'Engine\Binaries\Win64\UE4Editor-Cmd.exe'
$unrealPak = Join-Path $EngineRoot 'Engine\Binaries\Win64\UnrealPak.exe'
foreach ($path in @($project, $buildBat, $editor, $unrealPak)) {
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required file missing: $path" }
}

$runDirectory = Join-Path $projectRoot ('agent\codex\build-pak-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
$null = New-Item -ItemType Directory -Path $runDirectory -Force
$commonEditorArgs = @($project, '-unattended', '-nullrhi', '-nosplash', '-nosound', '-nocrashreports')

Write-Host 'Building the editor authoring module'
$buildArgs = @('FSDEditor', 'Win64', 'Development', "-Project=$project", '-WaitMutex', '-NoHotReloadFromIDE')
$null = Invoke-BuildStep $buildBat $buildArgs (Join-Path $runDirectory 'build.log')

Write-Host 'Generating and cold-validating the repair Blueprints'
$generateLog = Join-Path $runDirectory 'generate.log'
$generateArgs = $commonEditorArgs + @('-run=FdtAuthor', '-Generate', "-abslog=$generateLog")
$null = Invoke-BuildStep $editor $generateArgs (Join-Path $runDirectory 'generate-console.log') $generateLog '\bFDT_GENERATED\b'
$validationLog = Join-Path $runDirectory 'validate.log'
$validationArgs = $commonEditorArgs + @('-run=FdtAuthor', '-Validate', "-abslog=$validationLog")
$null = Invoke-BuildStep $editor $validationArgs (Join-Path $runDirectory 'validate-console.log') $validationLog '\bFDT_VALIDATED\b'

Write-Host 'Cooking WindowsNoEditor content'
$content = Join-Path (Split-Path $project) "Content\$assetDirectory"
$cookedOutput = Join-Path $runDirectory 'Cooked'
$cookLog = Join-Path $runDirectory 'cook.log'
$cookArgs = $commonEditorArgs + @('-run=Cook', '-TargetPlatform=WindowsNoEditor', "-CookDir=$content", "-OutputDir=$cookedOutput",
    '-NoDefaultMaps', '-NoGameAlwaysCook', '-unversioned', "-abslog=$cookLog")
$null = Invoke-BuildStep $editor $cookArgs (Join-Path $runDirectory 'cook-console.log') $cookLog

$cookedContent = Join-Path $cookedOutput "FSD\Content\$assetDirectory"
$cookedFiles = @(Get-ChildItem -LiteralPath $cookedContent -File -Recurse)
$expectedCookedFiles = @($assetFiles | ForEach-Object { Join-Path $cookedContent $_ })
if ($cookedFiles.Count -ne $assetFiles.Count -or
    (Compare-Object $expectedCookedFiles $cookedFiles.FullName -CaseSensitive)) {
    throw "Unexpected cooked assets under $cookedContent."
}

Write-Host 'Packaging and verifying the standalone Pak'
$response = Join-Path $runDirectory 'pak-response.txt'
$assetFiles | ForEach-Object { '"{0}" "{1}{2}"' -f (Join-Path $cookedContent $_), $assetMount, $_ } |
    Set-Content -LiteralPath $response -Encoding utf8
$pakName = 'FixDorettaTogether_P.pak'
$candidatePak = Join-Path $runDirectory $pakName
$null = Invoke-BuildStep $unrealPak @($candidatePak, "-Create=$response", '-compress') (Join-Path $runDirectory 'pak-create.log')
$null = Invoke-BuildStep $unrealPak @($candidatePak, '-Verify') (Join-Path $runDirectory 'pak-verify.log') `
    -SuccessPattern "healthy, $($assetFiles.Count) files checked\."
$listing = Invoke-BuildStep $unrealPak @($candidatePak, '-List') (Join-Path $runDirectory 'pak-list.log')
$mount = [regex]::Match($listing, '(?m)\bMount point ([^\r\n]+)').Groups[1].Value
$entries = [regex]::Matches($listing, '"([^"\r\n]+)" offset: \d+, size: \d+ bytes, sha1: [0-9a-fA-F]{40}')
$entryNames = @($entries | ForEach-Object { $_.Groups[1].Value })
if ($mount -cne $assetMount -or $entryNames.Count -ne $assetFiles.Count -or
    (Compare-Object $assetFiles $entryNames -CaseSensitive)) {
    throw "Pak mount or contents differ from the two owned assets. See $runDirectory\pak-list.log."
}
# The listing hashes stored blocks, so compare the decoded bytes with the cooked files.
$extracted = Join-Path $runDirectory 'Extracted'
$null = Invoke-BuildStep $unrealPak @($candidatePak, '-Extract', $extracted) (Join-Path $runDirectory 'pak-extract.log')
foreach ($name in $assetFiles) {
    $source = Join-Path $cookedContent $name
    $unpacked = Join-Path $extracted $name
    if ((Get-FileHash -LiteralPath $source).Hash -ne (Get-FileHash -LiteralPath $unpacked).Hash) {
        throw "Pak entry differs from cooked content: $source"
    }
}

$dist = Join-Path $projectRoot 'dist'
$null = New-Item -ItemType Directory -Path $dist -Force
$finalPak = Join-Path $dist $pakName
Move-Item -LiteralPath $candidatePak -Destination $finalPak -Force
Write-Host "Build logs: $runDirectory"
Get-Item -LiteralPath $finalPak
