param(
    [switch]$IncludeWallpaperValidationRuntime,
    [string]$WallpaperRuntimeRoot = '',
    [switch]$WallpaperValidationOnly,
    [switch]$AllowDirtySource,
    [ValidateSet('Quick', 'Incremental')][string]$VerificationMode = 'Incremental',
    [string]$OutputDirectory = 'H:\refactor\project',
    [string]$NotificationIdentityPackage = '',
    [string]$CertificateThumbprint = '',
    [ValidateSet('CurrentUser','LocalMachine')][string]$CertificateStoreLocation = 'CurrentUser',
    [uri]$TimestampUrl,
    [string]$SignToolPath = '',
    [string]$MakeAppxPath = ''
)
$ErrorActionPreference = 'Stop'
# Keep CMake's localized /showIncludes detection and Ninja's output in sync.
[Console]::InputEncoding = [Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
. (Join-Path $PSScriptRoot 'package-verification-cache.ps1')
. (Join-Path $repoRoot 'native-rebuild\tools\signing\Signing-Common.ps1')
. (Join-Path $repoRoot 'native-rebuild\tools\signing\Sign-TaskbarPayload.ps1')
$ownedProducts = @(Get-LumeOwnedSigningFiles -WithoutMusicHost)
$codeSigningEnabled = -not [string]::IsNullOrWhiteSpace($CertificateThumbprint)
$codeSigningContext = $null
if ($codeSigningEnabled) {
    if (-not $TimestampUrl) { throw 'Code signing requires -TimestampUrl <RFC3161 endpoint>.' }
    if ($NotificationIdentityPackage) { throw 'Choose automatic certificate signing or an externally signed NotificationIdentityPackage, not both.' }
    $codeSigningContext = New-LumeCodeSigningContext -CertificateThumbprint $CertificateThumbprint `
        -CertificateStoreLocation $CertificateStoreLocation -TimestampUrl $TimestampUrl -SignToolPath $SignToolPath
} elseif ($PSBoundParameters.ContainsKey('CertificateThumbprint') -or $PSBoundParameters.ContainsKey('TimestampUrl') -or $PSBoundParameters.ContainsKey('CertificateStoreLocation') -or
        $PSBoundParameters.ContainsKey('SignToolPath') -or $PSBoundParameters.ContainsKey('MakeAppxPath')) {
    throw 'Signing options require -CertificateThumbprint; no signing option is silently ignored.'
}
$codeSigningRecords = [Collections.Generic.List[object]]::new()
$totalWatch = [Diagnostics.Stopwatch]::StartNew()
$phaseWatch = [Diagnostics.Stopwatch]::StartNew()
$phaseTimings = [Collections.Generic.List[object]]::new()
function Complete-PackagePhase {
    param([string]$Name)
    $phaseTimings.Add([ordered]@{phase=$Name; seconds=[math]::Round($phaseWatch.Elapsed.TotalSeconds, 3)})
    $phaseWatch.Restart()
}
# Windows PowerShell 5.1 on this build host can return $null from the first
# ProcessStartInfo.EnvironmentVariables access; the next access may return a
# partial dictionary. Seed every current variable explicitly, but only once
# per ProcessStartInfo, so a later probe-specific value cannot reset the clean
# probe PATH back to the developer machine's PATH.
function Initialize-ProbeEnvironment {
    param([System.Diagnostics.ProcessStartInfo]$Info)
    $null = $Info.EnvironmentVariables
    foreach ($key in [Environment]::GetEnvironmentVariables().Keys) {
        $Info.EnvironmentVariables[[string]$key] = [string][Environment]::GetEnvironmentVariable([string]$key)
    }
}
function Set-ProbeEnvironment {
    param([System.Diagnostics.ProcessStartInfo]$Info, [string]$Name, [string]$Value)
    if (-not $Info.PSObject.Properties['LumeEnvironmentSeeded']) {
        Initialize-ProbeEnvironment $Info
        Add-Member -InputObject $Info -NotePropertyName LumeEnvironmentSeeded -NotePropertyValue $true -Force
    }
    $Info.EnvironmentVariables[$Name] = $Value
}
& (Join-Path $PSScriptRoot 'webview-runtime-packaging-test.ps1') -RepositoryRoot $repoRoot
& (Join-Path $PSScriptRoot 'wallpaper-runtime-packaging-test.ps1') -RepositoryRoot $repoRoot
& (Join-Path $PSScriptRoot 'notification-identity-packaging-test.ps1') -RepositoryRoot $repoRoot
$releaseRoot = Join-Path $repoRoot 'build-artifacts\native-rebuild\release'
$packageRoot = Join-Path $repoRoot ('build-artifacts\native-rebuild\package-original-pages\' + [DateTime]::Now.ToString('yyyyMMdd-HHmmss-fff'))
$stage = Join-Path $packageRoot 'stage'
$outputRoot = Join-Path $packageRoot 'output'
$extractRoot = Join-Path $packageRoot 'extracted'
$outputName = 'LumeSetup-1.1.7.exe'
$output = Join-Path $OutputDirectory $outputName
# LUME_ISCC / LUME_INNOUNP select other installs of Inno Setup 6 and innounp.
$iscc = if ($env:LUME_ISCC) { $env:LUME_ISCC } else { Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe' }
$innounp = if ($env:LUME_INNOUNP) { $env:LUME_INNOUNP } else { Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages\JurgenRathlev.innounp_Microsoft.Winget.Source_8wekyb3d8bbwe\innounp.exe' }
foreach ($path in @($iscc, $innounp)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing packaging input: $path" }
}
$commit = & git -C $repoRoot rev-parse HEAD
if ($LASTEXITCODE -ne 0) { throw 'Unable to resolve packaging commit' }
$dirty = & git -C $repoRoot status --porcelain
if ($LASTEXITCODE -ne 0) { throw 'Unable to inspect packaging source state' }
if ($dirty -and -not $AllowDirtySource) { throw 'Commit reviewed source changes before packaging, or pass -AllowDirtySource for a local acceptance package' }
$sourceDescription = if ($dirty) {
    "$commit + uncommitted working-tree changes"
} else {
    $commit
}
if (-not $IncludeWallpaperValidationRuntime) {
    throw 'Wallpaper runtime is validation-only until mpv provenance and dependency licenses are complete; use -IncludeWallpaperValidationRuntime for the explicitly labeled local acceptance package'
}
if ($WallpaperValidationOnly -and -not $IncludeWallpaperValidationRuntime) {
    throw 'WallpaperValidationOnly requires IncludeWallpaperValidationRuntime'
}
# Bind the shipped products and statically linked probes to this clean checkout.
# A passing probe alone cannot prove an older LumeShell.exe contains the change.
New-Item -ItemType Directory -Force -Path $packageRoot | Out-Null
$configureLog = Join-Path $packageRoot 'release-configure.log'
$buildLog = Join-Path $packageRoot 'release-build.log'
$identityReuseVersion = ''
if ($NotificationIdentityPackage) {
    # Inspect only a signed, bounded sparse identity and validate every expected
    # capability/asset through the existing checks after CMake configuration.
    . (Join-Path $repoRoot 'native-rebuild\packaging\notification-identity\Identity-Common.ps1')
    $identityReusePath = (Resolve-Path -LiteralPath $NotificationIdentityPackage).Path
    if ((Get-AuthenticodeSignature -LiteralPath $identityReusePath).Status -ne 'Valid') { throw 'Reused notification identity signature is not valid.' }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $identityReuseArchive = [IO.Compression.ZipFile]::OpenRead($identityReusePath)
    try {
        $identityReuseEntries = @($identityReuseArchive.Entries | Where-Object { $_.FullName -ceq 'AppxManifest.xml' })
        if ($identityReuseEntries.Count -ne 1 -or $identityReuseEntries[0].Length -gt 65536) { throw 'Invalid reused identity manifest.' }
        $identityReuseStream = $identityReuseEntries[0].Open()
        try { $identityReuseManifest = Read-LumeIdentityXml $identityReuseStream } finally { $identityReuseStream.Dispose() }
        $identityReuseVersion = [string]$identityReuseManifest.Package.Identity.Version
        if ($identityReuseVersion -notmatch '^\d+\.\d+\.\d+\.\d+$') { throw 'Invalid reused identity version.' }
    } finally { $identityReuseArchive.Dispose() }
}
$identityReuseArgument = '-DLUME_NOTIFICATION_IDENTITY_REUSE_VERSION=' + $identityReuseVersion
$taskbarSource = Join-Path $repoRoot 'native-rebuild/vendor/taskbar-runtime/2026.1'
$signedTaskbarArgument = '-DLUME_SIGNED_TASKBAR_SOURCE:PATH='
if ($codeSigningEnabled) {
    $signingCMakeCache = Join-Path $packageRoot 'signing-publisher.cmake'
    Write-LumeSigningCMakeCache -Context $codeSigningContext -Path $signingCMakeCache
    $signedTaskbarSource = Join-Path $packageRoot 'signed-taskbar-runtime'
    & {
        foreach ($record in (New-LumeSignedTaskbarPayload -SourceDirectory $taskbarSource -DestinationDirectory $signedTaskbarSource -Context $codeSigningContext)) {
            $codeSigningRecords.Add($record)
        }
    } *> (Join-Path $packageRoot 'signing-taskbar.log')
    $taskbarSource = $signedTaskbarSource
    $signedTaskbarArgument += $signedTaskbarSource
    & cmake --preset windows-release -S (Join-Path $repoRoot 'native-rebuild') -C $signingCMakeCache $identityReuseArgument $signedTaskbarArgument *> $configureLog
} else {
    & cmake --preset windows-release -S (Join-Path $repoRoot 'native-rebuild') $identityReuseArgument $signedTaskbarArgument *> $configureLog
}
if ($LASTEXITCODE -ne 0) { Get-Content -LiteralPath $configureLog -Tail 50; throw 'Release configure failed before packaging' }
Complete-PackagePhase 'configure-and-prerequisites'
& cmake --build $releaseRoot --parallel 5 *> $buildLog
if ($LASTEXITCODE -ne 0) { Get-Content -LiteralPath $buildLog -Tail 60; throw 'Release build failed before packaging' }
Complete-PackagePhase 'release-build'
if ($codeSigningEnabled) {
    # Sign only Lume-owned products, after all linking and before staging or
    # payload hashes. Dependency/probe bytes remain untouched.
    $productSigningLog = Join-Path $packageRoot 'signing-products.log'
    try {
        & {
            foreach ($relative in $ownedProducts) {
                $record = Invoke-LumeCodeSignFile -Path (Join-Path $releaseRoot $relative) -Context $codeSigningContext
                Add-Member -InputObject $record -NotePropertyName role -NotePropertyValue 'owned-product'
                Add-Member -InputObject $record -NotePropertyName relativePath -NotePropertyValue $relative
                $codeSigningRecords.Add($record)
            }
        } *> $productSigningLog
    } catch { Get-Content -LiteralPath $productSigningLog -Tail 25; throw }
    $NotificationIdentityPackage = Join-Path $packageRoot 'Lume.NotificationIdentity.msix'
    $identitySigningArguments = @{
        IdentityDirectory = Join-Path $releaseRoot 'notification-identity'
        OutputPath = $NotificationIdentityPackage
        CertificateThumbprint = $codeSigningContext.Thumbprint
        CertificateStoreLocation = $codeSigningContext.CertificateStoreLocation
        TimestampUrl = $codeSigningContext.TimestampUrl
        SignToolPath = $codeSigningContext.SignToolPath
    }
    if ($MakeAppxPath) { $identitySigningArguments.MakeAppxPath = $MakeAppxPath }
    $identitySigningLog = Join-Path $packageRoot 'signing-notification-identity.log'
    try {
        & (Join-Path $repoRoot 'native-rebuild\packaging\notification-identity\Build-NotificationIdentityPackage.ps1') @identitySigningArguments *> $identitySigningLog
        $record = Assert-LumeSignedFile -Path $NotificationIdentityPackage -Context $codeSigningContext
        Add-Member -InputObject $record -NotePropertyName role -NotePropertyValue 'notification-identity'
        Add-Member -InputObject $record -NotePropertyName relativePath -NotePropertyValue 'notification-identity/Lume.NotificationIdentity.msix'
        $codeSigningRecords.Add($record)
    } catch { Get-Content -LiteralPath $identitySigningLog -Tail 25; throw }
    Complete-PackagePhase 'product-and-identity-signing'
}
foreach ($path in @((Join-Path $releaseRoot 'ui\index.html'), (Join-Path $releaseRoot 'lume-webview-page-window-test.exe'))) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing built packaging input: $path" }
}
# This x86 test binary is only used by interactive acceptance. The shipped
# x86 hosts/hooks already come from the normal Release build; do not rebuild
# a separate verification-only tree on every isolated acceptance package.
$animationTools = $null
if (-not $WallpaperValidationOnly) {
    do {
        $animationTools = Join-Path $repoRoot ('build-artifacts\av-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
    } while (Test-Path -LiteralPath $animationTools)
    $animationTools | Set-Content -LiteralPath (Join-Path $packageRoot 'minimize-verification-path.txt') -Encoding utf8
    & (Join-Path $repoRoot 'native-rebuild/platform/windows/minimize_animation/build-minimize-hosts.ps1') `
        -OutputDirectory $animationTools -Architecture 32 -IncludeVerification
}
Complete-PackagePhase 'interactive-animation-build'
$licenseRoot = Join-Path $repoRoot 'native-rebuild\licenses'
$licenses = @('dr-flac-LICENSE.txt', 'dr-flac-SOURCES.md', 'lunar-javascript-LICENSE.txt', 'lunar-javascript-SOURCES.md', 'nlohmann-json-LICENSE.txt', 'nlohmann-json-SOURCES.md',
  'opencc-data-LICENSE.txt', 'opencc-data-SOURCES.md', 'opencc-js-LICENSE.txt', 'opencc-js-THIRD_PARTY_LICENSES.md')
$musicOnlineNotices = [ordered]@{
    'ONLINE_PROVENANCE.md' = 'native-rebuild/platform/windows/music_providers/ONLINE_PROVENANCE.md'
    'Folia-AGPL-3.0.txt' = 'native-rebuild/ui/music-visualizers/vendor/licenses/Folia-AGPL-3.0.txt'
    'Folia-NOTICE.md' = 'native-rebuild/ui/music-visualizers/vendor/licenses/Folia-NOTICE.md'
    'FOLIA-PLAYBACK-SOURCES.md' = 'native-rebuild/platform/windows/music_providers/FOLIA-PLAYBACK-SOURCES.md'
    'NETEASE-API-LICENSE.txt' = 'native-rebuild/platform/windows/music_providers/NETEASE-API-LICENSE.txt'
    'miniz-LICENSE.txt' = 'native-rebuild/vendor/miniz/LICENSE'
    'miniz-SOURCES.md' = 'native-rebuild/vendor/miniz/SOURCES.md'
}
$focusedReleaseProbes = @(
  [pscustomobject]@{name='lume-ui-integrity-test'; mode=''},
  [pscustomobject]@{name='lume-application-settings-protocol-test'; mode=''},
  [pscustomobject]@{name='lume-application-settings-file-test'; mode=''},
  [pscustomobject]@{name='lume-application-settings-session-test'; mode='data-directory-only'},
  [pscustomobject]@{name='lume-local-settings-file-store-test'; mode=''},
  [pscustomobject]@{name='lume-desktop-settings-account-test'; mode=''},
  [pscustomobject]@{name='lume-control-center-native-test'; mode=''},
  [pscustomobject]@{name='lume-application-tray-menu-test'; mode=''},
  [pscustomobject]@{name='lume-desktop-dock-settings-test'; mode=''},
  [pscustomobject]@{name='lume-dock-context-menu-test'; mode=''},
  [pscustomobject]@{name='lume-dock-interaction-test'; mode=''},
  [pscustomobject]@{name='lume-dock-application-layer-test'; mode=''},
  [pscustomobject]@{name='lume-organizer-drop-target-test'; mode=''},
  [pscustomobject]@{name='lume-organizer-icons-test'; mode=''},
  [pscustomobject]@{name='lume-organizer-session-test'; mode='large-collection'},
  [pscustomobject]@{name='lume-desktop-icons-session-test'; mode='persistence-only'},
  [pscustomobject]@{name='lume-taskbar-runtime-test'; mode=''},
  [pscustomobject]@{name='lume-taskbar-session-test'; mode=''},
  [pscustomobject]@{name='lume-taskbar-payload-test'; mode=''},
  [pscustomobject]@{name='lume-taskbar-frameworks-test'; mode=''},
  [pscustomobject]@{name='lume-installer-shutdown-test'; mode=''},
  [pscustomobject]@{name='lume-application-settings-installer-test'; mode=''},
  [pscustomobject]@{name='lume-shell-activation-test'; mode=''}
)
foreach ($name in $licenses) {
    if (-not (Test-Path -LiteralPath (Join-Path $licenseRoot $name) -PathType Leaf)) { throw "Missing license: $name" }
}
foreach ($relative in $musicOnlineNotices.Values) {
    if (-not (Test-Path -LiteralPath (Join-Path $repoRoot $relative) -PathType Leaf)) {
        throw "Missing native music online provenance or license: $relative"
    }
}
$probeManifestPath = Join-Path $releaseRoot 'acceptance-probes-Release.json'
$probeManifest = Get-Content -LiteralPath $probeManifestPath -Raw | ConvertFrom-Json
Copy-Item -LiteralPath $probeManifestPath -Destination (Join-Path $packageRoot 'acceptance-probes-Release.json')
$probeSources = @{}
foreach ($name in (@('lume-webview-page-window-test', 'lume-organizer-icon-fixture') + @($focusedReleaseProbes.name | Sort-Object -Unique))) {
    $property = $probeManifest.PSObject.Properties[$name]
    if (-not $property) { throw "Acceptance target missing from current CMake manifest: $name" }
    $source = [string]$property.Value
    $expectedRoot = $releaseRoot
    $source = [IO.Path]::GetFullPath($source)
    $rootPrefix = [IO.Path]::GetFullPath($expectedRoot).TrimEnd('\', '/') + [IO.Path]::DirectorySeparatorChar
    if (-not $source.StartsWith($rootPrefix, [StringComparison]::OrdinalIgnoreCase) -or
        -not (Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Missing or out-of-checkout acceptance target: $name ($source)"
    }
    $probeSources[$name] = $source
}
$probeSources.GetEnumerator() | Sort-Object Name | ForEach-Object {
    [ordered]@{ target = $_.Name; source = $_.Value; sha256 = (Get-FileHash -LiteralPath $_.Value -Algorithm SHA256).Hash }
} | ConvertTo-Json -Depth 3 | Set-Content -LiteralPath (Join-Path $packageRoot 'acceptance-probe-hashes.json') -Encoding utf8
$probeHashes = @{}
foreach ($entry in (Get-Content -LiteralPath (Join-Path $packageRoot 'acceptance-probe-hashes.json') -Raw | ConvertFrom-Json)) {
    $probeHashes[$entry.target] = $entry.sha256
}
New-Item -ItemType Directory -Force -Path $stage, $outputRoot, $extractRoot, (Split-Path $output -Parent) | Out-Null
$products = @('LumeLauncher.exe', 'LumeShell.exe', 'LumeIconHost.exe', 'LumeGlass.dll', 'LumeGlass.NOTICE',
  'WebView2Loader.dll', 'WebView2-LICENSE.txt', 'WebView2-NOTICE.txt',
  'LumeMinimizeHost32.exe', 'LumeMinimizeHost64.exe', 'LumeMinimizeHook32.dll', 'LumeMinimizeHook64.dll',
  'LumeMinimize.NOTICE.md', 'LumeMinimize.SOURCES.md')
foreach ($name in $products) {
    Copy-Item -LiteralPath (Join-Path $releaseRoot $name) -Destination (Join-Path $stage $name)
}
$notificationIdentityRoot = Join-Path $releaseRoot 'notification-identity'
$notificationIdentityEnabled = Select-String -LiteralPath (Join-Path $releaseRoot 'CMakeCache.txt') -Pattern '^LUME_NOTIFICATION_IDENTITY:BOOL=ON$' -Quiet
$notificationIdentityMode = 'metadata-only-not-user-ready'
$notificationIdentityPackageHash = $null
if ($notificationIdentityEnabled) {
    $identityFiles = @('AppxManifest.xml', 'identity-config.json', 'README.md', 'Identity-Common.ps1',
        'Register-NotificationIdentity.ps1', 'Remove-NotificationIdentity.ps1',
        'Assets\Square44x44Logo.png', 'Assets\Square150x150Logo.png', 'Assets\StoreLogo.png')
    foreach ($relative in $identityFiles) {
        $identitySource = Join-Path $notificationIdentityRoot $relative
        if (-not (Test-Path -LiteralPath $identitySource -PathType Leaf)) { throw "Missing optional identity payload: $relative" }
        $identityDestination = Join-Path $stage ('notification-identity\' + $relative)
        New-Item -ItemType Directory -Force -Path (Split-Path $identityDestination -Parent) | Out-Null
        Copy-Item -LiteralPath $identitySource -Destination $identityDestination
    }
    # AppInfo/taskbar visual assets of the sparse identity resolve relative to
    # ExternalLocation, even though its manifest is in notification-identity.
    . (Join-Path $notificationIdentityRoot 'Identity-Common.ps1')
    $identityManifestStream = [IO.File]::OpenRead((Join-Path $notificationIdentityRoot 'AppxManifest.xml'))
    try { $identityManifest = Read-LumeIdentityXml $identityManifestStream } finally { $identityManifestStream.Dispose() }
    Copy-LumeIdentityExternalAssets $identityManifest $notificationIdentityRoot $stage
}
if ($NotificationIdentityPackage) {
    if (-not $notificationIdentityEnabled) { throw 'Signed notification identity requires LUME_NOTIFICATION_IDENTITY=ON in the compiled Shell.' }
    . (Join-Path $notificationIdentityRoot 'Identity-Common.ps1')
    $compiledIdentityConfig = Get-Content -LiteralPath (Join-Path $notificationIdentityRoot 'identity-config.json') -Raw | ConvertFrom-Json
    $validatedIdentityPackage = Assert-LumeSignedIdentityPackage $NotificationIdentityPackage $compiledIdentityConfig
    if ($identityReuseVersion -and $identityReuseManifest.OuterXml -cne $identityManifest.OuterXml) {
        throw 'Reused notification identity metadata differs from the compiled manifest; sign an updated identity instead.'
    }
    $stagedIdentityPackage = Join-Path $stage 'notification-identity\Lume.NotificationIdentity.msix'
    Copy-Item -LiteralPath $validatedIdentityPackage -Destination $stagedIdentityPackage
    $notificationIdentityPackageHash = (Get-FileHash -LiteralPath $stagedIdentityPackage -Algorithm SHA256).Hash
    if ($notificationIdentityPackageHash -ne (Get-FileHash -LiteralPath $validatedIdentityPackage -Algorithm SHA256).Hash) {
        throw 'Signed notification identity package changed during staging.'
    }
    $notificationIdentityMode = 'signed-auto-registration'
} elseif (-not $WallpaperValidationOnly) {
    throw 'A user-ready notification installer requires -NotificationIdentityPackage <trusted signed MSIX>. Metadata-only output is limited to local validation mode.'
}
$webViewRuntimeManifestPath = Join-Path $repoRoot 'native-rebuild\packaging\webview2-runtime.json'
$webViewRuntime = Get-Content -LiteralPath $webViewRuntimeManifestPath -Raw | ConvertFrom-Json
if ($webViewRuntime.architecture -ne 'bootstrapper' -or
    $webViewRuntime.installerFile -ne 'MicrosoftEdgeWebView2Setup.exe' -or
    $webViewRuntime.url -notmatch '^https://go\.microsoft\.com/' -or
    $webViewRuntime.sha256 -notmatch '^[A-F0-9]{64}$') {
    throw 'Invalid WebView2 runtime provenance manifest'
}
$webViewRuntimeRoot = Join-Path $repoRoot 'build-artifacts\dependencies\webview2-runtime'
$webViewRuntimeInstaller = Join-Path $webViewRuntimeRoot $webViewRuntime.installerFile
if (-not (Test-Path -LiteralPath $webViewRuntimeInstaller -PathType Leaf)) {
    New-Item -ItemType Directory -Force -Path $webViewRuntimeRoot | Out-Null
    $download = $webViewRuntimeInstaller + '.download-' + [guid]::NewGuid().ToString('N')
    try {
        Invoke-WebRequest -Uri $webViewRuntime.url -OutFile $download -UseBasicParsing
        $signature = Get-AuthenticodeSignature -FilePath $download
        if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'CN=Microsoft Corporation') {
            throw 'Downloaded WebView2 runtime installer is not signed by Microsoft Corporation'
        }
        Move-Item -LiteralPath $download -Destination $webViewRuntimeInstaller
    } finally {
        if (Test-Path -LiteralPath $download -PathType Leaf) { Remove-Item -LiteralPath $download -Force }
    }
}
if ((Get-FileHash -LiteralPath $webViewRuntimeInstaller -Algorithm SHA256).Hash -ne $webViewRuntime.sha256) {
    throw "Unexpected WebView2 runtime hash: $webViewRuntimeInstaller"
}
Copy-Item -LiteralPath $webViewRuntimeInstaller -Destination (Join-Path $stage $webViewRuntime.installerFile)
$runtimeRoot = if ($WallpaperRuntimeRoot) {
    [IO.Path]::GetFullPath($WallpaperRuntimeRoot)
} else {
    Join-Path $repoRoot 'build-artifacts\native-rebuild\wallpaper-runtime'
}
$allowedRuntimeRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot 'build-artifacts\native-rebuild\wallpaper-runtime')).TrimEnd('\', '/')
if (-not $runtimeRoot.Equals($allowedRuntimeRoot, [StringComparison]::OrdinalIgnoreCase) -and
    -not $runtimeRoot.StartsWith($allowedRuntimeRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Wallpaper runtime must remain under the repository validation directory: $runtimeRoot"
}
$runtimeExpectedHashes = @{
    'mpv.exe' = '3BA74E88277E76E830967BEA421E63492A43603F6950858B1217CC57C2D1A4E5'
    'd3dcompiler_43.dll' = '4B074A3976399DC735484F5D43D04B519B7BDEE8AC719D9AB8ED6BD4E6BE0345'
}
foreach ($runtimeFile in $runtimeExpectedHashes.Keys) {
    $runtimeSource = Join-Path $runtimeRoot $runtimeFile
    if (-not (Test-Path -LiteralPath $runtimeSource -PathType Leaf)) {
        throw "Missing validation wallpaper runtime input: $runtimeSource"
    }
    $runtimeHash = (Get-FileHash -LiteralPath $runtimeSource -Algorithm SHA256).Hash
    if ($runtimeHash -ne $runtimeExpectedHashes[$runtimeFile]) {
        throw "Unexpected validation wallpaper runtime hash: $runtimeFile ($runtimeHash)"
    }
    $runtimeDestination = Join-Path $stage ("wallpaper-runtime\$runtimeFile")
    New-Item -ItemType Directory -Force -Path (Split-Path $runtimeDestination -Parent) | Out-Null
    Copy-Item -LiteralPath $runtimeSource -Destination $runtimeDestination
}
# Lume's own mpv plugin (built here) reads protected wallpapers over a named pipe.
Copy-Item -LiteralPath (Join-Path $releaseRoot 'lume-mpv-stream.dll') -Destination (Join-Path $stage 'wallpaper-runtime\lume-mpv-stream.dll')
$auditFiles = @('player-provenance.json', 'provenance-audit.json', 'REVIEW-HANDOFF.txt')
if (@($auditFiles | Where-Object { -not (Test-Path -LiteralPath (Join-Path $runtimeRoot $_) -PathType Leaf) }).Count -eq 0) {
    $auditRoot = Join-Path $packageRoot 'wallpaper-runtime-audit'
    New-Item -ItemType Directory -Force -Path $auditRoot | Out-Null
    foreach ($auditFile in $auditFiles) {
        Copy-Item -LiteralPath (Join-Path $runtimeRoot $auditFile) -Destination (Join-Path $auditRoot $auditFile)
    }
} else {
    Write-Warning 'Wallpaper runtime audit sidecars are unavailable; pinned payload hashes remain required and formal-release provenance remains pending.'
}
$runtimeHash = (Get-FileHash -LiteralPath (Join-Path $stage 'wallpaper-runtime\mpv.exe') -Algorithm SHA256).Hash
$runtimeNotice = @"
Lume 壁纸本机验收运行时

本目录只用于本机功能验收，不代表正式商业发行载荷。
播放器来自原版只读目录的验证副本，完整 mpv/FFmpeg/libplacebo 构建来源和依赖许可仍在审计。
请在正式发行前完成来源、哈希、依赖和许可证核对。

mpv.exe SHA-256: $runtimeHash
"@
$runtimeNotice | Set-Content -LiteralPath (Join-Path $stage 'wallpaper-runtime\VALIDATION-ONLY.txt') -Encoding utf8
# Keep the narrowly pinned taskbar dependency complete without copying a stale
# build directory or allowing extra executables into the installer.
$taskbarFiles = @('LICENSE.md', 'NOTICE.md', 'SOURCE.md', 'lume-taskbar-core.patch', 'settings.json', 'SHA256SUMS.txt',
    'MSVC-RUNTIME-LICENSE.docx', 'MSVC-RUNTIME-SOURCES.md', 'MSVC-RUNTIME-DEPENDENCIES.json',
    'FRAMEWORKS-SOURCES.md', 'WINUI-LICENSE.txt')
foreach ($architecture in @('x64', 'arm64')) {
    foreach ($file in @('LumeTaskbarCore.exe', 'ExplorerHooks.dll', 'ExplorerTAP.dll', 'ProgramLog.dll',
        'Xaml.dll', 'resources.pri', 'Assets/SplashScreen.jpeg', 'Assets/SplashScreen.scale-400.jpeg',
        'msvcp140.dll', 'msvcp140_atomic_wait.dll', 'vcruntime140.dll',
        'frameworks/VCLibs.appx', 'frameworks/Microsoft.UI.Xaml.2.8.appx')) {
        $taskbarFiles += "$architecture/$file"
    }
    if ($architecture -eq 'x64') { $taskbarFiles += 'x64/vcruntime140_1.dll' }
}
foreach ($relative in $taskbarFiles) {
    $source = Join-Path $taskbarSource $relative
    $builtFile = Join-Path $releaseRoot ('taskbar-runtime/' + $relative)
    if (-not (Test-Path -LiteralPath $builtFile -PathType Leaf) -or
        (Get-FileHash -LiteralPath $builtFile).Hash -ne (Get-FileHash -LiteralPath $source).Hash) {
        throw "Stale pinned taskbar payload: $relative"
    }
    $destination = Join-Path $stage ('taskbar-runtime/' + $relative)
    New-Item -ItemType Directory -Force -Path (Split-Path $destination -Parent) | Out-Null
    Copy-Item -LiteralPath $builtFile -Destination $destination
}
# Use the build's UI manifest so packaging and Release share one resource policy.
$uiSource = Join-Path $repoRoot 'native-rebuild\ui'
$uiInstallChecks = [Collections.Generic.List[string]]::new()
foreach ($relative in Get-Content -LiteralPath (Join-Path $releaseRoot 'ui/payload-manifest.txt')) {
    if (-not $relative -or $relative -match '(^/|(^|/)\.\.(/|$)|:|\\)') { throw "Invalid UI manifest entry: $relative" }
    if ($relative -match '(^|/)(build-artifacts|test-results|playwright-report|coverage|\.cache|verification|evidence|tests|tools|node_modules)(/|$)') {
        throw "Development artifact must not enter the installer or recovery UI: $relative"
    }
    $sourceUi = Join-Path $uiSource $relative
    $builtUi = Join-Path $releaseRoot ('ui/' + $relative)
    if (-not (Test-Path -LiteralPath $builtUi -PathType Leaf) -or (Get-FileHash -LiteralPath $builtUi).Hash -ne (Get-FileHash -LiteralPath $sourceUi).Hash) { throw "Stale Release UI: $relative" }
    $destination = Join-Path $stage ('ui/' + $relative)
    New-Item -ItemType Directory -Force -Path (Split-Path $destination -Parent) | Out-Null
    Copy-Item -LiteralPath $builtUi -Destination $destination
    $recoveryDestination=Join-Path $stage ('ui-recovery/' + $relative)
    New-Item -ItemType Directory -Force -Path (Split-Path $recoveryDestination -Parent) | Out-Null
    Copy-Item -LiteralPath $builtUi -Destination $recoveryDestination
    $expectedUiHash=(Get-FileHash -LiteralPath $builtUi -Algorithm SHA256).Hash.ToLowerInvariant()
    $pascalRelative=$relative.Replace('/', '\').Replace("'", "''")
    $uiInstallChecks.Add("  VerifyInstalledUiFile('ui\$pascalRelative', '$expectedUiHash');")
    $uiInstallChecks.Add("  VerifyInstalledUiFile('ui-recovery\$pascalRelative', '$expectedUiHash');")
}
$uiIntegrityChecksFile=Join-Path $packageRoot 'ui-integrity-checks.iss'
$uiInstallChecks | Set-Content -LiteralPath $uiIntegrityChecksFile -Encoding utf8
'Lume UI integrity boundary' | Set-Content -LiteralPath (Join-Path $stage 'ui-integrity.stamp') -Encoding ascii
Copy-Item -LiteralPath (Join-Path $repoRoot 'native-rebuild\platform\windows\widget_ui\LICENSE') -Destination (Join-Path $stage 'WidgetUI-LICENSE.txt')
Copy-Item -LiteralPath (Join-Path $repoRoot 'native-rebuild\platform\windows\widget_ui\SOURCES.md') -Destination (Join-Path $stage 'WidgetUI-SOURCES.md')
New-Item -ItemType Directory -Force -Path (Join-Path $stage 'licenses') | Out-Null
foreach ($name in $licenses) { Copy-Item -LiteralPath (Join-Path $licenseRoot $name) -Destination (Join-Path $stage ('licenses/' + $name)) }
$musicOnlineNoticeRoot = Join-Path $stage 'licenses/music-online'
New-Item -ItemType Directory -Force -Path $musicOnlineNoticeRoot | Out-Null
foreach ($entry in $musicOnlineNotices.GetEnumerator()) {
    Copy-Item -LiteralPath (Join-Path $repoRoot $entry.Value) -Destination (Join-Path $musicOnlineNoticeRoot $entry.Key)
}
Copy-Item -LiteralPath (Join-Path $repoRoot 'native-rebuild\packaging\AcceptanceNotes-seven-features.txt') -Destination (Join-Path $stage 'AcceptanceNotes.txt')
Add-Content -LiteralPath (Join-Path $stage 'AcceptanceNotes.txt') -Value ("`r`nSource: " + $sourceDescription) -Encoding utf8
Add-Content -LiteralPath (Join-Path $stage 'AcceptanceNotes.txt') -Value ("notification-identity=" + $notificationIdentityMode) -Encoding utf8
Add-Content -LiteralPath (Join-Path $stage 'AcceptanceNotes.txt') -Value '内置音乐播放器已停用。桌面音乐组件继续控制 Windows 系统媒体会话。安装包移除 Folia/Node 运行环境。' -Encoding utf8
if ($codeSigningEnabled) {
    Add-Content -LiteralPath (Join-Path $stage 'AcceptanceNotes.txt') -Value ("code-signing=selected-certificate; publisher=" + $codeSigningContext.Subject) -Encoding utf8
}
if ($notificationIdentityPackageHash) {
    Add-Content -LiteralPath (Join-Path $stage 'AcceptanceNotes.txt') -Value ("notification-identity-package-sha256=" + $notificationIdentityPackageHash) -Encoding utf8
    Add-Content -LiteralPath (Join-Path $stage 'AcceptanceNotes.txt') -Value '安装器将在启动 Lume 前，以原登录用户验证并注册受信签名的通知身份包；Windows 通知访问权限仍需用户主动选择。签名包存在不代表已完成实际安装、升级和各用户授权验收。' -Encoding utf8
} else {
    Add-Content -LiteralPath (Join-Path $stage 'AcceptanceNotes.txt') -Value '本包只有通知身份元数据，未携带受信签名 MSIX，不会自动注册身份。面向普通用户的即时通知部署尚未就绪；本机开发身份实测不能作为所有用户秒接收的证据。现有桌面接收路径继续作为后备。' -Encoding utf8
}
if ($WallpaperValidationOnly) {
    Add-Content -LiteralPath (Join-Path $stage 'AcceptanceNotes.txt') -Value @"

本包为本机验收模式。校验模式：$VerificationMode。每包重新检查完整解包、所有载荷哈希、壁纸播放器、WebView2 首屏/关闭及安装退出。Incremental 发布验收运行覆盖本次改动重点的精简探针，并只复用 24 小时内代码、依赖和环境完全相同且成功的记录。Quick 会跳过部分重点探针，只供本机快速检查。执行和复用项目见 probe-results.json。
清单之外依赖当前桌面状态的组件交互、本地资料旧密文迁移以及真实账号授权不在本轮范围内，不能据此声称这些路径已完成验收。
本地图片缩略图及已授权当前目录条目的LUMEWP01到LUMEWP02转换已实现；旧库自动发现/清单导入、视频缩略图仍未完成。包内背景测试未传历史夹具，旧密文迁移专项跳过。
"@ -Encoding utf8
}
$iss = Join-Path $repoRoot 'native-rebuild\packaging\LumeSetup.iss'
$icon = Join-Path $repoRoot 'native-rebuild\packaging\lume.ico'
$shutdownHelper = Join-Path $releaseRoot 'LumeSetupShutdown.exe'
Complete-PackagePhase 'stage-and-source-hashes'
$notificationIdentityHashArgument = if ($notificationIdentityPackageHash) { $notificationIdentityPackageHash } else { '' }
$isccArguments = @("/DSourceDir=$stage", "/DOutputDir=$outputRoot", "/DOutputBaseFilename=$([IO.Path]::GetFileNameWithoutExtension($outputName))",
    "/DIconFile=$icon", "/DShutdownHelperFile=$shutdownHelper", "/DWebView2RuntimeInstallerFile=$webViewRuntimeInstaller",
    "/DUiIntegrityChecksFile=$uiIntegrityChecksFile", "/DNotificationIdentityPackageSha256=$notificationIdentityHashArgument")
# A build to try out is compressed in parallel blocks: a little larger, much
# sooner. The other modes keep the single solid stream.
if ($VerificationMode -eq 'Quick') { $isccArguments += '/DLumeParallelCompression=1' }
if ($codeSigningEnabled) {
    $callbackEvidence = Join-Path $packageRoot 'signing-compiler-callbacks'
    $signedUninstallerDirectory = Join-Path $packageRoot 'signed-uninstallers'
    New-Item -ItemType Directory -Path $callbackEvidence, $signedUninstallerDirectory -Force | Out-Null
    $signingConfigurationPath = Join-Path $packageRoot 'signing-configuration.json'
    $signingConfiguration = [ordered]@{
        Thumbprint=$codeSigningContext.Thumbprint; Subject=$codeSigningContext.Subject
        CertificateStoreLocation=$codeSigningContext.CertificateStoreLocation
        TimestampUrl=$codeSigningContext.TimestampUrl; SignToolPath=$codeSigningContext.SignToolPath
        EvidenceDirectory=$callbackEvidence
    }
    $signingConfiguration | ConvertTo-Json -Depth 3 | Set-Content -LiteralPath $signingConfigurationPath -Encoding utf8
    $signingPowerShell = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    if (-not (Test-Path -LiteralPath $signingPowerShell -PathType Leaf)) { throw 'Windows PowerShell is required for the Inno signing callback.' }
    $innoSigningCommand = New-LumeInnoSigningCommand -PowerShellPath $signingPowerShell `
        -HelperPath (Join-Path $repoRoot 'native-rebuild\tools\signing\Invoke-FileSigning.ps1')
    $isccArguments += @('/DLumeCodeSigning=1', "/DSignedUninstallerDirectory=$signedUninstallerDirectory", ('/SLumeSign=' + $innoSigningCommand))
}
$isccArguments += $iss
$previousSigningConfiguration = [Environment]::GetEnvironmentVariable('LUME_SIGNING_CONFIGURATION', 'Process')
try {
    if ($codeSigningEnabled) { [Environment]::SetEnvironmentVariable('LUME_SIGNING_CONFIGURATION', $signingConfigurationPath, 'Process') }
    & $iscc @isccArguments
    $compilerExitCode = $LASTEXITCODE
} finally {
    [Environment]::SetEnvironmentVariable('LUME_SIGNING_CONFIGURATION', $previousSigningConfiguration, 'Process')
}
if ($compilerExitCode -ne 0) { throw "Inno compilation failed: $compilerExitCode" }
Complete-PackagePhase 'installer-compression'
$built = Join-Path $outputRoot $outputName
if ($codeSigningEnabled) {
    $record = Assert-LumeSignedFile -Path $built -Context $codeSigningContext
    Add-Member -InputObject $record -NotePropertyName role -NotePropertyValue 'installer'
    Add-Member -InputObject $record -NotePropertyName relativePath -NotePropertyValue $outputName
    $codeSigningRecords.Add($record)
    $compilerSigningRecords = @(Get-ChildItem -LiteralPath $callbackEvidence -Filter '*.json' -File | ForEach-Object {
        Get-Content -LiteralPath $_.FullName -Raw | ConvertFrom-Json
    })
    $uninstallerPrefix = [IO.Path]::GetFullPath($signedUninstallerDirectory).TrimEnd('\','/') + [IO.Path]::DirectorySeparatorChar
    $uninstallerRecords = @($compilerSigningRecords | Where-Object {
        ([IO.Path]::GetFullPath([string]$_.path)).StartsWith($uninstallerPrefix, [StringComparison]::OrdinalIgnoreCase)
    })
    if ($uninstallerRecords.Count -eq 0) { throw 'Inno produced no retained, signed uninstaller template evidence.' }
    foreach ($uninstallerRecord in $uninstallerRecords) {
        $record = Assert-LumeRetainedSigningRecord -Record $uninstallerRecord -Context $codeSigningContext -EvidenceDirectory $callbackEvidence
        Add-Member -InputObject $record -NotePropertyName role -NotePropertyValue 'uninstaller-template'
        Add-Member -InputObject $record -NotePropertyName compilerInputPath -NotePropertyValue $uninstallerRecord.path
        Add-Member -InputObject $record -NotePropertyName relativePath -NotePropertyValue ('signing-compiler-callbacks/' + [IO.Path]::GetFileName($record.path))
        $codeSigningRecords.Add($record)
    }
    Complete-PackagePhase 'installer-and-uninstaller-signature-verification'
}
# A full extraction already decodes and checks the compressed data. The old
# -t followed by -x decompressed the same archive twice. Keep extraction and
# the independent SHA-256 comparison of every extracted file.
& $innounp -x -q -b "-d$extractRoot" $built
if ($LASTEXITCODE -ne 0) { throw 'Installer extraction failed' }
Complete-PackagePhase 'installer-extraction'
$extractedShutdownHelper = Join-Path $extractRoot '{tmp}\LumeSetupShutdown.exe'
if ((Get-FileHash -LiteralPath $shutdownHelper).Hash -ne (Get-FileHash -LiteralPath $extractedShutdownHelper).Hash) {
    throw 'Installer shutdown helper payload mismatch'
}
Get-FileHash -LiteralPath $shutdownHelper, $extractedShutdownHelper |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $packageRoot 'installer-shutdown-helper-hashes.json') -Encoding utf8
foreach ($file in Get-ChildItem -LiteralPath $stage -Recurse -File) {
    $relative = $file.FullName.Substring($stage.Length + 1)
    $payloadRoot = if ($relative -eq 'MicrosoftEdgeWebView2Setup.exe') { '{tmp}' } else { '{app}' }
    $payload = Join-Path $extractRoot "$payloadRoot\$relative"
    if ((Get-FileHash -LiteralPath $file.FullName).Hash -ne (Get-FileHash -LiteralPath $payload).Hash) { throw "Payload mismatch: $relative" }
}
$applicationStageFiles = @(Get-ChildItem -LiteralPath $stage -Recurse -File | Where-Object { $_.Name -ne 'MicrosoftEdgeWebView2Setup.exe' })
if (@(Get-ChildItem -LiteralPath (Join-Path $extractRoot '{app}') -Recurse -File).Count -ne $applicationStageFiles.Count) { throw 'Unexpected file in installer application payload' }
foreach ($formerMusicPayload in @('music-runtime', 'music-runtime.json', 'LumeMusicHost.exe')) {
    foreach ($payloadRoot in @($stage, (Join-Path $extractRoot '{app}'))) {
        if (Test-Path -LiteralPath (Join-Path $payloadRoot $formerMusicPayload)) {
            throw "Unexpected retired music payload: $formerMusicPayload"
        }
    }
}
Complete-PackagePhase 'all-payload-hashes'
if ($codeSigningEnabled) {
    # Verify the delivered copies themselves as well as the byte-for-byte chain.
    foreach ($relative in $ownedProducts) {
        $installedRelative = switch ($relative) {
            'LumeSetupShutdown.exe' { '{tmp}/LumeSetupShutdown.exe' }
            'lume-mpv-stream.dll' { '{app}/wallpaper-runtime/lume-mpv-stream.dll' }
            default { '{app}/' + $relative }
        }
        $record = Assert-LumeSignedFile -Path (Join-Path $extractRoot $installedRelative) -Context $codeSigningContext
        Add-Member -InputObject $record -NotePropertyName role -NotePropertyValue 'extracted-owned-product'
        Add-Member -InputObject $record -NotePropertyName relativePath -NotePropertyValue $installedRelative
        $codeSigningRecords.Add($record)
    }
    foreach ($relative in (Get-LumeTaskbarSigningFiles)) {
        $installedRelative = '{app}/taskbar-runtime/' + $relative
        $record = Assert-LumeSignedFile -Path (Join-Path $extractRoot $installedRelative) -Context $codeSigningContext
        Add-Member -InputObject $record -NotePropertyName role -NotePropertyValue 'extracted-taskbar-product'
        Add-Member -InputObject $record -NotePropertyName relativePath -NotePropertyValue $installedRelative
        $codeSigningRecords.Add($record)
    }
    $installedIdentityRelative = '{app}/notification-identity/Lume.NotificationIdentity.msix'
    $record = Assert-LumeSignedFile -Path (Join-Path $extractRoot $installedIdentityRelative) -Context $codeSigningContext
    Add-Member -InputObject $record -NotePropertyName role -NotePropertyValue 'extracted-notification-identity'
    Add-Member -InputObject $record -NotePropertyName relativePath -NotePropertyValue $installedIdentityRelative
    $codeSigningRecords.Add($record)
    [ordered]@{schemaVersion=1;subject=$codeSigningContext.Subject;thumbprint=$codeSigningContext.Thumbprint;
        timestampUrl=$codeSigningContext.TimestampUrl;products=@($codeSigningRecords.ToArray());compilerCallbacks=$compilerSigningRecords} |
        ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $packageRoot 'signing-evidence.json') -Encoding utf8
    Complete-PackagePhase 'extracted-product-and-identity-signature-verification'
}
if ($IncludeWallpaperValidationRuntime) {
    $runtimeProbe = Join-Path $extractRoot '{app}\wallpaper-runtime\mpv.exe'
    $runtimeInfo = [System.Diagnostics.ProcessStartInfo]::new()
    $runtimeInfo.FileName = $runtimeProbe
    $runtimeInfo.Arguments = '--no-config --version'
    $runtimeInfo.WorkingDirectory = Join-Path $extractRoot '{app}\wallpaper-runtime'
    $runtimeInfo.UseShellExecute = $false
    $runtimeInfo.CreateNoWindow = $true
    $runtimeInfo.RedirectStandardOutput = $true
    $runtimeInfo.RedirectStandardError = $true
    Set-ProbeEnvironment $runtimeInfo 'PATH' "$env:SystemRoot\System32;$env:SystemRoot"
    $runtimeProcess = [System.Diagnostics.Process]::Start($runtimeInfo)
    try {
        $runtimeStdout = $runtimeProcess.StandardOutput.ReadToEndAsync()
        $runtimeStderr = $runtimeProcess.StandardError.ReadToEndAsync()
        if (-not $runtimeProcess.WaitForExit(20000)) {
            $runtimeProcess.Kill()
            $runtimeProcess.WaitForExit()
            throw 'Packaged wallpaper runtime probe timed out'
        }
        ($runtimeStdout.GetAwaiter().GetResult() + $runtimeStderr.GetAwaiter().GetResult()) |
            Set-Content -LiteralPath (Join-Path $packageRoot 'clean-path-wallpaper-runtime.txt') -Encoding utf8
        if ($runtimeProcess.ExitCode -ne 0) { throw 'Packaged wallpaper runtime probe failed' }
    } finally { $runtimeProcess.Dispose() }
}
Complete-PackagePhase 'wallpaper-runtime-smoke'
# Test executable is copied only to the verification extraction, never to the installer.
Copy-Item -LiteralPath $probeSources['lume-organizer-icon-fixture'] -Destination (Join-Path $extractRoot '{app}\lume-organizer-icon-fixture.exe')
$probe = Join-Path $extractRoot '{app}\lume-webview-page-window-test.exe'
Copy-Item -LiteralPath $probeSources['lume-webview-page-window-test'] -Destination $probe
$info = [System.Diagnostics.ProcessStartInfo]::new()
$info.FileName = $probe
$info.Arguments = ''
$info.WorkingDirectory = Join-Path $extractRoot '{app}'
$info.UseShellExecute = $false
$info.CreateNoWindow = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
Set-ProbeEnvironment $info 'PATH' "$env:SystemRoot\System32;$env:SystemRoot"
$pageDiagnostics = Join-Path $packageRoot 'webview-page-artifacts'
New-Item -ItemType Directory -Force -Path $pageDiagnostics | Out-Null
Set-ProbeEnvironment $info 'LUME_CORNER_DIAGNOSTICS' $pageDiagnostics
$process = [System.Diagnostics.Process]::Start($info)
try {
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit(25000)) {
        $process.Kill(); $process.WaitForExit()
        throw 'Packaged WebView2 first-homepage and composed-corner probe timed out'
    }
    $probeOutput = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
    $probeOutput | Set-Content -LiteralPath (Join-Path $packageRoot 'clean-path-page-test.txt') -Encoding utf8
    if ($process.ExitCode -ne 0) { throw "Packaged WebView2 page failed: $probeOutput" }
} finally {
    $process.Dispose()
    $info.Arguments = ''
    $info.EnvironmentVariables.Remove('LUME_CORNER_DIAGNOSTICS')
}
Complete-PackagePhase 'webview-startup-smoke'
# Both release modes use the same focused scope. Quick is a local build check;
# Incremental additionally requires every selected probe to pass or reuse an
# identical recent pass without skips.
$acceptanceRuns = @($focusedReleaseProbes)
$cacheRoot = Join-Path $repoRoot 'build-artifacts\native-rebuild\package-verification-cache'
$environment = [ordered]@{
    os = [Environment]::OSVersion.Version.ToString()
    user = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    runtime = [Environment]::Version.ToString()
    webview = (Get-ItemProperty 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}' -ErrorAction SilentlyContinue).pv
    graphics = @(Get-CimInstance Win32_VideoController -ErrorAction Stop | Select-Object Name, DriverVersion)
    fonts = @(foreach ($folder in @((Join-Path $env:SystemRoot 'Fonts'), (Join-Path $env:LOCALAPPDATA 'Microsoft\Windows\Fonts'))) {
        if (Test-Path -LiteralPath $folder) {
            Get-ChildItem -LiteralPath $folder -File | Sort-Object Name | Select-Object FullName, Length, LastWriteTimeUtc
        }
    })
}
$policyHash = Get-PackageTextHash ((Get-FileHash -LiteralPath $PSCommandPath).Hash +
    (Get-FileHash -LiteralPath (Join-Path $PSScriptRoot 'package-verification-cache.ps1')).Hash + ($environment | ConvertTo-Json -Compress))
$uiRoot = Join-Path $stage 'ui'
$uiPrefix = [IO.Path]::GetFullPath($uiRoot).TrimEnd('\') + '\'
$runtimeFiles = @(Get-ChildItem -LiteralPath $stage -Recurse -File | Where-Object {
    -not $_.FullName.StartsWith($uiPrefix, [StringComparison]::OrdinalIgnoreCase) -and
    $_.Name -notin @('LumeShell.exe', 'AcceptanceNotes.txt')
})
# LumeShell code is statically linked into the desktop integration probes.
# Auxiliary executables and DLLs are external inputs and must invalidate them.
$runtimeHash = Get-PackageTextHash ((Get-PackageFileSetHash $stage $runtimeFiles) + '|' + $probeHashes['lume-organizer-icon-fixture'])
$uiHash = Get-PackageFileSetHash $uiRoot @(Get-ChildItem -LiteralPath $uiRoot -Recurse -File)
$probeResults = [Collections.Generic.List[object]]::new()
$executedProbes = 0
$reusedProbes = 0
$skippedProbes = 0
foreach ($run in $acceptanceRuns) {
    $name = $run.name
    $logName = if ($run.mode) { "$name-$($run.mode)" } else { $name }
    $probeWatch = [Diagnostics.Stopwatch]::StartNew()
    $context = Get-PackageProbeContext $name $runtimeHash $uiHash
    $cacheKey = Get-PackageTextHash ($policyHash + '|' + $probeHashes[$name] + '|' + $logName + '|' + $context)
    $cachePath = Join-Path $cacheRoot ($cacheKey + '.json')
    $alwaysRun = $run.mode -in @('acrylic-only', 'drag-diagnostics') -or $name -in @('lume-acrylic-background-test', 'lume-installer-shutdown-test', 'lume-update-presenter-test',
        'lume-todo-sheet-native-test', 'lume-control-center-native-test',
        'lume-ui-integrity-test',
        'lume-interface-scale-window-test',
        'lume-window-layer-policy-test', 'lume-widget-display-restore-test',
        'lume-application-tray-menu-test',
        'lume-dynamic-island-test',
        'lume-island-notification-audio-test',
        'lume-external-lyrics-test',
        'lume-widget-layer-stress-test', 'lume-music-system-fonts-test',
        'lume-taskbar-payload-test', 'lume-taskbar-frameworks-test',
        'lume-taskbar-controller-test', 'lume-taskbar-visibility-test', 'lume-taskbar-port-test',
        'lume-taskbar-store-test', 'lume-taskbar-session-test',
        'lume-taskbar-runtime-test', 'lume-diagnostic-report-test',
        'lume-material-capture-compatibility-test', 'lume-material-capture-retirement-test',
        'lume-material-presentation-recovery-test', 'lume-native-material-test', 'lume-mpv-process-controller-test')
    # Quick: a build to try out. Packaging, unpack, payload hashes and the
    # install/update probes above still run; the isolated regressions do not.
    if ($VerificationMode -eq 'Quick' -and -not $alwaysRun) {
        ++$skippedProbes
        $probeResults.Add([ordered]@{name=$logName; status='skipped-quick'})
        continue
    }
    $cached = $null
    if ($VerificationMode -eq 'Quick') {
        # A pass from the last day counts again when nothing the probe reads
        # has changed: its own code, the auxiliary files and, as the probes
        # Quick reuses only matching UI and component results. The package
        # integrity and installer probes below always run.
        $cacheKey = Get-PackageTextHash ($cacheKey + '|quick|' + $uiHash)
        $cachePath = Join-Path $cacheRoot ($cacheKey + '.json')
        if ($name -notin @('lume-installer-shutdown-test', 'lume-application-settings-installer-test', 'lume-ui-integrity-test')) {
            $cached = Get-PackageCachedPass $cachePath $cacheKey (Join-Path $repoRoot 'build-artifacts')
        }
    } elseif ($VerificationMode -eq 'Incremental' -and -not $alwaysRun) {
        $cached = Get-PackageCachedPass $cachePath $cacheKey (Join-Path $repoRoot 'build-artifacts')
    }
    if ($null -ne $cached) {
        ++$reusedProbes
        $probeResults.Add([ordered]@{name=$logName; status='reused'; key=$cacheKey;
            evidence=$cached.logPath; completedAtUtc=$cached.completedAtUtc; seconds=[math]::Round($probeWatch.Elapsed.TotalSeconds, 3)})
        continue
    }
    # A forced run that fails must invalidate an older success for this key.
    if (Test-Path -LiteralPath $cachePath -PathType Leaf) { Remove-Item -LiteralPath $cachePath -Force }
    $acceptanceProbe = Join-Path $extractRoot ('{app}\' + $name + '.exe')
    if ($name -eq 'lume-update-presenter-test' -and -not $run.mode) {
        $fallbackRoot = Join-Path $packageRoot 'update-presenter-fallback'
        New-Item -ItemType Directory -Force -Path $fallbackRoot | Out-Null
        $acceptanceProbe = Join-Path $fallbackRoot ($name + '.exe')
    }
    Copy-Item -LiteralPath $probeSources[$name] -Destination $acceptanceProbe
    $info.FileName = $acceptanceProbe
    $info.Arguments = if ($name -eq 'lume-native-material-test') {
        '"' + (Join-Path $extractRoot '{app}\LumeGlass.dll') + '"'
    } elseif ($name -eq 'lume-calendar-todo-material-test') {
        $materialArtifacts = Join-Path $packageRoot 'todo-material-artifacts'
        New-Item -ItemType Directory -Force -Path $materialArtifacts | Out-Null
        '"' + $materialArtifacts + '"'
    } elseif ($name -eq 'lume-taskbar-payload-test') {
        '"' + (Join-Path $extractRoot '{app}\taskbar-runtime') + '"'
    } elseif ($name -eq 'minimize-runtime-test32') {
        '--payload-directory "' + (Join-Path $extractRoot '{app}') + '"'
    } elseif ($name -eq 'lume-application-settings-file-test') {
        '"' + (Join-Path $packageRoot 'settings-fixtures') + '"'
    } elseif ($name -eq 'lume-installer-shutdown-test') {
        '"' + $extractedShutdownHelper + '"'
    } elseif ($name -eq 'lume-island-notification-audio-test') {
        '"' + (Join-Path $extractRoot '{app}\ui\assets\notifications\off-work-squidward.wav') + '"'
    } elseif ($name -eq 'lume-music-desktop_controls-test') {
        '"' + (Join-Path $packageRoot 'music-desktop-artifacts') + '"'
    } elseif ($name -eq 'lume-update-notification-session-test' -or $name -eq 'lume-desktop-update-notification-test') {
        '"' + (Join-Path $packageRoot ($name + '-fixtures')) + '"'
    } else { '' }
    if ($run.mode -eq 'real-material') {
        $updateMaterialArtifacts = Join-Path $packageRoot 'update-material-artifacts'
        New-Item -ItemType Directory -Force -Path $updateMaterialArtifacts | Out-Null
        $info.Arguments = '--real-material "' + $updateMaterialArtifacts + '"'
    } elseif ($run.mode -eq 'initialization-regression') {
        $info.Arguments = '--initialization-regression'
    } elseif ($run.mode -eq 'shutdown-regression') {
        $info.Arguments = '--shutdown-regression ' + $info.Arguments
    } elseif ($run.mode -in @('acrylic-only', 'drag-diagnostics') -or $run.mode -eq 'snap-system-release' -or $run.mode -eq 'editor-material' -or $run.mode -eq 'persistence-only' -or $run.mode -eq 'download-admission-only' -or $run.mode -eq 'large-collection' -or $run.mode -eq 'startup-visibility-only' -or $run.mode -eq 'data-directory-only') {
        $info.Arguments = '--' + $run.mode
    }
    Set-ProbeEnvironment $info 'LUME_CALENDAR_PROBE_OUTPUT' (Join-Path $packageRoot 'calendar-artifacts')
    Set-ProbeEnvironment $info 'LUME_CALENDAR_TODO_PROBE_OUTPUT' (Join-Path $packageRoot 'calendar-todo-artifacts')
    Set-ProbeEnvironment $info 'LUME_ORGANIZER_EDITOR_DIAGNOSTICS' (Join-Path $packageRoot 'organizer-editor-artifacts')
    $process = [System.Diagnostics.Process]::Start($info)
    try {
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (-not $process.WaitForExit(120000)) { $process.Kill(); $process.WaitForExit(); throw "Packaged $logName timed out" }
        $probeOutput = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
        $probeLog = Join-Path $packageRoot ("clean-path-$logName.txt")
        $probeOutput | Set-Content -LiteralPath $probeLog -Encoding utf8
        if ($process.ExitCode -ne 0) { throw "Packaged $logName failed (exit $($process.ExitCode)): $probeOutput" }
        ++$executedProbes
        Save-PackageCachedPass $cachePath $cacheKey $probeLog
        $probeResults.Add([ordered]@{name=$logName; status='executed'; key=$cacheKey;
            evidence=$probeLog; seconds=[math]::Round($probeWatch.Elapsed.TotalSeconds, 3)})
    } finally { $process.Dispose() }
}
$uiBrowserProbeLog = Join-Path $packageRoot 'clean-path-focused-ui-browser-tests.txt'
if ($VerificationMode -eq 'Incremental') {
    $browserProbeWatch = [Diagnostics.Stopwatch]::StartNew()
    $previousUiBrowserTests = $env:LUME_UI_BROWSER_TESTS
    $previousUiPayloadRoot = $env:LUME_UI_PAYLOAD_ROOT
    try {
        $env:LUME_UI_BROWSER_TESTS = '1'
        $env:LUME_UI_PAYLOAD_ROOT = Join-Path $stage 'ui'
        Push-Location (Join-Path $repoRoot 'native-rebuild\ui')
        try {
            $browserOutput = & node --test `
                'tests/application-directory-browser.test.js' `
                'tests/dock-running-area-browser.test.js' `
                'tests/interaction-motion-browser.test.js' `
                'tests/island-tools-entry-browser.test.js' 2>&1
            $browserExitCode = $LASTEXITCODE
        } finally {
            Pop-Location
        }
    } finally {
        $env:LUME_UI_BROWSER_TESTS = $previousUiBrowserTests
        $env:LUME_UI_PAYLOAD_ROOT = $previousUiPayloadRoot
    }
    $browserOutput | Set-Content -LiteralPath $uiBrowserProbeLog -Encoding utf8
    if ($browserExitCode -ne 0) { throw "Focused packaged UI browser probes failed (exit $browserExitCode): $browserOutput" }
    ++$executedProbes
    $probeResults.Add([ordered]@{name='focused-ui-browser-tests'; status='executed';
        evidence=$uiBrowserProbeLog; seconds=[math]::Round($browserProbeWatch.Elapsed.TotalSeconds, 3)})
}
$probeResults | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $packageRoot 'probe-results.json') -Encoding utf8
Complete-PackagePhase 'acceptance-probes'
$previousHash = $null
if (Test-Path -LiteralPath $output -PathType Leaf) {
    $previousHash = (Get-FileHash -LiteralPath $output -Algorithm SHA256).Hash
    $previous = Join-Path $packageRoot 'previous-LumeSetup-1.1.7.exe'
    Copy-Item -LiteralPath $output -Destination $previous
    if ((Get-FileHash -LiteralPath $previous -Algorithm SHA256).Hash -ne $previousHash) { throw 'Previous installer backup verification failed' }
}
foreach ($suffix in @('.sha256.txt', '.验收说明.txt')) {
    if (Test-Path -LiteralPath ($output + $suffix) -PathType Leaf) {
        Copy-Item -LiteralPath ($output + $suffix) -Destination (Join-Path $packageRoot ('previous-LumeSetup-1.1.7.exe' + $suffix))
    }
}
# Prepare and verify on the destination volume, then replace the installer in
# one filesystem operation. Interrupted copying must not truncate the old EXE.
$pendingOutput = $output + '.pending-' + [guid]::NewGuid().ToString('N')
Copy-Item -LiteralPath $built -Destination $pendingOutput
if ((Get-FileHash -LiteralPath $pendingOutput -Algorithm SHA256).Hash -ne (Get-FileHash -LiteralPath $built -Algorithm SHA256).Hash) {
    throw 'Pending installer copy verification failed; existing installer was preserved'
}
if ($null -ne $previousHash) {
    if ((Get-FileHash -LiteralPath $output -Algorithm SHA256).Hash -ne $previousHash) { throw 'Installer changed during packaging; refusing to replace it' }
    # PowerShell can bind $null to an empty string for this string overload.
    # Use the already verified backup path explicitly and verify it again.
    [IO.File]::Replace($pendingOutput, $output, $previous)
    if ((Get-FileHash -LiteralPath $previous -Algorithm SHA256).Hash -ne $previousHash) { throw 'Replaced installer backup hash mismatch' }
} else {
    [IO.File]::Move($pendingOutput, $output)
}
$hash = (Get-FileHash -LiteralPath $output -Algorithm SHA256).Hash
if ($hash -ne (Get-FileHash -LiteralPath $built -Algorithm SHA256).Hash) { throw 'Published installer hash mismatch' }
Copy-Item -LiteralPath (Join-Path $stage 'AcceptanceNotes.txt') -Destination (Join-Path $packageRoot ($outputName + '.验收说明.txt')) -Force
$verificationLines = @(
    "package=$output",
    "sha256=$hash",
    "bytes=$((Get-Item -LiteralPath $output).Length)",
    "source=$sourceDescription",
    "previousSha256=$previousHash",
    "verification-mode=$VerificationMode",
    "notification-identity=$notificationIdentityMode",
    "executed-acceptance-probes=$executedProbes",
    "reused-acceptance-probes=$reusedProbes",
    "skipped-acceptance-probes=$skippedProbes",
    'probe-evidence=probe-results.json; reused records are previous identical-input successes, not fresh runs',
    'integrity=pass',
    'all-payload-hashes=pass',
    'clean-path-webview-page-ready-and-close=pass',
    'first-visible-homepage=pass; startup-ready-gate-and-first-composed-frame',
    'install-upgrade-uninstall-and-commercial-release-eligibility=pending',
    'defaultDir=D:\lume; existing install path reused',
    'wallpaper-runtime=validation-only; formal-release-provenance-pending',
    'clean-path-wallpaper-runtime-version-probe=pass'
    'focused-settings-dock-taskbar-and-update-probes=see probe-results.json'
    'music-runtime-delivery=removed'
    'retired-music-payload-absence=pass'
    'clean-path-installer-shutdown-and-helper-hash=pass'
    'focused-ui-browser-probes=see clean-path-focused-ui-browser-tests.txt'
    'real-account-authorization-and-profile-upload=pending-user-verification'
)
if ($notificationIdentityPackageHash) { $verificationLines += "notification-identity-package-sha256=$notificationIdentityPackageHash" }
if ($codeSigningEnabled) {
    $verificationLines += @('code-signing=owned-products-identity-installer-and-uninstaller-verified',
        "code-signing-certificate-thumbprint=$($codeSigningContext.Thumbprint)",
        "code-signing-publisher=$($codeSigningContext.Subject)", 'code-signing-evidence=signing-evidence.json')
}
if ($VerificationMode -eq 'Quick' -and $WallpaperValidationOnly) {
    $verificationLines += 'interactive-acceptance-probes=skipped; quick-mode'
    $verificationLines += 'desktop-state-dependent-component-probes=not-run'
} elseif ($VerificationMode -eq 'Incremental') {
    $verificationLines += 'interactive-acceptance-probes=focused-release-matrix; see probe-results.json'
    $verificationLines += 'desktop-state-dependent-component-probes=selected-and-run'
} elseif ($WallpaperValidationOnly) {
    $verificationLines += 'interactive-acceptance-probes=package-scope-matrix; see probe-results.json'
    $verificationLines += 'desktop-state-dependent-component-probes=selected-by-package-scope'
} else {
    $verificationLines += @(
        'clean-path-shared-material-capture-and-lifecycle=pass',
        'visual-corner-screen-sampling=pass; strict-black-white-composition-and-independent-pixel-area-reference',
        'clean-path-local-reminders-and-shell-lifecycle=pass',
        'clean-path-todo-material-render-and-month-picker-hit-test=pass',
        'clean-path-weather-almanac-performance-organizer-lifecycle=pass',
        'clean-path-widget-slow-system-drag-release=pass',
        'clean-path-organizer-transparent-editor-composition-and-input=pass',
        'clean-path-desktop-icons-private-fixture-lifecycle=pass',
        'clean-path-taskbar-controller-and-pinned-payload=pass',
        'clean-path-animation-host-hooks-and-manager-settings=pass',
        'clean-path-animation-x86-and-x64-cross-process-fixtures=pass'
    )
}
$verificationLines += 'scope=focused-release-matrix; data-directory-dock-tray-organizer-taskbar-ui-and-installer; wallpaper-runtime-validation-only'
$verificationLines | Set-Content -LiteralPath (Join-Path $packageRoot ($outputName + '.sha256.txt')) -Encoding utf8
Complete-PackagePhase 'delivery'
[ordered]@{totalSeconds=[math]::Round($totalWatch.Elapsed.TotalSeconds, 3); phases=@($phaseTimings.ToArray());
    executedProbes=$executedProbes; reusedProbes=$reusedProbes; skippedProbes=$skippedProbes} |
    ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $packageRoot 'timings.json') -Encoding utf8
Write-Output "PACKAGE=$output"
Write-Output "SHA256=$hash"
Write-Output "EVIDENCE=$packageRoot"
Write-Output "VERIFICATION=$VerificationMode; executed=$executedProbes; reused=$reusedProbes; skipped=$skippedProbes; seconds=$([math]::Round($totalWatch.Elapsed.TotalSeconds, 1))"
