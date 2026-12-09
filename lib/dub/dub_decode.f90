module dub_decode

  use dub_workspace, only: dub_workspace_type
  use ft8_decode, only: ft8apset
  use dub, only: dub_state,dub_work,legacy_work,dub_select,dub_initialize_state,dub_release_state,dub_hist2
  use dub_codec
  use dub_time, only: dub_time_start,dub_left,dub_budget,dub_tend,dub_stage
  use packjt77, only: pack77_state,initialize_pack77_state,reset_pack77_state
  use types, only: q3list
  use dub_callers, only: DUB_MAX_CALLERS,dub_record_caller,dub_expire_callers
  use, intrinsic :: iso_c_binding

  private
  public :: dub_decoder,dub_options,dub_decode_callback,dub_diagnostic_callback
  public :: nsnr0,nfreq0,xdt0,msg0,cq0
  public :: dub_snr_exact

  type dub_options
    integer :: utc=0,period=60,submode=0,receive_frequency=1500,tolerance=1000
    integer :: low_frequency=200,high_frequency=4000,effort=1,max_drift=0,qso_progress=0,contest=0,now=0
    logical :: repeat=.false.,single_decode=.false.,average=.false.,auto_clear=.false.
    logical :: eme=.false.,pileup=.false.,ap_cq_only=.false.
    character(len=12) :: mycall='',hiscall=''
    character(len=6) :: hisgrid=''
  end type

  integer nsnr0,nfreq0
  real xdt0
  character msg0*37,cq0*3

  type :: dub_decoder
     type(dub_workspace_type) :: workspace
     type(dub_state), pointer :: state=>null()
     type(pack77_state), pointer :: knowledge=>null()
     type(c_ptr) :: codec=c_null_ptr
     integer(c_int64_t) :: input_id=0
     integer :: period=0,submode=-1,caller_count=0,now=0
     logical :: engine_active=.false.,consumed=.false.
     type(q3list), allocatable :: callers(:)
     procedure(dub_diagnostic_callback), pointer, nopass :: diagnostic=>null()
     procedure(dub_decode_callback), pointer :: callback=>null()
     procedure(dub_decode_callback), pointer :: callback_out=>null()   !(callback: dub_early_filter in front of it)
   contains

     procedure :: decode
     procedure :: decode_pcm
     procedure :: initialize
     procedure :: release_input
     procedure :: clear_averages
     procedure :: reset
     procedure :: destroy
     procedure :: set_callers
     procedure :: get_callers
     procedure :: get_curves
     final :: finalize
  end type dub_decoder

! The early decode (dub_early_set): samples of the period received (0: all); the decodes shown by the
! early decode of period dub_early_utc, not shown again; a decode the operator asked for again.
  integer, save :: dub_navail=0, dub_nearly=0, dub_early_utc=-1
  character(len=37), save :: dub_early_txt(200)
  logical, save :: dub_again=.false.
  real, allocatable, save :: dub_xb(:),dub_xl(:)   !(saved: four2a keys its plans on the address)

  real :: dub_snr_exact=-99.0   !SNR of the decode being reported, to 0.1 dB (dub29: reports in tenths)

  abstract interface
     subroutine dub_diagnostic_callback(line)
       character(len=*), intent(in) :: line
     end subroutine

     subroutine dub_decode_callback (this,nutc,snr1,nsnr,dt,freq,    &
          decoded,idec,nused,ntrperiod,iflagdec)
       import dub_decoder
       implicit none
       class(dub_decoder), intent(inout) :: this
       integer, intent(in) :: nutc
       real, intent(in) :: snr1
       integer, intent(in) :: nsnr
       real, intent(in) :: dt
       real, intent(in) :: freq
       character(len=37), intent(in) :: decoded
       integer, intent(in) :: idec
       integer, intent(in) :: nused
       integer, intent(in) :: ntrperiod
       integer, intent(in) :: iflagdec  !Recovered spare 78th bit (see gendub/dub_ap)
     end subroutine dub_decode_callback
  end interface

