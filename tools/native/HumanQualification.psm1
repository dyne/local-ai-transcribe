#Requires -Version 7.0
# Human-only qualification happens after terminal review, outside automation.
function Assert-HumanQualification {
    param([switch]$Confirmed)
    if (-not $Confirmed) { throw 'Real-model qualification is human-owned after terminal review; explicit -HumanQualification is required.' }
    foreach ($name in @('GITHUB_ACTIONS', 'CI', 'TF_BUILD')) {
        $value = [Environment]::GetEnvironmentVariable($name)
        if ($value -and $value -notmatch '^(false|0)$') {
            throw 'Real-model qualification is forbidden in CI or supervised sessions.'
        }
    }
    foreach ($name in @('CODEX_THREAD_ID', 'CODEX_SESSION_ID', 'CODEX_CI', 'GESTALT_SESSION_TMP_CONTEXT')) {
        if ([Environment]::GetEnvironmentVariable($name)) {
            throw 'Real-model qualification is forbidden in CI or supervised sessions.'
        }
    }
}
Export-ModuleMember -Function Assert-HumanQualification
