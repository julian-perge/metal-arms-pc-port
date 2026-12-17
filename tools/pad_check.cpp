// Asks for each control of a pad by name and reports which one the game got.
//
//   tools/pad_check.sh [seconds]    builds and starts this check, which waits 15 seconds for each control by default
//
// It reads the pad through the DirectInput code of fpadio, the pad module of the game, and starts no game. The game
// reads an Xbox pad through XInput, and this check reads it through DirectInput. DirectInput gets the input of an Xbox
// One pad only in the program that has the focus, so the questions are in a window, and the time stands still while
// another window is in front. It ends with 0 when every control passed.
//
// tools/check_pads.py runs it with a stand-in dinput8.dll, which also says if there is a focus. Then no window opens.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <tlhelp32.h>

#include "fang.h"
#include "fmath.h"
#include "fpadio.h"
#include "fres.h"

#define _PRESSED			0.6f
#define _RELEASED			0.3f
#define _STABLE_READS		10
#define _READ_EVERY_MS		10
#define _REST_SECONDS		5
#define _RESULT_SECONDS		5
#define _DEVICE_SETTLE_MS	1000
#define _PAD_LINE			"[ma] fpadio: port "

typedef struct {
	FPadio_InputID_e eInput;
	f32 fSign;
	cchar *pszName;
	cchar *pszAsk;
} _Control_t;

typedef struct {
	u32 uLeftMs;
	DWORD uLast;
} _Clock_t;

static const _Control_t _aoControls[] = {
	{ FPADIO_INPUT_CROSS_BOTTOM,           +1.0f, "A",                 "press the bottom face button (Xbox A, PlayStation cross, Switch B): jump" },
	{ FPADIO_INPUT_CROSS_RIGHT,            +1.0f, "B",                 "press the right face button (Xbox B, PlayStation circle, Switch A): next primary weapon" },
	{ FPADIO_INPUT_CROSS_LEFT,             +1.0f, "X",                 "press the left face button (Xbox X, PlayStation square, Switch Y): next secondary weapon" },
	{ FPADIO_INPUT_CROSS_TOP,              +1.0f, "Y",                 "press the top face button (Xbox Y, PlayStation triangle, Switch X): action" },
	{ FPADIO_INPUT_XB_ABUTTON_WHITE,       +1.0f, "left shoulder",     "press the left shoulder button (LB, L1, L)" },
	{ FPADIO_INPUT_XB_ABUTTON_BLACK,       +1.0f, "right shoulder",    "press the right shoulder button (RB, R1, R)" },
	{ FPADIO_INPUT_TRIGGER_LEFT,           +1.0f, "left trigger",      "pull the left trigger all the way (LT, L2, ZL): fire the secondary weapon" },
	{ FPADIO_INPUT_TRIGGER_RIGHT,          +1.0f, "right trigger",     "pull the right trigger all the way (RT, R2, ZR): fire the primary weapon" },
	{ FPADIO_INPUT_XB_DBUTTON_BACK,        +1.0f, "Back",              "press the small left button in the middle (Back, View, Share, Create, minus)" },
	{ FPADIO_INPUT_START,                  +1.0f, "Start",             "press the small right button in the middle (Start, Menu, Options, plus): pause" },
	{ FPADIO_INPUT_XB_DBUTTON_STICK_LEFT,  +1.0f, "left stick click",  "click the left stick in (LS, L3), the game has no action for it" },
	{ FPADIO_INPUT_XB_DBUTTON_STICK_RIGHT, +1.0f, "right stick click", "click the right stick in (RS, R3): melee" },
	{ FPADIO_INPUT_STICK_LEFT_Y,           +1.0f, "left stick up",     "push the left stick up: walk forward" },
	{ FPADIO_INPUT_STICK_LEFT_Y,           -1.0f, "left stick down",   "push the left stick down: walk back" },
	{ FPADIO_INPUT_STICK_LEFT_X,           -1.0f, "left stick left",   "push the left stick to the left" },
	{ FPADIO_INPUT_STICK_LEFT_X,           +1.0f, "left stick right",  "push the left stick to the right" },
	{ FPADIO_INPUT_STICK_RIGHT_Y,          +1.0f, "right stick up",    "push the right stick up: look up" },
	{ FPADIO_INPUT_STICK_RIGHT_Y,          -1.0f, "right stick down",  "push the right stick down: look down" },
	{ FPADIO_INPUT_STICK_RIGHT_X,          -1.0f, "right stick left",  "push the right stick to the left" },
	{ FPADIO_INPUT_STICK_RIGHT_X,          +1.0f, "right stick right", "push the right stick to the right" },
	{ FPADIO_INPUT_DPAD_Y,                 +1.0f, "d-pad up",          "press the d-pad up" },
	{ FPADIO_INPUT_DPAD_Y,                 -1.0f, "d-pad down",        "press the d-pad down" },
	{ FPADIO_INPUT_DPAD_X,                 -1.0f, "d-pad left",        "press the d-pad to the left" },
	{ FPADIO_INPUT_DPAD_X,                 +1.0f, "d-pad right",       "press the d-pad to the right" },
};

