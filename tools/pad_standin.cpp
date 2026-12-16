// A stand-in dinput8.dll with one pad, for tools/check_pads.py.
//
// Windows loads the dinput8.dll in the folder of an exe before the one of the system, so the exe needs no change. The
// file that MA_STANDIN_PAD names holds one line, and each Poll reads it again:
//
//   <vendor> <product> <xinput 0|1> <button count> <axes> <8 axis values 0..65535> <pressed buttons> <hat>
//
// <axes> lists the axes of the pad in the order of EnumObjects, each one as its place in DIJOYSTATE2 (0 X, 1 Y, 2 Z,
// 3 Rx, 4 Ry, 5 Rz, 6 and 7 sliders). The ids and the button mask are hexadecimal. The hat is in 1/100 degrees, or -1.

#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Pad {
	unsigned uVendor, uProduct, uXInput, uButtons;
	char szAxes[ 9 ];
	long anAxis[ 8 ];
	unsigned long uPressed;
	long nHat;
};

static Pad _oPad;
static long _anMin[ 8 ], _anMax[ 8 ];

static bool _Read( void )
{
	Pad oNew;
	const char *pszPath = getenv( "MA_STANDIN_PAD" );
	FILE *pFile = pszPath ? fopen( pszPath, "r" ) : NULL;

	if( !pFile )
	{
		return false;
	}
	int nRead = fscanf( pFile, "%x %x %u %u %8s %ld %ld %ld %ld %ld %ld %ld %ld %lx %ld", &oNew.uVendor, &oNew.uProduct,
		&oNew.uXInput, &oNew.uButtons, oNew.szAxes, &oNew.anAxis[ 0 ], &oNew.anAxis[ 1 ], &oNew.anAxis[ 2 ],
		&oNew.anAxis[ 3 ], &oNew.anAxis[ 4 ], &oNew.anAxis[ 5 ], &oNew.anAxis[ 6 ], &oNew.anAxis[ 7 ], &oNew.uPressed, &oNew.nHat );
	fclose( pFile );
	if( 15 == nRead )
	{
		_oPad = oNew;
	}
	return 15 == nRead;
}

static void _Instance( DIDEVICEINSTANCEA *poInstance )
{
	DWORD dwSize = poInstance->dwSize;
	GUID Product = { (unsigned long)MAKELONG( _oPad.uVendor, _oPad.uProduct ), 0, 0, { 0, 0, 'P', 'I', 'D', 'V', 'I', 'D' } };

	memset( poInstance, 0, dwSize );
	poInstance->dwSize = dwSize;
	poInstance->guidInstance = Product;
	poInstance->guidProduct = Product;
	poInstance->dwDevType = DI8DEVTYPE_GAMEPAD;
	strcpy( poInstance->tszInstanceName, "Stand-in pad" );
	strcpy( poInstance->tszProductName, "Stand-in pad" );
}

