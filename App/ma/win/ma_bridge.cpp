#include "fang.h"
#include "fpadio.h"
#include "fvid.h"
#include "../level.h"
#include "../player.h"
#include "../wpr_datatypes.h"
#include "../wpr_system.h"
#include "ma_bridge.h"

#include "bridge.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#if !defined(__APPLE__)
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

const auto _StartTime = std::chrono::steady_clock::now();
std::atomic<u32> _uFrames( 0 );
std::string _sLogPath;
std::mutex _PadLock;
bridge::PadState _Pad;

const FPadio_InputID_e _aeAnalog[8] = {
	FPADIO_INPUT_CROSS_BOTTOM,      FPADIO_INPUT_CROSS_RIGHT,       FPADIO_INPUT_CROSS_LEFT,   FPADIO_INPUT_CROSS_TOP,
	FPADIO_INPUT_XB_ABUTTON_BLACK,  FPADIO_INPUT_XB_ABUTTON_WHITE,  FPADIO_INPUT_TRIGGER_LEFT, FPADIO_INPUT_TRIGGER_RIGHT
};

enum { _UP = 1, _DOWN = 2, _LEFT = 4, _RIGHT = 8, _START = 16, _BACK = 32, _STICK_LEFT = 64, _STICK_RIGHT = 128 };

f32 &_Input( FPadio_Sample_t *poSample, FPadio_InputID_e eInput ) {
	return poSample->afInputValues[ eInput - 1 ];
}

void _Press( FPadio_Sample_t *poSample, FPadio_InputID_e eInput, bool bDown ) {
	if( bDown ) {
		_Input( poSample, eInput ) = 1.0f;
	}
}

void _OverlayPad( FPadio_Sample_t *poSample ) {
	bridge::PadState oPad;
	{
		std::lock_guard<std::mutex> lock( _PadLock );
		oPad = _Pad;
	}
	if( !oPad.held ) {
		return;
	}
	for( u32 i = 0; i < 8; ++i ) {
		_Press( poSample, _aeAnalog[i], oPad.analog[i] != 0 );
	}
	_Press( poSample, FPADIO_INPUT_START, ( oPad.buttons & _START ) != 0 );
	_Press( poSample, FPADIO_INPUT_XB_DBUTTON_BACK, ( oPad.buttons & _BACK ) != 0 );
	_Press( poSample, FPADIO_INPUT_XB_DBUTTON_STICK_LEFT, ( oPad.buttons & _STICK_LEFT ) != 0 );
	_Press( poSample, FPADIO_INPUT_XB_DBUTTON_STICK_RIGHT, ( oPad.buttons & _STICK_RIGHT ) != 0 );
	if( oPad.buttons & ( _LEFT | _RIGHT ) ) {
		_Input( poSample, FPADIO_INPUT_DPAD_X ) = ( oPad.buttons & _RIGHT ) ? 1.0f : -1.0f;
	}
	if( oPad.buttons & ( _UP | _DOWN ) ) {
		_Input( poSample, FPADIO_INPUT_DPAD_Y ) = ( oPad.buttons & _UP ) ? 1.0f : -1.0f;
	}
	poSample->bValid = TRUE;
}

void _SetPad( const bridge::PadState &oPad ) {
	std::lock_guard<std::mutex> lock( _PadLock );
	_Pad = oPad;
}

bool _Value( const std::string &sName, double *pfOut ) {
	if( sName == "frame" ) {
		*pfOut = FVid_nSwapCounter;
		return true;
	}
	if( sName == "level" ) {
		*pfOut = Level_nLoadedIndex;
		return true;
	}
	if( sName == "title_screen" || sName == "main_menu" ) {
		const s32 nWanted = ( sName == "title_screen" ) ? WPR_DATATYPES_MODES_MA_DEMO : WPR_DATATYPES_MODES_MAIN_MENU;
		*pfOut = ( wpr_system_nDrawnMode == nWanted ) ? 1.0 : 0.0;
		return true;
	}
	if( Level_nLoadedIndex < 0 || !Player_aPlayer[0].m_pEntityOrig ) {
		return false;
	}
	const CFVec3A &rPos = Player_aPlayer[0].m_pEntityOrig->MtxToWorld()->m_vPos;
	if( sName == "player_x" ) {
		*pfOut = rPos.x;
	} else if( sName == "player_y" ) {
		*pfOut = rPos.y;
	} else if( sName == "player_z" ) {
		*pfOut = rPos.z;
	} else {
		return false;
	}
	return true;
}

std::string _Status( void ) {
#if !defined(__APPLE__)
	const unsigned long uPid = GetCurrentProcessId();
#else
	const unsigned long uPid = static_cast<unsigned long>( getpid() );
#endif
	const double fUptime = std::chrono::duration<double>( std::chrono::steady_clock::now() - _StartTime ).count();
	char szNumbers[96];
	snprintf( szNumbers, sizeof( szNumbers ), ",\"pid\":%lu,\"uptime_s\":%.3f,\"frames\":%u", uPid, fUptime,
		(unsigned)_uFrames.load() );
	return "{\"game\":\"ma\"" + std::string( szNumbers ) + ",\"log\":" + bridge::JsonString( _sLogPath ) + "}";
}

void _FrameBoundary( void ) {
	_uFrames = FVid_nSwapCounter;
	bridge::OnFrame();
	wpr_system_nDrawnMode = -1;
}

void _DeliverFrame( const u8 *pBGRA, s32 nPitch, u32 nWidth, u32 nHeight ) {
	const size_t nRowBytes = static_cast<size_t>( nWidth ) * 4;
	std::vector<unsigned char> aPixels( nRowBytes * nHeight );
	for( u32 i = 0; i < nHeight; ++i ) {
		memcpy( &aPixels[ i * nRowBytes ], pBGRA + static_cast<ptrdiff_t>( i ) * nPitch, nRowBytes );
	}
	bridge::DeliverFrame( std::move( aPixels ), nWidth, nHeight );
}

}  // namespace

void ma_bridge_Start( const char *pszLogPath ) {
	const char *pszOn = getenv( "MA_BRIDGE" );
	if( !pszOn || strcmp( pszOn, "1" ) != 0 ) {
		return;
	}
	_sLogPath = pszLogPath;
	bridge::Config oConfig = { "ma", _Status, NULL, _Value, _SetPad };
	const bool bStarted = bridge::Start( oConfig );
	if( bStarted ) {
		FVid_pfnFrameBoundary = _FrameBoundary;
		FVid_pfnFrameWanted = bridge::FrameWanted;
		FVid_pfnDeliverFrame = _DeliverFrame;
		FPadio_pfnOverlaySample = _OverlayPad;
	}
	const char *pszResult = bStarted ? "[ma] bridge: listening for xbe-drive\n" : "[ma] bridge: could not start\n";
	printf( "%s", pszResult );
	ma_bridge_Log( pszResult );
}

void ma_bridge_Log( const char *pszText ) {
	bridge::AddLogLine( pszText, strlen( pszText ) );
}
