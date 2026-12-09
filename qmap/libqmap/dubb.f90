module qmap_dub_mmdec_mod

! DUB twin of lib/map65_mmdec.f90: runs the DUB decoder on QMAP's 12 kHz
! handoff buffer.  It owns its decoder object; Q65's is never touched.

  use dub_decode
  implicit none

  type(dub_decoder), save :: my_dub

! All decodes of the latest dub_mmdec call: a DUB2 search can return several.
  integer, parameter :: MAXDEC=120
  integer :: ndec=0,nsnrd(MAXDEC)
  real :: xdtd(MAXDEC),freqd(MAXDEC)
  character(len=37) :: msgd(MAXDEC)

contains

subroutine dub_mmdec(nutc,id2,nqd,ntrperiod,nsubmode,nfa,nfb,nfqso,   &
     ntol,newdat,nagain,max_drift,ndepth,mycall,hiscall,hisgrid)

  use timer_module, only: timer
  use iso_fortran_env, only: int16
  use dub_doppler, only: dop_c1,dop_c2,dub_dechirp

  integer(int16) id2(300*12000)
  integer nqf(20)
  integer nutc,nqd,ntrperiod,nsubmode,nfa,nfb,nfqso,ntol
  integer newdat,nagain,max_drift,ndepth,navg0,ncontest,nQSOprogress
  logical lclearave,single_decode,ldubpileup,lapcqonly,lnewdat,lagain
  real emedelay,toff
  character(len=12) :: mycall, hiscall
  character(len=6) :: hisgrid

! The decoder takes these by reference, so they must be variables.
  ncontest=0
  nQSOprogress=0
  lclearave=.false.
  single_decode=.false.
  ldubpileup=.false.
  lapcqonly=.false.
  lnewdat=(newdat.ne.0)
  lagain=(nagain.ne.0)
  emedelay=2.5
  ndec=0

! The station's own Doppler drift over this minute (set by the GUI, zero for none) is taken
! out of the audio first; a frame of the second half-minute starts 30 s into the curve.
  if(dop_c1.ne.0.d0 .or. dop_c2.ne.0.d0) then
     toff=0.
     if(ntrperiod.eq.30 .and. mod(nutc,100).eq.30) toff=30.
     call dub_dechirp(id2,ntrperiod*12000,dop_c1+2.d0*dop_c2*toff,dop_c2)
  endif

  call timer('dec_dub ',0)
  call my_dub%decode(dub_decoded,id2,nqd,nutc,ntrperiod,nsubmode,nfqso,    &
       ntol,ndepth,nfa,nfb,lclearave,single_decode,lagain,max_drift,       &
       lnewdat,emedelay,mycall,hiscall,hisgrid,nQSOprogress,ncontest,      &
       ldubpileup,lapcqonly,navg0,nqf)
  call timer('dec_dub ',1)

  return
end subroutine dub_mmdec

subroutine dub_decoded (this,nutc,snr1,nsnr,dt,freq,decoded,idec,   &
     nused,ntrperiod,iflagdec)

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
  integer, intent(in) :: iflagdec

  if(nutc+snr1+idec+nused+ntrperiod+iflagdec.eq.-999) stop  !Silence unused-argument warnings
  if(associated(this%state)) continue

  nsnr0=nsnr
  xdt0=dt
  nfreq0=nint(freq)
  msg0=decoded
  if(ndec.lt.MAXDEC) then
     ndec=ndec+1
     nsnrd(ndec)=nsnr
     xdtd(ndec)=dt
     freqd(ndec)=freq
     msgd(ndec)=decoded
  endif

  return
end subroutine dub_decoded

end module qmap_dub_mmdec_mod

subroutine dubb(nutc,nqd,nfcal,ntol,ntrperiod,iseq,mycall0,hiscall0,     &
     hisgrid,mode_dub,f0,nkhz_center,newdat,nagain,bClickDecode,          &
     max_drift,offset,ndepth,datetime,ndop00,nhsym,idec)

