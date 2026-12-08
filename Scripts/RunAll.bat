@echo off
rem Runs the whole sim check (tests, report, fight logs) and logs everything to Saved\SimRuns.
rem Pass the same options as RunAll.ps1, e.g.  RunAll.bat -Build   or   RunAll.bat -Only Tests
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0RunAll.ps1" %*