contains

  subroutine initialize(this)
    class(dub_decoder), target, intent(inout) :: this
    if(.not.associated(this%state)) then
       allocate(this%state)
       call dub_initialize_state(this%state)
    endif
    if(.not.associated(this%knowledge)) then
       allocate(this%knowledge)
       call initialize_pack77_state(this%knowledge)
    endif
    if(.not.allocated(this%callers)) allocate(this%callers(DUB_MAX_CALLERS))
  end subroutine

  subroutine release_input(this)
    class(dub_decoder), target, intent(inout) :: this
    this%input_id=0
    this%consumed=.false.
    if(.not.associated(this%state)) return
    this%state%spectra_valid=.false.
    this%state%analytic_valid=.false.
  end subroutine

  subroutine clear_averages(this)
    use dub2, only: dub2_clear_avg
    class(dub_decoder), target, intent(inout) :: this
    call dub2_clear_avg()
    if(.not.associated(this%state)) return
    if(associated(this%state%s1a)) this%state%s1a=0.
    if(associated(this%state%ccf2_avg)) this%state%ccf2_avg=0.
    this%state%navg=0
  end subroutine

  subroutine reset(this)
    class(dub_decoder), target, intent(inout) :: this
    call this%release_input()
    call this%clear_averages()
    this%caller_count=0
    this%period=0
    this%submode=-1
    if(associated(this%state)) then
       this%state%nhist=0
       this%state%curve_dt=0.
       this%state%curve_average_count=0
       if(associated(this%state%ccf2)) this%state%ccf2=0.
    endif
    if(associated(this%knowledge)) call reset_pack77_state(this%knowledge)
  end subroutine

  subroutine destroy(this)
    use dub2, only: dub2_clear_avg
    class(dub_decoder), target, intent(inout) :: this
    call dub2_clear_avg()
    if(associated(this%state)) then
       if(associated(dub_work,this%state)) call dub_select(legacy_work)
       call dub_release_state(this%state)
       deallocate(this%state)
       nullify(this%state)
    endif
    if(associated(this%knowledge)) deallocate(this%knowledge)
    nullify(this%knowledge)
    if(c_associated(this%codec)) call dub_codec_destroy(this%codec)
    this%codec=c_null_ptr
    nullify(this%callback,this%diagnostic)
    if(allocated(this%callers)) deallocate(this%callers)
    call this%workspace%destroy()
    this%input_id=0
    this%consumed=.false.
    this%period=0
    this%submode=-1
    this%caller_count=0
    this%engine_active=.false.
  end subroutine

  subroutine finalize(this)
    type(dub_decoder), intent(inout) :: this
    call this%destroy()
  end subroutine

  subroutine set_callers(this,callers,count)
    class(dub_decoder), target, intent(inout) :: this
    type(q3list), intent(in) :: callers(:)
    integer, intent(in) :: count
    call this%initialize()
    this%caller_count=max(0,min(count,size(callers),DUB_MAX_CALLERS))
    this%callers(:this%caller_count)=callers(:this%caller_count)
  end subroutine

  subroutine get_callers(this,callers,count)
    class(dub_decoder), intent(in) :: this
    type(q3list), intent(out) :: callers(:)
    integer, intent(out) :: count
    integer n
    count=this%caller_count
    n=min(count,size(callers))
    if(n>0) callers(:n)=this%callers(:n)
  end subroutine

  subroutine get_curves(this,even,odd,spacing,offset,instant,averaged,count,render_count)
    class(dub_decoder), intent(in) :: this
    integer, intent(out) :: even,odd,count
    integer, optional, intent(out) :: render_count
    real, intent(out) :: spacing,offset
    real, intent(out) :: instant(:),averaged(:)
    integer n
    if(present(render_count)) render_count=0
    even=0
    odd=0
    count=0
    spacing=0.
    offset=0.
    if(.not.associated(this%state)) return
    if(present(render_count)) render_count=this%state%curve_average_count
    even=this%state%navg(0)
    odd=this%state%navg(1)
    spacing=this%state%df
    offset=this%state%curve_dt
    if(.not.associated(this%state%ccf2)) return
    count=size(this%state%ccf2)
    n=min(count,size(instant),size(averaged))
    instant(:n)=this%state%ccf2(:n)
    averaged(:n)=this%state%ccf2_avg(:n)
  end subroutine

  subroutine decode_pcm(this,callback,samples,sample_count,options,input_id,status)
    class(dub_decoder), target, intent(inout) :: this
    procedure(dub_decode_callback) :: callback
    integer(c_int16_t), contiguous, intent(in) :: samples(:)
    integer, intent(in) :: sample_count
    type(dub_options), intent(in) :: options
    integer(c_int64_t), intent(in) :: input_id
    integer, intent(out) :: status
    integer depth,nqf(20),retry(20),navg0,i,npts,nfq,ntol,nqd
    logical fresh,clear,again,single
    character(len=12) mycall,hiscall
    character(len=6) hisgrid
    status=-1
    npts=options%period*12000
    ! Engine input preparation supplies a full period with an internally padded tail.
    if(sample_count<1.or.sample_count>npts.or.size(samples)<npts) return
    call this%initialize()
    if(.not.c_associated(this%codec)) this%codec=dub_codec_create()
    if(.not.c_associated(this%codec)) return
    if(this%period/=options%period.or.this%submode/=options%submode) then
       call this%release_input()
       call this%clear_averages()
       this%period=options%period
       this%submode=options%submode
    endif
    if(this%input_id/=input_id) call this%release_input()
    this%input_id=input_id
    fresh=.not.this%consumed.and..not.options%repeat
    this%now=options%now
    if(options%contest==1) call dub_expire_callers(this%callers,this%caller_count,this%now)
    this%engine_active=.true.
    call select_dub_codec(this%codec)
    depth=options%effort
    if(options%average) depth=ior(depth,16)
    if(options%auto_clear) depth=ior(depth,128)
    clear=.false.
    again=options%repeat
    single=.false.                             !"Single decode" is not a DUB concept: every signal in the passband, always
    nqd=1
    nfq=options%receive_frequency
    ntol=options%tolerance
    mycall=options%mycall
    hiscall=options%hiscall
    hisgrid=options%hisgrid
    ! Legacy DUB tests only emedelay > 0; its magnitude does not set the search window.
    ! The time this decode may take: up to the next transmission (lib/dub/dub_time.f90, dub28)
    call dub_time_start(options%period,options%submode,merge(2.5,0.,options%eme))
    call dub_early_set(options)
    call decode(this,callback,samples,nqd,options%utc,options%period,options%submode,nfq, &
         ntol,depth,options%low_frequency,options%high_frequency,clear,single,again,options%max_drift, &
         fresh,merge(2.5,0.,options%eme),mycall,hiscall,hisgrid,options%qso_progress,options%contest, &
         options%pileup,options%ap_cq_only,navg0,nqf)
    this%consumed=.true.
    retry=nqf
    if(.not.options%repeat.and.options%contest==1.and.options%period==60.and.options%submode==0) then
       do i=1,20
          if(retry(i)==0) cycle
          hiscall=options%hiscall
          hisgrid=options%hisgrid
          fresh=.false.
          again=.true.
          single=.true.
          depth=ior(depth,3)
          nfq=retry(i)
          ntol=5
          nqd=1
          call decode(this,callback,samples,nqd,options%utc,options%period,options%submode,nfq, &
               ntol,depth,options%low_frequency,options%high_frequency,clear,single,again,options%max_drift, &
               fresh,merge(2.5,0.,options%eme),mycall,hiscall,hisgrid,options%qso_progress,options%contest, &
               options%pileup,options%ap_cq_only,navg0,nqf)
       enddo
    endif
    status=dub_codec_status()
    call select_dub_codec(c_null_ptr)
    call dub_select(legacy_work)
    this%engine_active=.false.
  end subroutine

  subroutine dub_early_set(options)
! The early decode (dub37; every letter but HF).  The program decodes the part of the period received so
! far, some seconds before the frame ends (MainWindow::fixStop, m_dubEarly), and then the whole
! period as always.  The early decode must be over before that one starts - a decode asked for while
! the decoder is busy is not made - so it gets the time up to it less a margin for the work that
! cannot be cut short (a task of fill_coh, ~0.9 s at 30 s).  DUB_EARLY=stage in the environment: a
! test of it on a recording.
    use dub2, only: dub2_navail,dub2_hard
    use dub_frame, only: dub_mult
    type(dub_options), intent(in) :: options
    integer nst,i
    real tstop
    character(len=16) env
    dub2_navail=0
    dub2_hard=1.e30
    dub_navail=0
    nst=dub_stage
    call get_environment_variable('DUB_EARLY',env,status=i)
    if(i.eq.0) read(env,*,iostat=i) nst
    tstop=dub_tend(options%period,options%submode,merge(2.5,0.,options%eme))
! (DUB_EARLY=-1: the stage the program uses, MainWindow::fixStop)
    if(nst.eq.-1) nst=nint(tstop/0.288)-ceiling(merge(3.0,max(4.0,0.12*options%period),options%period.le.15)/0.288)
    if(nst.le.0 .or. options%repeat .or. dub_mult(options%period,options%submode).ge.4096) return
    if(nst*0.288.ge.tstop-0.1) return                   !The decode of the whole period
    dub2_navail=nst*3456
    dub_navail=dub2_navail
    dub_budget=max(0.3,tstop-nst*0.288-(0.6+0.02*options%period))
    dub2_hard=dub_budget
    if(dub_early_utc.ne.options%utc) dub_nearly=0
    dub_early_utc=options%utc
  end subroutine dub_early_set

  subroutine dub_early_filter(this,nutc,snr1,nsnr,dt,freq,decoded,idec,nused,ntrperiod,iflagdec)
