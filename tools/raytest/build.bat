@echo off
rem build.bat <output folder>: the ray tracing test program, its shader, and decomp.dll for export.py (docs\ray-tracing-test.md).
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cl /nologo /std:c++17 /O2 /EHsc /W3 "%~dp0raytest.cpp" /Fo"%~1\\" /Fe"%~1\raytest.exe" || exit /b 1
dxc -nologo -T cs_6_5 -E main "%~dp0raytest.hlsl" -Fo "%~1\raytest.cso" || exit /b 1
cl /nologo /O2 /W0 /LD "%~dp0..\..\external\ps3recomp\libs\video\rsx_vp_decompiler.c" "%~dp0..\..\external\ps3recomp\libs\video\rsx_fp_decompiler.c" /I "%~dp0..\..\external\ps3recomp\include" /Fo"%~1\\" /Fe"%~1\decomp.dll" /link /EXPORT:rsx_vp_decompile /EXPORT:rsx_vp_set_branch_base /EXPORT:rsx_fp_decompile || exit /b 1
