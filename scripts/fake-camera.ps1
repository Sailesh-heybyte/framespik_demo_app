# Acts like a camera: sends photos to the phone over FTP, exactly the way a Sony / Canon /
# Nikon does with FTP transfer. Use it to test without the real camera.
#
#   1. Turn on the phone's hotspot and connect this PC to it (Wi-Fi).
#   2. In the app: open an event, tap Start receiving, note the Phone address and Password.
#   3. Run:
#      powershell -ExecutionPolicy Bypass -File scripts\fake-camera.ps1 -Phone 192.168.x.x -Password 123456 -Folder "C:\photos\test"
#
# Every .JPG / .ARW (or other RAW) in -Folder is sent, RAW and JPEG of a shot one after the other.

param(
  [Parameter(Mandatory = $true)][string]$Phone,
  [Parameter(Mandatory = $true)][string]$Password,
  [Parameter(Mandatory = $true)][string]$Folder,
  [string]$User = "cam1",
  [int]$Port = 2121,
  [double]$SecondsBetweenShots = 2
)

$ErrorActionPreference = "Stop"

$files = Get-ChildItem -Path $Folder -File | Where-Object {
  $_.Extension -match '^\.(jpg|jpeg|arw|cr2|cr3|nef|raf|dng|orf|rw2)$'
} | Sort-Object BaseName, @{ Expression = { if ($_.Extension -match 'jpe?g') { 1 } else { 0 } } }

if (-not $files) { throw "No JPG or RAW files in $Folder" }

Write-Host "Sending $($files.Count) files to ftp://${Phone}:$Port as $User"
$lastStem = ""
foreach ($file in $files) {
  if ($lastStem -and $file.BaseName -ne $lastStem) { Start-Sleep -Seconds $SecondsBetweenShots }
  $lastStem = $file.BaseName

  $request = [System.Net.FtpWebRequest]::Create("ftp://${Phone}:$Port/$($file.Name)")
  $request.Method = [System.Net.WebRequestMethods+Ftp]::UploadFile
  $request.Credentials = New-Object System.Net.NetworkCredential($User, $Password)
  $request.UsePassive = $true
  $request.UseBinary = $true
  $request.KeepAlive = $false
  $request.Timeout = 60000

  $started = Get-Date
  $bytes = [System.IO.File]::ReadAllBytes($file.FullName)
  $request.ContentLength = $bytes.Length
  $stream = $request.GetRequestStream()
  $stream.Write($bytes, 0, $bytes.Length)
  $stream.Close()
  $response = $request.GetResponse()
  $seconds = ((Get-Date) - $started).TotalSeconds
  $mbps = [math]::Round(($bytes.Length * 8 / 1MB) / [math]::Max($seconds, 0.01), 1)
  Write-Host ("  {0,-20} {1,8:N1} MB  {2,5:N1} s  {3} Mbit/s  {4}" -f $file.Name, ($bytes.Length / 1MB), $seconds, $mbps, $response.StatusDescription.Trim())
  $response.Close()
}
Write-Host "Done."
