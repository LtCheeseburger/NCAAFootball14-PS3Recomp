@echo off
rem Lift PPU + SPU code from inputs\EBOOT.ELF into build\gen. See tools\lift_all.py for options.
python -I "%~dp0lift_all.py" %*
