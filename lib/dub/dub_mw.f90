module dub_mw
! Receiver for the 64-tone DUB frame on a channel whose Doppler spread is large
! compared with the tone spacing: EME on 10, 24, 47, 76 GHz.
!
! There a tone arrives smeared over the whole spread W (tens of Hz to a couple of
! kHz) and a symbol is hundreds of independent fading cells, each far below the
! noise.  The best a receiver can do is add the energy under the expected spectrum
! of every tone (weights snr/(1+snr) per cell) and hand the 64 sums of every data
! symbol to the soft decoder.  The inherited Q65 code path does this from tables
! that end near 200 Hz; here the spectrum is built for any W.
!
!   spectra    one FFT per quarter symbol, bin = 1/symbol; every bin divided by its
!              median over the period (so a steady carrier becomes "noise")
!   templates  trial spreads W = tone spacing * 2**n; truncated Lorentzian, the
!              shape the simulators use for libration fading
!   sync       the eight pilots, summed under the template, over time and frequency
!   decode     QRA(15,65) belief propagation on the tone likelihoods (blind and
!              with a-priori bits); every expected message as a whole frame at
!              every time and frequency (list decoding)
!   deep accumulation   the normalised spectra of the last NDEEP periods of a T/R
!              sequence are kept; when one period does not decode, the mean of the
!              last 2, 4, 8 is tried.  With spreads this large no frequency
!              alignment between periods is needed.
!   several stations   the widest letters fill the passband, so every station of a pile-up
!              is on the same frequency.  After a decode the frame's energy is taken out of
!              the spectra (in power: with hundreds of fading cells per tone the powers of
!              two stations simply add) and the search is repeated, up to NRW times.

  use dub_frame, only: DUB_NSYM,DUB_NPILOT,dub_ipilot,dub_ptone,dub_nsps,dub_is_pilot
  use dub2_nnw, only: dub2_nnw_ll
  implicit none
  private
  public :: dubw_rx,dubw_clear

  integer, parameter :: NSS=4              !Time steps per symbol
  integer, parameter :: NDEEP=8            !Periods kept per T/R sequence
  integer, parameter :: NWMAX=9            !Trial spreads
  integer, parameter :: NTAP=24            !Template taps across the spread (about)
  integer, parameter :: NPK=4              !Sync peaks kept per trial spread
  integer, parameter :: NTOP=10            !Sync peaks handed to the decoder per accumulation depth
  real, save :: GMIN=5.0, CG=1.6           !Assumed Es/N0 at threshold: max(GMIN, CG*sqrt(cells per tone))
  real, parameter :: TAUB=60.0             !Blind decode accepted above this information density, bits
  real, parameter :: TAUL=13.0             !List decode: margin over log2(messages * alignments), bits
  integer, parameter :: NRW=8              !Search rounds: stations decoded one after another per period

  type deep_store
     integer :: n=0                        !Periods stored; slot 1 is the newest
     integer :: key(5)=-1
     real, allocatable :: a(:,:,:)         !(stored bin, time step, slot)
  end type deep_store
  type(deep_store), save :: deep(0:1)
  complex, allocatable, save :: cfft(:)    !four2a keys its plans on the array address
  logical, save :: ldebug=.false., first=.true.
  logical, save :: lnn=.true.              !The frame network is tried after the template (DUBW_NN=0: not)

contains

  subroutine dubw_clear(iseq)
! Forget the stored periods of T/R sequence iseq (negative: of both).
    integer, intent(in) :: iseq
    if(iseq.lt.0) then
       deep(0)%n=0
       deep(1)%n=0
    else
       deep(iand(iseq,1))%n=0
    endif
  end subroutine dubw_clear

  subroutine dubw_rx(iwave,ntrperiod,mult,nfqso,ntol,nflo,nfhi,maxiters,codewords,ncw,nap,apmask,apsym,  &
       iseq,lavg,lnew,nknown,known,maxdec,ndec,dat4s,idecs,nuseds,xdts,f0s,snrs,widths)
