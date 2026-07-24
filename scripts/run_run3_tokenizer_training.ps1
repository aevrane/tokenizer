param(
    [string]$TokenizerRepo = "C:\MINA\tokenizer",
    [string]$SourceRepoRoot = "C:\Sources\MINA-Main",
    [string]$Phase3Root = "D:\Datasets\Phase 3 Surgically filtered and tagged",
    [string]$CorpusShardsRoot = "D:\CorpusShards",
    [string]$OriginalTwainPath = "C:\Sources\SecondBrain\02_Projects\Data-Digestion\Raw-Documents\Mark-Twain.txt",
    [string]$PreparedCorpusRoot = "D:\TokenizerRun3PreparedCorpus",
    [string]$OutputRoot = "D:\TokenizerRun3Output",
    [int]$VocabSize = 32000,
    [int]$SampledSentenceCount = 5000000,
    [int]$ProgressEveryLines = 250000,
    [int]$StatusEverySeconds = 30,
    [switch]$ForceRescan,
    [switch]$DryRun
)

$ErrorActionPreference = "Stop"

function Write-StatusLine {
    param(
        [string]$Message,
        [double]$Percent = -1
    )

    $stamp = Get-Date -Format "yyyy-MM-dd HH:mm:ss"
    if ($Percent -ge 0) {
        Write-Host ("[{0}] {1,6:N2}% {2}" -f $stamp, $Percent, $Message)
    } else {
        Write-Host ("[{0}]        {1}" -f $stamp, $Message)
    }
}

function Ensure-Directory {
    param([string]$Path)

    if (-not (Test-Path -LiteralPath $Path)) {
        New-Item -ItemType Directory -Path $Path | Out-Null
    }
}

function Link-Or-Keep {
    param(
        [string]$Source,
        [string]$Destination
    )

    if (Test-Path -LiteralPath $Destination) {
        return
    }

    Ensure-Directory -Path (Split-Path -Parent $Destination)
    New-Item -ItemType HardLink -Path $Destination -Target $Source | Out-Null
}

