module qmap_dub_candidates_mod

! DUB twins of getcand2() and q65_sync().
!
! Q65 puts 22 of its 85 symbols on one sync tone, so getcand2 can look for
! peaks in the average spectrum and then test them.  DUB has no such tone:
! its 8 pilots hop over 8 different tones, and no bin of the average
! spectrum stands out.  So the pilot correlation is run at every bin
! instead, and the candidates are its peaks.  Each bin is first scaled to
! unit mean power, which makes the noise statistics of the correlation
! known and keeps steady carriers and Q65 sync tones from looking like pilots.

  implicit none

! Sync thresholds, as Gaussian deviates of the pilot correlation on noise.
! The wideband search makes about a million trials per pass, so its
! threshold is the one that leaves only a few false candidates per pass
! (each costs a failed decode attempt, about 0.2 s).  A click-to-decode
! searches only +/- ntol and can afford to go lower.
! Calibration knobs: set from synthetic Gaussian noise, not on-air data.
  real, parameter :: DUB_SYNC_MIN=5.0, DUB_SYNC_MIN_CLICK=4.0

contains

real function dub_spacing_hz(nts,ntrperiod)

! Tone spacing (Hz).  nts is 2**(base submode - 1) for the 60 s submode; as
! for Q65, the 30 s companion is one submode down (60B goes with 30A, ...),
! except that 60A goes with 30A.

  use dub_frame, only: dub_nsps
  integer, intent(in) :: nts,ntrperiod

  if(ntrperiod.eq.30) then
     dub_spacing_hz=max(1,nts/2)*12000.0/dub_nsps(30)
  else
     dub_spacing_hz=nts*12000.0/dub_nsps(60)
  endif

end function dub_spacing_hz

subroutine dub_sync(ss,w,i0,nts,ntrperiod,iseq,snr,xdt)

! Test for the DUB hopping pilots, with tone 0 at bin i0.  Returns snr, the
! best-lag pilot energy expressed as a Gaussian deviate (standard deviations
! above what noise alone gives), and xdt, the DT of that lag.

  use dub_frame, only: DUB_NPILOT,dub_ipilot,dub_ptone,dub_nsps
  use qmap_params, only: nrate_active, nfft_active
  integer, parameter :: LAGMAX=33
  real ss(400,*)                   !Symbol spectra, one row per 0.15 s
  real w(*)                        !1/(mean power) of each bin
  real ccf(0:LAGMAX)               !Pilot energy vs DT
  integer i0,nts,ntrperiod,iseq,ipk(1)
  integer kk,k,lag,ib,i,i1,i2,m,nrow,lagbest
  real snr,xdt,tstep,rps,df,hz,var1,cmean,shape

  tstep=0.15
  rps=dub_nsps(ntrperiod)/(12000.0*tstep)  !Rows per symbol: 4.8 (60 s), 2.4 (30 s)
! Each row is the spectrum of 0.30 s of data, and rows overlap by half, so
! a symbol holds nrow rows whose noise powers correlate by 0.25 pairwise.
  nrow=4
  var1=5.5                                 !Noise variance of nrow rows of one bin
  m=nts/2
  if(ntrperiod.eq.30) then
     nrow=2
     var1=2.5
     m=nts/4
  endif
  df=real(nrate_active)/real(nfft_active)
  hz=dub_spacing_hz(nts,ntrperiod)

  ccf=0.
  do kk=1,DUB_NPILOT
     ib=i0 + nint(dub_ptone(kk)*hz/df)
     i1=max(1,ib-m)
     i2=min(nfft_active,ib+m)
     do lag=0,LAGMAX                       !Search over range of DT
        k=nint((dub_ipilot(kk)-1)*rps) + 1 + lag + iseq*200
        if(k+nrow-1.gt.400) cycle
        do i=i1,i2
           ccf(lag)=ccf(lag) + w(i)*sum(ss(k:k+nrow-1,i))
        enddo
     enddo
  enddo
  ipk=maxloc(ccf)
  lagbest=ipk(1)-1
  xdt=lagbest*tstep - 1.0
  if(ntrperiod.eq.30) xdt=lagbest*tstep - 0.5
! On noise ccf is close to gamma-distributed, with a longer tail the fewer
! cells it sums.  The Wilson-Hilferty cube root makes it nearly Gaussian, so
! that one threshold means the same false-alarm rate in every submode.
  cmean=DUB_NPILOT*nrow*(2*m+1)            !Noise mean of ccf
  shape=cmean*cmean/(DUB_NPILOT*var1*(2*m+1))
  snr=((ccf(lagbest)/cmean)**(1.0/3.0) - (1.0 - 1.0/(9.0*shape)))*3.0*sqrt(shape)

  return
