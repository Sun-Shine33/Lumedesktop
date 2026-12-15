function Get-LumeTaskbarSigningFiles {
    # These are the project-built binaries described in the pinned payload's
    # SOURCE.md and produced by build-taskbar-core.ps1. Frameworks and the
    # Microsoft VC runtime keep their original signatures and bytes.
    foreach ($architecture in 'x64', 'arm64') {
        foreach ($file in 'LumeTaskbarCore.exe', 'ExplorerHooks.dll', 'ExplorerTAP.dll', 'ProgramLog.dll', 'Xaml.dll') {
            "$architecture/$file"
        }
    }
}

function Assert-LumeTaskbarOrdinaryPath {
    param([Parameter(Mandatory=$true)][string]$Path)
    for ($current = $Path; $current; $current = [IO.Path]::GetDirectoryName($current)) {
        if ((Test-Path -LiteralPath $current) -and
            ((Get-Item -LiteralPath $current -Force -ErrorAction Stop).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Taskbar payload path crosses a reparse point: $current"
        }
    }
}

function New-LumeSignedTaskbarPayload {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory=$true)][string]$SourceDirectory,
        [Parameter(Mandatory=$true)][string]$DestinationDirectory,
        [Parameter(Mandatory=$true)]$Context
    )
    $ErrorActionPreference = 'Stop'
    $source = (Get-Item -LiteralPath $SourceDirectory -ErrorAction Stop).FullName
    $destination = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($DestinationDirectory)
    if (!(Test-Path -LiteralPath $source -PathType Container)) { throw 'The taskbar payload source must be a directory.' }
    Assert-LumeTaskbarOrdinaryPath $source
    Assert-LumeTaskbarOrdinaryPath $destination
    $sourcePrefix = $source.TrimEnd('\','/') + [IO.Path]::DirectorySeparatorChar
    $destinationPrefix = $destination.TrimEnd('\','/') + [IO.Path]::DirectorySeparatorChar
    if ($destinationPrefix.StartsWith($sourcePrefix, [StringComparison]::OrdinalIgnoreCase) -or
        $sourcePrefix.StartsWith($destinationPrefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'The source and destination taskbar payload directories must be separate.'
    }
    if (Test-Path -LiteralPath $destination) { throw "The signed taskbar payload destination already exists: $destination" }

    $manifestName = 'SHA256SUMS.txt'
    $sourceManifest = Join-Path $source $manifestName
    Assert-LumeTaskbarOrdinaryPath $sourceManifest
    # A self-consistent but substituted manifest must not authorize arbitrary
    # binaries for signing. This is the pinned unsigned 2026.1 distribution.
    $pinnedManifestHash = 'A9CF73447BEF26A47B78A52425F7DDA6F532210A735461CBB2795D9842D580D2'
    $manifestBytes = [IO.File]::ReadAllBytes($sourceManifest)
    $sha256 = [Security.Cryptography.SHA256]::Create()
    try { $manifestHash = [BitConverter]::ToString($sha256.ComputeHash($manifestBytes)).Replace('-', '') }
    finally { $sha256.Dispose() }
    if ($manifestHash -ne $pinnedManifestHash) {
        throw 'The unsigned taskbar payload manifest does not match its pinned hash.'
    }
    $manifestText = [Text.Encoding]::UTF8.GetString($manifestBytes)
    $entries = @{}
    foreach ($line in $manifestText.Split([char]10)) {
        $line = $line.TrimEnd([char]13)
        if (!$line) { continue }
        if ($line -cnotmatch '^([A-F0-9]{64}) \*([A-Za-z0-9_.-]+(?:/[A-Za-z0-9_.-]+)*)$') {
            throw 'Invalid entry in the taskbar payload manifest.'
        }
        $hash, $relative = $Matches[1], $Matches[2]
        if ($entries.ContainsKey($relative) -or $relative -eq $manifestName -or
            ($relative.Split('/') | Where-Object { $_ -in '.', '..' })) {
            throw "Invalid or duplicate path in the taskbar payload manifest: $relative"
        }
        $entries.Add($relative, $hash)
        $file = Join-Path $source $relative
        Assert-LumeTaskbarOrdinaryPath $file
        if (!(Test-Path -LiteralPath $file -PathType Leaf) -or
            (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $hash) {
            throw "Taskbar payload file failed input verification: $relative"
        }
    }
    $signingFiles = @(Get-LumeTaskbarSigningFiles)
    foreach ($relative in $signingFiles) {
        if (!$entries.ContainsKey($relative)) { throw "Missing taskbar signing input: $relative" }
    }
    foreach ($item in Get-ChildItem -LiteralPath $source -Recurse -Force) {
        $relative = $item.FullName.Substring($sourcePrefix.Length).Replace('\', '/')
        if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
            (!$item.PSIsContainer -and $relative -ne $manifestName -and !$entries.ContainsKey($relative))) {
            throw "Unexpected taskbar payload entry: $relative"
        }
    }

    $null = [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($destination))
    $staging = "$destination.pending-$([guid]::NewGuid().ToString('N'))"
    $null = [IO.Directory]::CreateDirectory($staging)
    try {
        foreach ($relative in $entries.Keys) {
            $target = Join-Path $staging $relative
            $null = [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target))
            Copy-Item -LiteralPath (Join-Path $source $relative) -Destination $target
            if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ne $entries[$relative]) {
                throw "Taskbar payload copy failed verification: $relative"
            }
        }
        $records = foreach ($relative in $signingFiles) {
            $target = Join-Path $staging $relative
            $record = Invoke-LumeCodeSignFile -Path $target -Context $Context
            if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -cne $record.sha256) {
                throw "Taskbar payload signature evidence does not match the file: $relative"
            }
            $old = "$($entries[$relative]) *$relative"
            $manifestText = $manifestText.Replace($old, "$($record.sha256) *$relative")
            $entries[$relative] = $record.sha256
            $record.path = Join-Path $destination $relative
            Add-Member -InputObject $record -NotePropertyName role -NotePropertyValue 'taskbar-product'
            Add-Member -InputObject $record -NotePropertyName relativePath -NotePropertyValue "taskbar-runtime/$relative"
            $record
        }
        foreach ($relative in $entries.Keys) {
            if ((Get-FileHash -LiteralPath (Join-Path $staging $relative) -Algorithm SHA256).Hash -ne $entries[$relative]) {
                throw "Taskbar payload changed unexpectedly during signing: $relative"
            }
        }
        [IO.File]::WriteAllText((Join-Path $staging $manifestName), $manifestText, [Text.UTF8Encoding]::new($false))
        [IO.Directory]::Move($staging, $destination)
        $records
    } finally {
        if (Test-Path -LiteralPath $staging -PathType Container) {
            # The staging directory is our own fresh sibling of the target.
            $stagingItem = Get-Item -LiteralPath $staging -Force
            $resolvedStaging = $stagingItem.FullName
            if (!(($stagingItem.Attributes) -band [IO.FileAttributes]::ReparsePoint) -and
                $resolvedStaging -eq $staging -and $resolvedStaging.StartsWith("$destination.pending-",
                [StringComparison]::OrdinalIgnoreCase)) {
                Remove-Item -LiteralPath $resolvedStaging -Recurse -Force
            }
        }
    }
}