! iwave            audio of one period, 12000 samples/s
! mult             tone spacing in units of 1/symbol
! nfqso,ntol       QSO frequency and tolerance; nflo..nfhi (Hz) is searched for the lowest tone
!                  of a frame, and nfqso +/- ntol in any case
! codewords(63,ncw) expected messages (list decoding, idec=3)
! apmask,apsym(13,nap)  a-priori bit masks and values tried when a blind decode fails (idec=4+index)
! iseq,lavg,lnew   T/R sequence, "accumulate periods" switch, false when this audio was seen before
! known(13,nknown) messages the caller has already decoded here: their frames are removed first
! ndec             decodes found, at most maxdec; for each:
! dat4s,idecs      message symbols; 0 blind, 3 list, 3+i with a-priori set i;  nuseds = periods used
! xdts,f0s,snrs,widths  time offset (s), frequency of tone 0 (Hz), SNR in 2500 Hz (dB), spread used (Hz)
    use dub_codec, only: dub_enc,dub_dec,dub_intrinsics_ff,dub_cw_msg,dub_enc_last,try_old,last_old
    use dub_time, only: dub_left
    integer(2), intent(in) :: iwave(*)
    integer, intent(in) :: ntrperiod,mult,nfqso,ntol,nflo,nfhi,maxiters,ncw,nap,iseq,nknown,maxdec
    real flo,fhi
    integer, intent(in) :: codewords(63,*),apmask(13,*),apsym(13,*),known(13,*)
    logical, intent(in) :: lavg,lnew
    integer, intent(out) :: ndec,dat4s(13,maxdec),idecs(maxdec),nuseds(maxdec)
    real, intent(out) :: xdts(maxdec),f0s(maxdec),snrs(maxdec),widths(maxdec)
    integer :: dat4(13),idec,nused,iround,kleft,nlc
    logical :: lold                         !The decode is a frame of dub25 or older (QRA code)
    integer, allocatable :: lcw(:,:),kidx(:)
    logical, allocatable :: kdone(:)
    real :: xdt,f0,snr,width

    real, allocatable :: p(:,:),a(:,:),ab(:,:),b(:,:),z(:,:,:),smap(:,:),row(:),en0(:),en0s(:)
    real :: wl(NWMAX),zs(NWMAX),g(-NTAP:NTAP),wt(-NTAP:NTAP),prob(64,63),s3d(192*63),probd(64,63)
    real :: cz(NPK*NWMAX),lz,sc,pil,best3,dens,esnodb,baud,spacing,r0,r,tnom,fa,fb,w,x,gam,cells
    real :: gmed,s,es,sbest
    integer :: mw(NWMAX),nbw(NWMAX),kh(NWMAX),toff(0:64,NWMAX),ci(NPK*NWMAX),cj(NPK*NWMAX),cw(NPK*NWMAX)
    integer :: idata(63),jp(DUB_NPILOT),jd(63),mask0(13),sym0(13),xdec(13),y(63),ord(NPK*NWMAX)
    integer :: klist(6),nk,ik,kk,nsps,hop,npts,nt,d0,nw,ia,nb,nf,i,j,k,n,m,iw,ic,ncand,i0,j0,jlo,jhi
    integer :: ilo,ihi,istep,ib,jb,l,t,rc,is,ncells,b3i,b3j,b3w,b3c,iap,c,inn
    integer, parameter :: NDLMAX=25           !Steps per period tried either side, stored bins
    integer :: dls(0:2*NDLMAX+4),ndl,idl
    real :: wext=0.
    integer :: iw0,di,dj
    logical, save :: lfine=.false.          !(measured: +5 decodes in 190 for three times the time)
    logical :: lprobe=.false.
    character(len=8) :: env

    ndec=0
    idec=-1
    lold=.false.
    nused=1
    dat4=0
    xdt=0.
    f0=0.
    snr=-99.
    width=0.
    if(first) then
       call get_environment_variable('DUBW_DEBUG',env,status=i)
       ldebug=i.eq.0
       call get_environment_variable('DUBW_NN',env,status=i)
       if(i.eq.0 .and. env(1:1).eq.'0') lnn=.false.
       call get_environment_variable('DUBW_FINE',env,status=i)
       if(i.eq.0) lfine=.true.
       call get_environment_variable('DUBW_CG',env,status=i)
       if(i.eq.0) read(env,*) CG
       call get_environment_variable('DUBW_GMIN',env,status=i)
       if(i.eq.0) read(env,*) GMIN
       first=.false.
    endif
    nsps=dub_nsps(ntrperiod)
    baud=12000.0/nsps
    hop=nsps/NSS
    npts=ntrperiod*12000
    nt=(npts-nsps)/hop + 1
    tnom=1.0
    if(ntrperiod.le.30) tnom=0.5
    spacing=mult*baud
    d0=max(1,mult/8)                           !Fine bins per stored bin
    r0=d0*baud
    nw=0
    do i=-1,7
       w=spacing*2.0**i
       if(w.lt.2.0*r0 .or. w.gt.2400.0 .or. nw.ge.NWMAX) cycle
       nw=nw+1
       wl(nw)=w
    enddo
    if(nw.eq.0) return
    flo=min(nfqso-ntol,nflo)
    fhi=max(nfqso+ntol,nfhi)
    fa=max(0.0,flo-0.5*wl(nw))
    fb=min(5800.0,fhi+64*spacing+0.5*wl(nw))
    ia=int(fa/baud)
    nb=int((fb-fa)/r0) + 1
    nf=nb*d0
    if(ia+nf.gt.nsps/2) return
    k=0                                        !Places of pilots and data symbols in the frame
    n=0
    do i=1,DUB_NSYM
       if(dub_is_pilot(i)) then
          n=n+1
          jp(n)=NSS*(i-1)
       else
          k=k+1
          idata(k)=i
          jd(k)=NSS*(i-1)
       endif
    enddo

