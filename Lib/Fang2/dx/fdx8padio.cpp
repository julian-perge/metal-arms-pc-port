//////////////////////////////////////////////////////////////////////////////////////
// fdx8padio.cpp - 
//
// Author: Albert Yale
//////////////////////////////////////////////////////////////////////////////////////
// THIS CODE IS PROPRIETARY PROPERTY OF SWINGIN' APE STUDIOS, INC.
// Copyright (c) 2001
//
// The contents of this file may not be disclosed to third
// parties, copied or duplicated in any form, in whole or in part,
// without the prior written permission of Swingin' Ape Studios, Inc.
//////////////////////////////////////////////////////////////////////////////////////
// Modification History:
//
// Date     Who         Description
// -------- ----------  --------------------------------------------------------------
// 11/16/01 ayale       Created.
//////////////////////////////////////////////////////////////////////////////////////

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

#include <stdio.h>
#include "mfc.h"    // stale MFC include; this file uses nothing from MFC
#include <dinput.h>

#include "fang.h"
#include "fdx8.h"
#include "fdx8vid.h"	// fdx8vid_HaveFocus -- keyboard synth focus gate
#include "fmath.h"
#include "fres.h"
#include "fclib.h"
#include "fpadio.h"
#include "fpadstick.h"
#include "fdx8padmap.h"



#define _AXIS_RANGE_MAX						1000
#define _OO_AXIS_RANGE_MAX					( 1.0f / ( (f32)( _AXIS_RANGE_MAX ) ) )

#define _SLOWEST_SAMPLING_RATE_SUPPORTED	10
// 250Hz = Xbox USB report rate. The stock 90Hz clamp (from the GC-era
// fpadio) left every pad sample up to 11ms stale before the double-buffer
// swap even ran; on Wine/XInput that compounds into visible aim lag vs
// the raw-input mouse path. Raise the ceiling so the config default
// (125) and any override can actually reach USB rate.
#define _FASTEST_SAMPLING_RATE_SUPPORTED	250

#define _DEADZONE_STICKS					0.2f
#define _OO_ONE_MINUS_DEADZONE				( 1.0f / ( 1.0f - _DEADZONE_STICKS ) )


typedef struct {
	BOOL bEnumerated, bAcquired;
	LPDIRECTINPUTDEVICE8 poDIDevice;

	// Input modernization phase 3 (decisions D4/D5): a slot can be filled by
	// an XInput controller instead of a DirectInput device, and slot 0 can
	// additionally merge the keyboard synth so kb+mouse always co-sources
	// port 0 (live kb<->pad swap with no mode change).
	BOOL bXInput;
	u32 uXInputSlot;
	BOOL bSynthMerged;

	FPadio_DeviceInfo_t oInfo;

	u32 uAxis, uButtons;

	u8 auAxesOffset[ 8 ]; // Can't have more than 8 axes.

	u8 auPadInputs[ PADMAP_CONTROLS ]; // As in fdx8padmap.h, but each axis is its place in DIJOYSTATE2.
	// Bit n: axis n has left the exact middle. DirectInput puts each axis there until the first report of the pad, and a
	// trigger that uses the whole axis would read as half pulled.
	u32 uAxesMoved;

	FPadStick_t oRightStick;
} _Device_t;

typedef struct {
	u32 uCurrentDeviceIndex, uAxisIndex;
} _EnumAxesCallbackParam_t;

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

// Module.
static BOOL _bModuleStarted = FALSE;
static BOOL _bModuleInstalled = FALSE;

// Devices.
static _Device_t _aoDevices[ FPADIO_MAX_DEVICES ];

// Input Emulation.
static u32 _auInputEmulationPlatform[ FPADIO_MAX_DEVICES ], _auInputEmulationMap[ FPADIO_MAX_INPUTS ];

// Handles.
static LPDIRECTINPUT8 _pDInput;

//// XInput (input modernization phase 3, decision D4).
//
// Controllers are read through XInput rather than DirectInput: Xbox pads have
// a fixed layout, so translation is exact, and Wine exposes Xbox controllers
// through the same DLLs. Loaded at runtime (no import library, no xinput.h
// dependency) -- the few types and masks needed are declared here with the
// values every Windows/Wine version has shipped since Vista.
//
typedef struct {
	WORD wButtons;
	BYTE bLeftTrigger;
	BYTE bRightTrigger;
	SHORT sThumbLX;
	SHORT sThumbLY;
	SHORT sThumbRX;
	SHORT sThumbRY;
} _XInputGamepad_t;

typedef struct {
	DWORD dwPacketNumber;
	_XInputGamepad_t Gamepad;
} _XInputState_t;

typedef struct {
	WORD wLeftMotorSpeed;
	WORD wRightMotorSpeed;
} _XInputVibration_t;

typedef DWORD (WINAPI *_PFN_XInputGetState)( DWORD dwUserIndex, _XInputState_t *pState );
typedef DWORD (WINAPI *_PFN_XInputSetState)( DWORD dwUserIndex, const _XInputVibration_t *pVibration );

#define _XINPUT_OK                          0L
#define _XINPUT_ERROR_DEVICE_NOT_CONNECTED 1167L

#define _XINPUT_GAMEPAD_DPAD_UP        0x0001
#define _XINPUT_GAMEPAD_DPAD_DOWN      0x0002
#define _XINPUT_GAMEPAD_DPAD_LEFT      0x0004
#define _XINPUT_GAMEPAD_DPAD_RIGHT     0x0008
#define _XINPUT_GAMEPAD_START          0x0010
#define _XINPUT_GAMEPAD_BACK           0x0020
#define _XINPUT_GAMEPAD_LEFT_THUMB     0x0040
#define _XINPUT_GAMEPAD_RIGHT_THUMB    0x0080
#define _XINPUT_GAMEPAD_LEFT_SHOULDER  0x0100
#define _XINPUT_GAMEPAD_RIGHT_SHOULDER 0x0200
#define _XINPUT_GAMEPAD_A              0x1000
#define _XINPUT_GAMEPAD_B              0x2000
#define _XINPUT_GAMEPAD_X              0x4000
#define _XINPUT_GAMEPAD_Y              0x8000

static HMODULE _hXInputModule;
static _PFN_XInputGetState _pfnXInputGetState;
static _PFN_XInputSetState _pfnXInputSetState;
static BOOL _abXInputPrevConnected[ FPADIO_MAX_DEVICES ];

// Motor request per device: written by fpadio_SetForcefeedback_XB (called
// from fforce_Work on the game thread), dispatched by
// fpadio_ApplyAllForcefeedbacks once per frame (decision D6).
static f32 _afMotorCoarse[ FPADIO_MAX_DEVICES ], _afMotorFine[ FPADIO_MAX_DEVICES ];

// A call for a slot with no pad takes about 0.2 ms, because XInput looks for new devices. So the sampling thread asks
// an empty slot once per second, and the game thread sends rumble only to a slot with a pad, and only a new value.
#define _XINPUT_EMPTY_SLOT_RETRY_MS			1000
static DWORD _adwXInputEmptySince[ FPADIO_MAX_DEVICES ];
static _XInputVibration_t _aoXInputVibrationSent[ FPADIO_MAX_DEVICES ];
static BOOL _abXInputVibrationKnown[ FPADIO_MAX_DEVICES ];	// FALSE until the pad has taken a first value

static BOOL _XInputLoad( void )
{
	static const char *const _apszModules[] = { "xinput1_4.dll", "xinput9_1_0.dll", "xinput1_3.dll" };
	u32 uIndex;

	if( _pfnXInputGetState )
	{
		return TRUE;
	}

	// Test hook: DirectInput reads every pad, as on a computer with no XInput DLL.
	if( getenv( "MA_NO_XINPUT" ) )
	{
		DEVPRINTF( "[ma] fpadio: MA_NO_XINPUT is set; DirectInput/keyboard only.\n" );
		return FALSE;
	}

	for( uIndex = 0; uIndex < ( sizeof( _apszModules ) / sizeof( _apszModules[ 0 ] ) ); ++uIndex )
	{
		_hXInputModule = LoadLibraryA( _apszModules[ uIndex ] );
		if( !_hXInputModule )
		{
			continue;
		}

		_pfnXInputGetState = (_PFN_XInputGetState)GetProcAddress( _hXInputModule, "XInputGetState" );
		_pfnXInputSetState = (_PFN_XInputSetState)GetProcAddress( _hXInputModule, "XInputSetState" );
		if( _pfnXInputGetState && _pfnXInputSetState )
		{
			DEVPRINTF( "[ma] fpadio: XInput loaded from %s.\n", _apszModules[ uIndex ] );
			return TRUE;
		}

		_pfnXInputGetState = NULL;
		_pfnXInputSetState = NULL;
		FreeLibrary( _hXInputModule );
		_hXInputModule = NULL;
	}

	DEVPRINTF( "[ma] fpadio: no XInput DLL found; DirectInput/keyboard only.\n" );
	return FALSE;
}

static void _XInputUnload( void )
{
	if( _hXInputModule )
	{
		FreeLibrary( _hXInputModule );
		_hXInputModule = NULL;
	}
	_pfnXInputGetState = NULL;
	_pfnXInputSetState = NULL;
}

static u32 _XInputConnectedCount( void )
{
	u32 uIndex, uCount = 0;
	_XInputState_t oState;

	if( !_pfnXInputGetState )
	{
		return 0;
	}

	for( uIndex = 0; uIndex < FPADIO_MAX_DEVICES; ++uIndex )
	{
		if( _XINPUT_OK == _pfnXInputGetState( uIndex, &oState ) )
		{
			++uCount;
		}
	}

	return uCount;
}

// Double sample buffers.
static FPadio_Sample_t **_papaoSamplesA;
static FPadio_Sample_t **_papaoSamplesB;
static FPadio_Sample_t **_papaoCurrentSamples;
static u32 _uValidSamples;
static u32 _uMiliSecBetweenSamples, _uSamplesPerBuffer;

// Thread.
static HANDLE _hPollingThread, _hPollingThreadMutex, _hSamplesAndDevicesMutex;

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

static DWORD WINAPI _fpadio_SamplingThread( LPVOID pParam );
static BOOL CALLBACK _EnumDevicesCallback( LPCDIDEVICEINSTANCE pDevInst, LPVOID pParam );
static BOOL CALLBACK _EnumAxesCallback( LPCDIDEVICEOBJECTINSTANCE pDevInst, LPVOID pParam );


static FINLINE void _RenormalizeStick( f32 &rfX, f32 &rfY ) {
	f32 fMag2, fAngle, fMultipler, fSin, fCos;

	// fixup the right x,y axis
	fMag2 = ( rfX * rfX ) + ( rfY * rfY );
	if( fMag2 > 0.0f ) {
		// Get the angle that x y represents.
		fAngle = fmath_Atan( rfY, rfX );

		fmath_SinCos( fAngle, &fSin, &fCos );
		fMultipler = fmath_Inv( FMATH_MAX( FMATH_FABS( fSin ), FMATH_FABS( fCos ) ) );
		fMultipler *= _OO_ONE_MINUS_DEADZONE;

		rfX *= fMultipler;
		rfY *= fMultipler;

		// see if we need to clamp the length
		fMag2 = ( rfX * rfX ) + ( rfY * rfY );
		if( fMag2 > 1.0f ) {
			fMultipler = fmath_InvSqrt( fMag2 );
			rfX *= fMultipler;
			rfY *= fMultipler;
		}							
	}
}

