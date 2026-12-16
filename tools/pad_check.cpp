// Asks for each control of a pad by name and reports which one the game got.
//
//   tools/pad_check.sh [seconds]    builds and starts this check, which waits 15 seconds for each control by default
//
// It reads the pad through the DirectInput code of fpadio, the pad module of the game, and starts no game. The game
// reads an Xbox pad through XInput, and this check reads it through DirectInput. It prints PASS or FAIL for each
// control, and it ends with 0 when every control passed.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>

#include "fang.h"
#include "fmath.h"
#include "fpadio.h"
#include "fres.h"

#define _PRESSED			0.6f
#define _RELEASED			0.3f
#define _STABLE_READS		10
#define _READ_EVERY_MS		10
#define _REST_SECONDS		5

typedef struct {
	FPadio_InputID_e eInput;
	f32 fSign;
	cchar *pszName;
	cchar *pszAsk;
} _Control_t;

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
	{ FPADIO_INPUT_XB_DBUTTON_STICK_LEFT,  +1.0f, "left stick press",  "press the left stick down (the game has no action for it)" },
	{ FPADIO_INPUT_XB_DBUTTON_STICK_RIGHT, +1.0f, "right stick press", "press the right stick down: melee" },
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
	vprintf( pszFormat, Args );
}

// The newest value of each input, from the pad that moves it the most.
static void _ReadPads( f32 *pafValues )
{
	FPadio_Sample_t **papaoSamples;
	u32 uSamples, uPad, uInput;

	do {
		Sleep( _READ_EVERY_MS );
		fpadio_GetSamples( &uSamples, &papaoSamples );
	} while( 0 == uSamples );

	fang_MemZero( pafValues, sizeof( f32 ) * FPADIO_MAX_INPUTS );
	for( uPad = 0; uPad < FPADIO_MAX_DEVICES; ++uPad )
	{
		const FPadio_Sample_t *poSample = &( papaoSamples[ uPad ][ uSamples - 1 ] );

		for( uInput = 0; poSample->bValid && ( uInput < FPADIO_MAX_INPUTS ); ++uInput )
		{
			if( fabsf( poSample->afInputValues[ uInput ] ) > fabsf( pafValues[ uInput ] ) )
			{
				pafValues[ uInput ] = poSample->afInputValues[ uInput ];
			}
		}
	}
}

static f32 _Largest( const f32 *pafValues )
{
	f32 fLargest = 0.0f;

	for( u32 uInput = 0; uInput < FPADIO_MAX_INPUTS; ++uInput )
	{
		fLargest = FMATH_MAX( fLargest, fabsf( pafValues[ uInput ] ) );
	}
	return fLargest;
}

static BOOL _WaitForRest( f32 *pafValues )
{
	DWORD uStart = GetTickCount();

	do {
		_ReadPads( pafValues );
		if( _Largest( pafValues ) < _RELEASED )
		{
			return TRUE;
		}
	} while( ( GetTickCount() - uStart ) < ( _REST_SECONDS * 1000 ) );
	return FALSE;
}

// Waits until the same press has been there for some reads, because a stick or a trigger takes time to arrive.
static BOOL _WaitForPress( f32 *pafValues, u32 uSeconds )
{
	DWORD uStart = GetTickCount();
	u32 uReads = 0;

	while( ( uReads < _STABLE_READS ) && ( ( GetTickCount() - uStart ) < ( uSeconds * 1000 ) ) )
	{
		_ReadPads( pafValues );
		uReads = ( _Largest( pafValues ) > _PRESSED ) ? ( uReads + 1 ) : 0;
	}
	return uReads >= _STABLE_READS;
}