! Power spectra, every fine bin normalised to its own median over the period
    if(allocated(cfft)) then
       if(size(cfft).lt.nsps) deallocate(cfft)
    endif
    if(.not.allocated(cfft)) allocate(cfft(nsps))
    allocate(p(nf,0:nt-1),row(nt),en0(nf),en0s(nf),a(0:nb-1,0:nt-1))
    do j=0,nt-1
       cfft(1:nsps)=cmplx(real(iwave(j*hop+1:j*hop+nsps)),0.0)
       call four2a(cfft,nsps,1,-1,1)
       do i=1,nf
          p(i,j)=real(cfft(ia+i))**2 + aimag(cfft(ia+i))**2
       enddo
    enddo
    do i=1,nf
       row=p(i,:)
       call pctile(row,nt,50,en0(i))
    enddo
    do i=1,nf                                  !Smooth the noise floor; a lone high bin keeps its own level
       ib=max(1,i-8)
       jb=min(nf,i+8)
       en0s(i)=max(sum(en0(ib:jb))/(jb-ib+1),en0(i)/1.5)
    enddo
    call pctile(en0s,nf,50,gmed)
    do i=1,nf
       if(en0s(i).gt.0.05*gmed) then
          p(i,:)=p(i,:)*(0.6931472/en0s(i))    !Median of an exponential variable is ln 2 times its mean
       else
          p(i,:)=1.0                           !Outside the receiver passband: no information
       endif
    enddo
    do j=0,nt-1
       do i=0,nb-1
          a(i,j)=sum(p(i*d0+1:i*d0+d0,j))/d0
       enddo
    enddo
    deallocate(p)

    is=iand(iseq,1)
    if(lavg) then
       if(any(deep(is)%key.ne.[ntrperiod,mult,ia,nb,nt])) deep(is)%n=0
       deep(is)%key=[ntrperiod,mult,ia,nb,nt]
       if(allocated(deep(is)%a)) then
          if(any(shape(deep(is)%a).ne.[nb,nt,NDEEP])) deallocate(deep(is)%a)
       endif
       if(.not.allocated(deep(is)%a)) then
          allocate(deep(is)%a(0:nb-1,0:nt-1,NDEEP))
          deep(is)%n=0
       endif
       if(lnew .or. deep(is)%n.eq.0) then
          do k=min(deep(is)%n,NDEEP-1),1,-1
             deep(is)%a(:,:,k+1)=deep(is)%a(:,:,k)
          enddo
          deep(is)%n=min(deep(is)%n+1,NDEEP)
       endif
       deep(is)%a(:,:,1)=a
    endif
    nk=1
    klist(1)=1
    if(lavg) then
       do k=1,3
          if(2**k.le.deep(is)%n) then
             nk=nk+1
             klist(nk)=2**k
          endif
       enddo
       if(deep(is)%n.gt.klist(nk)) then
          nk=nk+1
          klist(nk)=deep(is)%n
       endif
    endif

    s3d=1.0                                    !Leaves the codec in a known state: dub_dec reads
    call dub_intrinsics_ff(s3d,0,1.0,1,probd)  !"energies" laid out as in the last such call
    mask0=0
    sym0=0
    jlo=max(0,nint((tnom-1.0)*12000.0/hop))
    jhi=min(nt-1-NSS*(DUB_NSYM-1),nint((tnom+4.0)*12000.0/hop))
    if(jhi.lt.jlo) jhi=jlo
    allocate(ab(0:nb-1,0:nt-1),z(0:nb-1,0:nt-1,nw))

    allocate(lcw(63,max(ncw,nknown,1)),kdone(max(nknown,1)),kidx(max(nknown,1)))
    kdone=.false.
    do ik=1,nk
       if(ik.gt.1 .and. dub_left().lt.0.) exit   !Out of time (lib/dub/dub_time.f90): no deeper accumulation
       kk=klist(ik)
       ndl=0
       dls(0)=0
       if(kk.gt.1) call probe
    do idl=0,ndl
       if(idl.gt.0 .and. dub_left().lt.0.) exit
       lprobe=idl.gt.0
       call build_ab(dls(idl))
       if(ldebug .and. kk.gt.1) write(*,'(a,i2,a,f7.2,a)') 'dubw accumulate: periods',kk,  &
            ', step',dls(idl)*r0,' Hz a period'
    rounds: do iround=1,NRW+nknown
