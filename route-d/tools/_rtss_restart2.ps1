$ErrorActionPreference = 'SilentlyContinue'
Get-Process RTSS,RTSSHooksLoader64 | Stop-Process -Force
Start-Sleep -Milliseconds 1500
Start-Process -FilePath 'C:\Program Files (x86)\RivaTuner Statistics Server\RTSS.exe'
Start-Sleep -Seconds 4
Write-Host ('RTSS pid=' + ((Get-Process RTSS | Select-Object -First 1).Id))
