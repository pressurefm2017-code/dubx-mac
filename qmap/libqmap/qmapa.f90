subroutine qmapa(dd,ss,savg,newdat,nutc,fcenter,ntol,nfa,nfb,         &
     mousedf,mousefqso,nagain,ntx30a,ntx30b,nfshift,max_drift,offset, &
     nfcal,mycall,hiscall,hisgrid,nfsample,nBaseSubmode,ndepth,       &
     datetime,ndop00,fselected,bAlso30,nhsym,ndub,nDubSubmode,ndisk)

!  Processes timf2 data received from Linrad to find and decode Q65 signals
!  (ndub=0), DUB signals (ndub=1) or both (ndub=2).  DUB has its own base
!  submode, nDubSubmode.  ndisk=1 for data read from a file: only dub2scan
!  is told (the test of ndiskdat below has never been given a value, so
!  its time limits apply to files too; left as it was).

  use timer_module, only: timer
  use qmap_decode_ipc, only: ndecodes, ncand2, max_decode_rows
  use qmap_candidates_mod, only: candidate, getcand2
  use qmap_dub_candidates_mod, only: dub_getcand
  use qmap_params, only: nrate_active, nfft_active, nsmax_active
  use dub2, only: dub_is_v2

  type good_decode
     real :: f            !Freq of sync tone, 0 to sample rate (kHz span)
     integer :: ntrperiod !60 for Q65-60x, 30 for Q65-30x
     integer :: iseq      !0 for first half-minute, 1 for second half
     logical :: ldub      !DUB, not Q65
  end type good_decode

  parameter (MAX_CANDIDATES=50)
  parameter (MAXMSG=1000)            !Size of decoded message list
  real dd(2,*)                       !I/Q data from Linrad, nsmax_active samples
  real ss(400,*)                     !Symbol spectra, nfft_active bins
  real savg(*)                       !Average spectrum
  real*8 fcenter                     !Center RF frequency, MHz
  logical*1 bAlso30,bClickDecode
  logical ldub,ldub2,ldub2s
  character mycall*12,hiscall*12,hisgrid*6
  type(candidate) :: cand(MAX_CANDIDATES)
  type(good_decode) found(max_decode_rows) !Indexed by ndecodes
  character*20 datetime
  save

  tsec0=sec_midn()
  if(nagain.ge.1) ndepth=3            !Use full depth for click-to-decode
  nkhz_center=nint(1000.0*(fcenter-int(fcenter)))
  nhalf=nrate_active/2000            !Half the sampled bandwidth (kHz): 48 at 96 kHz
  mfa=nfa-nkhz_center+nhalf
  mfb=nfb-nkhz_center+nhalf
  f0_selected=fselected - nkhz_center + real(nhalf)
! The 1024-tone DUB2 frames (60A-C; the 30 s companion has the same tone
! spacing, so the same frame) have no candidates: dub2scan finds them.
  ldub2=dub_is_v2(60,2**(nDubSubmode-1))
