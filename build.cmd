@echo off
setlocal
set CXX=g++
set CC=gcc
if not exist obj mkdir obj
echo [1/3] resource
windres -i app.rc -o obj\app.res.o || goto :err
echo [2/3] sqlite3
%CC% -O2 -DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION -c third_party\sqlite-amalgamation-3500400\sqlite3.c -o obj\sqlite3.o || goto :err
echo [3/3] pcbase.exe
%CXX% -std=c++17 -O2 -municode -mwindows -DUNICODE -D_UNICODE -finput-charset=UTF-8 -fexec-charset=UTF-8 -fwide-exec-charset=UTF-16LE ^
  -Ithird_party\sqlite-amalgamation-3500400 ^
  -o pcbase.exe src\main.cpp src\db.cpp src\report.cpp src\sysinfo.cpp src\io.cpp ^
  obj\sqlite3.o obj\app.res.o ^
  -lcomctl32 -lcomdlg32 -lshell32 -lshlwapi -lole32 -luxtheme -lgdi32 -ladvapi32 ^
  -static -static-libgcc -static-libstdc++ || goto :err
echo OK: pcbase.exe
exit /b 0
:err
echo BUILD FAILED
exit /b 1
