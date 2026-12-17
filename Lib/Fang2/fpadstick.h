//////////////////////////////////////////////////////////////////////////////////////
// fpadstick.h - The right stick response of the Xbox build, for the pads that fdx8padio.cpp and fmacpadio.cpp read.
//
// The formulas and numbers are those of fxbpadio.cpp. The sampling thread of the retail default.xbe (0x002BE290)
// computes the same response. The left stick does not use it: walking feels better with the linear response.
//////////////////////////////////////////////////////////////////////////////////////
#ifndef _FPADSTICK_H_
#define _FPADSTICK_H_ 1

#include "fang.h"
#include "fmath.h"

typedef enum {
	FPADSTICK_STEP_PUSH = 0,	// The stick was not yet pushed far in all four directions.
	FPADSTICK_STEP_CENTER,		// It was, and has to come back to the centre.
	FPADSTICK_STEP_DONE			// The deadzone is final.
} FPadStickStep_e;

typedef struct {
	f32 fDeadzone;
	u32 uDirections;			// One bit per direction in which the stick was pushed past FPADSTICK_PUSH.
	FPadStickStep_e eStep;
} FPadStick_t;

#define FPADSTICK_DEADZONE_START	( 12000.0f / 32767.0f )
#define FPADSTICK_DEADZONE_NARROW	( 9000.0f / 32767.0f )
#define FPADSTICK_PUSH				( 0.70f )
#define FPADSTICK_SCALE_X			( 0.85f )
#define FPADSTICK_SCALE_Y			( 1.3f )

// For each pad that connects. The Xbox build narrows the deadzone only of a pad that is there at the start. Here a pad
// that comes back narrows it too, because a wireless pad can switch itself off during a game.
static FINLINE void fpadstick_Reset( FPadStick_t *pStick ) {
	pStick->fDeadzone = FPADSTICK_DEADZONE_START;
	pStick->uDirections = 0;
	pStick->eStep = FPADSTICK_STEP_PUSH;
}

static FINLINE void _fpadstick_Deadzone( f32 &rfValue, f32 fDeadzone ) {
	rfValue = ( rfValue > fDeadzone ) ? ( rfValue - fDeadzone ) : ( ( rfValue < -fDeadzone ) ? ( rfValue + fDeadzone ) : 0.0f );
}

// Turns the raw stick values (-1 to 1, up and right are positive) into the values that the game reads.
static FINLINE void fpadstick_Apply( FPadStick_t *pStick, f32 &rfX, f32 &rfY ) {
	f32 fScale, fMag2;

	_fpadstick_Deadzone( rfX, pStick->fDeadzone );
	_fpadstick_Deadzone( rfY, pStick->fDeadzone );

	fMag2 = ( rfX * rfX ) + ( rfY * rfY );
	if( fMag2 > 0.0f ) {
		// Stretch the round range of the stick to a square one, then limit the length to 1.
		fScale = fmath_Sqrt( fMag2 ) / FMATH_MAX( FMATH_FABS( rfX ), FMATH_FABS( rfY ) );
		fScale /= 1.0f - pStick->fDeadzone;
		rfX *= fScale;
		rfY *= fScale;

		fMag2 = ( rfX * rfX ) + ( rfY * rfY );
		if( fMag2 > 1.0f ) {
			fScale = fmath_InvSqrt( fMag2 );
			rfX *= fScale;
			rfY *= fScale;
		}

		rfX *= fmath_InvSqrt( 1.0f - ( FPADSTICK_SCALE_X * FMATH_SQUARE( rfY ) ) );
		rfY *= FPADSTICK_SCALE_Y;
		if( FMATH_FABS( rfX ) >= 0.9f ) {
			rfX = FMATH_FSIGN( rfX );
		}
		if( FMATH_FABS( rfY ) >= 0.9f ) {
			rfY = FMATH_FSIGN( rfY );
		}
	}

	if( pStick->eStep == FPADSTICK_STEP_PUSH ) {
		pStick->uDirections |= ( rfX > FPADSTICK_PUSH ? 1 : 0 ) | ( rfX < -FPADSTICK_PUSH ? 2 : 0 ) |
							   ( rfY > FPADSTICK_PUSH ? 4 : 0 ) | ( rfY < -FPADSTICK_PUSH ? 8 : 0 );
		if( pStick->uDirections == 15 ) {
			pStick->eStep = FPADSTICK_STEP_CENTER;
		}
	} else if( pStick->eStep == FPADSTICK_STEP_CENTER ) {
		if( FMATH_FABS( rfX ) < FPADSTICK_DEADZONE_NARROW && FMATH_FABS( rfY ) < FPADSTICK_DEADZONE_NARROW ) {
			pStick->fDeadzone = FPADSTICK_DEADZONE_NARROW;
			pStick->eStep = FPADSTICK_STEP_DONE;
		}
	}
}

#endif
