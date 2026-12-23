[CmdletBinding()]
param(
    [ValidateSet('x64')][string]$Architecture='x64',
    [string]$Version='2.0.0',
    [string]$Cache=(Join-Path $env:LOCALAPPDATA 'TailRemoteBuild'),
    [switch]$Tests,
    [switch]$UnitTests,
    [switch]$HttpTests,
    [Alias('Host')][switch]$HostOnly
)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent
New-Item -ItemType Directory -Force $Cache | Out-Null
$Cache=(Resolve-Path $Cache).Path

& "$root/tailrtc/scripts/build_mbedtls_min.ps1" -Architecture $Architecture | Out-Host

$build=if($HostOnly){"$Cache/build-host-$Architecture"}else{"$Cache/build-$Architecture"}
$platform='x64'
$buildUnitTests=if($Tests -or $UnitTests){'ON'}else{'OFF'}
$buildHttpTests=if($HttpTests){'ON'}else{'OFF'}
& cmake -S "$root/windows" -B $build -A $platform `
    "-DTAILREMOTE_BUILD_TESTS=$buildUnitTests" `
    "-DTAILREMOTE_HTTP_TESTS=$buildHttpTests" `
    "-DTAILREMOTE_VERSION=$Version" `
    "-DTAILREMOTE_BUILD_STANDALONE=$(if($HostOnly){'ON'}else{'OFF'})" | Out-Host
if($LASTEXITCODE -ne 0){throw 'CMake configure failed'}
if($HostOnly){
    $targets=if($Tests -or $UnitTests){@('tailremoted','test_standalone_policy')}else{@('tailremoted')}
    & cmake --build $build --config Release --parallel --target @targets | Out-Host
}else{
    & cmake --build $build --config Release --parallel | Out-Host
}
if($LASTEXITCODE -ne 0){throw 'Windows build failed'}
$out="$build/Release"
if($HostOnly){
    if($Tests -or $UnitTests){
        & ctest --test-dir $build -C Release -R '^test_standalone_policy$' --output-on-failure | Out-Host
        if($LASTEXITCODE -ne 0){throw 'Standalone policy tests failed'}
    }
    $dest=Join-Path $root 'build'
    New-Item -ItemType Directory -Force $dest | Out-Null
    $temp=Join-Path $dest ('.tailremoted-windows-amd64-'+[guid]::NewGuid().ToString('N')+'.exe')
    try {
        Copy-Item -LiteralPath (Join-Path $out 'tailremoted.exe') -Destination $temp
        Move-Item -LiteralPath $temp -Destination (Join-Path $dest 'tailremoted-windows-amd64.exe') -Force
    } finally { if(Test-Path -LiteralPath $temp){Remove-Item -LiteralPath $temp -Force} }
    $out=$dest
}
foreach($doc in @('LICENSE','THIRD_PARTY_LICENSES.md')){
    $docPath=Join-Path $root $doc
    if(Test-Path -LiteralPath $docPath){Copy-Item -LiteralPath $docPath -Destination $out -Force}
}
Write-Output $out
