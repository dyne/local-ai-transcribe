#Requires -Version 7.0
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
Import-Module "$PSScriptRoot/../../tools/native/ReferenceQuality.psm1" -Force
$manifest = Get-Content -Raw "$PSScriptRoot/../reference/corpus-v1.json" | ConvertFrom-Json
$clip = $manifest.clips[0]
$count = 0
function Check([bool]$Condition, [string]$Name) {
    if (-not $Condition) { throw "Reference quality regression: $Name" }
    $script:count++
}
function Cue([string]$Text, [string]$Start = '00:00:00,000', [string]$End = '00:00:11,000') {
    return "1`n$Start --> $End`n$Text`n`n"
}
$exact = Measure-ReferenceQuality $clip (Cue $clip.reference)
Check ($exact.passed -and $exact.wer -eq 0 -and $exact.cer -eq 0) 'exact reference'
$punctuation = Measure-ReferenceQuality $clip (Cue ($clip.reference.ToUpperInvariant() + '!'))
Check $punctuation.passed 'case/punctuation'
Check ((ConvertTo-ReferenceWords 'ＣＡＦÉ, 世界!') -ceq 'café 世界') 'Unicode NFKC'
$missing = Measure-ReferenceQuality $clip ''
Check (-not $missing.passed -and $missing.failures -contains 'missing-speech') 'missing output fails'
$wrong = Measure-ReferenceQuality $clip (Cue 'unrelated invented words')
Check (-not $wrong.passed -and $wrong.failures -contains 'WER' -and $wrong.failures -contains 'CER') 'wrong words fail'
$late = Measure-ReferenceQuality $clip (Cue $clip.reference '00:00:02,000')
Check (-not $late.passed -and $late.failures -contains 'timing') 'boundary failure'
$oneSubstitution = Measure-ReferenceQuality $clip (Cue ($clip.reference.Replace('fellow', 'hello')))
Check ($oneSubstitution.wordErrors -eq 1) 'word substitution distance'
$deletion = Measure-ReferenceQuality $clip (Cue ($clip.reference.Replace('fellow ', '')))
Check ($deletion.wordErrors -eq 1) 'word deletion distance'
$insertion = Measure-ReferenceQuality $clip (Cue ('extra ' + $clip.reference))
Check ($insertion.wordErrors -eq 1) 'word insertion distance'
$silent = Measure-ReferenceQuality $manifest.clips[2] ''
Check ($silent.passed -and $silent.wer -eq 0 -and $silent.cer -eq 0) 'empty reference'
$hallucination = Measure-ReferenceQuality $manifest.clips[2] (Cue 'hallucination' '00:00:00,000' '00:00:02,000')
Check (-not $hallucination.passed) 'silence hallucination fails'
foreach ($bad in @(
    (Cue $clip.reference '00:00:00,000' '00:00:12,000'),
    (Cue $clip.reference '00:00:01,000' '00:00:00,500'),
    (Cue $clip.reference '00:00:60,000'),
    (Cue $clip.reference).Replace("1`n", "2`n"),
    'not subtitles',
    ((Cue 'first' '00:00:00,000' '00:00:03,000') + (Cue 'second' '00:00:02,000' '00:00:04,000').Replace("1`n", "2`n"))
)) {
    $rejected = $false
    try { Measure-ReferenceQuality $clip $bad | Out-Null } catch { $rejected = $true }
    Check $rejected 'malformed/bounds/order rejection'
}
Write-Output "Reference quality: $count executed, 0 failed, 0 skipped. No model or media inference."
