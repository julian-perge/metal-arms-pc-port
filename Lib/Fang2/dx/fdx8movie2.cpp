//////////////////////////////////////////////////////////////////////////////////////
// fdx8movie2.cpp - PC/XBox implementation of Fang movie interface.
//
// Author: Russell Foushee   
//////////////////////////////////////////////////////////////////////////////////////
// THIS CODE IS PROPRIETARY PROPERTY OF SWINGIN' APE STUDIOS, INC.
// Copyright (c) 2002
//
// The contents of this file may not be disclosed to third
// parties, copied or duplicated in any form, in whole or in part,
// without the prior written permission of Swingin' Ape Studios, Inc.
//////////////////////////////////////////////////////////////////////////////////////
// Modification History:
//
// Date     Who         Description
// -------- ----------  --------------------------------------------------------------
// 12/20/02 rfoushee    Created.
//////////////////////////////////////////////////////////////////////////////////////

// Set this define so that our fang types don't get hijacked by bink!
#define RAD_NO_LOWERCASE_TYPES

#include "fmovie2.h"
#include "fres.h"
#include "fdx8.h"
#include "fdx8vid.h"
#include "bink.h"
#include "fclib.h"
#include "fDataStreaming.h"
#include "pc_mods.h"
#include "faudio.h"

#include <math.h>

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
// LOCAL DEFINES

#define _FMOVIE2_INTERNAL_MEMORY_BYTES ( 2*1024*1024 )

#if FANG_PLATFORM_WIN
#define _USE_STREAMING_MEMORY 0
#elif FANG_PLATFORM_XB
#define _USE_STREAMING_MEMORY 1
#endif


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
// LOCAL STRUCTURES

typedef struct {
	char *pszName;
	char *pszPath;
} _MovieTableEntry_t;

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
// LOCAL VARIABLES

// Module.
static BOOL _bModuleStarted;
static BOOL _bModuleInstalled;

// Bink Variables
static _MovieTableEntry_t *_apMovieTable = NULL;
static u32 _uNumMovieTableEntries = 0;
static HBINK _hBink; //handle to the bink movie
static BOOL _bMoviePaused; //is the movie paused?
static BOOL _bNextFrameReady;
static u32 _nSkippedFrames;
static u32 _uPlayFlags = FMOVIE2_PLAYFLAGS_NONE;

//R146: optional destination rect for movies that need to render into the 4:3
//authored canvas (the loading screen) instead of the full back buffer.
static BOOL _bDestRectSet = FALSE;
static s32 _nDestRectLeft = 0;
static s32 _nDestRectTop = 0;
static u32 _uDestRectW = 0;
static u32 _uDestRectH = 0;

//Movie scaling: 0 = fit (preserve aspect), 1 = fill (cover, crop),
//2 = stretch (fill, distort). Set from [Video] MovieScaling.
int FMovie2_nScalingMode = 0;

//Bink writes each frame here at its native size and the GPU scales it. A managed
//texture survives device Reset and is lockable, which is all Bink needs.
static IDirect3DTexture8 *_pMovieTexture = NULL;
static u32 _uMovieTextureW = 0;
static u32 _uMovieTextureH = 0;

#if !_USE_STREAMING_MEMORY
//windows management variables
static u32 _nInternalMemoryBase; //the base address to the internal memory
static u32 _nCurrentMemoryHead; //the address to the head of the available memory from the internal chunk
static u32 _nNumMemoryAllocations; //the number of chunks of memory Bink has currently taken.
#endif

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
// LOCAL FUNCTIONS

static void* RADLINK _MovieAlloc ( U32 uNumBytes );
static void  RADLINK _MovieFree ( void* pMemToFree );

static BOOL _BuildMovieFilenameTable( cchar *pszBasePath, BOOL bScanSubDirs );
static BOOL _SearchDirectories ( cchar *pszBasePath, BOOL bScanSubDirs, 
							    _MovieTableEntry_t *apTableHead, u32 *puNumTableEntries ); 

#if FANG_PLATFORM_WIN
static BOOL _BltWinFrame( void );
#else
static BOOL _BltXBoxFrame( void );
#endif


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
// PUBLIC INTERFACE FUNCTIONS

BOOL fmovie2_ModuleStartup( void ) {
	FASSERT_MSG( ( ! _bModuleStarted ), "[ FMOVIE2 ] Error: Module already initialized !!!" );

	_bModuleStarted   = TRUE;
	_bModuleInstalled = FALSE;

	if( Fang_ConfigDefs.pszMovie_BasePathName == NULL ) {
		goto _ExitWithError;
	}

	RADSetMemory( _MovieAlloc, _MovieFree ); //comment in if we want to track memory usage

#if !_USE_STREAMING_MEMORY
	_nInternalMemoryBase = 0;
	_nCurrentMemoryHead = 0;
	_nNumMemoryAllocations = 0;
#endif

	_apMovieTable = NULL;
	_uNumMovieTableEntries = 0;

	//BINK VARIABLES (these variables are protected by the Mutex Object)
	_hBink = NULL;
	_bNextFrameReady = FALSE;
	_bMoviePaused = FALSE;
	_nSkippedFrames = 0;

	_apMovieTable = NULL;

	//success
	return TRUE;

	//FAILURE
	_ExitWithError:
	DEVPRINTF( "[ FMOVIE2 ] INFO: System Failed to Startup -- Will continue to run without movie support!\n");
	return TRUE;
} //fmovie2_ModuleStartup


