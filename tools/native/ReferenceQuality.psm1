#Requires -Version 7.0
Set-StrictMode -Version Latest

function ConvertTo-ReferenceWords([string]$Text) {
    $normal = $Text.Normalize([Text.NormalizationForm]::FormKC).ToLowerInvariant()
    return ([regex]::Replace($normal, '[^\p{L}\p{N}]+', ' ')).Trim()
}

function Get-EditDistance([string[]]$Expected, [string[]]$Actual) {
    $previous = [int[]]::new($Actual.Count + 1)
    for ($j = 0; $j -le $Actual.Count; ++$j) { $previous[$j] = $j }
    for ($i = 1; $i -le $Expected.Count; ++$i) {
        $current = [int[]]::new($Actual.Count + 1)
        $current[0] = $i
        for ($j = 1; $j -le $Actual.Count; ++$j) {
            $cost = [int]($Expected[$i - 1] -cne $Actual[$j - 1])
            $current[$j] = [Math]::Min([Math]::Min($previous[$j] + 1, $current[$j - 1] + 1), $previous[$j - 1] + $cost)
        }
        $previous = $current
    }
    return $previous[$Actual.Count]
}

function ConvertFrom-ReferenceSrt([string]$Text, [double]$Duration) {
    $cues = [Collections.Generic.List[object]]::new()
    $textLf = $Text.Replace("`r`n", "`n")
    if ($textLf.Contains("`r") -or $textLf.Contains([char]0)) { throw 'Invalid SRT control byte.' }
    if (-not $textLf.Trim()) { return ,$cues.ToArray() }
    $priorEnd = 0.0
    foreach ($block in [regex]::Split($textLf.TrimEnd("`n"), "`n`n")) {
        $match = [regex]::Match($block, '\A(\d+)\n(\d{2}):(\d{2}):(\d{2}),(\d{3}) --> (\d{2}):(\d{2}):(\d{2}),(\d{3})\n([^\r]+)\z')
        if (-not $match.Success) { throw 'Malformed SRT cue.' }
        if ([int]$match.Groups[1].Value -ne $cues.Count + 1) { throw 'Nonsequential SRT cue number.' }
        foreach ($index in @(3, 4, 7, 8)) {
            if ([int]$match.Groups[$index].Value -ge 60) { throw 'Invalid SRT timestamp component.' }
        }
        $start = [int]$match.Groups[2].Value * 3600 + [int]$match.Groups[3].Value * 60 + [int]$match.Groups[4].Value + [int]$match.Groups[5].Value / 1000.0
        $end = [int]$match.Groups[6].Value * 3600 + [int]$match.Groups[7].Value * 60 + [int]$match.Groups[8].Value + [int]$match.Groups[9].Value / 1000.0
        if ($start -lt $priorEnd -or $end -le $start -or $end -gt $Duration + 0.001) { throw 'SRT cue outside chronological media bounds.' }
        if (-not $match.Groups[10].Value.Trim()) { throw 'Empty SRT cue.' }
        $cues.Add([pscustomobject]@{start = $start; end = $end; text = $match.Groups[10].Value})
        $priorEnd = $end
    }
    return ,$cues.ToArray()
}

function Measure-ReferenceQuality {
    [CmdletBinding()]
    param([Parameter(Mandatory)]$Clip, [AllowEmptyString()][string]$Srt = '')
    $cues = ConvertFrom-ReferenceSrt $Srt $Clip.durationSeconds
    $actual = ConvertTo-ReferenceWords (($cues | ForEach-Object text) -join ' ')
    $expected = ConvertTo-ReferenceWords $Clip.reference
    [string[]]$expectedWords = @(if ($expected) { $expected.Split(' ') })
    [string[]]$actualWords = @(if ($actual) { $actual.Split(' ') })
    [string[]]$expectedChars = @($expected.Replace(' ', '').ToCharArray() | ForEach-Object { [string]$_ })
    [string[]]$actualChars = @($actual.Replace(' ', '').ToCharArray() | ForEach-Object { [string]$_ })
    $wordErrors = Get-EditDistance $expectedWords $actualWords
    $charErrors = Get-EditDistance $expectedChars $actualChars
    $wer = $wordErrors / [double][Math]::Max(1, $expectedWords.Count)
    $cer = $charErrors / [double][Math]::Max(1, $expectedChars.Count)
    $failures = [Collections.Generic.List[string]]::new()
    if ($wer -gt $Clip.maxWer) { $failures.Add('WER') }
    if ($cer -gt $Clip.maxCer) { $failures.Add('CER') }
    $boundaryError = $null
    if ($expected) {
        if ($cues.Count -eq 0) { $failures.Add('missing-speech') }
        else {
            $boundaryError = [Math]::Max([Math]::Abs($cues[0].start - $Clip.firstSpeechSeconds), [Math]::Abs($cues[-1].end - $Clip.lastSpeechSeconds))
            if ($boundaryError -gt $Clip.maxBoundaryErrorSeconds) { $failures.Add('timing') }
        }
    } elseif ($cues.Count -gt $Clip.maxCues) { $failures.Add('unexpected-cues') }
    return [pscustomobject]@{
        clip = $Clip.id; normalizedWords = $actual; referenceWords = $expected
        wordErrors = $wordErrors; referenceWordCount = $expectedWords.Count; wer = $wer
        characterErrors = $charErrors; referenceCharacterCount = $expectedChars.Count; cer = $cer
        boundaryErrorSeconds = $boundaryError; cues = $cues
        passed = $failures.Count -eq 0; failures = $failures.ToArray()
    }
}

Export-ModuleMember -Function Measure-ReferenceQuality, ConvertTo-ReferenceWords
