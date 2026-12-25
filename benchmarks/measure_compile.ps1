param([int]$HardTimeoutSeconds = 150, [string]$OutputDirectory = 'build/perf')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$outDir = Join-Path $root $OutputDirectory
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$csvPath = Join-Path $outDir 'compile.csv'
$probe = Join-Path $PSScriptRoot 'compile_probe.cpp'
$compiler = (Get-Command g++).Source
$version = (& $compiler --version | Select-Object -First 1)
$cases = [System.Collections.Generic.List[object]]::new()
function Add-Case([int]$n,[string]$kind,[int]$length,[int]$budget,[int]$ops,[int]$repeat,[bool]$empty=$false) { $cases.Add([pscustomobject]@{N=$n;Kind=$kind;Length=$length;Budget=$budget;Ops=$ops;Repeat=$repeat;Empty=$empty}) }
foreach ($n in @(8,128,255,256,257)) { Add-Case $n 'dense' 12 100000 33554432 1; Add-Case $n 'empty' 12 100000 33554432 1 $true }
foreach ($b in @(0,128)) { Add-Case 128 'dense' 12 $b 33554432 1 }
Add-Case 128 'sparse' 12 100000 33554432 1
Add-Case 128 'string' 64 0 33554432 1
Add-Case 128 'string' 64 128 33554432 1
Add-Case 128 'string' 64 100000 33554432 1
Add-Case 128 'string' 64 100000 1000000000 1
$rows = [System.Collections.Generic.List[object]]::new()
function Get-TreeIds([int]$RootPid) { $all=@(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue); $ids=[System.Collections.Generic.HashSet[int]]::new(); [void]$ids.Add($RootPid); $changed=$true; while($changed){$changed=$false;foreach($q in $all){if($ids.Contains([int]$q.ParentProcessId)-and $ids.Add([int]$q.ProcessId)){$changed=$true}}}; return $ids }
foreach ($c in $cases) {
  for ($rep=1; $rep -le $c.Repeat; $rep++) {
    $kind=$c.Kind; $caseId=('N{0}_{1}_L{2}_B{3}_ops{4}_r{5}' -f $c.N,$kind,$c.Length,$c.Budget,$c.Ops,$rep)
    $out=Join-Path $outDir ($caseId+'.stdout.log'); $err=Join-Path $outDir ($caseId+'.stderr.log'); $exe=Join-Path $outDir ($caseId+'.exe')
    $kindCode=if($kind -eq 'dense'){0}elseif($kind -eq 'sparse'){1}else{2}; $emptyFlag=if($c.Empty){1}else{0}
    $args=@('-std=c++26','-O2','-ftime-report',('-fconstexpr-ops-limit='+$c.Ops),'-I',(Join-Path $root 'include'),('-DPROBE_N='+$c.N),('-DKEY_KIND='+$kindCode),('-DKEY_LENGTH='+$c.Length),('-DBUDGET='+$c.Budget),('-DBUILD_EMPTY='+$emptyFlag),'-x','c++',$probe,'-o',$exe)
    $started=Get-Date; $p=Start-Process -FilePath $compiler -ArgumentList $args -PassThru -NoNewWindow -RedirectStandardOutput $out -RedirectStandardError $err
    $rootPid=$p.Id; $cc1Seen=$false; $cc1Peak=0L; $parentPeak=0L; $maxSinglePeak=0L; $sampledTreePeakRss=0L; $timedOut=$false; $samples=0; $sampleDurations=[System.Collections.Generic.List[double]]::new()
    while (-not $p.HasExited) {
      $sampleStarted=[Diagnostics.Stopwatch]::GetTimestamp(); $currentTreeRss=0L; $ids=Get-TreeIds $rootPid; foreach($pidValue in $ids){try{$q=[Diagnostics.Process]::GetProcessById($pidValue);$q.Refresh();$currentTreeRss += [long]$q.WorkingSet64;$singlePeak=[long]$q.PeakWorkingSet64;if($singlePeak -gt $maxSinglePeak){$maxSinglePeak=$singlePeak};if($pidValue -eq $rootPid -and $singlePeak -gt $parentPeak){$parentPeak=$singlePeak};if($q.ProcessName -match '^cc1plus'){$cc1Seen=$true;if($singlePeak -gt $cc1Peak){$cc1Peak=$singlePeak}}}catch{}}; $samples++; if($currentTreeRss -gt $sampledTreePeakRss){$sampledTreePeakRss=$currentTreeRss}; $sampleDurations.Add([Math]::Round(([Diagnostics.Stopwatch]::GetTimestamp()-$sampleStarted)*1000.0/[Diagnostics.Stopwatch]::Frequency,3))
      if (((Get-Date)-$started).TotalSeconds -ge $HardTimeoutSeconds) {$timedOut=$true;break}; Start-Sleep -Milliseconds 100; $p.Refresh()
    }
    if($timedOut){foreach($pidValue in (Get-TreeIds $rootPid)){try{Stop-Process -Id $pidValue -Force -ErrorAction SilentlyContinue}catch{}}}; try{$p.WaitForExit()}catch{}; $p.Refresh(); $elapsed=[Math]::Round(((Get-Date)-$started).TotalSeconds,3); $exit=if($timedOut){'timeout'}else{[string]$p.ExitCode}
    $runtimeLog=Join-Path $outDir ($caseId+'.runtime.log'); $backend='';$attempts='';$metadata='';$slots='';$selectedBytes='';$sizeof='';$runExit='';$runtimeOutput=''
    if(-not $c.Empty -and -not $timedOut -and $exit -eq '0'){ $run=Start-Process -FilePath $exe -PassThru -NoNewWindow -Wait -RedirectStandardOutput $runtimeLog -RedirectStandardError (Join-Path $outDir ($caseId+'.runtime.stderr.log')); $runExit=[string]$run.ExitCode; $runtimeOutput=(Get-Content $runtimeLog -Raw).Trim(); $parts=$runtimeOutput -split "`r?`n"; if($parts.Length -gt 1){$v=$parts[-1].Split(',');if($v.Length -ge 6){$backend=$v[0];$attempts=$v[1];$metadata=$v[2];$slots=$v[3];$selectedBytes=$v[4];$sizeof=$v[5]}} }
    $actualMean=if($sampleDurations.Count){[Math]::Round((($sampleDurations|Measure-Object -Average).Average),3)}else{0}; $actualMax=if($sampleDurations.Count){[Math]::Round((($sampleDurations|Measure-Object -Maximum).Maximum),3)}else{0}
    $rows.Add([pscustomobject]@{case_id=$caseId;N=$c.N;key_kind=$kind;key_length=$c.Length;budget=$c.Budget;constexpr_ops_limit=$c.Ops;repeat_index=$rep;repeat_count=$c.Repeat;repeat_status=$(if($c.Repeat -gt 1){'repeated'}else{'single'});empty_header=$c.Empty;standard='c++26';optimization='O2';compiler_version=$version;elapsed_seconds=$elapsed;timeout_seconds=$HardTimeoutSeconds;timed_out=$timedOut;exit_code=$exit;runtime_exit_code=$runExit;backend=$backend;attempts=$attempts;metadata_bytes=$metadata;sizeof_map_bytes=$sizeof;slot_count=$slots;selected_bytes=$selectedBytes;probe_output=$runtimeOutput;requested_sleep_interval_ms=100;sample_count=$samples;sample_measurement_mean_ms=$actualMean;sample_measurement_max_ms=$actualMax;cc1plus_seen=$cc1Seen;cc1plus_peak_working_set64_bytes=$cc1Peak;gxx_parent_peak_working_set64_bytes=$parentPeak;max_single_process_peak_ws_bytes=$maxSinglePeak;sampled_tree_peak_rss_bytes=$sampledTreePeakRss;stdout_log=(Split-Path $out -Leaf);runtime_log=(Split-Path $runtimeLog -Leaf);ftime_report_log=(Split-Path $err -Leaf)})
    $rows | Export-Csv -NoTypeInformation -Encoding UTF8 -Path $csvPath; Write-Host ("{0} duration={1}s cc1plus={2} exit={3}" -f $caseId,$elapsed,$cc1Seen,$exit)
  }
}