void fmovie2_ModuleShutdown( void ) {

	fmovie2_Uninstall();

	if( _pMovieTexture ) {
		_pMovieTexture->Release();
		_pMovieTexture = NULL;
	}
	_uMovieTextureW = _uMovieTextureH = 0;

	_apMovieTable = NULL;
	_uNumMovieTableEntries = 0;

#if !_USE_STREAMING_MEMORY
	_nInternalMemoryBase = 0;
	_nCurrentMemoryHead = 0;
	_nNumMemoryAllocations = 0;
#endif

	_bModuleStarted = FALSE;

} //fmovie2_ModuleShutdown


FMovie2_Error_e fmovie2_Install( void ) {

	FASSERT_MSG( _bModuleStarted,     "[ FMOVIE2 ] Error: System not started !!!" );
	FASSERT_MSG( ! _bModuleInstalled, "[ FMOVIE2 ] Error: System already installed !!!" );

	// Declared up here so the 'goto _ExitWithError' below does not jump across
	// its initialisation, which C++ forbids (MSVC allowed it).
	BOOL bScanSubDirs = TRUE;

	//set up sound support (if running windows)
	//sound support on XBOX is automatically supported.
#if FANG_PLATFORM_WIN
	//first, set up bink
	if( !BinkSoundUseDirectSound( 0 ) )
	{
		DEVPRINTF( "[ FMOVIE2 ] Error %u: BinkSoundUseDirectSound failed !!!\n", __LINE__ );
		goto _ExitWithError;
	}
#endif

	// Unload all of the default converters and then just load the ones we need.
#if FANG_PLATFORM_XB
	BinkUnloadConverter( BINKCONVERTERSALL );
	BinkLoadConverter( BINKSURFACE32 );
#endif

	//next, scan the directory system for movies
	if( ! _BuildMovieFilenameTable ( Fang_ConfigDefs.pszMovie_BasePathName, bScanSubDirs ) ) {
		//not a catastrophic issue, just bail out.
		goto _ExitWithError;
	}

	//check to see if we have any movies to play.  If we don't then don't grab memory!
	if( _uNumMovieTableEntries == 0 && !pcmods_HasMovies() )
		return FMOVIE2_NO_ERROR;

#if !_USE_STREAMING_MEMORY
	//grab memory here for parceling out to bink as needed
	//get a resource frame pointer
	FResFrame_t ResFrame;
	ResFrame = fres_GetFrame();
	_nInternalMemoryBase = ( u32 ) fres_Alloc( _FMOVIE2_INTERNAL_MEMORY_BYTES );
	if( _nInternalMemoryBase == 0 ){
		goto _ExitWithError;
	}
	_nCurrentMemoryHead = _nInternalMemoryBase;
#endif


	_bModuleInstalled = TRUE;
	return FMOVIE2_NO_ERROR;

	//FAILURE
	_ExitWithError:
	DEVPRINTF( "[ FMOVIE2 ] INFO: System Failed to Initialize -- Will continue to run without movie support!\n");
    return FMOVIE2_NO_ERROR; //Right now, the movie system failing to install is not catastrophic    
} // fmovie2_Install


void fmovie2_Uninstall( void ) {
	//this routine is responsible for cleaning up the system
	//at uninstall time...

	if( ! _bModuleInstalled ) 
		return;

	fmovie2_Unload();

#if !_USE_STREAMING_MEMORY
	_nInternalMemoryBase = NULL;
	_nCurrentMemoryHead = NULL;
	_nNumMemoryAllocations = 0;
#endif

	_bModuleInstalled = FALSE;

} // fmovie2_Uninstall



BOOL fmovie2_IsInstalled( void ) {
	return _bModuleInstalled;
} // fmovie2_IsInstalled


