subroutine dub_cancel_carriers(x,n,ntrperiod,ncar)
! Carriers (birdies, unmodulated carriers, drifting oscillators) are taken out of the audio before
! the receivers see it (dub28).  The spectra of DUB are taken with a rectangular window, the
! matched filter of an FSK tone, whose sidelobes fall by only 6 dB an octave: a carrier 10 dB
! above the noise in 2500 Hz lies 43 dB above it in one bin and its skirt covers the whole of an
! 80 Hz DUB-30A frame - 0 of 4 decoded at -22 dB, with or without the blanking of strong cells.
!
! 1. Spectra of 4096 samples (Hann, 2.9 Hz bins, hop 2048); every bin divided by the noise
!    around it (the mean over +-64 bins, the bins well above it left out).
! 2. A carrier is a line, steady or drifting linearly by up to +-400 Hz over the period, along
!    which the cells stand 6 dB or more above the noise in at least 80% of the spectra.  A tone of
!    DUB lasts one symbol, so a DUB station - however strong - fills a bin a few % of the time.
! 3. Its frequency is followed spectrum by spectrum (peak +-2 bins, interpolated), its phase from
!    the audio mixed down by that frequency (0.1 s blocks, unwrapped, smoothed over 1 s); the
!    complex envelope, averaged over 1 s, is subtracted.  Up to 8 carriers, strongest first.
! DUB_NOCANCEL in the environment switches it off; ncar returns the number taken out.
  use, intrinsic :: iso_c_binding, only: c_int16_t
  implicit none
  integer, intent(in) :: n,ntrperiod
  integer(c_int16_t), intent(inout) :: x(n)
  integer, intent(out) :: ncar
  integer, parameter :: L=4096, HOP=2048, NBLK=1200, MAXCAR=8
  real, parameter :: TWOPI=6.2831853, DF=12000.0/L
  real, parameter :: FRAC=0.8, QON=4.0          !Share of spectra and level (x noise) of a carrier
  real, parameter :: SMOOTH=0.5                  !Largest rms deviation of its track from a quadratic, Hz
  complex, allocatable, save :: cbuf(:)
  real, allocatable :: p(:,:),q(:,:),base(:),nz(:),fb(:),fs(:),ph(:),th(:),thu(:)
  complex, allocatable :: z(:),zb(:),cs(:)
  logical, allocatable :: used(:,:)
  real, allocatable :: abest(:)
  integer, allocatable :: kb(:)
  real w(L),a,frq,y1,y2,y3,d,tsum,acc
  integer jstep,nfr,nb,ib0,ib1,i,j,k,kk,ks,ic,icar,ibest,kbest,i1,i2,nn,ii,m,j0,j1,nbk,ia,km
  character(len=8) envd

  ncar=0
  call get_environment_variable('DUB_NOCANCEL',envd,status=i)
  if(i.eq.0) return
  nfr=(n-L)/HOP+1
  if(nfr.lt.8) return
  ib0=nint(100.0/DF)                             !100 Hz ...
  ib1=nint(4000.0/DF)                            !... to 4 kHz
  nb=ib1-ib0+1
  ks=nint(400.0/DF)                              !Drift searched: +-400 Hz over the period
  jstep=max(1,nfr/64)                            !The line is looked for in about 64 of the spectra
  if(.not.allocated(cbuf)) allocate(cbuf(L))
  do i=1,L
     w(i)=0.5-0.5*cos(TWOPI*(i-1)/L)
  enddo
  allocate(p(0:nb-1,nfr),q(0:nb-1,nfr),base(0:nb-1),nz(0:nb-1),used(0:nb-1,nfr))
  do j=1,nfr
     cbuf=cmplx(w*real(x((j-1)*HOP+1:(j-1)*HOP+L)),0.0)
     call four2a(cbuf,L,1,-1,1)
     do i=0,nb-1
        p(i,j)=real(cbuf(ib0+i+1))**2 + aimag(cbuf(ib0+i+1))**2
     enddo
  enddo
! Noise per bin: the lower quartile over time (a carrier there all the time lifts it, a hopping
! tone does not), then around each bin the mean of the bins not well above that mean.
  do i=0,nb-1
     base(i)=quartile(p(i,:),nfr)/0.2877
  enddo
  do i=0,nb-1
     i1=max(0,i-64)
     i2=min(nb-1,i+64)
     a=sum(base(i1:i2))/(i2-i1+1)
     do k=1,4
        nn=count(base(i1:i2).lt.1.5*a)
        if(nn.gt.0) a=sum(base(i1:i2),mask=base(i1:i2).lt.1.5*a)/nn
     enddo
     nz(i)=max(a,1.e-6)
  enddo
  do j=1,nfr
     q(:,j)=p(:,j)/nz
  enddo
  used=.false.
  allocate(fb(nfr),fs(nfr),abest(0:nb-1),kb(0:nb-1))

  do icar=1,MAXCAR