! DUB twin of q65b: the interface between QMAP and the DUB decoder.  The
! argument names mean what they mean in q65b.  Requests with nagain>=2
! (wav-file export) are not mode-specific and stay in q65b.
!
! Decodes are published in the same fixed row format as Q65's, with a '%'
! straight after the submode ("60A% CQ ...") where Q65 has a blank.

  use dub_decode, only: nsnr0,xdt0,msg0
  use qmap_dub_mmdec_mod, only: dub_mmdec
  use qmap_decode_ipc, only: decode_row_length, ndecodes, result,          &
       add_decode_row
  use iso_fortran_env, only: int16
  use cacb_mod, only: init_cacb
  use qmap_q65_samples_mod, only: build_q65_samples
  use qmap_params, only: nrate_active, nfft_active, nfft_big_active

  parameter (MAXFFT2=336000)               !56*6000 (downsampled to 12 kHz: independent of input rate)
  integer(int16) iwave(300*12000)
  integer offset
  logical*1 bClickDecode
  character*12 mycall0,hiscall0
  character*12 mycall,hiscall
  character*6 hisgrid
  character*3 csubmode
  character(len=decode_row_length) ctmp
  character*20 datetime,datetime1
  save

  call init_cacb(nfft_big_active)
  bwhalf=real(nrate_active)/2000.0         !Half the sampled bandwidth (kHz): 48 at 96 kHz

  if(mycall0(1:1).ne.' ') mycall=mycall0
  if(hiscall0(1:1).ne.' ') hiscall=hiscall0

! Shift tone 0 of the candidate to 1000 Hz in a 12 kHz audio buffer.
  df3=real(nrate_active)/real(nfft_active)
  ipk=(1000.0*f0-1.0)/df3
  nfft1=nfft_big_active
  nfft2=MAXFFT2
  df=real(nrate_active)/nfft1
  nh=nfft2/2
  k0=nint((ipk*df3-1000.0)/df)
  if(k0.lt.nh .or. k0.gt.nfft1-nfft2+1) go to 900
  call build_q65_samples(k0,nfft2,df,iseq,iwave)

  nsubmode=mode_dub-1
  nfa=990                   !Tight limits around ipk for the wideband decode
  nfb=1010
  if(nagain.ge.1) then      !For nagain>=1, use limits of +/- ntol
     nfa=max(100,1000-ntol)
     nfb=min(2500,1000+ntol)
  endif
  nsnr0=-99             !Default snr for no decode

  csubmode(1:2)='60'
  csubmode(3:3)=char(ichar('A')+nsubmode)
  nhhmmss=100*nutc
  nutc1=nutc
  datetime(12:13)='00'
  datetime1=datetime
  if(ntrperiod.eq.30) then
     csubmode(1:2)='30'
     nhhmmss=100*nutc + iseq*30
     nutc1=nhhmmss
     if(iseq.eq.1) datetime1(12:13)='30'
  endif

  nagain2=0
  call dub_mmdec(nutc1,iwave,nqd,ntrperiod,nsubmode,nfa,nfb,1000,ntol,     &
       newdat,nagain2,max_drift,ndepth,mycall,hiscall,hisgrid)

  if(nsnr0.gt.-99) then

     do i=1,ndecodes                        !Check for dupes
        i1=index(result(i)(42:),trim(msg0))
!          If this is a dupe, don't save it again:
        if(i1.gt.0 .and. (.not.bClickDecode .or. nhsym.eq.390)) go to 800
     enddo

     frx=0.001*k0*df+nkhz_center-bwhalf+1.0 - 0.001*nfcal
     fsked=frx - 0.001*ndop00/2.0 - 0.001*offset
     ctmp=csubmode//'% '//trim(msg0)
     call add_decode_row(nhhmmss,frx,fsked,xdt0,nsnr0,ctmp,datetime1)
800  idec=0
  endif

900 flush(12)
  return
end subroutine dubb

subroutine dub2scan(dd,savg,nutc,nfcal,mode_dub,fa,fb,nkhz_center,newdat,max_drift,  &
     offset,ndepth,mycall0,datetime,ndop00,nhsym,ntx30a,ntx30b,bAlso30,      &
     ndisk,tsec0)