struct Device : IDirectInputDevice8A {
	STDMETHOD( QueryInterface )( REFIID, void ** ) { return E_NOTIMPL; }
	STDMETHOD_( ULONG, AddRef )() { return 1; }
	STDMETHOD_( ULONG, Release )() { return 0; }
	STDMETHOD( GetCapabilities )( LPDIDEVCAPS poCaps )
	{
		poCaps->dwFlags = DIDC_ATTACHED;
		poCaps->dwDevType = DI8DEVTYPE_GAMEPAD;
		poCaps->dwAxes = strlen( _oPad.szAxes );
		poCaps->dwButtons = _oPad.uButtons;
		poCaps->dwPOVs = 1;
		return DI_OK;
	}
	STDMETHOD( EnumObjects )( LPDIENUMDEVICEOBJECTSCALLBACKA pfnCallback, LPVOID pParam, DWORD dwFlags )
	{
		const GUID *apTypes[ 8 ] = { &GUID_XAxis, &GUID_YAxis, &GUID_ZAxis, &GUID_RxAxis, &GUID_RyAxis, &GUID_RzAxis, &GUID_Slider, &GUID_Slider };

		if( DIDFT_AXIS != dwFlags )
		{
			return E_NOTIMPL;
		}
		for( const char *pszAxis = _oPad.szAxes; *pszAxis; ++pszAxis )
		{
			DIDEVICEOBJECTINSTANCEA oObject = {};
			oObject.dwSize = sizeof( oObject );
			oObject.guidType = *apTypes[ *pszAxis - '0' ];
			oObject.dwType = DIDFT_ABSAXIS | DIDFT_MAKEINSTANCE( *pszAxis - '0' );
			if( DIENUM_STOP == pfnCallback( &oObject, pParam ) )
			{
				break;
			}
		}
		return DI_OK;
	}
	STDMETHOD( GetProperty )( REFGUID rProperty, LPDIPROPHEADER poHeader )
	{
		if( &rProperty != &DIPROP_GUIDANDPATH )
		{
			return E_NOTIMPL;
		}
		swprintf( ( (DIPROPGUIDANDPATH *)poHeader )->wszPath, MAX_PATH, L"\\\\?\\hid#vid_%04x&pid_%04x%ls#stand-in", _oPad.uVendor, _oPad.uProduct, _oPad.uXInput ? L"&ig_00" : L"" );
		return DI_OK;
	}
	STDMETHOD( SetProperty )( REFGUID rProperty, LPCDIPROPHEADER poHeader )
	{
		if( &rProperty != &DIPROP_RANGE )
		{
			return E_NOTIMPL;
		}
		_anMin[ DIDFT_GETINSTANCE( poHeader->dwObj ) ] = ( (const DIPROPRANGE *)poHeader )->lMin;
		_anMax[ DIDFT_GETINSTANCE( poHeader->dwObj ) ] = ( (const DIPROPRANGE *)poHeader )->lMax;
		return DI_OK;
	}
	STDMETHOD( Acquire )() { return DI_OK; }
	STDMETHOD( Unacquire )() { return DI_OK; }
	STDMETHOD( GetDeviceState )( DWORD dwSize, LPVOID pState )
	{
		DIJOYSTATE2 *poState = (DIJOYSTATE2 *)pState;

		if( sizeof( DIJOYSTATE2 ) != dwSize )
		{
			return E_INVALIDARG;
		}
		memset( poState, 0, dwSize );
		for( const char *pszAxis = _oPad.szAxes; *pszAxis; ++pszAxis )
		{
			int nAxis = *pszAxis - '0';
			( (LONG *)poState )[ nAxis ] = _anMin[ nAxis ] + MulDiv( _oPad.anAxis[ nAxis ], _anMax[ nAxis ] - _anMin[ nAxis ], 65535 );
		}
		memset( poState->rgdwPOV, 0xFF, sizeof( poState->rgdwPOV ) );
		poState->rgdwPOV[ 0 ] = (DWORD)_oPad.nHat;
		for( unsigned uButton = 0; uButton < _oPad.uButtons; ++uButton )
		{
			poState->rgbButtons[ uButton ] = ( ( _oPad.uPressed >> uButton ) & 1 ) ? 0x80 : 0;
		}
		return DI_OK;
	}
	STDMETHOD( GetDeviceData )( DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD ) { return E_NOTIMPL; }
	STDMETHOD( SetDataFormat )( LPCDIDATAFORMAT ) { return DI_OK; }
	STDMETHOD( SetEventNotification )( HANDLE ) { return E_NOTIMPL; }
	STDMETHOD( SetCooperativeLevel )( HWND, DWORD ) { return DI_OK; }
	STDMETHOD( GetObjectInfo )( LPDIDEVICEOBJECTINSTANCEA, DWORD, DWORD ) { return E_NOTIMPL; }
	STDMETHOD( GetDeviceInfo )( LPDIDEVICEINSTANCEA poInstance ) { _Instance( poInstance ); return DI_OK; }
	STDMETHOD( RunControlPanel )( HWND, DWORD ) { return E_NOTIMPL; }
	STDMETHOD( Initialize )( HINSTANCE, DWORD, REFGUID ) { return E_NOTIMPL; }
	STDMETHOD( CreateEffect )( REFGUID, LPCDIEFFECT, LPDIRECTINPUTEFFECT *, LPUNKNOWN ) { return E_NOTIMPL; }
	STDMETHOD( EnumEffects )( LPDIENUMEFFECTSCALLBACKA, LPVOID, DWORD ) { return E_NOTIMPL; }
	STDMETHOD( GetEffectInfo )( LPDIEFFECTINFOA, REFGUID ) { return E_NOTIMPL; }
	STDMETHOD( GetForceFeedbackState )( LPDWORD ) { return E_NOTIMPL; }
	STDMETHOD( SendForceFeedbackCommand )( DWORD ) { return E_NOTIMPL; }
	STDMETHOD( EnumCreatedEffectObjects )( LPDIENUMCREATEDEFFECTOBJECTSCALLBACK, LPVOID, DWORD ) { return E_NOTIMPL; }
	STDMETHOD( Escape )( LPDIEFFESCAPE ) { return E_NOTIMPL; }
	STDMETHOD( Poll )() { _Read(); return DI_OK; }
	STDMETHOD( SendDeviceData )( DWORD, LPCDIDEVICEOBJECTDATA, LPDWORD, DWORD ) { return E_NOTIMPL; }
	STDMETHOD( EnumEffectsInFile )( LPCSTR, LPDIENUMEFFECTSINFILECALLBACK, LPVOID, DWORD ) { return E_NOTIMPL; }
	STDMETHOD( WriteEffectToFile )( LPCSTR, DWORD, LPDIFILEEFFECT, DWORD ) { return E_NOTIMPL; }
	STDMETHOD( BuildActionMap )( LPDIACTIONFORMATA, LPCSTR, DWORD ) { return E_NOTIMPL; }
	STDMETHOD( SetActionMap )( LPDIACTIONFORMATA, LPCSTR, DWORD ) { return E_NOTIMPL; }
	STDMETHOD( GetImageInfo )( LPDIDEVICEIMAGEINFOHEADERA ) { return E_NOTIMPL; }
};

