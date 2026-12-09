subroutine dub_set_list(mycall,hiscall,hisgrid,codewords,ncw)

! Codewords of the messages expected from hiscall (dub_list_messages).
  use dub_frame, only: DUB_NSYM,dub_is_pilot
  parameter (MAX_NCW=411)
  character*12 mycall,hiscall
  character*6 hisgrid
  character*37 msgs(MAX_NCW),msgsent
  integer codewords(63,MAX_NCW)
  integer itone(DUB_NSYM)

  call dub_list_messages(mycall,hiscall,hisgrid,msgs,ncw)
  do i=1,ncw
     call gendub(msgs(i),0,msgsent,itone,i3,n3,0)
     j=0
     do k=1,DUB_NSYM
        if(dub_is_pilot(k)) cycle
        j=j+1
        codewords(j,i)=itone(k) - 1
     enddo
  enddo

  return
end subroutine dub_set_list

subroutine dub_list_messages(mycall,hiscall,hisgrid,msgs,ncw)

! The messages a QSO partner hiscall may send to mycall: ncw of them, at most 411.
  parameter (MAX_NCW=411)
  character*12 mycall,hiscall
  character*6 hisgrid
  character*37 msg,msgs(MAX_NCW)
  logical my_std,his_std

  ncw=0
  if(hiscall(1:1).eq. ' ') return
  call dub_stdcall(mycall,my_std)
  call dub_stdcall(hiscall,his_std)
  
  ncw=206
! A standard call with a /R or /P suffix keeps the candidates the former
! nonstandard-call path produced: a CQ without a grid (207) and, when MyCall
! is standard, <MyCall> HisCall with nothing, RRR, RR73 or 73 (208-211) and
! MyCall <HisCall> with a report or R-report (212-411, as 7-206).
  n=len_trim(hiscall)
  if(his_std .and. n.gt.3) then
     if(hiscall(n-1:n).eq.'/R' .or. hiscall(n-1:n).eq.'/P') then
        ncw=207
        if(my_std) ncw=MAX_NCW
     endif
  endif
  do i=1,ncw
     msg=trim(mycall)//' '//trim(hiscall)
     if(.not.my_std) then
        if(i.eq.1 .or. i.ge.6)  msg='<'//trim(mycall)//'> '//trim(hiscall)
        if(i.ge.2 .and. i.le.4) msg=trim(mycall)//' <'//trim(hiscall)//'>'
     else if(.not.his_std) then
        if(i.le.4 .or. i.eq.6) msg='<'//trim(mycall)//'> '//trim(hiscall)
        if(i.ge.7) msg=trim(mycall)//' <'//trim(hiscall)//'>'
     endif
     j0=len(trim(msg))+2
     if(i.eq.2) msg(j0:j0+2)='RRR'
     if(i.eq.3) msg(j0:j0+3)='RR73'
     if(i.eq.4) msg(j0:j0+1)='73'
     if(i.eq.5) then
        if(his_std) msg='CQ '//trim(hiscall)//' '//hisgrid(1:4)
        if(.not.his_std) msg='CQ '//trim(hiscall)
     endif
     if(i.eq.6 .and. his_std) msg(j0:j0+3)=hisgrid(1:4)
     if(i.ge.7 .and. i.le.206) then
        isnr = -50 + (i-7)/2
        if(iand(i,1).eq.1) then
           write(msg(j0:j0+2),'(i3.2)') isnr
           if(msg(j0:j0).eq.' ') msg(j0:j0)='+'
        else
           write(msg(j0:j0+3),'("R",i3.2)') isnr
           if(msg(j0+1:j0+1).eq.' ') msg(j0+1:j0+1)='+'
        endif
     endif

     if(i.eq.207) msg='CQ '//trim(hiscall)
     if(i.ge.208 .and. i.le.211) then
        msg='<'//trim(mycall)//'> '//trim(hiscall)
        j0=len(trim(msg))+2
        if(i.eq.209) msg(j0:j0+2)='RRR'
        if(i.eq.210) msg(j0:j0+3)='RR73'
        if(i.eq.211) msg(j0:j0+1)='73'
     endif
     if(i.ge.212) then
        msg=trim(mycall)//' <'//trim(hiscall)//'>'
        j0=len(trim(msg))+2
        isnr = -50 + (i-205-7)/2
        if(iand(i-205,1).eq.1) then
           write(msg(j0:j0+2),'(i3.2)') isnr
           if(msg(j0:j0).eq.' ') msg(j0:j0)='+'
        else
           write(msg(j0:j0+3),'("R",i3.2)') isnr
           if(msg(j0+1:j0+1).eq.' ') msg(j0+1:j0+1)='+'
        endif
     endif
     msgs(i)=msg
  enddo

  return
end subroutine dub_list_messages

subroutine dub_stdcall(callsign,std)

! Like stdcall, but a trailing /R or /P does not make a standard callsign
! nonstandard: such a call is still sent as a Type 1 message with the
! ipa/ipb flag set, so the candidate messages must use the plain form.

  character*12 callsign,c12
  logical std

  c12=callsign
  n=len_trim(c12)
  if(n.gt.3) then
     if(c12(n-1:n).eq.'/R' .or. c12(n-1:n).eq.'/P') c12(n-1:n)='  '
  endif
  call stdcall(c12,std)

  return
end subroutine dub_stdcall

