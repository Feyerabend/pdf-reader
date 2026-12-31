# Opens the reader in a real window and prints with Microsoft Print to PDF.
# Usage: windows_window.ps1 reader.exe file.pdf outdir
param([string]$exe, [string]$pdf, [string]$out)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
$out = (Resolve-Path $out).Path
function Shot($name) {
    $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $i = New-Object System.Drawing.Bitmap $b.Width, $b.Height
    $g = [System.Drawing.Graphics]::FromImage($i)
    $g.CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $b.Size)
    $i.Save("$out\$name.png")
}
function Keys($k) { [System.Windows.Forms.SendKeys]::SendWait($k) }

$printer = Get-CimInstance Win32_Printer -Filter "Name='Microsoft Print to PDF'"
if ($printer) { $printer | Invoke-CimMethod -MethodName SetDefaultPrinter | Out-Null } else { 'No PDF printer here' }

$p = Start-Process (Resolve-Path $exe).Path -ArgumentList "`"$((Resolve-Path $pdf).Path)`"" -PassThru
$null = $p.Handle                                  # keeps the exit code
Start-Sleep 6; $p.Refresh(); Shot 'window'
if ($p.HasExited) { throw "FAIL: ended with code $($p.ExitCode)" }
if (!$p.MainWindowHandle -or !$p.Responding) { throw 'FAIL: no window that answers' }
"ok: window '$($p.MainWindowTitle)'"
(New-Object -ComObject WScript.Shell).AppActivate($p.Id) | Out-Null
Start-Sleep 1

if ($printer) {
    $file = "$out\printed.pdf"
    Keys '^p'; Start-Sleep 4; Shot 'print'
    Keys '{ENTER}'; Start-Sleep 5; Shot 'save'
    Keys $file; Keys '{ENTER}'
    for ($i = 0; $i -lt 40 -and !((Test-Path $file) -and (Get-Item $file).Length -gt 1000); $i++) { Start-Sleep 1 }
    Start-Sleep 3; Shot 'printed'
    if (!(Test-Path $file)) { throw 'FAIL: nothing was printed' }
    "ok: printed $((Get-Item $file).Length) bytes"
}
$p.CloseMainWindow() | Out-Null
if (!$p.WaitForExit(10000)) { throw 'FAIL: did not close' }
if ($p.ExitCode) { throw "FAIL: ended with code $($p.ExitCode)" }
'ok: closed'
