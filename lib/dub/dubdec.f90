module dubdec_report
  use dub_decode
  implicit none
  integer :: ndecodes=0
contains

  subroutine report(this,nutc,snr1,nsnr,dt,freq,decoded,idec,nused,ntrperiod,iflagdec)
    class(dub_decoder), intent(inout) :: this
    integer, intent(in) :: nutc,nsnr,idec,nused,ntrperiod,iflagdec
    real, intent(in) :: snr1,dt,freq
    character(len=37), intent(in) :: decoded
    ndecodes=ndecodes+1
    write(*,1010) nutc,nsnr,dt,nint(freq),decoded,idec,nused
1010 format(i6.6,i4,f5.1,i5,' % ',1x,a37,' q',i1,i2)
  end subroutine report

end module dubdec_report

program dubdec

! Stand-alone DUB decoder for 12 kHz, 16-bit mono .wav files (as written by dubsim).
! Used to measure DUB sensitivity without the GUI.

  use, intrinsic :: iso_c_binding
  use dub_decode
  use dubdec_report
  use dub_doppler, only: dub_dechirp
  use dub2, only: dub2_set_offsets
  implicit none
  type(dub_decoder), target :: decoder
  type(dub_options) :: opt
  integer(c_int16_t), allocatable :: iwave(:)
  character(len=256) :: arg,fname
  character(len=1) :: csub
  integer :: nargs,i,ios,npts,status,nfiles
  real(c_double) :: dop1=0.d0     !-D: frequency drift to remove before decoding, Hz per minute
  real :: offs(64)=0.             !-O: frequency offset of each file, Hz (alignment of accumulated periods)
  integer :: ifile=0
  integer(c_int64_t) :: id
  integer :: nfail
  character(len=8) :: envt

  call get_environment_variable('DUB_SELFTEST',envt,status=i)   !(dub28: the short-QSO message)
  if(i.eq.0) then
     call dub_short_selftest(nfail)
     write(*,'(a,i3)') 'dub_short selftest failures:',nfail
     call dub_frac_selftest(nfail)
     write(*,'(a,i3)') 'dub_frac selftest failures:',nfail
     stop
  endif
  nargs=command_argument_count()
  if(nargs.lt.6) then
     print*,'Usage:   dubdec [-D Hz_per_min] [-d maxdrift] [-a] [-c MYCALL HISCALL] [-m MYCALL] TRp A-E fQSO fTol depth file1.wav [file2.wav ...]'
     print*,'Example: dubdec 30  A   1000 100  3     000000_0001.wav'
     print*,'Options before TRp:  -e (EME delay)  -c MYCALL HISCALL (AP)  -m MYCALL (AP)'
     print*,'                     -a (average)  -d N (max drift, Hz)'
     go to 999
  endif
  i=1
  do
     call get_command_argument(i,arg)
     if(arg.eq.'-e') then
        opt%eme=.true.
        i=i+1
     else if(arg.eq.'-a') then
        opt%average=.true.
        i=i+1
     else if(arg.eq.'-m') then
        call get_command_argument(i+1,arg)
        opt%mycall=arg(1:12)
        i=i+2
     else if(arg.eq.'-d') then
        call get_command_argument(i+1,arg)
        read(arg,*) opt%max_drift
        i=i+2
     else if(arg.eq.'-D') then
        call get_command_argument(i+1,arg)
        read(arg,*) dop1
        i=i+2
     else if(arg.eq.'-O') then
        call get_command_argument(i+1,arg)
        read(arg,*,iostat=ios) offs
        i=i+2
     else if(arg.eq.'-c') then
        call get_command_argument(i+1,arg)
        opt%mycall=arg(1:12)
        call get_command_argument(i+2,arg)
        opt%hiscall=arg(1:12)
        i=i+3
     else
        exit
     endif
  enddo
  read(arg,*) opt%period
  call get_command_argument(i+1,csub)
  opt%submode=ichar(csub)-ichar('A')
  call get_command_argument(i+2,arg)
  read(arg,*) opt%receive_frequency
  call get_command_argument(i+3,arg)
  read(arg,*) opt%tolerance
  call get_command_argument(i+4,arg)
  read(arg,*) opt%effort
  opt%low_frequency=200
  opt%high_frequency=3000

  npts=opt%period*12000
  allocate(iwave(npts))
  nfiles=0
  do i=i+5,nargs
     call get_command_argument(i,fname)
     open(10,file=trim(fname),access='stream',status='old',iostat=ios)
     if(ios.ne.0) then
        print*,'Cannot open ',trim(fname)
        cycle
     endif
     iwave=0
     read(10,pos=45,iostat=ios) iwave
     close(10)
     call dub_dechirp(iwave,npts,dop1/60.d0,0.d0)
     nfiles=nfiles+1
     call dub2_set_offsets(offs(min(nfiles,64)),0.)
     id=nfiles
     opt%utc=nfiles
     call decoder%decode_pcm(report,iwave,npts,opt,id,status)
  enddo
  write(*,1000) nfiles,ndecodes
1000 format('<DubDecFinished> files:',i5,'  decodes:',i5)
  call decoder%destroy()

999 continue

end program dubdec
