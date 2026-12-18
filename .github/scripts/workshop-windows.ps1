$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
if ($env:TAG -cnotmatch '^v(\d+\.\d+\.\d+)-workshop\.[1-9]\d*$') { throw 'Invalid version' }
$version = $Matches[1]
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
& "$vs\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null
cl.exe /std:c++20 /nologo /EHsc /W4 /WX /utf-8 /Isrc/MaaCore tools\WorkshopRestockTests\plan.cpp /Feworkshop-test.exe
.\workshop-test.exe

Set-Content -Path global.json -Value '{"sdk":{"version":"10.0.302","rollForward":"disable"}}'
dotnet restore src/MaaWpfGui/MaaWpfGui.csproj -p:Platform=x64 -r win-x64
dotnet publish src/MaaWpfGui/MaaWpfGui.csproj -c Release -p:Platform=x64 -r win-x64 --self-contained true -o install `
    "-p:Version=$version" "-p:FileVersion=$version" "-p:AssemblyVersion=$version" `
    "-p:InformationalVersion=$env:TAG" -p:IncludeSourceRevisionInInformationalVersion=false

# Preserve the tutorial video tracks without distributing audio.
python -m pip install --disable-pip-version-check imageio-ffmpeg==0.6.0
$ffmpeg = python -c "import imageio_ffmpeg;print(imageio_ffmpeg.get_ffmpeg_exe())"
foreach ($clip in Get-ChildItem install/Res/Video -Filter *.mp4) {
    & $ffmpeg -v error -y -i $clip.FullName -map 0:v:0 -c:v copy -an silent.mp4
    Move-Item -LiteralPath silent.mp4 -Destination $clip.FullName -Force
}

gh release download v5.13.0 --repo MaaXYZ/MaaFramework --pattern '*win-x86_64*.zip' --output framework.zip
Expand-Archive -LiteralPath framework.zip -DestinationPath framework
Copy-Item framework/bin/*Win32ControlUnit*,framework/bin/*AdbControlUnit* -Destination install

# The generated solution also contains the external WPF project. Build only the native targets here.
python tools/maadeps-download.py x64-windows
cmake -B build --preset windows-publish-x64 "-DMAA_HASH_VERSION=$env:TAG"
cmake --build build --target MaaCore MaaAppHostStub MAA.Updater --config RelWithDebInfo --parallel $env:NUMBER_OF_PROCESSORS
cmake --install build --config RelWithDebInfo

Get-ChildItem install -File | Where-Object Extension -In '.pdb', '.h', '.bak' | Remove-Item
if (Test-Path -LiteralPath install/msvc-debug) { Remove-Item -LiteralPath install/msvc-debug -Recurse }
Copy-Item build/bin/RelWithDebInfo/MaaAppHostStub.exe install/MAA.exe -Force
Copy-Item 'tools/DependencySetup_依赖库安装.bat',LICENSE -Destination install
Set-Content -Path install/SOURCE.txt -Value "https://github.com/$env:GITHUB_REPOSITORY/tree/$env:TAG"
foreach ($file in 'MAA.exe','MAA.dll','MaaCore.dll','MAA.Updater.exe','resource/version.json','*AdbControlUnit*.dll','*Win32ControlUnit*.dll') {
    if (!(Test-Path "install/$file" -PathType Leaf)) { throw "Missing $file" }
}
if ((Get-Item install/MAA.dll).VersionInfo.ProductVersion -cne $env:TAG) { throw 'WPF version mismatch' }
if ((Test-Path install/config) -or (Test-Path install/debug)) { throw 'Unexpected local data' }
& ./tools/GenerateFileList.ps1 -InstallDir install
[IO.Compression.ZipFile]::CreateFromDirectory((Resolve-Path install).Path, "$PWD/MAA-$env:TAG-win-x64.zip")
