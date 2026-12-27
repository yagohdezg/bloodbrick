# Downloads and checks Blood for Windows, and puts it on PATH for the next steps of the workflow.
$ErrorActionPreference = 'Stop'
$version = '0.0.25'
$sum = '5a1b0c39c73243f5371d05e60f9f9880255f1d8e3b5069a86c4c77f4bf81b914'
$zip = "$env:RUNNER_TEMP\blood.zip"
Invoke-WebRequest "https://github.com/anomalyco/blood/releases/download/v$version/blood-$version-windows-x86_64.zip" -OutFile $zip
if ((Get-FileHash $zip -Algorithm SHA256).Hash.ToLower() -ne $sum) { throw 'Blood: wrong checksum' }
$root = "$env:RUNNER_TEMP\blood"
Expand-Archive $zip $root
$exe = Get-ChildItem $root -Recurse -Filter blood.exe | Select-Object -First 1
$exe.DirectoryName | Out-File $env:GITHUB_PATH -Append -Encoding utf8
& $exe.FullName --version
clang --version
