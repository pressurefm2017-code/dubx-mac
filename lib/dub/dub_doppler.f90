module dub_doppler

! Software Doppler compensation for DUB.
!
! Off the Moon the frequency of a signal drifts steadily: at 144 MHz by about 1 Hz a
! minute for each of the two stations, in proportion to frequency above that.  DUB tones
! are 0.9 Hz (30 s) to 0.08 Hz (300 s) apart, so the drift within one period matters.
!
! Each station removes its own half, and only the change since the start of the period:
!   transmitting, the tones are moved by  -(d(t)-d(0)),  so that the signal reaches the
!                 Moon at a constant frequency;
!   receiving,    the audio is moved by the same  -(d(t)-d(0))  before it is decoded,
! where d(t) is the station's own one-way Doppler shift.  With both stations doing this
! nothing drifts on the path, wherever the other station is.  The absolute frequency is
! left alone, so this works with any CAT Doppler tracking or with none.
!
! d(t)-d(0) is given as  c1*t + c2*t**2  (Hz, t in seconds from the start of the period).

  use, intrinsic :: iso_c_binding
  implicit none
  private
  public :: dub_own_doppler, dub_set_doppler, dub_set_doppler_c, dub_dechirp, dop_c1, dop_c2
  public :: dub_test_doppler, dub_last_doppler

