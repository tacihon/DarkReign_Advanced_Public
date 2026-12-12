/* Minimal Win32 declarations (no SDK available in the build environment). 32-bit only. */
#pragma once
typedef unsigned short WCHAR;
typedef int BOOL;
typedef unsigned long DWORD;
typedef unsigned short WORD;
typedef unsigned char BYTE;
typedef unsigned int UINT;
typedef long LONG;
typedef void *HANDLE;
typedef void *HWND, *HINSTANCE, *HMENU, *HICON, *HCURSOR, *HBRUSH, *HFONT, *HDC, *HGDIOBJ, *HMODULE;
typedef UINT WPARAM;
typedef LONG LPARAM, LRESULT;
typedef LRESULT(__stdcall *WNDPROC)(HWND, UINT, WPARAM, LPARAM);
#ifdef _MSC_VER
typedef char *va_list;
#define va_start(v, l) ((v) = (char *)&(l) + ((sizeof(l) + sizeof(int) - 1) & ~(sizeof(int) - 1)))
#define va_end(v) ((v) = (va_list)0)
#define NORETURN __declspec(noreturn)
#else
typedef __builtin_va_list va_list;
#define va_start(v, l) __builtin_va_start(v, l)
#define va_end(v) __builtin_va_end(v)
#define NORETURN __attribute__((noreturn))
#endif
#define WINAPI __stdcall
#define IMP __declspec(dllimport)
#define NULL ((void *)0)
#define TRUE 1
#define FALSE 0
#define INVALID_HANDLE_VALUE ((HANDLE)(LONG)-1)
#define MAX_PATH 260

