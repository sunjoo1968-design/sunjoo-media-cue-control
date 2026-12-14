param(
 [Parameter(Mandatory=$true)][string[]]$Cases,
 [string]$Label=('run-'+(Get-Date -Format 'yyyyMMddHHmmss')),
 [string]$Obs32Zip,
 [string]$Obs33Zip
)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent
$lab=Join-Path $PSScriptRoot 'verify-0817'
New-Item -ItemType Directory -Path "$lab/logs","$lab/work" -Force | Out-Null
$failed=@()
foreach($caseName in $Cases){
 $v,$choice,$media,$mode,$action,$iteration=$caseName.Split('-')
 if($v -notin '32','33' -or $choice -notin 'base','new' -or $caseName -notmatch '^[a-z0-9-]+$' -or $Label -notmatch '^[a-z0-9-]+$'){throw 'Unexpected case'}
 $rt=Join-Path $lab "work/obs$v"
 if(!(Test-Path -LiteralPath $rt)){
  $zip=if($v -eq '32'){$Obs32Zip}else{$Obs33Zip}
  if(!$zip){throw "Supply the official portable OBS $v ZIP with -Obs${v}Zip."}
  Add-Type -AssemblyName System.IO.Compression.FileSystem
  [IO.Compression.ZipFile]::ExtractToDirectory((Resolve-Path -LiteralPath $zip).Path,$rt)
  New-Item -ItemType File -Path "$rt/portable_mode.txt" -Force | Out-Null
  if($v -eq '33'){
   New-Item -Type Directory -Path "$rt/plugins/filter-frontend-test/data","$rt/plugins/sunjoo-media-cue-filter/data" -Force | Out-Null
   Set-Content "$rt/plugins/filter-frontend-test/data/manifest.json" '{"name":"filter-frontend-test","id":"com.sunjooan.test.filter","version":"0.1.0","authors":["SunjooAn"],"os_arch":"windows-x64","urls":{}}' -Encoding ascii
  }
 }
 if(!(Test-Path -LiteralPath "$rt/portable_mode.txt") -or (Get-Item -LiteralPath $rt).Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)){throw 'An isolated portable test directory is required.'}
 $cfg="$rt/config/obs-studio"
 $build="$root/build$v"
 $front=if($v -eq '32'){"$rt/obs-plugins/64bit"}else{"$rt/plugins/filter-frontend-test"}
 $dest=if($v -eq '32'){$front}else{"$rt/plugins/sunjoo-media-cue-filter"}
 $base=if($v -eq '32'){"$root/release-0.8.16/obs32/obs-plugins/64bit"}else{"$root/release-0.8.16/obs33/plugins/sunjoo-media-cue-filter"}
 $dll=if($choice -eq 'base'){"$base/sunjoo-media-cue-filter.dll"}else{"$build/Release/sunjoo-media-cue-filter.dll"}
 Copy-Item -LiteralPath $dll -Destination "$dest/sunjoo-media-cue-filter.dll" -Force
 Copy-Item -LiteralPath "$build/Release/filter-frontend-test.dll" -Destination $front -Force
 if($v -eq '33'){
  $manifest=if($choice -eq 'base'){"$base/data/manifest.json"}else{"$build/manifest.json"}
  Copy-Item -LiteralPath $manifest -Destination "$dest/data/manifest.json" -Force
 }
 New-Item -Type Directory -Path "$cfg/basic/scenes","$cfg/basic/profiles/CueTest" -Force | Out-Null
 $globalIni="[General]`nFirstRun=true`nLanguage=en-US`nEnableAutoUpdates=false`nLastVersion=553648131`n[Basic]`nProfile=CueTest`nProfileDir=CueTest`nSceneCollection=CueTest`nSceneCollectionFile=CueTest`n[BasicWindow]`nWarnBeforeExit=false`nPreviewEnabled=true`nPreviewProgramMode=true`nSceneDuplicationMode=true`nSwapScenesMode=true`n[Video]`nRenderer=Direct3D 11`n[Locations]`nConfiguration=../../config`nSceneCollections=../../config`nProfiles=../../config`nPluginManagerSettings=../../config"
 Set-Content "$cfg/global.ini" $globalIni -Encoding ascii
 Set-Content "$cfg/user.ini" ($globalIni.Replace("SceneCollectionFile=CueTest","SceneCollectionFile=CueTest.json").Replace("FirstRun=true","FirstRun=true`nConfirmOnExit=false`nPre19Defaults=false`nPre21Defaults=false`nPre24.1Defaults=false")) -Encoding ascii
 Set-Content "$cfg/basic/profiles/CueTest/basic.ini" "[General]`nName=CueTest`n[Video]`nBaseCX=640`nBaseCY=360`nOutputCX=640`nOutputCY=360`nFPSType=0`nFPSCommon=30`nColorFormat=NV12`nColorSpace=709`nColorRange=Partial`n[Audio]`nSampleRate=48000`nChannelSetup=Stereo" -Encoding ascii
 $scene=@{name='CueTest';sources=@();current_scene='';current_program_scene='';current_transition='Fade';transition_duration=600;modules=@{};version=1}
 [IO.File]::WriteAllText("$cfg/basic/scenes/CueTest.json",($scene | ConvertTo-Json -Depth 12),[Text.UTF8Encoding]::new($false))
 $start=Get-Date
 $psi=[Diagnostics.ProcessStartInfo]::new()
 $psi.FileName="$rt\bin\64bit\obs64.exe"
 $psi.WorkingDirectory="$rt\bin\64bit"
 $psi.Arguments='--portable --multi --disable-updater --disable-shutdown-check --minimize-to-tray --profile CueTest --collection CueTest'
 $psi.WindowStyle='Hidden'
 $psi.UseShellExecute=$false
 $vars=$psi.EnvironmentVariables
 foreach($k in @($vars.Keys)){if($k -like 'FILTER_TEST_*' -or $k -like 'CUE_*'){$vars.Remove($k)}}
 if($action -eq 'render'){$vars['FILTER_TEST_WARM']='1'}
 if($iteration -eq 'uncached'){$vars['FILTER_TEST_NO_STILL_CACHE']='1'}
 if($iteration -in 'return','uncached'){$vars['FILTER_TEST_RETURN']='1';$vars['FILTER_TEST_WARM']='1'}
 if($mode -eq 'manager'){$vars['FILTER_TEST_MANAGER']='1'}
 if($media -eq 'webm'){$vars['FILTER_TEST_WEBM']='1'}
 if($media -eq 'hd'){$vars['FILTER_TEST_HD']='1'}
 if($mode -eq 'cut'){$vars['FILTER_TEST_LOOP_CUT']='1'}
 if($mode -in 'cut','fade'){$vars['FILTER_TEST_FIRST_CUE']='1'}
 if($action -eq 'early'){$vars['FILTER_TEST_FIRST_CUE_EARLY']='1'}
 if($action -in 'bench','render','idle'){$vars['FILTER_TEST_CUE_BENCH']='1'}
 if($action -eq 'idle'){$vars['FILTER_TEST_IDLE_MS']='12000'}
 if($action -eq 'render'){$vars['FILTER_TEST_RENDER_CHECK']='1'}
 if($mode -eq 'play'){$vars['FILTER_TEST_PREVIEW_PLAY']='1'}
 if($mode -eq 'range'){$vars['FILTER_TEST_RANGE']='1'}
 if($mode -eq 'audio'){$vars['FILTER_TEST_PREVIEW_AUDIO']='1'}
 if($mode -eq 'reset'){$vars['FILTER_TEST_RESET']='1'}
 if($mode -eq 'standby'){$vars['FILTER_TEST_STANDBY']='1'}
 $p=[Diagnostics.Process]::Start($psi)
 if(!$p.WaitForExit(45000)){if($p.Path -eq [IO.Path]::GetFullPath($psi.FileName)){$p.Kill()}; throw "Isolated UI test timeout $caseName"}
 $log=Get-ChildItem "$cfg/logs" -Filter '*.txt' | Sort-Object LastWriteTime -Descending | Select-Object -First 1
 if(!$log -or $log.LastWriteTime -lt $start){throw 'New test log missing'}
 $out="$lab/logs/$Label-$caseName.log"
 Copy-Item $log.FullName $out
 $body=Get-Content -LiteralPath $out -Raw
 $ver=if($choice -eq 'new'){'0.8.17'}else{'0.8.16'}
 Write-Output "$caseName exit=$($p.ExitCode)"
 Select-String -Path $out -Pattern '\[AB\]|\[CUE-CHECK\]|\[FIRST-CUE\] (shown|transition)|\[FADE-PROBE\]|\[FILTER-UI\] (FAIL|COMPLETE|Manual Play observation)|Number of memory leaks' | ForEach-Object {$_.Line}
 if($action -eq 'render' -and !$body.Contains('[CUE-CHECK] rendered=')){throw "No renderer samples $caseName"}
 if($p.ExitCode -ne 0 -or !$body.Contains("SunjooAn $ver / OBS $v") -or !$body.Contains('[FILTER-UI] COMPLETE')){throw "Wrong build or incomplete UI test $caseName"}
 if(!$body.Contains('[FILTER-UI] COMPLETE failures=0') -or !$body.Contains('Number of memory leaks: 0')){$failed+=$caseName}
}
if($failed.Count){throw "Review failed cases in $lab/logs — $($failed -join ', ')"}
