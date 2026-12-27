param([string]$platform="x64-windows") #or x86-windows, arm64-windows
$ErrorActionPreference = "Stop"
$PSDefaultParameterValues['*:ErrorAction']='Stop'

if(!!(Get-Command 'tf' -ErrorAction SilentlyContinue) -eq $false -and $Env:GITHUB_WORKSPACE -eq $null)
{
    Write-Error "You must run this script within Developer Powershell for Visual Studio"
    exit 1
}
if(Test-Path "$(Split-Path -Parent $MyInvocation.MyCommand.Path)\..\vcpkg" -ErrorAction SilentlyContinue)
{
    Write-Output "$(Split-Path -Parent $MyInvocation.MyCommand.Path)\..\vcpkg already found! Not setting up."
    exit 1
}

if($platform -eq "x64-windows")
{
    $generator = "x64"
    $arch = "AMD64"
    $sdrplay_arch = "x64"
}
elseif($platform -eq "x86-windows")
{
    $generator = "Win32"
    $arch = "X86"
    $sdrplay_arch = "x86"
}
elseif($platform -eq "arm64-windows")
{
    $generator = "ARM64"
    $arch = "ARM64"
    $sdrplay_arch = "arm64"
}
else
{
    Write-Error "Unsupported platform: $platform"
    exit 1
}

function Receive-ValidatedZip([string]$uri, [string]$path)
{
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $last_error = 'No download attempt completed'
    for($attempt = 1; $attempt -le 5; $attempt++)
    {
        $archive = $null
        try
        {
            if(Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Force }
            Invoke-WebRequest -Uri $uri -OutFile $path -TimeoutSec 120
            $archive_path = (Resolve-Path -LiteralPath $path).Path
            $archive = [System.IO.Compression.ZipFile]::OpenRead($archive_path)
            if($archive.Entries.Count -eq 0) { throw 'The downloaded ZIP contains no entries' }
            Write-Output "Downloaded and validated $path"
            return
        }
        catch
        {
            $last_error = $_.Exception.Message
        }
        finally
        {
            if($null -ne $archive) { $archive.Dispose() }
        }

        if(Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Force }
        if($attempt -lt 5) { Start-Sleep -Seconds ([Math]::Min(5 * $attempt, 20)) }
    }

    throw "Failed to download a complete ZIP from $uri after 5 attempts: $last_error"
}

if($env:PROCESSOR_ARCHITECTURE -ne $arch)
{
    if($env:PROCESSOR_ARCHITECTURE -eq "AMD64")
    {
        $host_triplet = "x64-windows"
    }
    elseif($env:PROCESSOR_ARCHITECTURE -eq "X86")
    {
        $host_triplet = "x86-windows"
    }
    elseif($env:PROCESSOR_ARCHITECTURE -eq "ARM64")
    {
        $host_triplet = "arm64-windows"
    }
    else
    {
        Write-Error "Unsupported host platform: $($env:PROCESSOR_ARCHITECTURE)"
        exit 1
    }
}

#Setup vcpkg
Write-Output "Configuring vcpkg..."
cd "$(Split-Path -Parent $MyInvocation.MyCommand.Path)\.."
git clone https://github.com/microsoft/vcpkg -b 2025.01.13
if($LASTEXITCODE -ne 0) { throw "Cloning vcpkg failed with exit code $LASTEXITCODE" }
cd vcpkg
.\bootstrap-vcpkg.bat
if($LASTEXITCODE -ne 0) { throw "Bootstrapping vcpkg failed with exit code $LASTEXITCODE" }

# Keep the exact, hash-verified OpenBLAS patch in the download cache. The vcpkg
# 2025.01.13 port otherwise fetches a generated PR diff that can return HTTP 503.
$openblas_patch = Join-Path $PSScriptRoot 'vcpkg-downloads\openblas-fix-arm64-windows-uwp.patch'
$openblas_patch_sha512 = '808d375628499641f1134b4751c9861384b719dae14cf6bd4d9d4b09c9bfd9f8b13b2663e9fa9d09867b5b40817c26387ac659d2f6459d40a46455b2f540d018'
if((Get-FileHash -LiteralPath $openblas_patch -Algorithm SHA512).Hash -ne $openblas_patch_sha512)
{
    throw 'The bundled OpenBLAS patch does not match the vcpkg 2025.01.13 SHA512'
}
$null = New-Item -ItemType Directory -Path downloads -Force
Copy-Item -LiteralPath $openblas_patch -Destination downloads\openblas-fix-arm64-windows-uwp.patch