! Blind search for DUB2 (1024-tone) signals with tone 0 between fa and fb
! (kHz above the bottom of the sampled band).  These frames have nothing
! like a sync tone to make candidates from, but their decoder finds every
! signal in the 12 kHz stream it is given: so step across the range, one
! 6 kHz slice of the big FFT at a time.  mode_dub is the 60 s submode (1-5);
! the 30 s frames are one letter lower.  Decodes are published as in dubb.
!
! A slice takes about 1 s per frame type, so in real time (ndisk=0) a wide
! range cannot be searched before the next decode is due.  The search then
! stops 16 s after tsec0 and the next minute resumes where this one stopped.
!
! The slices are taken busiest first (dub28): the average spectrum savg over the width of one
! signal, against the median and spread of all such bands in the range; slices with a band 3
! sigma up come first, strongest first, then the rest in turn from where the last minute
! stopped.  A wide band is covered where something is, not 6 kHz after 6 kHz.
!
! The long FFT covers the first 56 s of the minute, and a 30 s frame of the
! second half-minute ends at 58.8 s.  Those frames are therefore searched in
! a second phase, after doing the long FFT again from 4 s on (dd is QMAP's
! I/Q data); the spectrum is left that way, the next decode starts afresh.

  use qmap_dub_mmdec_mod, only: dub_mmdec,ndec,nsnrd,xdtd,freqd,msgd
  use qmap_decode_ipc, only: decode_row_length, ndecodes, result,          &
       add_decode_row
  use iso_fortran_env, only: int16
  use cacb_mod, only: init_cacb
  use qmap_q65_samples_mod, only: build_q65_samples
  use qmap_params, only: nrate_active, nfft_big_active, nsmax_active, nfft_active
  use cacb_mod, only: ca_shift, ca_nvalid
  use timer_module, only: timer
  use dub2, only: dub2_bw,dub_is_v2

  parameter (MAXFFT2=336000)               !The slice: 6 kHz, as in dubb
  parameter (FLO=150.0,FHI=5900.0)         !Part of it that is searched (Hz)
  real dd(2,*)
  real savg(*)                             !Average spectrum, nfft_active bins over the sampled band
  integer(int16) iwave(300*12000)
  integer, allocatable :: order(:)
  logical, allocatable :: isrot(:)                 !order(m) is a slice taken in turn, not for its power
  real, allocatable :: zsl(:),bm(:)
  integer offset
  integer inext(3,0:1)                     !Slice to start with: first half-minute / whole minute /
                                           !second half-minute, kept per even / odd minute so that
                                           !every slice is searched on both T/R sequences
  logical lpass(3)
  logical*1 bAlso30
  character*12 mycall0,mycall,hiscall
  character*6 hisgrid
  character*3 csubmode
  character(len=decode_row_length) ctmp
  character*20 datetime,datetime1
  data inext/6*0/
  save