void fmovie2_Play( cchar *pszFileName, f32 fVolume, cu32 uPlayFlags ) {

	//This routine starts the process to play movies and currently spews 
	//them to the backbuffer.

	_uPlayFlags = uPlayFlags;

	//A future version of this may accept a texture pointer which
	//overrides output to the frame buffer and writes the data to
	//the texture instead. 
#if FANG_PLATFORM_XB
	D3DSurface *pDX8BackBuffer;
#else
	IDirect3DSurface8 *pDX8BackBuffer;
#endif
	D3DSURFACE_DESC BackBufferSurfaceDesc;

	if( !_bModuleInstalled )
		return;

	if( _hBink ) {
		//we have a movie already loaded... Error out!
		DEVPRINTF( "[ FMOVIE2 ] Error : Attempting to Load a new Bink Movie with an Existing Movie still loaded!\n");
		return;
	}

	//search the MovieFilenameTable to see if this movie is in our table...
	_MovieTableEntry_t *pMovieEntry = NULL;
	for( u32 ui=0; ui<_uNumMovieTableEntries; ui++ ) {
		if( !fclib_stricmp( _apMovieTable[ ui ].pszName, pszFileName ) ) {
			//we found a filename match... record off this structure and break out!
			pMovieEntry = &_apMovieTable[ ui ];
			break;
		}
	}

	char szFullMoviePathName[ MAX_PATH ];
	const BOOL bModMovie = pcmods_ResolveMedia( pszFileName, szFullMoviePathName, sizeof( szFullMoviePathName ) );
	if( !bModMovie ) {
		if( !pMovieEntry ) {
			DEVPRINTF( "[ FMOVIE2 ] Error : Couldn't find movie file %s in Movie Filename Table!\n", pszFileName );
			return;
		}
		//if we are here, we found this filename in the movie table, lets construct the filename and load it!
		fclib_strcpy( szFullMoviePathName, pMovieEntry->pszPath );
		fclib_strcat( szFullMoviePathName, pMovieEntry->pszName );
	} else {
		DEVPRINTF( "PORT-MODS movie override %s\n", szFullMoviePathName );
	}

	BOOL bFilenameLocalized = ffile_LocalizeFilename( szFullMoviePathName, FALSE ); //DO NOT RENAME FILE, JUST DETERMINE IF IT'S LOCALIZED

#if _USE_STREAMING_MEMORY
	FDS_StreamMgr.LockCache();
#endif

	u32 uFlags = 0;
	if( _uPlayFlags & FMOVIE2_PLAYFLAGS_LOADENTIREMOVIEINTOMEMORY )
		uFlags |= BINKPRELOADALL;

	// Next, check to see if we need to do any localization specific work
	if( bFilenameLocalized ) { 
		// We have to change the Bink track ID to the localized track ID, 
		// which happens to be the same ID as the Language Character itself.  (Spiffy, eh?)
		char cLanguageChar, cAudioLanguageChar;
		U32 nSoundTrack;
		ffile_GetLanguageChars( &cLanguageChar, &cAudioLanguageChar );
		nSoundTrack = (u32) cLanguageChar;
		BinkSetSoundTrack( 1, &nSoundTrack );

		// Next, let bink know that it needs to honor this reqest
		uFlags |= BINKSNDTRACK;
	}

	_hBink = BinkOpen( szFullMoviePathName, uFlags );
	if( !_hBink ) {
		//there was an error loading the bink file.
		DEVPRINTF( "[ FMOVIE2 ] Error : Couldn't load movie file %s\n", szFullMoviePathName );
		DEVPRINTF( "[ FMOVIE2 ] Error (cont) : %s\n", BinkGetError() );

#if _USE_STREAMING_MEMORY
		FDS_StreamMgr.UnlockCache();
#endif

		return;
	}

	//make sure the movie is no larger than the full screen buffer
//	CFTexInst *pFullscreenTex = fsh_GetFullScrTexture();
//	FTexDef_t *pTexDef = pFullscreenTex->GetTexDef();
//	if( ( _hBink->Width > pTexDef->TexInfo.nTexelsAcross) || 
//	    (_hBink->Height > pTexDef->TexInfo.nTexelsDown ) ) {


	//Get the backbuffer for determining attributes and flags
	if( FAILED( FDX8_pDev->GetBackBuffer( 0, D3DBACKBUFFER_TYPE_MONO, &pDX8BackBuffer ) ) ) {
		DEVPRINTF( "[ FMOVIE2 ] Error : Could not get DX8 Backbuffer!\n");
		fmovie2_Unload();
		return;
	}

	if( FAILED( pDX8BackBuffer->GetDesc( &BackBufferSurfaceDesc ) ) ) {
		DEVPRINTF( "[ FMOVIE2 ] Error : Could not get DX8 Backbuffer Description!\n");
        pDX8BackBuffer->Release();
		fmovie2_Unload();
		return;
	}
    pDX8BackBuffer->Release();

	if( ( _hBink->Width > BackBufferSurfaceDesc.Width ) || 
	    ( _hBink->Height > BackBufferSurfaceDesc.Height ) ) {
		DEVPRINTF( "[ FMOVIE2 ] Error : Movie %s larger than fullscreen texture surface.  Unloading Movie!\n", szFullMoviePathName );
		fmovie2_Unload();
		return;
	}

	//last thing to do is set the volume (clamp it to valid ranges first)...
	FMATH_CLAMPMIN( fVolume, 0.0f );
	FMATH_CLAMPMAX( fVolume, 1.0f );
	// The music volume setting scales movie sound as it scales a music stream. fdx8audio maps a unit volume v to
	// 25 * log10( v ) dB, which is an amplitude of v^1.25, and Bink volume is an amplitude.
	fVolume *= powf( FAudio_fMasterMusicUnitVol, 1.25f );
	BinkSetVolume( _hBink, 0, (s32) ( fVolume * 32768 ) ); //Bink volume ranges from 0 to 32768

	//SUCCESS!
	_bMoviePaused = FALSE;
	_bNextFrameReady = TRUE; //have the Work() function decompress the first frame of the video
	_nSkippedFrames = 0;
	_bDestRectSet = FALSE;
}


void fmovie2_SetDestinationRect( s32 nLeft, s32 nTop, u32 nWidth, u32 nHeight ) {
	_nDestRectLeft = nLeft;
	_nDestRectTop = nTop;
	_uDestRectW = nWidth;
	_uDestRectH = nHeight;
	_bDestRectSet = ( nWidth > 0 && nHeight > 0 );
}

void fmovie2_ClearDestinationRect( void ) {
	_bDestRectSet = FALSE;
}


void fmovie2_Pause( BOOL bPaused ) {
	if( !_bModuleInstalled )
		return;

	_bMoviePaused = bPaused;

	if( _hBink ) {
		BinkPause( _hBink, _bMoviePaused );	
	}
}

void fmovie2_Unload( void ) {

	if( !_bModuleInstalled )
		return;

	if( _hBink ) {
		BinkClose( _hBink );
		DEVPRINTF( "[ FMOVIE2 ] Info : Unloading Bink Movie -- Num Skipped Frames = %d\n", _nSkippedFrames);
	}

#if _USE_STREAMING_MEMORY
	FDS_StreamMgr.UnlockCache();
#endif

	_hBink = 0;
	_bMoviePaused = FALSE;
	_bNextFrameReady = FALSE;
	_nSkippedFrames = 0;
	_bDestRectSet = FALSE;
}


FMovie2Status_e fmovie2_GetStatus( void ) {
	//This routine will tell the App what the status 
	//of the movie system is...
	if( !_bModuleInstalled )
		return FMOVIE2_STATUS_UNLOADED;

	FMovie2Status_e nRetVal = FMOVIE2_STATUS_PLAYING;
	if( !_hBink )
		nRetVal = FMOVIE2_STATUS_UNLOADED;
	else if( _bMoviePaused ) 
		nRetVal = FMOVIE2_STATUS_PAUSED;

	return nRetVal;
}


