subroutine dub2_ft8out(dd,nfa,nfb,nout)
! DUB-HF works on the FT8 frequencies, and there most of what is in the passband is FT8.  An FT8
! signal is to DUB-HF a strong interferer of unknown shape; to the FT8 decoder of this program
! it is a message that can be decoded and taken out of the audio exactly.  This does that and
! nothing else: the FT8 messages are not shown or logged, dd comes back without them, nout is
! how many were taken out.  Two passes of the ordinary FT8 chain (sync8, ft8b with subtraction),
! belief propagation only - the signals that hurt are the strong ones.
  use ft8_decode, only: ft8b
  use decoder_engine_types, only: ft8_signal_evidence
  include '../ft8/ft8_params.f90'
  integer, parameter :: MAXCAND=300
  real dd(NMAX)
  integer nfa,nfb,nout
  real sbase(NH1),candidate(3,MAXCAND)
  integer apsym(58),aph10(10),itone(NN)
  logical newdat
  character(len=12) :: mycall12,hiscall12
  character(len=37) :: msg37,seen(MAXCAND)
  type(ft8_signal_evidence) :: evidence
  nout=0
  apsym=0
  aph10=0
  mycall12=' '
  hiscall12=' '
  do ipass=1,2
     if(ipass.eq.2 .and. nout.eq.0) exit
     newdat=.true.
     call sync8(dd,NMAX,nfa,nfb,2.1,1500,MAXCAND,candidate,ncand,sbase)
     do icand=1,ncand
        f1=candidate(1,icand)
        xdt=candidate(2,icand)
        xbase=10.0**(0.1*(sbase(max(1,nint(f1/3.125)))-40.0))
        msg37=' '
        call ft8b(dd,newdat,0,1500,0,1,50,.false.,.false.,50,.true.,.false.,0,ipass,iaptype,  &
             mycall12,hiscall12,f1,xdt,xbase,apsym,aph10,nharderrors,dmin,nbadcrc,iappass,     &
             msg37,xsnr,itone,evidence=evidence)
        if(nbadcrc.ne.0) cycle
        if(nout.gt.0) then
           if(any(seen(1:nout).eq.msg37)) cycle
        endif
        if(nout.lt.MAXCAND) then
           nout=nout+1
           seen(nout)=msg37
        endif
     enddo
  enddo
end subroutine dub2_ft8out