! What the caller decoded is in this period's spectra: find and remove those frames first.
       kleft=0
       if(kk.eq.1) kleft=count(.not.kdone(1:nknown))
       if(kleft.gt.0) then
          nlc=0
          do i=1,nknown
             if(kdone(i)) cycle
             nlc=nlc+1
             kidx(nlc)=i
             call dub_enc(known(:,i),lcw(:,nlc))
          enddo
       else
          nlc=0                                !Expected messages not decoded yet
          do i=1,ncw
             call dub_cw_msg(codewords(1:63,i),dat4)
             if(seen()) cycle
             nlc=nlc+1
             lcw(:,nlc)=codewords(:,i)
          enddo
       endif
       ncand=0
       best3=-1.e30
       ncells=0
       do iw=1,nw
          call prep
          call qrange
          istep=max(1,kh(iw)/4)
          allocate(smap(ilo:ihi,jlo:jhi))
          smap=-1.e30
          do j0=jlo,jhi
             do i0=ilo,ihi,istep
                if(lprobe .and. abs(fcen(i0)-nfqso).gt.ntol+1.0) cycle   !(z exists near the QSO frequency only)
                pil=0.
                do l=1,DUB_NPILOT
                   pil=pil + zval(i0+toff(dub_ptone(l),iw),j0+jp(l))
                enddo
                smap(i0,j0)=pil*zs(iw)/sqrt(real(DUB_NPILOT))
