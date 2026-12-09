module dub_frame
! DUB frame layout: 71 symbols = 63 data + 8 pilots. Tones 0..64 at spacing
! mode_dub*baud; a data symbol s (0..63) is sent on tone s+1, pilot j on tone
! dub_ptone(j). All pilot time and frequency differences are distinct, so a
! shifted copy of the pattern coincides with itself in at most one symbol.
  implicit none
  integer, parameter :: DUB_NSYM=71, DUB_NPILOT=8
  integer, parameter :: dub_ipilot(DUB_NPILOT)=[2,10,20,33,39,48,55,69]
  integer, parameter :: dub_ptone(DUB_NPILOT)=[3,29,8,37,63,47,0,26]
! The decoder's ladder of trial Doppler spreads (inherited from Q65) is scaled by the
! ratio of symbol rates, 3600/4320, so it is the same in units of DUB tone spacing.
  real, parameter :: DUB_B90SCALE=0.8333

contains

  pure integer function dub_nsps(ntrperiod)
! Samples per symbol at 12000 Hz. Frame lengths 12.78, 25.56, 51.12, 113.6, 290.8 s.
    integer, intent(in) :: ntrperiod
    dub_nsps=4320
    if(ntrperiod.eq.15) dub_nsps=2160
    if(ntrperiod.eq.60) dub_nsps=8640
    if(ntrperiod.eq.120) dub_nsps=19200
    if(ntrperiod.eq.300) dub_nsps=49152
  end function dub_nsps

  pure integer function dub_mult(ntrperiod,nsubmode)
! Tone spacing of submode letter nsubmode (0 = A) in units of 1/symbol.  It doubles with
! every letter up to the widest 64-tone frame that fits a 2.7 kHz passband (about 40 Hz
! between tones, 2.6 kHz in all): D at 15 s, E at 30 s, F at 60 s, G at 120 s, I at 300 s.
! Those last letters are for EME on 24 GHz and above, where the Doppler spread is
! hundreds of Hz and more.
    integer, intent(in) :: ntrperiod,nsubmode
    dub_mult=min(2**min(max(nsubmode,0),12),int(2640.0*dub_nsps(ntrperiod)/(65*12000.0)))
    if(nsubmode.eq.12 .or. nsubmode.eq.13) dub_mult=2**nsubmode   !Letters M, N: the narrow frames of dub2.f90
  end function dub_mult

  pure subroutine dub_frame_tones(sent,itone)
! Interleave 63 data symbols with the pilots.
    integer, intent(in) :: sent(63)
    integer, intent(out) :: itone(DUB_NSYM)
    integer i,j,k
    j=1
    k=0
    do i=1,DUB_NSYM
       if(j.le.DUB_NPILOT) then
          if(i.eq.dub_ipilot(j)) then
             itone(i)=dub_ptone(j)
             j=j+1
             cycle
          endif
       endif
       k=k+1
       itone(i)=sent(k)+1
    enddo
  end subroutine dub_frame_tones

  pure logical function dub_is_pilot(k)
    integer, intent(in) :: k
    dub_is_pilot=any(dub_ipilot.eq.k)
  end function dub_is_pilot

end module dub_frame