static Device _oDevice;

struct Input : IDirectInput8A {
	STDMETHOD( QueryInterface )( REFIID, void ** ) { return E_NOTIMPL; }
	STDMETHOD_( ULONG, AddRef )() { return 1; }
	STDMETHOD_( ULONG, Release )() { return 0; }
	STDMETHOD( CreateDevice )( REFGUID, LPDIRECTINPUTDEVICE8A *ppoDevice, LPUNKNOWN ) { *ppoDevice = &_oDevice; return DI_OK; }
	STDMETHOD( EnumDevices )( DWORD, LPDIENUMDEVICESCALLBACKA pfnCallback, LPVOID pParam, DWORD )
	{
		DIDEVICEINSTANCEA oInstance;
		oInstance.dwSize = sizeof( oInstance );
		if( _Read() )
		{
			_Instance( &oInstance );
			pfnCallback( &oInstance, pParam );
		}
		return DI_OK;
	}
	STDMETHOD( GetDeviceStatus )( REFGUID ) { return E_NOTIMPL; }
	STDMETHOD( RunControlPanel )( HWND, DWORD ) { return E_NOTIMPL; }
	STDMETHOD( Initialize )( HINSTANCE, DWORD ) { return E_NOTIMPL; }
	STDMETHOD( FindDevice )( REFGUID, LPCSTR, LPGUID ) { return E_NOTIMPL; }
	STDMETHOD( EnumDevicesBySemantics )( LPCSTR, LPDIACTIONFORMATA, LPDIENUMDEVICESBYSEMANTICSCBA, LPVOID, DWORD ) { return E_NOTIMPL; }
	STDMETHOD( ConfigureDevices )( LPDICONFIGUREDEVICESCALLBACK, LPDICONFIGUREDEVICESPARAMSA, DWORD, LPVOID ) { return E_NOTIMPL; }
};

static Input _oInput;

extern "C" __declspec( dllexport ) HRESULT WINAPI DirectInput8Create( HINSTANCE, DWORD, REFIID, LPVOID *ppInterface, LPUNKNOWN )
{
	*ppInterface = &_oInput;
	return DI_OK;
}
