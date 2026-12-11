# 采样 ring0 帧头里的帧号（连续 8 次，间隔 3 秒），判单调性
$exe = 'C:\ProgramData\PcieRemoteRun\payload\uploadex.exe'
$out = 'C:\ProgramData\PcieRemoteRun\framecount.bin'
$res = @()
for ($i = 0; $i -lt 8; $i++) {
    & $exe -d $out | Out-Null
    if (Test-Path $out) {
        $b = [IO.File]::ReadAllBytes($out)
        if ($b.Length -ge 8) { $res += [BitConverter]::ToUInt32($b, 4) }
    }
    Start-Sleep -Seconds 3
}
"frame counters: " + ($res -join ',')
$mono = $true
for ($i = 1; $i -lt $res.Count; $i++) { if ($res[$i] -le $res[$i - 1]) { $mono = $false } }
"monotonic: $mono"
if ($res.Count -ge 2) { "delta total: " + ($res[$res.Count - 1] - $res[0]) + " over " + (($res.Count - 1) * 3) + " s" }
