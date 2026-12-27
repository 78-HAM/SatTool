This directory contains an exact copy of the OpenBLAS patch downloaded by the
vcpkg 2025.01.13 OpenBLAS port. The Windows dependency setup copies it into the
vcpkg download cache so builds do not depend on the availability of GitHub's
generated pull request diff endpoint.

- Upstream change: https://github.com/OpenMathLib/OpenBLAS/pull/4926
- Original download: https://patch-diff.githubusercontent.com/raw/OpenMathLib/OpenBLAS/pull/4926.diff?full_index=1
- vcpkg port: https://github.com/microsoft/vcpkg/blob/2025.01.13/ports/openblas/portfile.cmake
- SHA512: `808d375628499641f1134b4751c9861384b719dae14cf6bd4d9d4b09c9bfd9f8b13b2663e9fa9d09867b5b40817c26387ac659d2f6459d40a46455b2f540d018`
- Upstream license: [LICENSE.OpenBLAS](LICENSE.OpenBLAS)

Keep the patch byte for byte identical to the upstream download, including LF
line endings. Both the setup script and vcpkg verify the hash before using it.

The Windows Actions jobs also supply a host pkg-config executable through
`PKG_CONFIG` and preserve that variable with `VCPKG_KEEP_ENV_VARS`. This avoids
the pinned vcpkg helper downloading MSYS2 packages that have expired upstream.
Both target architectures use the x64 host tool because they run on x64 runners.

`use-installed-msys2-fortran.patch` lets the pinned vcpkg Fortran helper reuse
the MSYS2 installation supplied through `SATTOOL_MSYS2_ROOT`. The x64 Actions
job installs `mingw-w64-ucrt-x86_64-gcc-fortran` and passes this variable through the
vcpkg build environment. This avoids another set of expired MSYS2 downloads
while preserving vcpkg's GNU-to-MS import library generation and runtime DLL
packaging. ARM64 uses the existing CLAPACK dependency and does not enable this
Fortran override.

The managed tools use the UCRT64 environment: MSYS2 no longer publishes the
MINGW64 Fortran package in its current package database. The helper retains the
original MINGW32/MINGW64 fallback when no managed installation is provided.

`use-installed-msys2.patch` also uses that managed installation for Autotools
ports such as libiconv. Actions installs the required MSYS tools through pacman,
so the pinned helper does not try to fetch expired binutils and runtime archives.
The helper verifies its required tools before returning the managed root. It
rejects ad-hoc download requests; builds without the override retain the original
vcpkg acquisition behavior.
