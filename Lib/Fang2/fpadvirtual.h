//////////////////////////////////////////////////////////////////////////////////////
// fpadvirtual.h - The file of the test switch MA_VIRTUAL_PAD, for fdx8padio.cpp and fmacpadio.cpp.
//
// The file holds one line: "seq=<n> lx= ly= rx= ry= lt= rt= mx= buttons=<list>". A key that is missing is 0. The sticks
// have the sign of an SDL axis, so a negative ly is the stick pushed up. The triggers go from 0 to 1. The list holds names
// of _apszFPadVirtualButtons with commas between them. The driver replaces the file with a rename, so one read gives one
// whole state.
//////////////////////////////////////////////////////////////////////////////////////
#ifndef _FPADVIRTUAL_H_
#define _FPADVIRTUAL_H_ 1

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fang.h"
#include "fmath.h"

#define FPADVIRTUAL_BUTTON_COUNT	14

// Each platform has a table of its own inputs in this order.
static cchar *const _apszFPadVirtualButtons[ FPADVIRTUAL_BUTTON_COUNT ] = {
	"A", "B", "X", "Y", "START", "BACK", "LB", "RB", "LS", "RS", "UP", "DOWN", "LEFT", "RIGHT"
};

typedef struct {
	s32 nSeq;
	f32 afSticks[ 4 ];			// lx, ly, rx, ry
	f32 afTriggers[ 2 ];		// lt, rt
	f32 fMouseDX;
	u32 uButtons;				// Bit n: button n of _apszFPadVirtualButtons
	char szButtons[ 128 ];
} FPadVirtual_t;

static BOOL fpadvirtual_ReadLine( cchar *pszPath, char *pszLine, u32 uSize )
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

// Returns TRUE when the file holds a state with a new seq. A file that is missing or has no seq changes nothing.
static BOOL fpadvirtual_Read( cchar *pszPath, FPadVirtual_t *poState )
{
	static cchar *const apszKeys[ 7 ] = { "lx=", "ly=", "rx=", "ry=", "lt=", "rt=", "mx=" };
	FPadVirtual_t oNew;
	f32 *const apfValues[ 7 ] = { &oNew.afSticks[ 0 ], &oNew.afSticks[ 1 ], &oNew.afSticks[ 2 ], &oNew.afSticks[ 3 ],
								  &oNew.afTriggers[ 0 ], &oNew.afTriggers[ 1 ], &oNew.fMouseDX };
	char szLine[ 256 ], szNames[ sizeof( oNew.szButtons ) ];
	char *pszField, *pszName;
	cchar *pszUnknown = NULL;
	BOOL bHaveSeq = FALSE;
	u32 uIndex;

	if( !fpadvirtual_ReadLine( pszPath, szLine, sizeof( szLine ) ) )
	{
		return FALSE;
	}

	fang_MemZero( &oNew, sizeof( oNew ) );
	for( pszField = strtok( szLine, " \t\r\n" ); pszField; pszField = strtok( NULL, " \t\r\n" ) )
	{
		if( !strncmp( pszField, "seq=", 4 ) ) {
			bHaveSeq = ( 1 == sscanf( pszField + 4, "%d", &oNew.nSeq ) );
		} else if( !strncmp( pszField, "buttons=", 8 ) ) {
			strncpy( oNew.szButtons, pszField + 8, sizeof( oNew.szButtons ) - 1 );
		} else {
			for( uIndex = 0; ( uIndex < 7 ) && strncmp( pszField, apszKeys[ uIndex ], 3 ); ++uIndex ) {}
			if( uIndex < 7 ) {
				*apfValues[ uIndex ] = (f32)atof( pszField + 3 );
			} else {
				pszUnknown = pszField;
			}
		}
	}

	if( !bHaveSeq || ( oNew.nSeq == poState->nSeq ) )
	{
		return FALSE;
	}

	strcpy( szNames, oNew.szButtons );
	for( pszName = strtok( szNames, ",+|" ); pszName; pszName = strtok( NULL, ",+|" ) )
	{
		for( uIndex = 0; ( uIndex < FPADVIRTUAL_BUTTON_COUNT ) && strcmp( pszName, _apszFPadVirtualButtons[ uIndex ] ); ++uIndex ) {}
		if( uIndex < FPADVIRTUAL_BUTTON_COUNT ) {
			oNew.uButtons |= ( 1u << uIndex );
		} else {
			pszUnknown = pszName;
		}
	}

	for( uIndex = 0; uIndex < 4; ++uIndex )
	{
		FMATH_CLAMP( oNew.afSticks[ uIndex ], -1.0f, 1.0f );
	}
	FMATH_CLAMP_UNIT_FLOAT( oNew.afTriggers[ 0 ] );
	FMATH_CLAMP_UNIT_FLOAT( oNew.afTriggers[ 1 ] );

	if( pszUnknown )
	{
		DEVPRINTF( "[ma] input: virtual pad seq=%d: '%s' is unknown, Lib/Fang2/fpadvirtual.h lists the keys and the buttons\n",
			(int)oNew.nSeq, pszUnknown );
	}

	*poState = oNew;
	return TRUE;
}

// The driver takes this line as the proof that the game got the state.
static void fpadvirtual_Log( const FPadVirtual_t *poState )
{
	DEVPRINTF( "[ma] input: virtual pad seq=%d lx=%.3f ly=%.3f rx=%.3f ry=%.3f lt=%.3f rt=%.3f mx=%.1f buttons=%s\n", (int)poState->nSeq,
		poState->afSticks[ 0 ], poState->afSticks[ 1 ], poState->afSticks[ 2 ], poState->afSticks[ 3 ],
		poState->afTriggers[ 0 ], poState->afTriggers[ 1 ], poState->fMouseDX, poState->szButtons );
}

#endif
