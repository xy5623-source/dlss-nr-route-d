$out = 'F:\DS_WorkS\dlss-nr\logs\rtss-restart2.txt'
$inner = "& 'F:\DS_WorkS\dlss-nr\route-d\tools\_rtss_restart2.ps1' *> '$out'"
$p = Start-Process -FilePath 'powershell.exe' -Verb RunAs -ArgumentList @('-NoProfile','-ExecutionPolicy','Bypass','-Command',$inner) -Wait -PassThru
Write-Host ('elevated exit=' + $p.ExitCode)