#define _CONTROL_COUNT		( sizeof( _aoControls ) / sizeof( _aoControls[ 0 ] ) )

static FPadio_Init_t _oInit;
static FResFrame_t _oPadFrame;
static char _aszPads[ FPADIO_MAX_DEVICES ][ 256 ];			// what the pad module says about the pad on each port
static f32 _aafValues[ FPADIO_MAX_DEVICES ][ FPADIO_MAX_INPUTS ];
static BOOL _abValid[ FPADIO_MAX_DEVICES ];

static HWND _hWnd;
static char _szPad[ 256 ], _szHead[ 64 ], _szAsk[ 256 ], _szNote[ 128 ];
static u32 _uSecondsLeft;
static BOOL _bPaused, _bRestFailed;
static u32 _uReports;		// what the pads sent to Windows since the start of the clock, also when DirectInput is silent
static DWORD _uDevicesChanged;
static BOOL (*_pfnStandinFocus)( void );

// These take the place of the functions of the video module, which needs a game window. Without the focus the keyboard
// does nothing, so only the pad counts.
BOOL fdx8vid_HaveFocus( void )
{
	return FALSE;
}

LONG fdx8vid_ConsumeMouseWheel( void )
{
	return 0;
}

// compat/mfc.cpp calls this function of App/ma/win/main_win.cpp.
extern "C" void ma_win_Trace( const char *pszFormat, ... )
{
}

static void _Printf( cchar *pszFormat, va_list Args )
{
	char szLine[ 512 ];
	u32 uPort;

	_vsnprintf( szLine, sizeof( szLine ) - 1, pszFormat, Args );
	szLine[ sizeof( szLine ) - 1 ] = 0;
	if( !strncmp( szLine, _PAD_LINE, strlen( _PAD_LINE ) ) )
	{
		uPort = (u32)atoi( szLine + strlen( _PAD_LINE ) );
		strncpy( _aszPads[ uPort ], strchr( szLine + strlen( _PAD_LINE ), ' ' ) + 1, sizeof( _aszPads[ uPort ] ) - 1 );
		_aszPads[ uPort ][ strcspn( _aszPads[ uPort ], "\n" ) ] = 0;
	}
	else if( strncmp( szLine, "[ma] fpadio: ", 13 ) )
	{
		printf( "%s", szLine );
	}
}

