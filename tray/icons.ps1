# Rebuild the embedded icon family with Windows PowerShell or PowerShell 7.
Add-Type -AssemblyName System.Drawing

function New-ScreenCamMark([int]$Size, [bool]$Live) {
    # Render a simple silhouette on a 16-unit grid. Supersample the small sizes
    # so the diagonal arrow and the detached viewfinder stay distinct at 100%.
    $pixels = [Math]::Max(192, $Size * 2)
    $canvas = [Drawing.Bitmap]::new($pixels, $pixels)
    $g = [Drawing.Graphics]::FromImage($canvas)
    $g.SmoothingMode = 'AntiAlias'
    $g.ScaleTransform($pixels / 16.0, $pixels / 16.0)
    $body = [Drawing.Drawing2D.GraphicsPath]::new()
    $body.AddArc([single]0.35, [single]2.45, [single]5, [single]5, [single]180, [single]90)
    $body.AddArc([single]6.5, [single]2.45, [single]5, [single]5, [single]270, [single]90)
    $body.AddArc([single]6.5, [single]8.55, [single]5, [single]5, [single]0, [single]90)
    $body.AddArc([single]0.35, [single]8.55, [single]5, [single]5, [single]90, [single]90)
    $body.CloseFigure()
    $body.StartFigure()
    $body.AddLine([single]12.50, [single]6, [single]14.8, [single]4.4)
    $body.AddBezier([single]14.8, [single]4.4, [single]15.3, [single]4.08, [single]15.7, [single]4.29, [single]15.7, [single]4.9)
    $body.AddLine([single]15.7, [single]4.9, [single]15.7, [single]11.1)
    $body.AddBezier([single]15.7, [single]11.1, [single]15.7, [single]11.71, [single]15.3, [single]11.92, [single]14.8, [single]11.6)
    $body.AddLine([single]14.8, [single]11.6, [single]12.5, [single]10)
    $body.CloseFigure()
    $top, $bottom = if ($Live) { '#FF9A8B','#FF515F' } else { '#A6FBE4','#46DFB8' }
    $gradient = [Drawing.Drawing2D.LinearGradientBrush]::new(
        [Drawing.PointF]::new(0,0), [Drawing.PointF]::new(4,16),
        [Drawing.ColorTranslator]::FromHtml($top), [Drawing.ColorTranslator]::FromHtml($bottom))
    $outline = [Drawing.Pen]::new([Drawing.Color]::FromArgb(115,9,38,36),0.50)
    $outline.LineJoin = 'Round'
    $g.DrawPath($outline, $body)
    $g.FillPath($gradient, $body)
    $ink = [Drawing.SolidBrush]::new([Drawing.ColorTranslator]::FromHtml('#102528'))
    $pen = [Drawing.Pen]::new($ink, 1.65)
    $pen.StartCap = $pen.EndCap = 'Round'
    $pen.LineJoin = 'Round'
    if ($Live) {
        $g.FillRectangle($ink, [single]3.5, [single]5.5, [single]5, [single]5)
    } else {
        $g.DrawLine($pen, [single]3.5, [single]10.45, [single]8.2, [single]5.75)
        $g.DrawLines($pen, [Drawing.PointF[]]@(
            [Drawing.PointF]::new(4.35,5.75), [Drawing.PointF]::new(8.2,5.75),
            [Drawing.PointF]::new(8.2,9.6)))
    }
    $icon = [Drawing.Bitmap]::new($Size, $Size)
    $output = [Drawing.Graphics]::FromImage($icon)
    $output.InterpolationMode = 'HighQualityBicubic'
    $output.PixelOffsetMode = 'Half'
    $output.DrawImage($canvas, 0, 0, $Size, $Size)
    foreach ($resource in @($g, $body, $pen, $ink, $outline, $gradient, $canvas, $output)) {
        $resource.Dispose()
    }
    return $icon
}

foreach ($name in 'ScreenCam','Live') {
    $sizes = 16,20,24,28,32,40,48,64,96,128,256
    $data = [IO.MemoryStream]::new()
    $header = [IO.BinaryWriter]::new([IO.File]::Create((Join-Path $PSScriptRoot "$name.ico")))
    try {
        $header.Write([uint16]0)
        $header.Write([uint16]1)
        $header.Write([uint16]$sizes.Length)
        foreach ($size in $sizes) {
            $offset = $data.Position
            $icon = New-ScreenCamMark $size ($name -eq 'Live')
            $encoded = [IO.MemoryStream]::new()
            $icon.Save($encoded, [Drawing.Imaging.ImageFormat]::Png)
            $icon.Dispose()
            $encoded.WriteTo($data)
            $encoded.Dispose()
            $header.Write([byte]($size % 256))
            $header.Write([byte]($size % 256))
            $header.Write([uint16]0)
            $header.Write([uint16]1)
            $header.Write([uint16]32)
            $header.Write([uint32]($data.Position - $offset))
            $header.Write([uint32](6 + $sizes.Length * 16 + $offset))
        }
        $header.Write($data.ToArray())
    } finally {
        $data.Dispose()
        $header.Dispose()
    }
}