! Every decode goes out through here: what the early decode of this period showed, the decode of the
! whole period does not show again (whichever receiver found it), unless the operator asked for it.
    class(dub_decoder), intent(inout) :: this
    integer, intent(in) :: nutc,nsnr,idec,nused,ntrperiod,iflagdec
    real, intent(in) :: snr1,dt,freq
    character(len=37), intent(in) :: decoded
    if(dub_early_utc.eq.nutc .and. .not.dub_again) then
       if(any(dub_early_txt(1:dub_nearly).eq.decoded)) return
       if(dub_navail.gt.0 .and. dub_nearly.lt.size(dub_early_txt)) then
          dub_nearly=dub_nearly+1
          dub_early_txt(dub_nearly)=decoded
       endif
    endif
    call this%callback_out(nutc,snr1,nsnr,dt,freq,decoded,idec,nused,ntrperiod,iflagdec)
  end subroutine dub_early_filter

  subroutine dub_fill_noise(iw,npts,navail,nseed)
! The early decode: the part of the period not received yet is filled with noise of the spectrum
! of the part received (its power in 4096-sample blocks), so that every receiver reads it as noise -
! not as silence, which lowers its noise estimates and lifts everything else above them.
    integer, intent(in) :: npts,navail,nseed
    integer(c_int16_t), intent(inout) :: iw(npts)
    integer, parameter :: NB=4096
    real p(0:NB/2),g(2),r
    integer nt,l,i,j,k,m,nbk
    integer, allocatable :: seed(:)
    character(len=8) env
    nt=npts-navail
    if(.not.allocated(dub_xb)) allocate(dub_xb(NB+2))
    p=0.
    nbk=0
    do i=1,navail-NB+1,NB
       dub_xb(1:NB)=iw(i:i+NB-1)
       dub_xb(NB+1:)=0.
       call four2a(dub_xb,NB,1,-1,0)
       do k=0,NB/2
          p(k)=p(k)+dub_xb(2*k+1)**2+dub_xb(2*k+2)**2
       enddo
       nbk=nbk+1
    enddo
    if(nbk.eq.0) return
    p=p/(real(nbk)*NB)                     !E|X_k|^2/N: the power of a sample, per bin
    l=2
    do while(l.lt.nt)
       l=2*l
    enddo
    if(allocated(dub_xl)) then
       if(size(dub_xl).ne.l+2) deallocate(dub_xl)
    endif
    if(.not.allocated(dub_xl)) allocate(dub_xl(l+2))
    call random_seed(size=m)
    allocate(seed(m))
    seed=nseed+7919*[(j,j=1,m)]
    call random_seed(put=seed)
    do i=1,l,2                            !White noise of unit power
       call random_number(g)
       r=sqrt(-2.0*log(max(g(1),1.e-12)))
       dub_xl(i)=r*cos(6.2831853*g(2))
       dub_xl(i+1)=r*sin(6.2831853*g(2))
    enddo
    dub_xl(l+1:l+2)=0.
    call four2a(dub_xl,l,1,-1,0)
    do k=0,l/2                            !... given the spectrum of the part received
       j=min(NB/2,nint(real(k)*NB/l))
       dub_xl(2*k+1)=dub_xl(2*k+1)*sqrt(p(j))
       dub_xl(2*k+2)=dub_xl(2*k+2)*sqrt(p(j))
    enddo
    call four2a(dub_xl,l,1,1,-1)
    do i=1,nt
       iw(navail+i)=int(nint(max(-32767.0,min(32767.0,dub_xl(i)/l))),c_int16_t)
    enddo
    call get_environment_variable('DUB2_DEBUG',env,status=i)
    if(i.eq.0) write(0,'(a,i9,a,f9.1,a,f9.1)') 'dub early fill from',navail,': rms received', &
         sqrt(sum(real(iw(1:navail))**2)/navail),', filled',sqrt(sum(real(iw(navail+1:npts))**2)/nt)
  end subroutine dub_fill_noise

  subroutine emit_diagnostic(this,line)
    use prog_args, only: data_dir
    class(dub_decoder), target, intent(inout) :: this
    character(len=*), intent(in) :: line
    integer ios
    if(associated(this%diagnostic)) then
       call this%diagnostic(trim(line))
    else if(.not.this%engine_active) then
       open(22,file=trim(data_dir)//'/dub_decodes.txt',status='unknown',position='append',iostat=ios)
       if(ios==0) then
          write(22,'(a)') trim(line)
          close(22)
       endif
    endif
  end subroutine

  subroutine decode(this,callback,iwave0,nqd0,nutc,ntrperiod,nsubmode,nfqso,  &
       ntol,ndepth,nfa0,nfb0,lclearave,single_decode,lagain,max_drift0,      &
       lnewdat0,emedelay,mycall,hiscall,hisgrid,nQSOprogress,ncontest,       &
       ldubpileup,lapcqonly,navg0,nqf)

! Top-level routine that organizes the decoding of DUB signals
! Input:  iwave            Raw data, i*2
!         nutc             UTC for time-tagging the decode
!         ntrperiod        T/R sequence length (s)
!         nsubmode         Tone-spacing indicator, 0-4 for A-E
!         nfqso            Target signal frequency (Hz)
!         ntol             Search range around nfqso (Hz)
!         ndepth           Optional decoding level
!         lclearave        Flag to clear the message-averaging arrays
!         emedelay         Sync search extended to cover EME delays
!         nQSOprogress     Auto-sequencing state for the present QSO
!         ncontest         Supported contest type
!         ldubpileup       DUB Pileup AP flag policy
!         lapcqonly        Flag to use AP only for CQ calls
! Output: sent to the callback routine for display to user

    use timer_module, only: timer
    use packjt77
    use, intrinsic :: iso_c_binding
    use dub                               !Shared variables
    use prog_args
    use types
    use dub_callers, only: DUB_MAX_CALLERS,dub_load_callers,dub_expire_callers
    use dub2, only: dub_is_v2,dub2_rx,dub2_bw,dub2_clear_avg,dub2_more,dub2_late
    use dub_mw, only: dubw_rx,dubw_clear
    use dub_frame, only: dub_mult
    use dub_tx, only: gendub_for_state
    use dub_short, only: short_mycall
 
    parameter (NMAX=300*12000)  !Max TRperiod is 300 s

    class(dub_decoder), target, intent(inout) :: this

    procedure(dub_decode_callback) :: callback
    character(len=12) :: mycall, hiscall  !Used for AP decoding
    character(len=6) :: hisgrid
    character*37 decoded                  !Decoded message
    character*37 decodes(100)
    character*77 c77
    character*78 c78
    character*6 cutc
    character c6*6,c4*4,cmode*4
    character*80 fmt
    integer(c_int16_t), intent(in) :: iwave0(*)
    integer(c_int16_t), allocatable :: iwave(:)   !iwave0 with impulse noise blanked, carriers taken out
    integer ncarx,jpl,kpl,ienv
    logical lwfirst,lwdone,lwinwin
    character(len=8) cenv
    character*37 pmsg
    real xdtdecodes(100)
    real f0decodes(100)
    integer dat4(13)                      !Decoded message as 12 6-bit integers
    integer dgen(13)
    integer nqf(20)
    integer stageno                       !Added by W3SZ
    integer time,history_status
    integer iflagdec                      !Recovered spare 78th bit
    logical lclearave,lnewdat0,ldubpileup,lapcqonly,unpk77_success
    logical single_decode,lagain
    complex, pointer :: c00(:)
    character(len=512) :: diagnostic_line
    type(q3list), pointer :: callers(:)
    integer :: effort,display_utc
    character*77 c77v2(120),lc77(411),apc77(2)   !DUB2 decodes, expected messages, a-priori prefixes
    character*37 lmsg(411),msgsent,apmsg
    integer iflagv2(120),idecv2(120),nusedv2(120),itone1(71),nv2,ia2,ib2,nlist,nap
    integer :: nshown
    logical lstd,lwide,lwonly
    integer wapmask(13,4),wapsym(13,4),wapidec(4),nwap    !A-priori sets for the wide-spread receiver
    integer, parameter :: MAXW=8                          !Its decodes: stations on one frequency
    integer wknown(13,1),wdat4(13,MAXW),widec(MAXW),wnused(MAXW),nwd,nwk,iw1
    real wdt(MAXW),wf0(MAXW),wsnr(MAXW),wwidth(MAXW)
    real dtv2(120),f0v2(120),snrv2(120)


    call this%initialize()
    call dub_select(this%state)
    this%state%legacy_output=.not.this%engine_active
    if(this%engine_active) then
       this%state%knowledge=>this%knowledge
    else
       nullify(this%state%knowledge)
       this%state%spectra_valid=.false.
       this%state%analytic_valid=.false.
    endif
    callers=>this%callers
    nqf=0
    effort=ndepth
    display_utc=nutc
    if(this%engine_active.and.ntrperiod>=60) display_utc=nutc/100

! Start by setting some parameters and allocating storage for large arrays
    call sec0(0,tdecode)
    stageno=0
    ndecodes=0
    decodes=' '
    f0decodes=0.
    xdtdecodes=0.
    nfa=nfa0
    nfb=nfb0
    nqd=nqd0
    lnewdat=lnewdat0
    max_drift=max_drift0
    idec=-1
    idf=0
    idt=0
    nrc=-2
    mode_dub=dub_mult(ntrperiod,nsubmode)
! The EME letters accumulate periods always, whatever the program's switch says (dub36): a weak
! station is the purpose of these modes.  DUB-HF (4096, 8192) keeps the switch.
    if(mode_dub.lt.4096) effort=ior(effort,16)
! Letters beyond E and spacings that are not a power of two exist only in the wide-spread
! receiver (lib/dub/dub_mw.f90); the code inherited from Q65 is sized for A-E.
    lwonly=nsubmode.gt.4 .or. iand(mode_dub,mode_dub-1).ne.0
    call get_environment_variable('DUB_WIDEONLY',cenv,status=ienv)   !(dub28 tests: the wide receiver alone)
    if(ienv.eq.0) lwonly=.true.
    lwide=.false.
    short_mycall=mycall
    lwfirst=.false.
    lwdone=.false.
    npts=ntrperiod*12000
    allocate(iwave(npts))
    iwave=iwave0(1:npts)
    if(dub_navail.gt.0 .and. dub_navail.lt.npts) call dub_fill_noise(iwave,npts,dub_navail,nutc)
    call dub_blank_impulses(iwave,npts)
    call dub_cancel_carriers(iwave,npts,ntrperiod,ncarx)   !lib/dub/dub_carrier.f90
    nfft1=ntrperiod*12000
    nfft2=ntrperiod*6000
    npasses=1
    nhist2=this%caller_count
    history_status=0
    if(lagain) effort=ior(effort,3)       !Use 'Deep' for manual DUB decodes
    if(this%engine_active) then
       this%knowledge%dxcall13=hiscall
       this%knowledge%mycall13=mycall
    else
       dxcall13=hiscall
       mycall13=mycall
    endif
    if(ncontest.eq.1.and..not.this%engine_active) then
! NA VHF, WW-Digi, or ARRL Digi Contest
       call dub_load_callers(trim(data_dir)//'/tsil.dub',callers,nhist2,history_status)
       if(history_status.eq.0) call dub_expire_callers(callers,nhist2,time())
    endif

! Determine the T/R sequence: iseq=0 (even), or iseq=1 (odd)
    n=nutc
    if(.not.this%engine_active.and.ntrperiod.ge.60.and.nutc.le.2359) n=100*n
    write(cutc,'(i6.6)') n
    read(cutc,'(3i2)') ih,im,is
    nsec=3600*ih + 60*im + is
    iseq=mod(nsec/ntrperiod,2)

    if(lclearave) call dub_clravg
    if(lclearave) call dubw_clear(-1)


    if(lagain) then
       call dub_hist(nfqso,dxcall=hiscall,dxgrid=hisgrid)
    endif

    nsps=dub_nsps(ntrperiod)

    baud=12000.0/nsps
    this%callback_out => callback
    this%callback => dub_early_filter
    dub_again=lagain
    nFadingModel=1

    if(dub_is_v2(ntrperiod,mode_dub)) then
! 1024-tone DUB2 frame: blind search over the passband and decoding in lib/dub/dub2.f90
       bw=dub2_bw(ntrperiod,mode_dub)
       ia2=nfa
       ib2=nfb
       if(single_decode) then
          ia2=max(nfa,nfqso-ntol)
          ib2=nfqso+ntol+nint(bw)
       endif
! The whole signal must lie inside the range searched: make room for one at the QSO frequency
       ib2=min(5900,max(ib2,ia2+nint(bw)+50,nfqso+ntol+nint(bw)+50))
       nlist=0                            !Messages expected from hiscall, as in DUB1's list decoding
       n=0
       if(ichar(hiscall(1:1)).ne.0) call dub_list_messages(mycall,hiscall,hisgrid,lmsg,n)
       do i=1,n
          i3=-1
          n3=-1
          call gendub_for_state(lmsg(i),1,msgsent,itone1,i3,n3,0,this%state%knowledge,c77out=c77)
          if(i3.lt.0 .or. n3.lt.0) cycle
          if(any(lc77(1:nlist).eq.c77)) cycle
          nlist=nlist+1
          lc77(nlist)=c77
       enddo
! Pileup: the messages every caller heard may send us - "MyCall Caller Grid", "... R Grid", RRR,
! RR73, 73 - as the 64-tone frames have had (dub_set_list2) and Q65 Pileup has (dub28).
       if(ncontest.eq.1 .and. nhist2.gt.0 .and. mycall(1:1).ne.' ') then
          do jpl=1,min(nhist2,DUB_MAX_CALLERS)
             if(callers(jpl)%call(1:1).eq.' ') cycle
             do kpl=1,5
                pmsg=trim(mycall)//' '//trim(callers(jpl)%call)
                if(kpl.eq.1) pmsg=trim(pmsg)//' '//callers(jpl)%grid
                if(kpl.eq.2) pmsg=trim(pmsg)//' R '//callers(jpl)%grid
                if(kpl.eq.3) pmsg=trim(pmsg)//' RRR'
                if(kpl.eq.4) pmsg=trim(pmsg)//' RR73'
                if(kpl.eq.5) pmsg=trim(pmsg)//' 73'
                if(kpl.le.2 .and. callers(jpl)%grid(1:1).eq.' ') cycle
                i3=-1
                n3=-1
                call gendub_for_state(pmsg,1,msgsent,itone1,i3,n3,0,this%state%knowledge,c77out=c77)
                if(i3.lt.0 .or. n3.lt.0) cycle
                if(any(lc77(1:nlist).eq.c77) .or. nlist.ge.size(lc77)) cycle
                nlist=nlist+1
                lc77(nlist)=c77
             enddo
          enddo
       endif
       nap=0                              !First callsign assumed when a blind decode fails: MyCall, CQ
       call dub_stdcall(mycall,lstd)
       do i=1,2
          apmsg='CQ K9AN FN20'
          if(i.eq.1) apmsg=trim(mycall)//' K9AN FN20'
          if(i.eq.1 .and. (.not.lstd .or. mycall(1:1).eq.' ')) cycle
          i3=-1
          n3=-1
          call gendub_for_state(apmsg,1,msgsent,itone1,i3,n3,0,this%state%knowledge,c77out=c77)
          if(i3.lt.0 .or. n3.lt.0) cycle
          nap=nap+1
          apc77(nap)=c77
       enddo
       call dub2_rx(iwave,ntrperiod,mode_dub,ia2,ib2,iand(effort,3),max_drift,nfqso,ntol,nlist,lc77,  &
            nap,apc77,iseq,iand(effort,16).ne.0,lclearave,lnewdat,120,nv2,c77v2,iflagv2,idecv2,     &
            nusedv2,                                                                           &
            dtv2,f0v2,snrv2)
       nshown=0
35     continue
       do i=nshown+1,nv2
          call dub_unpack(c77v2(i),1,decoded,unpk77_success)
          if(.not.unpk77_success) cycle
          idec=idecv2(i)
          nused=nusedv2(i)
          iflagdec=iflagv2(i)
          snr1=snrv2(i)
          dub_snr_exact=snrv2(i)
          call this%callback(nutc,snr1,nint(snrv2(i)),dtv2(i),f0v2(i),decoded,idec,nused,   &
               ntrperiod,iflagdec)
          if(ncontest.eq.1) then
             call record_caller(this,nint(f0v2(i)),decoded,callers,nhist2,history_status.eq.0)
          else
             call dub_hist(nint(f0v2(i)),msg0=decoded)
          endif
       enddo
! DUB-HF, a crowded band: those were in time for the next transmission; the rest comes late
       if(dub2_more .and. nshown.eq.0) then
          call flush(6)
          nshown=nv2
          dub2_late=nv2+1
          call dub2_rx(iwave,ntrperiod,mode_dub,ia2,ib2,iand(effort,3),max_drift,nfqso,ntol,nlist,lc77,  &
               nap,apc77,iseq,.false.,.false.,.false.,120,nv2,c77v2,iflagv2,idecv2,nusedv2,dtv2,f0v2,snrv2)
          go to 35
       endif
       go to 999
    endif

!    ibwa=max(1,int(1.8*log(baud*mode_dub)) + 5)
!### This needs work!
    ibwa=1                          !DUB-60A
    if(mode_dub.eq.2) ibwa=3        !DUB-60B
    if(mode_dub.eq.4) ibwa=8        !DUB-60C
    if(mode_dub.eq.8) ibwa=8        !DUB-60D
    if(mode_dub.eq.16) ibwa=8       !DUB-60E
!###

!    ibwb=min(15,ibwa+4)
    ibwb=min(15,ibwa+6)
    maxiters=40
    if(iand(effort,3).eq.2) maxiters=60
    if(iand(effort,3).eq.3) then
       ibwa=max(1,ibwa-2)
       ibwb=min(15,ibwb+2)
       maxiters=100
    endif

! Generate codewords for full-AP list decoding
    if(ichar(hiscall(1:1)).eq.0) hiscall=' '
    if(ichar(hisgrid(1:1)).eq.0) hisgrid=' '
    ncw=0
    if(nqd.eq.1 .or. lagain .or. ncontest.eq.1) then
       if(ncontest.eq.1) then
          call dub_set_list2(mycall,hiscall,hisgrid,callers,nhist2,   &
               codewords,ncw)
       else
          call dub_set_list(mycall,hiscall,hisgrid,codewords,ncw)
       endif
    endif
    dgen=0
    call dub_enc(dgen,codewords)         !Initialize the DUB codec
    nused=1
    iavg=0

! W3SZ patch: Initialize AP params here, rather than afer the call to ana64().
    call ft8apset(mycall,hiscall,ncontest,apsym0,aph10,this%state%knowledge) ! Generate ap symbols
    where(apsym0.eq.-1) apsym0=0
    npasses=2
    if(nQSOprogress.eq.5) npasses=3

    if(lwonly) then
       snr1=0.
       go to 90
    endif
! The wide receiver first (dub28): on this PC (4 cores) the narrow path inherited from Q65 took
! 6 of the 8 s of an empty 60C period and added about one decode in ten (wideonly.py: 51 against
! 46 of 96).  So it runs only when the wide receiver has found nothing; a period with a station
! in it is decoded in about 2.5 s instead of 5-9.  DUB_NARROWFIRST=1: the order of dub27.
    call get_environment_variable('DUB_NARROWFIRST',cenv,status=ienv)
    if(ienv.ne.0 .and. .not.lwdone) then
       lwfirst=.true.
       snr1=0.
       go to 90
    endif
85  call timer('dub_dec0',0)
! Call top-level routine in dub module: establish sync and try for a
! q3 or q0 decode.
    call dub_dec0(iavg,iwave,ntrperiod,nfqso,ntol,lclearave,  &
         emedelay,xdt,f0,snr1,width,dat4,snr2,idec,stageno)
    call timer('dub_dec0',1)

    if(idec.ge.0) then
       dtdec=xdt                    !We have a q3 or q0 decode at nfqso
       f0dec=f0
       go to 100
    endif

    if(ncontest.eq.1 .and. lagain .and. iand(effort,16).eq.16) go to 50
    if(ncontest.eq.1 .and. lagain .and. iand(effort,16).eq.0) go to 100

! Prepare for a single-period decode with iaptype = 0, 1, 2, or 4
    call dub_analytic(iwave,npts)
    c00=>this%state%analytic          !Convert to complex c00() at 6000 Sa/s
    if(lapcqonly) npasses=1
    nsync=max(1,this%state%nsync)
    do isync=1,nsync                    !Loop over ranked sync hypotheses
    if(this%state%nsync.ge.1) then
       xdt=this%state%sync_xdt(isync)
       f0=this%state%sync_f0(isync)
    endif
    jpk0=(xdt+1.0)*6000                      !Index of nominal start of signal
    if(ntrperiod.le.30) jpk0=(xdt+0.5)*6000  !For shortest sequences
    if(jpk0.lt.0) jpk0=0
    iaptype=0
    do ipass=0,npasses                  !Loop over AP passes
       if(ipass.ge.1 .and. isync.gt.3) exit  !AP only on the three best hypotheses
       apmask=0                         !Try first with no AP information
       apsymbols=0
       if(ipass.ge.1) then
          ! Subsequent passes use AP information appropiate for nQSOprogress
          call dub_ap(nQSOprogress,ipass,ncontest,ldubpileup,lapcqonly,iaptype, &
               apsym0,apmask1,apsymbols1)
          write(c78,1050) apmask1
1050      format(78i1)
          read(c78,1060) apmask
1060      format(13b6.6)
          write(c78,1050) apsymbols1
          read(c78,1060) apsymbols
       endif

       if(dub_left().lt.0.) exit        !Out of time (lib/dub/dub_time.f90)
       ieffort=effort                   !Full search effort on the best hypothesis only
       if(isync.gt.1) ieffort=ior(iand(effort,not(3)),1)
       call timer('dubloop1',0)
       call dub_loops(this%workspace,c00,npts/2,nsps/2,nsubmode,ieffort,jpk0,   &
            xdt,f0,iaptype,xdt1,f1,snr2,dat4,idec)
       call timer('dubloop1',1)
       if(idec.ge.0) then
          dtdec=xdt1
          f0dec=f1
          go to 100       !Successful decode, we're done
       endif
    enddo  ! ipass
    enddo  ! isync

    if(iand(effort,16).eq.0 .or. navg(iseq).lt.2) go to 100

! There was no single-transmission decode. Try for an average 'q3n' decode.
50  iavg=1
    call timer('list_avg',0)
! Call top-level routine in dub module: establish sync and try for a q3
! decode, this time using the cumulative 's1a' symbol spectra.
    call dub_dec0(iavg,iwave,ntrperiod,nfqso,ntol,lclearave,  &
         emedelay,xdt,f0,snr1,width,dat4,snr2,idec,stageno)
    call timer('list_avg',1)

    if(idec.ge.0) then
       dtdec=xdt               !We have a list-decode result from averaged data
       f0dec=f0
       nused=navg(iseq)
       go to 100
    endif

! There was no 'q3n' decode.  Try for a 'q[0124]n' decode.
! Call top-level routine in dub module: establish sync and try for a q[012]n
! decode, this time using the cumulative 's1a' symbol spectra.

    call timer('dub_avg ',0)
    iavg=2
    call dub_dec0(iavg,iwave,ntrperiod,nfqso,ntol,lclearave,  &
         emedelay,xdt,f0,snr1,width,dat4,snr2,idec,stageno)
    call timer('dub_avg ',1)
    if(idec.ge.0) then
       dtdec=xdt                          !We have a q[012]n result
       f0dec=f0
       nused=navg(iseq)
    endif

100 if(idec.lt.0 .and. max_drift.eq.50) then
       stageno = 5
       call timer('dub_dec0',0)
       ! Call top-level routine in dub module: establish sync and try for a
       ! q3 or q0 decode.
       call dub_dec0(iavg,iwave,ntrperiod,nfqso,ntol,lclearave,  &
            emedelay,xdt,f0,snr1,width,dat4,snr2,idec,stageno)
       call timer('dub_dec0',1)
       if(idec.ge.0) then
          dtdec=xdt             !We have a q[012]n result
          f0dec=f0
       endif
    endif                       ! if(idec.lt.0)

! Nothing so far: the receiver built for large Doppler spread (EME on 10 GHz and above), which
! also accumulates up to eight periods.  A decode by the code above ends its accumulation.
! It also looks for further stations on the same frequency: what has just been decoded is
! taken out of the spectra, then every station it decodes itself, and the search repeated.
90  nwk=0
    if(idec.ge.0) then
       nwk=1
       wknown(:,1)=dat4
    endif
    if(lwdone) go to 95                 !(the wide receiver has run already: see lwfirst)
    nwd=0
    iw1=1
    if(.true.) then
       nwap=0
       do ipass=1,npasses
          call dub_ap(nQSOprogress,ipass,ncontest,ldubpileup,lapcqonly,iaptype, &
               apsym0,apmask1,apsymbols1)
          if(all(apmask1.eq.0) .or. nwap.ge.4) cycle
          nwap=nwap+1
          write(c78,1050) apmask1
          read(c78,1060) wapmask(:,nwap)
          write(c78,1050) apsymbols1
          read(c78,1060) wapsym(:,nwap)
          wapidec(nwap)=iaptype
       enddo
       call timer('dubw_rx ',0)
! (the whole passband, unless this is a decode at the QSO frequency only)
       i=nfqso-ntol
       j=nfqso+ntol
       if(.not.single_decode .and. .not.lagain) then
          i=min(i,nfa)
          j=max(j,nfb-nint(65*baud*mode_dub))
       endif
       call dubw_rx(iwave,ntrperiod,mode_dub,nfqso,ntol,i,j,maxiters,codewords,ncw,nwap,wapmask,wapsym,  &
            iseq,iand(effort,16).ne.0,lnewdat,nwk,wknown,MAXW,nwd,wdat4,widec,wnused,wdt,wf0,wsnr,wwidth)
       call timer('dubw_rx ',1)
       do i=1,nwd
          if(widec(i).gt.3 .and. widec(i).ne.9) widec(i)=wapidec(widec(i)-3)   !(9: a frame of dub25 or older)
       enddo
       if(idec.lt.0 .and. nwd.ge.1) then       !Its first decode is reported by the code below ...
          dat4=wdat4(:,1)
          idec=widec(1)
          nused=wnused(1)
          dtdec=wdt(1)
          f0dec=wf0(1)
          snr2=wsnr(1)
          lwide=.true.
          iw1=2
       endif
    endif
    lwdone=.true.
! The narrow path when the wide receiver has nothing at the QSO frequency (whatever it found elsewhere
! in the band: those are reported below) and time is left.  Its first decode is then not taken as
! the one at the QSO frequency.
    if(lwfirst) then
       lwinwin=.false.
       do i=1,nwd
          if(abs(wf0(i)-nfqso).le.ntol+1.0) lwinwin=.true.
       enddo
       if(.not.lwinwin .and. dub_left().gt.0.15*min(dub_budget,1.e3)) then
          lwfirst=.false.
          idec=-1
          lwide=.false.
          iw1=1
          go to 85
       endif
    endif

95  decoded='                                     '
! A decode by the narrow path ends the accumulation of the wide receiver, as when it ran first
    if(lwdone .and. .not.lwfirst .and. .not.lwide .and. idec.ge.0) call dubw_clear(iseq)
    if(idec.ge.0) then
! idec Meaning
! ------------------------------------------------------
! -1:  No decode
!  0:  Decode without AP information
!  1:  Decode with AP for "CQ        ?   ?"
!  2:  Decode with AP for "MyCall    ?   ?"
!  3:  Decode with AP for "MyCall DxCall ?"

! Unpack decoded message for display to user
       iflagdec=iand(dat4(13),1)     !Recover the spare 78th bit before it's shifted away
       write(c77,1000) dat4(1:12),dat4(13)/2
1000   format(12b6.6,b5.5)
       call dub_unpack(c77,1,decoded,unpk77_success) !Unpack to get decoded
       idupe=0
       do i=1,ndecodes
          if(decodes(i).eq.decoded) idupe=1
       enddo
       if(idupe.eq.0 .and. unpk77_success) then
          ndecodes=min(ndecodes+1,100)
          decodes(ndecodes)=decoded
          f0decodes(ndecodes)=f0dec
          xdtdecodes(ndecodes)=dtdec
          if(.not.lwide) call dub_snr(dat4,dtdec,f0dec,mode_dub,snr2)
          nsnr=nint(snr2)
          dub_snr_exact=snr2
          call this%callback(nutc,snr1,nsnr,dtdec,f0dec,decoded,    &
               idec,nused,ntrperiod,iflagdec)
          if(ncontest.eq.1) then
             call record_caller(this,nint(f0dec),decoded,callers,nhist2,history_status.eq.0)
          else
             call dub_hist(nint(f0dec),msg0=decoded)
          endif
          if(iand(effort,128).ne.0 .and. .not.lagain .and.      &
               int(abs(f0dec-nfqso)).le.ntol ) call dub_clravg    !AutoClrAvg
          call sec0(1,tdecode)
          if(associated(this%diagnostic).or..not.this%engine_active) then
! Save decoding parameters to dub_decoded.dat, for later analysis.
             write(cmode,'(i3)') ntrperiod
             cmode(4:4)=char(ichar('A')+nsubmode)
             c6=hiscall(1:6)
             if(c6.eq.'      ') c6='<b>   '
             c4=hisgrid(1:4)
             if(c4.eq.'    ') c4='<b> '
             fmt='(i6.4,1x,a4,i5,4i2,8i3,i4,f6.2,f7.1,f6.1,f7.1,f6.2,'//   &
                  '1x,a6,1x,a6,1x,a4,1x,a)'
             if(ntrperiod.le.30) fmt(5:5)='6'
             if(idec.eq.3) nrc=0
             write(diagnostic_line,fmt) display_utc,cmode,nfqso,nQSOprogress,idec,idfbest,idtbest, &
                  ibwa,ibwb,ibw,ndistbest,nused,icand,ncand,nrc,effort,xdt,    &
                  f0,snr2,plog,tdecode,mycall(1:6),c6,c4,trim(decoded)
             call emit_diagnostic(this,diagnostic_line)
          endif
       endif
    endif
    do i=iw1,nwd                               !... and the others here
       iflagdec=iand(wdat4(13,i),1)
       write(c77,1000) wdat4(1:12,i),wdat4(13,i)/2
       call dub_unpack(c77,1,decoded,unpk77_success)
       if(.not.unpk77_success) cycle
       if(any(decodes(1:ndecodes).eq.decoded)) cycle
       ndecodes=min(ndecodes+1,100)
       decodes(ndecodes)=decoded
       f0decodes(ndecodes)=wf0(i)
       xdtdecodes(ndecodes)=wdt(i)
       dub_snr_exact=wsnr(i)
       call this%callback(nutc,snr1,nint(wsnr(i)),wdt(i),wf0(i),decoded,widec(i),wnused(i),   &
            ntrperiod,iflagdec)
       call dub_hist(nint(wf0(i)),msg0=decoded)
    enddo
    navg0=1000*navg(0) + navg(1)
    if(single_decode .or. lagain .or. lwonly .or. lwfirst) go to 900   !(lwfirst: the narrow path did not run)

    do icand=1,ncand
       if(dub_left().lt.0.) exit           !Out of time (lib/dub/dub_time.f90)
! Prepare for single-period candidate decodes with iaptype = 0, 1, 2, or 4
       snr1=candidates(icand,1)
       xdt= candidates(icand,2)
       f0 = candidates(icand,3)
       do i=1,ndecodes
          fdiff=f0-f0decodes(i)
          if(fdiff.gt.-baud*mode_dub .and. fdiff.lt.65*baud*mode_dub) go to 800
       enddo

!###  TEST REGION
       if(ncontest.eq.-1) then
          call timer('dub_dec0',0)
! Call top-level routine in dub module: establish sync and try for a
! q3 or q0 decode.
          call dub_dec0(iavg,iwave,ntrperiod,nint(f0),ntol,lclearave,  &
               emedelay,xdt,f0,snr1,width,dat4,snr2,idec,stageno)
          call timer('dub_dec0',1)
          if(idec.ge.0) then
             dtdec=xdt                    !We have a q3 or q0 decode at f0
             f0dec=f0
             go to 200
          endif
       endif
!###
       jpk0=(xdt+1.0)*6000                   !Index of nominal start of signal
       if(ntrperiod.le.30) jpk0=(xdt+0.5)*6000  !For shortest sequences
       if(jpk0.lt.0) jpk0=0
       call dub_analytic(iwave,npts)
    c00=>this%state%analytic       !Convert to complex c00() at 6000 Sa/s
       call ft8apset(mycall,hiscall,ncontest,apsym0,aph10,this%state%knowledge) ! Generate ap symbols
       where(apsym0.eq.-1) apsym0=0

       npasses=2
       if(nQSOprogress.eq.5) npasses=3
       if(lapcqonly) npasses=1
       iaptype=0
       do ipass=0,npasses                  !Loop over AP passes
!          write(*,3001) nutc,icand,ipass,f0,xdt,snr1
!3001      format('a',i5.4,2i3,3f7.1)
          apmask=0                         !Try first with no AP information
          apsymbols=0
          if(ipass.ge.1) then
          ! Subsequent passes use AP information appropiate for nQSOprogress
             call dub_ap(nQSOprogress,ipass,ncontest,ldubpileup,lapcqonly,iaptype, &
                  apsym0,apmask1,apsymbols1)
             write(c78,1050) apmask1
             read(c78,1060) apmask
             write(c78,1050) apsymbols1
             read(c78,1060) apsymbols
          endif

          call timer('dubloop2',0)
          call dub_loops(this%workspace,c00,npts/2,nsps/2,nsubmode,effort,jpk0,   &
               xdt,f0,iaptype,xdt1,f1,snr2,dat4,idec)
          call timer('dubloop2',1)
!          write(*,3001) '=e',nfqso,ntol,ndepth,xdt,f0,idec
          if(idec.ge.0) then
             dtdec=xdt1
             f0dec=f1
             go to 200       !Successful decode, we're done
          endif
       enddo  ! ipass

200    decoded='                                     '
       if(idec.ge.0) then
! Unpack decoded message for display to user
          iflagdec=iand(dat4(13),1)  !Recover the spare 78th bit before it's shifted away
          write(c77,1000) dat4(1:12),dat4(13)/2
          call dub_unpack(c77,1,decoded,unpk77_success) !Unpack to get decoded
          idupe=0
          do i=1,ndecodes
             if(decodes(i).eq.decoded) idupe=1
          enddo
          if(idupe.eq.0 .and. unpk77_success) then
             ndecodes=min(ndecodes+1,100)
             decodes(ndecodes)=decoded
             f0decodes(ndecodes)=f0dec
             call dub_snr(dat4,dtdec,f0dec,mode_dub,snr2)
             nsnr=nint(snr2)
             dub_snr_exact=snr2
             call this%callback(nutc,snr1,nsnr,dtdec,f0dec,decoded,    &
                  idec,nused,ntrperiod,iflagdec)
             if(ncontest.eq.1) then
                call record_caller(this,nint(f0dec),decoded,callers,nhist2,history_status.eq.0)
             else
                call dub_hist(nint(f0dec),msg0=decoded)
             endif
             if(iand(effort,128).ne.0 .and. .not.lagain .and.      &
                  int(abs(f0dec-nfqso)).le.ntol ) call dub_clravg    !AutoClrAvg
             call sec0(1,tdecode)
             if(associated(this%diagnostic).or..not.this%engine_active) then
! Save decoding parameters to dub_decoded.dat, for later analysis.
                write(cmode,'(i3)') ntrperiod
                cmode(4:4)=char(ichar('A')+nsubmode)
                c6=hiscall(1:6)
                if(c6.eq.'      ') c6='<b>   '
                c4=hisgrid(1:4)
                if(c4.eq.'    ') c4='<b> '
                fmt='(i6.4,1x,a4,i5,4i2,8i3,i4,f6.2,f7.1,f6.1,f7.1,f6.2,'//   &
                     '1x,a6,1x,a6,1x,a4,1x,a)'
                if(ntrperiod.le.30) fmt(5:5)='6'
                if(idec.eq.3) nrc=0
                write(diagnostic_line,fmt) display_utc,cmode,nfqso,nQSOprogress,idec,idfbest,    &
                     idtbest,ibwa,ibwb,ibw,ndistbest,nused,icand,ncand,nrc,  &
                     effort,xdt,f0,snr2,plog,tdecode,mycall(1:6),c6,c4,      &
                     trim(decoded)
                call emit_diagnostic(this,diagnostic_line)
             endif
          endif
       endif
800    continue
    enddo  ! icand
    if(iavg.eq.0 .and.navg(iseq).ge.2 .and. iand(effort,16).ne.0 .and. dub_left().gt.0.) go to 50

900 if(ncontest.ne.1 .or. lagain) go to 999
    if(ntrperiod.ne.60 .or. nsubmode.ne.0) go to 999

! This is first time here, and we're running DUB-60A in NA VHF Contest mode.
! Return a list of potential sync frequencies at which to try q3 decoding.

    k=0
    nqf=0
    bw=baud*mode_dub*65
    do i=1,ncand
!       snr1=candidates(i,1)
!       xdt= candidates(i,2)
       f0 = candidates(i,3)
       do j=1,ndecodes          ! Already decoded one at or near this frequency?
          fj=f0decodes(j)
          if(f0.gt.fj-5.0 .and. f0.lt.fj+bw+5.0) go to 990
       enddo
       k=k+1
       nqf(k)=nint(f0)
990    continue
    enddo

999 this%caller_count=nhist2
    return
  end subroutine decode


  subroutine record_caller(this,frequency,message,callers,count,persist)
    class(dub_decoder), target, intent(inout) :: this
    integer, intent(in) :: frequency
    character(len=*), intent(in) :: message
    type(q3list), intent(inout) :: callers(DUB_MAX_CALLERS)
    integer, intent(inout) :: count
    logical, intent(in) :: persist
    if(this%engine_active) then
       call dub_record_caller(callers,count,frequency,message,this%now)
    else
       call dub_hist2(frequency,message,callers,count,persist)
    endif
  end subroutine

end module dub_decode

subroutine dub_blank_impulses(x,n)
! Impulse noise (ignition, electric fences, static crashes): samples more than 6 sigma from zero
! are set to zero, with 1 ms either side for the ringing of the receiver's filters.  Sigma is
! taken per 0.1 s from the median of |x|, which a burst covering less than half of the block
! does not move.  Noise alone passes 6 sigma once in 5e8 samples; a DUB signal, however strong,
! is a sum of steady tones and its peaks stay below 6 x 1.48 x its median (dub28).
! DUB_NOBLANK in the environment switches it off.
  use, intrinsic :: iso_c_binding, only: c_int16_t
  implicit none
  integer, intent(in) :: n
  integer(c_int16_t), intent(inout) :: x(n)
  integer, parameter :: NB=1200, NG=12
  integer i,ib,i1,i2,lo,hi,mid,it,j,thr,nz
  integer a(NB)
  logical, allocatable :: hit(:)
  character(len=8) envd
  call get_environment_variable('DUB_NOBLANK',envd,status=i)
  if(i.eq.0) return
  allocate(hit(n))
  hit=.false.
  nz=0
  do ib=0,(n-1)/NB
     i1=ib*NB+1
     i2=min(n,i1+NB-1)
     a(1:i2-i1+1)=abs(int(x(i1:i2)))
     lo=0
     hi=32768
     do it=1,16                        !Median of |x| by bisection on the value
        mid=(lo+hi)/2
        if(2*count(a(1:i2-i1+1).le.mid).lt.(i2-i1+1)) then
           lo=mid
        else
           hi=mid
        endif
     enddo
     thr=max(6*nint(1.4826*hi),60)     !(60: a recording of digital silence is left alone)
     do i=i1,i2
        if(abs(int(x(i))).gt.thr) then
           do j=max(1,i-NG),min(n,i+NG)
              hit(j)=.true.
           enddo
           nz=nz+1
        endif
     enddo
  enddo
  if(nz.gt.0) where(hit) x=0
  deallocate(hit)
end subroutine dub_blank_impulses