//// The window.
//
static int _Draw( HDC hDC, RECT oClient, int nTop, int nHeight, cchar *pszText )
{
	HFONT hFont = CreateFontA( -nHeight, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI" );
	HGDIOBJ hOld = SelectObject( hDC, hFont );
	RECT oText = { oClient.left + 24, nTop, oClient.right - 24, oClient.bottom };

	nTop += DrawTextA( hDC, pszText, -1, &oText, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX );
	SelectObject( hDC, hOld );
	DeleteObject( hFont );
	return nTop;
}

static LRESULT CALLBACK _WindowProc( HWND hWnd, UINT uMessage, WPARAM wParam, LPARAM lParam )
{
	switch( uMessage )
	{
		case WM_DEVICECHANGE:
			_uDevicesChanged = GetTickCount();
			return TRUE;

		case WM_INPUT:
			_uReports += !_bPaused;
			break;

		case WM_CLOSE:
			printf( "STOPPED: the window was closed\n" );
			exit( 2 );

		case WM_PAINT:
		{
			PAINTSTRUCT oPaint;
			RECT oClient;
			HDC hDC = BeginPaint( hWnd, &oPaint );
			HBRUSH hBrush = CreateSolidBrush( _bPaused ? RGB( 150, 80, 0 ) : RGB( 16, 32, 64 ) );
			char szNote[ sizeof( _szNote ) + 16 ];
			int nTop;

			GetClientRect( hWnd, &oClient );
			FillRect( hDC, &oClient, hBrush );
			DeleteObject( hBrush );
			SetBkMode( hDC, TRANSPARENT );
			SetTextColor( hDC, RGB( 255, 255, 255 ) );
			nTop = _Draw( hDC, oClient, 16, 20, _szPad );
			nTop = _Draw( hDC, oClient, nTop + 20, 76, _bPaused ? "PAUSED" : _szHead );
			_Draw( hDC, oClient, nTop + 8, 32, _bPaused ? "Click this window to go on. The pad counts only while this window is in front." : _szAsk );
			sprintf( szNote, _uSecondsLeft ? "%s    %u s" : "%s", _szNote, _uSecondsLeft );
			_Draw( hDC, oClient, oClient.bottom - 44, 24, szNote );
			EndPaint( hWnd, &oPaint );
			return 0;
		}
	}
	return DefWindowProcA( hWnd, uMessage, wParam, lParam );
}

static void _OpenWindow( void )
{
	WNDCLASSA oClass;
	RECT oWork, oSize = { 0, 0, 900, 400 };
	DWORD uStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;

	fang_MemZero( &oClass, sizeof( oClass ) );
	oClass.lpfnWndProc = _WindowProc;
	oClass.hInstance = GetModuleHandle( NULL );
	oClass.hCursor = LoadCursor( NULL, IDC_ARROW );
	oClass.lpszClassName = "ma_pad_check";
	RegisterClassA( &oClass );

	AdjustWindowRect( &oSize, uStyle, FALSE );
	SystemParametersInfoA( SPI_GETWORKAREA, 0, &oWork, 0 );
	_hWnd = CreateWindowExA( WS_EX_TOPMOST, oClass.lpszClassName, "Metal Arms pad check", uStyle,
		( oWork.left + oWork.right - oSize.right + oSize.left ) / 2, ( oWork.top + oWork.bottom - oSize.bottom + oSize.top ) / 2,
		oSize.right - oSize.left, oSize.bottom - oSize.top, NULL, NULL, oClass.hInstance, NULL );
	if( !_pfnStandinFocus )
	{
		// Usage page 1 has the joysticks (4) and the game pads (5).
		RAWINPUTDEVICE aoPads[] = { { 1, 4, RIDEV_INPUTSINK, _hWnd }, { 1, 5, RIDEV_INPUTSINK, _hWnd } };

		RegisterRawInputDevices( aoPads, 2, sizeof( aoPads[ 0 ] ) );
		ShowWindow( _hWnd, SW_SHOWNORMAL );
		SetForegroundWindow( _hWnd );
	}
}

static void _Show( cchar *pszHead, cchar *pszAsk )
{
	strncpy( _szHead, pszHead, sizeof( _szHead ) - 1 );
	strncpy( _szAsk, pszAsk, sizeof( _szAsk ) - 1 );
	InvalidateRect( _hWnd, NULL, FALSE );
}

static void _PumpMessages( void )
{
	MSG oMessage;

	while( PeekMessage( &oMessage, NULL, 0, 0, PM_REMOVE ) )
	{
		DispatchMessage( &oMessage );
	}
}

//// The pads.
//
static u32 _FindPads( void )
{
	char aszBefore[ FPADIO_MAX_DEVICES ][ sizeof( _aszPads[ 0 ] ) ];
	u32 uPort, uPads = 0;
	static BOOL _bFirst = TRUE;

	if( fpadio_IsInstalled() )
	{
		fpadio_Uninstall();
		fres_ReleaseFrame( _oPadFrame );
	}
	memcpy( aszBefore, _aszPads, sizeof( _aszPads ) );
	memset( _aszPads, 0, sizeof( _aszPads ) );
	_oPadFrame = fres_GetFrame();
	if( FPADIO_NO_ERROR != fpadio_Install( &_oInit ) )
	{
		printf( "FAIL: the pad module does not start\n" );
		exit( 1 );
	}

	for( uPort = 0; uPort < FPADIO_MAX_DEVICES; ++uPort )
	{
		uPads += ( 0 != _aszPads[ uPort ][ 0 ] );
	}
	if( _bFirst || memcmp( aszBefore, _aszPads, sizeof( _aszPads ) ) )
	{
		printf( "%u pad(s) found\n", uPads );
		for( uPort = 0; uPort < FPADIO_MAX_DEVICES; ++uPort )
		{
			if( _aszPads[ uPort ][ 0 ] )
			{
				printf( "  pad %u: %s\n", uPort + 1, _aszPads[ uPort ] );
			}
		}
	}
	_bFirst = FALSE;
	return uPads;
}

static void _ReadPads( void )
{
	FPadio_Sample_t **papaoSamples;
	u32 uSamples, uPort;

	do {
		Sleep( _READ_EVERY_MS );
		fpadio_GetSamples( &uSamples, &papaoSamples );
	} while( 0 == uSamples );

	for( uPort = 0; uPort < FPADIO_MAX_DEVICES; ++uPort )
	{
		const FPadio_Sample_t *poSample = &( papaoSamples[ uPort ][ uSamples - 1 ] );

		_abValid[ uPort ] = poSample->bValid;
		memcpy( _aafValues[ uPort ], poSample->afInputValues, sizeof( _aafValues[ uPort ] ) );
		if( !poSample->bValid || _bPaused )
		{
			memset( _aafValues[ uPort ], 0, sizeof( _aafValues[ uPort ] ) );
		}
	}
}

//// Waiting.
//
static void _StartClock( _Clock_t *poClock, u32 uSeconds )
{
	poClock->uLeftMs = uSeconds * 1000;
	poClock->uLast = GetTickCount();
	_uReports = 0;
}

// One step of a wait. FALSE means that the time is over. Without the focus the time stands still and no input counts.
static BOOL _Wait( _Clock_t *poClock )
{
	BOOL bFocus;
	DWORD uNow, uStepMs;

	_PumpMessages();
	bFocus = _pfnStandinFocus ? _pfnStandinFocus() : ( GetForegroundWindow() == _hWnd );
	if( bFocus == _bPaused )
	{
		_bPaused = !bFocus;
		printf( _bPaused ? "PAUSED: the pad check window is not in front. Click it to go on.\n" : "GO ON: the pad check window is in front.\n" );
		InvalidateRect( _hWnd, NULL, FALSE );
	}
	_ReadPads();

	uNow = GetTickCount();
	uStepMs = uNow - poClock->uLast;
	poClock->uLast = uNow;
	if( _bPaused )
	{
		return TRUE;
	}
	if( poClock->uLeftMs <= uStepMs )
	{
		return FALSE;
	}
	poClock->uLeftMs -= uStepMs;
	if( _uSecondsLeft != ( poClock->uLeftMs / 1000 ) )
	{
		_uSecondsLeft = poClock->uLeftMs / 1000;
		InvalidateRect( _hWnd, NULL, FALSE );
	}
	return TRUE;
}

static f32 _Largest( u32 uPort )
{
	f32 fLargest = 0.0f;

	for( u32 uInput = 0; uInput < FPADIO_MAX_INPUTS; ++uInput )
	{
		fLargest = FMATH_MAX( fLargest, fabsf( _aafValues[ uPort ][ uInput ] ) );
	}
	return fLargest;
}

static BOOL _IsTrigger( u32 uInput )
{
	return ( ( FPADIO_INPUT_TRIGGER_LEFT - 1 ) == uInput ) || ( ( FPADIO_INPUT_TRIGGER_RIGHT - 1 ) == uInput );
}

static void _PrintInput( u32 uInput, f32 fValue )
{
	for( u32 uControl = 0; uControl < _CONTROL_COUNT; ++uControl )
	{
		if( ( _aoControls[ uControl ].eInput == (FPadio_InputID_e)( uInput + 1 ) ) &&
			( _IsTrigger( uInput ) || ( ( _aoControls[ uControl ].fSign * fValue ) > 0.0f ) ) )
		{
			printf( "%s", _aoControls[ uControl ].pszName );
			return;
		}
	}
	printf( "an input that the game does not use" );
}

static BOOL _WaitForRelease( u32 uPort )
{
	_Clock_t oClock;

	_StartClock( &oClock, _REST_SECONDS );
	while( _Wait( &oClock ) )
	{
		if( !_bPaused && ( _Largest( uPort ) < _RELEASED ) )
		{
			return TRUE;
		}
	}
	return FALSE;
}

// The game fires at any trigger value that is not 0, so a trigger has to rest at exactly 0.
static void _CheckRest( u32 uPort )
{
	_Clock_t oClock;
	u32 uInput;
	BOOL bRest = FALSE;

	_StartClock( &oClock, _REST_SECONDS );
	while( !bRest && _Wait( &oClock ) )
	{
		bRest = !_bPaused && ( _Largest( uPort ) < _RELEASED ) &&
			( 0.0f == _aafValues[ uPort ][ FPADIO_INPUT_TRIGGER_LEFT - 1 ] ) && ( 0.0f == _aafValues[ uPort ][ FPADIO_INPUT_TRIGGER_RIGHT - 1 ] );
	}
	if( bRest )
	{
		return;
	}

	_bRestFailed = TRUE;
	printf( "FAIL at rest: with no hand on pad %u, the game reads", uPort + 1 );
	for( uInput = 0; uInput < FPADIO_MAX_INPUTS; ++uInput )
	{
		f32 fValue = _aafValues[ uPort ][ uInput ];

		if( ( fabsf( fValue ) >= _RELEASED ) || ( _IsTrigger( uInput ) && ( 0.0f != fValue ) ) )
		{
			printf( " [" );
			_PrintInput( uInput, fValue );
			printf( " %.2g]", fValue );
		}
	}
	printf( "\n" );
}

// Finds the pads and checks them at rest.
static u32 _MeetPads( void )
{
	u32 uPads = _FindPads(), uPort;

	sprintf( _szPad, "%u pad(s) found", uPads );
	for( uPort = 0; uPort < FPADIO_MAX_DEVICES; ++uPort )
	{
		if( ( 1 == uPads ) && _aszPads[ uPort ][ 0 ] )
		{
			strcpy( _szPad, _aszPads[ uPort ] );
		}
	}
	if( !uPads )
	{
		_Show( "no pad found", "Connect your pad with a cable, or turn it on." );
		printf( ">>> NO PAD FOUND: connect your pad with a cable, or turn it on\n" );
		return 0;
	}
	_Show( "hands off", "Let go of the pad for a moment." );
	for( uPort = 0; uPort < FPADIO_MAX_DEVICES; ++uPort )
	{
		if( _aszPads[ uPort ][ 0 ] )
		{
			_CheckRest( uPort );
		}
	}
	_Show( "any button", "Press a button on the pad that you want to check." );
	printf( ">>> any button: press a button on the pad that you want to check\n" );
	return uPads;
}

// Takes the pad that answers first. It looks for pads again when Windows reports a new device.
static s32 _ChoosePad( u32 uSeconds )
{
	f32 aafRest[ FPADIO_MAX_DEVICES ][ FPADIO_MAX_INPUTS ];
	u32 uPads = _MeetPads(), uPort, uInput;
	_Clock_t oClock;

	memcpy( aafRest, _aafValues, sizeof( aafRest ) );
	_StartClock( &oClock, uSeconds );
	while( _Wait( &oClock ) )
	{
		if( _uDevicesChanged && ( ( GetTickCount() - _uDevicesChanged ) > _DEVICE_SETTLE_MS ) )
		{
			_uDevicesChanged = 0;
			uPads = _MeetPads();
			memcpy( aafRest, _aafValues, sizeof( aafRest ) );
			oClock.uLast = GetTickCount();
		}
		for( uPort = 0; !_bPaused && ( uPort < FPADIO_MAX_DEVICES ); ++uPort )
		{
			for( uInput = 0; _aszPads[ uPort ][ 0 ] && ( uInput < FPADIO_MAX_INPUTS ); ++uInput )
			{
				if( fabsf( _aafValues[ uPort ][ uInput ] - aafRest[ uPort ][ uInput ] ) > _PRESSED )
				{
					printf( "CHECKING pad %u: %s\n", uPort + 1, _aszPads[ uPort ] );
					strcpy( _szPad, _aszPads[ uPort ] );
					return (s32)uPort;
				}
			}
		}
	}

	if( uPads )
	{
		printf( "FAIL: NOTHING ARRIVED from %u pad(s) in %u s, and Windows got %u reports from them\n", uPads, uSeconds, _uReports );
	}
	else
	{
		printf( "FAIL: NO PAD FOUND in %u s\n", uSeconds );
	}
	return -1;
}

//// The questions.
//
static void _PrintPressed( const f32 *pafValues )
{
	cchar *pszBefore = "";

	for( u32 uInput = 0; uInput < FPADIO_MAX_INPUTS; ++uInput )
	{
		if( fabsf( pafValues[ uInput ] ) > _PRESSED )
		{
			printf( "%s", pszBefore );
			_PrintInput( uInput, pafValues[ uInput ] );
			pszBefore = " + ";
		}
	}
	printf( "\n" );
}

static BOOL _CheckControl( u32 uPort, const _Control_t *poControl, u32 uSeconds )
{
	const f32 *pafValues = _aafValues[ uPort ];
	u32 uInput, uReads = 0, uPressed = 0;
	BOOL bPassed = FALSE, bTime;
	_Clock_t oClock;

	printf( ">>> %s: %s\n", poControl->pszName, poControl->pszAsk );
	_Show( poControl->pszName, poControl->pszAsk );

	// The same press has to be there for some reads, because a stick or a trigger takes time to arrive.
	_StartClock( &oClock, uSeconds );
	do {
		bTime = _Wait( &oClock );
		uReads = ( _Largest( uPort ) > _PRESSED ) ? ( uReads + 1 ) : 0;
	} while( bTime && _abValid[ uPort ] && ( uReads < _STABLE_READS ) );

	if( uReads < _STABLE_READS )
	{
		if( _abValid[ uPort ] )
		{
			printf( "FAIL %s: NOTHING ARRIVED in %u s, and Windows got %u reports from the pads\n", poControl->pszName, uSeconds, _uReports );
		}
		else
		{
			printf( "FAIL %s: THE PAD IS GONE\n", poControl->pszName );
		}
		return FALSE;
	}

	for( uInput = 0; uInput < FPADIO_MAX_INPUTS; ++uInput )
	{
		uPressed += ( fabsf( pafValues[ uInput ] ) > _PRESSED );
	}
	bPassed = ( 1 == uPressed ) && ( ( poControl->fSign * pafValues[ poControl->eInput - 1 ] ) > _PRESSED );
	if( bPassed )
	{
		printf( "PASS %s\n", poControl->pszName );
	}
	else
	{
		printf( "FAIL %s: WRONG BUTTON, it arrived as ", poControl->pszName );
		_PrintPressed( pafValues );
	}

	_Show( bPassed ? "right" : "wrong button", "Let go of everything." );
	if( !_WaitForRelease( uPort ) )
	{
		printf( "     still pressed after %d s: ", _REST_SECONDS );
		_PrintPressed( pafValues );
	}
	return bPassed;
}

static void _WaitForGames( void )
{
	DWORD uProcess, uTold = 0;

	for( ;; )
	{
		PROCESSENTRY32 oEntry;
		HANDLE hList = CreateToolhelp32Snapshot( TH32CS_SNAPPROCESS, 0 );
		BOOL bMore;

		uProcess = 0;
		oEntry.dwSize = sizeof( oEntry );
		for( bMore = Process32First( hList, &oEntry ); bMore && !uProcess; bMore = Process32Next( hList, &oEntry ) )
		{
			uProcess = _stricmp( oEntry.szExeFile, "ma_win.exe" ) ? 0 : oEntry.th32ProcessID;
		}
		CloseHandle( hList );
		if( !uProcess )
		{
			return;
		}
		if( uProcess != uTold )
		{
			printf( "WAITING: Metal Arms runs (ma_win.exe, process %lu) and takes the focus. This check starts when it has ended.\n", uProcess );
			uTold = uProcess;
		}
		Sleep( 500 );
	}
}

int main( int nArgs, char **apszArgs )
{
	u32 uControl, uPassed = 0, uSeconds = ( nArgs > 1 ) ? (u32)atoi( apszArgs[ 1 ] ) : 15;
	DWORD uEnd;
	s32 nPort;

	setvbuf( stdout, NULL, _IONBF, 0 );
	_putenv( "MA_NO_XINPUT=1" );
	_pfnStandinFocus = (BOOL (*)( void ))GetProcAddress( GetModuleHandleA( "dinput8.dll" ), "StandinFocus" );
	if( !_pfnStandinFocus )
	{
		_WaitForGames();
	}

	fang_Init();
	Fang_ConfigDefs.pFang_FcnPrintf = _Printf;
	if( !fres_ModuleStartup() || !fmath_ModuleStartup() || !fpadio_ModuleStartup() )
	{
		printf( "FAIL: the pad module does not start\n" );
		return 1;
	}

	_OpenWindow();
	_oInit.DX8ONLY_ohInstance = (u32)GetModuleHandle( NULL );
	_oInit.DX8ONLY_ohWnd = (u32)_hWnd;

	nPort = _ChoosePad( uSeconds * 4 );
	if( nPort >= 0 )
	{
		_Show( "good", "Let go of everything." );
		if( !_bRestFailed )
		{
			_CheckRest( nPort );
		}
		for( uControl = 0; uControl < _CONTROL_COUNT; ++uControl )
		{
			sprintf( _szNote, "%u of %u, %u right so far", uControl + 1, (u32)_CONTROL_COUNT, uPassed );
			uPassed += _CheckControl( nPort, &( _aoControls[ uControl ] ), uSeconds );
		}
		printf( "%s: %u of %u controls arrive at the right place%s\n", ( ( _CONTROL_COUNT == uPassed ) && !_bRestFailed ) ? "PASS" : "FAIL", uPassed, (u32)_CONTROL_COUNT,
			_bRestFailed ? ", but a pad is not at rest by itself" : "" );
	}

	if( !_pfnStandinFocus )
	{
		_bPaused = FALSE;
		_uSecondsLeft = 0;
		sprintf( _szNote, "%u of %u controls are right", uPassed, (u32)_CONTROL_COUNT );
		_Show( "done", "The console has the details. This window closes by itself." );
		for( uEnd = GetTickCount(); ( GetTickCount() - uEnd ) < ( _RESULT_SECONDS * 1000 ); Sleep( 20 ) )
		{
			_PumpMessages();
		}
	}
	DestroyWindow( _hWnd );
	fpadio_Uninstall();
	return ( ( _CONTROL_COUNT == uPassed ) && !_bRestFailed ) ? 0 : 1;
}
