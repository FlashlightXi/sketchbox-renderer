# Registers Sketchbox with Windows for the current user: a Start menu entry (searchable from Start)
# and a desktop shortcut, both pointing at bin\Sketchbox.exe with this folder as the working directory.
# Run again after moving the folder. Remove with:  .\install.ps1 -Uninstall
param([switch]$Uninstall)
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$exe = Join-Path $root 'bin\Sketchbox.exe'
$links = @(
  (Join-Path ([Environment]::GetFolderPath('Programs')) 'Sketchbox.lnk'),
  (Join-Path ([Environment]::GetFolderPath('Desktop')) 'Sketchbox.lnk')
)
if ($Uninstall) {
  foreach ($l in $links) { if (Test-Path $l) { Remove-Item $l; "Removed $l" } }
  return
}
if (-not (Test-Path $exe)) { throw "Build first: $exe not found (run build.bat)." }
$shell = New-Object -ComObject WScript.Shell
foreach ($l in $links) {
  $s = $shell.CreateShortcut($l)
  $s.TargetPath = $exe
  $s.WorkingDirectory = $root
  $s.IconLocation = "$exe,0"
  $s.Description = 'Sketchbox: C++ sketches with GPU rendering and fast video export'
  $s.Save()
  "Created $l"
}