static FINLINE void _ApplyDeadzone( f32 &rfValue ) {
	
	if( rfValue < -_DEADZONE_STICKS ) {
		rfValue += _DEADZONE_STICKS;
	} else if( rfValue > _DEADZONE_STICKS ) {
		rfValue -= _DEADZONE_STICKS;
	} else {
		rfValue = 0.0f;
	}
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

//// Synthetic keyboard device.
//
// Metal Arms is a console title: it has no keyboard path of its own, every
// action is read through Gamepad_aapSample[][] and fpadio only ever enumerates
// DirectInput game controllers. With no controller attached (always true under
// Wine, common on a PC) fpadio_Install used to fail outright, fpad then had
// nothing to sample, and the game became permanently uncontrolable. Slot 0 is
// given a synthetic device instead, whose samples are read straight from the
// keyboard, so fpad, gamepad and every consumer downstream run unchanged.
//
static BOOL _bIgnoreTab = FALSE;	// Tab is down, but was part of a window change

static BOOL _KeyDown( int nVK ) {
	if( ( VK_TAB == nVK ) && _bIgnoreTab ) {
		return FALSE;
	}
	return ( 0 != ( GetAsyncKeyState( nVK ) & 0x8000 ) );
}

// Mouse wheel -> weapon cycle pulse (phase 1). fdx8vid.cpp accumulates the
// wheel notches; _WheelSample turns them into a short press of
// SELECT_PRIMARY (scroll) or SELECT_SECONDARY (Q held + scroll, decision D6).
// The nonzero guard on the deadlines keeps GetTickCount's 49-day wrap from
// looking like an active pulse.
BOOL FPadio_bWheelSelectsWeapon = FALSE;
static LONG _nWheelPulsePrimaryUntil   = 0;
static LONG _nWheelPulseSecondaryUntil = 0;
#define _WHEEL_PULSE_MS 60

// Ctrl+fire latches the partial trigger for the whole press. This is generic
// across weapons: the same 1.0 / 0.5 split the retail pad produces is what the
// keyboard reports.
static BOOL _bChargeModifierLatch = FALSE;

// [KEYMAP] overrides (phase 2): virtual-key codes indexed by
// (FPadio_InputID_e - 1); 0 keeps the default binding below. Populated by
// fpadio_SetSynthKeyOverrides() from ma_win.ini before the game loop starts,
// so the sampling thread only ever reads it. Buttons only -- sticks and the
// d-pad keep their fixed keys.
static u32 _auSynthKeyVK[ FPADIO_MAX_INPUTS ];
void (*FPadio_pfnOverlaySample)( FPadio_Sample_t *poSample );

void fpadio_SetSynthKeyOverrides( const u32 *pauVKPerInput )
{
	if( NULL == pauVKPerInput ) {
		fang_MemZero( _auSynthKeyVK, sizeof( _auSynthKeyVK ) );
	} else {
		fang_MemCopy( _auSynthKeyVK, pauVKPerInput, sizeof( _auSynthKeyVK ) );
	}
}

// TRUE if the bound key for this input is down -- the [KEYMAP] override when
// one was supplied for nInputID, otherwise the compiled-in default.
static BOOL _KeyBound( int nInputID, int nDefaultVK )
{
	u32 uVK = _auSynthKeyVK[ nInputID - 1 ];
	return _KeyDown( ( 0 != uVK ) ? (int)uVK : nDefaultVK );
}

static void _KeyboardSyntheticSample( FPadio_Sample_t *poSample )
{
	static const f32 _fSqrtHalf = 0.70710678118654752440f;
	f32 fX, fY;
	f32 *paf = poSample->afInputValues;

	fang_MemZero( paf, sizeof( poSample->afInputValues ) );
	poSample->bValid = TRUE;

	//// The Tab of Alt+Tab or Win+Tab is no button, also when the window gets
	//// the focus back before Tab is up.
	//
	if( !( GetAsyncKeyState( VK_TAB ) & 0x8000 ) ) {
		_bIgnoreTab = FALSE;
	} else if( !fdx8vid_HaveFocus() || _KeyDown( VK_MENU ) || _KeyDown( VK_LWIN ) || _KeyDown( VK_RWIN ) ) {
		_bIgnoreTab = TRUE;
	}

	//// Focus gate: the keyboard is global (GetAsyncKeyState reads the state of
	//// the physical keyboard no matter which window owns it), so without this
	//// gate every key held in another application -- Alt+Tabbed back to a
	//// terminal, a browser, the debugger -- would keep driving the game: W would
	//// walk, the mouse buttons would fire, Escape would open the pause menu.
	//// While the game window does not have focus, report an idle-but-connected
	//// controller instead (bValid stays TRUE so the port stays online).
	//
	if( !fdx8vid_HaveFocus() ) {
		return;
	}

	//// Left stick -- W/A/S/D.
	//
	// This alone drives the bootup menu: launcher.cpp reads
	// GAMEPAD_MENU_LEFT_ANALOG_Y first and only falls back to the d-pad.
	//
	fX = 0.0f;
	fY = 0.0f;
	if( _KeyDown( 'D' ) ) { fX += 1.0f; }
	if( _KeyDown( 'A' ) ) { fX -= 1.0f; }
	if( _KeyDown( 'W' ) ) { fY += 1.0f; }
	if( _KeyDown( 'S' ) ) { fY -= 1.0f; }
	if( ( 0.0f != fX ) && ( 0.0f != fY ) ) { fX *= _fSqrtHalf; fY *= _fSqrtHalf; }
	paf[ FPADIO_INPUT_STICK_LEFT_X - 1 ] = fX;
	paf[ FPADIO_INPUT_STICK_LEFT_Y - 1 ] = fY;

	//// Right stick -- I/J/K/L, look up/down and turn.
	//
	fX = 0.0f;
	fY = 0.0f;
	if( _KeyDown( 'L' ) ) { fX += 1.0f; }
	if( _KeyDown( 'J' ) ) { fX -= 1.0f; }
	if( _KeyDown( 'I' ) ) { fY += 1.0f; }
	if( _KeyDown( 'K' ) ) { fY -= 1.0f; }
	if( ( 0.0f != fX ) && ( 0.0f != fY ) ) { fX *= _fSqrtHalf; fY *= _fSqrtHalf; }
	paf[ FPADIO_INPUT_STICK_RIGHT_X - 1 ] = fX;
	paf[ FPADIO_INPUT_STICK_RIGHT_Y - 1 ] = fY;

	//// D-pad -- the arrow keys, which is also how the bootup menu is moved
	//// when the left stick is idle (launcher.cpp falls back to DPAD_Y).
	//
	fX = 0.0f;
	fY = 0.0f;
	if( _KeyDown( VK_RIGHT ) ) { fX += 1.0f; }
	if( _KeyDown( VK_LEFT )  ) { fX -= 1.0f; }
	if( _KeyDown( VK_UP )    ) { fY += 1.0f; }
	if( _KeyDown( VK_DOWN )  ) { fY -= 1.0f; }
	if( ( 0.0f != fX ) && ( 0.0f != fY ) ) { fX *= _fSqrtHalf; fY *= _fSqrtHalf; }
	paf[ FPADIO_INPUT_DPAD_X - 1 ] = fX;
	paf[ FPADIO_INPUT_DPAD_Y - 1 ] = fY;

	//// Face buttons and shoulders.
	//
	paf[ FPADIO_INPUT_CROSS_BOTTOM          - 1 ] = _KeyBound( FPADIO_INPUT_CROSS_BOTTOM, VK_SPACE ) ? 1.0f : 0.0f; // A: accept, jump, select
	paf[ FPADIO_INPUT_CROSS_RIGHT           - 1 ] = _KeyBound( FPADIO_INPUT_CROSS_RIGHT,  VK_TAB )    ? 1.0f : 0.0f; // B: back, cancel, primary weapon select
	paf[ FPADIO_INPUT_CROSS_LEFT            - 1 ] = _KeyBound( FPADIO_INPUT_CROSS_LEFT,   'Q' )      ? 1.0f : 0.0f; // X
	paf[ FPADIO_INPUT_CROSS_TOP             - 1 ] = _KeyBound( FPADIO_INPUT_CROSS_TOP,    'E' )      ? 1.0f : 0.0f; // Y: action, interact
	// Start: pause (Escape opens the pause menu instead of quitting, gameloop.cpp).
	// Defaults are a key OR-set; a [KEYMAP] override replaces the whole set with one key.
	paf[ FPADIO_INPUT_START                 - 1 ] = ( ( 0 != _auSynthKeyVK[ FPADIO_INPUT_START - 1 ] )
		? _KeyBound( FPADIO_INPUT_START, 0 )
		: ( _KeyDown( VK_RETURN ) || _KeyDown( 'P' ) || _KeyDown( VK_ESCAPE ) ) ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_XB_DBUTTON_BACK       - 1 ] = _KeyBound( FPADIO_INPUT_XB_DBUTTON_BACK, VK_BACK ) ? 1.0f : 0.0f; // Back
	//// RT: fire. LMB is the full 1.0 pull; Ctrl+LMB is the partial 0.5 pull.
	//// XBE 0x00142d10 uses that same split: full = rapid fire, partial =
	//// charge. Other weapons see exactly the same generic trigger values.
	if( 0 != _auSynthKeyVK[ FPADIO_INPUT_TRIGGER_RIGHT - 1 ] ) {
		paf[ FPADIO_INPUT_TRIGGER_RIGHT - 1 ] = _KeyBound( FPADIO_INPUT_TRIGGER_RIGHT, 0 ) ? 1.0f : 0.0f;
	} else {
		BOOL bFireDown = _KeyDown( VK_LBUTTON );
		BOOL bChargeModifier = _KeyDown( VK_LCONTROL ) || _KeyDown( VK_RCONTROL );
		if( bFireDown && bChargeModifier ) {
			_bChargeModifierLatch = TRUE;
		}
		if( !bFireDown ) {
			_bChargeModifierLatch = FALSE;
		}
		paf[ FPADIO_INPUT_TRIGGER_RIGHT - 1 ] = bFireDown ? ( _bChargeModifierLatch ? 0.5f : 1.0f ) : 0.0f;
	}
	paf[ FPADIO_INPUT_TRIGGER_LEFT          - 1 ] = ( ( 0 != _auSynthKeyVK[ FPADIO_INPUT_TRIGGER_LEFT - 1 ] )
		? _KeyBound( FPADIO_INPUT_TRIGGER_LEFT, 0 )
		: ( _KeyDown( VK_RBUTTON ) || _KeyDown( VK_LSHIFT ) ) ) ? 1.0f : 0.0f;    // LT: aim
	paf[ FPADIO_INPUT_XB_ABUTTON_BLACK      - 1 ] = _KeyBound( FPADIO_INPUT_XB_ABUTTON_BLACK, 'X' ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_XB_ABUTTON_WHITE      - 1 ] = _KeyBound( FPADIO_INPUT_XB_ABUTTON_WHITE, 'C' ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_XB_DBUTTON_STICK_LEFT - 1 ] = _KeyBound( FPADIO_INPUT_XB_DBUTTON_STICK_LEFT,  VK_LMENU ) ? 1.0f : 0.0f; // LS: crouch
	paf[ FPADIO_INPUT_XB_DBUTTON_STICK_RIGHT- 1 ] = _KeyBound( FPADIO_INPUT_XB_DBUTTON_STICK_RIGHT, 'R' )      ? 1.0f : 0.0f; // RS: melee
}

//// Mouse wheel weapon cycling (phase 1): scroll = primary, the secondary
//// select key + scroll = secondary (decision D6 -- the key follows the
//// [KEYMAP] override).
//
// B is also Back in the menus, so this runs on the game thread, on the sample
// that the game is about to read: the sampling thread cannot know whether a
// menu is open. A notch is thrown away when the wheel selects no weapon now
// or did not in the last frame, and so is one that comes with Start, which
// opens the pause menu in the same frame.
static void _WheelSample( FPadio_Sample_t *poSample )
{
	static BOOL _bSelectedLastFrame = FALSE;
	f32 *paf = poSample->afInputValues;
	const LONG nNotch = fdx8vid_ConsumeMouseWheel();
	const BOOL bSelects = FPadio_bWheelSelectsWeapon && fdx8vid_HaveFocus() && ( 0.0f == paf[ FPADIO_INPUT_START - 1 ] );

	if( !bSelects ) {
		_nWheelPulsePrimaryUntil   = 0;
		_nWheelPulseSecondaryUntil = 0;
	} else if( _bSelectedLastFrame && ( 0 != nNotch ) ) {
		if( _KeyBound( FPADIO_INPUT_CROSS_LEFT, 'Q' ) ) {
			_nWheelPulseSecondaryUntil = (LONG)GetTickCount() + _WHEEL_PULSE_MS;
		} else {
			_nWheelPulsePrimaryUntil = (LONG)GetTickCount() + _WHEEL_PULSE_MS;
		}
	}
	_bSelectedLastFrame = bSelects;

	if( ( 0 != _nWheelPulsePrimaryUntil ) && ( (LONG)( GetTickCount() - (DWORD)_nWheelPulsePrimaryUntil ) < 0 ) ) {
		paf[ FPADIO_INPUT_CROSS_RIGHT - 1 ] = 1.0f;
	}
	if( ( 0 != _nWheelPulseSecondaryUntil ) && ( (LONG)( GetTickCount() - (DWORD)_nWheelPulseSecondaryUntil ) < 0 ) ) {
		paf[ FPADIO_INPUT_CROSS_LEFT - 1 ] = 1.0f;
	}
}

// Decision D5 -- per-input precedence when the keyboard synth co-sources a
// port that also has a pad (slot 0): sticks and d-pad take the pad value once
// it moves beyond the deadzone (so a centered stick never fights the keys),
// buttons and triggers add together clamped to 1, and the port reports
// connected if either source is. Only port 0 ever gets this; pads in slots
// 1..3 are keyboard-free, which is what keeps local multiplayer honest.
static void _MergeKeyboardInto( FPadio_Sample_t *poPad, FPadio_Sample_t *poScratch )
{
	u32 uInput;
	f32 fPad, fKey;

	_KeyboardSyntheticSample( poScratch );

	for( uInput = 0; uInput < FPADIO_MAX_INPUTS; ++uInput )
	{
		fPad = poPad->afInputValues[ uInput ];
		fKey = poScratch->afInputValues[ uInput ];

		switch( (FPadio_InputID_e)( uInput + 1 ) )
		{
			case FPADIO_INPUT_STICK_LEFT_X:
			case FPADIO_INPUT_STICK_LEFT_Y:
			case FPADIO_INPUT_STICK_RIGHT_X:
			case FPADIO_INPUT_STICK_RIGHT_Y:
			case FPADIO_INPUT_DPAD_X:
			case FPADIO_INPUT_DPAD_Y:
				poPad->afInputValues[ uInput ] = ( FMATH_FABS( fPad ) > _DEADZONE_STICKS ) ? fPad : fKey;
				break;

			default:
				fPad += fKey;
				FMATH_CLAMP( fPad, 0.0f, 1.0f );
				poPad->afInputValues[ uInput ] = fPad;
				break;
		}
	}

	poPad->bValid = poPad->bValid || poScratch->bValid;
}

// Phase 3 -- translate one XInput controller into an fpadio sample. Sign and
// mapping conventions match the keyboard synth exactly: stick up = +Y, right
// = +X, d-pad likewise, A/B/X/Y -> CROSS_BOTTOM/RIGHT/LEFT/TOP, bumpers ->
// White/Black (the original Xbox face), stick clicks -> crouch/melee, Start/
// Back where they belong; triggers stay analog 0..1. The focus gate follows
// the phase-0 policy for the keyboard: while the window is inactive report an
// idle-but-connected controller instead of letting a stray shoulder button
// drive an unfocused game.
static void _XInputSample( _Device_t *poDevice, FPadio_Sample_t *poSample )
{
	const u32 uSlot = poDevice->uXInputSlot;
	const _XInputGamepad_t *poPad;
	_XInputState_t oState;
	BOOL bConnected;
	f32 *paf = poSample->afInputValues;
	f32 fX, fY;

	fang_MemZero( paf, sizeof( poSample->afInputValues ) );

	if( !_abXInputPrevConnected[ uSlot ] && _adwXInputEmptySince[ uSlot ] &&
		( ( GetTickCount() - _adwXInputEmptySince[ uSlot ] ) < _XINPUT_EMPTY_SLOT_RETRY_MS ) )
	{
		poSample->bValid = FALSE;
		return;
	}

	bConnected = _pfnXInputGetState && ( _XINPUT_OK == _pfnXInputGetState( uSlot, &oState ) );
	_adwXInputEmptySince[ uSlot ] = bConnected ? 0 : GetTickCount();

	// Hotplug: log the edges only (phase-3 acceptance -- unplug/replug live).
	if( bConnected != _abXInputPrevConnected[ uSlot ] )
	{
		_abXInputPrevConnected[ uSlot ] = bConnected;
		DEVPRINTF( "[ma] fpadio: xinput slot %u %s.\n", uSlot, bConnected ? "connected" : "disconnected" );
		if( !bConnected )
		{
			fpadstick_Reset( &poDevice->oRightStick );
		}
	}

	if( !bConnected )
	{
		poSample->bValid = FALSE;
		return;
	}

	poSample->bValid = TRUE;

	if( !fdx8vid_HaveFocus() )
	{
		return;
	}

	poPad = &( oState.Gamepad );

	//// Left stick -- deadzone + renormalize exactly like the DirectInput path
	//// so pads feel identical whichever way they are read. XInput already
	//// reports up as +Y, which is the game's convention (W and I both read
	//// +1 in the synth), so there is no Y negation here.
	//
	fX = (f32)poPad->sThumbLX * ( 1.0f / 32767.0f );
	fY = (f32)poPad->sThumbLY * ( 1.0f / 32767.0f );
	_ApplyDeadzone( fX );
	_ApplyDeadzone( fY );
	_RenormalizeStick( fX, fY );
	paf[ FPADIO_INPUT_STICK_LEFT_X - 1 ] = fX;
	paf[ FPADIO_INPUT_STICK_LEFT_Y - 1 ] = fY;

	//// Right stick.
	//
	fX = (f32)poPad->sThumbRX * ( 1.0f / 32767.0f );
	fY = (f32)poPad->sThumbRY * ( 1.0f / 32767.0f );
	fpadstick_Apply( &poDevice->oRightStick, fX, fY );
	paf[ FPADIO_INPUT_STICK_RIGHT_X - 1 ] = fX;
	paf[ FPADIO_INPUT_STICK_RIGHT_Y - 1 ] = fY;

	//// D-pad -- digital, same signs as the arrow keys in the synth.
	//
	fX = 0.0f;
	fY = 0.0f;
	if( poPad->wButtons & _XINPUT_GAMEPAD_DPAD_RIGHT ) { fX += 1.0f; }
	if( poPad->wButtons & _XINPUT_GAMEPAD_DPAD_LEFT )  { fX -= 1.0f; }
	if( poPad->wButtons & _XINPUT_GAMEPAD_DPAD_UP )    { fY += 1.0f; }
	if( poPad->wButtons & _XINPUT_GAMEPAD_DPAD_DOWN )  { fY -= 1.0f; }
	paf[ FPADIO_INPUT_DPAD_X - 1 ] = fX;
	paf[ FPADIO_INPUT_DPAD_Y - 1 ] = fY;

	//// Triggers -- analog (the retail DirectInput-Xbox emulation read them as
	//// digital buttons; XInput gives the real axis, which the game handles
	//// because that is what the console did).
	//
	paf[ FPADIO_INPUT_TRIGGER_LEFT  - 1 ] = (f32)poPad->bLeftTrigger  * ( 1.0f / 255.0f );
	paf[ FPADIO_INPUT_TRIGGER_RIGHT - 1 ] = (f32)poPad->bRightTrigger * ( 1.0f / 255.0f );

	//// Buttons.
	//
	paf[ FPADIO_INPUT_START                 - 1 ] = ( poPad->wButtons & _XINPUT_GAMEPAD_START          ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_XB_DBUTTON_BACK       - 1 ] = ( poPad->wButtons & _XINPUT_GAMEPAD_BACK           ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_CROSS_BOTTOM          - 1 ] = ( poPad->wButtons & _XINPUT_GAMEPAD_A              ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_CROSS_RIGHT           - 1 ] = ( poPad->wButtons & _XINPUT_GAMEPAD_B              ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_CROSS_LEFT            - 1 ] = ( poPad->wButtons & _XINPUT_GAMEPAD_X              ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_CROSS_TOP             - 1 ] = ( poPad->wButtons & _XINPUT_GAMEPAD_Y              ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_XB_ABUTTON_WHITE      - 1 ] = ( poPad->wButtons & _XINPUT_GAMEPAD_LEFT_SHOULDER  ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_XB_ABUTTON_BLACK      - 1 ] = ( poPad->wButtons & _XINPUT_GAMEPAD_RIGHT_SHOULDER ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_XB_DBUTTON_STICK_LEFT - 1 ] = ( poPad->wButtons & _XINPUT_GAMEPAD_LEFT_THUMB     ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_XB_DBUTTON_STICK_RIGHT- 1 ] = ( poPad->wButtons & _XINPUT_GAMEPAD_RIGHT_THUMB    ) ? 1.0f : 0.0f;
}

// Phase 3 -- fill uSlotCount fpadio slots from uFirstSlot on with XInput devices,
// for XInput users 0 to uSlotCount - 1. Every slot is
// registered whether or not a controller is attached right now: an invalid
// sample marks the port offline for as long as the pad is absent and the next
// XInputGetState brings it straight back (hotplug), while slot 0 additionally
// merges the keyboard synth so P1 can swap kb<->pad live (decision D5).
static void _RegisterXInputDevices( u32 uFirstSlot, u32 uSlotCount )
{
	u32 uIndex, uInput;
	_Device_t *poDevice;
	char szName[ 64 ];

	for( uIndex = 0; uIndex < uSlotCount; ++uIndex )
	{
		poDevice = &( _aoDevices[ uFirstSlot + uIndex ] );

		sprintf( szName, "Xbox Controller %u (XInput)", uIndex + 1 );

		poDevice->bEnumerated  = FALSE; // Skips the DirectInput setup loop below.
		poDevice->bAcquired    = TRUE;  // The sampling thread fills it.
		poDevice->poDIDevice   = NULL;  // No DirectInput object to poll or release.
		poDevice->bXInput      = TRUE;
		poDevice->uXInputSlot  = uIndex;
		poDevice->bSynthMerged = ( 0 == uFirstSlot + uIndex );
		poDevice->uAxis        = 0;
		poDevice->uButtons     = FPADIO_MAX_INPUTS;

		fclib_strcpy( poDevice->oInfo.szName, szName );
		poDevice->oInfo.oeID    = FPADIO_INPUT_XB_GAMEPAD;
		poDevice->oInfo.uInputs = FPADIO_MAX_INPUTS;
		for( uInput = 0; uInput < FPADIO_MAX_INPUTS; ++uInput )
		{
			poDevice->oInfo.aeInputIDs[ uInput ] = (FPadio_InputID_e)( uInput + 1 );
		}

		_abXInputPrevConnected[ uIndex ] = FALSE;
		fpadstick_Reset( &poDevice->oRightStick );
	}
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

// DirectInput also lists every XInput controller. The device path of such a controller holds "IG_".
static BOOL _IsXInputDevice( LPDIRECTINPUTDEVICE8 poDIDevice )
{
	DIPROPGUIDANDPATH oProp;

	fang_MemZero( &oProp, sizeof( oProp ) );
	oProp.diph.dwSize       = sizeof( DIPROPGUIDANDPATH );
	oProp.diph.dwHeaderSize = sizeof( DIPROPHEADER );
	oProp.diph.dwHow        = DIPH_DEVICE;

	if( FAILED( poDIDevice->GetProperty( DIPROP_GUIDANDPATH, &oProp.diph ) ) )
	{
		return FALSE;
	}
	return ( wcsstr( oProp.wszPath, L"IG_" ) || wcsstr( oProp.wszPath, L"ig_" ) ) ? TRUE : FALSE;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

//// DirectInput pads.
//
// DirectInput numbers the buttons and axes as the pad reports them, and each brand has its own order. fdx8padmap.h has
// one row for each known pad. This table has the game input of each control in a row, the same one that _XInputSample
// sets for that control of an Xbox pad.
//
static const struct {
	FPadio_InputID_e eInput;
	f32 fSign;
} _aoPadControls[ PADMAP_CONTROLS ] = {
	{ FPADIO_INPUT_CROSS_BOTTOM,           +1.0f },
	{ FPADIO_INPUT_CROSS_RIGHT,            +1.0f },
	{ FPADIO_INPUT_CROSS_LEFT,             +1.0f },
	{ FPADIO_INPUT_CROSS_TOP,              +1.0f },
	{ FPADIO_INPUT_XB_ABUTTON_WHITE,       +1.0f },	// left shoulder
	{ FPADIO_INPUT_XB_ABUTTON_BLACK,       +1.0f },	// right shoulder
	{ FPADIO_INPUT_TRIGGER_LEFT,           +1.0f },
	{ FPADIO_INPUT_TRIGGER_RIGHT,          +1.0f },
	{ FPADIO_INPUT_XB_DBUTTON_BACK,        +1.0f },
	{ FPADIO_INPUT_START,                  +1.0f },
	{ FPADIO_INPUT_XB_DBUTTON_STICK_LEFT,  +1.0f },
	{ FPADIO_INPUT_XB_DBUTTON_STICK_RIGHT, +1.0f },
	{ FPADIO_INPUT_STICK_LEFT_Y,           +1.0f },	// up, down, left, right
	{ FPADIO_INPUT_STICK_LEFT_Y,           -1.0f },
	{ FPADIO_INPUT_STICK_LEFT_X,           -1.0f },
	{ FPADIO_INPUT_STICK_LEFT_X,           +1.0f },
	{ FPADIO_INPUT_STICK_RIGHT_Y,          +1.0f },	// up, down, left, right
	{ FPADIO_INPUT_STICK_RIGHT_Y,          -1.0f },
	{ FPADIO_INPUT_STICK_RIGHT_X,          -1.0f },
	{ FPADIO_INPUT_STICK_RIGHT_X,          +1.0f },
	{ FPADIO_INPUT_DPAD_Y,                 +1.0f },	// up, down, left, right
	{ FPADIO_INPUT_DPAD_Y,                 -1.0f },
	{ FPADIO_INPUT_DPAD_X,                 -1.0f },
	{ FPADIO_INPUT_DPAD_X,                 +1.0f },
};

static void _FindPadLayout( _Device_t *poDevice, u32 uAxisCount )
{
	DIDEVICEINSTANCE oInstance;
	const u8 *pauLayout = PadMap_auCommon;
	cchar *pszLayout = "for an unknown pad";
	u32 uIndex, uPlace, uKinds = 0, uPlaces = 8;
	u8 auPlaces[ 8 ] = { 0, 1, 2, 3, 4, 5, 6, 7 }, uInput;

	// The axes tell the common kinds of an unknown pad apart. Bits 2 to 5 are Z, Rx, Ry and Rz. A pad with Rz has Z and
	// Rz on the right stick. Without Rz it is Rx and Ry, and then Z is the trigger axis of an Xbox pad.
	for( uIndex = 0; uIndex < uAxisCount; ++uIndex )
	{
		uKinds |= ( 1 << poDevice->auAxesOffset[ uIndex ] );
	}
	switch( uKinds & 0x3C )
	{
		case 0x1C:	pauLayout = PadMap_auXbox;		break;
		case 0x18:	pauLayout = PadMap_auRotation;	break;
	}

	fang_MemZero( &oInstance, sizeof( oInstance ) );
	oInstance.dwSize = sizeof( oInstance );
	poDevice->poDIDevice->GetDeviceInfo( &oInstance );

	if( _IsXInputDevice( poDevice->poDIDevice ) )
	{
		// The table has rows for some of these pads with two trigger axes, which DirectInput never reports for them.
		pauLayout = PadMap_auXbox;
		pszLayout = "of an Xbox pad";
	}
	else
	{
		for( uIndex = 0; uIndex < ( sizeof( PadMap_aoRows ) / sizeof( PadMap_aoRows[ 0 ] ) ); ++uIndex )
		{
			if( MAKELONG( PadMap_aoRows[ uIndex ].uVendor, PadMap_aoRows[ uIndex ].uProduct ) == (LONG)oInstance.guidProduct.Data1 )
			{
				break;
			}
		}
		if( uIndex < ( sizeof( PadMap_aoRows ) / sizeof( PadMap_aoRows[ 0 ] ) ) )
		{
			pauLayout = PadMap_aoRows[ uIndex ].auInput;
			pszLayout = "from the pad table";

			// A row counts the axes as SDL does: in the order of DIJOYSTATE2, and two axes of the same kind count as two.
			uPlaces = 0;
			for( uPlace = 0; uPlace < 8; ++uPlace )
			{
				for( uIndex = 0; uIndex < uAxisCount; ++uIndex )
				{
					if( ( uPlaces < 8 ) && ( uPlace == poDevice->auAxesOffset[ uIndex ] ) )
					{
						auPlaces[ uPlaces++ ] = (u8)uPlace;
					}
				}
			}
		}
	}
	DEVPRINTF( "[ma] fpadio: port %u: \"%s\" (%04x:%04x, %u axes) has the layout %s.\n", (u32)( poDevice - _aoDevices ), poDevice->oInfo.szName,
		LOWORD( oInstance.guidProduct.Data1 ), HIWORD( oInstance.guidProduct.Data1 ), uAxisCount, pszLayout );

	for( uIndex = 0; uIndex < PADMAP_CONTROLS; ++uIndex )
	{
		uInput = pauLayout[ uIndex ];
		if( PADMAP_AXIS == ( uInput & PADMAP_KIND ) )
		{
			uInput = ( ( uInput & 7 ) < uPlaces ) ? (u8)( ( uInput & ~7 ) | auPlaces[ uInput & 7 ] ) : 0;
		}
		poDevice->auPadInputs[ uIndex ] = uInput;
	}
}

static f32 _PadInputValue( u8 uInput, const DIJOYSTATE2 *poState, u32 uAxesMoved )
{
	static const u8 _auHat[ 8 ] = { 0x1, 0x3, 0x2, 0x6, 0x4, 0xC, 0x8, 0x9 };	// from up, clockwise
	f32 fValue;

	switch( uInput & PADMAP_KIND )
	{
		case PADMAP_BUTTON:
			return ( poState->rgbButtons[ uInput & ~PADMAP_KIND ] & 0x80 ) ? 1.0f : 0.0f;

		case PADMAP_HAT:
			if( 0xFFFF == LOWORD( poState->rgdwPOV[ 0 ] ) )
			{
				return 0.0f;
			}
			return ( uInput & _auHat[ ( ( poState->rgdwPOV[ 0 ] + 2250 ) / 4500 ) & 7 ] ) ? 1.0f : 0.0f;

		case PADMAP_AXIS:
			fValue = (f32)( ( (const s32 *)poState )[ uInput & 7 ] ) * _OO_AXIS_RANGE_MAX;
			if( uInput & PADMAP_AXIS_MIRROR )
			{
				fValue = -fValue;
			}
			if( !( uInput & PADMAP_AXIS_HALF ) )
			{
				fValue = ( uAxesMoved & ( 1 << ( uInput & 7 ) ) ) ? ( ( fValue + 1.0f ) * 0.5f ) : 0.0f;
			}
			// The game fires at any trigger value that is not 0, so a rounding error must not stay.
			FMATH_CLAMP( fValue, 0.0f, 1.0f );
			return fValue;
	}
	return 0.0f;
}

static void _DirectInputSample( _Device_t *poDevice, const DIJOYSTATE2 *poState, FPadio_Sample_t *poSample )
{
	f32 *paf = poSample->afInputValues;
	u32 uIndex;

	for( uIndex = 0; uIndex < 8; ++uIndex )
	{
		poDevice->uAxesMoved |= ( 0 != ( (const s32 *)poState )[ uIndex ] ) << uIndex;
	}

	fang_MemZero( paf, sizeof( poSample->afInputValues ) );
	for( uIndex = 0; uIndex < PADMAP_CONTROLS; ++uIndex )
	{
		paf[ _aoPadControls[ uIndex ].eInput - 1 ] += _aoPadControls[ uIndex ].fSign * _PadInputValue( poDevice->auPadInputs[ uIndex ], poState, poDevice->uAxesMoved );
	}

	_ApplyDeadzone( paf[ FPADIO_INPUT_STICK_LEFT_X - 1 ] );
	_ApplyDeadzone( paf[ FPADIO_INPUT_STICK_LEFT_Y - 1 ] );
	_RenormalizeStick( paf[ FPADIO_INPUT_STICK_LEFT_X - 1 ], paf[ FPADIO_INPUT_STICK_LEFT_Y - 1 ] );
	fpadstick_Apply( &poDevice->oRightStick, paf[ FPADIO_INPUT_STICK_RIGHT_X - 1 ], paf[ FPADIO_INPUT_STICK_RIGHT_Y - 1 ] );
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

BOOL CALLBACK _EnumDevicesCallback( LPCDIDEVICEINSTANCE pDevInst, LPVOID pParam )
{
	u32 *puDeviceIndex = (u32 *)pParam;
	_Device_t *poTempDevice = &( _aoDevices[ *puDeviceIndex ] );

	// With XInput loaded, DirectInput gets at most three slots, so that port 0 is always an XInput slot.
	if( ( FPADIO_MAX_DEVICES - ( _pfnXInputGetState ? 1 : 0 ) ) <= *puDeviceIndex )
	{
		return DIENUM_STOP;
	}

	if( FAILED( _pDInput->CreateDevice( pDevInst->guidInstance, &( poTempDevice->poDIDevice ), NULL ) ) )
	{
		DEVPRINTF( "[ FPADIO ] Error %u: CreateDevice() failed for device #%u (\"%s\") !!!\n", __LINE__, *puDeviceIndex, pDevInst->tszInstanceName );
		return DIENUM_CONTINUE;
	}

	// XInput reads this controller. A DirectInput slot as well would give the same pad a second port.
	if( _pfnXInputGetState && _IsXInputDevice( poTempDevice->poDIDevice ) )
	{
		DEVPRINTF( "[ma] fpadio: \"%s\" is an XInput controller, so XInput reads it.\n", pDevInst->tszInstanceName );
		FDX8_SAFE_RELEASE( poTempDevice->poDIDevice );
		return DIENUM_CONTINUE;
	}

	poTempDevice->bEnumerated = TRUE;

#ifdef _UNICODE
	WideCharToMultiByte( CP_THREAD_ACP, WC_NO_BEST_FIT_CHARS, pDevInst->tszInstanceName, _tcslen( pDevInst->tszInstanceName ), poTempDevice->oInfo.szName, sizeof( poTempDevice->oInfo.szName ), NULL, NULL );
#else
	fclib_strcpy( poTempDevice->oInfo.szName, pDevInst->tszInstanceName );
#endif

	poTempDevice->oInfo.oeID = FPADIO_INPUT_DX_GAMEPAD;

	++(*puDeviceIndex);

	return DIENUM_CONTINUE;

} // _EnumDevicesCallback

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

BOOL CALLBACK _EnumAxesCallback( LPCDIDEVICEOBJECTINSTANCE pDevInst, LPVOID pParam )
{
	_Device_t *poTempDevice = &( _aoDevices[ ((_EnumAxesCallbackParam_t *)pParam)->uCurrentDeviceIndex ] );
	u32 *puAxisIndex = &( ((_EnumAxesCallbackParam_t *)pParam)->uAxisIndex );

	//// Set axis range.
	//
	DIPROPRANGE oPropRange;

	oPropRange.diph.dwSize       = sizeof( DIPROPRANGE );
	oPropRange.diph.dwHeaderSize = sizeof( DIPROPHEADER );
	oPropRange.diph.dwHow        = DIPH_BYID;
	oPropRange.diph.dwObj        = pDevInst->dwType;
	oPropRange.lMin              = - _AXIS_RANGE_MAX;
	oPropRange.lMax              = + _AXIS_RANGE_MAX;

	if( FAILED( poTempDevice->poDIDevice->SetProperty( DIPROP_RANGE, &oPropRange.diph ) ) )
	{
		DEVPRINTF( "[ FPADIO ] Error %u: SetProperty() failed for axis #%u of device #%u !!!\n", __LINE__, *puAxisIndex, ((_EnumAxesCallbackParam_t *)pParam)->uCurrentDeviceIndex );
		return DIENUM_CONTINUE;
	}
	//
	////

	//// Get axis offset in DIJOYSTATE2.
	//
	if( pDevInst->guidType == GUID_XAxis )
	{
		poTempDevice->auAxesOffset[ *puAxisIndex ] = (u8)( (u32)( FANG_OFFSETOF( DIJOYSTATE2, lX ) ) >> 2 );
	}
	else if( pDevInst->guidType == GUID_YAxis )
	{
		poTempDevice->auAxesOffset[ *puAxisIndex ] = (u8)( (u32)( FANG_OFFSETOF( DIJOYSTATE2, lY ) ) >> 2 );
	}
	else if( pDevInst->guidType == GUID_ZAxis )
	{
		poTempDevice->auAxesOffset[ *puAxisIndex ] = (u8)( (u32)( FANG_OFFSETOF( DIJOYSTATE2, lZ ) ) >> 2 );
	}
	else if( pDevInst->guidType == GUID_RxAxis )
	{
		poTempDevice->auAxesOffset[ *puAxisIndex ] = (u8)( (u32)( FANG_OFFSETOF( DIJOYSTATE2, lRx ) ) >> 2 );
	}
	else if( pDevInst->guidType == GUID_RyAxis )
	{
		poTempDevice->auAxesOffset[ *puAxisIndex ] = (u8)( (u32)( FANG_OFFSETOF( DIJOYSTATE2, lRy ) ) >> 2 );
	}
	else if( pDevInst->guidType == GUID_RzAxis )
	{
		poTempDevice->auAxesOffset[ *puAxisIndex ] = (u8)( (u32)( FANG_OFFSETOF( DIJOYSTATE2, lRz ) ) >> 2 );
	}
	else if( pDevInst->guidType == GUID_Slider )
	{
		u32 uCount = 0;

		for( ; uCount < *puAxisIndex; ++uCount )
		{
			if( poTempDevice->auAxesOffset[ uCount ] == (u8)( (u32)( FANG_OFFSETOF( DIJOYSTATE2, rglSlider ) ) >> 2 ) )
			{
				poTempDevice->auAxesOffset[ *puAxisIndex ] = 1 + (u8)( (u32)( FANG_OFFSETOF( DIJOYSTATE2, rglSlider ) ) >> 2 );
				break;
			}
		}

		if( uCount == *puAxisIndex )
		{
			poTempDevice->auAxesOffset[ *puAxisIndex ] = (u8)( (u32)( FANG_OFFSETOF( DIJOYSTATE2, rglSlider ) ) >> 2 );
		}
	}
else
{
FASSERT_NOW_MSG( "THIS IS VERY BAD!!" );
return DIENUM_CONTINUE;	// DIJOYSTATE2 has no place for it, and SDL does not count it
}
	//
	////

	++( *puAxisIndex );

	return DIENUM_CONTINUE;

} // _EnumAxesCallback

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

//// Test hooks MA_PAD_SCRIPT and MA_VIRTUAL_PAD.
//
// They read the same files as the hooks of macos/fmacpadio.cpp, so that one test driver serves
// both builds. The driver replaces each file with a rename, so one read gives one whole state.
// A file that is missing or that does not parse changes nothing. Both hooks act on the sample
// of port 0 and need no keyboard focus, because the window of an unattended test run does not
// always have it.

#define _SCRIPT_HOLD_SAMPLES				4
#define _SCRIPT_HOLD_MS						100

typedef struct {
	cchar *pszName;
	FPadio_InputID_e eInput;
} _VirtualButton_t;

// The names are the ones of the macOS virtual pad. Each button sets the game input that
// _XInputSample sets for the same button of an Xbox pad. The four d-pad names set no input
// directly: _VirtualPadSample turns them into the two d-pad axes.
static const _VirtualButton_t _aoVirtualButtons[] = {
	{ "A",     FPADIO_INPUT_CROSS_BOTTOM },
	{ "B",     FPADIO_INPUT_CROSS_RIGHT },
	{ "X",     FPADIO_INPUT_CROSS_LEFT },
	{ "Y",     FPADIO_INPUT_CROSS_TOP },
	{ "START", FPADIO_INPUT_START },
	{ "BACK",  FPADIO_INPUT_XB_DBUTTON_BACK },
	{ "LB",    FPADIO_INPUT_XB_ABUTTON_WHITE },
	{ "RB",    FPADIO_INPUT_XB_ABUTTON_BLACK },
	{ "LS",    FPADIO_INPUT_XB_DBUTTON_STICK_LEFT },
	{ "RS",    FPADIO_INPUT_XB_DBUTTON_STICK_RIGHT },
	{ "UP",    FPADIO_INPUT_NONE },
	{ "DOWN",  FPADIO_INPUT_NONE },
	{ "LEFT",  FPADIO_INPUT_NONE },
	{ "RIGHT", FPADIO_INPUT_NONE },
};

#define _VIRTUAL_BUTTON_COUNT	( sizeof( _aoVirtualButtons ) / sizeof( _aoVirtualButtons[ 0 ] ) )

static cchar *_pszScriptPath;
static s32 _nScriptSeq;
static FPadio_InputID_e _eScriptInput;
static u32 _uScriptHoldSamples;
static DWORD _uScriptHoldUntilMs;

static cchar *_pszVirtualPath;
static s32 _nVirtualSeq;
static BOOL _bVirtualReportPending;
static f32 _afVirtualSticks[ 4 ];
static FPadStick_t _oVirtualRightStick;
static u32 _uVirtualButtons;
static char _szVirtualButtons[ 128 ];
static f32 _fVirtualMouseDX;

static BOOL _ReadLine( cchar *pszPath, char *pszLine, u32 uSize )
{
	FILE *pFile = fopen( pszPath, "r" );
	BOOL bRead;

	if( !pFile )
	{
		return FALSE;
	}

	bRead = ( NULL != fgets( pszLine, (int)uSize, pFile ) );
	fclose( pFile );

	return bRead;
}

// Reads "<seq> <token>" and presses the token (START or A) one time for each new seq.
static void _ScriptPadWork( FPadio_Sample_t *poSample )
{
	char szLine[ 64 ], szToken[ 16 ];
	int nSeq;

	if( !_pszScriptPath )
	{
		return;
	}

	if( _ReadLine( _pszScriptPath, szLine, sizeof( szLine ) ) &&
		( 2 == sscanf( szLine, "%d %15s", &nSeq, szToken ) ) &&
		( nSeq != _nScriptSeq ) )
	{
		_nScriptSeq = nSeq;

		if( !strcmp( szToken, "START" ) ) {
			_eScriptInput = FPADIO_INPUT_START;
		} else if( !strcmp( szToken, "A" ) ) {
			_eScriptInput = FPADIO_INPUT_CROSS_BOTTOM;
		} else {
			_eScriptInput = FPADIO_INPUT_NONE;
		}

		// The press lasts some samples and then ends, because the menus act on the change
		// from released to pressed and need a release before the next press.
		_uScriptHoldSamples = _SCRIPT_HOLD_SAMPLES;
		_uScriptHoldUntilMs = GetTickCount() + _SCRIPT_HOLD_MS;

		DEVPRINTF( "[ma] input: pad script seq=%d token=%s\n", nSeq, szToken );
	}

	if( FPADIO_INPUT_NONE == _eScriptInput )
	{
		return;
	}

	if( ( 0 == _uScriptHoldSamples ) && ( (s32)( GetTickCount() - _uScriptHoldUntilMs ) >= 0 ) )
	{
		_eScriptInput = FPADIO_INPUT_NONE;
		return;
	}

	if( _uScriptHoldSamples )
	{
		--_uScriptHoldSamples;
	}

	poSample->afInputValues[ _eScriptInput - 1 ] = 1.0f;
	poSample->bValid = TRUE;
}

// Reads "seq=<n> lx=<f> ly=<f> buttons=<list>" and keeps the state of each new seq. The stick
// values have the sign of an SDL axis, as on macOS, so a negative ly is the stick pushed up.
// The keys rx and ry are also read, and the list holds button names with commas between them.
static void _VirtualPadRead( void )
{
	char szLine[ 256 ], szButtons[ sizeof( _szVirtualButtons ) ];
	char *pszField, *pszName;
	f32 afSticks[ 4 ] = { 0.0f, 0.0f, 0.0f, 0.0f };
	f32 fMouseDX = 0.0f;
	int nSeq = 0;
	BOOL bHaveSeq = FALSE;
	u32 uButtons = 0, uIndex;

	if( !_ReadLine( _pszVirtualPath, szLine, sizeof( szLine ) ) )
	{
		return;
	}

	szButtons[ 0 ] = 0;

	for( pszField = strtok( szLine, " \t\r\n" ); pszField; pszField = strtok( NULL, " \t\r\n" ) )
	{
		if( !strncmp( pszField, "seq=", 4 ) ) {
			bHaveSeq = ( 1 == sscanf( pszField + 4, "%d", &nSeq ) );
		} else if( !strncmp( pszField, "lx=", 3 ) ) {
			afSticks[ 0 ] = (f32)atof( pszField + 3 );
		} else if( !strncmp( pszField, "ly=", 3 ) ) {
			afSticks[ 1 ] = (f32)atof( pszField + 3 );
		} else if( !strncmp( pszField, "rx=", 3 ) ) {
			afSticks[ 2 ] = (f32)atof( pszField + 3 );
		} else if( !strncmp( pszField, "ry=", 3 ) ) {
			afSticks[ 3 ] = (f32)atof( pszField + 3 );
		} else if( !strncmp( pszField, "mx=", 3 ) ) {
			fMouseDX = (f32)atof( pszField + 3 );
		} else if( !strncmp( pszField, "buttons=", 8 ) ) {
			strncpy( szButtons, pszField + 8, sizeof( szButtons ) - 1 );
			szButtons[ sizeof( szButtons ) - 1 ] = 0;
		}
	}

	if( !bHaveSeq || ( nSeq == _nVirtualSeq ) )
	{
		return;
	}

	strcpy( _szVirtualButtons, szButtons );
	for( pszName = strtok( szButtons, ",+|" ); pszName; pszName = strtok( NULL, ",+|" ) )
	{
		for( uIndex = 0; uIndex < _VIRTUAL_BUTTON_COUNT; ++uIndex )
		{
			if( !strcmp( pszName, _aoVirtualButtons[ uIndex ].pszName ) )
			{
				uButtons |= ( 1u << uIndex );
			}
		}
	}

	for( uIndex = 0; uIndex < 4; ++uIndex )
	{
		_afVirtualSticks[ uIndex ] = afSticks[ uIndex ];
		FMATH_CLAMP( _afVirtualSticks[ uIndex ], -1.0f, 1.0f );
	}

	_uVirtualButtons       = uButtons;
	_fVirtualMouseDX       = fMouseDX;
	_nVirtualSeq           = nSeq;
	_bVirtualReportPending = TRUE;
}

static f32 _VirtualButton( cchar *pszName )
{
	u32 uIndex;

	for( uIndex = 0; uIndex < _VIRTUAL_BUTTON_COUNT; ++uIndex )
	{
		if( !strcmp( pszName, _aoVirtualButtons[ uIndex ].pszName ) )
		{
			return ( _uVirtualButtons & ( 1u << uIndex ) ) ? 1.0f : 0.0f;
		}
	}

	return 0.0f;
}

// The virtual pad takes the place of the pad of port 0, and the keyboard is merged over it as
// over a real pad. Before the first state it is a pad at rest. The seq is logged with the first
// sample that holds its state, because the driver takes the log line as the proof that the game
// got the state.
static void _VirtualPadSample( FPadio_Sample_t *poSample, FPadio_Sample_t *poScratch )
{
	f32 *paf = poSample->afInputValues;
	f32 fX, fY;
	u32 uIndex;

	_VirtualPadRead();

	fang_MemZero( paf, sizeof( poSample->afInputValues ) );

	fX = _afVirtualSticks[ 0 ];
	fY = -_afVirtualSticks[ 1 ];
	_ApplyDeadzone( fX );
	_ApplyDeadzone( fY );
	_RenormalizeStick( fX, fY );
	paf[ FPADIO_INPUT_STICK_LEFT_X - 1 ] = fX;
	paf[ FPADIO_INPUT_STICK_LEFT_Y - 1 ] = fY;

	fX = _afVirtualSticks[ 2 ];
	fY = -_afVirtualSticks[ 3 ];
	fpadstick_Apply( &_oVirtualRightStick, fX, fY );
	paf[ FPADIO_INPUT_STICK_RIGHT_X - 1 ] = fX;
	paf[ FPADIO_INPUT_STICK_RIGHT_Y - 1 ] = fY;

	paf[ FPADIO_INPUT_DPAD_X - 1 ] = _VirtualButton( "RIGHT" ) - _VirtualButton( "LEFT" );
	paf[ FPADIO_INPUT_DPAD_Y - 1 ] = _VirtualButton( "UP" ) - _VirtualButton( "DOWN" );

	for( uIndex = 0; uIndex < _VIRTUAL_BUTTON_COUNT; ++uIndex )
	{
		if( FPADIO_INPUT_NONE != _aoVirtualButtons[ uIndex ].eInput )
		{
			paf[ _aoVirtualButtons[ uIndex ].eInput - 1 ] = ( _uVirtualButtons & ( 1u << uIndex ) ) ? 1.0f : 0.0f;
		}
	}

	poSample->bValid = TRUE;
	_MergeKeyboardInto( poSample, poScratch );

	if( _bVirtualReportPending )
	{
		_bVirtualReportPending = FALSE;
		DEVPRINTF( "[ma] input: virtual pad seq=%d lx=%.3f ly=%.3f rx=%.3f ry=%.3f mx=%.1f buttons=%s\n", _nVirtualSeq,
			_afVirtualSticks[ 0 ], _afVirtualSticks[ 1 ], _afVirtualSticks[ 2 ], _afVirtualSticks[ 3 ], _fVirtualMouseDX, _szVirtualButtons );
	}
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

f32 fpadio_GetVirtualMouseDX( void )
{
	return _fVirtualMouseDX;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

BOOL fpadio_ModuleStartup( void )
{
	FASSERT_MSG( ! _bModuleStarted, "[ FPADIO ] Error: System already started !!!" );

	_bModuleStarted = TRUE;
	_bModuleInstalled = FALSE;

	return TRUE;

} // fpadio_ModuleStartup

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

void fpadio_ModuleShutdown( void )
{
	fpadio_Uninstall();

	_bModuleStarted = FALSE;

} // fpadio_ModuleShutdown

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

FPadio_Error_e fpadio_Install( const FPadio_Init_t *poInit /* = NULL */ )
{
	FASSERT_MSG( _bModuleStarted,            "[ FPADIO ] Error: System not started !!!" );
	FASSERT_MSG( ! _bModuleInstalled,        "[ FPADIO ] Error: System already installed !!!" );
	FASSERT_MSG( poInit,                     "[ FPADIO ] Error: NULL pointer !!!" );
	FASSERT_MSG( poInit->DX8ONLY_ohInstance, "[ FPADIO ] Error: NULL handle !!!" );
	FASSERT_MSG( poInit->DX8ONLY_ohWnd,      "[ FPADIO ] Error: NULL handle !!!" );
	FASSERT_MSG( poInit->DX8ONLY_uInputEmulationPlatform <= FPADIO_INPUT_EMULATION_PLATFORM_GC,
											 "[ FPADIO ] Error: Platform ID invalid !!!" );

	//// Clamping Fang_ConfigDefs values.
	//
	FMATH_CLAMP( Fang_ConfigDefs.nPadio_MaxSamplesPerSec, _SLOWEST_SAMPLING_RATE_SUPPORTED, _FASTEST_SAMPLING_RATE_SUPPORTED );

	_uMiliSecBetweenSamples = ( 1000 / Fang_ConfigDefs.nPadio_MaxSamplesPerSec );
	//
	////

	////
	//
	_hPollingThreadMutex = CreateMutex( NULL, TRUE, NULL );
	if( ! _hPollingThreadMutex )
	{
		DEVPRINTF( "[ FPADIO ] Error %u: CreateMutex() failed !!!\n", __LINE__ );
		return FPADIO_ERROR;
	}

	_hSamplesAndDevicesMutex = CreateMutex( NULL, FALSE, NULL );
	if( ! _hSamplesAndDevicesMutex )
	{
		DEVPRINTF( "[ FPADIO ] Error %u: CreateMutex() failed !!!\n", __LINE__ );
		CloseHandle( _hPollingThreadMutex );
		return FPADIO_ERROR;
	}
	//
	////

	u32 uIndex;

	//// Allocate buffers memory.
	//
	_uSamplesPerBuffer = ( Fang_ConfigDefs.nPadio_MaxSamplesPerSec / _SLOWEST_SAMPLING_RATE_SUPPORTED );
	if( ( _uSamplesPerBuffer * _SLOWEST_SAMPLING_RATE_SUPPORTED ) != Fang_ConfigDefs.nPadio_MaxSamplesPerSec )
	{
		++_uSamplesPerBuffer;
	}

	FResFrame_t oTempResFrame = fres_GetFrame();

	////
	//
	_papaoSamplesA = (FPadio_Sample_t **)fres_Alloc( sizeof( FPadio_Sample_t * ) * FPADIO_MAX_DEVICES );
	_papaoSamplesB = (FPadio_Sample_t **)fres_Alloc( sizeof( FPadio_Sample_t * ) * FPADIO_MAX_DEVICES );
	if( ! ( _papaoSamplesA && _papaoSamplesB ) )
	{
		DEVPRINTF( "[ FPADIO ] Error %u: Can't allocate memory for buffers !!!\n", __LINE__ );
		CloseHandle( _hPollingThreadMutex );
		CloseHandle( _hSamplesAndDevicesMutex );
		return FPADIO_ERROR;
	}

	for( uIndex = 0; uIndex < FPADIO_MAX_DEVICES; ++uIndex )
	{
		_papaoSamplesA[ uIndex ] = (FPadio_Sample_t *)fres_AllocAndZero( sizeof( FPadio_Sample_t ) * _uSamplesPerBuffer );
		_papaoSamplesB[ uIndex ] = (FPadio_Sample_t *)fres_AllocAndZero( sizeof( FPadio_Sample_t ) * _uSamplesPerBuffer );

		if( ! ( _papaoSamplesA[ uIndex ] && _papaoSamplesB[ uIndex ] ) )
		{
			DEVPRINTF( "[ FPADIO ] Error %u: Can't allocate memory for buffers !!!\n", __LINE__ );
			fres_ReleaseFrame( oTempResFrame );
			CloseHandle( _hPollingThreadMutex );
			CloseHandle( _hSamplesAndDevicesMutex );
			return FPADIO_ERROR;
		}
	}
	//
	////

	_papaoCurrentSamples = _papaoSamplesA;
	_uValidSamples = 0;
	//
	//// Allocate buffers memory.

	_pszScriptPath      = getenv( "MA_PAD_SCRIPT" );
	_nScriptSeq         = -1;
	_eScriptInput       = FPADIO_INPUT_NONE;
	_uScriptHoldSamples = 0;
	if( _pszScriptPath && !*_pszScriptPath )
	{
		_pszScriptPath = NULL;
	}

	_pszVirtualPath        = getenv( "MA_VIRTUAL_PAD" );
	_fVirtualMouseDX       = 0.0f;
	_nVirtualSeq           = -1;
	_bVirtualReportPending = FALSE;
	_uVirtualButtons       = 0;
	_szVirtualButtons[ 0 ] = 0;
	fang_MemZero( _afVirtualSticks, sizeof( _afVirtualSticks ) );
	fpadstick_Reset( &_oVirtualRightStick );
	if( _pszVirtualPath && !*_pszVirtualPath )
	{
		_pszVirtualPath = NULL;
	}
	if( _pszVirtualPath )
	{
		DEVPRINTF( "[ma] input: virtual pad attached\n" );
	}

	////
	//
	DWORD dwThreadID;
	_hPollingThread = CreateThread( NULL, 0, _fpadio_SamplingThread, NULL, CREATE_SUSPENDED, &dwThreadID );
	if( ! _hPollingThread )
	{
		DEVPRINTF( "[ FPADIO ] Error %u: CreateThread() failed !!!\n", __LINE__ );
		fres_ReleaseFrame( oTempResFrame );
		CloseHandle( _hPollingThreadMutex );
		CloseHandle( _hSamplesAndDevicesMutex );
		return FPADIO_ERROR;
	}
	SetThreadPriority( _hPollingThread, THREAD_PRIORITY_ABOVE_NORMAL );
	//
	////

	fang_MemZero( _aoDevices, sizeof( _aoDevices ) );
	fang_MemZero( _afMotorCoarse, sizeof( _afMotorCoarse ) );
	fang_MemZero( _afMotorFine,   sizeof( _afMotorFine ) );

	DWORD dwExitCode;

	////
	//
	if( FAILED( DirectInput8Create( (HINSTANCE)poInit->DX8ONLY_ohInstance, DIRECTINPUT_VERSION, IID_IDirectInput8, (VOID**)&_pDInput, NULL ) ) )
	{
		DEVPRINTF( "[ FPADIO ] Error %u: DirectInput8Create() failed !!!\n", __LINE__ );
		ReleaseMutex( _hPollingThreadMutex );
		ResumeThread( _hPollingThread );
		do
		{
			Sleep( 10 );
			GetExitCodeThread( _hPollingThread, &dwExitCode );

		} while( STILL_ACTIVE == dwExitCode );
		CloseHandle( _hPollingThreadMutex );
		CloseHandle( _hSamplesAndDevicesMutex );
		fres_ReleaseFrame( oTempResFrame );
		return FPADIO_ERROR;
	}
	//
	////

	////
	//
	//// Device population -- phase 3, decisions D4/D5.
	//
	// When its DLL loads, XInput reads the Xbox-class pads and DirectInput reads the
	// other game controllers (a wheel, a virtual joystick, an older HID pad), both at
	// the same time. _EnumDevicesCallback skips the controllers that XInput reads,
	// so no pad gets two ports. The XInput slots are registered whether or not a pad
	// is attached, so a pad plugged in after launch comes up live (hotplug). Without
	// the DLL, DirectInput reads every controller. Port 0 always merges the keyboard
	// synth, so kb+mouse is always a co-source of port 0 and never drives 1..3.
	//
	u32 uCount = 0;
	BOOL bXInput = _XInputLoad();

	if( FAILED( _pDInput->EnumDevices( DI8DEVCLASS_GAMECTRL, _EnumDevicesCallback, &uCount, DIEDFL_ATTACHEDONLY ) ) )
	{
		DEVPRINTF( "[ FPADIO ] Error %u: EnumDevices() failed !!!\n", __LINE__ );
		ReleaseMutex( _hPollingThreadMutex );
		ResumeThread( _hPollingThread );
		do
		{
			Sleep( 10 );
			GetExitCodeThread( _hPollingThread, &dwExitCode );

		} while( STILL_ACTIVE == dwExitCode );
		CloseHandle( _hPollingThreadMutex );
		CloseHandle( _hSamplesAndDevicesMutex );
		FDX8_SAFE_RELEASE( _pDInput );
		fres_ReleaseFrame( oTempResFrame );
		return FPADIO_ERROR;
	}

	if( bXInput )
	{
		//// An Xbox pad attached at install gets port 0. Then the XInput slots come first,
		//// and the DirectInput controllers, which EnumDevices put in the first slots,
		//// move up behind them. Otherwise the first DirectInput controller keeps port 0
		//// and the keyboard, as before XInput and DirectInput were read together.
		//
		u32 uXInputSlots = FPADIO_MAX_DEVICES - uCount;
		u32 uFirstXInputSlot = uCount;

		if( ( _XInputConnectedCount() > 0 ) || ( 0 == uCount ) )
		{
			for( uIndex = uCount; uIndex-- > 0; )
			{
				_aoDevices[ uIndex + uXInputSlots ] = _aoDevices[ uIndex ];
			}
			fang_MemZero( _aoDevices, uXInputSlots * sizeof( _Device_t ) );
			uFirstXInputSlot = 0;
		}
		else
		{
			_aoDevices[ 0 ].bSynthMerged = TRUE;
		}
		_RegisterXInputDevices( uFirstXInputSlot, uXInputSlots );
		DEVPRINTF( "[ma] fpadio: xinput mode, %u controller(s) attached at install, XInput on ports %u to %u, %u DirectInput controller(s) on the other ports; port 0 also merges the keyboard.\n",
			_XInputConnectedCount(), uFirstXInputSlot, uFirstXInputSlot + uXInputSlots - 1, uCount );
	}
	else if( ! uCount )
	{
		//// No controller attached -- register a keyboard instead of failing.
		//
		// DirectInput found nothing. That is always the case under Wine and the
		// normal one on a PC, but the old code returned FPADIO_ERROR here, which
		// left fpadio uninstalled, fpad_UpdateSamples() returning 0 every frame
		// and Gamepad_aapSample permanently reading zeros -- with no keyboard
		// path of its own the game could not be controlled at all. Slot 0 gets a
		// synthetic device whose samples come from the keyboard, and install
		// carries on, so the rest of this function and all of fpad/gamepad run
		// exactly as they do with a real pad.
		//
		static const char _szSynthName[] = "Keyboard (synthetic)";
		_Device_t *poSynth = &( _aoDevices[ 0 ] );
		u32 uSynthInput;

		poSynth->bEnumerated = FALSE;  // Skips the DirectInput setup loop below.
		poSynth->bAcquired   = TRUE;   // The sampling thread fills it.
		poSynth->poDIDevice  = NULL;   // No DirectInput object to poll or release.
		poSynth->uAxis       = 0;
		poSynth->uButtons    = FPADIO_MAX_INPUTS;
		fang_MemCopy( poSynth->oInfo.szName, _szSynthName, sizeof( _szSynthName ) );
		poSynth->oInfo.oeID    = FPADIO_INPUT_XB_GAMEPAD;
		poSynth->oInfo.uInputs = FPADIO_MAX_INPUTS;
		for( uSynthInput = 0; uSynthInput < FPADIO_MAX_INPUTS; ++uSynthInput )
		{
			// IDs 1..19 are contiguous and cover everything both gamepad maps ask
			// for; 15..19 are read as the Xbox-specific buttons because
			// Gameloop_nPlatform is GAMELOOP_PLATFORM_XB on this build.
			poSynth->oInfo.aeInputIDs[ uSynthInput ] = (FPadio_InputID_e)( uSynthInput + 1 );
		}
		DEVPRINTF( "[ma] fpadio: no DirectInput controller, keyboard registered as device 0.\n" );
	}
	else
	{
		//// DirectInput pad(s) present: the keyboard still co-sources port 0
		//// (decision D5) so a player can swap kb<->pad live; slots 1..3 stay
		//// pad-only for local multiplayer.
		//
		_aoDevices[ 0 ].bSynthMerged = TRUE;
		DEVPRINTF( "[ma] fpadio: %u DirectInput controller(s); keyboard merges into port 0.\n", uCount );
	}
	//
	////

	u32 uTemp;

	////
	//
	HWND hWnd = (HWND)fang_Ptr( poInit->DX8ONLY_ohWnd );

	DIDEVCAPS oDevCaps;
	oDevCaps.dwSize = sizeof( DIDEVCAPS );
	_EnumAxesCallbackParam_t oEnumAxesCallbackParam;

	for( uIndex = 0; uIndex < FPADIO_MAX_DEVICES; ++uIndex )
	{
		if( _aoDevices[ uIndex ].bEnumerated )
		{
			//// Gamepad data format.
			//
			if( FAILED( _aoDevices[ uIndex ].poDIDevice->SetDataFormat( &c_dfDIJoystick2 ) ) )
			{
				DEVPRINTF( "[ FPADIO ] Error %u: SetDataFormat() failed for device #%u !!!\n", __LINE__, uIndex );
				FDX8_SAFE_RELEASE( _aoDevices[ uIndex ].poDIDevice );
				_aoDevices[ uIndex ].bEnumerated = FALSE;
				continue;
			}
			//
			////

			//// Cooperative level.
			//
			if( FAILED( _aoDevices[ uIndex ].poDIDevice->SetCooperativeLevel( hWnd, DISCL_EXCLUSIVE | DISCL_BACKGROUND ) ) )
			{
				DEVPRINTF( "[ FPADIO ] Error %u: SetCooperativeLevel() failed for device #%u !!!\n", __LINE__, uIndex );
				FDX8_SAFE_RELEASE( _aoDevices[ uIndex ].poDIDevice );
				_aoDevices[ uIndex ].bEnumerated = FALSE;
				continue;
			}
			//
			////

			//// Capabilities.
			//
			if( FAILED( _aoDevices[ uIndex ].poDIDevice->GetCapabilities( &oDevCaps ) ) )
			{
				DEVPRINTF( "[ FPADIO ] Error %u: GetCapabilities() failed for device #%u !!!\n", __LINE__, uIndex );
				FDX8_SAFE_RELEASE( _aoDevices[ uIndex ].poDIDevice );
				_aoDevices[ uIndex ].bEnumerated = FALSE;
				continue;
			}

			_aoDevices[ uIndex ].uAxis    = FMATH_MIN( oDevCaps.dwAxes, 6 ); // Use, at the most, the first 6 axes.
			_aoDevices[ uIndex ].uButtons = FMATH_MIN( oDevCaps.dwButtons, ( FPADIO_MAX_INPUTS - oDevCaps.dwAxes ) ); // Use, at the most, the first ( FPADIO_MAX_INPUTS - oDevCaps.dwAxes ) buttons.

			////
			//
			_aoDevices[ uIndex ].oInfo.uInputs = _aoDevices[ uIndex ].uAxis + _aoDevices[ uIndex ].uButtons;

			for( uTemp = 0; uTemp < _aoDevices[ uIndex ].uAxis; ++uTemp )
			{
				_aoDevices[ uIndex ].oInfo.aeInputIDs[ uTemp ] = FPADIO_INPUT_DX_AXIS;
			}

			for( ; uTemp < _aoDevices[ uIndex ].oInfo.uInputs; ++uTemp )
			{
				_aoDevices[ uIndex ].oInfo.aeInputIDs[ uTemp ] = FPADIO_INPUT_DX_BUTTON;
			}
			//
			////
			//
			//// Capabilities.

			oEnumAxesCallbackParam.uAxisIndex = 0;
			oEnumAxesCallbackParam.uCurrentDeviceIndex = uIndex;
			if( FAILED( _aoDevices[ uIndex ].poDIDevice->EnumObjects( _EnumAxesCallback, &oEnumAxesCallbackParam, DIDFT_AXIS ) ) )
			{
				DEVPRINTF( "[ FPADIO ] Error %u: EnumObjects() failed for device #%u !!!\n", __LINE__, uIndex );
				FDX8_SAFE_RELEASE( _aoDevices[ uIndex ].poDIDevice );
				_aoDevices[ uIndex ].bEnumerated = FALSE;
				continue;
			}

			_FindPadLayout( &( _aoDevices[ uIndex ] ), oEnumAxesCallbackParam.uAxisIndex );
			fpadstick_Reset( &_aoDevices[ uIndex ].oRightStick );

			//// Acquire.
			//
			if( FAILED( _aoDevices[ uIndex ].poDIDevice->Acquire() ) )
			{
				DEVPRINTF( "[ FPADIO ] Error %u: Acquire() failed for device #%u !!!\n", __LINE__, uIndex );
				FDX8_SAFE_RELEASE( _aoDevices[ uIndex ].poDIDevice );
				_aoDevices[ uIndex ].bEnumerated = FALSE;
				continue;
			}
			_aoDevices[ uIndex ].bAcquired = TRUE;
			//
			////
		}
	}
	//
	////

	////
	//
	for( uIndex = 0; uIndex < FPADIO_MAX_DEVICES; ++uIndex )
	{
		// poDIDevice and the device-name pointer are both required: the synthetic
		// keyboard device has neither, and main_win.cpp passes a NULL device name,
		// so without these guards strstr() is handed NULL and the keyboard device
		// would be treated as an emulatable DirectInput controller.
		if( ( _aoDevices[ uIndex ].bAcquired ) &&
			( _aoDevices[ uIndex ].poDIDevice ) &&
			( FPADIO_INPUT_EMULATION_PLATFORM_NONE != poInit->DX8ONLY_uInputEmulationPlatform ) &&
			( poInit->DX8ONLY_pszInputEmulationDevName ) &&
			( strstr( _aoDevices[ uIndex ].oInfo.szName, (char *)poInit->DX8ONLY_pszInputEmulationDevName ) ) )
		{
			FASSERT_MSG( poInit->DX8ONLY_pauInputEmulationMap,          "[ FPADIO ] Error: NULL pointer !!!" );
			FASSERT_MSG( poInit->DX8ONLY_pszInputEmulationDevName,      "[ FPADIO ] Error: NULL pointer !!!" );
			FASSERT_MSG( *( poInit->DX8ONLY_pszInputEmulationDevName ), "[ FPADIO ] Error: Zero length string !!!" );

			_auInputEmulationPlatform[ uIndex ] = poInit->DX8ONLY_uInputEmulationPlatform;

			if( FPADIO_INPUT_EMULATION_PLATFORM_XB == _auInputEmulationPlatform[ uIndex ] ) // XB
			{
				for( uTemp = 0; uTemp < 6; ++uTemp )
				{
					_auInputEmulationMap[ uTemp ] = poInit->DX8ONLY_pauInputEmulationMap[ uTemp + 24 ];
				}

				for( uTemp = 0; uTemp < 13; ++uTemp )
				{
					_auInputEmulationMap[ uTemp + 6 ] = poInit->DX8ONLY_pauInputEmulationMap[ uTemp ];
				}

				_aoDevices[ uIndex ].oInfo.uInputs = FPADIO_MAX_INPUTS;
			}
			else if( FPADIO_INPUT_EMULATION_PLATFORM_GC == _auInputEmulationPlatform[ uIndex ] ) // GC
			{
				for( uTemp = 0; uTemp < 6; ++uTemp )
				{
					_auInputEmulationMap[ uTemp ] = poInit->DX8ONLY_pauInputEmulationMap[ uTemp + 30 ];
				}

				for( uTemp = 0; uTemp < 11; ++uTemp )
				{
					_auInputEmulationMap[ uTemp + 6 ] = poInit->DX8ONLY_pauInputEmulationMap[ uTemp + 13 ];
				}

				_aoDevices[ uIndex ].oInfo.uInputs = ( FPADIO_MAX_INPUTS - 2 );
			}
			else
			{
				FASSERT_NOW_MSG( "[ FPADIO ] Error: Unsupported platform emulation specified !!!" );
			}
		}
		else
		{
			_auInputEmulationPlatform[ uIndex ] = FPADIO_INPUT_EMULATION_PLATFORM_NONE;
		}
	}
	//
	////

	_bModuleInstalled = TRUE;

	ResumeThread( _hPollingThread );

	return FPADIO_NO_ERROR;

} // fpadio_Install

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

void fpadio_Uninstall( void )
{
	if( ! _bModuleInstalled )
	{
		return;
	}

	ReleaseMutex( _hPollingThreadMutex );

	DWORD dwExitCode;
	do
	{
		Sleep( 10 );
		GetExitCodeThread( _hPollingThread, &dwExitCode );

	} while( STILL_ACTIVE == dwExitCode );

	for( u32 uIndex = 0; uIndex < FPADIO_MAX_DEVICES; ++uIndex )
	{
		if( ( _aoDevices[ uIndex ].bAcquired ) && ( _aoDevices[ uIndex ].poDIDevice ) )
		{
			_aoDevices[ uIndex ].poDIDevice->Unacquire();
			FDX8_SAFE_RELEASE( _aoDevices[ uIndex ].poDIDevice );
		}
	}

	// A pad keeps its last rumble value after the game has ended. Every slot gets the stop, because a pad can have
	// connected after the last sample.
	_XInputVibration_t oStop = { 0, 0 };
	for( u32 uSlot = 0; _pfnXInputSetState && ( uSlot < FPADIO_MAX_DEVICES ); ++uSlot )
	{
		_pfnXInputSetState( uSlot, &oStop );
	}

	FDX8_SAFE_RELEASE( _pDInput );
	_XInputUnload();

	CloseHandle( _hPollingThreadMutex );
	CloseHandle( _hSamplesAndDevicesMutex );

	_bModuleInstalled = FALSE;

} // fpadio_Uninstall

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

BOOL fpadio_IsInstalled( void )
{
	return _bModuleInstalled;

} // fpadio_IsInstalled

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

void fpadio_SetForcefeedback_XB( u32 uDeviceIndex, f32 fUnitVibeCoarse, f32 fUnitVibeFine )
{
	FASSERT_MSG( _bModuleInstalled,                 "[ FPADIO ] Error: System not installed !!!" );
	FASSERT_MSG( FPADIO_MAX_DEVICES > uDeviceIndex, "[ FPADIO ] Error: Invalid device index !!!" );

	FMATH_CLAMP( fUnitVibeCoarse, 0.0f, 1.0f );
	FMATH_CLAMP( fUnitVibeFine,   0.0f, 1.0f );

	// Called from fforce_Work() each frame (envelope math lives in
	// fxbforce.cpp, decision D6); fpadio_ApplyAllForcefeedbacks() ships the
	// values to the pads below.
	_afMotorCoarse[ uDeviceIndex ] = fUnitVibeCoarse;
	_afMotorFine[   uDeviceIndex ] = fUnitVibeFine;

} // fpadio_SetForcefeedback_XB

void fpadio_ApplyAllForcefeedbacks( void )
{
	FASSERT_MSG( _bModuleInstalled, "[ FPADIO ] Error: System not installed !!!" );

	if( ! _pfnXInputSetState )
	{
		return;
	}

	// Stop rumbling while the window is unfocused: XInput keeps running while
	// the game sits in the background, and a buzzing pad in another app is a
	// bug, not a feature.
	BOOL bFocus = fdx8vid_HaveFocus();
	_XInputVibration_t oVibration;
	_Device_t *poDevice;
	u32 uIndex;

	for( uIndex = 0; uIndex < FPADIO_MAX_DEVICES; ++uIndex )
	{
		poDevice = &( _aoDevices[ uIndex ] );
		if( ! ( poDevice->bAcquired && poDevice->bXInput ) )
		{
			continue;
		}

		oVibration.wLeftMotorSpeed  = (WORD)( ( bFocus ? _afMotorCoarse[ uIndex ] : 0.0f ) * 65535.0f );
		oVibration.wRightMotorSpeed = (WORD)( ( bFocus ? _afMotorFine[   uIndex ] : 0.0f ) * 65535.0f );

		_XInputVibration_t *poSent = &( _aoXInputVibrationSent[ poDevice->uXInputSlot ] );
		if( !_abXInputPrevConnected[ poDevice->uXInputSlot ] )
		{
			// A pad can connect while it still rumbles, for example after a crash, so it always gets a first value.
			_abXInputVibrationKnown[ poDevice->uXInputSlot ] = FALSE;
			continue;
		}

		if( ( !_abXInputVibrationKnown[ poDevice->uXInputSlot ] || poSent->wLeftMotorSpeed != oVibration.wLeftMotorSpeed || poSent->wRightMotorSpeed != oVibration.wRightMotorSpeed ) &&
			( _XINPUT_OK == _pfnXInputSetState( poDevice->uXInputSlot, &oVibration ) ) )
		{
			*poSent = oVibration;
			_abXInputVibrationKnown[ poDevice->uXInputSlot ] = TRUE;
		}
	}

} // fpadio_ApplyAllForcefeedbacks

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

void fpadio_GetSamples( u32 *puValidSamples, FPadio_Sample_t ***ppapaoSamples )
{
	FASSERT_MSG( _bModuleInstalled, "[ FPADIO ] Error: System not installed !!!" );
	FASSERT_MSG( puValidSamples,    "[ FPADIO ] Error: NULL pointer !!!" );
	FASSERT_MSG( ppapaoSamples,     "[ FPADIO ] Error: NULL pointer !!!" );

	// When fpadio_Install failed -- no input device enumerated -- the module is
	// not installed, _hSamplesAndDevicesMutex is NULL and the sample arrays do
	// not exist. The FASSERTs above only report. Without this guard the code
	// waits on a NULL handle and hands back NULL samples, which the caller then
	// dereferences. Report 'no samples' instead.
	if( !_bModuleInstalled || !_hSamplesAndDevicesMutex ) {
		*puValidSamples = 0;
		*ppapaoSamples = NULL;
		return;
	}

	WaitForSingleObject( _hSamplesAndDevicesMutex, INFINITE );

	*puValidSamples = _uValidSamples;
	_uValidSamples = 0;
	*ppapaoSamples = _papaoCurrentSamples;
	_papaoCurrentSamples = ( _papaoSamplesA == _papaoCurrentSamples ) ? _papaoSamplesB : _papaoSamplesA;

	ReleaseMutex( _hSamplesAndDevicesMutex );

	// fpad reads only the newest sample.
	if( *puValidSamples ) {
		_WheelSample( &( ( *ppapaoSamples )[ 0 ][ *puValidSamples - 1 ] ) );
	}

} // fpadio_GetSamples

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

void fpadio_GetDeviceInfo( u32 uDeviceIndex, FPadio_DeviceInfo_t *poDeviceInfo )
{
	FASSERT_MSG( _bModuleInstalled,                 "[ FPADIO ] Error: System not installed !!!" );
	FASSERT_MSG( FPADIO_MAX_DEVICES > uDeviceIndex, "[ FPADIO ] Error: Invalid device index !!!" );
	FASSERT_MSG( poDeviceInfo,                      "[ FPADIO ] Error: NULL pointer !!!" );

	WaitForSingleObject( _hSamplesAndDevicesMutex, INFINITE );

	fang_MemCopy( poDeviceInfo, &( _aoDevices[ uDeviceIndex ].oInfo ), sizeof( _aoDevices[ uDeviceIndex ].oInfo ) );

	ReleaseMutex( _hSamplesAndDevicesMutex );

} // fpadio_GetDeviceInfo

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

DWORD WINAPI _fpadio_SamplingThread( LPVOID pParam ) {
	_Device_t *poTempDevice;
	FPadio_Sample_t *poTempSample;
	FPadio_Sample_t oTempSynth;
	DIJOYSTATE2 oTempState;
	u32 uIndex;
	f32 *pafInputValues, fX, fY;

	do {
		WaitForSingleObject( _hSamplesAndDevicesMutex, INFINITE );

		for( uIndex = 0; uIndex < FPADIO_MAX_DEVICES; ++uIndex ) {
			poTempSample = (FPadio_Sample_t *)&( _papaoCurrentSamples[ uIndex ][ _uValidSamples ] );
			poTempDevice = &( _aoDevices[ uIndex ] );
			
			if( poTempDevice->bAcquired ) {
				//// XInput controller (phase 3): poll the pad, then -- slot 0
				//// only -- merge the keyboard synth over it (decision D5).
				if( poTempDevice->bXInput ) {
					_XInputSample( poTempDevice, poTempSample );
					if( poTempDevice->bSynthMerged ) {
						_MergeKeyboardInto( poTempSample, &oTempSynth );
					}
					continue;
				}

				//// Synthetic keyboard device: there is no DirectInput object to
				//// poll, so read the keys straight into this sample instead.
				if( ! poTempDevice->poDIDevice ) {
					_KeyboardSyntheticSample( poTempSample );
					continue;
				}

				//// Sample.
				if( FAILED( poTempDevice->poDIDevice->Poll() ) ) {
					DEVPRINTF( "[ FPADIO ] Error %u: Poll() failed !!!\n", __LINE__ );
					poTempDevice->poDIDevice->Unacquire();
					FDX8_SAFE_RELEASE( poTempDevice->poDIDevice );
					poTempDevice->bAcquired = FALSE;
					poTempSample->bValid = FALSE;
					continue;
				}
				
				//// Get values.
				if( FAILED( poTempDevice->poDIDevice->GetDeviceState( sizeof( DIJOYSTATE2 ), &oTempState ) ) ) {
					DEVPRINTF( "[ FPADIO ] Error %u: GetDeviceState() failed !!!\n", __LINE__ );
					poTempDevice->poDIDevice->Unacquire();
					FDX8_SAFE_RELEASE( poTempDevice->poDIDevice );
					poTempDevice->bAcquired = FALSE;
					poTempSample->bValid = FALSE;
					continue;
				}
				
				poTempSample->bValid = TRUE;
				pafInputValues = poTempSample->afInputValues;

				if( FPADIO_INPUT_EMULATION_PLATFORM_NONE == _auInputEmulationPlatform[ uIndex ] ) {
					_DirectInputSample( poTempDevice, &oTempState, poTempSample );
					if( poTempDevice->bSynthMerged ) {
						_MergeKeyboardInto( poTempSample, &oTempSynth );
					}
					continue;
				}


				/////////////
				// LEFT STICK
				/////////////

				// Left X
				if( _auInputEmulationMap[0] ) {
					fX = ( (f32)( ((s32 *)&oTempState)[ poTempDevice->auAxesOffset[ _auInputEmulationMap[0] - 1 ] ] ) * _OO_AXIS_RANGE_MAX );
					_ApplyDeadzone( fX );						
				} else {
					fX = 0.0f;
				}
				// Left Y
				if( _auInputEmulationMap[1] ) {
					fY = ( (f32)( ((s32 *)&oTempState)[ poTempDevice->auAxesOffset[ _auInputEmulationMap[1] - 1 ] ] ) * _OO_AXIS_RANGE_MAX );
					fY = -fY;												
					_ApplyDeadzone( fY );
				} else {
					fY = 0.0f;
				}
				// Fixup the left x,y axis
				_RenormalizeStick( fX, fY );
				// Record the values
				pafInputValues[ ( FPADIO_INPUT_STICK_LEFT_X - 1 ) ] = fX;
				pafInputValues[ ( FPADIO_INPUT_STICK_LEFT_Y - 1 ) ] = fY;


				///////////////
				// RIGHT STICK
				///////////////

				// Right X
				if( _auInputEmulationMap[2] ) {
					fX = ( (f32)( ((s32 *)&oTempState)[ poTempDevice->auAxesOffset[ _auInputEmulationMap[2] - 1 ] ] ) * _OO_AXIS_RANGE_MAX );
					_ApplyDeadzone( fX );						
				} else {
					fX = 0.0f;
				}
				// Right Y
				if( _auInputEmulationMap[3] ) {
					fY = ( (f32)( ((s32 *)&oTempState)[ poTempDevice->auAxesOffset[ _auInputEmulationMap[3] - 1 ] ] ) * _OO_AXIS_RANGE_MAX );
					fY = -fY;												
					_ApplyDeadzone( fY );
				} else {
					fY = 0.0f;
				}
				// Fixup the right x,y axis
				_RenormalizeStick( fX, fY );
				// Record the values
				pafInputValues[ ( FPADIO_INPUT_STICK_RIGHT_X - 1 ) ] = fX;
				pafInputValues[ ( FPADIO_INPUT_STICK_RIGHT_Y - 1 ) ] = fY;
			
				
				////////////
				// D PAD
				////////////
				
				// x
				if( _auInputEmulationMap[4] ) {
					fX = ( (f32)( ((s32 *)&oTempState)[ poTempDevice->auAxesOffset[ _auInputEmulationMap[4] - 1 ] ] ) * _OO_AXIS_RANGE_MAX );
					_ApplyDeadzone( fX );
					pafInputValues[ ( FPADIO_INPUT_DPAD_X - 1 ) ] = fX * _OO_ONE_MINUS_DEADZONE;
				} else {
					pafInputValues[ ( FPADIO_INPUT_DPAD_X - 1 ) ] = 0.0f;
				}
				// y
				if( _auInputEmulationMap[5] ) {
					fY = ( (f32)( ((s32 *)&oTempState)[ poTempDevice->auAxesOffset[ _auInputEmulationMap[5] - 1 ] ] ) * _OO_AXIS_RANGE_MAX );
					fY = -fY;
					_ApplyDeadzone( fY );
					pafInputValues[ ( FPADIO_INPUT_DPAD_Y - 1 ) ] = fY * _OO_ONE_MINUS_DEADZONE;
				}
				else
				{
					pafInputValues[ ( FPADIO_INPUT_DPAD_Y - 1 ) ] = 0.0f;
				}

				if( FPADIO_INPUT_EMULATION_PLATFORM_XB == _auInputEmulationPlatform[ uIndex ] ) {
					// XB

					// handle the buttons
					pafInputValues[ ( FPADIO_INPUT_RESET                  - 1 ) ] = _auInputEmulationMap[  6 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[  6 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_START                  - 1 ) ] = _auInputEmulationMap[  7 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[  7 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_XB_DBUTTON_BACK        - 1 ) ] = _auInputEmulationMap[  8 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[  8 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_XB_ABUTTON_BLACK       - 1 ) ] = _auInputEmulationMap[  9 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[  9 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_XB_ABUTTON_WHITE       - 1 ) ] = _auInputEmulationMap[ 10 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 10 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_CROSS_BOTTOM           - 1 ) ] = _auInputEmulationMap[ 11 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 11 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_CROSS_RIGHT            - 1 ) ] = _auInputEmulationMap[ 12 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 12 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_CROSS_LEFT             - 1 ) ] = _auInputEmulationMap[ 13 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 13 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_CROSS_TOP              - 1 ) ] = _auInputEmulationMap[ 14 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 14 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_TRIGGER_LEFT           - 1 ) ] = _auInputEmulationMap[ 15 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 15 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_TRIGGER_RIGHT          - 1 ) ] = _auInputEmulationMap[ 16 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 16 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_XB_DBUTTON_STICK_LEFT  - 1 ) ] = _auInputEmulationMap[ 17 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 17 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_XB_DBUTTON_STICK_RIGHT - 1 ) ] = _auInputEmulationMap[ 18 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 18 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;

				} else if( FPADIO_INPUT_EMULATION_PLATFORM_GC == _auInputEmulationPlatform[ uIndex ] ) {
					// GC

					// handle the buttons
					pafInputValues[ ( FPADIO_INPUT_RESET                    - 1 ) ] = _auInputEmulationMap[  6 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[  6 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_START                    - 1 ) ] = _auInputEmulationMap[  7 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[  7 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_CROSS_BOTTOM             - 1 ) ] = _auInputEmulationMap[  8 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[  8 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_CROSS_LEFT               - 1 ) ] = _auInputEmulationMap[  9 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[  9 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_CROSS_RIGHT              - 1 ) ] = _auInputEmulationMap[ 10 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 10 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_CROSS_TOP                - 1 ) ] = _auInputEmulationMap[ 11 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 11 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_GC_DBUTTON_TRIGGER_Z     - 1 ) ] = _auInputEmulationMap[ 12 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 12 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_TRIGGER_LEFT             - 1 ) ] = _auInputEmulationMap[ 13 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 13 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_TRIGGER_RIGHT            - 1 ) ] = _auInputEmulationMap[ 14 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 14 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_GC_DBUTTON_TRIGGER_RIGHT - 1 ) ] = _auInputEmulationMap[ 15 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 15 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;
					pafInputValues[ ( FPADIO_INPUT_GC_DBUTTON_TRIGGER_LEFT  - 1 ) ] = _auInputEmulationMap[ 16 ] ? ( ( oTempState.rgbButtons[ _auInputEmulationMap[ 16 ] - 1 ] & 0x80 ) ? 1.0f : 0.0f ) : 0.0f;

				}

				//// Legacy DirectInput pad co-sourcing port 0 with the keyboard
				//// (decision D5) -- the same merge XInput slot 0 uses.
				if( poTempDevice->bSynthMerged ) {
					_MergeKeyboardInto( poTempSample, &oTempSynth );
				}
			} else {
				poTempSample->bValid = FALSE;
			}
		}

		// The test hooks act after every device has been read, so that they replace or add to
		// the input of port 0.
		if( _pszVirtualPath ) {
			_VirtualPadSample( &( _papaoCurrentSamples[ 0 ][ _uValidSamples ] ), &oTempSynth );
		}
		_ScriptPadWork( &( _papaoCurrentSamples[ 0 ][ _uValidSamples ] ) );
		if( FPadio_pfnOverlaySample ) {
			FPadio_pfnOverlaySample( &( _papaoCurrentSamples[ 0 ][ _uValidSamples ] ) );
		}

		if( _uValidSamples < ( _uSamplesPerBuffer - 1 ) ) {
			++_uValidSamples;
		}

		ReleaseMutex( _hSamplesAndDevicesMutex );

	} while( WAIT_TIMEOUT == WaitForSingleObject( _hPollingThreadMutex, _uMiliSecBetweenSamples ) );

	return 0; // no error.

} // _fpadio_SamplingThread

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -


