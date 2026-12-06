$script = 'F:\DS_WorkS\dlss-nr\route-d\tools\rtss-osd.ps1'
$out = 'F:\DS_WorkS\dlss-nr\logs\rtss-on3.txt'
$inner = "& '$script' *> '$out'"
$p = Start-Process -FilePath 'powershell.exe' -Verb RunAs -ArgumentList @('-NoProfile','-ExecutionPolicy','Bypass','-Command',$inner) -Wait -PassThru
Write-Host ('elevated exit=' + $p.ExitCode)