# Reuse the Actions-managed MinGW compiler without changing vcpkg's GNU-to-MS
# import library generation or its Fortran runtime DLL packaging.
if($env:SATTOOL_MSYS2_ROOT)
{
    $msys_patch = Join-Path $PSScriptRoot 'vcpkg-downloads\use-installed-msys2.patch'
    git apply --ignore-space-change -- $msys_patch
    if($LASTEXITCODE -ne 0) { throw "Patching the vcpkg MSYS2 helper failed with exit code $LASTEXITCODE" }
    $fortran_patch = Join-Path $PSScriptRoot 'vcpkg-downloads\use-installed-msys2-fortran.patch'
    # vcpkg marks its CRLF CMake files as -text; tolerate those line endings
    # while keeping the bundled diff in LF form.
    git apply --ignore-space-change -- $fortran_patch
    if($LASTEXITCODE -ne 0) { throw "Patching the vcpkg Fortran toolchain failed with exit code $LASTEXITCODE" }
}

# Core packages. libxml2 is for libiio
.\vcpkg install --triplet $platform pthreads libjpeg-turbo tiff libpng glfw3 libusb fftw3 libxml2 portaudio nng zstd armadillo opencl curl[schannel] hdf5
if($LASTEXITCODE -ne 0)
{
    $configure_logs = @(
        Get-ChildItem -Path buildtrees\libiconv -File -Filter "config-$platform-*-config.log" -ErrorAction SilentlyContinue
        Get-ChildItem -Path buildtrees\libiconv -File -Filter "config-$platform-*-err.log" -ErrorAction SilentlyContinue
        Get-ChildItem -Path buildtrees\libiconv -File -Filter "config-$platform-*-out.log" -ErrorAction SilentlyContinue
    )
    foreach($log in $configure_logs)
    {
        Write-Output "--- $($log.Name) ---"
        if($log.Name -like "*-config.log")
        {
            Get-Content -LiteralPath $log.FullName |
                Select-String -Pattern "conftest|cl\.exe|cannot create|fatal error|error LNK|link\.exe|compile" -Context 2, 4 |
                Select-Object -Last 60
        }
        else
        {
            Get-Content -LiteralPath $log.FullName -Tail 100
        }
    }
    throw "Installing vcpkg core dependencies for $platform failed with exit code $LASTEXITCODE"
}

# Entirely for UHD...
.\vcpkg install --triplet $platform boost-chrono boost-date-time boost-filesystem boost-program-options boost-system boost-serialization boost-thread `
                                    boost-test boost-format boost-asio boost-math boost-graph boost-units boost-lockfree boost-circular-buffer        `
                                    boost-assign boost-dll
if($LASTEXITCODE -ne 0) { throw "Installing vcpkg Boost dependencies for $platform failed with exit code $LASTEXITCODE" }

#Start Building Dependencies
$null = mkdir build
cd build
$build_args="-DCMAKE_TOOLCHAIN_FILE=$($(Get-Item ..\scripts\buildsystems\vcpkg.cmake).FullName)", "-DVCPKG_TARGET_TRIPLET=$platform", "-DCMAKE_INSTALL_PREFIX=$($(Get-Item ..\installed\$platform).FullName)", "-DCMAKE_BUILD_TYPE=Release", "-A", $generator
$standard_include=$(Get-Item ..\installed\$platform\include).FullName
$standard_lib=$(Get-Item ..\installed\$platform\lib).FullName
$pthread_lib=$(Get-Item ..\installed\$platform\lib\pthreadVC3.lib).FullName
$libusb_include=$(Get-Item ..\installed\$platform\include\libusb-1.0).FullName
$libusb_lib=$(Get-Item ..\installed\$platform\lib\libusb-1.0.lib).FullName
if($env:PROCESSOR_ARCHITECTURE -ne $arch)
{
    $build_args += "-DCMAKE_SYSTEM_NAME=Windows", "-DCMAKE_SYSTEM_PROCESSOR=$arch", "-DCMAKE_CROSSCOMPILING=ON", "-DVCPKG_USE_HOST_TOOLS=ON", "-DVCPKG_HOST_TRIPLET=$host_triplet"
}