! The line with most spectra above QON: start bin i, drift k bins over the period.
!$omp parallel do private(i,k,j,ii,a)
     do i=0,nb-1
        abest(i)=0.
        kb(i)=0
        do k=-ks,ks
           a=0.
           do j=1,nfr,jstep
              ii=i+nint(real(k)*(j-1)/(nfr-1))
              if(ii.lt.0 .or. ii.gt.nb-1) cycle
              if(used(ii,j)) cycle
              if(q(ii,j).ge.QON) a=a+1.
           enddo
           if(a.gt.abest(i)) then
              abest(i)=a
              kb(i)=k
           endif
        enddo
     enddo
     ibest=maxloc(abest,1)-1
     kbest=kb(ibest)
     if(abest(ibest)/((nfr-1)/jstep+1).lt.FRAC) exit
! Follow it: the strongest cell within +-2 bins of the line, interpolated on the log of power.
     do j=1,nfr
        ii=ibest+nint(real(kbest)*(j-1)/(nfr-1))
        ii=max(1,min(nb-2,ii))                   !(the line may leave the band at its ends)
        km=ii
        do kk=max(1,ii-2),min(nb-2,ii+2)
           if(p(kk,j).gt.p(km,j)) km=kk
        enddo
        km=max(1,min(nb-2,km))
        y1=log(p(km-1,j)+1.e-12)
        y2=log(p(km,j)+1.e-12)
        y3=log(p(km+1,j)+1.e-12)
        d=y1-2.0*y2+y3
        frq=real(km)
        if(d.lt.0.0) frq=frq+0.5*(y1-y3)/d
        fb(j)=(ib0+frq)*DF
        used(max(0,km-3):min(nb-1,km+3),j)=.true.
     enddo
     do j=1,nfr                                  !Median of five against stray peaks
        j0=max(1,j-2)
        j1=min(nfr,j+2)
        fs(j)=median_of(fb(j0:j1),j1-j0+1)
     enddo
! A carrier is one tone: its track is smooth (a quadratic in time fits it to a fraction of a Hz).
! A narrow, strong FSK signal - DUB-300A is 7 Hz wide, a strong FT8 or DUB-HF station lights up a
! line through its skirts - passes the test of presence but hops between its tones from symbol to
! symbol; it must not be taken out (the dub28 audit measured DUB-300A at -10 dB wiped out).
     if(rms_from_quadratic(fs,nfr).gt.SMOOTH) cycle
     call take_out(fs)
     ncar=ncar+1
  enddo

contains

  subroutine take_out(fs)
! Mix down along the track, follow the phase, subtract the 1 s envelope.
    real, intent(in) :: fs(nfr)
    real t,f
    integer jj
    allocate(ph(n),z(n),cs(0:n))
    acc=0.
    do i=1,n
       t=real(i-1)/HOP - real(L)/(2*HOP)          !In units of the hop, frame centres at 0,1,...
       jj=max(1,min(nfr-1,int(t)+1))
       a=min(1.0,max(0.0,t-(jj-1)))
       f=fs(jj)+a*(fs(jj+1)-fs(jj))
       if(t.lt.0.0) f=fs(1)
       if(t.gt.nfr-1) f=fs(nfr)
       acc=acc+TWOPI*f/12000.0
       acc=modulo(acc,TWOPI)
       ph(i)=acc
       z(i)=real(x(i))*cmplx(cos(acc),-sin(acc))
    enddo
