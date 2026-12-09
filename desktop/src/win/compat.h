// Windows (MinGW-w64) shims for the shared core, which is written for POSIX-ish
// systems (newlib on the consoles, glibc on Linux). Force-included on Windows only.
#pragma once
#ifdef _WIN32
#include <winsock2.h>
#include <io.h>
#include <direct.h>
#define mkdir(path, mode) _mkdir(path)
#include <string.h>
#ifndef strtok_r
#define strtok_r strtok_s          // same arguments in the Microsoft C runtime
#endif
#endif