#TEMPORARY: Use an unmerged PR of LibUSB to allow setting RAW_IO on USB transferrs. This is needed to
#           prevent sample drops on some Windows machines with USB SDRs
#           Update Jan. 30, 2025: There's nothing more permanent than a temporary measure :-)
Write-Output "Building libusb..."
git clone https://github.com/HannesFranke-smartoptics/libusb -b raw_io_v2
cd libusb\msvc
(Get-Content -raw Base.props) -replace "<TreatWarningAsError>true</TreatWarningAsError>", "<TreatWarningAsError>false</TreatWarningAsError>" | Set-Content -Encoding ASCII Base.props
msbuild -m -v:m -p:Platform=$generator,Configuration=Release .\libusb.sln
msbuild -m -v:m -p:Platform=$generator,Configuration=Debug .\libusb.sln
$toolset_used=$(get-childitem ..\build\)[0].Name
cp -Force ..\build\$toolset_used\$generator\Release\dll\libusb-1.0.dll ..\..\..\installed\$platform\bin
cp -Force ..\build\$toolset_used\$generator\Release\dll\libusb-1.0.pdb ..\..\..\installed\$platform\bin
cp -Force ..\build\$toolset_used\$generator\Release\dll\libusb-1.0.lib ..\..\..\installed\$platform\lib
cp -Force ..\build\$toolset_used\$generator\Debug\dll\libusb-1.0.dll ..\..\..\installed\$platform\Debug\bin
cp -Force ..\build\$toolset_used\$generator\Debug\dll\libusb-1.0.pdb ..\..\..\installed\$platform\Debug\bin
cp -Force ..\build\$toolset_used\$generator\Debug\dll\libusb-1.0.lib ..\..\..\installed\$platform\Debug\lib
cp -force ..\libusb\libusb.h ..\..\..\installed\$platform\include
cd ..\..
rm -recurse -force libusb

Write-Output "Building cpu_features..."
git clone https://github.com/google/cpu_features -b v0.10.1
cd cpu_features
$null = mkdir build
cd build
cmake $build_args -DBUILD_TESTING=OFF -DBUILD_EXECUTABLE=OFF ..
cmake --build . --config Release
cmake --install .
cd ..\..
rm -recurse -force cpu_features

Write-Output "Building Volk..."
#git clone https://github.com/gnuradio/volk --depth 1 -b v3.1.2
git clone https://github.com/JVital2013/volk --depth 1 -b win-arm64 #Patches to fix NEON support on Windows
cd volk
$null = mkdir build
cd build
cmake $build_args -DENABLE_TESTING=OFF -DENABLE_MODTOOL=OFF ..
cmake --build . --config Release
cmake --install .
cd ..\..
rm -recurse -force volk

Write-Output "Building Airspy..."
#git clone https://github.com/airspy/airspyone_host --depth 1 #-b v1.0.10
git clone https://github.com/JVital2013/airspyone_host -b rawio #Enables RAW_IO to avoid sample drops
cd airspyone_host\libairspy
$null = mkdir build
cd build
cmake $build_args -DLIBUSB_INCLUDE_DIR="$($libusb_include)" -DLIBUSB_LIBRARIES="$($libusb_lib)" -DTHREADS_PTHREADS_WIN32_LIBRARY="$($pthread_lib)" ..
cmake --build . --config Release
cmake --install .
cd ..\..\..
rm -recurse -force airspyone_host

Write-Output "Building Airspy HF..."
#git clone https://github.com/airspy/airspyhf --depth 1 #-b 1.6.8
git clone https://github.com/JVital2013/airspyhf -b rawio #Enables RAW_IO to avoid sample drops
cd airspyhf\libairspyhf
$null = mkdir build
cd build
cmake $build_args -DLIBUSB_INCLUDE_DIR="$($libusb_include)" -DLIBUSB_LIBRARIES="$($libusb_lib)" -DTHREADS_PTHREADS_WIN32_LIBRARY="$($pthread_lib)" ..
cmake --build . --config Release
cmake --install .
cd ..\..\..
rm -recurse -force airspyhf