! (expected messages and the caller's decodes belong to the QSO frequency)
                if(nlc.gt.0 .and. idl.le.3 .and. abs(fcen(i0)-nfqso).le.ntol+1.0) then   !Every expected message as a whole frame
                   ncells=ncells+1
                   do l=1,nlc
                      sc=pil
                      do k=1,63
                         sc=sc + zval(i0+toff(lcw(k,l)+1,iw),j0+jd(k))
                      enddo
                      sc=sc*zs(iw)
                      if(sc.gt.best3) then
                         best3=sc
                         b3i=i0
                         b3j=j0
                         b3w=iw
                         b3c=l
                      endif
                   enddo
                endif
             enddo
          enddo
          do l=1,NPK                           !Strongest sync peaks, a neighbourhood apart
             sbest=maxval(smap)
             if(sbest.lt.-1.e29) exit
             do j0=jlo,jhi
                do i0=ilo,ihi,istep
                   if(smap(i0,j0).eq.sbest) then
                      ib=i0
                      jb=j0
                   endif
                enddo
             enddo
             ncand=ncand+1
             cz(ncand)=sbest
             ci(ncand)=ib
             cj(ncand)=jb
             cw(ncand)=iw
             smap(max(ilo,ib-2*istep):min(ihi,ib+2*istep),max(jlo,jb-2):min(jhi,jb+2))=-1.e30
          enddo
          deallocate(smap)
       enddo

       if(kleft.gt.0) then                     !A frame the caller decoded: take it out, record nothing
          if(best3.lt.5.0*sqrt(real(DUB_NSYM))) then
             kdone(1:nknown)=.true.            !None of them stands out here (5 sigma of a whole frame)
             cycle rounds
          endif
          iw=b3w
          kdone(kidx(b3c))=.true.
          call cw_message(lcw(:,b3c))
          idec=-2
          call finish(b3i,b3j)
          cycle rounds
       endif
       if(nlc.gt.0 .and. best3.gt.-1.e29) then !List decoding at the best alignment of the best message
          iw=b3w
          call tone_prob(b3i,b3j)
          dens=0.
          do k=1,63
             dens=dens + log(64.0*prob(lcw(k,b3c)+1,k))
          enddo
          dens=dens/0.6931472
          if(ldebug) write(*,'(a,i2,a,f7.1,a,f6.1,a,f7.1)') 'dubw list: periods',kk,' score',best3,  &
               ' sigma, density',dens,' bits, needed',log(real(nlc)*ncells)/0.6931472+TAUL
          if(dens.gt.log(real(nlc)*ncells)/0.6931472+TAUL) then
             call cw_message(lcw(:,b3c))
             if(rc.ge.0 .and. .not.seen()) then
                idec=3
                lold=.false.
                call finish(b3i,b3j)
                cycle rounds
             endif
          endif
       endif

       do i=1,ncand                            !Blind decoding at the strongest sync peaks
          ord(i)=i
       enddo
       do i=2,ncand
          k=ord(i)
          do j=i-1,1,-1
             if(cz(ord(j)).ge.cz(k)) exit
             ord(j+1)=ord(j)
          enddo
          ord(j+1)=k
       enddo
       do ic=1,min(ncand,merge(2,NTOP,lprobe))   !(a step other than 0: the two best peaks only)
          iw=cw(ord(ic))
          if(ldebug) write(*,'(a,i2,a,i3,a,f6.0,a,f6.2,a,f7.1,a,f5.1)') 'dubw peak: periods',kk,' rank',ic,  &
               ' spread',wl(iw),' dt',cj(ord(ic))*hop/12000.0-tnom,' f',fcen(ci(ord(ic))),' sync',cz(ord(ic))
! Twice: the probabilities of the template, then those of the frame network.  The template
! takes the largest sum of a symbol for the tone, whoever sent it; the network also sees the
! sums a quarter, a half and three quarters of a symbol earlier and later and across the
! template, where a station that starts at another moment or lies a little off looks different.
          do inn=0,merge(1,0,lnn .and. kk.eq.1)
          if(inn.eq.0) call tone_prob(ci(ord(ic)),cj(ord(ic)))
          if(inn.eq.1) call tone_prob_nn(ci(ord(ic)),cj(ord(ic)))
          do iap=0,nap
             if(dub_left().lt.0. .and. ndec.gt.0) exit rounds   !Out of time (dub_time) with a decode in hand
             if(dub_left().lt.0. .and. ic.gt.1) exit            !... without one: the best peak only
             if(iap.gt.0 .and. ic.gt.3) exit   !A-priori bits only at the three best peaks
             try_old=ic.le.3 .and. iap.eq.0 .and. inn.eq.0   !Old frames (QRA code): the best peaks, blind
             if(iap.eq.0) then
                call dub_dec(s3d,prob,mask0,sym0,maxiters,esnodb,xdec,rc)
             else
                call dub_dec(s3d,prob,apmask(:,iap),apsym(:,iap),maxiters,esnodb,xdec,rc)
             endif
             if(rc.lt.0) cycle
             call dub_enc_last(xdec,y)
             lold=last_old
             dens=0.
             do k=1,63
                dens=dens + log(64.0*prob(y(k)+1,k))
             enddo
             dens=dens/0.6931472
             if(ldebug) write(*,'(a,i2,a,f6.0,a,i3,a,f5.1,a,i2,a,f7.1)') 'dubw blind: periods',kk,  &
                  ' spread',wl(iw),' peak',ic,' sync',cz(ord(ic)),' ap',iap,' density',dens
             if(dens.lt.TAUB) cycle
             dat4=xdec
             idec=0
             if(iap.gt.0) idec=3+iap
             if(lold) idec=9                    !A frame of dub25 or older (the QRA code)
             if(seen()) idec=-2                 !What is left of a frame already reported: remove, do not repeat
             call finish(ci(ord(ic)),cj(ord(ic)))
             cycle rounds
          enddo
          enddo
! The eight pilots place a frame to a step of the search and choose the spread from eight
! symbols.  At the threshold that is often a step or a spread off (measured, 60C, spread
! 10 Hz, -26 dB: sync on the frame in 9 files of 12, 1 decoded), so at the three best peaks
! the frame is also read a step earlier and later, lower and higher, under every spread.
          if(ic.le.3 .and. lfine) then
             iw0=cw(ord(ic))
             do iw=1,nw
                ib=nint(real(ci(ord(ic))*mw(iw0))/mw(iw))
                do dj=-1,1
                   do di=-1,1
                      if(iw.eq.iw0 .and. di.eq.0 .and. dj.eq.0) cycle
                      i0=ib+di*max(1,kh(iw)/4)
                      j0=cj(ord(ic))+dj
                      if(i0.lt.0 .or. i0.ge.nbw(iw) .or. j0.lt.0 .or. j0.gt.nt-1-NSS*(DUB_NSYM-1)) cycle
                      call tone_prob(i0,j0)
                      try_old=.false.
                      call dub_dec(s3d,prob,mask0,sym0,maxiters,esnodb,xdec,rc)
                      if(rc.lt.0) cycle
                      call dub_enc_last(xdec,y)
                      lold=last_old
                      dens=0.
                      do k=1,63
                         dens=dens + log(64.0*prob(y(k)+1,k))
                      enddo
                      dens=dens/0.6931472
                      if(ldebug) write(*,'(a,i2,a,f6.0,a,2i3,a,f7.1)') 'dubw fine: periods',kk,  &
                           ' spread',wl(iw),' step',di,dj,' density',dens
                      if(dens.lt.TAUB) cycle
                      dat4=xdec
                      idec=0
                      if(lold) idec=9
                      if(seen()) idec=-2
                      call finish(i0,j0)
                      cycle rounds
                   enddo
                enddo
             enddo
          endif
       enddo
       exit rounds                             !Nothing more in these spectra
    enddo rounds
       if(ndec.gt.0) exit
    enddo
       if(ndec.gt.0) exit                      !Copied at this depth: no deeper accumulation
    enddo
    try_old=.false.

  contains

    subroutine build_ab(id)
! Mean of the newest kk periods, period k (1 = newest) read id stored bins higher for every
! period of its age.  Between two periods of one T/R sequence the Doppler shift of an EME path
! changes by up to tens of Hz on 1296 MHz and above; unless both stations track it the signal
! of every period lies a constant step from the one before, and a plain mean smears it.
      integer, intent(in) :: id
      integer k,i,sh
      if(kk.eq.1) then
         ab=a
         return
      endif
      ab=a
      do k=2,kk
         sh=(k-1)*id
         do i=merge(max(0,int((nfqso-ntol-fa-wl(nw))/r0)-2),0,lprobe),  &
              merge(min(nb-1,int((nfqso+ntol+64*spacing+wl(nw)-fa)/r0)+2),nb-1,lprobe)
            if(i+sh.ge.0 .and. i+sh.le.nb-1) then
               ab(i,:)=ab(i,:)+deep(is)%a(i+sh,:,k)
            else
               ab(i,:)=ab(i,:)+1.0                !(outside the stored band: the noise level)
            endif
         enddo
      enddo
      ab=ab/kk
    end subroutine build_ab

    subroutine probe
! Which steps per period are worth a decoding attempt?  The tone statistic is linear in the
! spectra, so the sum of the eight pilots of the accumulated spectra at a step is the sum of
! the pilot sums of the single periods read at shifted places.  Those are computed once per
! period (psum), every step is then a few additions per cell, and the NCS best steps are tried
! after step 0.
      integer, parameter :: NCS=16
      real q(-NDLMAX:NDLMAX),pil,sc
      real, allocatable :: psum(:,:,:)
      integer id,i0,j0,l,k,i1,i2,sh,ii(1)
      call get_environment_variable('DUBW_NOALIGN',env,status=i0)
      if(i0.eq.0) return
      q=-1.e30
      lprobe=.true.
      wext=(kk-1)*NDLMAX*r0
      do iw=1,nw
         do k=1,kk
            if(k.eq.1) then
               ab=a
            else
               ab=deep(is)%a(:,:,k)
            endif
            call prep
            if(k.eq.1) then
               call qrange
               i1=max(0,ilo-nint(wext/r)-1)
               i2=min(n-1,ihi+nint(wext/r)+1)
               allocate(psum(i1:i2,jlo:jhi,kk))
            endif
            do j0=jlo,jhi
               do i0=i1,i2
                  pil=0.
                  do l=1,DUB_NPILOT
                     pil=pil + zval(i0+toff(dub_ptone(l),iw),j0+jp(l))
                  enddo
                  psum(i0,j0,k)=pil
               enddo
            enddo
         enddo
         do id=-NDLMAX,NDLMAX
            if(id.eq.0) cycle
            do j0=jlo,jhi
               do i0=ilo,ihi
                  if(abs(fcen(i0)-nfqso).gt.ntol+1.0) cycle
                  sc=0.
                  do k=1,kk
                     sh=i0+nint(real((k-1)*id)/m)
                     if(sh.ge.i1 .and. sh.le.i2) sc=sc+psum(sh,j0,k)
                  enddo
                  q(id)=max(q(id),sc*zs(iw))
               enddo
            enddo
         enddo
         deallocate(psum)
      enddo
      lprobe=.false.
      wext=0.
      do l=1,NCS
         ii=maxloc(q)
         id=ii(1)-NDLMAX-1
         if(q(id).lt.-1.e29) exit
         q(id)=-1.e30
         ndl=ndl+1
         dls(ndl)=id
      enddo
    end subroutine probe

    subroutine prep
! Template, weights and tone statistic z(:,:,iw) of trial spread iw for the spectra in ab
          m=max(1,nint(wl(iw)/(r0*NTAP)))      !Stored bins per working bin
          c=d0*m                               !Fine bins per working bin
          r=r0*m
          mw(iw)=m
          nbw(iw)=nb/m
          n=nbw(iw)
          kh(iw)=min(NTAP,int(0.5*wl(iw)/r))
          g=0.
          do k=-kh(iw),kh(iw)
             x=6.0*k*r/wl(iw)
             if(abs(x).lt.3.0) g(k)=max(0.0,1.111/(1.0+x*x)-0.1)
          enddo
          g=g/sum(g)
          cells=c/sum(g*g)
          gam=max(GMIN,CG*sqrt(cells))/sqrt(real(kk))
          wt=0.
          do k=-kh(iw),kh(iw)
             x=gam*g(k)/c
             wt(k)=x/(1.0+x)
          enddo
          zs(iw)=1.0/sqrt(kk*c*sum(wt*wt))
          do t=0,64
             toff(t,iw)=nint(t*real(mult)/(d0*m))
          enddo
          allocate(b(0:n-1,0:nt-1))
          do j=0,nt-1
             do i=0,n-1
                b(i,j)=sum(ab(i*m:i*m+m-1,j))/m - 1.0
             enddo
          enddo
          do j=0,nt-1                          !Tone statistic: log-likelihood of "a tone centred here"
             do i=merge(max(0,int((nfqso-ntol-1.0-wext-fa)/r)-1),0,lprobe),  &
                  merge(min(n-1,int((nfqso+ntol+1.0+wext+64*spacing-fa)/r)+1),n-1,lprobe)
                s=0.
                do k=max(-kh(iw),-i),min(kh(iw),n-1-i)
                   s=s + wt(k)*b(i+k,j)
                enddo
                z(i,j,iw)=kk*c*s
             enddo
          enddo
          deallocate(b)

    end subroutine prep

    subroutine qrange
          ilo=n                                !Working bins whose centre lies in nfqso +/- ntol
          ihi=-1
          do i=0,n-1
             x=fcen(i)
             if(x.ge.flo .and. x.le.fhi) then
                ilo=min(ilo,i)
                ihi=max(ihi,i)
             endif
          enddo
          if(ihi.lt.0) then
             ilo=min(n-1,max(0,nint((nfqso-fa)/r)))
             ihi=ilo
          endif
    end subroutine qrange

    real function fcen(i)
! Centre frequency of working bin i of trial spread iw
      integer, intent(in) :: i
      fcen=(ia + (i*mw(iw)+0.5*(mw(iw)-1))*d0 + 0.5*(d0-1))*baud
    end function fcen

    real function zval(i,j)
      integer, intent(in) :: i,j
      zval=0.
      if(i.ge.0 .and. i.lt.nbw(iw) .and. j.ge.0 .and. j.lt.nt) zval=z(i,j,iw)
    end function zval

    subroutine tone_prob(i0,j0)
! Probabilities of the 64 values of every data symbol for a frame at (i0,j0), spread iw
      integer, intent(in) :: i0,j0
      real ll(64),zmax
      integer k,t
      do k=1,63
         do t=1,64
            ll(t)=zval(i0+toff(t,iw),j0+jd(k))
         enddo
         zmax=maxval(ll)
         ll=exp(ll-zmax)
         prob(:,k)=ll/sum(ll)
      enddo
    end subroutine tone_prob

    subroutine tone_prob_nn(i0,j0)
! The same from the frame network.  It is given, for every tone position of every symbol, the
! template sum in units of its noise sigma at the tone, at four steps of a quarter of the
! template's half-width either side, and in the three spectra before and after.
      integer, intent(in) :: i0,j0
      real fa(15,0:64,DUB_NSYM),lln(0:64,DUB_NSYM),ll(64),zmax
      integer k,t,i,n,j,ii,st
      st=max(1,kh(iw)/4)
      do i=1,DUB_NSYM
         j=j0+NSS*(i-1)
         do t=0,64
            ii=i0+toff(t,iw)
            do n=1,9
               fa(n,t,i)=zs(iw)*zval(ii+st*(n-5),j)
            enddo
            fa(10,t,i)=zs(iw)*zval(ii,j-3)
            fa(11,t,i)=zs(iw)*zval(ii,j-2)
            fa(12,t,i)=zs(iw)*zval(ii,j-1)
            fa(13,t,i)=zs(iw)*zval(ii,j+1)
            fa(14,t,i)=zs(iw)*zval(ii,j+2)
            fa(15,t,i)=zs(iw)*zval(ii,j+3)
         enddo
      enddo
! (Submode C had weights of its own from dub26 to dub27, dub2_nnc.f90: 122 against 118 decodes of
! 240 with those of C-F, within the scatter.  Taken out in dub28; nn-kit/dubnnc_weights.txt keeps them.)
      call dub2_nnw_ll(fa,DUB_NPILOT,dub_ipilot,dub_ptone,lln)
      do k=1,63
         ll=lln(1:64,idata(k))
         zmax=maxval(ll)
         ll=exp(ll-zmax)
         prob(:,k)=ll/sum(ll)
      enddo
    end subroutine tone_prob_nn

    subroutine cw_message(cwd)
! Message symbols of a codeword: its first 13 symbols (the code is systematic).  Checked by re-encoding.
      integer, intent(in) :: cwd(63)
      integer yy(63)
      call dub_cw_msg(cwd,dat4)
      call dub_enc(dat4,yy)
      rc=0
      if(any(yy.ne.cwd)) rc=-1
    end subroutine cw_message

    logical function seen()
! True if message dat4 is among the decodes already recorded or handed in by the caller.
      integer i
      seen=.false.
      do i=1,ndec
         if(all(dat4s(:,i).eq.dat4)) seen=.true.
      enddo
      do i=1,nknown
         if(all(known(:,i).eq.dat4)) seen=.true.
      enddo
    end function seen

    subroutine finish(i0,j0)
! Record the decode of message dat4 found at (i0,j0) with trial spread iw (unless idec < 0:
! a frame known already) and take its energy out of the spectra ab.
      integer, intent(in) :: i0,j0
      integer i,k,j,ii,it(DUB_NSYM),yy(63),kd,np,dj,kq
      real, allocatable :: bb(:)
      real esym(DUB_NSYM),em,sd,e,gg(-NTAP:NTAP),f,xx
      nused=kk
      xdt=j0*hop/12000.0 - tnom
      f0=fcen(i0)
      width=wl(iw)
      if(lold) then
         last_old=.true.
         call dub_enc_last(dat4,yy)
         last_old=.false.
      else
         call dub_enc(dat4,yy)
      endif
      kd=0
      np=0
      do i=1,DUB_NSYM
         if(dub_is_pilot(i)) then
            np=np+1
            it(i)=dub_ptone(np)
         else
            kd=kd+1
            it(i)=yy(kd)+1
         endif
      enddo
      es=0.                                    !Energy around every tone, per symbol, in units of N0
      esym=0.
      m=mw(iw)
      allocate(bb(0:nbw(iw)-1))
      do i=1,DUB_NSYM
         j=j0+NSS*(i-1)
         if(j.lt.0 .or. j.ge.nt) cycle
         do k=0,nbw(iw)-1
            bb(k)=sum(ab(k*m:k*m+m-1,j))/m - 1.0
         enddo
         ii=i0+toff(it(i),iw)
! twice the template: the trial spread that synchronised best may be a step narrower than the signal
         do k=max(0,ii-2*kh(iw)-1),min(nbw(iw)-1,ii+2*kh(iw)+1)
            esym(i)=esym(i) + bb(k)*d0*m
         enddo
         es=es+esym(i)
      enddo
      em=es/DUB_NSYM
      es=1.1*es/DUB_NSYM                       !1.1: the spectra are a quarter symbol apart, the best one is up to 1/8 off
! A bin holds signal for the fraction of the period its neighbourhood is in use, about
! spread/(65 tone spacings); that lifts the median the bin was normalised to, and the
! measured excess comes out smaller by the same fraction.
      es=es/(1.0-min(0.6,wl(iw)/(65.0*spacing)))
      snr=10.0*log10(max(es,0.01)*baud/2500.0)
      deep(is)%n=0
      if(idec.ge.0 .and. ndec.lt.maxdec) then
         ndec=ndec+1
         dat4s(:,ndec)=dat4
         idecs(ndec)=idec
         nuseds(ndec)=nused
         xdts(ndec)=xdt
         f0s(ndec)=f0
         snrs(ndec)=snr
         widths(ndec)=width
      endif

! Take the frame out of the spectra.  A tone of energy e (in units of N0) adds e*g(k) to the
! bins under its spectrum g; the spectra a quarter symbol either side hold a part of it in
! proportion to their overlap with the symbol.  The energy of every symbol is measured where
! the frame is strong enough for that (two sigma of the noise in the window), else the
! frame's mean is used.
      gg=0.
      do k=-kh(iw),kh(iw)
         xx=6.0*k*(r0*m)/wl(iw)
         if(abs(xx).lt.3.0) gg(k)=max(0.0,1.111/(1.0+xx*xx)-0.1)
      enddo
      gg=gg/sum(gg)
      sd=sqrt((4*kh(iw)+3)*real(d0*m)/kk)
      do i=1,DUB_NSYM
         e=em
         if(em.gt.2.0*sd) e=max(0.0,min(esym(i),4.0*em))
         if(e.le.0.0) cycle
         ii=i0+toff(it(i),iw)
         do dj=-(NSS-1),NSS-1
            j=j0+NSS*(i-1)+dj
            if(j.lt.0 .or. j.ge.nt) cycle
            f=1.0-abs(dj)/real(NSS)
            do k=-kh(iw),kh(iw)
               if(ii+k.lt.0 .or. ii+k.ge.nbw(iw)) cycle
               do kq=(ii+k)*m,(ii+k)*m+m-1
                  ab(kq,j)=max(0.0,ab(kq,j) - f*e*gg(k)/(d0*m))
               enddo
            enddo
         enddo
      enddo
    end subroutine finish

  end subroutine dubw_rx

end module dub_mw
