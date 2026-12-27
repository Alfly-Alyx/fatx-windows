/*++

Copyright (c) 1989-2000 Microsoft Corporation

Module Name:

    TimeSup.c

Abstract:

    This module implements the Fat Time conversion support routines


--*/

#include "fatprocs.h"

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, FatNtTimeToFatTime)
#pragma alloc_text(PAGE, FatFatTimeToNtTime)
#endif

_Success_(return != FALSE)
BOOLEAN
FatNtTimeToFatTime (
    _In_ PIRP_CONTEXT IrpContext,
    _In_ PVCB Vcb,
    _Inout_ PLARGE_INTEGER NtTime,
    _In_ BOOLEAN Rounding,
    _Out_ PFAT_TIME_STAMP FatTime
    )

/*++

Routine Description:

    This routine converts an NtTime value to its corresponding FATX time value.

Arguments:

    Vcb - Supplies the volume: the first year depends on the console.

    NtTime - Supplies the Nt GMT Time value to convert from.  Receives the value
        that will be read back from the disk.

    Rounding - Indicates whether the NT time should be rounded up to the next
        double second.  If false, it is rounded down.  This should only be TRUE
        *once* in the lifetime of a timestamp (important for tunneling, which
        will cause a timestamp to pass through at least twice).

    FatTime - Receives the equivalent FATX time value

Return Value:

    BOOLEAN - TRUE if the Nt time value is within the range of FATX's
        time range, and FALSE otherwise

--*/

{
    TIME_FIELDS TimeFields;
    LONG FirstYear = FatxFirstYear( Vcb );

    PAGED_CODE();

    //
    //  Convert the input to the a time field record.
    //

    if (Rounding) {

        //
        //   Add almost two seconds to round up to the nearest double second.
        //

        NtTime->QuadPart = NtTime->QuadPart + AlmostTwoSeconds;
    }

    ExSystemTimeToLocalTime( NtTime, NtTime );

    RtlTimeToTimeFields( NtTime, &TimeFields );

    //
    //  Check the range of the date found in the time field record
    //

    if ((TimeFields.Year < FirstYear) || (TimeFields.Year > (FirstYear + 127))) {

        ExLocalTimeToSystemTime( NtTime, NtTime );

        return FALSE;
    }

    *FatTime = FatxPackTime( TimeFields.Year - FirstYear,
                             TimeFields.Month,
                             TimeFields.Day,
                             TimeFields.Hour,
                             TimeFields.Minute,
                             TimeFields.Second );

    //
    //  Slice off non-FATX boundary time and convert back to 64bit form
    //

    TimeFields.Milliseconds = 0;
    TimeFields.Second -= TimeFields.Second % 2;

    (VOID) RtlTimeFieldsToTime(&TimeFields, NtTime);

    ExLocalTimeToSystemTime( NtTime, NtTime );

    UNREFERENCED_PARAMETER( IrpContext );

    return TRUE;
}



LARGE_INTEGER
FatFatTimeToNtTime (
    _In_ PIRP_CONTEXT IrpContext,
    _In_ PVCB Vcb,
    _In_ FAT_TIME_STAMP FatTime
    )

/*++

Routine Description:

    This routine converts a FATX time value to its corresponding Nt GMT
    Time value.

Arguments:

    Vcb - Supplies the volume: the first year depends on the console.

    FatTime - Supplies the FATX Time to convert from

Return Value:

    LARGE_INTEGER - Receives the corresponding Nt GMT Time value, or zero if
        the time on the disk is not valid.

--*/

{
    TIME_FIELDS TimeFields;
    LARGE_INTEGER Time;

    PAGED_CODE();

    //
    //  Pack the input time/date into a time field record
    //

    TimeFields.Year         = (USHORT)((FatTime >> 25) + FatxFirstYear( Vcb ));
    TimeFields.Month        = (USHORT)((FatTime >> 21) & 0x0f);
    TimeFields.Day          = (USHORT)((FatTime >> 16) & 0x1f);
    TimeFields.Hour         = (USHORT)((FatTime >> 11) & 0x1f);
    TimeFields.Minute       = (USHORT)((FatTime >> 5) & 0x3f);
    TimeFields.Second       = (USHORT)((FatTime & 0x1f) * 2);
    TimeFields.Milliseconds = (USHORT)0;

    //
    //  If the second value is greater than 59 then we truncate it to 0.
    //  Note that this can't happen with a proper FATX timestamp.
    //

    if (TimeFields.Second > 59) {

        TimeFields.Second = 0;
    }

    //
    //  Convert the time field record to Nt LARGE_INTEGER, and set it to zero
    //  if we were given a bogus time.
    //

    if (!RtlTimeFieldsToTime( &TimeFields, &Time )) {

        Time.LowPart = 0;
        Time.HighPart = 0;

    } else {

        ExLocalTimeToSystemTime( &Time, &Time );
    }

    UNREFERENCED_PARAMETER( IrpContext );

    return Time;
}




