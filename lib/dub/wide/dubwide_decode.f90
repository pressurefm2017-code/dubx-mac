module dubwide_decode

! DUB wideband mode (dub39): the ordinary DUB decoder, run by the decoder
! process dubwide on one 12 kHz audio slice of the wideband spectrum at a time.
! C-callable: dubwide_slice decodes, dubwide_result hands over the decodes.
!
! Every slice is a new input to the same decoder object (its own input id), so
! nothing of one slice is mistaken for another.  Averaging over periods is off:
! the slices of successive periods are not the same piece of the band.

  use, intrinsic :: iso_c_binding
  use dub_decode, only: dub_decoder,dub_options
  implicit none
  private
  public :: dubwide_slice,dubwide_result,dubwide_reset

  integer, parameter :: MAXDEC=120
  type(dub_decoder), target, save :: decoder
  integer, save :: ndec=0
  integer, save :: nsnr(MAXDEC)
  real, save :: xdt(MAXDEC),freq(MAXDEC),snrx(MAXDEC)
  character(len=37), save :: msg(MAXDEC)
  integer(c_int64_t), save :: next_id=0

contains

  subroutine collect(this,nutc,snr1,nsnr1,dt,freq1,decoded,idec,nused,ntrperiod,iflagdec)
    use dub_decode, only: dub_snr_exact
    class(dub_decoder), intent(inout) :: this
    integer, intent(in) :: nutc,nsnr1,idec,nused,ntrperiod,iflagdec
    real, intent(in) :: snr1,dt,freq1
    character(len=37), intent(in) :: decoded
    integer i
    if(nutc+idec+nused+ntrperiod+iflagdec.eq.-999 .or. snr1.eq.-999.) return
    if(associated(this%state)) continue
    do i=1,ndec                              !The same message twice in one slice: keep the first
       if(msg(i).eq.decoded) return
    enddo
    if(ndec.ge.MAXDEC) return
    ndec=ndec+1
    nsnr(ndec)=nsnr1
    snrx(ndec)=real(nsnr1)
    if(dub_snr_exact.gt.-98.) snrx(ndec)=dub_snr_exact
    xdt(ndec)=dt
    freq(ndec)=freq1
    msg(ndec)=decoded
  end subroutine collect

! Decode one slice: iwave(npts), npts = period*12000, 12 kHz audio.  Returns the
! number of decodes, or -1 if the decoder would not take the input.
  integer(c_int) function dubwide_slice(iwave,npts,period,submode,utc,nfa,nfb,effort,  &
       maxdrift,eme,dop1,dop2,mycall,hiscall,hisgrid) bind(C,name='dubwide_slice')
    use dub_doppler, only: dub_dechirp
    integer(c_int16_t), intent(in) :: iwave(*)
    integer(c_int), value :: npts,period,submode,utc,nfa,nfb,effort,maxdrift,eme
    real(c_double), value :: dop1,dop2      !Own Doppler drift to take out: Hz/s at the period start, Hz/s/s
    character(kind=c_char), intent(in) :: mycall(12),hiscall(12),hisgrid(6)
    type(dub_options) :: opt
    integer status,i
    integer(c_int16_t), allocatable, save :: buf(:)

    ndec=0
    dubwide_slice=-1
    if(npts.ne.period*12000 .or. npts.le.0) return
    if(.not.allocated(buf)) allocate(buf(npts))
    if(size(buf).ne.npts) then
       deallocate(buf)
       allocate(buf(npts))
    endif
    buf=iwave(1:npts)
! The station's own Doppler drift over the period (Astronomical data, as dub_mmdec in QMAP);
! the shift itself is the same over the whole band and changes nothing in a slice.
    if(dop1.ne.0.d0 .or. dop2.ne.0.d0) call dub_dechirp(buf,npts,dop1,dop2)
    opt%utc=utc
    opt%period=period
    opt%submode=submode
    opt%low_frequency=nfa
    opt%high_frequency=nfb
    opt%receive_frequency=nfa
    opt%tolerance=0
    opt%effort=effort
    opt%max_drift=maxdrift
    opt%eme=eme.ne.0
    opt%average=.false.
    opt%repeat=.false.
    do i=1,12
       opt%mycall(i:i)=mycall(i)
       opt%hiscall(i:i)=hiscall(i)
    enddo
    do i=1,6
       opt%hisgrid(i:i)=hisgrid(i)
    enddo
    next_id=next_id+1
! The accumulation over periods (forced on for the EME letters) would add up different pieces of
! the band: each slice is decoded on its own.
    call decoder%clear_averages()
    call decoder%decode_pcm(collect,buf,npts,opt,next_id,status)
    dubwide_slice=ndec
  end function dubwide_slice

! Decode i (1..n) of the last slice.  msg37: 37 characters, blank-padded.
  subroutine dubwide_result(i,snr,dt,f,msg37) bind(C,name='dubwide_result')
    integer(c_int), value :: i
    real(c_float), intent(out) :: snr,dt,f
    character(kind=c_char), intent(out) :: msg37(37)
    integer j
    snr=-99.
    dt=0.
    f=0.
    msg37=' '
    if(i.lt.1 .or. i.gt.ndec) return
    snr=snrx(i)
    dt=xdt(i)
    f=freq(i)
    do j=1,37
       msg37(j)=msg(i)(j:j)
    enddo
  end subroutine dubwide_result

! Forget everything (another station, another band): callers and averages.
  subroutine dubwide_reset() bind(C,name='dubwide_reset')
    call decoder%reset()
    ndec=0
  end subroutine dubwide_reset

end module dubwide_decode
