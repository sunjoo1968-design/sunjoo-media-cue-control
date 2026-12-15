# SunjooAn · OBS 33 · SJ migration 1.0.0
[CmdletBinding()]
param([string]$PortableRoot,[switch]$Apply)
$ErrorActionPreference='Stop'
Write-Host 'SunjooAn · SJ OBS 33 · v1.0.0'
if($PortableRoot){
 $base=(Resolve-Path -LiteralPath $PortableRoot).Path
 if(!(Test-Path "$base/portable_mode.txt")){throw 'Portable marker missing'}
 $config="$base/config/obs-studio/plugin_config"
 $bin=$base
}else{
 $base="$env:ProgramData/obs-studio"
 $config="$env:APPDATA/obs-studio/plugin_config"
 $bin="$env:ProgramFiles/obs-studio"
}
if((Get-Item "$bin/bin/64bit/obs.dll").VersionInfo.FileVersion -notmatch '^33\.'){throw 'OBS 33 required'}
$plugins=[IO.Path]::GetFullPath("$base/plugins")
$stamp=[guid]::NewGuid().ToString('N')
$backup=[IO.Path]::GetFullPath("$base/SJ-Backup/$stamp")
$map=[ordered]@{
 'camera-mix-hybrid'='sj-controller'
 'obs-multiview-plus'='sj-multiview'
 'obs-tally-bridge'='sj-tally'
 'sunjoo-auto-chroma'='sj-auto-chroma'
 'scene-anchor'='sj-scene-tree'
 'sunjoo-media-cue-filter'='sj-media-cue'
 'downstream-keyer'='sj-downstream-keyer'
}
function Assert-SJPath($path){
 $cursor=[IO.Path]::GetFullPath($path)
 while($cursor){
  if((Test-Path -LiteralPath $cursor) -and ((Get-Item -Force -LiteralPath $cursor).Attributes -band [IO.FileAttributes]::ReparsePoint)){throw $cursor}
  $cursor=Split-Path -Parent $cursor
 }
 if((Test-Path -LiteralPath $path) -and (Get-ChildItem -LiteralPath $path -Force -Recurse -Attributes ReparsePoint | Select-Object -First 1)){throw $path}
}
$jobs=foreach($a in $map.Keys){
 $v=$map[$a]; $source="$PSScriptRoot/plugins/$v"
 if(!(Test-Path -LiteralPath "$source/$v.dll")){continue}
 $old=Join-Path $plugins $a
 $dest=Join-Path $plugins $v
 foreach($path in $old,$dest,$source,"$config/$a","$config/$v"){Assert-SJPath $path}
 if(Test-Path -LiteralPath "$bin/obs-plugins/64bit/$a.dll"){throw "Legacy DLL in obs-plugins: $a"}
 if((Test-Path $old) -and !(Test-Path "$old/$a.dll")){throw "Unknown contents: $old"}
 if((Test-Path $dest) -and !(Test-Path "$dest/$v.dll")){throw "Unknown contents: $dest"}
 if((Test-Path "$config/$a") -and (Test-Path "$config/$v") -and (Test-Path $old)){throw "Review both settings folders for $v"}
 Write-Host "$a -> $v"
 [pscustomobject]@{a=$a;v=$v;source=$source;old=$old;dest=$dest}
}
if(!$jobs){throw 'Extract the complete plugin ZIP first'}
if(!$Apply){Write-Host 'Preview only. Use -Apply after closing OBS.';return}
if(Get-Process obs64 -ErrorAction SilentlyContinue){throw 'Close OBS first'}
Assert-SJPath $backup
New-Item -Type Directory -Path $backup | Out-Null
[IO.Directory]::CreateDirectory($plugins)|Out-Null
$undo=[Collections.Stack]::new()
try{
 foreach($job in $jobs){
  $a=$job.a;$v=$job.v
  if((Test-Path "$config/$a") -and !(Test-Path "$config/$v")){
   Copy-Item -LiteralPath "$config/$a" -Destination "$config/$v" -Recurse -Force
  }
  foreach($path in $job.old,$job.dest){
   if(Test-Path -LiteralPath $path){
    if((Resolve-Path -LiteralPath $path).Path -ne $path -or (Split-Path $path -Parent) -ne $plugins){throw $path}
    $out=Join-Path $backup (Split-Path $path -Leaf)
    [IO.Directory]::Move($path,$out)
    $undo.Push(@($out,$path))
   }
  }
  $undo.Push(@($job.dest,"$backup/failed-$v"))
  Copy-Item -LiteralPath $job.source -Destination $job.dest -Recurse -Force
  if((Get-FileHash "$($job.source)/$v.dll").Hash -ne (Get-FileHash "$($job.dest)/$v.dll").Hash){throw $v}
 }
 Write-Host "Backup: $backup"
}catch{
 while($undo.Count){$pair=$undo.Pop();if(Test-Path -LiteralPath $pair[0]){[IO.Directory]::Move($pair[0],$pair[1])}}
 throw
}