! Residual phase from 0.1 s blocks, unwrapped and smoothed over ten blocks.
    nbk=n/NBLK
    allocate(zb(nbk),th(nbk),thu(nbk))
    do m=1,nbk
       zb(m)=sum(z((m-1)*NBLK+1:m*NBLK))
       th(m)=atan2(aimag(zb(m)),real(zb(m)))
    enddo
    thu(1)=th(1)
    do m=2,nbk
       d=th(m)-th(m-1)
       d=d-TWOPI*nint(d/TWOPI)
       thu(m)=thu(m-1)+d
    enddo
    do m=1,nbk
       i1=max(1,m-5)
       i2=min(nbk,m+5)
       th(m)=sum(thu(i1:i2))/(i2-i1+1)
    enddo
    do i=1,n                                    !Remove the residual phase
       t=(real(i)-0.5*NBLK)/NBLK + 1.0
       m=max(1,min(nbk-1,int(t)))
       a=min(1.0,max(0.0,t-m))
       ph(i)=ph(i)+th(m)+a*(th(m+1)-th(m))
       z(i)=real(x(i))*cmplx(cos(ph(i)),-sin(ph(i)))
    enddo
    cs(0)=0.
    do i=1,n
       cs(i)=cs(i-1)+z(i)
    enddo
    ia=6000                                     !Envelope: mean over 1 s (+-0.5 s)
    do i=1,n
       i1=max(0,i-ia)
       i2=min(n,i+ia)
       tsum=real(x(i)) - 2.0*real((cs(i2)-cs(i1))/(i2-i1)*cmplx(cos(ph(i)),sin(ph(i))))
       x(i)=int(max(-32767.0,min(32767.0,anint(tsum))),c_int16_t)
    enddo
    deallocate(ph,z,cs,zb,th,thu)
  end subroutine take_out

  real function rms_from_quadratic(f,nf)
! Rms deviation of f(1:nf) from its least-squares quadratic in the index.
    integer, intent(in) :: nf
    real, intent(in) :: f(nf)
    real(8) :: s(0:4),r(0:2),a(3,3),b(3),x,det,c0,c1,c2,e
    integer jj,k1
    s=0.d0
    r=0.d0
    do jj=1,nf
       x=(jj-0.5d0*(nf+1))/nf
       do k1=0,4
          s(k1)=s(k1)+x**k1
       enddo
       do k1=0,2
          r(k1)=r(k1)+f(jj)*x**k1
       enddo
    enddo
    a=reshape([s(0),s(1),s(2),s(1),s(2),s(3),s(2),s(3),s(4)],[3,3])
    b=r
    det=a(1,1)*(a(2,2)*a(3,3)-a(2,3)*a(3,2))-a(1,2)*(a(2,1)*a(3,3)-a(2,3)*a(3,1))+a(1,3)*(a(2,1)*a(3,2)-a(2,2)*a(3,1))
    if(abs(det).lt.1.d-30) then
       rms_from_quadratic=0.
       return
    endif
    c0=(b(1)*(a(2,2)*a(3,3)-a(2,3)*a(3,2))-a(1,2)*(b(2)*a(3,3)-a(2,3)*b(3))+a(1,3)*(b(2)*a(3,2)-a(2,2)*b(3)))/det
    c1=(a(1,1)*(b(2)*a(3,3)-a(2,3)*b(3))-b(1)*(a(2,1)*a(3,3)-a(2,3)*a(3,1))+a(1,3)*(a(2,1)*b(3)-b(2)*a(3,1)))/det
    c2=(a(1,1)*(a(2,2)*b(3)-b(2)*a(3,2))-a(1,2)*(a(2,1)*b(3)-b(2)*a(3,1))+b(1)*(a(2,1)*a(3,2)-a(2,2)*a(3,1)))/det
    e=0.d0
    do jj=1,nf
       x=(jj-0.5d0*(nf+1))/nf
       e=e+(f(jj)-(c0+c1*x+c2*x*x))**2
    enddo
    rms_from_quadratic=real(sqrt(e/nf))
  end function rms_from_quadratic

  real function quartile(v,nv)
    integer, intent(in) :: nv
    real, intent(in) :: v(nv)
    real lo,hi,mid
    integer it
    lo=minval(v)
    hi=maxval(v)
    do it=1,30
       mid=0.5*(lo+hi)
       if(4*count(v.le.mid).lt.nv) then
          lo=mid
       else
          hi=mid
       endif
    enddo
    quartile=hi
  end function quartile

  real function median_of(v,nv)
    integer, intent(in) :: nv
    real, intent(in) :: v(nv)
    real s(5),tt
    integer a1,b1
    s(1:nv)=v
    do a1=2,nv
       tt=s(a1)
       b1=a1-1
       do while(b1.ge.1)
          if(s(b1).le.tt) exit
          s(b1+1)=s(b1)
          b1=b1-1
       enddo
       s(b1+1)=tt
    enddo
    median_of=s((nv+1)/2)
  end function median_of

end subroutine dub_cancel_carriers