! Curve for the next decode: set by whoever knows it (the decoder's host), zero for none.
  real(c_double), save :: dop_c1=0.d0, dop_c2=0.d0
  real(c_double), save :: dop_last0=0.d0    !One-way Doppler at the start of the period, from the last dub_own_doppler

  complex, allocatable, save :: z(:)        !Kept between calls: four2a keys its plans on the address
                                            !ponytail: one dechirp at a time, like dub2_rx

contains

  subroutine dub_set_doppler(c1,c2)
    real(c_double), intent(in) :: c1,c2
    dop_c1=c1
    dop_c2=c2
  end subroutine dub_set_doppler

  real(c_double) function dub_last_doppler() bind(C,name="dub_last_doppler")
! The one-way Doppler shift (Hz) at the start of the period given to the latest
! dub_own_doppler; zero if that call found no ephemeris.  Used to line up the spectra
! of successive periods (deep accumulation in lib/dub/dub2.f90).
    dub_last_doppler=dop_last0
  end function dub_last_doppler

  real(c_double) function dub_test_doppler()
! Test hook for a decoder run from the command line, which has no GUI to tell it the
! Doppler rate: DUBX_TEST_DOPPLER=<Hz per minute> in the environment.  Zero if not set.
    character(len=32) :: env
    integer :: ios
    real(8) :: x
    dub_test_doppler=0.d0
    call get_environment_variable('DUBX_TEST_DOPPLER',env,status=ios)
    if(ios.ne.0) return
    read(env,*,iostat=ios) x
    if(ios.eq.0) dub_test_doppler=x/60.d0
  end function dub_test_doppler

  subroutine dub_set_doppler_c(c1,c2) bind(C,name="dub_set_doppler_c")
! The same for a host written in C++ (the wideband receiver).
    real(c_double), intent(in), value :: c1,c2
    dop_c1=c1
    dop_c2=c2
  end subroutine dub_set_doppler_c

  subroutine dub_own_doppler(nyear,month,nday,uth8,tperiod,freq8,mygrid_cp,use_home,   &
       home_latitude,home_longitude,jpleph_cp,c1,c2,elmoon,spread,iresult)             &
       bind(C,name="dub_own_doppler")
! The station's own one-way Doppler shift over a period that starts at uth8 (UT hours) and
! lasts tperiod seconds, at freq8 Hz:  d(t)-d(0) = c1*t + c2*t**2  (Hz).
! elmoon   elevation of the Moon at the start, degrees
! spread   expected Doppler spread of the station's own echo, Hz (libration)
! iresult  0 if the ephemeris gave an answer; otherwise c1 = c2 = 0
    use jpl_ephemeris_status, only: EPHEMERIS_INVALID_INPUT,EPHEMERIS_UNAVAILABLE
    use C_interface_module, only: C_string_value, assignment(=)
    integer(c_int), intent(in), value :: nyear,month,nday
    real(c_double), intent(in), value :: uth8,tperiod,freq8,home_latitude,home_longitude
    logical(c_bool), intent(in), value :: use_home
    type(c_ptr), value, intent(in) :: mygrid_cp,jpleph_cp
    real(c_double), intent(out) :: c1,c2,elmoon,spread
    integer(c_int), intent(out) :: iresult
    real(8), parameter :: rad=57.2957795130823d0, clight=2.99792458d5
    character(len=6) :: mygrid
    character*256 jpleph_file_name
    common/jplcom/jpleph_file_name
    real(8) xl,b
    common/librcom/xl(2),b(2)
    real(8) djutc,ra,dec,az,el,techo,dop,fspread_1GHz,vr,d(0:2),d1,d2
    real elon,xlat
    real(8) east_long,xlat8
    integer j,i,ires

    c1=0.d0
    c2=0.d0
    dop_last0=0.d0
    elmoon=-90.d0
    spread=0.d0
    iresult=1
    if(tperiod.le.0.d0 .or. freq8.le.0.d0) return
    mygrid=mygrid_cp
    jpleph_file_name=jpleph_cp
    call grid2deg(mygrid,elon,xlat)                  !As in astro(): west longitude -> east
    east_long=-elon
    xlat8=xlat
    if(use_home) then
       east_long=home_longitude
       xlat8=home_latitude
    endif
    call sla_CLDJ(nyear,month,nday,djutc,j)
    if(j.ne.0) return
    djutc=djutc + uth8/24.d0
    do i=0,2                                          !Start, middle and end of the period
       call ephem(djutc+i*0.5d0*tperiod/86400.d0,-0.460d0,east_long/rad,xlat8/rad,40.d0,0,  &
            ra,dec,az,el,techo,dop,fspread_1GHz,vr,ires)
       if(ires.eq.EPHEMERIS_INVALID_INPUT .or. ires.eq.EPHEMERIS_UNAVAILABLE) return
       d(i)=-freq8*vr/clight                          !One-way Doppler, Hz
       if(i.eq.0) then
          elmoon=el*rad
          spread=0.5d0*6741.d0*1.d-9*freq8*2.d0*rad*sqrt((xl(2)-xl(1))**2 + (b(2)-b(1))**2)
       endif
    enddo
    d1=d(1)-d(0)
    d2=d(2)-d(0)
    c1=(4.d0*d1-d2)/tperiod
    c2=2.d0*(d2-2.d0*d1)/tperiod**2
    dop_last0=d(0)
    iresult=0
  end subroutine dub_own_doppler

  subroutine dub_dechirp(iwave,npts,c1,c2)
! Move the audio by -(c1*t + c2*t**2) Hz, t in seconds from its first sample (12000 Hz).
    integer(c_int16_t), intent(inout) :: iwave(npts)
    integer, intent(in) :: npts
    real(c_double), intent(in) :: c1,c2
    real(8), parameter :: twopi=6.283185307179586d0
    integer nfft,i
    real(8) t,phi
    real fac

    if(npts.lt.2 .or. (c1.eq.0.d0 .and. c2.eq.0.d0)) return
    nfft=12000*((npts+11999)/12000)                  !Whole seconds: lengths FFTW handles well
    if(allocated(z)) then
       if(size(z).lt.nfft) deallocate(z)
    endif
    if(.not.allocated(z)) allocate(z(nfft))
    z(1:npts)=iwave
    z(npts+1:nfft)=0.
    call four2a(z,nfft,1,-1,1)
    z(1)=0.                                           !Analytic signal: positive frequencies only
    z(nfft/2+2:nfft)=0.
    call four2a(z,nfft,1,1,1)
    fac=2.0/nfft
    do i=1,npts
       t=(i-1)/12000.d0
       phi=twopi*t*t*(0.5d0*c1 + c2*t/3.d0)           !Integral of the shift
       iwave(i)=nint(max(-32767.0,min(32767.0,fac*real(z(i)*cmplx(cos(phi),-sin(phi))))),c_int16_t)
    enddo
  end subroutine dub_dechirp

end module dub_doppler