! Each frame is searched once, when all of it has been received.
  lpass(1)=nhsym.ge.390 .and. ntx30a.le.5                  !60 s
  lpass(2)=bAlso30 .and. nhsym.eq.200 .and. ntx30a.le.5    !30 s, first half
  lpass(3)=bAlso30 .and. nhsym.ge.390 .and. ntx30b.le.5    !30 s, second half
  if(.not.any(lpass)) return

  call init_cacb(nfft_big_active)
  bwhalf=real(nrate_active)/2000.0         !Half the sampled bandwidth (kHz)
  df=real(nrate_active)/nfft_big_active
  mycall=mycall0
  hiscall=' '                              !No QSO partner in a blind search
  hisgrid=' '
  datetime(12:13)='00'

  bw=0.                                                    !Signal bandwidth (Hz) of the frames searched here
  if(dub_is_v2(60,2**(mode_dub-1))) bw=dub2_bw(60,2**(mode_dub-1))
  if(bAlso30 .and. dub_is_v2(30,2**max(0,mode_dub-2))) bw=max(bw,dub2_bw(30,2**max(0,mode_dub-2)))
  if(bw.le.0.) return
  step=FHI-FLO-bw-10.0                     !Slices overlap by 10 Hz
  nslice=max(1,ceiling(1000.0*(fb-fa)/step))
  istage=2
  if(nhsym.eq.200) istage=1

  ipar=mod(nutc,2)
  if(allocated(order)) deallocate(order,zsl,isrot)
  allocate(order(nslice),zsl(nslice),isrot(nslice))
  do iphase=1,2                            !1: frames within the first 56 s; 2: second half-minute
  if(iphase.eq.1 .and. .not.(lpass(1) .or. lpass(2))) cycle
  if(iphase.eq.2 .and. .not.lpass(3)) cycle
  tlimit=16.0
  if(iphase.eq.1 .and. lpass(3)) tlimit=9.0                !Leave time for the second phase
  if(iphase.eq.2) then
     istage=3
     ca_shift=4*nrate_active
     if(ndisk.eq.0) ca_nvalid=min(nsmax_active,nint(0.15*nhsym*nrate_active))  !Received so far
     call timer('fftbig2 ',0)
     call fftbig(dd,nsmax_active)
     call timer('fftbig2 ',1)
     ca_shift=0
     ca_nvalid=0
  endif
  call busiest(zsl,nslcrowd)
  nlow=0
  ilast=-1
  do m=1,nslice
     if(m.gt.1 .and. ndisk.eq.0 .and. sec_midn()-tsec0.gt.tlimit) exit !Always one slice at least
     if(isrot(m)) then
        nlow=nlow+1
        ilast=order(m)
     endif
     f=1000.0*fa + order(m)*step           !Lowest tone 0 of this slice
     k0=min(max(nint((f-FLO)/df),1),nfft_big_active-MAXFFT2+1)
     nfa=nint(f-k0*df)                     !Search limits within the slice
     nfb=min(nint(FHI),nint(min(f+step+10.0,1000.0*fb)-k0*df+bw)+5)
     if(nfa+bw.gt.FHI) cycle               !Top of the sampled band

     do ipass=1,3                          !60 s, 30 s first half, 30 s second half
        if(.not.lpass(ipass) .or. ((ipass.eq.3).neqv.(iphase.eq.2))) cycle
        ntrperiod=60
        iseq=0
        nsubmode=mode_dub-1
        csubmode(1:2)='60'
        nhhmmss=100*nutc
        nutc1=nutc
        datetime1=datetime
        if(ipass.ge.2) then
           ntrperiod=30
           if(ipass.eq.3) iseq=1
           nsubmode=max(0,mode_dub-2)
           csubmode(1:2)='30'
           nhhmmss=100*nutc + iseq*30
           nutc1=nhhmmss
           if(iseq.eq.1) datetime1(12:13)='30'
        endif
        csubmode(3:3)=char(ichar('A')+nsubmode)
        if(.not.dub_is_v2(ntrperiod,2**nsubmode)) cycle       !A 64-tone frame: found by the candidate search

        if(ipass.eq.3) then                !The minute's 30 s is 26 s into the shifted FFT
           call build_q65_samples(k0,MAXFFT2,df,0,iwave,wide=.true.)
           iwave(1:360000)=iwave(312001:672000)
        else
           call build_q65_samples(k0,MAXFFT2,df,iseq,iwave,wide=.true.)
        endif
! The drift search multiplies the cost of a slice: only for the deep (click) decode
        call dub_mmdec(nutc1,iwave,0,ntrperiod,nsubmode,nfa,nfb,nfa,0,     &
             newdat,0,merge(max_drift,0,ndepth.ge.3),ndepth,mycall,hiscall,hisgrid)
        do i=1,ndec
           ctmp=csubmode//'% '//trim(msgd(i))
           do j=1,ndecodes                 !Already found in the overlap, or earlier
              if(index(result(j)(37:),trim(ctmp)).gt.0) go to 10
           enddo
           frx=0.001*(k0*df+freqd(i)) + nkhz_center - bwhalf - 0.001*nfcal
           fsked=frx - 0.001*ndop00/2.0 - 0.001*offset
           call add_decode_row(nhhmmss,frx,fsked,xdtd(i),nsnrd(i),ctmp,datetime1)
10         continue
        enddo
     enddo
  enddo