function Copy-TreeAsHardLinks {
    param(
        [string]$SourceRoot,
        [string]$DestinationRoot
    )

    Ensure-Directory -Path $DestinationRoot
    $sourceRootItem = Get-Item -LiteralPath $SourceRoot
    $files = Get-ChildItem -LiteralPath $SourceRoot -File -Recurse
    $count = 0
    foreach ($file in $files) {
        $relative = $file.FullName.Substring($sourceRootItem.FullName.Length).TrimStart("\")
        $destination = Join-Path $DestinationRoot $relative
        Link-Or-Keep -Source $file.FullName -Destination $destination
        $count += 1
        if (($count % 50) -eq 0) {
            Write-StatusLine -Message "prepared $count hard-linked files from $SourceRoot" -Percent 3
        }
    }
    return $count
}

function Write-LabeledTwain {
    param(
        [string]$Source,
        [string]$Destination
    )

    Ensure-Directory -Path (Split-Path -Parent $Destination)
    $headingPattern = '^(CHAPTER|Chapter|BOOK|Book|LETTER|Letter|PREFACE|INTRODUCTION|APPENDIX|THE [A-Z0-9][A-Z0-9 ,''"`-]+)$'
    $reader = [System.IO.StreamReader]::new($Source, [System.Text.Encoding]::UTF8, $true)
    $writer = [System.IO.StreamWriter]::new($Destination, $false, [System.Text.UTF8Encoding]::new($false))
    try {
        $section = 0
        while (($line = $reader.ReadLine()) -ne $null) {
            if ($line -match $headingPattern) {
                if ($section -gt 0) {
                    $writer.WriteLine("<eos>")
                }
                $section += 1
                $label = $line.Trim()
                $writer.WriteLine("<bos> <|Mark-Twain|>")
                $writer.WriteLine(("<|chapter:{0:D5}|> {1}" -f $section, $label))
            }

            $writer.WriteLine($line)
        }
        if ($section -gt 0) {
            $writer.WriteLine("<eos>")
        }
    }
    finally {
        $reader.Dispose()
        $writer.Dispose()
    }
}

function Read-ProgressJson {
    param([string]$Path)

    if (-not (Test-Path -LiteralPath $Path)) {
        return $null
    }

    try {
        return Get-Content -Raw -LiteralPath $Path | ConvertFrom-Json
    }
    catch {
        return $null
    }
}

function Convert-ProgressToPercent {
    param($Progress)

    if ($null -eq $Progress) {
        return 10
    }

    if ($Progress.status -eq "completed") {
        return 100
    }

    if ($Progress.phase -eq "scanning_corpus" -and $Progress.total_files -gt 0) {
        return [Math]::Min(45, 10 + (35 * ([double]$Progress.files_processed / [double]$Progress.total_files)))
    }

    if ($Progress.phase -eq "sampling_training_input" -and $Progress.total_files -gt 0) {
        return [Math]::Min(75, 45 + (30 * ([double]$Progress.files_processed / [double]$Progress.total_files)))
    }

    if ($Progress.phase -eq "sentencepiece_training") {
        return 85
    }

    if ($Progress.phase -eq "writing_reports") {
        return 95
    }

    return 10
}

$releaseExe = Join-Path $TokenizerRepo "build\Release\tokenizer_train_tool.exe"
$vcpkgBin = Join-Path $TokenizerRepo "vcpkg_installed\x64-windows\bin"
$progressPath = Join-Path $OutputRoot "manifests\tokenizer\tokenizer_training_progress.json"
$stdoutLog = Join-Path $OutputRoot "reports\tokenizer\run3_train_stdout.log"
$stderrLog = Join-Path $OutputRoot "reports\tokenizer\run3_train_stderr.log"

Write-StatusLine -Message "Run 3 tokenizer training wrapper started. Release configuration is required." -Percent 0
Ensure-Directory -Path $PreparedCorpusRoot
Ensure-Directory -Path $OutputRoot
Ensure-Directory -Path (Split-Path -Parent $stdoutLog)

Write-StatusLine -Message "configuring Release build" -Percent 1
cmake -S $TokenizerRepo -B (Join-Path $TokenizerRepo "build") | Out-Host

Write-StatusLine -Message "building Release tokenizer_train_tool" -Percent 2
cmake --build (Join-Path $TokenizerRepo "build") --config Release --target tokenizer_train_tool | Out-Host

if (-not (Test-Path -LiteralPath $releaseExe)) {
    throw "Release tokenizer_train_tool was not found at $releaseExe"
}
if (-not (Test-Path -LiteralPath $vcpkgBin)) {
    throw "Runtime DLL directory was not found at $vcpkgBin"
}

$env:PATH = "$vcpkgBin;$env:PATH"
Write-StatusLine -Message "using runtime DLL path $vcpkgBin" -Percent 2

& $releaseExe --help *> $null
if ($LASTEXITCODE -ne 0) {
    throw "Release tokenizer_train_tool preflight failed. Check runtime DLL availability under $vcpkgBin"
}

Write-StatusLine -Message "preparing combined corpus root at $PreparedCorpusRoot" -Percent 3
$phaseCount = Copy-TreeAsHardLinks -SourceRoot $Phase3Root -DestinationRoot (Join-Path $PreparedCorpusRoot "phase3_forced")
$shardCount = Copy-TreeAsHardLinks -SourceRoot $CorpusShardsRoot -DestinationRoot (Join-Path $PreparedCorpusRoot "corpus_shards")

$labeledTwain = Join-Path $PreparedCorpusRoot "phase3_forced\twain_prose_labeled_from_original.txt"
Write-StatusLine -Message "writing labeled Twain prose from $OriginalTwainPath" -Percent 4
Write-LabeledTwain -Source $OriginalTwainPath -Destination $labeledTwain

Write-StatusLine -Message "prepared $phaseCount Phase 3 files, $shardCount shard files, plus labeled Twain source" -Percent 5

$args = @(
    "--source-repo-root", $SourceRepoRoot,
    "--dataset-root", $Phase3Root,
    "--output-root", $OutputRoot,
    "--corpus-root", $PreparedCorpusRoot,
    "--vocab-size", $VocabSize,
    "--sampled-sentence-count", $SampledSentenceCount,
    "--progress-every-lines", $ProgressEveryLines,
    "--print-config",
    "--quiet-trainer"
)

if ($ForceRescan) {
    $args += "--force-rescan"
}
if ($DryRun) {
    $args += "--dry-run"
}

Write-StatusLine -Message "starting Release tokenizer_train_tool" -Percent 10
$runStartedAt = Get-Date
$trainerJob = Start-Job -ScriptBlock {
    param(
        [string]$Exe,
        [string[]]$ToolArgs,
        [string]$WorkingDirectory,
        [string]$PathValue,
        [string]$StdoutPath,
        [string]$StderrPath
    )

    Set-Location -LiteralPath $WorkingDirectory
    $env:PATH = $PathValue
    & $Exe @ToolArgs > $StdoutPath 2> $StderrPath
    [pscustomobject]@{ ExitCode = $LASTEXITCODE }
} -ArgumentList $releaseExe, $args, $TokenizerRepo, $env:PATH, $stdoutLog, $stderrLog

while ($trainerJob.State -eq "Running") {
    Start-Sleep -Seconds $StatusEverySeconds
    $progress = Read-ProgressJson -Path $progressPath
    $percent = Convert-ProgressToPercent -Progress $progress
    $elapsed = New-TimeSpan -Start $runStartedAt -End (Get-Date)
    $elapsedText = $elapsed.ToString("hh\:mm\:ss")
    if ($null -eq $progress) {
        Write-StatusLine -Message "elapsed=$elapsedText waiting for progress file at $progressPath" -Percent $percent
    } elseif ($progress.phase -eq "sentencepiece_training") {
        Write-StatusLine -Message ("SentencePiece heartbeat elapsed={0} status={1} selected_input_lines={2} trainer_last_update={3}" -f $elapsedText, $progress.status, $progress.selected_lines, $progress.last_update) -Percent $percent
    } else {
        Write-StatusLine -Message ("elapsed={0} status={1} phase={2} files={3}/{4} lines={5} selected={6} current={7}" -f $elapsedText, $progress.status, $progress.phase, $progress.files_processed, $progress.total_files, $progress.lines_scanned, $progress.selected_lines, $progress.current_file) -Percent $percent
    }
}

$jobResult = Receive-Job -Job $trainerJob -Wait
Remove-Job -Job $trainerJob
$finalProgress = Read-ProgressJson -Path $progressPath
$exitCode = if ($null -ne $jobResult) { [int]$jobResult[-1].ExitCode } else { 1 }
if ($null -eq $exitCode) {
    $exitCode = 1
}
if ($exitCode -ne 0) {
    Write-StatusLine -Message "tokenizer_train_tool failed with exit code $exitCode. See $stderrLog and $stdoutLog" -Percent 100
    exit $exitCode
}

Write-StatusLine -Message "tokenizer_train_tool completed. Progress: $progressPath" -Percent 100
Write-StatusLine -Message "stdout log: $stdoutLog"
Write-StatusLine -Message "stderr log: $stderrLog"
if ($null -ne $finalProgress) {
    Write-StatusLine -Message ("final status={0} phase={1} selected={2}" -f $finalProgress.status, $finalProgress.phase, $finalProgress.selected_lines)
}
