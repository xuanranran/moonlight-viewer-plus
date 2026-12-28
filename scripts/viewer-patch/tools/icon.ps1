[CmdletBinding()]
param()
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Drawing
$streams=@()
$sizes=@(16,24,32,48,64,128,256)
foreach ($size in $sizes) {
    $bitmap=[Drawing.Bitmap]::new($size,$size)
    $graphics=[Drawing.Graphics]::FromImage($bitmap)
    $graphics.SmoothingMode='AntiAlias'
    $scale=[single]($size/128.0)
    $graphics.ScaleTransform($scale,$scale)
    $base=[Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(14,32,45))
    $mint=[Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(88,236,200))
    $pen=[Drawing.Pen]::new([Drawing.Color]::White,9)
    $pen.StartCap=$pen.EndCap='Round'
    $graphics.FillEllipse($base,1,1,126,126)
    $graphics.FillEllipse($mint,21,25,82,82)
    $graphics.FillEllipse($base,43,13,74,74)
    $graphics.DrawLine($pen,82,32,82,64)
    $graphics.DrawLine($pen,66,48,98,48)
    $mem=[IO.MemoryStream]::new()
    $bitmap.Save($mem,[Drawing.Imaging.ImageFormat]::Png)
    $streams+=,$mem.ToArray()
    $pen.Dispose(); $base.Dispose(); $mint.Dispose(); $graphics.Dispose(); $bitmap.Dispose(); $mem.Dispose()
}
$file=Join-Path $PSScriptRoot '..\build\manager.ico'
$writer=[IO.BinaryWriter]::new([IO.File]::Create($file))
try {
    $writer.Write([uint16]0);$writer.Write([uint16]1);$writer.Write([uint16]$sizes.Count)
    $offset=6+16*$sizes.Count
    for($i=0;$i -lt $sizes.Count;$i++) {
        $writer.Write([byte]($sizes[$i]%256));$writer.Write([byte]($sizes[$i]%256))
        $writer.Write([uint16]0);$writer.Write([uint16]1);$writer.Write([uint16]32)
        $writer.Write([uint32]$streams[$i].Length);$writer.Write([uint32]$offset)
        $offset+=$streams[$i].Length
    }
    foreach($block in $streams){ $writer.Write([byte[]]$block) }
} finally { $writer.Dispose() }
