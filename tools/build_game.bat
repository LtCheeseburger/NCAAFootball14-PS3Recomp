@echo off
rem Build ncaa14.exe from game/ + the lifted PPU tree (NCAA_GEN) with VS 2022 clang-cl (never from Git Bash).
if not defined VSI set "VSI=C:\Program Files\Microsoft Visual Studio\2022\Community"
call "%VSI%\VC\Auxiliary\Build\vcvars64.bat" >nul
set "PATH=%VSI%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSI%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
set "ROOT=%~dp0.."
if not defined NCAA_GEN set "NCAA_GEN=%ROOT%\build\gen\ppu_v102"
if not defined NCAA_BUILD set "NCAA_BUILD=%ROOT%\build\game"
rem A job takes about 1 GB and up to 4 for a short time. 5 jobs: 24 minutes on a Ryzen 9 9900X.
if not defined NCAA_JOBS set "NCAA_JOBS=6"
python -I "%ROOT%\tools\apply_patches.py" || exit /b 3
python -I "%ROOT%\tools\ppu_hotfix.py" "%NCAA_GEN%" || exit /b 4
python -I "%ROOT%\tools\spu_hotfix.py" "%ROOT%\build\gen\spu_all" || exit /b 5
cmake -S "%ROOT%\game" -B "%NCAA_BUILD%" -G Ninja "-DRECOMP_DIR=%NCAA_GEN%" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl "-DSPU_DIR=%ROOT%\build\gen\spu_all" || exit /b 1
cmake --build "%NCAA_BUILD%" -j %NCAA_JOBS% %* || exit /b 2