Write-Output "Building RTL-SDR..."
#git clone https://github.com/osmocom/rtl-sdr --depth 1 -b v2.0.2
git clone https://github.com/JVital2013/librtlsdr -b rawio #Enables RAW_IO to avoid sample drops
cd librtlsdr
$null = mkdir build
cd build
cmake $build_args -DLIBUSB_INCLUDE_DIRS="$($libusb_include)" -DLIBUSB_LIBRARIES="$($libusb_lib)" -DTHREADS_PTHREADS_INCLUDE_DIR="$($standard_include)" -DTHREADS_PTHREADS_LIBRARY="$($pthread_lib)" ..
cmake --build . --config Release
cmake --install .
cd ..\..
rm -recurse -force librtlsdr

Write-Output "Building HackRF..."
#git clone https://github.com/greatscottgadgets/hackrf --depth 1 -b v2024.02.1
git clone https://github.com/JVital2013/hackrf -b rawio #Enables RAW_IO to avoid sample drops
cd hackrf\host\libhackrf
$null = mkdir build
cd build
cmake $build_args -DLIBUSB_INCLUDE_DIR="$($libusb_include)" -DLIBUSB_LIBRARIES="$($libusb_lib)" -DTHREADS_PTHREADS_WIN32_LIBRARY="$($pthread_lib)" ..
cmake --build . --config Release
cmake --install .
cd ..\..\..\..
rm -recurse -force hackrf

Write-Output "Building HydraSDR..."
git clone https://github.com/hydrasdr/rfone_host -b v1.0.1 #TODO: Patch for Raw IO support to avoid sample drops?
cd rfone_host\libhydrasdr
$null = mkdir build
cd build
cmake $build_args -DLIBUSB_INCLUDE_DIR="$($libusb_include)" -DLIBUSB_LIBRARIES="$($libusb_lib)" -DTHREADS_PTHREADS_WIN32_LIBRARY="$($pthread_lib)" ..
cmake --build . --config Release
cmake --install .
cd ..\..\..
rm -recurse -force rfone_host

Write-Output "Building FobosSDR..."
git clone https://github.com/rigexpert/libfobos -b v.2.2.2 #TODO: Patch for Raw IO support to avoid sample drops?
cd libfobos

# FobosSDR wants us to load libusb into its directory, and install udev rules to the root of the drive.
# We want it to share libusb, with no udev. Patches herein to make it play ball
(Get-Content -raw CMakeLists.txt) -replace "(?ms)find_package\(PkgConfig\).*message\(FATAL_ERROR `"LibUSB 1.0 required`"\)`r`nendif\(\)", "" | Set-Content -Encoding ASCII CMakeLists.txt
(Get-Content -raw CMakeLists.txt) -replace "(?ms)ADD_CUSTOM_COMMAND.*Release\r\n\)", "" | Set-Content -Encoding ASCII CMakeLists.txt
(Get-Content -raw CMakeLists.txt) -replace "(?ms)install\(.*`"udev`"`r`n    \)", "" | Set-Content -Encoding ASCII CMakeLists.txt

$null = mkdir build
cd build
cmake $build_args -DLIBUSB_INCLUDE_DIRS="$($standard_include)" -DLIBUSB_LIBRARIES="$($(Get-Item $libusb_lib).Directory.FullName)" -DCMAKE_INSTALL_LIBDIR="$($standard_lib)" ..
cmake --build . --config Release
cmake --install .
cd ..\..
rm -recurse -force libfobos

Write-Output "Building libiio..."
git clone https://github.com/analogdevicesinc/libiio --depth 1 -b v0.26
cd libiio
(Get-Content -raw CMakeLists.txt) -replace "check_symbol_exists\(libusb_get_version libusb.h HAS_LIBUSB_GETVERSION\)", "" | Set-Content -Encoding ASCII CMakeLists.txt #Needed for cross-compilation only
$null = mkdir build
cd build
cmake $build_args -DWITH_IIOD=OFF -DWITH_TESTS=OFF -DWITH_ZSTD=ON -DLIBUSB_INCLUDE_DIR="$($libusb_include)" -DLIBUSB_LIBRARIES="$($libusb_lib)" ..
cmake --build . --config Release
cmake --install .
cd ..\..
rm -recurse -force libiio