BOOL fmovie2_MovieExists( cchar* pszFileName ) {
	BOOL bRetVal = FALSE;
	char szModMovie[MAX_PATH];
	if( pcmods_ResolveMedia( pszFileName, szModMovie, sizeof( szModMovie ) ) ) return TRUE;
	//search the MovieFilenameTable to see if this movie is in our table...
	_MovieTableEntry_t *pMovieEntry = NULL;
	for( u32 ui=0; ui<_uNumMovieTableEntries; ui++ ) {
		if( !fclib_stricmp( _apMovieTable[ ui ].pszName, pszFileName ) ) {
			//we found a filename match...
			bRetVal = TRUE;
			break;
		}
	}
	return bRetVal;
}



BOOL fmovie2_Draw( BOOL bBlockTillNextFrame ) {
	//this routine should get called by the game loop once a frame when movies are playing.
	// a) block until next frame movie frame is ready for display (unless paused or bBlockTillNextFrame == FALSE)
	// b) blit the current frame to the framebuffer
	// c) check to see if the last frame has been displayed.
	//    if so, terminate and unload the current movie, unless FMOVIE2_PLAYFLAGS_LOOPING is set.

	if( !_bModuleInstalled )
		return TRUE;

	BOOL bUnloadMovie = FALSE;
	if( _hBink ) {

		//if we are here, we are ready to decompress the next frame...
		if( _bNextFrameReady && !_bMoviePaused )
			_nSkippedFrames += BinkDoFrame( _hBink );

		//now transfer the current frame image to the frame buffer
#if FANG_PLATFORM_WIN
		if( !_BltWinFrame() ) {
			fmovie2_Unload();
			return FALSE;
		}
#endif
#if FANG_PLATFORM_XB
		if( !_BltXBoxFrame() ) {
			fmovie2_Unload();
			return FALSE;
		}
#endif

		//check to see if we have played our last frame
		//if so, set the unload flag

		if( _bNextFrameReady && !_bMoviePaused ) {
			if ( !(_uPlayFlags & FMOVIE2_PLAYFLAGS_LOOPING ) && ( _hBink->FrameNum == _hBink->Frames ) ) 
				bUnloadMovie = TRUE;
			else
				BinkNextFrame( _hBink );
		}
		BOOL bWaiting = FALSE;
		while( ( bWaiting = BinkWait( _hBink ) ) && !_bMoviePaused && bBlockTillNextFrame ) { };

		_bNextFrameReady = !bWaiting;
	}

	//last thing to do is check to see if we need to unload the movie
	if( bUnloadMovie )
		fmovie2_Unload();

	return TRUE;
}

