function Invoke-InstalledPreferenceCheck([string]$Base, [string]$Work, [scriptblock]$Launch) {
    if (-not [IO.Path]::IsPathRooted($Base) -or $Base -match '[\r\n]') { throw 'Native preference base must be one absolute path.' }
    $parent = Join-Path $Base 'local-ai'
    $preferences = Join-Path $parent 'transcribe'
    $transaction=[Guid]::NewGuid().ToString('N')
    $backup = Join-Path $parent "transcribe-qualification-before-$transaction"
    $capture = Join-Path $parent "transcribe-qualification-observed-$transaction"
    $observed = Join-Path $Work 'preferences-observed'
    if ((Test-Path -LiteralPath $backup) -or (Test-Path -LiteralPath $capture) -or (Test-Path -LiteralPath $observed)) { throw 'Preference evidence destinations must be fresh.' }
    $parentExisted = Test-Path -LiteralPath $parent
    $existed = Test-Path -LiteralPath $preferences
    @{nativeBase=$Base; directory=$preferences; backup=$backup; capture=$capture; preexisting=$existed} |
        ConvertTo-Json | Set-Content -Encoding utf8NoBOM "$Work/preference-transaction.json"
    if ($existed) { Move-Item -LiteralPath $preferences -Destination $backup }
    try {
        & $Launch $preferences
        if (-not (Test-Path -LiteralPath $preferences -PathType Container)) { throw 'Shipped GUI did not create its native platform preference directory.' }
    } finally {
        # Same-volume renames preserve old settings even when runner.temp is
        # on another volume. Restore before copying only the new observation.
        try {
            if (Test-Path -LiteralPath $preferences) { Move-Item -LiteralPath $preferences -Destination $capture }
        } finally {
            if ($existed) { Move-Item -LiteralPath $backup -Destination $preferences }
        }
        if (Test-Path -LiteralPath $capture) {
            Copy-Item -LiteralPath $capture -Destination $observed -Recurse
            Remove-Item -LiteralPath $capture -Recurse
        }
        if (-not $parentExisted -and (Test-Path -LiteralPath $parent) -and @(Get-ChildItem -LiteralPath $parent -Force).Count -eq 0) { Remove-Item -LiteralPath $parent }
    }
    return @{nativeBase=$Base; directory=$preferences; preexisting=$existed; priorSettingsRestored=$existed; observedEvidence=$observed}
}
