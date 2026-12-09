subroutine echo_meas(sb,s1,nav,fspread,lreset)

! What the averaged echo spectrum really says (DUBX): is there an echo, how strong, how sure.
!
!   sb       sum of the spectra of nav echo cycles, tone and Doppler removed: bin 2048 is where
!            the echo is expected, bins are 12000/32768 Hz
!   s1       the spectrum of the last cycle alone
!   fspread  expected width of the echo (libration), Hz
!   lreset   the average was started afresh with this cycle
!
! The noise level is the mean of the 1500 bins from 15 to 300 Hz either side of the echo, with
! carriers clipped: known to about 1 %, where the two side windows of echo_snr hold some 60 bins.
! A bin of the sum of nav spectra scatters by 1/sqrt(nav) of its mean, and the 24576 samples
! of a cycle in an FFT of 32768 leave 0.75 independent values per bin.  So the sum S of m bins
! has for noise alone the mean m*mu and the deviation mu*sqrt(m/(0.75*nav)), and
!   z = (S - m*mu) / (mu*sqrt(m/(0.75*nav)))
! is how many deviations the power in a band as wide as the echo stands over the noise.  The band
! is tried within 10 Hz of the expected frequency; with few values in it (a narrow echo, the
! first cycles) the sum is far from Gaussian, and the threshold zthr for "detected" is higher.
! The echo power is S - m*mu of a band twice as wide and 1 Hz more either side (the skirts of
! the echo), and its error the deviation of that band, the scatter of the fading echo included: SNR in 2500 Hz with honest limits - or, with less than two deviations of power, the
! upper limit only.  Results in common/echocom3/ for the Echo Graph window.

  parameter (NZ=4096,NH=600,IC=2048)
  real sb(NZ),s1(NZ)
  logical lreset
  real(8) cs(0:NZ)
  common/echocom3/nmeas,nhist,ndet,zdet,zthr,snr,snrlo,snrhi,dfm,dferr,wmeas,wpred,   &
       r1,z1,hr(NH),hsnr(NH),hlo(NH),hhi(NH),hz(NH)
  real, parameter :: CEFF=0.75

  df=12000.0/32768.0
  if(lreset) nhist=0
  wpred=fspread
  mh=max(1,nint(0.5*max(fspread,0.6)/df))          !Half-width of the echo band, bins
  m=2*mh+1
  nsr=nint(10.0/df)                                !Search range
  ig1=nsr+mh+nint(5.0/df)                          !Noise: from here ...
  ig2=nint(300.0/df)                               !... to here, either side
  call echo_base(sb,nav,ig1,ig2,amu)
  call echo_base(s1,1,ig1,ig2,amu1)
  ndet=0
  zdet=0.
  snr=-99.
  snrlo=-99.
  snrhi=-99.
  dfm=0.
  dferr=0.
  wmeas=-1.
  r1=0.
  z1=0.
  if(nav.lt.1 .or. amu.le.0.0 .or. amu1.le.0.0) return

  cs(0)=0.d0
  do i=1,NZ
     cs(i)=cs(i-1)+sb(i)
  enddo
  sig=amu*sqrt(m/(CEFF*nav))
  ipk=IC
  do i=IC-nsr,IC+nsr
     z=real(cs(i+mh)-cs(i-mh-1) - m*dble(amu))/sig
     if(z.gt.zdet .or. i.eq.IC-nsr) then
        zdet=z
        ipk=i
     endif
  enddo
  zthr=4.0 + 6.0/sqrt(CEFF*m*nav)
  if(zdet.ge.0.75*zthr) ndet=1                     !Probable
  if(zdet.ge.zthr) ndet=2                          !Detected
  if(ndet.eq.0) ipk=IC                             !Nothing found: measure where it should be

  mh2=2*mh+nint(1.0/df)
  m2=2*mh2+1
  p=real(cs(ipk+mh2)-cs(ipk-mh2-1) - m2*dble(amu))
  sp0=amu*sqrt(m2/(CEFF*nav))                      !Noise alone
  sp=sqrt(sum(sb(ipk-mh2:ipk+mh2)**2)/(CEFF*nav))  !(the echo fades too: its own scatter counts)
  sp=max(sp,sp0)
  pn=amu*2500.0/df                                 !Noise power in 2500 Hz
  if(p.ge.2.0*sp0) then                            !Power is there: the limits are a factor
     snr=db(p/pn)
     snrlo=snr-db(1.0+sp/p)
     snrhi=snr+db(1.0+sp/p)
  else
     snrhi=db((max(p,0.0)+2.0*sp0)/pn)             !Upper limit (two deviations)
  endif
  if(ndet.ge.1) then
     sw=0.                                         !Centre of the power over the noise
     sx=0.
     do i=ipk-mh2,ipk+mh2
        w=max(0.0,sb(i)-amu)
        sw=sw+w
        sx=sx+w*(i-IC)
     enddo
     dfm=(ipk-IC)*df
     if(sw.gt.0.0) dfm=df*sx/sw
     dferr=max(0.5*df,m*df/max(zdet,1.0))
  endif
  if(zdet.ge.2.0*zthr) then                        !Width at half of the peak (three-bin means)
     pk=0.
     do i=ipk-mh2,ipk+mh2
        pk=max(pk,real(cs(i+1)-cs(i-2))/3.0-amu)
     enddo
     n=0
     do i=ipk-mh2-nint(2.0/df),ipk+mh2+nint(2.0/df)
        if(real(cs(i+1)-cs(i-2))/3.0-amu.ge.0.5*pk) n=n+1
     enddo
     wmeas=n*df
  endif

! The last cycle alone, at the expected frequency: scatter around the mean shows the fading
  p1=sum(s1(IC-mh2:IC+mh2)) - m2*amu1
  r1=p1/(amu1*2500.0/df)
  z1=p1/(amu1*sqrt(m2/CEFF))
  nmeas=nmeas+1
  if(nhist.ge.NH) then
     hr(1:NH-1)=hr(2:NH)
     hsnr(1:NH-1)=hsnr(2:NH)
     hlo(1:NH-1)=hlo(2:NH)
     hhi(1:NH-1)=hhi(2:NH)
     hz(1:NH-1)=hz(2:NH)
     nhist=NH-1
  endif
  nhist=nhist+1
  hr(nhist)=r1
  hsnr(nhist)=snr
  hlo(nhist)=snrlo
  hhi(nhist)=snrhi
  hz(nhist)=zdet

  return
end subroutine echo_meas

subroutine echo_base(s,nav,ig1,ig2,amu)

! Noise level: mean of the bins ig1..ig2 from the centre, either side, without those that
! stand out (carriers); three rounds.
  parameter (NZ=4096,IC=2048)
  real s(NZ)
  amu=0.
  clip=huge(clip)
  do iter=1,3
     sum1=0.
     n=0
     do i=IC-ig2,IC+ig2
        if(abs(i-IC).lt.ig1) cycle
        if(s(i).gt.clip) cycle
        sum1=sum1+s(i)
        n=n+1
     enddo
     if(n.lt.10) return
     amu=sum1/n
     clip=amu*(1.0+7.0/sqrt(real(max(nav,1))))
  enddo
  return
end subroutine echo_base
