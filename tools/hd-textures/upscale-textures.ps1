# Upscale a PCSX2 texture dump with Real-ESRGAN (tools\realesrgan, not in git) into PCSX2 replacement PNGs.
# Same file names as the dump, so the bridge swaps them in. Skips: files already in -Out or -Skip folders,
# and changing pictures (a dump name group "<clut>-<tex0>" with more than -MaxVariants files, e.g. movie frames).
# Small textures (longest side <= 128) come out 4x, bigger ones 2x (4x then shrunk) to keep the size sane.
param(
    [Parameter(Mandatory)] [string]$Dumps,      # ...\SLUS-20864\dumps
    [Parameter(Mandatory)] [string]$Out,        # where the HD PNGs go (e.g. a staging folder, then copy to replacements)
    [string[]]$Skip = @(),                      # folders whose file names are already done (e.g. the replacements folder)
    [int]$MaxVariants = 40,
    [string]$Model = 'realesrgan-x4plus',
    [string]$Work = "$env:TEMP\tek-upscale",
    [string]$Exe = ''                           # realesrgan-ncnn-vulkan.exe (setup: the one it downloaded)
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$exe = if ($Exe) { $Exe } else { Join-Path $PSScriptRoot '..\realesrgan\bin\realesrgan-ncnn-vulkan.exe' }
if (!(Test-Path $exe)) { throw "Real-ESRGAN not found: $exe" }
New-Item -ItemType Directory -Force $Out | Out-Null
$done = @{}
foreach ($d in @($Out) + $Skip) { if (Test-Path $d) { Get-ChildItem $d -Filter *.png | ForEach-Object { $done[$_.Name] = 1 } } }

$all = Get-ChildItem $Dumps -Filter *.png
$groups = $all | Group-Object { ($_.Name -split '-', 2)[1] }
$changing = @{}; foreach ($g in $groups) { if ($g.Count -gt $MaxVariants) { $changing[$g.Name] = $g.Count } }
foreach ($k in $changing.Keys) { "skip changing picture group $k ($($changing[$k]) files)" }
$todo = $all | Where-Object { !$done.ContainsKey($_.Name) -and !$changing.ContainsKey(($_.Name -split '-', 2)[1]) }
"to upscale: $($todo.Count) of $($all.Count)"
if ($todo.Count -eq 0) { return }

if (Test-Path $Work) { Remove-Item $Work -Recurse -Force }
$in = New-Item -ItemType Directory -Force "$Work\in"; $up = New-Item -ItemType Directory -Force "$Work\up"
$todo | Copy-Item -Destination $in
$ErrorActionPreference = 'Continue'   # Real-ESRGAN prints its progress on stderr (PS 5.1 would stop on it)
& $exe -i $in -o $up -n $Model -s 4 -f png 2>&1 | Out-Null
$ErrorActionPreference = 'Stop'

$n = 0
foreach ($f in $todo) {
    $src = Join-Path $up $f.Name
    if (!(Test-Path $src)) { "missing output: $($f.Name)"; continue }
    $o = [Drawing.Image]::FromFile($f.FullName); $side = [Math]::Max($o.Width, $o.Height); $ow = $o.Width; $oh = $o.Height; $o.Dispose()
    if ($side -le 128) { Copy-Item $src (Join-Path $Out $f.Name) }
    else {
        $b = [Drawing.Image]::FromFile($src)
        $s = New-Object Drawing.Bitmap ($ow * 2), ($oh * 2), ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $g = [Drawing.Graphics]::FromImage($s); $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'HighQuality'
        $g.CompositingMode = 'SourceCopy'; $g.DrawImage($b, 0, 0, $ow * 2, $oh * 2); $g.Dispose(); $b.Dispose()
        $s.Save((Join-Path $Out $f.Name), [Drawing.Imaging.ImageFormat]::Png); $s.Dispose()
    }
    $n++
}
Remove-Item $Work -Recurse -Force
"upscaled $n -> $Out"
