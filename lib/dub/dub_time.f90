module dub_time
! The time a DUB decode may take (dub28): from the end of the frame - and of the Moon's 2.5 s
! when the program waits for it - to the next transmission, less 0.3 s for the program.  The
! program starts the decode 0.2 s after the frame has ended (MainWindow::fixStop), so:
!   30 s, Moon delay: about 0.8 s;  30 s without: 3.2 s;  60 s: 4.5 s / 7.0 s;
!   120 s: 3.3 s / 5.8 s;  300 s: 1.6 s / 4.1 s;  15 s (no Moon delay): 1.2 s.
! dub_decode sets it for every decode; every receiver stops starting new work once it is spent.
! DUB_BUDGET=seconds in the environment overrides it (tests).
  implicit none
  private
  public :: dub_time_start, dub_elapsed, dub_left, dub_budget, dub_time_extend, dub_tend, dub_stage
  integer, save :: dub_stage=0              !The program's half-symbol stage of this decode (0: none; see dub_decode)
  integer(8), save :: tick0=0, trate=1
  real, save :: dub_budget=1.e30

contains

  subroutine dub_time_start(ntrperiod,nsubmode,emedelay)
    integer, intent(in) :: ntrperiod,nsubmode
    real, intent(in) :: emedelay
    integer i
    real tend
    character(len=16) env
    call system_clock(tick0,trate)
    tend=dub_tend(ntrperiod,nsubmode,emedelay)
    dub_budget=max(0.5,ntrperiod-tend-0.3)
    call get_environment_variable('DUB_BUDGET',env,status=i)
    if(i.eq.0) read(env,*,iostat=i) dub_budget
  end subroutine dub_time_start

  real function dub_tend(ntrperiod,nsubmode,emedelay)
! When the program starts the decode of the whole period, s after the start of the period
! (as MainWindow::fixStop: the Moon's delay at apogee, 2.7 s, 0.25 s for a late clock, and the
! trigger on the program's grid of 0.288 s)
    integer, intent(in) :: ntrperiod,nsubmode
    real, intent(in) :: emedelay
    integer nsps,nsym,ntones
    real(8) spacing
    real tend
    call dub_profile(ntrperiod,nsubmode,nsps,nsym,ntones,spacing)
    tend=merge(0.5,1.0,ntrperiod.le.30) + nsym*real(nsps)/12000.0 + merge(2.7,0.,ntrperiod.gt.15 .and. emedelay.gt.0.) &
         + 0.25
    dub_tend=min(ceiling(tend/0.288)*0.288,(int(ntrperiod/0.288)-1)*0.288)
  end function dub_tend

  real function dub_elapsed()
    integer(8) tick
    call system_clock(tick)
    dub_elapsed=real(tick-tick0)/real(trate)
  end function dub_elapsed

  subroutine dub_time_extend(seconds)
! A new budget, counted from now: the late pass of DUB-HF (dub2_rx), after what was decoded in
! time for the next transmission has been given to the program.
    real, intent(in) :: seconds
    dub_budget=dub_elapsed()+seconds
  end subroutine dub_time_extend

  real function dub_left()
    dub_left=dub_budget-dub_elapsed()
  end function dub_left

end module dub_time
