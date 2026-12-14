[CmdletBinding()]
param([Parameter(Mandatory)][string]$Work)
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -eq 'true') { throw 'OpenVINO diagnostics must run locally, outside GitHub Actions.' }
$source = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$Work = [IO.Path]::GetFullPath($Work)
$output = Join-Path $Work 'whisper-diagnostics'
if (Test-Path $output) { throw 'Diagnostic output must be new (cold caches must be empty)' }
New-Item -ItemType Directory $output | Out-Null
$environment = Get-Content "$Work/native-build-environment.json" -Raw | ConvertFrom-Json
$originalPath = $env:PATH
$originalLoader = $env:LD_LIBRARY_PATH
$controlled = @('ONEDNN_MAX_CPU_ISA','DNNL_MAX_CPU_ISA','ONEDNN_VERBOSE','DNNL_VERBOSE')
$saved = @{}
foreach ($key in $controlled) { $saved[$key] = [Environment]::GetEnvironmentVariable($key) }
try {
    $env:PATH = $environment.nativeBuildPath
    if (Get-Command python,python3,py -CommandType Application -ErrorAction SilentlyContinue) { throw 'Python visible in native diagnostics' }
    $cache = Get-Content "$Work/build/CMakeCache.txt"
    function Cache-Path([string]$key) {
        $line = @($cache | Where-Object { $_.StartsWith("${key}:PATH=") })
        if ($line.Count -ne 1) { throw "Missing unique CMake path: $key" }
        return $line[0].Split('=', 2)[1]
    }
    $sdk = Cache-Path 'TRANSCRIBE_NATIVE_SDK_ROOT'
    $model = Cache-Path 'TRANSCRIBE_REFERENCE_MODEL'
    $ffmpeg = Cache-Path 'TRANSCRIBE_FFMPEG_ROOT'
    $libraries = @(Get-ChildItem "$sdk/runtime" -Recurse -File | Where-Object Name -Match '\.dll$|\.so(\.|$)')
    $loaderDirectories = @($libraries | Select-Object -ExpandProperty DirectoryName -Unique) + @("$ffmpeg/bin", "$ffmpeg/lib")
    if ($IsWindows) { $env:PATH = ($loaderDirectories + @($env:PATH)) -join ';' }
    else { $env:LD_LIBRARY_PATH = $loaderDirectories -join ':' }
    $oracle = Get-Content "$source/tests/fixtures/reference/oracle/environment.json" -Raw | ConvertFrom-Json
    $modelHashes = @{}
    foreach ($entry in $oracle.model_files.PSObject.Properties) {
        $hash = (Get-FileHash (Join-Path $model $entry.Name) -Algorithm SHA256).Hash.ToLowerInvariant()
        $modelHashes[$entry.Name] = $hash
        if ($hash -ne $entry.Value) { throw "Model differs: $($entry.Name)" }
    }
    $expected = @(Get-Content "$source/tests/fixtures/native-whisper/expected.json" -Raw | ConvertFrom-Json) | Where-Object id -EQ 'speech-48000_0'
    $audio = Join-Path "$source/tests/fixtures/reference/oracle" $expected.audio
    $audioHash = (Get-FileHash $audio -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($audioHash -ne $expected.audio_sha256) { throw 'Frozen audio differs' }
    $suffix = $IsWindows ? '.exe' : ''
    $probe = "$Work/build/native-whisper-probe$suffix"
    $monitor = "$Work/build/installed-process-probe$suffix"
    & "$Work/build/native-runtime-probe$suffix" --describe > "$output/runtime-defaults.json" 2> "$output/runtime-defaults.stderr"
    if ($LASTEXITCODE -ne 0) { throw 'Cannot describe runtime' }
    if ($IsWindows) {
        $cpu = @(Get-CimInstance Win32_Processor | Select-Object Name, Manufacturer, Architecture, NumberOfCores, NumberOfLogicalProcessors)
    } else {
        $cpu = @(Get-Content /proc/cpuinfo | Where-Object { $_ -match '^(vendor_id|model name|cpu family|model\s|stepping|flags)\s*:' } | Select-Object -Unique)
    }
    @{
        observedAt = [DateTime]::UtcNow.ToString('o'); sourceRevision = $environment.sourceRevision
        os = $environment.os; cpu = $cpu; pythonCommandsFound = @()
        modelRepository = $oracle.model_repo; modelRevision = $oracle.model_revision; modelHashes = $modelHashes
        audioSha256 = $audioHash; frozenText = $expected.text
        inheritedDiagnosticEnvironment = $saved
        sdkMarker = Get-Content "$sdk/.native-sdk-sha256" -ErrorAction SilentlyContinue
        scope = 'Core/plugin properties are defaults, not observations of GenAI internal compiled submodels. ISA cap is requested, not proof it is honored. All experiments are test-only.'
    } | ConvertTo-Json -Depth 6 | Set-Content -Encoding utf8NoBOM "$output/identity.json"
    $experiments = @(
        @{name='default-cold-1'; profile='default'; cache='default-1'},
        @{name='default-warm-1'; profile='default'; cache='default-1'},
        @{name='default-cold-2'; profile='default'; cache='default-2'},
        @{name='f32-cold'; profile='f32'; cache='f32'},
        @{name='bf16-cold'; profile='bf16'; cache='bf16'},
        @{name='bf16-avx512-cap-cold'; profile='bf16'; cache='bf16-avx512'; isa='AVX512_CORE'},
        @{name='single-thread-cold'; profile='single-thread'; cache='single-thread'},
        @{name='avx2-cold'; profile='default'; cache='avx2'; isa='AVX2'},
        @{name='f32-avx2-cold'; profile='f32'; cache='f32-avx2'; isa='AVX2'}
    )
    $results = @()
    $modules = @()
    foreach ($experiment in $experiments) {
        foreach ($key in $controlled) { [Environment]::SetEnvironmentVariable($key, $saved[$key]) }
        if ($experiment.isa) {
            $env:ONEDNN_MAX_CPU_ISA = $experiment.isa
            $env:DNNL_MAX_CPU_ISA = $experiment.isa
        }
        # Primitive creation records can identify actual precision/dispatch when
        # this SDK enables oneDNN verbosity. Lack of records remains unknown.
        $env:ONEDNN_VERBOSE = 'profile_create'
        $env:DNNL_VERBOSE = 'profile_create'
        $name = $experiment.name
        & $monitor "$output/$name.process.json" "$output/$name.stdout" "$output/$name.stderr" -- $probe `
            --model $model --audio $audio --cache "$output/private-cache/$($experiment.cache)" `
            --device CPU --language '<|en|>' --diagnostic-profile $experiment.profile
        $status = $LASTEXITCODE
        $text = $null
        $parseError = $null
        try {
            $raw = Get-Content "$output/$name.stdout" -Raw
            # oneDNN verbosity can share stdout with the final probe JSON.
            $json = [regex]::Match($raw, '(?s)\{\r?\n"openvino_version".*\}\s*$').Value
            $text = ($json | ConvertFrom-Json).text.Trim()
        }
        catch { $parseError = $_.Exception.Message }
        $results += @{name=$name; profile=$experiment.profile; requestedIsa=$experiment.isa; exit=$status; text=$text; matchesFrozenText=($text -ceq $expected.text); parseError=$parseError}
        if (Test-Path "$output/$name.process.json") {
            $modules += (Get-Content "$output/$name.process.json" -Raw | ConvertFrom-Json).loadedModules
        }
    }
    $moduleHashes = foreach ($module in ($modules | Sort-Object -Unique)) {
        if ($module -notmatch '\.dll$|\.so(\.|$)') { continue }
        try { @{path=$module; sha256=(Get-FileHash -LiteralPath $module -Algorithm SHA256).Hash.ToLowerInvariant()} }
        catch { @{path=$module; hashError=$_.Exception.Message} }
    }
    ConvertTo-Json -InputObject @($moduleHashes) -Depth 3 | Set-Content -Encoding utf8NoBOM "$output/loaded-library-hashes.json"
    $results | ConvertTo-Json -Depth 4 | Set-Content -Encoding utf8NoBOM "$output/experiments.json"
    $results | Format-Table name, exit, matchesFrozenText, text -AutoSize | Out-String -Width 180 | Write-Output
} finally {
    $env:PATH = $originalPath
    $env:LD_LIBRARY_PATH = $originalLoader
    foreach ($key in $controlled) { [Environment]::SetEnvironmentVariable($key, $saved[$key]) }
}
