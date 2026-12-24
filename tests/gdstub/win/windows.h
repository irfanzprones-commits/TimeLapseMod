// Stand-in for <windows.h>, only for the syntax checks of the Windows branches of the glue (tools/gdstub/gen.py):
//   * `clang++ --target=x86_64-pc-windows-msvc -fms-extensions -fsyntax-only` of src/gd/seh.cpp: the exception codes seh.cpp tests
//     (values from winnt.h). GetExceptionCode() is clang's own intrinsic for the Windows target;
//   * src/core/gdtl/io_sync.cpp and src/gd/viewer_window.cpp with _WIN32 forced on the host target.
// Hand-written from the documented declarations: it checks the code against that reading, not against the real SDK.
#pragma once
#define EXCEPTION_ACCESS_VIOLATION        0xC0000005L
#define EXCEPTION_IN_PAGE_ERROR           0xC0000006L
#define EXCEPTION_DATATYPE_MISALIGNMENT   0x80000002L
#define EXCEPTION_ILLEGAL_INSTRUCTION     0xC000001DL
#define EXCEPTION_PRIV_INSTRUCTION        0xC0000096L
#define EXCEPTION_ARRAY_BOUNDS_EXCEEDED   0xC000008CL
#define EXCEPTION_INT_DIVIDE_BY_ZERO      0xC0000094L
#define EXCEPTION_EXECUTE_HANDLER         1
#define EXCEPTION_CONTINUE_SEARCH         0
#define GetExceptionCode                  _exception_code
#define THREAD_PRIORITY_BELOW_NORMAL      (-1)
extern "C" void* GetCurrentThread(void);
extern "C" int SetThreadPriority(void* hThread, int nPriority);
// src/core/gdtl/io_sync.cpp (Windows branch): CreateFileW / FlushFileBuffers / CloseHandle / GetLastError
typedef void* HANDLE;
typedef int BOOL;
typedef unsigned long DWORD;
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)
#define GENERIC_WRITE        0x40000000L
#define FILE_SHARE_READ      0x00000001
#define FILE_SHARE_WRITE     0x00000002
#define FILE_SHARE_DELETE    0x00000004
#define OPEN_EXISTING        3
#define FILE_ATTRIBUTE_NORMAL 0x00000080
extern "C" HANDLE CreateFileW(const wchar_t* name, DWORD access, DWORD share, void* security, DWORD disposition, DWORD flags, HANDLE templateFile);
extern "C" BOOL FlushFileBuffers(HANDLE h);
extern "C" BOOL CloseHandle(HANDLE h);
extern "C" DWORD GetLastError(void);