! ... or only the 30 s companion is such a frame (60C with 30B): then both searches run
  ldub2s=ldub2 .or. dub_is_v2(30,2**max(0,nDubSubmode-2))

  nwrite_q65=0
  df=real(nrate_active)/real(nfft_active)   !2.930 Hz at 96 kHz
  ftol=0.010                          !Frequency tolerance (kHz)
  foffset=0.001*(1270 + nfcal)        !Offset from sync tone, plus CAL
  fqso=mousefqso + foffset - 0.5*(nfa+nfb) + nfshift !fqso at baseband (khz)
  nqd=0
  bClickDecode=(nagain.ge.1)

  call timer('fftbig  ',0)
  call fftbig(dd,nsmax_active) !Do the full-length FFT
  call timer('fftbig  ',1)

  ncand2=0
  idec=-1
  do ipass=1,2                             !1: Q65, 2: DUB1
  ldub=(ipass.eq.2)
  if(ldub) then
     if(ndub.eq.0 .or. ldub2 .or. nagain.ge.2) cycle
     mode_q65=nDubSubmode
  else
     if(ndub.eq.1 .and. nagain.le.1) cycle !wav-file export (nagain>=2) stays in q65b
     mode_q65=nBaseSubmode
  endif
  nts_q65=2**(mode_q65-1)                  !Tone separation factor

  if(nagain.le.1) then
     call timer('get_cand',0)
     ! Get a list of decoding candidates
     if(ldub) then
        call dub_getcand(ss,savg,nts_q65,nagain,nhsym,ntx30a,ntx30b,ntol, &
             f0_selected,bAlso30,cand,ncand)
     else
        call getcand2(ss,savg,nts_q65,nagain,nhsym,ntx30a,ntx30b,ntol,  &
             f0_selected,bAlso30,cand,ncand)
     endif
     call timer('get_cand',1)
  else
     ncand=1
     fqso=fselected
  endif
  ncand2=ncand2+ncand

  do icand=1,ncand                         !Attempt to decode each candidate
     tsec=sec_midn() - tsec0
     if(ndiskdat.eq.0) then
        ! No more realtime decode attempts if it's nearly too late, already
        if(nhsym.eq.130 .and. tsec.gt.6.0) exit
        if(nhsym.eq.200 .and. tsec.gt.10.0) exit
        if(nhsym.eq.330 .and. tsec.gt.6.0) exit
        if(nhsym.eq.390 .and. tsec.gt.16.0) exit
     endif
     f0=cand(icand)%f
     ntrperiod=cand(icand)%ntrperiod
     iseq=cand(icand)%iseq

     if(nagain.eq.0) then
        ! Skip this candidate if we already decoded it.
        do j=1,ndecodes
           if(abs(f0-found(j)%f).lt.0.005 .and.                             &
           ntrperiod.eq.found(j)%ntrperiod .and.                            &
           iseq.eq.found(j)%iseq .and. (ldub.eqv.found(j)%ldub)) go to 10
        enddo
     endif

     mode_q65_tmp=mode_q65
     if(ntrperiod.eq.30) mode_q65_tmp=max(1,mode_q65-1)
     freq=f0+nkhz_center-real(nhalf)-1.27046
     ikhz=nint(freq)
     idec=-1
     call timer('q65b    ',0)
     if(ldub) then
        call dubb(nutc,nqd,nfcal,ntol,ntrperiod,iseq,mycall,hiscall,        &
             hisgrid,mode_q65_tmp,f0,nkhz_center,newdat,nagain,             &
             bClickDecode,max_drift,offset,ndepth,datetime,ndop00,nhsym,    &
             idec)
     else
        call q65b(nutc,nqd,fcenter,nfcal,nfsample,ikhz,mousedf,ntol,        &
             ntrperiod,iseq,mycall,hiscall,hisgrid,mode_q65_tmp,f0,fqso,    &
             nkhz_center,newdat,nagain,bClickDecode,max_drift,offset,       &
             ndepth,datetime,ndub,ndop00,nhsym,idec)
     endif
     call timer('q65b    ',1)
     if(bClickDecode .and. idec.ge.0) exit
     if(idec.ge.0) then
        ! Save some details on good decodes, to avoid duplicated effort
        found(ndecodes)%f=f0
        found(ndecodes)%ntrperiod=ntrperiod
        found(ndecodes)%iseq=iseq
        found(ndecodes)%ldub=ldub
     end if
10   continue
  enddo  ! icand
  enddo  ! ipass

! (A click that has just decoded as Q65 needs no DUB search.)
  if(ndub.ge.1 .and. ldub2s .and. nagain.le.1 .and.                         &
       .not.(bClickDecode .and. idec.ge.0)) then
     fa=max(mfa,0)                         !The decode limits; a click: +/- ntol
     fb=min(mfb,2*nhalf)
     if(nagain.eq.1) then
        fa=f0_selected - 0.001*ntol
        fb=f0_selected + 0.001*ntol
     endif
     n0=ndecodes
     call timer('dub2scan',0)
     call dub2scan(dd,savg,nutc,nfcal,nDubSubmode,fa,fb,nkhz_center,newdat, &
          max_drift,offset,ndepth,mycall,datetime,ndop00,nhsym,ntx30a,      &
          ntx30b,bAlso30,ndisk,tsec0)
     call timer('dub2scan',1)
     found(n0+1:ndecodes)%f=-99.0          !No candidate to skip for these
  endif

  return
end subroutine qmapa