static void _PrintPressed( const f32 *pafValues )
{
	cchar *pszBefore = "";
	u32 uInput, uControl;

	for( uInput = 0; uInput < FPADIO_MAX_INPUTS; ++uInput )
	{
		if( fabsf( pafValues[ uInput ] ) <= _PRESSED )
		{
			continue;
		}
		for( uControl = 0; uControl < _CONTROL_COUNT; ++uControl )
		{
			if( ( _aoControls[ uControl ].eInput == (FPadio_InputID_e)( uInput + 1 ) ) && ( ( _aoControls[ uControl ].fSign * pafValues[ uInput ] ) > 0.0f ) )
			{
				break;
			}
		}
		printf( "%s%s", pszBefore, ( uControl < _CONTROL_COUNT ) ? _aoControls[ uControl ].pszName : "an input that the game does not use" );
		pszBefore = " + ";
	}
}

static BOOL _CheckControl( const _Control_t *poControl, u32 uSeconds )
{
	f32 afValues[ FPADIO_MAX_INPUTS ];
	u32 uInput, uPressed = 0;

	printf( ">>> %s: %s\n", poControl->pszName, poControl->pszAsk );
	if( !_WaitForPress( afValues, uSeconds ) )
	{
		printf( "FAIL %s: nothing arrived in %u s\n", poControl->pszName, uSeconds );
		return FALSE;
	}

	for( uInput = 0; uInput < FPADIO_MAX_INPUTS; ++uInput )
	{
		uPressed += ( fabsf( afValues[ uInput ] ) > _PRESSED );
	}
	if( ( 1 == uPressed ) && ( ( poControl->fSign * afValues[ poControl->eInput - 1 ] ) > _PRESSED ) )
	{
		printf( "PASS %s\n", poControl->pszName );
	}
	else
	{
		printf( "FAIL %s: it arrived as ", poControl->pszName );
		_PrintPressed( afValues );
		printf( "\n" );
		uPressed = 0;
	}

	if( !_WaitForRest( afValues ) )
	{
		printf( "     still pressed after %d s: ", _REST_SECONDS );
		_PrintPressed( afValues );
		printf( "\n" );
	}
	return 0 != uPressed;
}

int main( int nArgs, char **apszArgs )
{
	FPadio_Init_t oInit;
	f32 afValues[ FPADIO_MAX_INPUTS ];
	u32 uControl, uPassed = 0, uSeconds = ( nArgs > 1 ) ? (u32)atoi( apszArgs[ 1 ] ) : 15;

	setvbuf( stdout, NULL, _IONBF, 0 );
	_putenv( "MA_NO_XINPUT=1" );

	fang_Init();
	Fang_ConfigDefs.pFang_FcnPrintf = _Printf;
	if( !fres_ModuleStartup() || !fmath_ModuleStartup() || !fpadio_ModuleStartup() )
	{
		printf( "FAIL: the pad module does not start\n" );
		return 1;
	}

	// DirectInput needs a window of this program. It is never shown.
	fang_MemZero( &oInit, sizeof( oInit ) );
	oInit.DX8ONLY_ohInstance = (u32)GetModuleHandle( NULL );
	oInit.DX8ONLY_ohWnd = (u32)CreateWindowA( "STATIC", "pad check", WS_OVERLAPPED, 0, 0, 1, 1, NULL, NULL, GetModuleHandle( NULL ), NULL );
	if( FPADIO_NO_ERROR != fpadio_Install( &oInit ) )
	{
		printf( "FAIL: the pad module finds no input\n" );
		return 1;
	}

	if( !_WaitForRest( afValues ) )
	{
		printf( "FAIL at rest: with no hand on the pad, the game reads " );
		_PrintPressed( afValues );
		printf( "\n" );
	}
	for( uControl = 0; uControl < _CONTROL_COUNT; ++uControl )
	{
		uPassed += _CheckControl( &( _aoControls[ uControl ] ), uSeconds );
	}

	printf( "%s: %u of %u controls arrive at the right place\n", ( _CONTROL_COUNT == uPassed ) ? "PASS" : "FAIL", uPassed, (u32)_CONTROL_COUNT );
	fpadio_Uninstall();
	return ( _CONTROL_COUNT == uPassed ) ? 0 : 1;
}