// ---- src/gd/viewer_window.cpp (Windows branch): the window, its messages and GDI drawing.
// Written from the documented declarations (winuser.h, wingdi.h, winbase.h, stringapiset.h) of the 64-bit Windows SDK: the SDK is not
// here, so what this checks is the code against my reading of them, nothing more. Handles are distinct pointer types as under STRICT;
// LONG / DWORD / UINT are 32 bits on Windows (the host's `long` is 64: LONG is an int here); CALLBACK is empty (no calling
// convention on x64).
#define CALLBACK
#define FALSE 0
#define TRUE 1
typedef unsigned int UINT;
typedef unsigned short WORD;
typedef WORD ATOM;
typedef int LONG;
typedef long long LONG_PTR;
typedef unsigned long long UINT_PTR;
typedef UINT_PTR WPARAM;
typedef LONG_PTR LPARAM;
typedef LONG_PTR LRESULT;
struct HWND__ { int unused; };
typedef HWND__* HWND;
struct HDC__ { int unused; };
typedef HDC__* HDC;
struct HINSTANCE__ { int unused; };
typedef HINSTANCE__* HINSTANCE;
typedef HINSTANCE HMODULE;
struct HCURSOR__ { int unused; };
typedef HCURSOR__* HCURSOR;
struct HICON__ { int unused; };
typedef HICON__* HICON;
struct HBRUSH__ { int unused; };
typedef HBRUSH__* HBRUSH;
struct HMENU__ { int unused; };
typedef HMENU__* HMENU;
typedef struct tagPOINT { LONG x; LONG y; } POINT;
typedef struct tagRECT { LONG left; LONG top; LONG right; LONG bottom; } RECT;
typedef struct tagMSG { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef LRESULT (CALLBACK* WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef struct tagWNDCLASSEXW {
	UINT cbSize; UINT style; WNDPROC lpfnWndProc; int cbClsExtra; int cbWndExtra; HINSTANCE hInstance; HICON hIcon; HCURSOR hCursor;
	HBRUSH hbrBackground; const wchar_t* lpszMenuName; const wchar_t* lpszClassName; HICON hIconSm;
} WNDCLASSEXW;
typedef struct tagCREATESTRUCTW {
	void* lpCreateParams; HINSTANCE hInstance; HMENU hMenu; HWND hwndParent; int cy; int cx; int y; int x; LONG style;
	const wchar_t* lpszName; const wchar_t* lpszClass; DWORD dwExStyle;
} CREATESTRUCTW;
typedef struct tagPAINTSTRUCT { HDC hdc; BOOL fErase; RECT rcPaint; BOOL fRestore; BOOL fIncUpdate; unsigned char rgbReserved[32]; } PAINTSTRUCT;
typedef struct tagMINMAXINFO { POINT ptReserved; POINT ptMaxSize; POINT ptMaxPosition; POINT ptMinTrackSize; POINT ptMaxTrackSize; } MINMAXINFO;
typedef struct tagTRACKMOUSEEVENT { DWORD cbSize; DWORD dwFlags; HWND hwndTrack; DWORD dwHoverTime; } TRACKMOUSEEVENT;
typedef struct tagBITMAPINFOHEADER {
	DWORD biSize; LONG biWidth; LONG biHeight; WORD biPlanes; WORD biBitCount; DWORD biCompression; DWORD biSizeImage;
	LONG biXPelsPerMeter; LONG biYPelsPerMeter; DWORD biClrUsed; DWORD biClrImportant;
} BITMAPINFOHEADER;
typedef struct tagRGBQUAD { unsigned char rgbBlue; unsigned char rgbGreen; unsigned char rgbRed; unsigned char rgbReserved; } RGBQUAD;
typedef struct tagBITMAPINFO { BITMAPINFOHEADER bmiHeader; RGBQUAD bmiColors[1]; } BITMAPINFO;
#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_SIZE 0x0005
#define WM_PAINT 0x000F
#define WM_CLOSE 0x0010
#define WM_ERASEBKGND 0x0014
#define WM_GETMINMAXINFO 0x0024
#define WM_NCCREATE 0x0081
#define WM_MOUSEMOVE 0x0200
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP 0x0202
#define WM_RBUTTONDOWN 0x0204
#define WM_RBUTTONUP 0x0205
#define WM_MBUTTONDOWN 0x0207
#define WM_MBUTTONUP 0x0208
#define WM_MOUSEWHEEL 0x020A
#define WM_CAPTURECHANGED 0x0215
#define WM_MOUSELEAVE 0x02A3
#define WS_OVERLAPPEDWINDOW 0x00CF0000L
#define WS_EX_APPWINDOW 0x00040000L
#define WS_EX_NOACTIVATE 0x08000000L
#define CW_USEDEFAULT ((int)0x80000000)
#define SW_SHOWNOACTIVATE 4
#define CS_VREDRAW 0x0001
#define CS_HREDRAW 0x0002
#define MAKEINTRESOURCEW(i) ((wchar_t*)(unsigned long long)(unsigned short)(i))
#define IDC_ARROW ((const wchar_t*)(unsigned long long)32512)
#define PM_REMOVE 0x0001
#define GWLP_USERDATA (-21)
#define BI_RGB 0L
#define DIB_RGB_COLORS 0
#define SRCCOPY 0x00CC0020
#define BLACKNESS 0x00000042
#define COLORONCOLOR 3
#define HALFTONE 4
#define TME_LEAVE 0x00000002
#define WHEEL_DELTA 120
#define ERROR_CLASS_ALREADY_EXISTS 1410L
#define CP_UTF8 65001
extern "C" HMODULE GetModuleHandleW(const wchar_t* lpModuleName);
extern "C" ATOM RegisterClassExW(const WNDCLASSEXW* lpwcx);
extern "C" HCURSOR LoadCursorW(HINSTANCE hInstance, const wchar_t* lpCursorName);
extern "C" HWND CreateWindowExW(DWORD dwExStyle, const wchar_t* lpClassName, const wchar_t* lpWindowName, DWORD dwStyle, int X, int Y,
                                int nWidth, int nHeight, HWND hWndParent, HMENU hMenu, HINSTANCE hInstance, void* lpParam);
extern "C" BOOL DestroyWindow(HWND hWnd);
extern "C" BOOL ShowWindow(HWND hWnd, int nCmdShow);
extern "C" LRESULT DefWindowProcW(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);
extern "C" LONG_PTR SetWindowLongPtrW(HWND hWnd, int nIndex, LONG_PTR dwNewLong);
extern "C" LONG_PTR GetWindowLongPtrW(HWND hWnd, int nIndex);
extern "C" BOOL PeekMessageW(MSG* lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax, UINT wRemoveMsg);
extern "C" BOOL TranslateMessage(const MSG* lpMsg);
extern "C" LRESULT DispatchMessageW(const MSG* lpMsg);
extern "C" BOOL GetClientRect(HWND hWnd, RECT* lpRect);
extern "C" BOOL AdjustWindowRectEx(RECT* lpRect, DWORD dwStyle, BOOL bMenu, DWORD dwExStyle);
extern "C" HDC BeginPaint(HWND hWnd, PAINTSTRUCT* lpPaint);
extern "C" BOOL EndPaint(HWND hWnd, const PAINTSTRUCT* lpPaint);
extern "C" HDC GetDC(HWND hWnd);
extern "C" int ReleaseDC(HWND hWnd, HDC hDC);
extern "C" int StretchDIBits(HDC hdc, int xDest, int yDest, int DestWidth, int DestHeight, int xSrc, int ySrc, int SrcWidth, int SrcHeight,
                             const void* lpBits, const BITMAPINFO* lpbmi, UINT iUsage, DWORD rop);
extern "C" int SetStretchBltMode(HDC hdc, int mode);
extern "C" BOOL SetBrushOrgEx(HDC hdc, int x, int y, POINT* lppt);
extern "C" BOOL PatBlt(HDC hdc, int x, int y, int w, int h, DWORD rop);
extern "C" BOOL InvalidateRect(HWND hWnd, const RECT* lpRect, BOOL bErase);
extern "C" HWND SetCapture(HWND hWnd);
extern "C" BOOL ReleaseCapture(void);
extern "C" HWND GetCapture(void);
extern "C" BOOL TrackMouseEvent(TRACKMOUSEEVENT* lpEventTrack);
extern "C" BOOL ScreenToClient(HWND hWnd, POINT* lpPoint);
extern "C" BOOL SetWindowTextW(HWND hWnd, const wchar_t* lpString);
extern "C" int MultiByteToWideChar(UINT CodePage, DWORD dwFlags, const char* lpMultiByteStr, int cbMultiByte, wchar_t* lpWideCharStr, int cchWideChar);

// src/core/video/process.cpp (Windows branch): running ffmpeg / curl / tar without a console window, a pipe to the child's standard input.
// Declarations as in the Windows SDK: processthreadsapi.h (CreateProcessW, TerminateProcess, GetExitCodeProcess, STARTUPINFOW,
// PROCESS_INFORMATION), namedpipeapi.h (CreatePipe), handleapi.h (SetHandleInformation), synchapi.h (WaitForSingleObject), fileapi.h (WriteFile).
typedef struct _SECURITY_ATTRIBUTES { DWORD nLength; void* lpSecurityDescriptor; BOOL bInheritHandle; } SECURITY_ATTRIBUTES;
typedef struct _STARTUPINFOW {
	DWORD cb; wchar_t* lpReserved; wchar_t* lpDesktop; wchar_t* lpTitle; DWORD dwX; DWORD dwY; DWORD dwXSize; DWORD dwYSize;
	DWORD dwXCountChars; DWORD dwYCountChars; DWORD dwFillAttribute; DWORD dwFlags; unsigned short wShowWindow; unsigned short cbReserved2;
	unsigned char* lpReserved2; HANDLE hStdInput; HANDLE hStdOutput; HANDLE hStdError;
} STARTUPINFOW;
typedef struct _PROCESS_INFORMATION { HANDLE hProcess; HANDLE hThread; DWORD dwProcessId; DWORD dwThreadId; } PROCESS_INFORMATION;
#define TRUE 1
#define FALSE 0
#define HANDLE_FLAG_INHERIT   0x00000001
#define STARTF_USESTDHANDLES  0x00000100
#define CREATE_NO_WINDOW      0x08000000
#define CREATE_ALWAYS         2
#define OPEN_EXISTING         3
#define FILE_ATTRIBUTE_NORMAL 0x00000080
#define WAIT_OBJECT_0         0x00000000L
#define CP_UTF8               65001
extern "C" BOOL CreatePipe(HANDLE* hReadPipe, HANDLE* hWritePipe, SECURITY_ATTRIBUTES* lpPipeAttributes, DWORD nSize);
extern "C" BOOL SetHandleInformation(HANDLE hObject, DWORD dwMask, DWORD dwFlags);
extern "C" BOOL CreateProcessW(const wchar_t* lpApplicationName, wchar_t* lpCommandLine, SECURITY_ATTRIBUTES* lpProcessAttributes,
                               SECURITY_ATTRIBUTES* lpThreadAttributes, BOOL bInheritHandles, DWORD dwCreationFlags, void* lpEnvironment,
                               const wchar_t* lpCurrentDirectory, STARTUPINFOW* lpStartupInfo, PROCESS_INFORMATION* lpProcessInformation);
extern "C" DWORD WaitForSingleObject(HANDLE hHandle, DWORD dwMilliseconds);
extern "C" BOOL GetExitCodeProcess(HANDLE hProcess, DWORD* lpExitCode);
extern "C" BOOL TerminateProcess(HANDLE hProcess, UINT uExitCode);
extern "C" BOOL WriteFile(HANDLE hFile, const void* lpBuffer, DWORD nNumberOfBytesToWrite, DWORD* lpNumberOfBytesWritten, void* lpOverlapped);