! A single slice is a click or a narrow span: leave the wideband position alone
  if(nslice.gt.1 .and. ilast.ge.0) inext(istage,ipar)=mod(ilast+1,nslice)   !(after the last one searched in turn)
  enddo  ! iphase

  flush(12)
  return

contains

  subroutine busiest(z,nbusy)
! The slices holding a band of one signal's width well above the rest (z: the highest such band
! of the slice in sigmas of all bands; "well above": 1 sigma over what the largest of that many
! independent bands of noise reaches), strongest first, at most half of them, and with the first
! slice in turn second: every phase searches at least one slice in turn, so a band that is busy
! all the time cannot keep the quiet slices from ever being searched (dub28 audit).
    real, intent(out) :: z(nslice)
    integer, intent(out) :: nbusy
    integer nbb,ib0,ib1,nbm,i,k,j,it,nw,nr
    real dfs,med,mad
    logical, allocatable :: taken(:)
    integer, allocatable :: busy(:),rot(:)
    real, allocatable :: zthr(:)
    dfs=real(nrate_active)/real(nfft_active)
    nbb=max(1,nint(bw/dfs))
    ib0=max(1,nint(1000.0*fa/dfs)+1)
    ib1=min(nfft_active-nbb,nint((1000.0*fb+bw)/dfs)+1)
    z=0.
    nbusy=0
    if(ib1-ib0.ge.10) then
       nbm=ib1-ib0+1
       allocate(bm(nbm))
       do i=1,nbm
          bm(i)=sum(savg(ib0+i-1:ib0+i-1+nbb-1))/nbb
       enddo
       med=quant(bm,nbm,0.5)
       mad=quant(abs(bm-med),nbm,0.5)
       allocate(zthr(nslice))
       zthr=1.e30
       if(mad.gt.0.) then
          do k=1,nslice
             i=nint((1000.0*fa+(k-1)*step)/dfs)+1-ib0+1
             j=nint((1000.0*fa+k*step)/dfs)+1-ib0+1
             i=max(1,i)
             j=min(nbm,j)
             if(j.ge.i) then
                z(k)=(maxval(bm(i:j))-med)/(1.4826*mad)
                nw=max(2,(j-i+1)/nbb)
                zthr(k)=max(3.0,1.0+sqrt(2.0*log(real(nw))))
             endif
          enddo
       endif
       deallocate(bm)
    else
       allocate(zthr(nslice))
       zthr=1.e30
    endif
    allocate(taken(nslice),busy(nslice),rot(nslice))
    taken=.false.
    do k=1,nslice/2                        !Busy ones, strongest first, at most half
       i=maxloc(z-zthr,1,mask=.not.taken)
       if(z(i).lt.zthr(i)) exit
       nbusy=nbusy+1
       busy(nbusy)=i-1
       taken(i)=.true.
    enddo
    nr=0
    do k=0,nslice-1                        !The rest in turn
       i=mod(inext(istage,ipar)+k,nslice)
       if(taken(i+1)) cycle
       nr=nr+1
       rot(nr)=i
    enddo
    j=0                                    !busy 1, the first in turn, busy 2.., then the rest in turn
    if(nbusy.ge.1) then
       j=j+1
       order(j)=busy(1)
       isrot(j)=.false.
    endif
    if(nr.ge.1) then
       j=j+1
       order(j)=rot(1)
       isrot(j)=.true.
    endif
    do k=2,nbusy
       j=j+1
       order(j)=busy(k)
       isrot(j)=.false.
    enddo
    do k=2,nr
       j=j+1
       order(j)=rot(k)
       isrot(j)=.true.
    enddo
    nbusy=min(nbusy,1)                     !(only the strongest busy slice comes before the first in turn)
    deallocate(taken,busy,rot,zthr)
  end subroutine busiest

  real function quant(x,n,q)
    integer, intent(in) :: n
    real, intent(in) :: x(n),q
    real lo,hi,mid
    integer it
    lo=minval(x)
    hi=maxval(x)
    do it=1,40
       mid=0.5*(lo+hi)
       if(count(x.le.mid).lt.q*n) then
          lo=mid
       else
          hi=mid
       endif
    enddo
    quant=hi
  end function quant

end subroutine dub2scan
