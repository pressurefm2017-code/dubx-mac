program echotest

! Echo measurement on files written by echosim (DUBX test tool): what the classic estimate
! (avecho, echo_snr) and echo_meas say after each cycle.
!   echotest navg file1.wav [file2.wav ...]

  parameter (NTX=6*4096,NZ=4096,NH=600)
  integer*2 id2(NTX+4096)
  integer*4 itone(6)
  character arg*80,txcall*6,rxcall*6
  logical*1 bDisk,bCall
  common/echocom/nclearave,nsum,blue(NZ),red(NZ)
  common/echocom2/fspread_self,fspread_dx
  common/echocom3/nmeas,nhist,ndet,zdet,zthr,snr,snrlo,snrhi,dfm,dferr,wmeas,wpred,   &
       r1,z1,hr(NH),hsnr(NH),hlo(NH),hhi(NH),hz(NH)

  nargs=iargc()
  if(nargs.lt.2) then
     print*,'Usage: echotest navg file1.wav [file2.wav ...]'
     go to 999
  endif
  call getarg(1,arg)
  read(arg,*) navg
  bDisk=.true.
  bCall=.false.
  txcall='      '
  nclearave=1
  write(*,1000)
1000 format('   N  classic: SNR  err   Q |  det     z   thr     SNR      lo      hi     DF   err  width |  cycle r1'/90('-'))
  do ifile=2,nargs
     call getarg(ifile,arg)
     open(10,file=trim(arg),status='old',access='stream',err=998)
     read(10,pos=45,end=10) id2
10   close(10)
     idir=-1
     call save_echo_params(nDopTotal,nDop,nfrit,f1,width,ndf,itone,id2,idir)
     call avecho(id2,nDop,nfrit,0,navg,nqual,f1,xlevel,sigdb,dBerr,dfreq,width,bDisk,bCall,txcall,rxcall)
     nclearave=0
     write(*,1010) nsum,sigdb,dBerr,nqual,ndet,zdet,zthr,snr,snrlo,snrhi,dfm,dferr,wmeas,r1
1010 format(i4,f14.1,f5.1,i4,' |',i4,2f6.1,3f8.1,f7.1,f6.1,f7.1,' |',f10.5)
  enddo
  go to 999
998 print*,'Cannot open ',trim(arg)
999 end program echotest
