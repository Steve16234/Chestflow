param([string]$Ndk="Q:/AndroidstudioSDK/ndk/28.2.13676358",[string]$Sdk=".analysis/preloader_upstream")
$ErrorActionPreference="Stop"
Set-Location "$PSScriptRoot/.."
$build="build-artifacts/single028"
$mod="$build/stage/chestflow_single"
New-Item -ItemType Directory -Force $mod | Out-Null
$header="static const struct File {const char* name; const char* data;} payload[] = {"
foreach($file in "manifest.json","scripts/main.js","scripts/sort.js"){
  $header += '{"'+$file+'",R"CHEST('+ (Get-Content "single/pack/$file" -Raw -Encoding utf8) + ')CHEST"},'
}
($header+"};") | Set-Content "$build/payload.h" -Encoding utf8NoBOM
$bin="$Ndk/toolchains/llvm/prebuilt/windows-x86_64/bin"
& "$bin/clang++.exe" --target=aarch64-linux-android26 -std=c++20 -Os -shared -fPIC -fvisibility=hidden -static-libstdc++ -I"$Sdk/include" -I.deps/fmt/include -I"$build" single/install.cpp -llog -ldl "-Wl,-z,defs,-z,max-page-size=16384,--exclude-libs,ALL" -o "$mod/libchestflow_single.so"
if($LASTEXITCODE){throw "Compilation failed"}
& "$bin/llvm-strip.exe" --strip-unneeded "$mod/libchestflow_single.so"
if($LASTEXITCODE){throw "Strip failed"}
'{"type":"preload-native","name":"Chestflow Single","author":"clange_me","version":"0.2.8","entry":"libchestflow_single.so","icon":"","minecraft_versions":["1.26.*"]}' | Set-Content "$mod/manifest.json" -Encoding utf8NoBOM
Add-Type -AssemblyName System.IO.Compression.FileSystem
foreach($pair in @(@("$build/stage","levipack"),@("single/pack","mcpack"))){
  $dest=Join-Path $PWD ("Chestflow-Single-0.2.8."+$pair[1])
  $temp=$dest+".tmp"
  [IO.Compression.ZipFile]::CreateFromDirectory((Resolve-Path $pair[0]).Path,$temp)
  Move-Item -LiteralPath $temp -Destination $dest -Force
}
