// Windows types and the small part of the Win32 API that the engine and the game call,
// for the macOS build. The base types come from the DXVK native headers (tools/macos_dxvk.sh). The functions are
// implemented in compat/macos/win32_shim.cpp on POSIX and SDL3.
//
// The macOS build compiles with -fshort-wchar, so wchar_t and L"" literals are 16 bits wide
// as on Windows. The C library of macOS expects 32-bit wchar_t, so every wide string function
// that the tree uses is replaced here by an ma_ function.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <wchar.h>
#include <math.h>
#include <time.h>

// The next windows.h on the include path is the one of DXVK native. It declares the base types.
#include_next <windows.h>

// ---- compiler keywords of MSVC ----
#define __cdecl
#define _cdecl
#define __fastcall
#define _fastcall
#define __forceinline inline
#define __int8 char
#define __int16 short
#define __int32 int
#define __int64 long long
#define _inline inline
#define __inline inline
#define CALLBACK
#define APIENTRY
#define WINAPIV
#define PASCAL
#define FAR
#define NEAR
#define IN
#define OUT
#define OPTIONAL
#define UNALIGNED
#define _declspec(x)
#ifndef __declspec
#define __declspec(x)
#endif

// ---- more base types ----
typedef unsigned char *LPBYTE, *PBYTE;
typedef WORD *LPWORD, *PWORD;
typedef DWORD *PDWORD;
typedef int *LPINT, *PINT;
typedef BOOL *LPBOOL, *PBOOL;
typedef LONG *PLONG;
typedef ULONG *PULONG;
typedef UINT *PUINT;
typedef FLOAT *PFLOAT;
typedef char TCHAR, *LPTSTR, *PSTR, *PCHAR, *PTSTR;
typedef const char *LPCTSTR, *PCTSTR;
typedef const WCHAR *PCWSTR;
typedef unsigned short ATOM;
typedef uint64_t DWORDLONG;
typedef uint64_t DWORD64;
typedef uint32_t DWORD32;
typedef int32_t INT32;
typedef int16_t INT16;
typedef uint64_t ULONG64;
typedef int64_t LONG64;
typedef ULONG_PTR DWORD_PTR;
typedef ULONG_PTR *PDWORD_PTR;
typedef UINT_PTR WPARAM;
typedef LONG_PTR LPARAM;
typedef LONG_PTR LRESULT;
typedef LONG NTSTATUS;
typedef HANDLE HICON, HCURSOR, HBRUSH, HMENU, HFONT, HBITMAP, HGDIOBJ, HPALETTE, HRGN, HGLOBAL, HLOCAL, HRSRC, HACCEL, HKL, HDROP, HPEN;
typedef WORD LANGID;
typedef DWORD LCID;
typedef double DOUBLE;
typedef LONGLONG *PLONGLONG;
typedef ULONGLONG *PULONGLONG;
typedef LARGE_INTEGER *PLARGE_INTEGER;

typedef union {
	struct { DWORD LowPart; DWORD HighPart; };
	struct { DWORD LowPart; DWORD HighPart; } u;
	ULONGLONG QuadPart;
} ULARGE_INTEGER, *PULARGE_INTEGER;