typedef struct { LONG left, top, right, bottom; } RECT;
typedef struct { LONG x, y; } POINT;
typedef struct { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef struct {
    UINT cbSize, style; WNDPROC lpfnWndProc; int cbClsExtra, cbWndExtra; HINSTANCE hInstance;
    HICON hIcon; HCURSOR hCursor; HBRUSH hbrBackground; const WCHAR *lpszMenuName, *lpszClassName; HICON hIconSm;
} WNDCLASSEXW;
typedef struct {
    DWORD cb; WCHAR *lpReserved, *lpDesktop, *lpTitle; DWORD dwX, dwY, dwXSize, dwYSize, dwXCountChars,
    dwYCountChars, dwFillAttribute, dwFlags; WORD wShowWindow, cbReserved2; BYTE *lpReserved2;
    HANDLE hStdInput, hStdOutput, hStdError;
} STARTUPINFOW;
typedef struct { HANDLE hProcess, hThread; DWORD dwProcessId, dwThreadId; } PROCESS_INFORMATION;
typedef struct {
    DWORD dwSize, cntUsage, th32ProcessID; unsigned long th32DefaultHeapID; DWORD th32ModuleID, cntThreads,
    th32ParentProcessID; LONG pcPriClassBase; DWORD dwFlags; WCHAR szExeFile[MAX_PATH];
} PROCESSENTRY32W;
typedef struct { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; } SYSTEMTIME;
typedef struct { DWORD dwSize, dwICC; } INITCOMMONCONTROLSEX;
typedef struct { HDC hdc; BOOL fErase; RECT rcPaint; BOOL fRestore, fIncUpdate; BYTE rgbReserved[32]; } PAINTSTRUCT;
typedef struct { UINT CtlType, CtlID, itemID, itemAction, itemState; HWND hwndItem; HDC hDC; RECT rcItem; unsigned long itemData; } DRAWITEMSTRUCT;
typedef struct { UINT CtlType, CtlID, itemID, itemWidth, itemHeight; unsigned long itemData; } MEASUREITEMSTRUCT;
typedef void *HBITMAP, *HPEN;
typedef DWORD COLORREF;
typedef struct { DWORD biSize; LONG biWidth, biHeight; WORD biPlanes, biBitCount; DWORD biCompression, biSizeImage; LONG biXPelsPerMeter, biYPelsPerMeter; DWORD biClrUsed, biClrImportant; } BITMAPINFOHEADER;
#define RGB(r, g, b) ((COLORREF)((r) | ((g) << 8) | ((b) << 16)))

/* kernel32 */
IMP DWORD WINAPI GetModuleFileNameW(HMODULE, WCHAR *, DWORD);
IMP WCHAR *WINAPI GetCommandLineW(void);
IMP HANDLE WINAPI CreateFileW(const WCHAR *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
IMP BOOL WINAPI ReadFile(HANDLE, void *, DWORD, DWORD *, void *);
IMP BOOL WINAPI WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
IMP BOOL WINAPI CloseHandle(HANDLE);
IMP DWORD WINAPI SetFilePointer(HANDLE, LONG, LONG *, DWORD);
IMP BOOL WINAPI CopyFileW(const WCHAR *, const WCHAR *, BOOL);
IMP BOOL WINAPI MoveFileExW(const WCHAR *, const WCHAR *, DWORD);
IMP BOOL WINAPI DeleteFileW(const WCHAR *);
IMP DWORD WINAPI GetFileAttributesW(const WCHAR *);
IMP BOOL WINAPI CreateProcessW(const WCHAR *, WCHAR *, void *, void *, BOOL, DWORD, void *, const WCHAR *,
                               STARTUPINFOW *, PROCESS_INFORMATION *);
IMP DWORD WINAPI WaitForSingleObject(HANDLE, DWORD);
IMP BOOL WINAPI GetExitCodeProcess(HANDLE, DWORD *);
IMP NORETURN void WINAPI ExitProcess(UINT);
IMP void WINAPI GetLocalTime(SYSTEMTIME *);
IMP UINT WINAPI GetPrivateProfileIntW(const WCHAR *, const WCHAR *, int, const WCHAR *);
IMP BOOL WINAPI WritePrivateProfileStringW(const WCHAR *, const WCHAR *, const WCHAR *, const WCHAR *);
IMP HANDLE WINAPI CreateToolhelp32Snapshot(DWORD, DWORD);
IMP BOOL WINAPI Process32FirstW(HANDLE, PROCESSENTRY32W *);
IMP BOOL WINAPI Process32NextW(HANDLE, PROCESSENTRY32W *);
IMP int WINAPI lstrlenW(const WCHAR *);
IMP WCHAR *WINAPI lstrcpyW(WCHAR *, const WCHAR *);
IMP WCHAR *WINAPI lstrcatW(WCHAR *, const WCHAR *);
IMP int WINAPI lstrcmpiW(const WCHAR *, const WCHAR *);
IMP int WINAPI WideCharToMultiByte(UINT, DWORD, const WCHAR *, int, char *, int, const char *, BOOL *);
IMP HMODULE WINAPI GetModuleHandleW(const WCHAR *);
IMP int WINAPI MulDiv(int, int, int);
IMP DWORD WINAPI GetLastError(void);
IMP unsigned short WINAPI GetUserDefaultUILanguage(void);
IMP DWORD WINAPI GetFileSize(HANDLE, DWORD *);
IMP HANDLE WINAPI GetProcessHeap(void);
typedef void *HRSRC;
IMP HRSRC WINAPI FindResourceW(HMODULE, const WCHAR *, const WCHAR *);
IMP HANDLE WINAPI LoadResource(HMODULE, HRSRC);
IMP void *WINAPI LockResource(HANDLE);
IMP DWORD WINAPI SizeofResource(HMODULE, HRSRC);
IMP BOOL WINAPI CreateDirectoryW(const WCHAR *, void *);
IMP void *WINAPI HeapAlloc(HANDLE, DWORD, DWORD);
IMP BOOL WINAPI HeapFree(HANDLE, DWORD, void *);
IMP HMODULE WINAPI LoadLibraryW(const WCHAR *);
IMP void *WINAPI GetProcAddress(HMODULE, const char *);

/* user32 */
IMP WORD WINAPI RegisterClassExW(const WNDCLASSEXW *);
IMP HWND WINAPI CreateWindowExW(DWORD, const WCHAR *, const WCHAR *, DWORD, int, int, int, int, HWND, HMENU,
                                HINSTANCE, void *);
IMP LRESULT WINAPI DefWindowProcW(HWND, UINT, WPARAM, LPARAM);
IMP BOOL WINAPI GetMessageW(MSG *, HWND, UINT, UINT);
IMP BOOL WINAPI IsDialogMessageW(HWND, MSG *);
IMP BOOL WINAPI TranslateMessage(const MSG *);
IMP LRESULT WINAPI DispatchMessageW(const MSG *);
IMP void WINAPI PostQuitMessage(int);
IMP LRESULT WINAPI SendMessageW(HWND, UINT, WPARAM, LPARAM);
IMP BOOL WINAPI SetWindowTextW(HWND, const WCHAR *);
IMP int WINAPI GetWindowTextW(HWND, WCHAR *, int);
IMP BOOL WINAPI EnableWindow(HWND, BOOL);
IMP BOOL WINAPI ShowWindow(HWND, int);
IMP BOOL WINAPI DestroyWindow(HWND);
IMP int WINAPI MessageBoxW(HWND, const WCHAR *, const WCHAR *, UINT);
IMP short WINAPI GetAsyncKeyState(int);
IMP BOOL WINAPI SystemParametersInfoW(UINT, UINT, void *, UINT);
IMP HICON WINAPI LoadIconW(HINSTANCE, const WCHAR *);
IMP HCURSOR WINAPI LoadCursorW(HINSTANCE, const WCHAR *);
IMP HDC WINAPI GetDC(HWND);
IMP int WINAPI ReleaseDC(HWND, HDC);
IMP BOOL WINAPI AdjustWindowRectEx(RECT *, DWORD, BOOL, DWORD);
IMP HWND WINAPI SetFocus(HWND);
IMP HWND WINAPI GetDlgItem(HWND, int);
IMP BOOL WINAPI SetForegroundWindow(HWND);
IMP int __cdecl wsprintfW(WCHAR *, const WCHAR *, ...);
IMP int __cdecl wsprintfA(char *, const char *, ...);
IMP int WINAPI wvsprintfW(WCHAR *, const WCHAR *, va_list);
IMP HDC WINAPI BeginPaint(HWND, PAINTSTRUCT *);
IMP BOOL WINAPI EndPaint(HWND, const PAINTSTRUCT *);
IMP BOOL WINAPI InvalidateRect(HWND, const RECT *, BOOL);
IMP BOOL WINAPI GetClientRect(HWND, RECT *);
IMP int WINAPI FillRect(HDC, const RECT *, HBRUSH);
IMP int WINAPI DrawTextW(HDC, const WCHAR *, int, RECT *, UINT);
IMP HANDLE WINAPI LoadImageW(HINSTANCE, const WCHAR *, UINT, int, int, UINT);
IMP int WINAPI MapWindowPoints(HWND, HWND, POINT *, UINT);

/* gdi32 */
IMP HFONT WINAPI CreateFontW(int, int, int, int, int, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD,
                             const WCHAR *);
IMP int WINAPI GetDeviceCaps(HDC, int);
IMP BOOL WINAPI DeleteObject(HGDIOBJ);
IMP HDC WINAPI CreateCompatibleDC(HDC);
IMP HBITMAP WINAPI CreateCompatibleBitmap(HDC, int, int);
IMP HGDIOBJ WINAPI SelectObject(HDC, HGDIOBJ);
IMP BOOL WINAPI BitBlt(HDC, int, int, int, int, HDC, int, int, DWORD);
IMP BOOL WINAPI StretchBlt(HDC, int, int, int, int, HDC, int, int, int, int, DWORD);
IMP int WINAPI SetStretchBltMode(HDC, int);
IMP BOOL WINAPI SetBrushOrgEx(HDC, int, int, POINT *);
IMP BOOL WINAPI DeleteDC(HDC);
IMP COLORREF WINAPI SetTextColor(HDC, COLORREF);
IMP COLORREF WINAPI SetBkColor(HDC, COLORREF);
IMP int WINAPI SetBkMode(HDC, int);
IMP HBRUSH WINAPI CreateSolidBrush(COLORREF);
IMP HPEN WINAPI CreatePen(int, int, COLORREF);
IMP BOOL WINAPI RoundRect(HDC, int, int, int, int, int, int);
IMP BOOL WINAPI MoveToEx(HDC, int, int, POINT *);
IMP BOOL WINAPI LineTo(HDC, int, int);
IMP BOOL WINAPI Ellipse(HDC, int, int, int, int);
IMP HBITMAP WINAPI CreateDIBSection(HDC, const void *, UINT, void **, HANDLE, DWORD);
IMP HGDIOBJ WINAPI GetStockObject(int);

/* advapi32 / shell32 / ole32 */
typedef struct { HWND hwndOwner; void *pidlRoot; WCHAR *pszDisplayName; const WCHAR *lpszTitle; UINT ulFlags; void *lpfn; LPARAM lParam; int iImage; } BROWSEINFOW;
IMP LONG WINAPI RegOpenKeyExW(HANDLE, const WCHAR *, DWORD, DWORD, HANDLE *);
IMP LONG WINAPI RegQueryValueExW(HANDLE, const WCHAR *, DWORD *, DWORD *, BYTE *, DWORD *);
IMP LONG WINAPI RegCloseKey(HANDLE);
IMP void *WINAPI SHBrowseForFolderW(BROWSEINFOW *);
IMP BOOL WINAPI SHGetPathFromIDListW(void *, WCHAR *);
IMP long WINAPI CoInitialize(void *);
IMP void WINAPI CoTaskMemFree(void *);

/* uxtheme */
IMP long WINAPI SetWindowTheme(HWND, const WCHAR *, const WCHAR *);

/* comctl32 */
IMP BOOL WINAPI InitCommonControlsEx(const INITCOMMONCONTROLSEX *);