end subroutine dub_sync

subroutine dub_getcand(ss,savg0,nts,nagain,nhsym,ntx30a,ntx30b,ntol,      &
     f0_selected,bAlso30,cand,ncand2)

! Get candidates for DUB decodes.  Same arguments and outputs as getcand2;
! cand%f is the frequency of tone 0 (where Q65 has its sync tone).

  use qmap_candidates_mod, only: candidate
  use qmap_params, only: nrate_active, nfft_active
  integer, parameter :: MAX_CANDIDATES=50
  type(candidate) :: cand(MAX_CANDIDATES)
  real ss(400,*)                        !Symbol spectra, nfft_active bins
  real savg0(*)                         !Average spectrum (only tested for empty)
  real, allocatable, save :: snr(:)     !Pilot sync S/N at each bin
  real, allocatable, save :: w(:)       !1/(mean power) of each bin
  integer nts,nagain,nhsym,ntx30a,ntx30b,ntol,ncand2
  real f0_selected
  logical*1 bAlso30
  integer ipk(1),ipass,ntrperiod,iseq,nbw,nguard,i,i0,i1,i2,j,k1,k2
  real df,xdt,s,smin

  ncand2=0
  if(savg0(nfft_active).eq.0) return    !Avoid a program crash when spectrum is empty

  if(allocated(snr)) then
     if(size(snr).ne.nfft_active) deallocate(snr,w)
  endif
  if(.not.allocated(snr)) allocate(snr(nfft_active),w(nfft_active))

  df=real(nrate_active)/real(nfft_active)
  nguard=5                              !Guard range in bins
  smin=DUB_SYNC_MIN
  if(nagain.ge.1) smin=DUB_SYNC_MIN_CLICK
  j=0
  do ipass=1,3                          !60 s, 30 s first half, 30 s second half
     ntrperiod=60
     iseq=0
     if(ipass.ge.2) ntrperiod=30
     if(ipass.eq.3) iseq=1
     if(ipass.eq.1 .and. nhsym.lt.200) cycle
     if(ipass.ge.2 .and. .not.bAlso30) cycle
     if(ipass.eq.2 .and. (nhsym.gt.200 .or. ntx30a.gt.5)) cycle
     if(ipass.eq.3 .and. (nhsym.lt.330 .or. ntx30b.gt.5)) cycle

     nbw=65*dub_spacing_hz(nts,ntrperiod)/df + 1   !Bandwidth in bins
     i1=1
     i2=nfft_active-nbw-nguard
     if(nagain.ge.1) then
        i1=max(i1,nint((1000.0*f0_selected-ntol)/df))
        i2=min(i2,nint((1000.0*f0_selected+ntol)/df))
     endif
     if(i2.lt.i1) cycle

     k1=1 + 200*iseq                    !Rows this pass can use
     k2=min(nhsym,400)
     if(ipass.eq.2) k2=min(nhsym,200)
     do i=1,nfft_active
        s=sum(ss(k1:k2,i))
        w(i)=0.
        if(s.gt.0.0) w(i)=(k2-k1+1)/s
     enddo

     snr=0.
! ponytail: every bin is tested (about 1e9 adds per pass in submode E).
! Step by a few bins and refine around the peaks if this ever shows up
! in the 'get_cand' timer.
     do i=i1,i2
        call dub_sync(ss,w,i,nts,ntrperiod,iseq,snr(i),xdt)
     enddo

     do                                 !Strongest first
        ipk=maxloc(snr(i1:i2))
        i0=ipk(1) + i1 - 1
        if(snr(i0).lt.smin) exit
        j=j+1
        cand(j)%f=0.001*i0*df           !Frequency of tone 0 (kHz)
        cand(j)%snr=snr(i0)
        call dub_sync(ss,w,i0,nts,ntrperiod,iseq,snr(i0),xdt)
        cand(j)%xdt=xdt
        cand(j)%ntrperiod=ntrperiod
        cand(j)%iseq=iseq
! A strong signal also correlates, a pilot or two at a time, at offsets
! up to a full bandwidth either side: blank all of that.
        snr(max(1,i0-nbw-nguard):min(nfft_active,i0+nbw+nguard))=0.
        if(j.ge.MAX_CANDIDATES) exit
     enddo
     if(j.ge.MAX_CANDIDATES) exit
  enddo
  ncand2=j                              !Total number of candidates found

  return
end subroutine dub_getcand

end module qmap_dub_candidates_mod
