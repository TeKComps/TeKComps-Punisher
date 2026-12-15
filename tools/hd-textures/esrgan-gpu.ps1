# TeKComps v1.0.11 (Dec 15, 2026): which graphics card Real-ESRGAN should use (its -g number).
# Real-ESRGAN (ncnn) numbers the Vulkan cards itself: "[0 NVIDIA GeForce RTX 5070 Laptop GPU]  queueC=...". On a laptop
# with a built-in chip and a dedicated card it could pick the built-in one, which is slow and has little memory. This
# starts it once on a 16x16 picture, reads that list and picks the dedicated card:
#   NVIDIA first, then AMD Radeon RX / Radeon Pro, then Intel Arc; never an Intel UHD/Iris or a built-in Radeon
#   ("Radeon(TM) Graphics", "Radeon 890M Graphics") while another card is there.
# TEK_HD_GPU=<number> chooses one by hand. TEK_TEST_ESRGAN_DEVICES="name1|name2" (tests) fakes the list.
#   . .\esrgan-gpu.ps1; $g = Get-EsrganGpu -Exe <realesrgan-ncnn-vulkan.exe> -Work <temp folder>   # -1 = its own choice
function Get-EsrganDeviceList([string]$Exe, [string]$Work) {
    if ($env:TEK_TEST_ESRGAN_DEVICES) { return @($env:TEK_TEST_ESRGAN_DEVICES.Split('|')) }
    $in = Join-Path $Work 'gpu-in'; $out = Join-Path $Work 'gpu-out'
    New-Item -ItemType Directory -Force $in, $out | Out-Null
    Add-Type -AssemblyName System.Drawing
    $bmp = New-Object Drawing.Bitmap 16, 16
    $bmp.Save((Join-Path $in 'gpu.png'), [Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
    $err = Join-Path $Work 'gpu-list.txt'
    $p = Start-Process -FilePath $Exe -ArgumentList @('-i', "`"$in`"", '-o', "`"$out`"", '-n', 'realesr-animevideov3', '-s', '4', '-f', 'png') `
        -WindowStyle Hidden -PassThru -RedirectStandardError $err
    if (-not $p.WaitForExit(60000)) { try { $p.Kill() } catch {} }
    $names = @{}
    foreach ($l in Get-Content -LiteralPath $err -ErrorAction SilentlyContinue) {
        if ($l -match '^\[(\d+) (.+?)\]\s') { $names[[int]$Matches[1]] = $Matches[2] }
    }
    Remove-Item -LiteralPath $in, $out -Recurse -Force -ErrorAction SilentlyContinue
    $list = @(); foreach ($k in ($names.Keys | Sort-Object)) { while ($list.Count -lt $k) { $list += '' }; $list += $names[$k] }
    return $list
}
function Get-EsrganGpu([string]$Exe, [string]$Work) {
    if ($env:TEK_HD_GPU -match '^\d+$') { "[hd] Real-ESRGAN graphics card: number $($env:TEK_HD_GPU) (TEK_HD_GPU)" | Write-Host; return [int]$env:TEK_HD_GPU }
    $list = @(Get-EsrganDeviceList $Exe $Work)
    if ($list.Count -le 1) { return -1 }
    $rank = {
        param($n)
        if ($n -match 'NVIDIA|GeForce|RTX|GTX|Quadro') { return 4 }
        if ($n -match 'Radeon.*\b(RX|Pro)\b') { return 3 }
        if ($n -match 'Intel.*Arc') { return 2 }
        if ($n -match 'Intel|UHD|Iris|Radeon\(TM\) Graphics|Radeon Graphics|Radeon \d+M|Vega|llvmpipe|SwiftShader|Microsoft Basic') { return 0 }
        return 1
    }
    $best = -1; $bestRank = -1
    for ($i = 0; $i -lt $list.Count; $i++) {
        if (-not $list[$i]) { continue }
        $r = & $rank $list[$i]
        if ($r -gt $bestRank) { $best = $i; $bestRank = $r }
    }
    Write-Host "[hd] Real-ESRGAN graphics cards: $(($list | ForEach-Object -Begin { $n = 0 } -Process { "$n $_"; $n++ }) -join ', '); using $best ($($list[$best]))"
    return $best
}