BOOL fmovie2_TimeToDraw( void ) {
	if( !_bModuleInstalled || !_hBink )
		return FALSE;

	BOOL bWaiting = BinkWait( _hBink );
	
	if( !_bNextFrameReady )
		_bNextFrameReady = !bWaiting;
	
	return _bNextFrameReady;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
// PRIVATE IMPLEMENTATION FUNCTIONS

void* RADLINK _MovieAlloc ( U32 uNumBytes ) {

#if !_USE_STREAMING_MEMORY
	FASSERT( _nInternalMemoryBase != 0 );
	FASSERT( _nCurrentMemoryHead != 0 );

	//make sure we have enough memory to grant this request
	if( ( _nCurrentMemoryHead + uNumBytes ) > ( _nInternalMemoryBase + _FMOVIE2_INTERNAL_MEMORY_BYTES ) ) {
		//too much memory is being requested... we gotta abort this movie and notify !!!
		DEVPRINTF( "[ FMOVIE2 ] _MovieAlloc ERROR -- Requesting %d bytes, only have %d available\n",
			uNumBytes, _nInternalMemoryBase + _FMOVIE2_INTERNAL_MEMORY_BYTES - _nCurrentMemoryHead );
		return ( void* )-1;
	}

	//if we are here, then we need to grant a chunk of memory and update our head 
	void* pMemory = ( void* )fang_Ptr( _nCurrentMemoryHead );
	_nCurrentMemoryHead  += uNumBytes;
	_nNumMemoryAllocations++;
#else 
	// I know this cast down below is really kind of a no-no, but Bink has it's 
	// own definition of what a u32 is, and it doesn't jive with fang's version
	// of a u32.  So, I do this to get around the problem
	void* pMemory = FDS_StreamMgr.AllocFromCache( uNumBytes );
#endif

	DEVPRINTF( "[ FMOVIE2 ] _MovieAlloc -- Address %X, %d bytes\n", pMemory, uNumBytes );
	return pMemory; 
}


void RADLINK _MovieFree ( void* pMemToFree ) {
#if !_USE_STREAMING_MEMORY
	//this is a hack memory tracking system which just tracks the NUMBER of memory allocations
	//made and then freed.  When the total number of allocations reaches zero, then
	//the _nCurrentMemoryHead value is reset back to the _nInternalMemoryBase value.
	FASSERT( _nNumMemoryAllocations > 0 );

	_nNumMemoryAllocations--;

	if(_nNumMemoryAllocations == 0)
        _nCurrentMemoryHead = _nInternalMemoryBase;
#endif

	DEVPRINTF( "[ FMOVIE2 ] _MovieFree -- %X\n", pMemToFree );
}


BOOL _BuildMovieFilenameTable( cchar *pszBasePath, BOOL bScanSubDirs ) {
	//This routine will scan the root path (and possibly subdirs) for bink files TWO TIMES.
	//1 - This first scan will return the number of valid files found.
	//2 - next, we will allocate the appropriate memory for the table, and then
	//3 - scan again, this time filling in the table data as we find the valid files...

	FResFrame_t ResFrame;

	//check to make sure table is not already created
	if ( _apMovieTable || _uNumMovieTableEntries ) {
		//we already have scanned for movie entries... too bad!
		DEVPRINTF( "[ FMOVIE2 ] fmovie2_InitMovieFilenameTable -- Already previously initialized Filename Table!" );
		return FALSE;
	}

	//if we are here, we have not yet scanned for movies
	// grab memory frames...
	ResFrame = fres_GetFrame();

	//make the first scan
    BOOL bSuccess = _SearchDirectories( pszBasePath, bScanSubDirs, NULL, &_uNumMovieTableEntries ); 
	if( !bSuccess ) { // we had a scan error, return FALSE
		return FALSE;
	}

	if( _uNumMovieTableEntries == 0 ) { //no movies found, just return out
		return TRUE;
	}

	//next, allocate the Table memory and zero out
	_apMovieTable = ( _MovieTableEntry_t* ) fres_AllocAndZero( sizeof( _MovieTableEntry_t ) * _uNumMovieTableEntries );
	if( _apMovieTable == NULL ) {
		DEVPRINTF( "[ FMOVIE2 ] fmovie2_InitMovieFilenameTable -- Not enough memory to create Filename Table!" );
		fres_ReleaseFrame( ResFrame );
		return FALSE;
	}

	//now, do a second scan, this time filling in the information in the table as we go
	bSuccess = _SearchDirectories( pszBasePath, bScanSubDirs, _apMovieTable, &_uNumMovieTableEntries );
	if( !bSuccess ) {
		fres_ReleaseFrame ( ResFrame );
		return FALSE;
	}

	return TRUE;
}



BOOL _SearchDirectories ( cchar *pszBasePath, BOOL bScanSubDirs, 
						  _MovieTableEntry_t *apTableHead, u32 *puNumTableEntries ) 
{ 
	//this routine will scan the base directory (and possibly subdirectories)
	//for bink files.  If valid apTableHead and puNumTableEntries variables are
	//passed in, then this routine will also allocate memory and fill out the table
	//entries for tables as the search progresses.

	*puNumTableEntries = 0;
	WIN32_FIND_DATAA FindData;
	HANDLE hFind;
	char szSearchBasePath[ MAX_PATH ];
	
	//first, copy the base path into the search base path local variable
	fclib_strcpy( szSearchBasePath, pszBasePath );
	//next, check to see if it has a trailing backslash (for search purposes)
	u32 uSearchBasePathLength = fclib_strlen( szSearchBasePath );
	if( szSearchBasePath[ uSearchBasePathLength - 1 ] != '\\' )
		fclib_strcat( szSearchBasePath, "\\" );

	//now, append the wildcard character to the search string as well
	fclib_strcat( szSearchBasePath, "*" );

	//now, start the directory search
	hFind = FindFirstFileA( szSearchBasePath, &FindData );
    if( INVALID_HANDLE_VALUE == hFind ) {
		//no files found
		return TRUE;
    }
    else {
        do {
			if( bScanSubDirs && ( FindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) ) {
				//we found a directory, make sure it's not the '.' or the ".." directory...
				if( fclib_strcmp( FindData.cFileName, "." ) && fclib_strcmp( FindData.cFileName, ".." ) ) {
					//recursively call this routine and search this directory
					char szSubDirFullPath[ MAX_PATH ];
					u32 uSubDirNumTableEntries = 0;

					//construct the full path for this subdirectory
					fclib_strcpy( szSubDirFullPath, szSearchBasePath );
					char* pszTrailingStar = &szSubDirFullPath[ fclib_strlen( szSubDirFullPath ) - 1 ];
					//now append the subdirectory name on top of the trailing star search wildcard
					fclib_strcpy( pszTrailingStar, FindData.cFileName );

					_MovieTableEntry_t *apSubDirTableHead = NULL;
					if( apTableHead )
						apSubDirTableHead = &apTableHead[ *puNumTableEntries ];
					_SearchDirectories( szSubDirFullPath, bScanSubDirs, apSubDirTableHead, &uSubDirNumTableEntries );
					*puNumTableEntries += uSubDirNumTableEntries;
				}
			}
			if( !( FindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) ) {
				//this is a valid filename.  We COULD check the final 4
				//characters in the filename (the extention) for a .BIK
				//ending if it's desired... 
				//Right now, just add the filename to the list and make an 
				//internal rule that only Bink files can be in the directories 
				//we search.
				if( apTableHead ) {
					//memory needs to be allocated to store the filename in...
					u32 uFilenameLengthPlusNull = fclib_strlen( FindData.cFileName ) + 1;
					char* pszFileName = ( char* ) fres_Alloc( uFilenameLengthPlusNull );
					if( !pszFileName ) { //error allocating memory...
						DEVPRINTF( "[ FMOVIE2 ] _SearchDirectories -- Not enough memory to create Filename string!" );
				        FindClose( hFind );
						return FALSE;
					}
					fclib_strcpy ( pszFileName, FindData.cFileName );
					apTableHead[ *puNumTableEntries ].pszName = pszFileName;

					//now, construct the BASE PATH.  Put a null character in that
					//final trailing backslash for the next bit of work
					u32 uBasePathLengthPlusNull = fclib_strlen( szSearchBasePath );
					char* pszBasePath = ( char* ) fres_Alloc( uBasePathLengthPlusNull );
					if( !pszBasePath ) { //error allocating memory...
						DEVPRINTF( "[ FMOVIE2 ] _SearchDirectories -- Not enough memory to create BasePath string!" );
				        FindClose( hFind );
						return FALSE;
					}
					fclib_strncpy ( pszBasePath, szSearchBasePath, uBasePathLengthPlusNull );
					pszBasePath[ uBasePathLengthPlusNull - 1] = 0; //append the trailing null over the '*' char
					apTableHead[ *puNumTableEntries ].pszPath = pszBasePath;
				}
                //lastly, increment the number of table entries...
				(*puNumTableEntries)++;
			}
        } while( FindNextFileA( hFind, &FindData ) );

        // Close the find handle.
        FindClose( hFind );
    }

	return TRUE;
}



#if FANG_PLATFORM_WIN
//A managed texture survives a device Reset without any extra callback and is
//lockable, which is exactly what the Bink copy needs.
static BOOL _MovieTextureEnsure( u32 uW, u32 uH )
{
	if( _pMovieTexture && _uMovieTextureW == uW && _uMovieTextureH == uH ) {
		return TRUE;
	}
	if( _pMovieTexture ) {
		_pMovieTexture->Release();
		_pMovieTexture = NULL;
	}
	_uMovieTextureW = _uMovieTextureH = 0;

	HRESULT hr = FDX8_pDev->CreateTexture( uW, uH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
		&_pMovieTexture );
	if( FAILED( hr ) ) {
		DEVPRINTF( "[ FMOVIE2 ] Error : could not create %ux%u movie texture, hr=0x%08X\n",
			uW, uH, (unsigned)hr );
		return FALSE;
	}

	_uMovieTextureW = uW;
	_uMovieTextureH = uH;
	return TRUE;
}

//Black the whole back buffer and draw the movie texture into the given rect of
//it. The rest stays black, which makes the fit bars. The draw is bracketed by a
//D3DSBT_ALL state block so the engine's own state cache is not disturbed;
//the back buffer and viewport are restored explicitly as well.
static BOOL _MovieDrawQuad( IDirect3DTexture8 *pTexture, u32 uBackW, u32 uBackH,
	f32 fDstL, f32 fDstT, f32 fDstR, f32 fDstB,
	f32 fU0, f32 fV0, f32 fU1, f32 fV1 )
{
	//D3D8 state blocks are opaque tokens, not objects (that is D3D9).
	DWORD dwStateToken = 0;
	if( FAILED( FDX8_pDev->CreateStateBlock( D3DSBT_ALL, &dwStateToken ) ) ) {
		DEVPRINTF( "[ FMOVIE2 ] Error : could not capture state for the movie quad.\n" );
		return FALSE;
	}

	IDirect3DBaseTexture8 *pOldTexture = NULL;
	IDirect3DSurface8 *pOldRT = NULL;
	IDirect3DSurface8 *pOldDS = NULL;
	D3DVIEWPORT8 oOldViewport;
	DWORD dwOldVS = 0, dwOldPS = 0;

	FDX8_pDev->GetTexture( 0, &pOldTexture );
	FDX8_pDev->GetRenderTarget( &pOldRT );
	FDX8_pDev->GetDepthStencilSurface( &pOldDS );
	FDX8_pDev->GetViewport( &oOldViewport );
	FDX8_pDev->GetVertexShader( &dwOldVS );
	FDX8_pDev->GetPixelShader( &dwOldPS );

	IDirect3DSurface8 *pBackBuffer = NULL;
	FDX8_pDev->GetBackBuffer( 0, D3DBACKBUFFER_TYPE_MONO, &pBackBuffer );
	if( pBackBuffer ) {
		FDX8_pDev->SetRenderTarget( pBackBuffer, FDX8_pSurfDepthStencil );
	}

	D3DVIEWPORT8 oViewport = { 0, 0, uBackW, uBackH, 0.0f, 1.0f };
	FDX8_pDev->SetViewport( &oViewport );
	FDX8_pDev->Clear( 0, NULL, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0 );

	FDX8_pDev->SetVertexShader( D3DFVF_XYZRHW | D3DFVF_TEX1 | D3DFVF_TEXCOORDSIZE2(0) );
	FDX8_pDev->SetPixelShader( 0 );
	FDX8_pDev->SetTexture( 0, pTexture );

	FDX8_pDev->SetRenderState( D3DRS_ZENABLE, FALSE );
	FDX8_pDev->SetRenderState( D3DRS_ZWRITEENABLE, FALSE );
	FDX8_pDev->SetRenderState( D3DRS_CULLMODE, D3DCULL_NONE );
	FDX8_pDev->SetRenderState( D3DRS_FILLMODE, D3DFILL_SOLID );
	FDX8_pDev->SetRenderState( D3DRS_VERTEXBLEND, D3DVBF_DISABLE );
	FDX8_pDev->SetRenderState( D3DRS_INDEXEDVERTEXBLENDENABLE, FALSE );
	FDX8_pDev->SetRenderState( D3DRS_LIGHTING, FALSE );
	FDX8_pDev->SetRenderState( D3DRS_FOGENABLE, FALSE );
	FDX8_pDev->SetRenderState( D3DRS_ALPHABLENDENABLE, FALSE );
	FDX8_pDev->SetRenderState( D3DRS_ALPHATESTENABLE, FALSE );
	FDX8_pDev->SetRenderState( D3DRS_STENCILENABLE, FALSE );
	FDX8_pDev->SetRenderState( D3DRS_CLIPPING, FALSE );
	FDX8_pDev->SetRenderState( D3DRS_COLORWRITEENABLE, 0x0000000F );

	FDX8_pDev->SetTextureStageState( 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1 );
	FDX8_pDev->SetTextureStageState( 0, D3DTSS_COLORARG1, D3DTA_TEXTURE );
	FDX8_pDev->SetTextureStageState( 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1 );
	FDX8_pDev->SetTextureStageState( 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE );
	FDX8_pDev->SetTextureStageState( 0, D3DTSS_TEXCOORDINDEX, 0 );
	FDX8_pDev->SetTextureStageState( 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE );
	for( u32 i = 1; i < 8; i++ ) {
		FDX8_pDev->SetTextureStageState( i, D3DTSS_COLOROP, D3DTOP_DISABLE );
		FDX8_pDev->SetTextureStageState( i, D3DTSS_ALPHAOP, D3DTOP_DISABLE );
	}

	//D3D8 has no sampler-state objects; filtering lives in the texture stage.
	FDX8_pDev->SetTextureStageState( 0, D3DTSS_MINFILTER, D3DTEXF_LINEAR );
	FDX8_pDev->SetTextureStageState( 0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR );
	FDX8_pDev->SetTextureStageState( 0, D3DTSS_MIPFILTER, D3DTEXF_NONE );
	FDX8_pDev->SetTextureStageState( 0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP );
	FDX8_pDev->SetTextureStageState( 0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP );

	//D3D8 puts the centre of a pixel at whole coordinates, so without this the
	//picture is half a pixel off to the right and down.
	fDstL -= 0.5f; fDstT -= 0.5f; fDstR -= 0.5f; fDstB -= 0.5f;

	struct { f32 x, y, z, rhw, u, v; } aVertices[4] = {
		{ fDstL, fDstT, 0.0f, 1.0f, fU0, fV0 },
		{ fDstR, fDstT, 0.0f, 1.0f, fU1, fV0 },
		{ fDstL, fDstB, 0.0f, 1.0f, fU0, fV1 },
		{ fDstR, fDstB, 0.0f, 1.0f, fU1, fV1 }
	};
	const HRESULT hr = fdx8_DrawPrimitiveUP( D3DPT_TRIANGLESTRIP, 2, aVertices,
		sizeof(aVertices[0]) );
	if( FAILED( hr ) ) {
		DEVPRINTF( "[ FMOVIE2 ] Error : movie quad draw failed, hr=0x%08X\n", (unsigned)hr );
	}

	//Apply() puts back the state captured above; release the saved surfaces
	//after it, because Apply() may re-bind them.
	//Unconditional: stage 0 may have been unbound (NULL) before the movie, and
	//a state block does not necessarily capture texture bindings.
	FDX8_pDev->SetTexture( 0, pOldTexture );
	FDX8_pDev->SetViewport( &oOldViewport );
	FDX8_pDev->ApplyStateBlock( dwStateToken );
	FDX8_pDev->DeleteStateBlock( dwStateToken );
	if( pOldRT ) {
		FDX8_pDev->SetRenderTarget( pOldRT, pOldDS );
	}
	FDX8_pDev->SetVertexShader( dwOldVS );
	FDX8_pDev->SetPixelShader( dwOldPS );
	if( pOldTexture ) pOldTexture->Release();
	if( pOldRT ) pOldRT->Release();
	if( pOldDS ) pOldDS->Release();
	if( pBackBuffer ) pBackBuffer->Release();

	return SUCCEEDED( hr );
}

//Copy the Bink frame into a texture of its own size and let the GPU scale it.
//Scaling on the CPU took longer than a movie frame lasts at 3840x2160.
static BOOL _MovieDrawNativeTexture( u32 uBackW, u32 uBackH,
	s32 nDstL, s32 nDstT, u32 nDstW, u32 nDstH )
{
	if( nDstW == 0 || nDstH == 0 ) {
		return TRUE;
	}
	if( !_MovieTextureEnsure( _hBink->Width, _hBink->Height ) ) {
		return FALSE;
	}

	D3DLOCKED_RECT LockedTex;
	if( FAILED( _pMovieTexture->LockRect( 0, &LockedTex, NULL, 0 ) ) ) {
		DEVPRINTF( "[ FMOVIE2 ] Error : Failed Lock of the movie texture!\n" );
		return FALSE;
	}
	BinkCopyToBuffer( _hBink, LockedTex.pBits, LockedTex.Pitch, _hBink->Height,
		0, 0, BINKSURFACE32 | BINKCOPYALL );
	if( FAILED( _pMovieTexture->UnlockRect( 0 ) ) ) {
		DEVPRINTF( "[ FMOVIE2 ] Error : Failed Unlock of the movie texture!\n" );
		return FALSE;
	}

	const f32 fSrcW = (f32)_hBink->Width;
	const f32 fSrcH = (f32)_hBink->Height;
	f32 fDstL = (f32)nDstL, fDstT = (f32)nDstT;
	f32 fDstR = (f32)nDstL + (f32)nDstW;
	f32 fDstB = (f32)nDstT + (f32)nDstH;
	f32 fU0 = 0.0f, fV0 = 0.0f, fU1 = 1.0f, fV1 = 1.0f;

	if( FMovie2_nScalingMode == 1 ) {
		//fill (cover, crop): draw the whole rect, crop the source.
		f32 fScale = FMATH_MAX( (f32)nDstW / fSrcW, (f32)nDstH / fSrcH );
		f32 fVisW = (f32)nDstW / fScale;
		f32 fVisH = (f32)nDstH / fScale;
		fU0 = ( ( fSrcW - fVisW ) * 0.5f ) / fSrcW;
		fV0 = ( ( fSrcH - fVisH ) * 0.5f ) / fSrcH;
		fU1 = fU0 + fVisW / fSrcW;
		fV1 = fV0 + fVisH / fSrcH;
	} else if( FMovie2_nScalingMode != 2 ) {
		//fit (preserve aspect): centre an aspect-correct quad in the rect.
		f32 fScale = FMATH_MIN( (f32)nDstW / fSrcW, (f32)nDstH / fSrcH );
		f32 fDrawW = fSrcW * fScale;
		f32 fDrawH = fSrcH * fScale;
		if( fDrawW < 1.0f ) fDrawW = 1.0f;
		if( fDrawH < 1.0f ) fDrawH = 1.0f;
		fDstL += ( (f32)nDstW - fDrawW ) * 0.5f;
		fDstT += ( (f32)nDstH - fDrawH ) * 0.5f;
		fDstR = fDstL + fDrawW;
		fDstB = fDstT + fDrawH;
	}
	//stretch (mode 2): use the full rect and the full texture.

	return _MovieDrawQuad( _pMovieTexture, uBackW, uBackH,
		fDstL, fDstT, fDstR, fDstB, fU0, fV0, fU1, fV1 );
}

BOOL _BltWinFrame( void ) {

	//This routine copies the new Bink frame to the back buffer. The frame is
	//scaled from its native size (usually 640x480) to an aspect-correct,
	//centred destination instead of being pasted 1:1 in the middle.

	IDirect3DSurface8 *pDX8BackBuffer;
	D3DSURFACE_DESC BackBufferSurfaceDesc;

	if( FAILED( FDX8_pDev->GetBackBuffer( 0, D3DBACKBUFFER_TYPE_MONO, &pDX8BackBuffer ) ) ) {
		DEVPRINTF( "[ FMOVIE2 ] Error : Could not get DX8 Backbuffer!\n");
		return FALSE;
	}

	if( FAILED( pDX8BackBuffer->GetDesc( &BackBufferSurfaceDesc ) ) ) {
		DEVPRINTF( "[ FMOVIE2 ] Error : Could not get DX8 Backbuffer Description!\n");
        pDX8BackBuffer->Release();
		return FALSE;
	}
	pDX8BackBuffer->Release();

	//R146: default to the full back buffer. The loading screen sets a 4:3
	//destination rect so the movie is pillarboxed with the rest of the UI.
	s32 nDstL = 0, nDstT = 0;
	u32 nDstW = BackBufferSurfaceDesc.Width;
	u32 nDstH = BackBufferSurfaceDesc.Height;
	if( _bDestRectSet ) {
		nDstL = _nDestRectLeft;
		nDstT = _nDestRectTop;
		nDstW = _uDestRectW;
		nDstH = _uDestRectH;
		if( nDstL < 0 ) {
			u32 nCut = (u32)( -nDstL );
			nDstW = ( nDstW > nCut ) ? ( nDstW - nCut ) : 0;
			nDstL = 0;
		}
		if( nDstT < 0 ) {
			u32 nCut = (u32)( -nDstT );
			nDstH = ( nDstH > nCut ) ? ( nDstH - nCut ) : 0;
			nDstT = 0;
		}
		if( (u32)nDstL + nDstW > BackBufferSurfaceDesc.Width ) {
			nDstW = ( (u32)nDstL < BackBufferSurfaceDesc.Width ) ?
				( BackBufferSurfaceDesc.Width - (u32)nDstL ) : 0;
		}
		if( (u32)nDstT + nDstH > BackBufferSurfaceDesc.Height ) {
			nDstH = ( (u32)nDstT < BackBufferSurfaceDesc.Height ) ?
				( BackBufferSurfaceDesc.Height - (u32)nDstT ) : 0;
		}
	}

	return _MovieDrawNativeTexture( BackBufferSurfaceDesc.Width,
		BackBufferSurfaceDesc.Height, nDstL, nDstT, nDstW, nDstH );
}
#endif

#if FANG_PLATFORM_XB
BOOL _BltXBoxFrame( void ) {

	//This routine will lock the XBox Back Buffer and then copy
	//the new frame to the XBox Back Buffer

	//NOTE: THIS ROUTINE ASSUMES THE DATA MUTEX HAS ALREADY BEEN TAKEN!

	D3DSurface *pDX8BackBuffer;
	D3DLOCKED_RECT LockedRect;
	DWORD dwBinkSurfaceType;
	D3DSURFACE_DESC BackBufferSurfaceDesc;

	//Get the backbuffer for determining attributes and flags,
	//as well as Blt'ing on to.
	if( FAILED( FDX8_pDev->GetBackBuffer( 0, D3DBACKBUFFER_TYPE_MONO, &pDX8BackBuffer ) ) ) {
		DEVPRINTF( "[ FMOVIE2 ] Error : Could not get DX8 Backbuffer!\n");
		return FALSE;
	}
	dwBinkSurfaceType = BinkDX8SurfaceType( pDX8BackBuffer );
	if( FAILED( pDX8BackBuffer->GetDesc( &BackBufferSurfaceDesc ) ) ) {
		DEVPRINTF( "[ FMOVIE2 ] Error : Could not get DX8 Backbuffer Description!\n");
        pDX8BackBuffer->Release();
		return FALSE;
	}

	//now, figure out the center position of the movie...
	u32 uX = ( BackBufferSurfaceDesc.Width - _hBink->Width ) / 2;
	u32 uY = ( BackBufferSurfaceDesc.Height - _hBink->Height ) / 2;

	if( FAILED ( pDX8BackBuffer->LockRect( &LockedRect, NULL, D3DLOCK_TILED ) ) ) {
		DEVPRINTF( "[ FMOVIE2 ] Error : Failed Lock of Backbuffer!\n");
        pDX8BackBuffer->Release();
		return TRUE;
	}

	BinkCopyToBuffer( _hBink,
					  LockedRect.pBits,
					  LockedRect.Pitch,
					  _hBink->Height,
					  uX,uY,
					  BINKSURFACE32 | BINKCOPYALL );

	if( FAILED( pDX8BackBuffer->UnlockRect() ) ) {
		DEVPRINTF( "[ FMOVIE2 ] Error : Failed Unlock of Backbuffer!\n");
        pDX8BackBuffer->Release();
		return FALSE;
	}

	pDX8BackBuffer->Release(); //decrement our reference count to the back buffer
	return TRUE;
}
#endif