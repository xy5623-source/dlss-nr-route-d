param([string]$Path)
$bytes = [IO.File]::ReadAllBytes($Path)
$ascii = [Text.Encoding]::ASCII.GetString($bytes)
$uni = [Text.Encoding]::Unicode.GetString($bytes)
$set = New-Object System.Collections.Generic.HashSet[string]
foreach ($t in @($ascii, $uni)) {
  foreach ($m in [regex]::Matches($t, 'VK_(KHR|EXT|INTEL|NV|AMD)_[A-Za-z0-9_]{3,60}')) { [void]$set.Add($m.Value) }
}
$set | Sort-Object
