subroutine dub_set_list2(mycall,hiscall,hisgrid,callers,nhist2,codewords,ncw)

  use types
  use dub_frame, only: DUB_NSYM,dub_is_pilot
  use dub_callers, only: DUB_MAX_CALLERS,DUB_MAX_CODEWORDS
  character*12 mycall,hiscall
  character*6 hisgrid,c6
  character*4 g4
  character*37 msg,msgsent
  logical std,isgrid
  integer codewords(63,DUB_MAX_CODEWORDS)
  integer itone(DUB_NSYM)
  type(q3list) callers(DUB_MAX_CALLERS)


  isgrid(g4)=g4(1:1).ge.'A' .and. g4(1:1).le.'R' .and. g4(2:2).ge.'A' .and. &
       g4(2:2).le.'R' .and. g4(3:3).ge.'0' .and. g4(3:3).le.'9' .and.       &
       g4(4:4).ge.'0' .and. g4(4:4).le.'9' .and. g4(1:4).ne.'RR73'

  ncw=0
  if(nhist2.lt.0 .or. nhist2.gt.DUB_MAX_CALLERS) return

  call stdcall(hiscall,std)
  jmax=nhist2
  if(std .and. isgrid(hisgrid(1:4))) then
     jmax=nhist2+1
     do j=1,nhist2
        if(callers(j)%call .eq. hiscall(1:6)) then
           jmax=nhist2
           exit
        endif
     enddo
  endif

  codewords(:,1)=0
  i=1
  do j=1,jmax
     if(j.eq.nhist2+1) then
        c6=hiscall(1:6)
        g4=hisgrid(1:4)
     else
        c6=callers(j)%call
        g4=callers(j)%grid
     endif
     do k=1,5
        msg=trim(mycall)//' '//trim(c6)
        j0=len(trim(msg))+1
        if(k.eq.1) msg=msg(1:j0)//g4
        if(k.eq.2) msg=msg(1:j0)//'R '//g4
        if(k.eq.3) msg(j0:j0+3)=' RRR'
        if(k.eq.4) msg(j0:j0+4)=' RR73'
        if(k.eq.5) msg(j0:j0+2)=' 73'
        ! Generate both flag values: a caller may or may not have set
        ! bit78 (copied our last transmission), and both must be
        ! present as exact candidates for the full-AP list match to
        ! recognize either with full sensitivity.
        do iflag=0,1
           i=i+1
           call gendub(msg,0,msgsent,itone,i3,n3,iflag)
           jj=0
           do kk=1,DUB_NSYM
              if(dub_is_pilot(kk)) cycle
              jj=jj+1
              codewords(jj,i)=itone(kk) - 1
           enddo
!          write(71,3001) i,j,k,iflag,codewords(1:13,i),trim(msg)
!3001      format(4i3,2x,13i3,2x,a)
        enddo
     enddo
  enddo
  ncw=i

  return
end subroutine dub_set_list2