typedef struct _FILETIME { DWORD dwLowDateTime; DWORD dwHighDateTime; } FILETIME, *PFILETIME, *LPFILETIME;
typedef struct _SYSTEMTIME {
	WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds;
} SYSTEMTIME, *PSYSTEMTIME, *LPSYSTEMTIME;
typedef struct _OVERLAPPED {
	ULONG_PTR Internal, InternalHigh;
	union { struct { DWORD Offset; DWORD OffsetHigh; }; PVOID Pointer; };
	HANDLE hEvent;
} OVERLAPPED, *LPOVERLAPPED;
typedef SECURITY_ATTRIBUTES *LPSECURITY_ATTRIBUTES, *PSECURITY_ATTRIBUTES;
typedef struct tagMSG { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG, *LPMSG, *PMSG;
typedef const RECT *LPCRECT;
typedef struct _POINTL { LONG x; LONG y; } POINTL;

#ifndef _MEMORYSTATUS_FULL
#define _MEMORYSTATUS_FULL
// The DXVK header declares MEMORYSTATUS with two fields. The engine reads dwAvailPhys as well,
// so GlobalMemoryStatus here fills this larger structure.
typedef struct MA_MEMORYSTATUS {
	DWORD dwLength, dwMemoryLoad;
	SIZE_T dwTotalPhys, dwAvailPhys, dwTotalPageFile, dwAvailPageFile, dwTotalVirtual, dwAvailVirtual;
} MA_MEMORYSTATUS;
#define MEMORYSTATUS MA_MEMORYSTATUS
typedef MA_MEMORYSTATUS *LPMEMORYSTATUS;
#endif

#define LOWORD(l) ((WORD)(((DWORD_PTR)(l)) & 0xffff))
#define HIWORD(l) ((WORD)((((DWORD_PTR)(l)) >> 16) & 0xffff))
#define LOBYTE(w) ((BYTE)(((DWORD_PTR)(w)) & 0xff))
#define HIBYTE(w) ((BYTE)((((DWORD_PTR)(w)) >> 8) & 0xff))
#define MAKEWORD(a, b) ((WORD)(((BYTE)(a)) | ((WORD)((BYTE)(b))) << 8))
#define MAKELONG(a, b) ((LONG)(((WORD)(a)) | ((DWORD)((WORD)(b))) << 16))
#define MAKEFOURCC(ch0, ch1, ch2, ch3) ((DWORD)(BYTE)(ch0) | ((DWORD)(BYTE)(ch1) << 8) | ((DWORD)(BYTE)(ch2) << 16) | ((DWORD)(BYTE)(ch3) << 24))
#ifndef max
#define max(a, b) (((a) > (b)) ? (a) : (b))
#endif
#ifndef min
#define min(a, b) (((a) < (b)) ? (a) : (b))
#endif
#define _MAX_PATH 260
#define _MAX_DRIVE 3
#define _MAX_DIR 256
#define _MAX_FNAME 256
#define _MAX_EXT 256
#define NOERROR 0
#define ERROR_SUCCESS 0
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_ACCESS_DENIED 5
#define ERROR_ALREADY_EXISTS 183
#define ERROR_IO_PENDING 997
#define ERROR_HANDLE_EOF 38
#define NO_ERROR 0
#define UNREFERENCED_PARAMETER(P) (void)(P)
#define TEXT(x) x
#define _T(x) x
#define __TEXT(x) x
#define CopyMemory(d, s, n) memcpy((d), (s), (n))
#define MoveMemory(d, s, n) memmove((d), (s), (n))
#define FillMemory(d, n, v) memset((d), (v), (n))
#define HRESULT_FROM_WIN32(x) ((HRESULT)(x) <= 0 ? ((HRESULT)(x)) : ((HRESULT)(((x) & 0x0000FFFF) | (7 << 16) | 0x80000000)))
#define E_UNEXPECTED ((HRESULT)0x8000FFFF)
#define E_ACCESSDENIED ((HRESULT)0x80070005)
#define E_HANDLE ((HRESULT)0x80070006)
#define E_PENDING ((HRESULT)0x8000000A)
#define STDMETHODIMP HRESULT
#define STDMETHODIMP_(type) type
#define STDAPI HRESULT
#define EXTERN_C extern "C"

// ---- C runtime names of MSVC ----
#define _stricmp strcasecmp
#define stricmp strcasecmp
#define _strnicmp strncasecmp
#define strnicmp strncasecmp
#define _strcmpi strcasecmp
#define strcmpi strcasecmp
#define _snprintf snprintf
#define _vsnprintf vsnprintf
#define _alloca alloca
#define _isnan isnan
#define _finite isfinite
#define _hypot hypot
#define _fileno fileno
#define _unlink unlink
#define _strdup strdup
#define _itoa ma_itoa
#define itoa ma_itoa
#define _strupr ma_strupr
#define strupr ma_strupr
#define _strlwr ma_strlwr
#define strlwr ma_strlwr
#define _atoi64 atoll
#define _copysign copysign

#ifdef __cplusplus
extern "C" {
#endif

char *ma_itoa(int nValue, char *pszDest, int nRadix);
char *ma_strupr(char *psz);
char *ma_strlwr(char *psz);

// Wide strings with 16-bit characters.
size_t ma_wcslen(const WCHAR *psz);
WCHAR *ma_wcscpy(WCHAR *pDst, const WCHAR *pSrc);
WCHAR *ma_wcsncpy(WCHAR *pDst, const WCHAR *pSrc, size_t n);
WCHAR *ma_wcscat(WCHAR *pDst, const WCHAR *pSrc);
WCHAR *ma_wcsncat(WCHAR *pDst, const WCHAR *pSrc, size_t n);
int ma_wcscmp(const WCHAR *a, const WCHAR *b);
int ma_wcsncmp(const WCHAR *a, const WCHAR *b, size_t n);
int ma_wcsicmp(const WCHAR *a, const WCHAR *b);
int ma_wcsnicmp(const WCHAR *a, const WCHAR *b, size_t n);
WCHAR *ma_wcschr(const WCHAR *psz, WCHAR c);
WCHAR *ma_wcsrchr(const WCHAR *psz, WCHAR c);
WCHAR *ma_wcsstr(const WCHAR *psz, const WCHAR *pszFind);
WCHAR *ma_wcsupr(WCHAR *psz);
WCHAR *ma_wcslwr(WCHAR *psz);
int ma_wtoi(const WCHAR *psz);
double ma_wtof(const WCHAR *psz);
// These follow the MSVC rules: %s takes a wide string, %S and %hs a narrow one, and a result
// that does not fit returns -1.
int ma_vsnwprintf(WCHAR *pDst, size_t nCount, const WCHAR *pszFormat, va_list Args);
int ma_snwprintf(WCHAR *pDst, size_t nCount, const WCHAR *pszFormat, ...);
int ma_swprintf(WCHAR *pDst, const WCHAR *pszFormat, ...);
int ma_vswprintf(WCHAR *pDst, const WCHAR *pszFormat, va_list Args);

#ifdef __cplusplus
}
#endif

#define wcslen ma_wcslen
#define wcscpy ma_wcscpy
#define wcsncpy ma_wcsncpy
#define wcscat ma_wcscat
#define wcsncat ma_wcsncat
#define wcscmp ma_wcscmp
#define wcsncmp ma_wcsncmp
#define _wcsicmp ma_wcsicmp
#define wcsicmp ma_wcsicmp
#define _wcsnicmp ma_wcsnicmp
#define wcschr ma_wcschr
#define wcsrchr ma_wcsrchr
#define wcsstr ma_wcsstr
#define _wcsupr ma_wcsupr
#define _wcslwr ma_wcslwr
#define _wtoi ma_wtoi
#define _wtof ma_wtof
#define _vsnwprintf ma_vsnwprintf
#define _snwprintf ma_snwprintf
#define swprintf ma_swprintf
#define vswprintf ma_vswprintf
#define wsprintfW ma_swprintf
#define lstrlenW ma_wcslen
#define lstrcpyW ma_wcscpy
#define lstrlenA strlen
#define lstrlen strlen
#define lstrcpyA strcpy
#define lstrcpy strcpy
#define lstrcatA strcat
#define lstrcat strcat
#define lstrcmpA strcmp
#define lstrcmp strcmp
#define lstrcmpiA strcasecmp
#define lstrcmpi strcasecmp
#define wsprintfA sprintf
#define wsprintf sprintf
#define wvsprintfA vsprintf

// ---- kernel32 ----
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 1
#define FILE_SHARE_WRITE 2
#define FILE_SHARE_DELETE 4
#define CREATE_NEW 1
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define OPEN_ALWAYS 4
#define TRUNCATE_EXISTING 5
#define FILE_ATTRIBUTE_READONLY 0x1
#define FILE_ATTRIBUTE_HIDDEN 0x2
#define FILE_ATTRIBUTE_SYSTEM 0x4
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define FILE_ATTRIBUTE_ARCHIVE 0x20
#define FILE_ATTRIBUTE_NORMAL 0x80
#define FILE_FLAG_OVERLAPPED 0x40000000
#define FILE_FLAG_NO_BUFFERING 0x20000000
#define FILE_FLAG_RANDOM_ACCESS 0x10000000
#define FILE_FLAG_SEQUENTIAL_SCAN 0x08000000
#define FILE_FLAG_WRITE_THROUGH 0x80000000
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define INVALID_FILE_SIZE ((DWORD)0xFFFFFFFF)
#define INVALID_SET_FILE_POINTER ((DWORD)-1)
#define FILE_BEGIN 0
#define FILE_CURRENT 1
#define FILE_END 2
#define THREAD_PRIORITY_LOWEST (-2)
#define THREAD_PRIORITY_BELOW_NORMAL (-1)
#define THREAD_PRIORITY_NORMAL 0
#define THREAD_PRIORITY_ABOVE_NORMAL 1
#define THREAD_PRIORITY_HIGHEST 2
#define THREAD_PRIORITY_TIME_CRITICAL 15
#define CREATE_SUSPENDED 0x4
#define STILL_ACTIVE 259
#define PAGE_NOACCESS 0x01
#define PAGE_READONLY 0x02
#define PAGE_READWRITE 0x04
#define PAGE_EXECUTE_READWRITE 0x40
#define FILE_MAP_READ 0x4
#define MEM_COMMIT 0x1000
#define MEM_RESERVE 0x2000
#define MEM_RELEASE 0x8000
#define CP_ACP 0
#define CP_UTF8 65001
#define MB_OK 0x0
#define MB_OKCANCEL 0x1
#define MB_YESNO 0x4
#define MB_ICONERROR 0x10
#define MB_ICONSTOP 0x10
#define MB_ICONHAND 0x10
#define MB_ICONQUESTION 0x20
#define MB_ICONWARNING 0x30
#define MB_ICONEXCLAMATION 0x30
#define MB_ICONINFORMATION 0x40
#define MB_SETFOREGROUND 0x10000
#define MB_TOPMOST 0x40000
#define MB_TASKMODAL 0x2000
#define IDOK 1
#define IDCANCEL 2
#define IDYES 6
#define IDNO 7

typedef struct _WIN32_FIND_DATAA {
	DWORD dwFileAttributes;
	FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
	DWORD nFileSizeHigh, nFileSizeLow, dwReserved0, dwReserved1;
	CHAR cFileName[MAX_PATH];
	CHAR cAlternateFileName[14];
} WIN32_FIND_DATAA, *PWIN32_FIND_DATAA, *LPWIN32_FIND_DATAA;
typedef WIN32_FIND_DATAA WIN32_FIND_DATA, *LPWIN32_FIND_DATA;

typedef struct _RTL_CRITICAL_SECTION { void *pImpl; } CRITICAL_SECTION, *LPCRITICAL_SECTION;
typedef DWORD (*LPTHREAD_START_ROUTINE)(LPVOID);
typedef LPTHREAD_START_ROUTINE PTHREAD_START_ROUTINE;

#ifdef __cplusplus
extern "C" {
#endif

DWORD timeGetTime(void);
DWORD GetTickCount(void);
BOOL QueryPerformanceCounter(LARGE_INTEGER *pCount);
BOOL QueryPerformanceFrequency(LARGE_INTEGER *pFrequency);
void Sleep(DWORD nMilliseconds);
void OutputDebugStringA(LPCSTR psz);
void OutputDebugStringW(LPCWSTR psz);
DWORD GetLastError(void);
void SetLastError(DWORD nError);
int MessageBoxA(HWND hWnd, LPCSTR pszText, LPCSTR pszCaption, UINT nType);
void GlobalMemoryStatus(MA_MEMORYSTATUS *pStatus);
void GetLocalTime(SYSTEMTIME *pTime);
void GetSystemTime(SYSTEMTIME *pTime);
void GetSystemTimeAsFileTime(FILETIME *pTime);
BOOL FileTimeToSystemTime(const FILETIME *pFileTime, SYSTEMTIME *pSystemTime);
BOOL SystemTimeToFileTime(const SYSTEMTIME *pSystemTime, FILETIME *pFileTime);
BOOL FileTimeToLocalFileTime(const FILETIME *pIn, FILETIME *pOut);
LONG CompareFileTime(const FILETIME *a, const FILETIME *b);

// Files. A path may use backslashes. A HANDLE from CreateFileA is a file handle of this shim.
HANDLE CreateFileA(LPCSTR pszName, DWORD nAccess, DWORD nShare, LPSECURITY_ATTRIBUTES pSecurity, DWORD nDisposition, DWORD nFlags, HANDLE hTemplate);
BOOL ReadFile(HANDLE hFile, LPVOID pBuffer, DWORD nBytes, LPDWORD pnRead, LPOVERLAPPED pOverlapped);
BOOL WriteFile(HANDLE hFile, LPCVOID pBuffer, DWORD nBytes, LPDWORD pnWritten, LPOVERLAPPED pOverlapped);
DWORD SetFilePointer(HANDLE hFile, LONG nDistance, PLONG pnDistanceHigh, DWORD nMethod);
DWORD GetFileSize(HANDLE hFile, LPDWORD pnSizeHigh);
BOOL FlushFileBuffers(HANDLE hFile);
BOOL SetEndOfFile(HANDLE hFile);
BOOL GetFileTime(HANDLE hFile, FILETIME *pCreation, FILETIME *pAccess, FILETIME *pWrite);
BOOL CloseHandle(HANDLE hObject);
DWORD GetFileAttributesA(LPCSTR pszName);
BOOL SetFileAttributesA(LPCSTR pszName, DWORD nAttributes);
BOOL DeleteFileA(LPCSTR pszName);
BOOL MoveFileA(LPCSTR pszFrom, LPCSTR pszTo);
BOOL CopyFileA(LPCSTR pszFrom, LPCSTR pszTo, BOOL bFailIfExists);
BOOL CreateDirectoryA(LPCSTR pszName, LPSECURITY_ATTRIBUTES pSecurity);
BOOL RemoveDirectoryA(LPCSTR pszName);
HANDLE FindFirstFileA(LPCSTR pszPattern, WIN32_FIND_DATAA *pData);
BOOL FindNextFileA(HANDLE hFind, WIN32_FIND_DATAA *pData);
BOOL FindClose(HANDLE hFind);
// Read-only file mapping for the movie player. It reads the file in the normal way when CreateFileMappingA returns NULL.
BOOL GetFileSizeEx(HANDLE hFile, PLARGE_INTEGER pnSize);
HANDLE CreateFileMappingA(HANDLE hFile, LPSECURITY_ATTRIBUTES pSecurity, DWORD nProtect, DWORD nMaxSizeHigh, DWORD nMaxSizeLow, LPCSTR pszName);
LPVOID MapViewOfFile(HANDLE hMapping, DWORD nAccess, DWORD nOffsetHigh, DWORD nOffsetLow, SIZE_T nBytes);
BOOL UnmapViewOfFile(LPCVOID pView);
DWORD GetModuleFileNameA(HMODULE hModule, LPSTR pszName, DWORD nSize);
HMODULE GetModuleHandleA(LPCSTR pszName);
DWORD GetFullPathNameA(LPCSTR pszName, DWORD nSize, LPSTR pszBuffer, LPSTR *ppszFilePart);
DWORD GetCurrentDirectoryA(DWORD nSize, LPSTR pszBuffer);
BOOL SetCurrentDirectoryA(LPCSTR pszName);
DWORD GetEnvironmentVariableA(LPCSTR pszName, LPSTR pszBuffer, DWORD nSize);
DWORD GetTempPathA(DWORD nSize, LPSTR pszBuffer);
// Turns a Windows path into a POSIX path: backslashes become slashes and a drive letter is dropped.
void ma_PosixPath(char *pszDest, size_t nDestBytes, const char *pszWindowsPath);
FILE *ma_fopen(const char *pszName, const char *pszMode);

// .ini files
DWORD GetPrivateProfileStringA(LPCSTR pszSection, LPCSTR pszKey, LPCSTR pszDefault, LPSTR pszOut, DWORD nSize, LPCSTR pszFile);
UINT GetPrivateProfileIntA(LPCSTR pszSection, LPCSTR pszKey, INT nDefault, LPCSTR pszFile);
BOOL WritePrivateProfileStringA(LPCSTR pszSection, LPCSTR pszKey, LPCSTR pszValue, LPCSTR pszFile);

int MultiByteToWideChar(UINT nCodePage, DWORD nFlags, LPCSTR pszSrc, int nSrc, LPWSTR pszDst, int nDst);
int WideCharToMultiByte(UINT nCodePage, DWORD nFlags, LPCWSTR pszSrc, int nSrc, LPSTR pszDst, int nDst, LPCSTR pszDefault, LPBOOL pbUsedDefault);

// Threads and locks
HANDLE CreateThread(LPSECURITY_ATTRIBUTES pSecurity, SIZE_T nStack, LPTHREAD_START_ROUTINE pFcn, LPVOID pParam, DWORD nFlags, LPDWORD pnThreadId);
DWORD ResumeThread(HANDLE hThread);
BOOL SetThreadPriority(HANDLE hThread, int nPriority);
HANDLE GetCurrentThread(void);
DWORD GetCurrentThreadId(void);
DWORD GetCurrentProcessId(void);
BOOL GetExitCodeThread(HANDLE hThread, LPDWORD pnCode);
BOOL TerminateThread(HANDLE hThread, DWORD nCode);
HANDLE CreateEventA(LPSECURITY_ATTRIBUTES pSecurity, BOOL bManualReset, BOOL bInitialState, LPCSTR pszName);
BOOL SetEvent(HANDLE hEvent);
BOOL ResetEvent(HANDLE hEvent);
HANDLE CreateMutexA(LPSECURITY_ATTRIBUTES pSecurity, BOOL bInitialOwner, LPCSTR pszName);
BOOL ReleaseMutex(HANDLE hMutex);
HANDLE CreateSemaphoreA(LPSECURITY_ATTRIBUTES pSecurity, LONG nInitial, LONG nMax, LPCSTR pszName);
BOOL ReleaseSemaphore(HANDLE hSemaphore, LONG nCount, LPLONG pnPrevious);
DWORD WaitForSingleObject(HANDLE hObject, DWORD nMilliseconds);
DWORD WaitForMultipleObjects(DWORD nCount, const HANDLE *pHandles, BOOL bWaitAll, DWORD nMilliseconds);
void InitializeCriticalSection(CRITICAL_SECTION *pSection);
void DeleteCriticalSection(CRITICAL_SECTION *pSection);
void EnterCriticalSection(CRITICAL_SECTION *pSection);
void LeaveCriticalSection(CRITICAL_SECTION *pSection);
BOOL TryEnterCriticalSection(CRITICAL_SECTION *pSection);
LONG InterlockedIncrement(LONG volatile *pn);
LONG InterlockedDecrement(LONG volatile *pn);
LONG InterlockedExchange(LONG volatile *pn, LONG nValue);
LONG InterlockedCompareExchange(LONG volatile *pn, LONG nExchange, LONG nComparand);

LPVOID VirtualAlloc(LPVOID pAddress, SIZE_T nBytes, DWORD nType, DWORD nProtect);
BOOL VirtualFree(LPVOID pAddress, SIZE_T nBytes, DWORD nType);
BOOL VirtualProtect(LPVOID pAddress, SIZE_T nBytes, DWORD nProtect, PDWORD pnOldProtect);

HRESULT CoInitialize(LPVOID pReserved);
void CoUninitialize(void);

// Keyboard state for the dev keys. The shim answers from the SDL keyboard state.
SHORT GetAsyncKeyState(int nVirtualKey);
SHORT GetKeyState(int nVirtualKey);

#ifdef __cplusplus
}
#endif

#define OutputDebugString OutputDebugStringA
#define MessageBox MessageBoxA
#define CreateFile CreateFileA
#define GetFileAttributes GetFileAttributesA
#define SetFileAttributes SetFileAttributesA
#define DeleteFile DeleteFileA
#define MoveFile MoveFileA
#define CopyFile CopyFileA
#define CreateDirectory CreateDirectoryA
#define RemoveDirectory RemoveDirectoryA
#define FindFirstFile FindFirstFileA
#define FindNextFile FindNextFileA
#define GetModuleFileName GetModuleFileNameA
#define GetModuleHandle GetModuleHandleA
#define GetFullPathName GetFullPathNameA
#define GetCurrentDirectory GetCurrentDirectoryA
#define SetCurrentDirectory SetCurrentDirectoryA
#define GetEnvironmentVariable GetEnvironmentVariableA
#define GetTempPath GetTempPathA
#define GetPrivateProfileString GetPrivateProfileStringA
#define GetPrivateProfileInt GetPrivateProfileIntA
#define WritePrivateProfileString WritePrivateProfileStringA
#define CreateEvent CreateEventA
#define CreateMutex CreateMutexA
#define CreateSemaphore CreateSemaphoreA

// ---- virtual key codes ----
#define VK_LBUTTON 0x01
#define VK_RBUTTON 0x02
#define VK_MBUTTON 0x04
#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_PAUSE 0x13
#define VK_CAPITAL 0x14
#define VK_ESCAPE 0x1B
#define VK_SPACE 0x20
#define VK_PRIOR 0x21
#define VK_NEXT 0x22
#define VK_END 0x23
#define VK_HOME 0x24
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define VK_SNAPSHOT 0x2C
#define VK_INSERT 0x2D
#define VK_DELETE 0x2E
#define VK_NUMPAD0 0x60
#define VK_NUMPAD1 0x61
#define VK_NUMPAD2 0x62
#define VK_NUMPAD3 0x63
#define VK_NUMPAD4 0x64
#define VK_NUMPAD5 0x65
#define VK_NUMPAD6 0x66
#define VK_NUMPAD7 0x67
#define VK_NUMPAD8 0x68
#define VK_NUMPAD9 0x69
#define VK_MULTIPLY 0x6A
#define VK_ADD 0x6B
#define VK_SUBTRACT 0x6D
#define VK_DECIMAL 0x6E
#define VK_DIVIDE 0x6F
#define VK_F1 0x70
#define VK_F2 0x71
#define VK_F3 0x72
#define VK_F4 0x73
#define VK_F5 0x74
#define VK_F6 0x75
#define VK_F7 0x76
#define VK_F8 0x77
#define VK_F9 0x78
#define VK_F10 0x79
#define VK_F11 0x7A
#define VK_F12 0x7B
#define VK_NUMLOCK 0x90
#define VK_SCROLL 0x91
#define VK_LSHIFT 0xA0
#define VK_RSHIFT 0xA1
#define VK_LCONTROL 0xA2
#define VK_RCONTROL 0xA3
#define VK_LMENU 0xA4
#define VK_RMENU 0xA5
#define VK_OEM_1 0xBA
#define VK_OEM_PLUS 0xBB
#define VK_OEM_COMMA 0xBC
#define VK_OEM_MINUS 0xBD
#define VK_OEM_PERIOD 0xBE
#define VK_OEM_2 0xBF
#define VK_OEM_3 0xC0
#define VK_OEM_4 0xDB
#define VK_OEM_5 0xDC
#define VK_OEM_6 0xDD
#define VK_OEM_7 0xDE

#include "winuser.h"