Write-Output "Building libad9361-iio..."
git clone https://github.com/analogdevicesinc/libad9361-iio --depth 1 -b v0.3
cd libad9361-iio
$null = mkdir build
cd build
cmake $build_args -DLIBIIO_LIBRARIES="$($(Get-Item ..\..\..\installed\$platform\lib\libiio.lib).FullName)" -DENABLE_PACKAGING=OFF ..
cmake --build . --config Release
cmake --install .
cd ..\..
rm -recurse -force libad9361-iio

# Not compatible with ARM at this time
if($platform -eq "x64-windows" -or $platform -eq "x86-windows")
{
    Write-Output "Building LimeSuite..."
    Receive-ValidatedZip -uri "https://www.satdump.org/FX3-SDK.zip" -path FX3-SDK.zip
    Expand-Archive FX3-SDK.zip .
    $fx3_arg = "-DFX3_SDK_PATH=$($(Get-Item .\FX3-SDK).FullName)"
    git clone https://github.com/myriadrf/LimeSuite # v23.11.0 (latest as of this writing) is not compatible with the latest MSVC
    cd LimeSuite
    $null = mkdir build-dir
    cd build-dir
    cmake $build_args -DENABLE_GUI=OFF $fx3_arg ..
    cmake --build . --config Release
    cmake --install .
    cd ..\..
    rm -recurse -force LimeSuite
}

Write-Output "Building bladeRF..."
git clone https://github.com/Nuand/bladeRF --depth 1 -b 2024.05
cd bladeRF\host
Clear-Content cmake/modules/FindLibPThreadsWin32.cmake
Clear-Content cmake/modules/FindLibUSB.cmake
(Get-Content -raw CMakeLists.txt) -replace "(?ms)find_package\(LibPThreadsWin32\).*endif\(LIBUSB_FOUND\)", "" | Set-Content -Encoding ASCII CMakeLists.txt
$null = mkdir build
cd build
cmake $build_args $fx3_arg -DTREAT_WARNINGS_AS_ERRORS=OFF -DLIBPTHREADSWIN32_INCLUDE_DIRS="$($standard_include)" -DLIBUSB_INCLUDE_DIRS="$($libusb_include)" -DLIBUSB_LIBRARIES="$($libusb_lib)" -DLIBPTHREADSWIN32_LIBRARIES="$($pthread_lib)" -DTEST_LIBBLADERF=OFF -DLIBUSB_FOUND=ON -DLIBPTHREADSWIN32_FOUND=ON -DLIBUSB_VERSION="$($(ls ..\..\..\..\installed\vcpkg\info\libusb*).BaseName.split('_')[1])" ..
cmake --build . --config Release
cmake --install .
cd ..\..\..
rm -recurse -force bladeRF

# Not compatible with ARM at this time
if($platform -eq "x64-windows" -or $platform -eq "x86-windows")
{
    rm -recurse -force FX3-SDK, FX3-SDK.zip
}

Write-Output "Building UHD..."
git clone https://github.com/EttusResearch/uhd # v4.8 (latest as of this writing) is not compatible with the latest MSVC
cd uhd\host
$null = mkdir build
cd build
cmake $build_args -DENABLE_MAN_PAGES=OFF -DENABLE_MANUAL=OFF -DENABLE_PYTHON_API=OFF -DENABLE_EXAMPLES=OFF -DENABLE_UTILS=OFF -DENABLE_TESTS=OFF ..
cmake --build . --config Release
cmake --install .
cd ..\..\..
rm -recurse -force uhd

cd ..
rm -recurse -force build

#Install SDRPlay API
Receive-ValidatedZip -uri "https://www.satdump.org/SDRPlay.zip" -path sdrplay.zip
mkdir sdrplay | Out-Null
Expand-Archive sdrplay.zip .
cp sdrplay\API\inc\*.h installed\$platform\include
cp sdrplay\API\$sdrplay_arch\sdrplay_api.dll installed\$platform\bin
cp sdrplay\API\$sdrplay_arch\sdrplay_api.lib installed\$platform\lib
Remove-Item sdrplay -Force -Recurse -ErrorAction SilentlyContinue
Remove-Item sdrplay.zip

#Clean Up (Some packages are silly)
mv installed\$platform\lib\*.dll installed\$platform\bin\
mv installed\$platform\bin\*.lib installed\$platform\lib\
cd ..
